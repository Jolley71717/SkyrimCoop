#include "game/BeastBlood.h"

#include "game/BeastBloodRules.h"
#include "game/Keeps.h"
#include "game/QuestSync.h"

#include <atomic>
#include <chrono>
#include <format>

namespace BeastBlood
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		using namespace std::chrono_literals;
		using namespace RE::BSScript;

		inline constexpr auto             LOOK_EVERY = 1s;
		inline constexpr std::string_view NIGHT = "C03Rampage";
		inline constexpr const char*      HOUSEKEEPING = "CompanionsHousekeepingScript";
		inline constexpr const char*      C03_SCRIPT = "C03QuestScript";
		inline constexpr const char*      DRUNK = "AelaGreetPostTransform";  // set by the font as it starts the night, cleared by Aela's talk (C03 30)
		inline constexpr const char*      HAS_BLOOD = "PlayerHasBeastBlood";
		inline constexpr const char*      FIRST_CHANGE = "PlayerIsWerewolfVirgin";

		std::atomic<std::uint32_t> lordBarred{ 0 };
		std::atomic<bool>          left{ false };

		// The main thread's.
		BeastBloodRules::Patience patience;
		BeastBloodRules::Facts    seen;
		Clock::time_point         looked{};
		std::uint64_t             mended = 0;
		bool                      saidGaveUp = false;

		RE::BSTSmartPointer<Object> ScriptOf(std::uint32_t a_quest, const char* a_script)
		{
			RE::BSTSmartPointer<Object> object;
			const auto                  vm = Internal::VirtualMachine::GetSingleton();
			const auto                  policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			const auto                  quest = RE::TESForm::LookupByID<RE::TESQuest>(a_quest);
			const auto                  handle = quest && policy ? policy->GetHandleForObject(quest->GetFormType(), quest) : 0;
			if (!quest || !policy || handle == policy->EmptyHandle() || !vm->FindBoundObject(handle, a_script, object)) {
				object.reset();
			}
			return object;
		}

		bool Says(const RE::BSTSmartPointer<Object>& a_object, const char* a_name)
		{
			const auto value = a_object ? a_object->GetVariable(RE::BSFixedString{ std::format("::{}_var", a_name).c_str() }) : nullptr;  // an auto property's own variable
			return value && value->IsBool() && value->GetBool();
		}

		void SayNo(RE::BSTSmartPointer<Object>& a_object, const char* a_name)
		{
			if (const auto vm = Internal::VirtualMachine::GetSingleton(); vm && a_object) {
				Variable no;
				no.SetBool(false);
				(void)vm->SetPropertyValue(a_object, a_name, no);  // as Traps does it; the next look reads it back
			}
		}
	}

	void Tick()
	{
		const auto now = Clock::now();
		if (now - looked < LOOK_EVERY) {
			return;
		}
		looked = now;
		const auto player = RE::PlayerCharacter::GetSingleton();
		const auto data = RE::TESDataHandler::GetSingleton();
		if (!player || !data) {
			return;
		}
		if (lordBarred == 0) {
			if (const auto global = data->LookupForm<RE::TESGlobal>(BeastBloodRules::LORD_BARRED, "Dawnguard.esm")) {
				lordBarred = global->GetFormID();
			}
		}
		const auto night = QuestSync::StagesHere(NIGHT, 0, 0);
		const auto story = QuestSync::StagesHere("C03", 25, 30);
		if (!night || !story) {
			return;
		}
		const auto power = RE::TESForm::LookupByID<RE::SpellItem>(BeastBloodRules::BEAST_POWER);
		const auto global = RE::TESForm::LookupByID<RE::TESGlobal>(BeastBloodRules::IS_WEREWOLF);
		const auto aela = RE::TESForm::LookupByID<RE::Actor>(BeastBloodRules::AELA);
		const auto gear = RE::TESForm::LookupByID<RE::TESObjectREFR>(BeastBloodRules::AELAS_GEAR);
		const auto race = player->GetRace();
		const auto aelas = aela ? aela->GetRace() : nullptr;
		auto       companions = ScriptOf(BeastBloodRules::COMPANIONS, HOUSEKEEPING);
		if (!power) {
			return;  // nothing to tell by who has it
		}
		seen = {
			.night = night->running,
			.drank = QuestSync::RanHere(NIGHT).value_or(true),
			.left = left,
			.drunk = Says(ScriptOf(BeastBloodRules::BLOODS_HONOR, C03_SCRIPT), DRUNK),
			.past = story->first || story->second,
			.blood = BeastBloodRules::HasBlood(player->HasSpell(power), race ? race->GetFormID() : 0),
			.saysBlood = Says(companions, HAS_BLOOD),
			.saysWerewolf = global && global->value != 0.0f,
			.firstChange = Says(companions, FIRST_CHANGE),
			.aela = aelas ? aelas->GetFormID() : 0,
			.gearPut = gear && !gear->GetInventoryCounts().empty(),
		};
		const auto mend = patience.Look(BeastBloodRules::ToMend(seen), now);
		if (patience.GaveUp() && !std::exchange(saidGaveUp, true)) {
			logs::warn("BeastBlood: the game keeps {}", Describe());
		}
		if (!mend.Any()) {
			return;
		}
		++mended;
		if (mend.noBlood) {
			SayNo(companions, HAS_BLOOD);
		}
		if (mend.noFirstChange) {
			SayNo(companions, FIRST_CHANGE);
		}
		if (mend.noWerewolf) {
			(void)Keeps::SetGlobal(global, 0.0f);
		}
		if (mend.aelasRace) {
			(void)Keeps::GiveRace(aela, RE::TESForm::LookupByID<RE::TESRace>(BeastBloodRules::AELAS_RACE));
		}
		if (mend.aelasGear) {
			(void)Keeps::GiveBack(gear, aela, RE::TESForm::LookupByID<RE::BGSOutfit>(BeastBloodRules::AELAS_OUTFIT));
		}
		logs::info("BeastBlood: our player did not drink at the font; put right: their blood={} global={} first change={}, Aela's race={} gear={}", mend.noBlood, mend.noWerewolf,
			mend.noFirstChange, mend.aelasRace, mend.aelasGear);
	}

	void Left(std::string_view a_quest)
	{
		if (a_quest == NIGHT) {
			left = true;
		}
	}

	std::uint32_t LordBarred() { return lordBarred; }

	void Clear()
	{
		left = false;
		patience.Clear();
		seen = {};
		looked = {};
		saidGaveUp = false;
	}

	std::string Describe()
	{
		return std::format("blood={} drank={} saysBlood={} saysWerewolf={} firstChange={} night={} left={} drunk={} past={} aela={:08X} gearPut={} mended={}", seen.blood ? 1 : 0, seen.drank ? 1 : 0, seen.saysBlood ? 1 : 0,
			seen.saysWerewolf ? 1 : 0, seen.firstChange ? 1 : 0, seen.night ? 1 : 0, seen.left ? 1 : 0, seen.drunk ? 1 : 0, seen.past ? 1 : 0, seen.aela, seen.gearPut ? 1 : 0, mended);
	}
}
