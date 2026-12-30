#include "game/Apocrypha.h"

#include "ActionLog.h"
#include "Numbers.h"
#include "game/ApocryphaRules.h"
#include "game/LocalPlayer.h"
#include "game/NpcSync.h"
#include "game/QuestFlags.h"
#include "game/QuestSync.h"

#include <algorithm>
#include <format>
#include <vector>

#undef GetObject  // Windows' macro; a script variable's member is meant

namespace Apocrypha
{
	namespace
	{
		using namespace ApocryphaRules;
		using namespace RE::BSScript;

		constexpr const char* PLUGIN = "Dragonborn.esm";
		constexpr RE::FormID  LOCATION = 0x016E2B;     // DLC2ApocryphaLocation, over every part of it but the open one
		constexpr RE::FormID  WORLD = 0x01C0B2;        // DLC2ApocryphaWorld, with his summit; the game's own scripts ask for both
		constexpr RE::FormID  SUMMIT = 0x03A1E7;       // DLC2ApocrypaMiraaksTowerLocation, the sixteen cells about him
		constexpr RE::FormID  WAY_HOME = 0x016E23;     // the marker the Black Books' script puts where their reader stands
		constexpr RE::FormID  MARKERS = 0x016E1E;      // the cell it lies in till then, with no way out
		constexpr RE::FormID  OUTSIDE = 0x019AC9;      // where a fast travel to Raven Rock ends
		constexpr RE::FormID  FIGHT_QUEST = 0x0179D7;  // DLC2MQ06
		constexpr RE::FormID  DEATH_SCENE = 0x029A5E;  // DLC2MQ06MiraakDeathScene
		constexpr RE::FormID  STOLEN = 0x0200E0;       // DLC2SoulStealCount
		constexpr const char* FIGHT_SCRIPT = "DLC2MQ06MiraakBossBattle";
		constexpr RE::FormID  BOOKS_QUEST = 0x016E21;  // DLC2BookDungeonController
		constexpr const char* READER_SCRIPT = "DLC2BookDungeonPlayerAliasScript";  // on the alias that holds the reader
		constexpr RE::FormID  HIS_BOOK = 0x02C583;     // DLC2BlackBook01RefDATA, the one his altar's book reads its settings from
		constexpr const char* BOOK_SCRIPT = "DLC2BlackBookScript";
		constexpr const char* GIVES_BACK = "ReenableControls";
		constexpr auto        LOOK_EVERY = 500ms;

		Count             count;
		Souls             souls;
		Reader            reader;
		Shut              shut;
		WayHome           wayHome;
		Clock::time_point looked{};
		std::uint32_t     mended = 0;
		std::uint32_t     given = 0;
		std::uint32_t     held = 0;
		std::uint32_t     homes = 0;
		std::uint32_t     sent = 0;

		// Where our player last stood outside Apocrypha, in this world and since it was loaded.
		struct Stood
		{
			RE::FormID   cell = 0;   // inside
			RE::FormID   world = 0;  // outside
			RE::NiPoint3 at;
			RE::NiPoint3 angle;
		};
		std::optional<Stood> stood;

		template <class T>
		T* FormOf(RE::FormID a_local)
		{
			const auto data = RE::TESDataHandler::GetSingleton();
			return data ? data->LookupForm<T>(a_local, PLUGIN) : nullptr;
		}

		// As the game's own scripts ask it.
		bool There(RE::PlayerCharacter* a_player)
		{
			const auto world = FormOf<RE::TESWorldSpace>(WORLD);
			if (!a_player || !world) {
				return false;
			}
			if (a_player->GetWorldspace() == world) {
				return true;
			}
			const auto whole = FormOf<RE::BGSLocation>(LOCATION);
			for (auto at = a_player->GetCurrentLocation(); at && whole; at = at->parentLoc) {
				if (at == whole) {
					return true;
				}
			}
			return false;
		}

		// His summit, all of it: its cells lie in a location of their own.
		bool AtSummit(const RE::PlayerCharacter* a_player)
		{
			const auto summit = FormOf<RE::BGSLocation>(SUMMIT);
			return a_player && summit && a_player->GetCurrentLocation() == summit;
		}

