#include "game/SaveGuard.h"

#include "MainThread.h"
#include "game/SaveGuardRules.h"

#include <atomic>
#include <cstring>
#include <format>
#include <string>
#include <vector>

namespace SaveGuard
{
	namespace
	{
		// The manager's last file name (+0x240, a pointer to its text) and the value the setter keeps beside it (+0x250):
		// +624D70 (SetLastFileName) writes both, +624D50 tests the name's length (+0x248). The same in SE: its setter
		// (SE +588F20) is byte for byte the AE one.
		constexpr std::size_t LAST_NAME = 0x240;
		constexpr std::size_t LAST_SLOT = 0x250;

		using QueueFn = void (*)(RE::BGSSaveLoadManager*, std::uint32_t, void*, void*);  // +625850 (id 35769)
		using LoadLastFn = bool (*)(RE::BGSSaveLoadManager*);                           // +624DE0 (id 35766)
		using SetLastFn = void (*)(RE::BGSSaveLoadManager*, const char*, std::int32_t);  // +624D70 (id 35765)

		QueueFn    originalQueue = nullptr;
		LoadLastFn originalLoadLast = nullptr;

		// The timed reload's call of the queued load in the player's update (+7600F0, id 40748; SE +6B7C50, id 39661): a call
		// (E8), at +0x37C (+76046C); SE +0x369 (+6B7FB9), the same event and call order before it.
		std::uintptr_t TimedCall() { return REL::Module::IsSE() ? 0x369 : 0x37C; }
		// The box's Reload button (+7544B0, id 40559; SE +6ACF10, id 39482): a jump (E9) to the load of the last file, its
		// tail, at +0x13 on both (+7544C3; SE +6ACF23).
		constexpr std::uintptr_t BOX_JUMP = 0x13;
		// The queued load's event the timed reload asks (+7600F0 passes it; +625850's caller of the load handles it).
		constexpr std::uint32_t LOAD_LAST_EVENT = 0xD0000100;

		std::atomic<std::uint64_t> judged{ 0 };
		std::atomic<std::uint64_t> kept{ 0 };
		std::atomic<std::uint64_t> turned{ 0 };
		std::atomic<std::uint64_t> refused{ 0 };
		std::atomic<std::uint64_t> listFilled{ 0 };

		const char* LastName(RE::BGSSaveLoadManager* a_manager)
		{
			const auto name = *reinterpret_cast<const char* const*>(reinterpret_cast<std::uintptr_t>(a_manager) + LAST_NAME);
			return name ? name : "";
		}

		bool Listed(RE::BGSSaveLoadManager* a_manager, std::string_view a_name)
		{
			for (const auto entry : a_manager->saveGameList) {
				if (entry && SaveGuardRules::SameName(entry->fileName.c_str(), a_name)) {
					return true;
				}
			}
			return false;
		}

