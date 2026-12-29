#include "game/QuestMends.h"

#include "game/Keeps.h"
#include "game/LocalPlayer.h"
#include "game/QuestSync.h"
#include "game/WorldObjects.h"

#include <algorithm>
#include <chrono>
#include <format>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace QuestMends
{
	namespace
	{
		using QuestMendRules::Answer;
		using QuestMendRules::Camp;
		using QuestMendRules::Own;

		QuestMendRules::Answers answers;
		std::set<const Own*>    waits;  // said to be asked again
		const char*             camp = "not read";

		using Clock = std::chrono::steady_clock;
		constexpr auto    LOOK_EVERY = std::chrono::seconds{ 1 };
		Clock::time_point looked{};
		std::uint32_t     opened = 0;    // looks at which the way into the Soul Cairn was opened
		bool              open = false;  // it was at the last one
		std::uint32_t     barrier = 0;   // looks at which the barrier before Valerica was taken away
		std::uint32_t     college = 0;   // ... the wall on the College's bridge
		std::uint32_t     eyeReady = 0;  // ... the fight at the Eye was made ready
		bool              eyeSaid = false;  // that it can't be
		std::uint32_t     eyeAway = 0;   // things of the monks' scene switched off
		QuestMendRules::FortWatch fort;

		// Reads it as it is found now; a_why: what is not so.
		Answer Look(const Own& a_own, std::string& a_why)
		{
			const auto                          data = RE::TESDataHandler::GetSingleton();
			std::vector<QuestMendRules::Record> records;
			std::string                         missing;
			for (const auto record : a_own.records) {
				if (record == 0) {
					continue;
				}
				const auto form = data ? data->LookupForm(record, a_own.plugin) : nullptr;
				const auto file = form ? form->GetFile() : nullptr;  // the last that has it: its word counts
				const bool own = file && PexRead::Same(file->GetFilename(), a_own.plugin);
				records.push_back({ .there = file != nullptr, .own = own });
				if (!file) {
					missing = std::format("{} {:06X} is not loaded", a_own.plugin, record);
				} else if (!own && a_why.empty()) {
					a_why = std::format("{:08X} is changed by {}", form->GetFormID(), file->GetFilename());
				}
			}
			bool scripts = true;
			for (const auto& script : a_own.scripts) {
				if (!script.script.empty() && !QuestMendRules::Reads(WorldObjects::ScriptFile(script.script), script)) {
					scripts = false;
					if (a_why.empty()) {
						a_why = std::format("the script {} reads otherwise in {}", script.script, script.function);
					}
				}
			}
			if (a_why.empty()) {
				a_why = missing;
			}
			return QuestMendRules::Judge(records, scripts);
		}

		// A condition's item as TESConditionItem::IsTrue reads it (+4A7B10, AE 29924; SE +4454C0, 29090): whom it runs on at +31,
		// its flags at +30 (bit 0 OR, bits 5 to 7 the comparison), its function at +18, what it asks about at +20.
		QuestMendRules::Term TermOf(const RE::CONDITION_ITEM_DATA& a_data)
		{
			const auto form = static_cast<const RE::TESForm*>(a_data.functionData.params[0]);
			const auto function = static_cast<std::uint16_t>(a_data.functionData.function.underlying());
			const bool ref = a_data.object == RE::CONDITIONITEMOBJECT::kRef;
			return {
				.function = function,
				.op = static_cast<std::uint8_t>(a_data.flags.opCode),
				.value = a_data.flags.global ? 0.0f : a_data.comparisonValue.f,
				.form = function == QuestMendRules::GET_STAGE && form ? form->GetFormID() : 0,  // a quest: no other function's is read through
				.onRef = ref,
				.either = a_data.flags.isOR,
				.plain = !a_data.flags.usesAliases && !a_data.flags.global && !a_data.flags.usePackData && !a_data.flags.swapTarget &&
			             (ref || a_data.object == RE::CONDITIONITEMOBJECT::kSelf),
			};
		}

		// The game's own reading of a list of conditions (+4A6FA0; SE +444920, 29078) takes items joined by OR, up to and with the
		// first that is not, as one: "the stage, and one of the three". Who runs Telrav picks his package, so every game of a session
		// has the same data and none has to be told.
		void MendCamp()
		{
			if (Stands(QuestMendRules::CAMP) != Answer::kStands) {  // packages: there from the load of the data on
				camp = "left alone";
				return;
			}
			const auto                          pack = RE::TESForm::LookupByID<RE::TESPackage>(QuestMendRules::GUARDS_ALIVE);
			std::vector<RE::TESConditionItem*>  items;
			std::vector<QuestMendRules::Term>   terms;
			for (auto item = pack ? pack->packConditions.head : nullptr; item && items.size() < 16; item = item->next) {
				items.push_back(item);
				terms.push_back(TermOf(item->data));
			}
			switch (QuestMendRules::JudgeCamp(terms)) {
			case Camp::kMend:
				for (const auto at : QuestMendRules::CAMP_EITHER) {
					items[at]->data.flags.isOR = true;
				}
				camp = "mended";
				logs::info("Mends: Telrav goes to his camp at Nilheim with one or two of its guards dead too ({:08X})", QuestMendRules::GUARDS_ALIVE);
				return;
			case Camp::kMended:
				camp = "so already";
				break;
			case Camp::kOther:
				camp = "other conditions";
				break;
			}
			logs::info("Mends: Telrav's camp is left alone: {}", camp);
		}

		bool Done(std::string_view a_quest, std::uint16_t a_stage)
		{
			const auto stages = QuestSync::StagesHere(a_quest, a_stage, 0);
			return stages && stages->first;
		}

		// Whether our player may go in is asked of our player alone, so the wall is each game's own and nobody is told of it.
		void LookAtWay()
		{
			const auto data = RE::TESDataHandler::GetSingleton();
			const auto wall = data ? data->LookupForm<RE::TESObjectREFR>(QuestMendRules::CAIRN_WALL, QuestMendRules::WAY_IN.plugin) : nullptr;
			const auto hurt = data ? data->LookupForm<RE::TESObjectREFR>(QuestMendRules::CAIRN_HURT, QuestMendRules::WAY_IN.plugin) : nullptr;
			// The trigger and the colliders are forms only while the laboratory is loaded, and nobody meets the wall elsewhere
			const auto lab = wall ? wall->GetParentCell() : nullptr;
			if (!hurt || !lab || !lab->IsAttached()) {
				return;
			}
			const bool wallOn = !wall->IsDisabled();
			const bool hurtOn = !hurt->IsDisabled();
			if (!wallOn && !hurtOn) {
				open = false;
				return;  // most looks end here
			}
			const auto settled = std::ranges::find_if(QuestMendRules::CAIRN_SETTLED, [](std::uint16_t a_stage) { return Done(QuestMendRules::CAIRN, a_stage); });
			if (!QuestMendRules::OpensWay(settled != QuestMendRules::CAIRN_SETTLED.end(), wallOn, hurtOn) || Stands(QuestMendRules::WAY_IN) != Answer::kStands) {
				return;
			}
			// as the quest's own IAmVampAgain does it: its word, then both off, by the script engine's own Disable. The end of the
			// one that hurts sends its script the walk out (+2F2D70, ID 19801; SE +2986B0), which ends what it does to our player
			if (const auto safe = data->LookupForm<RE::TESGlobal>(QuestMendRules::CAIRN_SAFE, QuestMendRules::WAY_IN.plugin)) {
				safe->value = 1.0f;
			}
			if (hurtOn) {
				Keeps::Disable(hurt);
			}
			if (wallOn) {
				Keeps::Disable(wall);
			}
			++opened;
			if (!open) {
				open = true;
				logs::info("Mends: the way into the Soul Cairn is opened again ({} {} is done here)", QuestMendRules::CAIRN, *settled);
			}
		}

		void LookAtBarrier()
		{
			const auto data = RE::TESDataHandler::GetSingleton();
			const auto marker = data ? data->LookupForm<RE::TESObjectREFR>(QuestMendRules::BARRIER_MARKER, QuestMendRules::BARRIER.plugin) : nullptr;
			if (!marker || marker->IsDisabled()) {
				return;
			}
			const auto dead = std::ranges::find_if(QuestMendRules::KEEPERS_DEAD, [](std::uint16_t a_stage) { return Done(QuestMendRules::KEEPERS, a_stage); });
			if (!QuestMendRules::OpensBarrier(dead != QuestMendRules::KEEPERS_DEAD.end(), !marker->IsDisabled()) || Stands(QuestMendRules::BARRIER) != Answer::kStands) {
				return;
			}
			Keeps::Disable(marker);  // as the quest's own script does it
			if (++barrier == 1) {
				logs::info("Mends: the barrier before Valerica is taken away ({} {} is done here)", QuestMendRules::KEEPERS, *dead);
			}
		}

		void LookAtCollege()
		{
			const auto data = RE::TESDataHandler::GetSingleton();
			const auto wall = data ? data->LookupForm<RE::TESObjectREFR>(QuestMendRules::COLLEGE_WALL, QuestMendRules::COLLEGE.plugin) : nullptr;
			if (!wall || wall->IsDisabled()) {
				return;  // most looks end here
			}
			const auto by = std::ranges::find_if(QuestMendRules::COLLEGE_OPEN, [](std::uint16_t a_stage) { return Done(QuestMendRules::EYE_QUEST, a_stage); });
			if (!QuestMendRules::OpensCollege(by != QuestMendRules::COLLEGE_OPEN.end(), !wall->IsDisabled()) || Stands(QuestMendRules::COLLEGE) != Answer::kStands) {
				return;
			}
			Keeps::Disable(wall);  // as the wall's own script does it
			++college;
			logs::info("Mends: the wall on the College's bridge is taken away ({} {} is done here)", QuestMendRules::EYE_QUEST, *by);
		}

		bool Plays(std::uint32_t a_scene)
		{
			const auto scene = RE::TESForm::LookupByID<RE::BGSScene>(a_scene);
			return scene && scene->isPlaying;
		}

		// GoTime in the quest's own script: whether it is set (none: there is no such script or property), and set it.
		std::optional<bool> EyeTime(bool a_set)
		{
			const auto quest = RE::TESForm::LookupByEditorID<RE::TESQuest>(QuestMendRules::EYE_QUEST);
			const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			const auto policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			const auto handle = quest && policy ? policy->GetHandleForObject(quest->GetFormType(), quest) : 0;
			RE::BSTSmartPointer<RE::BSScript::Object> script;
			if (!quest || !policy || handle == policy->EmptyHandle() || !vm->FindBoundObject(handle, QuestMendRules::EYE_SCRIPT, script) || !script) {
				return std::nullopt;
			}
			if (a_set) {
				RE::BSScript::Variable one;
				one.SetSInt(1);
				(void)vm->SetPropertyValue(script, QuestMendRules::EYE_TIME, one);  // as Apocrypha does it; the next look reads it back
			}
			const auto value = script->GetVariable(RE::BSFixedString{ std::format("::{}_var", QuestMendRules::EYE_TIME).c_str() });  // an auto property's own variable
			return value && value->IsInt() ? std::optional{ value->GetSInt() != 0 } : std::nullopt;
		}

		void LookAtEye()
		{
			const auto stages = QuestSync::StagesHere(QuestMendRules::EYE_QUEST, QuestMendRules::EYE_FIGHT, QuestMendRules::EYE_WON);
			if (!stages) {
				return;
			}
			if (stages->running && stages->first && !stages->second && stages->current < QuestMendRules::EYE_WON) {
				const auto set = EyeTime(false);
				if (!set && !std::exchange(eyeSaid, true)) {
					logs::info("Mends: the fight at the Eye of Magnus is left alone: {} has no {} here", QuestMendRules::EYE_SCRIPT, QuestMendRules::EYE_TIME);
				}
				if (set && QuestMendRules::ReadiesEye(stages->running, stages->first, stages->second, *set, Plays(QuestMendRules::EYE_TAUNT)) &&
					Stands(QuestMendRules::EYE_READY) == Answer::kStands) {
					(void)EyeTime(true);
					++eyeReady;
					logs::info("Mends: the staff works on the Eye of Magnus here too ({} {} is done here, and the scene before it did not play)", QuestMendRules::EYE_QUEST, QuestMendRules::EYE_FIGHT);
				}
			}
			if (!Done(QuestMendRules::EYE_QUEST, QuestMendRules::EYE_GONE)) {
				return;
			}
			const auto data = RE::TESDataHandler::GetSingleton();
			for (const auto id : QuestMendRules::EYE_LEAVES) {
				const auto form = data ? data->LookupForm(id, QuestMendRules::EYE_AWAY.plugin) : nullptr;  // three are actors: no lookup by the type of a reference finds them
				const auto thing = form ? form->AsReference() : nullptr;
				if (thing && QuestMendRules::TakesEyeAway(true, Plays(QuestMendRules::EYE_MONKS), !thing->IsDisabled()) && Stands(QuestMendRules::EYE_AWAY) == Answer::kStands) {
					Keeps::Disable(thing);  // as the scene does it
					++eyeAway;
					logs::info("Mends: {:08X} is gone from the College's hall ({} {} is done here)", thing->GetFormID(), QuestMendRules::EYE_QUEST, QuestMendRules::EYE_GONE);
				}
			}
		}

		// In the game the battle runs in: in a session the host's.
		void LookAtFort()
		{
			const auto stages = QuestSync::StagesHere(QuestMendRules::FORT, QuestMendRules::FORT_BEGUN, 0);
			if (!fort.Look(stages && stages->running && !stages->first && stages->current < QuestMendRules::FORT_BEGUN)) {
				return;
			}
			const auto quest = RE::TESForm::LookupByEditorID<RE::TESQuest>(QuestMendRules::FORT);
			const auto officer = quest ? quest->GetAliasedRef(QuestMendRules::FORT_OFFICER).get() : nullptr;
			const auto actor = officer ? officer->As<RE::Actor>() : nullptr;
			logs::info("Mends: a fort's battle ({}) has stood at stage {} for {} s of play: the officer's word has not come (officer {:08X}{}); roles with nobody in them: {}", QuestMendRules::FORT,
				stages->current, QuestMendRules::FORT_LONG, officer ? officer->GetFormID() : 0, !actor ? "" : actor->IsDead() ? ", dead" : actor->IsDisabled() ? ", switched off" : ", alive",
				QuestSync::EmptyRoles(QuestMendRules::FORT));
		}
	}

	Answer Stands(const Own& a_own)
	{
		return answers.Of(a_own, [&] {
			std::string why;
			const auto  answer = Look(a_own, why);
			if (answer == Answer::kChanged) {
				logs::info("Mends: {} is left alone: {}", a_own.what, why);
			} else if (answer == Answer::kNotYet && waits.insert(&a_own).second) {
				logs::info("Mends: {} can't be judged yet, and is asked again: {}", a_own.what, why);
			}
			return answer;
		});
	}

	void Install()
	{
		MendCamp();
	}

	void Frame()
	{
		const auto now = Clock::now();
		if (now - looked < LOOK_EVERY || !LocalPlayer::InWorld()) {
			return;
		}
		looked = now;
		LookAtWay();
		LookAtBarrier();
		LookAtCollege();
		LookAtEye();
		LookAtFort();
	}

	void ForgetWorld()
	{
		looked = {};
		open = false;
		fort = {};
	}

	std::string Describe()
	{
		return std::format("camp={} cairnOpened={} barrier={} college={} eyeReady={} eyeAway={}", camp, opened, barrier, college, eyeReady, eyeAway);
	}
}