		// On a dragon's back, as the ride's own scene asks it (IsOnFlyingMount, +332D70, +6ABB10): the mount the engine has our player
		// on, and its race flies.
		bool OnFlyingMount(RE::PlayerCharacter* a_player)
		{
			RE::NiPointer<RE::Actor> mount;
			const auto               race = a_player && a_player->GetMount(mount) && mount ? mount->GetRace() : nullptr;
			return race && race->data.flags.all(RE::RACE_DATA::Flag::kFlies);
		}

		// A script on one of a quest's aliases.
		struct Bound
		{
			RE::BSTSmartPointer<Object> script;
			RE::BGSRefAlias*            alias = nullptr;
			RE::VMHandle                handle = 0;
		};
		Bound BoundOf(RE::TESQuest* a_quest, const char* a_script)
		{
			Bound      out;
			const auto vm = Internal::VirtualMachine::GetSingleton();
			const auto policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			if (!a_quest || !policy) {
				return out;
			}
			std::vector<RE::BGSBaseAlias*> aliases;
			{
				RE::BSReadLockGuard reading{ a_quest->aliasAccessLock };
				aliases.assign(a_quest->aliases.begin(), a_quest->aliases.end());
			}
			for (const auto alias : aliases) {
				if (!alias || alias->GetVMTypeID() != RE::BGSRefAlias::VMTYPEID) {
					continue;
				}
				const auto handle = policy->GetHandleForObject(alias->GetVMTypeID(), alias);
				if (handle != policy->EmptyHandle() && vm->FindBoundObject(handle, a_script, out.script) && out.script) {
					out.handle = handle;
					out.alias = static_cast<RE::BGSRefAlias*>(alias);
					return out;
				}
			}
			out.script.reset();
			return out;
		}

		Bound FightOf(RE::TESQuest* a_quest) { return BoundOf(a_quest, FIGHT_SCRIPT); }

		// The dragon a property of his script names.
		RE::Actor* DragonOf(const Object& a_script, std::size_t a_n)
		{
			const auto value = a_script.GetVariable(RE::BSFixedString{ std::format("::Dragon{}_var", a_n + 1).c_str() });  // an auto property's own variable
			const auto alias = value && value->IsObject() && value->GetObject() ? value->Unpack<RE::BGSRefAlias*>() : nullptr;
			return alias ? alias->GetActorReference() : nullptr;
		}

		std::optional<std::uint32_t> CountedOf(const Object& a_script)
		{
			const auto value = a_script.GetVariable("::totalDragonsKilled_var");
			return value && value->IsInt() ? std::optional{ static_cast<std::uint32_t>(std::max(value->GetSInt(), 0)) } : std::nullopt;
		}

		std::array<bool, DRAGONS> DeadOf(const Object& a_script)
		{
			std::array<bool, DRAGONS> out{};
			for (std::size_t i = 0; i < DRAGONS; ++i) {
				const auto dragon = DragonOf(a_script, i);
				out[i] = dragon && dragon->IsDead();
			}
			return out;
		}

		void LookCount(Bound& a_fight)
		{
			const auto counted = CountedOf(*a_fight.script);
			if (!counted) {
				return;
			}
			const auto dead = DeadOf(*a_fight.script);
			const auto to = count.Look(*counted, static_cast<std::uint32_t>(std::ranges::count(dead, true)), Clock::now());
			if (!to) {
				return;
			}
			const auto vm = Internal::VirtualMachine::GetSingleton();
			Variable   number;
			number.SetSInt(static_cast<std::int32_t>(*to));
			bool did = vm->SetPropertyValue(a_fight.script, "totalDragonsKilled", number);  // as Traps does it
			for (std::size_t i = 0; i < DRAGONS; ++i) {
				if (dead[i]) {  // else his script would look for the dead one to drink from
					Variable yes;
					yes.SetBool(true);
					did = vm->SetPropertyValue(a_fight.script, std::format("Dragon{}isDead", i + 1).c_str(), yes) && did;
				}
			}
			++mended;
			logs::info("Apocrypha: Miraak's script here counted {} dragons, and {} are dead: put right{}", *counted, *to, did ? "" : " (the script machine refused a part of it)");
		}

