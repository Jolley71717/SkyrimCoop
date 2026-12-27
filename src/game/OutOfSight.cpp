#include "game/OutOfSight.h"

#include "MainThread.h"
#include "game/Changes.h"
#include "game/EntryHook.h"
#include "game/HookTarget.h"
#include "game/PeaceRules.h"

#include <Windows.h>

#include <array>
#include <atomic>
#include <cstring>
#include <format>
#include <vector>

namespace OutOfSight
{
	namespace
	{
		// What a save writes of an actor: Actor's SaveGame (+699230, ID 37649; SE +5F39A0, ID 36641), with the reference's part
		// (+2E0B10, ID 19528) and its process's (+6F72C0, ID 39429). None of them reads the flags of its 3D. The process's writes
		// those of its character controller (+7287B0, ID 40044; SE +6822E0), and a load gives them back (+728AE0, ID 40045; SE
		// +682630): the one we use is off for each save (BeforeSave). In the save as well, and so not used here:
		// - the ghost flag: SetGhost (+675770, ID 37276; SE +5D25E0, ID 36287) adds ExtraGhost and marks the change to be saved;
		// - the block of activation: ExtraFlags, saved as well.

		constexpr std::size_t MOST = 64;
		PeaceRules::IdSet<MOST>  ids;
		std::atomic<std::size_t> count{ 0 };
		std::set<std::uint32_t>  kept;  // the same, for the main thread
		std::set<std::uint32_t>  asked;   // of those, Keep's
		std::set<std::uint32_t>  bodies;  // and KeepBodies'
		std::set<std::uint32_t>  horses;  // and KeepHorses'
		std::set<std::uint32_t>  drawn;   // KeepDrawn's: in ids, never in kept
		bool                     ready = false;

		std::atomic<std::uint64_t> ghosts{ 0 };
		std::atomic<std::uint64_t> detections{ 0 };
		std::atomic<std::uint64_t> watches{ 0 };
		std::atomic<std::uint64_t> picks{ 0 };

		// ---- hit by nothing ----

		// Actor::IsGhost, asked by a melee hit (+6CD2F0), an arrow's or a spell's collision (+8002D0, ID 44202), a blast
		// (+5CC430), an effect taking hold (+6D7B90) and the rest. The start: push rsi; push rdi; push r14 (both versions).
		constexpr std::array<std::uint8_t, 5> GHOST_START{ 0x40, 0x56, 0x57, 0x41, 0x56 };
		using GhostFn = bool (*)(const RE::Actor*);
		GhostFn originalGhost = nullptr;
		bool    GhostHook(const RE::Actor* a_this)
		{
			if (a_this && Has(a_this->GetFormID())) {
				ghosts.fetch_add(1, std::memory_order_relaxed);
				return true;
			}
			return originalGhost(a_this);
		}

		// ---- neither seen nor seeing ----

		// What an actor's process holds on its detection of another, made when first asked for. Every question goes through it
		// (Actor::RequestDetectionLevel, +6A2520, ID 37764, and its sisters beside it), and each but one (below) takes "none", which
		// the engine itself answers for an actor far off, as not detected (-1000). The start: push rbp; push rsi; push rdi; push r14 (both).
		constexpr std::array<std::uint8_t, 6> DETECTION_START{ 0x40, 0x55, 0x56, 0x57, 0x41, 0x56 };
		using DetectionFn = void* (*)(RE::AIProcess*, RE::Actor*, RE::Actor*);
		DetectionFn originalDetection = nullptr;
		void*       DetectionHook(RE::AIProcess* a_process, RE::Actor* a_this, RE::Actor* a_other)
		{
			if ((a_this && Has(a_this->GetFormID())) || (a_other && Has(a_other->GetFormID()))) {
				detections.fetch_add(1, std::memory_order_relaxed);
				return nullptr;
			}
			return originalDetection(a_process, a_this, a_other);
		}