		// True: let the game's load go (its last file now this character's, or kept). False: no load; the main menu.
		bool Judge(RE::BGSSaveLoadManager* a_manager, std::string_view a_way)
		{
			// thread: inside the game's own reload after a death, before its load reads the name written here, +624DE0
			judged.fetch_add(1, std::memory_order_relaxed);
			static REL::Relocation<SetLastFn> setLast{ REL::RelocationID(34855, 35765) };  // +624D70; SE +588F20
			const std::string last = LastName(a_manager);
			const auto        slot = *reinterpret_cast<std::int32_t*>(reinterpret_cast<std::uintptr_t>(a_manager) + LAST_SLOT);
			// The list as the disk has it, when it does not name the last file: its fill also sets the last file to the
			// newest of any character (+624B40), so the name of before is put back first.
			if (!Listed(a_manager, last)) {
				a_manager->PopulateSaveList();
				listFilled.fetch_add(1, std::memory_order_relaxed);
				if (!last.empty()) {
					setLast(a_manager, last.c_str(), slot);
				}
			}
			std::vector<SaveGuardRules::Save> saves;
			saves.reserve(a_manager->saveGameList.size());
			for (const auto entry : a_manager->saveGameList) {
				saves.push_back({ entry ? std::string_view{ entry->fileName.c_str() } : std::string_view{}, entry ? entry->characterID : 0u });
			}
			const auto character = a_manager->currentCharacterID;
			const auto choice = SaveGuardRules::ForDeath(saves, last, character);
			switch (choice.pick) {
			case SaveGuardRules::Pick::kKeep:
				kept.fetch_add(1, std::memory_order_relaxed);
				logs::info("Death: {}: the last save \"{}\" is {} ({:08X}): loaded as the game does", a_way, last,
					choice.bothUnnamed ? "this character's as far as can be told (neither it nor the save has a character id: never named in the race menu)"
					: character == 0       ? "of a character not known"
					: choice.lastListed    ? "this character's"
										   : "not listed", character);
				return true;
			case SaveGuardRules::Pick::kNewest:
				{
					turned.fetch_add(1, std::memory_order_relaxed);
					const std::string newest{ saves[choice.index].name };
					logs::warn("Death: {}: the last save \"{}\" is another character's ({:08X}, this one {:08X}): this character's newest, \"{}\", is loaded instead",
						a_way, last, choice.lastCharacter, character, newest);
					setLast(a_manager, newest.c_str(), -1);
					return true;
				}
			case SaveGuardRules::Pick::kNone:
			default:
				refused.fetch_add(1, std::memory_order_relaxed);
				logs::warn("Death: {}: no save of this character ({:08X}; the last, \"{}\", is {}): no load, the main menu",
					a_way, character, last, choice.lastListed ? std::format("{:08X}'s", choice.lastCharacter) : std::string{ "not listed" });
				if (const auto main = RE::Main::GetSingleton()) {
					main->resetGame = true;  // what the box's Main Menu button sets (+7544B0), and the timed reload with no file (+7600F0)
				}
				return false;
			}
		}

		void TimedLoad(RE::BGSSaveLoadManager* a_manager, std::uint32_t a_event, void* a_3, void* a_4)
		{
			MainThread::Saw(MainThread::Hook::kDeathLoad);
			if (a_manager && a_event == LOAD_LAST_EVENT && !Judge(a_manager, "the reload after a death")) {
				return;
			}
			originalQueue(a_manager, a_event, a_3, a_4);
		}

		bool BoxLoad(RE::BGSSaveLoadManager* a_manager)
		{
			MainThread::Saw(MainThread::Hook::kDeathLoad);
			if (a_manager && !Judge(a_manager, "the death box's Reload")) {
				return true;
			}
			return originalLoadLast(a_manager);
		}

		// The instruction at a_site, if it is the game's (a_opcode E8 call or E9 jump) to a_target.
		bool IsTo(std::uintptr_t a_site, std::uint8_t a_opcode, std::uintptr_t a_target)
		{
			const auto   code = reinterpret_cast<const std::uint8_t*>(a_site);
			std::int32_t rel = 0;
			std::memcpy(&rel, code + 1, sizeof(rel));
			return code[0] == a_opcode && a_site + 5 + static_cast<std::intptr_t>(rel) == a_target;
		}
	}

	bool Install()
	{
		const auto deathUpdate = REL::RelocationID(39661, 40748).address();  // +7600F0; SE +6B7C50
		const auto box = REL::RelocationID(39482, 40559).address();      // +7544B0; SE +6ACF10
		const auto queue = REL::RelocationID(34859, 35769).address();    // +625850; SE +5897A0
		const auto loadLast = REL::RelocationID(34856, 35766).address(); // +624DE0; SE +588F90
		const bool timed = IsTo(deathUpdate + TimedCall(), 0xE8, queue);
		const bool reload = IsTo(box + BOX_JUMP, 0xE9, loadLast);
		if (!timed || !reload) {
			logs::warn("Death: the game's reload after a death is not as read (timed call {}, box jump {}): not hooked, a death may load another character's save",
				timed ? "found" : "not found", reload ? "found" : "not found");
			return false;
		}
		originalQueue = reinterpret_cast<QueueFn>(queue);
		originalLoadLast = reinterpret_cast<LoadLastFn>(loadLast);
		auto& trampoline = SKSE::GetTrampoline();
		trampoline.write_call<5>(deathUpdate + TimedCall(), &TimedLoad);
		trampoline.write_branch<5>(box + BOX_JUMP, &BoxLoad);
		logs::info("Death: hooked the game's reload after a death (it loads only a save of the character playing)");
		return true;
	}

	std::string Describe()
	{
		return std::format("deathLoads={} kept={} turned={} refused={} listFilled={}", judged.load(), kept.load(), turned.load(), refused.load(), listFilled.load());
	}
}