		// His script put at its end, as GotoState does it. Its own flag first: its once-a-second look would leave that state again.
		void EndScript(Bound& a_fight)
		{
			const auto vm = Internal::VirtualMachine::GetSingleton();
			Variable   yes;
			yes.SetBool(true);
			(void)vm->SetPropertyValue(a_fight.script, "runningMiraakDeathEvent", yes);
			RE::BSTSmartPointer<IStackCallbackFunctor> none;
			(void)vm->DispatchMethodCall2(a_fight.handle, FIGHT_SCRIPT, "GotoState", RE::MakeFunctionArguments(RE::BSFixedString{ "done" }), none);
		}

		void Pay(RE::PlayerCharacter* a_player)
		{
			const auto stolen = FormOf<RE::TESGlobal>(STOLEN);
			const auto due = SoulsDue(stolen ? stolen->value : 0.0f, static_cast<std::uint32_t>(DRAGONS));  // he dies at three, no less
			ActionLog::Did("dragon souls", a_player);
			// as his script does it for its own player: Papyrus' ModActorValue (+A01320, ID 54721) is the permanent modifier (0)
			a_player->AsActorValueOwner()->ModActorValue(RE::ACTOR_VALUE_MODIFIER::kPermanent, RE::ActorValue::kDragonSouls, Numbers::Or(static_cast<float>(due), 0.0f, "dragon souls"));
			given += due;
			logs::info("Apocrypha: Miraak died by a friend's game's script, and our player was in the fight: they get their {} dragon souls", due);
		}

		RE::BSTSmartPointer<Object> BookOf()
		{
			RE::BSTSmartPointer<Object> script;
			const auto                  book = FormOf<RE::TESObjectREFR>(HIS_BOOK);
			const auto                  vm = Internal::VirtualMachine::GetSingleton();
			const auto                  policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			const auto                  handle = book && policy ? policy->GetHandleForObject(book->GetFormType(), book) : 0;
			if (!policy || handle == policy->EmptyHandle() || !vm->FindBoundObject(handle, BOOK_SCRIPT, script)) {
				script.reset();
			}
			return script;
		}
		std::optional<bool> GivesBack(const RE::BSTSmartPointer<Object>& a_book)
		{
			const auto value = a_book ? a_book->GetVariable(RE::BSFixedString{ std::format("::{}_var", GIVES_BACK).c_str() }) : nullptr;
			return value && value->IsBool() ? std::optional{ value->GetBool() } : std::nullopt;
		}

		// In a session or not: the way home may be taken after it.
		void LookBook(RE::PlayerCharacter* a_player)
		{
			const auto stages = QuestSync::StagesHere(QUEST, RISES, RISES);
			if (!stages || !stages->first || !There(a_player)) {
				return;
			}
			auto book = BookOf();  // (the script machine takes it by plain reference)
			if (!TellsBook(true, stages->first, GivesBack(book).value_or(true))) {
				return;
			}
			Variable yes;
			yes.SetBool(true);
			const bool did = Internal::VirtualMachine::GetSingleton()->SetPropertyValue(book, GIVES_BACK, yes);
			logs::info("Apocrypha: the book on Miraak's summit was never told to give its reader's controls back: told now{}", did ? "" : " (the script machine refused)");
		}