		// The one that does not: an actor's look at another beside them (+6FFA90, ID 39517; SE +65A260, ID 38507), from each loaded
		// actor's own round. For one it should watch and holds nothing on, it has the look-up make it and writes into the answer
		// unchecked. So it is turned away before it asks, as its own first two tests do. The start: mov [rsp+10],rbx (SE: rbp).
		constexpr std::array<std::uint8_t, 5> WATCH_START{ 0x48, 0x89, 0x5C, 0x24, 0x10 };
		constexpr std::array<std::uint8_t, 5> WATCH_START_SE{ 0x48, 0x89, 0x6C, 0x24, 0x10 };
		using WatchFn = void (*)(RE::AIProcess*, RE::Actor*, RE::Actor*);
		WatchFn originalWatch = nullptr;
		void    WatchHook(RE::AIProcess* a_process, RE::Actor* a_this, RE::Actor* a_other)
		{
			if ((a_this && Has(a_this->GetFormID())) || (a_other && Has(a_other->GetFormID()))) {
				watches.fetch_add(1, std::memory_order_relaxed);
				return;
			}
			originalWatch(a_process, a_this, a_other);
		}

		// ---- not under the crosshair ----

		// The crosshair's pick (+409FD0, ID 26127; SE +3AA4B0, ID 25591) asks the player's perks of each thing it met whether to
		// filter its activation (HandleEntryPoint with entry 4A), and passes over one with an answer that is not 0, for what it
		// aims at, for whom, and for what lies behind.
		constexpr std::uintptr_t PICK_CALL = 0x54D;
		constexpr std::uintptr_t PICK_CALL_SE = 0x4CA;
		using FilterFn = void (*)(std::uint32_t, RE::Actor*, RE::TESObjectREFR*, float*);
		FilterFn nextFilter = nullptr;
		void     FilterCall(std::uint32_t a_entry, RE::Actor* a_player, RE::TESObjectREFR* a_ref, float* a_filtered)
		{
			nextFilter(a_entry, a_player, a_ref, a_filtered);
			if (a_ref && a_filtered && Has(a_ref->GetFormID())) {
				picks.fetch_add(1, std::memory_order_relaxed);
				*a_filtered = 1.0f;
			}
		}

		bool HookPick()
		{
			const auto   site = REL::RelocationID(25591, 26127).address() + (REL::Module::IsSE() ? PICK_CALL_SE : PICK_CALL);  // +409FD0; SE +3AA4B0
			const auto   expected = REL::RelocationID(23073, 23526).address();                                                // +38CFF0; SE +32ECE0
			std::uint8_t call[5]{};
			std::memcpy(call, reinterpret_cast<const void*>(site), sizeof(call));
			const auto               target = HookTarget::CallTarget(site, call);
			MEMORY_BASIC_INFORMATION info{};
			const bool               queried = target != 0 && ::VirtualQuery(reinterpret_cast<void*>(target), &info, sizeof(info)) != 0;
			const bool               inGame = queried && info.AllocationBase == ::GetModuleHandleW(nullptr);
			const auto               verdict = HookTarget::JudgeCall(target, expected, queried, queried ? info.State : 0, queried ? info.Protect : 0, inGame);
			if (verdict == HookTarget::CallVerdict::kNotTheCall) {
				logs::warn("Out of sight: the crosshair's pick is not as it should be: not hooked");
				return false;
			}
			nextFilter = reinterpret_cast<FilterFn>(target);
			SKSE::GetTrampoline().write_call<5>(site, &FilterCall);
			logs::info("Out of sight: hooked the crosshair's pick{}", verdict == HookTarget::CallVerdict::kChained ? ", in front of another plugin's hook of the same call" : "");
			return true;
		}

		// ---- not drawn, in nobody's way ----

		void Show(RE::Actor* a_actor, bool a_shown)
		{
			if (const auto root = a_actor->Get3D(); root && root->GetAppCulled() == a_shown) {
				root->SetAppCulled(!a_shown);
			}
			// Read where two characters meet (bhkCharProxyController's constraints, +10976A0, ID 79130; SE +DEF090, ID 77244): the
			// one who walks ignores the other. The game sets it on the player alone (+689370), so taking it off gives back what was. That step writes
			// other flags of the same word, so it is written only when it differs: once for each controller, not every frame.
			if (const auto controller = a_actor->GetCharController(); controller && controller->flags.any(RE::CHARACTER_FLAGS::kNoCharacterCollisions) == a_shown) {
				if (a_shown) {
					controller->flags.reset(RE::CHARACTER_FLAGS::kNoCharacterCollisions);  // engine-direct: the engine only reads this flag, +10976A0
				} else {
					controller->flags.set(RE::CHARACTER_FLAGS::kNoCharacterCollisions);  // engine-direct: the engine only reads this flag, +10976A0
				}
			}
		}
	}

