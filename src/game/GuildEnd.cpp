#include "game/GuildEnd.h"

#include "game/GuildEndRules.h"
#include "game/Keeps.h"
#include "game/LocalPlayer.h"
#include "game/NpcSync.h"
#include "game/QuestMends.h"
#include "game/QuestSync.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace GuildEnd
{
	namespace
	{
		using GuildEndRules::Does;
		using QuestMendRules::Answer;
		using Clock = std::chrono::steady_clock;

		constexpr auto            LOOK_EVERY = std::chrono::seconds{ 1 };
		Clock::time_point         looked{};
		GuildEndRules::FloodWatch flood;
		GuildEndRules::StoneWatch stone;
		GuildEndRules::WalkWatch  walks;
		GuildEndRules::GateWatch  gate;
		std::uint32_t             raised = 0;
		std::uint32_t             opened = 0;
		std::uint32_t             given = 0;
		std::uint32_t             counted = 0;
		std::uint32_t             gates = 0;
		std::string               water = "none";  // as last seen
		std::optional<std::int32_t> walked;        // the walks counted here, as last seen

		// The engine's word of a package begun, ended or changed, as its script machine reads it (1.7.104 +9DDD80).
		struct PackageEvent
		{
			RE::NiPointer<RE::TESObjectREFR> actor;    // 00
			RE::FormID                       package;  // 08
			std::int32_t                     type;     // 0C: 0 begun, 1 ended, 2 changed
		};
		static_assert(sizeof(PackageEvent) == 0x10);

		class PackageSink final : public RE::BSTEventSink<RE::TESPackageEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::TESPackageEvent* a_event, RE::BSTEventSource<RE::TESPackageEvent>*) override
			{
				const auto event = reinterpret_cast<const PackageEvent*>(a_event);
				if (event && event->type == 1 && event->actor && std::ranges::find(GuildEndRules::WALK_PACKAGES, event->package) != GuildEndRules::WALK_PACKAGES.end()) {
					SKSE::GetTaskInterface()->AddTask([who = event->actor->GetFormID(), package = event->package] {
						const auto actor = RE::TESForm::LookupByID<RE::Actor>(who);
						logs::info("GuildEnd: the walk of {:08X} ended here (package {:08X}), {}", who, package, actor && NpcSync::OthersCopy(actor) ? "a friend's copy" : "our own to run");
					});
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		PackageSink packages;

		bool Done(std::string_view a_quest, std::uint16_t a_stage)
		{
			const auto stages = QuestSync::StagesHere(a_quest, a_stage, 0);
			return stages && stages->first;
		}

		bool AnyDone(std::string_view a_quest, const auto& a_stages)
		{
			return std::ranges::any_of(a_stages, [&](std::uint16_t a_stage) { return Done(a_quest, a_stage); });
		}

		RE::TESObjectREFR* Ref(std::uint32_t a_id) { return RE::TESForm::LookupByID<RE::TESObjectREFR>(a_id); }

		// A script bound to a form, and its own variables: an auto property's is "::Name_var".
		RE::BSTSmartPointer<RE::BSScript::Object> ScriptOf(const RE::TESForm* a_form, const char* a_script)
		{
			const auto                                vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			const auto                                policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			const auto                                handle = a_form && policy ? policy->GetHandleForObject(a_form->GetFormType(), a_form) : 0;
			RE::BSTSmartPointer<RE::BSScript::Object> out;
			if (!a_form || !policy || handle == policy->EmptyHandle() || !vm->FindBoundObject(handle, a_script, out)) {
				out.reset();
			}
			return out;
		}

		const RE::BSScript::Variable* ValueOf(const RE::BSTSmartPointer<RE::BSScript::Object>& a_script, const char* a_name)
		{
			return a_script ? a_script->GetVariable(RE::BSFixedString{ std::format("::{}_var", a_name).c_str() }) : nullptr;
		}

		std::optional<std::int32_t> NumberOf(const RE::BSTSmartPointer<RE::BSScript::Object>& a_script, const char* a_name)
		{
			const auto value = ValueOf(a_script, a_name);
			return value && value->IsInt() ? std::optional{ value->GetSInt() } : std::nullopt;
		}

		// Set at once, in the variable itself: a property set through the script engine reads so at a later look only, and a save made
		// before that would hold the pieces without the word that they were given. True: it reads so now.
		bool SetNumber(const RE::BSTSmartPointer<RE::BSScript::Object>& a_script, const char* a_name, std::int32_t a_value)
		{
			const auto value = a_script ? a_script->GetVariable(RE::BSFixedString{ std::format("::{}_var", a_name).c_str() }) : nullptr;
			if (!value || !value->IsInt()) {
				return false;
			}
			value->SetSInt(a_value);
			return NumberOf(a_script, a_name) == a_value;
		}

		void LookAtFlood(const RE::PlayerCharacter* a_player)
		{
			GuildEndRules::Flood seen;
			const auto           cell = a_player->GetParentCell();
			const auto           plane = cell && cell->GetFormID() == GuildEndRules::HALL && cell->IsAttached() ? Ref(GuildEndRules::WATER) : nullptr;
			const auto           top = plane ? Ref(GuildEndRules::WATER_TOP) : nullptr;
			const auto           out = plane ? Ref(GuildEndRules::WATER_OUT) : nullptr;
			const auto           rocks = plane ? Ref(GuildEndRules::ROCKS) : nullptr;
			if (top && out && rocks) {
				seen = { .here = true, .due = AnyDone(GuildEndRules::BLIND, GuildEndRules::FLOODS), .taken = AnyDone(GuildEndRules::BLIND, GuildEndRules::OPENS), .shut = !rocks->IsDisabled(),
					.at = plane->GetPositionZ(), .out = out->GetPositionZ(), .top = top->GetPositionZ() };
				water = std::format("{:.0f}", seen.at);
			}
			const auto does = flood.Look(seen);
			if (does == Does::kNothing || QuestMends::Stands(GuildEndRules::FLOOD) != Answer::kStands) {
				return;
			}
			auto script = ScriptOf(Ref(GuildEndRules::WATER_MAKER), GuildEndRules::WATER_SCRIPT);
			if (does == Does::kRaise) {
				const auto speed = ValueOf(script, GuildEndRules::WATER_SPEED);
				if (!speed || !speed->IsFloat() || !(speed->GetFloat() > 0.0f)) {
					return;
				}
				if (plane->IsDisabled()) {
					Keeps::Enable(plane);  // moved once it has stood still again: one switched off can't be
				} else if (Keeps::Rise(plane, seen.top, speed->GetFloat())) {
					++raised;
					logs::info("GuildEnd: the water in the hall stood at {:.0f} with Mercer dead: it rises to {:.0f}, {:.1f} a second", seen.at, seen.top, speed->GetFloat());
				}
				return;
			}
			// as the water's own script opens it
			Keeps::Disable(rocks);
			if (const auto fall = Ref(GuildEndRules::ROCKS_FALL)) {
				Keeps::Activate(fall, Ref(GuildEndRules::WATER_MAKER));
			}
			for (const auto id : { GuildEndRules::SUNLIGHT, GuildEndRules::WAY_OUT }) {
				if (const auto thing = Ref(id); thing && thing->IsDisabled()) {
					Keeps::Enable(thing);
				}
			}
			if (const auto barrier = Ref(GuildEndRules::NPC_BARRIER); barrier && !barrier->IsDisabled()) {
				Keeps::Disable(barrier);
			}
			if (script) {
				RE::BSScript::Variable yes;
				yes.SetBool(true);
				(void)RE::BSScript::Internal::VirtualMachine::GetSingleton()->SetPropertyValue(script, GuildEndRules::ROCKS_DONE, yes);  // else it looks for this for ever
			}
			++opened;
			logs::info("GuildEnd: the rocks are off the way out of the hall: the water stands at {:.0f}, and the quest went on without them", seen.at);
		}

		// A piece is a list, one for each range of levels.
		bool OfList(const RE::TESForm* a_base, const RE::TESForm* a_object)
		{
			const auto list = a_base->As<RE::TESLevItem>();
			return a_object == a_base || (list && std::ranges::any_of(list->entries, [&](const auto& a_entry) { return a_entry.form == a_object; }));
		}

		// Whether our player carries or wears one of these.
		bool Has(RE::PlayerCharacter* a_player, const RE::TESForm* a_base)
		{
			const auto held = a_player->GetInventoryCounts([&](RE::TESBoundObject& a_object) { return OfList(a_base, &a_object); });
			return std::ranges::any_of(held, [](const auto& a_one) { return a_one.second > 0; });
		}

		void LookAtStone(RE::PlayerCharacter* a_player, RE::TESQuest* a_quest)
		{
			const bool past = AnyDone(GuildEndRules::OATH, GuildEndRules::STONE_SHUT);
			auto       script = past ? ScriptOf(a_quest, GuildEndRules::OATH_SCRIPT) : nullptr;
			const auto done = NumberOf(script, GuildEndRules::STONE_DONE);
			const auto ui = RE::UI::GetSingleton();
			const bool free = ui && !ui->IsMenuOpen(RE::DialogueMenu::MENU_NAME) && !a_player->IsInCombat() && !a_player->IsDead();
			if (!stone.Gives(past, done ? std::optional{ *done != 0 } : std::nullopt, free) || QuestMends::Stands(GuildEndRules::STONE) != Answer::kStands) {
				return;
			}
			// First that they had it, in the save's own words, then the pieces: a call the script engine has taken is saved with it
			if (!SetNumber(script, GuildEndRules::STONE_DONE, 1)) {
				return;
			}
			int pieces = 0;
			for (const auto& piece : GuildEndRules::PIECES) {
				const auto base = RE::TESForm::LookupByID(piece.base);
				if (!base || Has(a_player, base)) {
					continue;
				}
				const auto own = a_quest->GetAliasedRef(piece.alias).get();  // what the stone gives; gone with the quest's end
				pieces += (own && OfList(base, own->GetBaseObject()) ? Keeps::HandOver(own.get()) : Keeps::Hand(base, 1, nullptr)) ? 1 : 0;
			}
			++given;
			logs::info("GuildEnd: the Nightingales' armour is given to our player, {} piece(s): the quest is past the stone, which never gave it to them", pieces);
		}

		bool StandsAt(const RE::TESQuest* a_quest, std::uint32_t a_alias, std::uint32_t a_marker)
		{
			const auto who = a_quest->GetAliasedRef(a_alias).get();
			const auto place = Ref(a_marker);
			if (!who || !place || !who->Is3DLoaded() || who->IsDisabled() || who->IsDead() || who->GetParentCell() != place->GetParentCell()) {
				return false;
			}
			return who->GetPosition().GetSquaredDistance(place->GetPosition()) <= GuildEndRules::AT_PLACE * GuildEndRules::AT_PLACE;
		}

		void LookAtWalks(const RE::TESQuest* a_quest)
		{
			const auto stages = QuestSync::StagesHere(GuildEndRules::OATH, 0, 0);
			const auto walk = stages && stages->running ? GuildEndRules::WalkAt(stages->current) : nullptr;
			const bool there = walk && StandsAt(a_quest, GuildEndRules::KARLIAH, walk->karliah) && StandsAt(a_quest, GuildEndRules::BRYNJOLF, walk->brynjolf);
			auto       script = walk ? ScriptOf(a_quest, GuildEndRules::OATH_SCRIPT) : nullptr;
			const auto count = walk ? NumberOf(script, walk->counts) : std::nullopt;
			if (count != walked) {
				walked = count;
				if (count) {
					logs::info("GuildEnd: {} walk(s) counted here at {} {}", *count, GuildEndRules::OATH, walk->at);
				}
			}
			if (!walks.Counts(walk, there, count) || QuestMends::Stands(GuildEndRules::OATH_OWN) != Answer::kStands) {
				return;
			}
			if (walk->calls ? Keeps::Call(script, walk->calls) : SetNumber(script, walk->counts, 2)) {
				++counted;
				logs::info("GuildEnd: Karliah and Brynjolf both stand where {} {} waits for them, and {} walk(s) ended in our game: both are counted", GuildEndRules::OATH, walk->at, *count);
			}
		}

		void LookAtGate(const RE::PlayerCharacter* a_player)
		{
			const auto stages = QuestSync::StagesHere(GuildEndRules::OATH, GuildEndRules::GATE_OPENS, 0);
			const auto cell = a_player ? a_player->GetParentCell() : nullptr;
			const bool here = cell && cell->GetFormID() == GuildEndRules::OATH_HALL;
			const auto thing = here ? Ref(GuildEndRules::GATE) : nullptr;
			auto       script = thing && thing->Is3DLoaded() ? ScriptOf(thing, GuildEndRules::GATE_SCRIPT) : nullptr;
			const auto open = script ? script->GetVariable(RE::BSFixedString{ std::format("::{}_var", GuildEndRules::GATE_OPEN).c_str() }) : nullptr;
			if (!gate.Opens(stages && stages->running && stages->first, here, open && open->IsBool() ? std::optional{ open->GetBool() } : std::nullopt) ||
				QuestMends::Stands(GuildEndRules::GATE_OWN) != Answer::kStands) {
				return;
			}
			if (Keeps::Call(script, GuildEndRules::GATE_CALL, true)) {
				++gates;
				logs::info("GuildEnd: the gate to the oath stood shut with {} {} done, as Karliah pulled its bar in a friend's game: it opens", GuildEndRules::OATH, GuildEndRules::GATE_OPENS);
			}
		}
	}

	void Install()
	{
		if (const auto events = RE::ScriptEventSourceHolder::GetSingleton()) {
			events->AddEventSink<RE::TESPackageEvent>(&packages);
		}
	}

	void Frame()
	{
		const auto now = Clock::now();
		const auto ui = RE::UI::GetSingleton();
		if (now - looked < LOOK_EVERY || !LocalPlayer::InWorld() || (ui && ui->GameIsPaused())) {
			return;
		}
		looked = now;
		const auto player = RE::PlayerCharacter::GetSingleton();
		LookAtFlood(player);
		if (const auto quest = RE::TESForm::LookupByEditorID<RE::TESQuest>(GuildEndRules::OATH)) {
			LookAtStone(player, quest);
			LookAtWalks(quest);
		}
		LookAtGate(player);
	}

	void ForgetWorld()
	{
		looked = {};
		flood = {};
		stone = {};
		walks = {};
		walked.reset();
		gate = {};
		water = "none";
	}

	std::string Describe()
	{
		return std::format("water={} raised={} opened={} armour={} walks={} gates={}", water, raised, opened, given, counted, gates);
	}
}