		// Our player is in Apocrypha and came by no book: the books' quest is told who its reader is, as it tells itself. Running or not:
		// the game begins that quest as its player first comes to Solstheim, where a friend's guest may never have been, and Miraak's own
		// quest names the reader without asking either.
		void LookReader(RE::PlayerCharacter* a_player, bool a_session, bool a_paused, bool a_scripted)
		{
			const auto quest = FormOf<RE::TESQuest>(BOOKS_QUEST);
			const bool there = There(a_player);
			if (!quest) {
				return;
			}
			const auto ride = QuestSync::StagesHere(QUEST, RIDES, RISES);
			const auto fight = QuestSync::StagesHere(QUEST, FIGHT, RISES);
			const bool flying = OnFlyingMount(a_player);
			const bool leftOut = ride && fight && ReaderLeftOut(AtSummit(a_player), ride->first, fight->first, ride->second, flying);
			const auto bound = BoundOf(quest, READER_SCRIPT);
			const auto now = Clock::now();
			const bool rides = ride && RidesAlone(a_session, a_player && a_player->GetWorldspace() && a_player->GetWorldspace() == FormOf<RE::TESWorldSpace>(WORLD), ride->first, ride->second, flying);
			const auto ask = bound.alias ? reader.Look(there, bound.alias->GetReference() != nullptr, leftOut, now, a_paused, a_scripted, rides) : Hold::kNothing;
			if (ask == Hold::kNothing) {
				return;
			}
			const auto vm = Internal::VirtualMachine::GetSingleton();
			RE::BSTSmartPointer<IStackCallbackFunctor> none;
			bool did = false;
			if (ask == Hold::kHold) {
				++held;
				did = vm->DispatchMethodCall2(bound.handle, READER_SCRIPT, "ForceRefTo", RE::MakeFunctionArguments(static_cast<RE::TESObjectREFR*>(a_player)), none);
			} else {
				did = vm->DispatchMethodCall2(bound.handle, READER_SCRIPT, "Clear", RE::MakeFunctionArguments(), none);
			}
			logs::info("Apocrypha: {}{}", ask == Hold::kHold ? "our player is here, and the books' quest holds no reader: it is told to send them home" :
				!there ? "our player left by no book: the books' quest lets go of them" : "the fight with Miraak is on: the books' quest takes nobody home from his summit",
				did ? "" : " (the script machine refused)");
		}

		bool AmongMarkers(const RE::TESObjectREFR* a_ref)
		{
			const auto cell = a_ref ? a_ref->GetParentCell() : nullptr;
			return cell && cell == FormOf<RE::TESObjectCELL>(MARKERS);
		}

		// The engine's move of a reference to a spot (+A5D370, as Bring.cpp and CellKeep.cpp call it): outside, with no cell, it finds the one under the
		// spot itself, loaded or not (+2F1E50).
		void PutAt(RE::TESObjectREFR* a_ref, const Stood& a_spot)
		{
			using func_t = void(RE::TESObjectREFR*, const RE::ObjectRefHandle&, RE::TESObjectCELL*, RE::TESWorldSpace*, const RE::NiPoint3&, const RE::NiPoint3&);
			static REL::Relocation<func_t> func{ RELOCATION_ID(56227, 56626) };  // +A5D370; SE +9AE5C0
			const auto world = a_spot.world ? RE::TESForm::LookupByID<RE::TESWorldSpace>(a_spot.world) : nullptr;
			const auto cell = a_spot.world ? nullptr : RE::TESForm::LookupByID<RE::TESObjectCELL>(a_spot.cell);
			func(a_ref, RE::ObjectRefHandle{}, cell, world, Numbers::Point(a_spot.at, a_ref->GetPosition(), "a Black Book's way home"), Numbers::Turn(a_spot.angle, RE::NiPoint3{}, "the way a Black Book's way home faces"));
		}