	bool Install()
	{
		if (ready) {
			return true;
		}
		const std::string_view lost = "our own of a friend's follower is never out of sight";
		const bool ghost = EntryHook::Hook<GhostFn>(REL::RelocationID(36286, 37275).address(), GHOST_START, &GhostHook, originalGhost,  // +6756B0; SE +5D2520
			"Out of sight", "ghost check", lost);
		// Before the look-up is: with that one hooked alone, "none" would reach the one caller that can't take it.
		const bool watch = EntryHook::Hook<WatchFn>(REL::RelocationID(38507, 39517).address(), REL::Module::IsSE() ? WATCH_START_SE : WATCH_START, &WatchHook, originalWatch,  // +6FFA90; SE +65A260
			"Out of sight", "look at one beside them", lost);
		const bool detection = watch && EntryHook::Hook<DetectionFn>(REL::RelocationID(38505, 39515).address(), DETECTION_START, &DetectionHook, originalDetection,  // +6FF550; SE +659DD0
			"Out of sight", "look-up of a detection", lost);
		const bool pick = HookPick();
		ready = ghost && watch && detection && pick;
		return ready;
	}

	bool Ready() { return ready; }

	namespace
	{
		// What the hooks ask. Those drawn come first: they must touch nothing, whatever else is out of sight.
		void Publish()
		{
			std::vector<std::uint32_t> now{ drawn.begin(), drawn.end() };
			now.insert(now.end(), kept.begin(), kept.end());
			if (!ids.Assign(now)) {
				logs::warn("Out of sight: {} at once, more than the {} there is room for", now.size(), MOST);
			}
			count.store(now.size(), std::memory_order_release);
		}

		void KeepAll()
		{
			MainThread::Assert("OutOfSight: actors hidden and shown");
			auto all = asked;
			all.insert(bodies.begin(), bodies.end());
			all.insert(horses.begin(), horses.end());
			if (!ready || all == kept) {
				return;
			}
			const auto before = kept;
			kept.clear();
			for (const auto id : all) {
				if (kept.size() < MOST) {
					kept.insert(id);
				}
			}
			Publish();
			// One that is something else in a friend's game stays unseen for that: Changes brings it back.
			for (const auto id : before) {
				if (const auto actor = kept.contains(id) || Changes::Unseen(id) ? nullptr : RE::TESForm::LookupByID<RE::Actor>(id)) {
					Show(actor, true);
				}
			}
			Frame();
		}
	}

	void Keep(const std::set<std::uint32_t>& a_ids)
	{
		asked = a_ids;
		KeepAll();
	}

	void KeepDrawn(const std::set<std::uint32_t>& a_ids)
	{
		MainThread::Assert("OutOfSight: figures that touch nothing");
		if (ready && a_ids != drawn) {
			drawn = a_ids;
			Publish();
		}
	}

	void KeepBodies(const std::set<std::uint32_t>& a_ids)
	{
		bodies = a_ids;
		KeepAll();
	}

	void KeepHorses(const std::set<std::uint32_t>& a_ids)
	{
		horses = a_ids;
		KeepAll();
	}

	void Frame()
	{
		for (const auto id : kept) {
			if (const auto actor = RE::TESForm::LookupByID<RE::Actor>(id)) {
				Show(actor, false);
			}
		}
	}

	void BeforeSave()
	{
		for (const auto id : kept) {
			const auto actor = RE::TESForm::LookupByID<RE::Actor>(id);
			if (const auto controller = actor ? actor->GetCharController() : nullptr) {
				controller->flags.reset(RE::CHARACTER_FLAGS::kNoCharacterCollisions);  // engine-direct: the engine sets this flag on the player alone, +689370
			}
		}
	}

	bool Has(std::uint32_t a_id) noexcept
	{
		return count.load(std::memory_order_acquire) != 0 && ids.Contains(a_id);
	}

	std::string Describe()
	{
		return std::format("asks=ghost:{},detect:{},watch:{},pick:{}", ghosts.load(std::memory_order_relaxed), detections.load(std::memory_order_relaxed),
			watches.load(std::memory_order_relaxed), picks.load(std::memory_order_relaxed));
	}
}