		// A way home that leads into the cell of markers, and whoever stands in it (ApocryphaRules::WayHome): in a session or not, so a save made
		// so comes right by itself.
		void LookWayHome(RE::PlayerCharacter* a_player, bool a_paused, bool a_scripted)
		{
			const auto marker = FormOf<RE::TESObjectREFR>(WAY_HOME);
			const auto cell = a_player ? a_player->GetParentCell() : nullptr;
			if (!marker || !cell) {
				return;
			}
			const Place at{ .there = There(a_player), .amongMarkers = AmongMarkers(a_player), .homeAmong = AmongMarkers(marker), .scripted = a_scripted, .halted = a_paused || a_player->GetCurrentScene() };
			if (!at.there && !at.amongMarkers && !a_paused && !a_scripted && !a_player->IsInMidair() && !OnFlyingMount(a_player)) {
				const auto world = a_player->GetWorldspace();
				stood = Stood{ .cell = cell->GetFormID(), .world = world ? world->GetFormID() : 0, .at = a_player->GetPosition(), .angle = a_player->GetAngle() };
			}
			switch (wayHome.Look(at, Clock::now())) {
			case Mend::kMarker: {
				const auto outside = FormOf<RE::TESObjectREFR>(OUTSIDE);
				if (!stood && !outside) {
					return;
				}
				ActionLog::Did("move to a reference", marker);
				if (stood) {
					PutAt(marker, *stood);
				} else {
					marker->MoveTo(outside);
				}
				++homes;
				logs::info("Apocrypha: the Black Books' way home led into the cell of markers, which has no way out: put {}", stood ? "where our player last stood outside" : "at Raven Rock");
				break;
			}
			case Mend::kPlayer:
				ActionLog::Did("move to a reference", a_player);
				a_player->MoveTo(marker);  // as the books' script sends its reader home
				++sent;
				logs::info("Apocrypha: our player stood in the cell of markers, which has no way out: sent where the way home leads");
				break;
			case Mend::kNothing:
				break;
			}
		}

		// Our player on the summit, him at his end, and his book not risen: in a session or not.
		void LookShut(RE::PlayerCharacter* a_player, const RE::TESQuest* a_quest, const Bound& a_fight)
		{
			const auto ui = RE::UI::GetSingleton();
			const auto falls = QuestSync::StagesHere(QUEST, FALLS, RISES);
			const auto ends = QuestSync::StagesHere(QUEST, DIES, RISES);
			const auto scene = FormOf<RE::BGSScene>(DEATH_SCENE);
			const auto him = a_fight.alias ? a_fight.alias->GetActorReference() : nullptr;
			const auto end = !falls || !ends || !QuestFlags::Runs(*a_quest) ? End::kNot : ends->first || (him && him->IsDead()) ? End::kOver : falls->first ? End::kFallen : End::kNot;
			const auto phase = scene && scene->isPlaying ? static_cast<std::int32_t>(scene->currentPhaseIndex) : Shut::NO_SCENE;
			// His place and his seat's state: a scene that waits for him to sit down is given up sooner (ApocryphaRules::Stands).
			Sitter              he{ .phase = phase };
			std::optional<Spot> stands;
			if (him) {
				const auto state = him->AsActorState();
				he.ours = !NpcSync::OthersCopy(him);
				he.loaded = him->Is3DLoaded();
				he.dead = him->IsDead();
				he.sit = state ? static_cast<std::uint32_t>(state->GetSitSleepState()) : 0;
				if (Stands(he)) {
					const auto at = him->GetPosition();
					stands = Spot{ at.x, at.y, at.z };
				}
			}
			if (shut.Look(AtSummit(a_player), end, phase, ends && ends->second, ui && ui->GameIsPaused(), Clock::now(), stands)) {
				const bool did = QuestSync::SetStageHere(QUEST, RISES);
				const auto at = him ? him->GetPosition() : RE::NiPoint3{};
				const auto package = him ? him->GetCurrentPackage() : nullptr;
				logs::info("Apocrypha: Miraak is at his end and his book did not rise here: stage {} is set for our player's way home{} (his scene's step {}; he is {} at ({:.0f},{:.0f},{:.0f}), sit state {}, package {:08X})", RISES,
					did ? "" : " (the game refused)", phase, !him ? "not here" : he.dead ? "dead" : he.ours ? "run here" : "a copy", at.x, at.y, at.z, he.sit, package ? package->GetFormID() : 0u);
			}
		}

		void Look(bool a_session)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto quest = FormOf<RE::TESQuest>(FIGHT_QUEST);
			const auto stages = quest && player ? QuestSync::StagesHere(QUEST, FIGHT, DIES) : std::nullopt;
			if (!stages || !stages->first) {
				count.Forget();
				shut.Forget();
				if (stages && a_session) {
					(void)souls.Look(false, stages->second, false, Script::kNone);
				}
				return;
			}
			auto       fight = FightOf(quest);
			const auto state = ScriptOf(static_cast<bool>(fight.script), fight.script && !fight.script->currentState.empty() ? std::string_view{ fight.script->currentState.c_str() } : std::string_view{});
			if (fight.script && !stages->second && state == Script::kFight) {
				LookCount(fight);
			}
			LookShut(player, quest, fight);
			if (!a_session) {
				return;
			}
			switch (souls.Look(stages->first, stages->second, There(player), state)) {
			case Do::kEnd:
				EndScript(fight);
				break;
			case Do::kPay:
				Pay(player);
				break;
			case Do::kNothing:
				break;
			}
		}
	}

	void Frame(bool a_session)
	{
		const auto now = Clock::now();
		if (now - looked < LOOK_EVERY || !LocalPlayer::InWorld()) {
			return;
		}
		looked = now;
		Look(a_session);
		LookBook(RE::PlayerCharacter::GetSingleton());
		const auto player = RE::PlayerCharacter::GetSingleton();
		const auto ui = RE::UI::GetSingleton();
		const auto controls = RE::ControlMap::GetSingleton();
		const bool paused = ui && ui->GameIsPaused();
		const bool scripted = controls && !controls->IsMovementControlsEnabled();
		LookWayHome(player, paused, scripted);
		LookReader(player, a_session, paused, scripted);
	}

	void Clear()
	{
		souls.Clear();
		reader.Forget();
	}

	void ForgetWorld()
	{
		count.Forget();
		shut.Forget();
		souls.NewWorld();
		reader.Forget();
		wayHome.Forget();
		stood.reset();
	}

	bool WaitsTillLeft(std::string_view a_quest, std::uint16_t a_stage)
	{
		return ApocryphaRules::WaitsTillLeft(a_quest, a_stage, true) && There(RE::PlayerCharacter::GetSingleton());
	}

	void BeforeMove()
	{
		const auto player = RE::PlayerCharacter::GetSingleton();
		const auto marker = FormOf<RE::TESObjectREFR>(WAY_HOME);
		if (!player || !player->GetParentCell() || !marker || !PlacesWayHome(There(player), AmongMarkers(player))) {
			return;
		}
		ActionLog::Did("move to a reference", marker);
		marker->MoveTo(player);  // the book's script does this as its reader goes in
	}

	std::string Command(std::string_view)
	{
		const auto player = RE::PlayerCharacter::GetSingleton();
		const auto marker = FormOf<RE::TESObjectREFR>(WAY_HOME);
		const auto cell = marker ? marker->GetParentCell() : nullptr;
		const auto world = marker ? marker->GetWorldspace() : nullptr;
		const auto fight = FightOf(FormOf<RE::TESQuest>(FIGHT_QUEST));
		const auto books = BoundOf(FormOf<RE::TESQuest>(BOOKS_QUEST), READER_SCRIPT);
		const auto dead = fight.script ? DeadOf(*fight.script) : std::array<bool, DRAGONS>{};
		const auto counted = fight.script ? CountedOf(*fight.script) : std::nullopt;
		const auto frees = GivesBack(BookOf());
		return std::format("there={} home={:08X}/{:08X} reader={} dead={} counted={} state={} fought={} paid={} mended={} homes={} sent={} frees={} souls={} held={}", There(player) ? 1 : 0, cell ? cell->GetFormID() : 0,
			world ? world->GetFormID() : 0, books.alias && books.alias->GetReference() ? 1 : 0, std::ranges::count(dead, true), counted ? static_cast<int>(*counted) : -1,
			!fight.script ? "none" : fight.script->currentState.empty() ? "-" : fight.script->currentState.c_str(), souls.Fought() ? 1 : 0, souls.Paid() ? 1 : 0, mended, homes, sent, frees ? static_cast<int>(*frees) : -1, given, held);
	}
}
