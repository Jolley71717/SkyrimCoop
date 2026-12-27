#include "game/Dragons.h"

#include "ActionLog.h"
#include "DevLine.h"
#include "Numbers.h"
#include "game/Console.h"
#include "game/DragonRules.h"
#include "game/LocalPlayer.h"
#include "game/NpcSync.h"
#include "game/PuzzleRules.h"
#include "game/QuestFlags.h"

#include <algorithm>
#include <charconv>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <utility>

#undef GetObject  // the Windows headers' macro, over a script variable's own

namespace Dragons
{
	namespace
	{
		using Clock = DragonRules::Clock;
		using namespace std::chrono_literals;

		// The day the next dragon may come at the earliest, against GameDaysPassed: the game's own global WINextDragon, which
		// its Story Manager's node of random dragon quests asks and WIFunctionsScript.updateWIDragonTimer moves.
		constexpr RE::FormID WI_NEXT_DRAGON = 0x000E518E;
		// What that timer puts it off by: the global WIWaitDragon, and more once the quest MQ305 is completed.
		constexpr RE::FormID WI_WAIT_DRAGON = 0x000E518F;
		constexpr RE::FormID MQ305 = 0x00046EF2;
		// Our quests and dragons are looked at this often.
		constexpr auto LOOK_EVERY = 500ms;
		// How far from its dragon a mound is looked for: the dragon lies in it.
		constexpr float MOUND_WITHIN = 3000.0f;
		constexpr auto  MOUND_SCRIPT = "FXDragonMoundSCRIPT";
		// Others' attacks remembered, for the developer channel.
		constexpr std::size_t MAX_THEIRS = 64;

		struct Ours
		{
			Protocol::DragonAttack attack;
			RE::ActorHandle        dragon;
			Clock::time_point      began{};
			bool                   pretended = false;  // a lane's: its quest does not run
		};

		bool                                             active = false;
		std::uint32_t                                    ourId = 0;
		std::vector<RE::TESQuest*>                       senders;  // the quests a Story Manager starts that could send one
		std::vector<Ours>                                ours;
		std::vector<Protocol::DragonAttack>              theirs;
		std::vector<Protocol::DragonAttack>              pretended;  // a lane's, to be said at the next look
		std::vector<Protocol::DragonStandDown>           standDowns;
		std::map<Protocol::NpcKey, DragonRules::Up>      ups;
		std::map<Protocol::NpcKey, DragonRules::Told>    told;        // of the dragons our game runs
		std::map<Protocol::NpcKey, Clock::time_point>    saidRaised;  // of others', out of a mound here
		std::set<RE::FormID>                             before;      // quests that ran already as the world was taken
		DragonRules::Wait                                wait;
		DragonRules::Word                                word;
		std::optional<float>                             heardWait;  // a friend's word, for the next look
		bool                                             settled = false;  // the quests have been looked at since the world was taken
		bool                                             host = false;     // the group's wait starts with the host's
		bool                                             sayWait = false;
		Clock::time_point                                nextLook{};

		struct Counts
		{
			std::uint64_t said = 0, over = 0, heard = 0, stoodDown = 0, stayed = 0;
			std::uint64_t waitSaid = 0, waitHeard = 0, waitPut = 0;
			std::uint64_t upSaid = 0, upHeard = 0, rose = 0, letGo = 0;
		};
		Counts counts;

		RE::TESGlobal* NextDragon() { return RE::TESForm::LookupByID<RE::TESGlobal>(WI_NEXT_DRAGON); }

		// A race that flies, by its data: a mod's dragon counts, and no list of forms is kept.
		bool Flies(RE::Actor* a_actor)
		{
			const auto race = a_actor ? a_actor->GetRace() : nullptr;
			return race && race->data.flags.all(RE::RACE_DATA::Flag::kFlies);
		}

		bool Usable(RE::Actor* a_actor) { return a_actor && !a_actor->IsDeleted() && !a_actor->IsDisabled(); }

		// The quests of the kind that sends random dragons: started by a story event, of no journal type (a journal quest is
		// the group's by its stages, and is never ended from here), with an alias for somebody.
		void FindSenders()
		{
			senders.clear();
			const auto data = RE::TESDataHandler::GetSingleton();
			if (!data) {
				return;
			}
			for (const auto quest : data->GetFormArray<RE::TESQuest>()) {
				if (quest && quest->eventID != RE::QuestEvent::kNone && quest->GetType() == RE::QUEST_DATA::Type::kNone &&
					std::ranges::any_of(quest->aliases, [](const auto a_alias) { return a_alias && a_alias->GetVMTypeID() == RE::BGSRefAlias::VMTYPEID; })) {
					senders.push_back(quest);
				}
			}
		}

		// The living flyer a quest made for itself (an alias that creates its reference). One it only holds is somebody already: a
		// called Odahviing (MQCallDragon), a lair's or a friend's dragon in a quest of a crime or a kill.
		RE::NiPointer<RE::Actor> DragonOf(RE::TESQuest* a_quest)
		{
			for (const auto alias : a_quest->aliases) {
				if (!alias || alias->GetVMTypeID() != RE::BGSRefAlias::VMTYPEID || alias->fillType != RE::BGSBaseAlias::FILL_TYPE::kCreated) {
					continue;
				}
				const auto ref = a_quest->GetAliasedRef(alias->aliasID).get();
				const auto actor = ref ? ref->As<RE::Actor>() : nullptr;
				if (Usable(actor) && !actor->IsDead() && Flies(actor)) {
					return RE::NiPointer<RE::Actor>{ actor };
				}
			}
			return nullptr;
		}

		std::optional<Protocol::DragonAttack> AttackOf(RE::FormID a_quest, RE::Actor* a_dragon)
		{
			const auto key = NpcSync::KeyOf(a_dragon);
			if (!key) {
				return std::nullopt;  // not told yet: at a next look
			}
			const auto world = a_dragon->GetWorldspace();
			return Protocol::DragonAttack{ .player = ourId, .quest = a_quest, .key = *key, .world = world ? world->GetFormID() : 0, .x = a_dragon->GetPositionX(), .y = a_dragon->GetPositionY() };
		}

		// ---- what a quest holds a dragon by ----

		DragonRules::Held HeldBy(RE::Actor* a_dragon)
		{
			const auto state = a_dragon->AsActorState();
			return { .ghost = a_dragon->IsGhost(), .restrained = state && state->GetLifeState() == RE::ACTOR_LIFE_STATE::kRestrained };
		}

		// As Papyrus's SetAllowFlying does it (+A02070, ID 54744): the bit alone. Refusing it, that also sends a flyer in the
		// air to land; the copy's landing is its runner's.
		void MayFly(RE::Actor* a_dragon, bool a_may)
		{
			if (const auto state = a_dragon->AsActorState(); state && (state->actorState2.allowFlying != 0) != a_may) {
				state->actorState2.allowFlying = a_may ? 1 : 0;  // engine-direct: the engine's own raw write of it, +A02070
			}
		}

		void SetGhost(RE::Actor* a_dragon, bool a_ghost)
		{
			using SetGhostFn = void(RE::Actor*, bool);
			static REL::Relocation<SetGhostFn*> setGhost{ REL::RelocationID(36287, 37276) };  // +675770; SE +5D25E0
			setGhost(a_dragon, a_ghost);
		}

		void LetGo(RE::Actor* a_dragon, const DragonRules::Held& a_held)
		{
			if (a_held.ghost) {
				SetGhost(a_dragon, false);
			}
			if (a_held.restrained) {
				a_dragon->SetLifeState(RE::ACTOR_LIFE_STATE::kAlive);  // as Papyrus's SetRestrained(false) (+687B40, ID 37488)
			}
		}

		struct Mound
		{
			RE::TESObjectREFR* ref = nullptr;
			bool               waiting = false;  // its script holds the dragon
			bool               raising = false;  // ... and is letting it out
		};

		// The mound whose script holds a_dragon, if one is near.
		Mound MoundOf(RE::Actor* a_dragon)
		{
			using namespace RE::BSScript;
			Mound      out;
			const auto tes = RE::TES::GetSingleton();
			const auto vm = Internal::VirtualMachine::GetSingleton();
			const auto policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			if (!tes || !policy) {
				return out;
			}
			const auto dragon = policy->GetHandleForObject(a_dragon->GetFormType(), a_dragon);
			tes->ForEachReferenceInRange(a_dragon, MOUND_WITHIN, [&](RE::TESObjectREFR* a_ref) {
				if (!a_ref || a_ref->IsDeleted() || a_ref->As<RE::Actor>()) {
					return RE::BSContainer::ForEachResult::kContinue;
				}
				const auto                  handle = policy->GetHandleForObject(a_ref->GetFormType(), a_ref);
				RE::BSTSmartPointer<Object> object;
				if (handle == policy->EmptyHandle() || !vm->FindBoundObject(handle, MOUND_SCRIPT, object) || !object) {
					return RE::BSContainer::ForEachResult::kContinue;
				}
				const auto held = object->GetVariable("::dragonRef_var");  // an auto property's own variable
				const auto holds = held && held->IsObject() ? held->GetObject() : nullptr;
				if (!holds || holds->GetHandle() != dragon) {
					return RE::BSContainer::ForEachResult::kContinue;
				}
				const std::string_view state{ object->currentState.empty() ? "" : object->currentState.c_str() };
				out = { .ref = a_ref, .waiting = PuzzleRules::Same(state, "waiting"), .raising = PuzzleRules::Same(state, "inProgress") };
				return RE::BSContainer::ForEachResult::kStop;
			});
			return out;
		}

		// One of the mound's script's own functions.
		bool CallMound(RE::TESObjectREFR* a_mound, const char* a_function, RE::BSScript::IFunctionArguments* a_arguments)
		{
			using namespace RE::BSScript;
			const auto vm = Internal::VirtualMachine::GetSingleton();
			const auto policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			if (!policy) {
				return false;
			}
			RE::BSTSmartPointer<IStackCallbackFunctor> none;
			return vm->DispatchMethodCall2(policy->GetHandleForObject(a_mound->GetFormType(), a_mound), MOUND_SCRIPT, a_function, a_arguments, none);
		}

		// The mound's own way of letting its dragon out, which the main quest's scene calls.
		bool Raise(RE::TESObjectREFR* a_mound)
		{
			return CallMound(a_mound, "StartResurrection", RE::MakeFunctionArguments());
		}

		// ---- once a look ----

		void SayAttacks(const SendFn& a_send, Clock::time_point a_now)
		{
			Protocol::DragonAttacks said{ .attacks = std::exchange(pretended, {}) };
			std::erase_if(ours, [&](const Ours& a_ours) {
				const auto dragon = a_ours.dragon.get();
				const auto quest = RE::TESForm::LookupByID<RE::TESQuest>(a_ours.attack.quest);
				const bool on = Usable(dragon.get()) && !dragon->IsDead() && (a_ours.pretended || (quest && QuestFlags::Runs(*quest)));
				if (!on) {
					auto over = a_ours.attack;
					over.over = true;
					said.attacks.push_back(over);
					++counts.over;
				}
				return !on;
			});
			for (const auto quest : senders) {
				// One already on as the world was taken is not new, however late its dragon is known: it is said, and never ended
				// for another's.
				if (!QuestFlags::Runs(*quest)) {
					before.erase(quest->GetFormID());
					continue;
				}
				if (!settled) {
					before.insert(quest->GetFormID());
				}
				if (std::ranges::any_of(ours, [&](const auto& a_ours) { return a_ours.attack.quest == quest->GetFormID(); })) {
					continue;
				}
				const auto dragon = DragonOf(quest);
				const auto attack = dragon ? AttackOf(quest->GetFormID(), dragon.get()) : std::nullopt;
				if (!attack || !attack->key.IsSpawn() || attack->key.spawner != ourId || std::ranges::any_of(ours, [&](const auto& a_ours) { return a_ours.attack.key == attack->key; })) {
					continue;  // a friend's of the same quest: ours is a copy of theirs; or said already, of another quest
				}
				ours.push_back({ .attack = *attack, .dragon = dragon->GetHandle(), .began = before.contains(quest->GetFormID()) ? a_now - 1h : a_now });
				said.attacks.push_back(*attack);
				++counts.said;
				logs::info("Dragons: quest {:08X} of our game sent {:08X}", attack->quest, attack->key.id);
			}
			settled = true;
			for (std::size_t at = 0; at < said.attacks.size(); at += Protocol::MAX_DRAGON_ATTACKS) {
				const auto begin = said.attacks.begin() + static_cast<std::ptrdiff_t>(at);
				const auto count = (std::min)(said.attacks.size() - at, Protocol::MAX_DRAGON_ATTACKS);
				a_send(Protocol::Encode(Protocol::DragonAttacks{ .attacks = { begin, begin + static_cast<std::ptrdiff_t>(count) } }), true);
			}
		}

		void StandDown(const Protocol::DragonStandDown& a_word, Clock::time_point a_now)
		{
			const auto it = std::ranges::find_if(ours, [&](const auto& a_ours) { return a_ours.attack.quest == a_word.quest && a_ours.attack.key == a_word.key; });
			const auto dragon = it != ours.end() ? it->dragon.get() : RE::NiPointer<RE::Actor>{};
			if (!dragon) {
				return;
			}
			if (!DragonRules::MayStandDown(a_now - it->began, dragon->IsInCombat(), dragon->IsDead())) {
				++counts.stayed;
				logs::info("Dragons: {:08X} stays, though player {}'s attack is on here: it is fought already", a_word.key.id, a_word.by);
				return;
			}
			// The quest is stopped as the console does it (+354640: its enabled flag, +3D0390). The game then runs the quest's
			// shutdown stage (+53AD40 calls +3D0BB0), which readies the road's trigger again and deletes the dragon once its cell
			// is let go of; till then it would hunt on, so it is disabled now.
			const auto quest = RE::TESForm::LookupByID<RE::TESQuest>(a_word.quest);
			if (const auto name = quest ? quest->GetFormEditorID() : nullptr; name && *name && QuestFlags::Runs(*quest)) {
				if (const auto why = Console::Run(std::format("stopquest {}", name)); !why.empty()) {
					++counts.stayed;
					logs::warn("Dragons: {} could not be stopped: {}", name, why);
					return;
				}
			}
			ActionLog::Did("disable", dragon);
			dragon->Disable();
			++counts.stoodDown;
			logs::info("Dragons: {:08X} of quest {:08X} is taken back: player {}'s attack is on here", a_word.key.id, a_word.quest, a_word.by);
		}

		// What our own scripts would make the wait now (DragonRules::OwnDays).
		float OwnDays()
		{
			const auto each = RE::TESForm::LookupByID<RE::TESGlobal>(WI_WAIT_DRAGON);
			const auto last = RE::TESForm::LookupByID<RE::TESQuest>(MQ305);
			return DragonRules::OwnDays(each ? each->value : 0.0f, last && last->IsCompleted());
		}

		void KeepWait(const SendFn& a_send, Clock::time_point a_now)
		{
			const auto next = NextDragon();
			const auto each = RE::TESForm::LookupByID<RE::TESGlobal>(WI_WAIT_DRAGON);
			const auto calendar = RE::Calendar::GetSingleton();
			if (!next || !each || !calendar || !calendar->gameDaysPassed) {
				return;
			}
			const float today = calendar->gameDaysPassed->value;
			const float own = OwnDays();
			const bool  moved = wait.Moved(next->value) && DragonRules::OfAttack(next->value - today, each->value);
			const auto  saves = RE::BGSSaveLoadManager::GetSingleton();
			word.Look(today, saves ? saves->currentCharacterID : 0, a_now);
			if (const auto days = std::exchange(heardWait, std::nullopt)) {
				word.Set(*days, own, today, a_now);
			}
			// Papyrus's GlobalVariable.SetValue is this write (+A39EC0).
			if (const auto due = word.Due(next->value, today, own, a_now)) {
				next->value = Numbers::Or(*due, next->value, "the next dragon's day");
				wait.Seen(*due);
				++counts.waitPut;
				return;
			}
			if (!moved && !sayWait) {
				return;
			}
			sayWait = false;
			if (const auto left = DragonRules::DaysLeft(next->value, today)) {
				word.Set(*left, own, today, a_now);
				a_send(Protocol::Encode(Protocol::DragonWait{ .player = ourId, .days = *left }), true);
				++counts.waitSaid;
			}
		}

		void SayUps(const SendFn& a_send, Clock::time_point a_now)
		{
			Protocol::DragonsUp                  said{ .runner = ourId };
			std::set<Protocol::NpcKey>           run;
			const auto full = [&] { return said.dragons.size() >= Protocol::MAX_DRAGONS_UP; };
			for (const auto& [key, held] : NpcSync::RunActors()) {
				const auto actor = held.get();
				if (!Usable(actor) || actor->IsDead() || !Flies(actor)) {
					continue;
				}
				run.insert(key);
				const auto by = HeldBy(actor);
				const bool rising = by.Any() && MoundOf(actor).raising;
				const bool up = DragonRules::SaysUp(actor->IsInCombat(), false, by, rising);
				if (full() || (!up && !told.contains(key))) {
					continue;
				}
				const auto state = actor->AsActorState();
				if (const auto due = told[key].Due(key, up, by.Any(), rising || !state || state->actorState2.allowFlying != 0, a_now)) {
					said.dragons.push_back(*due);
				}
			}
			std::erase_if(told, [&](const auto& a_entry) { return !run.contains(a_entry.first); });
			// The scene that raises a mound's dragon can play here while another game runs the dragon.
			for (const auto& [key, held] : NpcSync::CopyActors()) {
				const auto actor = held.get();
				if (full() || !Usable(actor) || actor->IsDead() || !Flies(actor) || !HeldBy(actor).Any() || !MoundOf(actor).raising) {
					continue;
				}
				if (auto& last = saidRaised[key]; a_now - last >= DragonRules::SAY_EVERY) {
					last = a_now;
					said.dragons.push_back({ .key = key, .raised = true });
				}
			}
			std::erase_if(saidRaised, [&](const auto& a_entry) { return a_now - a_entry.second > 60s; });
			if (!said.dragons.empty()) {
				a_send(Protocol::Encode(said), true);
				counts.upSaid += said.dragons.size();
			}
		}

		void WakeTheirs(Clock::time_point a_now)
		{
			for (auto& [key, up] : ups) {
				const auto dragon = NpcSync::ActorOf(key);
				if (!Usable(dragon.get()) || dragon->IsDead() || !dragon->Is3DLoaded()) {
					continue;
				}
				if (NpcSync::RunnerOf(key) == ourId) {
					up.Ours();
				}
				const auto held = HeldBy(dragon.get());
				const auto mound = held.Any() && up.Asked(a_now) ? MoundOf(dragon.get()) : Mound{};
				switch (up.Next(held, mound.waiting, mound.raising, a_now)) {
				case DragonRules::Wake::kNothing:
					if (const auto may = up.Flight(held, a_now)) {
						MayFly(dragon.get(), *may);
					}
					break;
				case DragonRules::Wake::kRise:
					if (Raise(mound.ref)) {
						++counts.rose;
						logs::info("Dragons: {:08X} is up in a friend's game: the mound {:08X} lets it out here", key.id, mound.ref->GetFormID());
					}
					break;
				case DragonRules::Wake::kLetGo:
					LetGo(dragon.get(), held);
					++counts.letGo;
					logs::info("Dragons: {:08X} is up in its runner's game: let go here (ghost {}, restrained {})", key.id, held.ghost, held.restrained);
					break;
				}
			}
			std::erase_if(ups, [&](const auto& a_entry) { return a_entry.second.Over(a_now); });
		}

		std::optional<std::uint32_t> Id(std::string_view a_word)
		{
			std::uint32_t id = 0;
			const auto    read = std::from_chars(a_word.data(), a_word.data() + a_word.size(), id, 16);
			return read.ec == std::errc{} && read.ptr == a_word.data() + a_word.size() ? std::optional{ id } : std::nullopt;
		}
	}

	void Started(std::uint32_t a_ourId, bool a_host)
	{
		Clear();
		active = true;
		ourId = a_ourId;
		host = sayWait = a_host;
		FindSenders();
	}

	void Frame(const SendFn& a_send)
	{
		const auto now = Clock::now();
		if (!active || now < nextLook || !LocalPlayer::InWorld()) {
			return;
		}
		nextLook = now + LOOK_EVERY;
		for (const auto& stand : std::exchange(standDowns, {})) {
			StandDown(stand, now);
		}
		SayAttacks(a_send, now);
		KeepWait(a_send, now);
		SayUps(a_send, now);
		WakeTheirs(now);
	}

	void Heard(const Protocol::DragonAttacks& a_msg)
	{
		for (const auto& attack : a_msg.attacks) {
			std::erase_if(theirs, [&](const auto& a_on) { return a_on.player == attack.player && a_on.quest == attack.quest && a_on.key == attack.key; });
			if (!attack.over && theirs.size() < MAX_THEIRS) {
				theirs.push_back(attack);
				++counts.heard;
				logs::info("Dragons: player {}'s game sent {:08X} (quest {:08X})", attack.player, attack.key.id, attack.quest);
			}
		}
	}

	void Heard(const Protocol::DragonStandDown& a_msg)
	{
		if (standDowns.size() < MAX_THEIRS) {
			standDowns.push_back(a_msg);
		}
	}

	void Heard(const Protocol::DragonWait& a_msg)
	{
		heardWait = a_msg.days;
		++counts.waitHeard;
	}

	void Heard(const Protocol::DragonsUp& a_msg)
	{
		for (const auto& up : a_msg.dragons) {
			if (!ups.contains(up.key) && ups.size() >= DragonRules::MAX_UPS) {
				continue;
			}
			auto& on = ups[up.key];
			if (up.raised) {
				on.Raised(Clock::now());
			} else {
				on.Heard(up, Clock::now());
			}
			++counts.upHeard;
		}
	}

	void Joined() { sayWait = sayWait || host; }

	void Left(std::uint32_t a_playerId)
	{
		std::erase_if(theirs, [&](const auto& a_on) { return a_on.player == a_playerId; });
	}

	void Clear()
	{
		active = false;
		ourId = 0;
		senders.clear();
		theirs.clear();
		counts = {};
		host = sayWait = false;
		word = {};
		heardWait.reset();
		ForgetWorld();
	}

	void ForgetWorld(bool a_newGame)
	{
		if (a_newGame) {
			heardWait.reset();
			word.Forget();
		}
		// Ours are over in the session as their dragons are gone from this world: SayAttacks says so by their handles.
		if (!active) {
			ours.clear();
			pretended.clear();
		}
		standDowns.clear();
		ups.clear();
		told.clear();
		saidRaised.clear();
		before.clear();
		settled = false;
		wait.Forget();
		word.Loaded(Clock::now());
	}

	std::string Command(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		if (!words.empty()) {
			const auto of = [&](std::size_t a_at) { const auto id = words.size() > a_at ? Id(words[a_at]) : std::nullopt; return id ? RE::TESForm::LookupByID<RE::Actor>(*id) : nullptr; };
			if (words[0] == "hold" && words.size() == 2 && of(1)) {
				SetGhost(of(1), true);
				of(1)->SetLifeState(RE::ACTOR_LIFE_STATE::kRestrained);
				return "held";
			}
			// What the main quest does before anybody comes there: the mound's script then holds its dragon as the cell loads.
			if (const auto mound = words[0] == "home" && words.size() == 2 && Id(words[1]) ? RE::TESForm::LookupByID<RE::TESObjectREFR>(*Id(words[1])) : nullptr) {
				return CallMound(mound, "ChangeState", RE::MakeFunctionArguments(std::int32_t{ 1 })) ? "told" : "error: that mound has no such script";
			}
			if (words[0] == "fly" && words.size() == 3 && of(1)) {
				MayFly(of(1), words[2] == "1");
				return "set";
			}
			if (words[0] == "next" && words.size() == 2) {
				const auto next = NextDragon();
				const auto calendar = RE::Calendar::GetSingleton();
				float      days = 0.0f;
				const auto read = std::from_chars(words[1].data(), words[1].data() + words[1].size(), days);
				if (!next || !calendar || !calendar->gameDaysPassed || read.ec != std::errc{}) {
					return "error: usage: dragons next <days>";
				}
				next->value = Numbers::Or(calendar->gameDaysPassed->value + days, next->value, "the next dragon's day");  // what WIFunctionsScript.updateWIDragonTimer does
				return "set";
			}
			if (words[0] == "pretend" && words.size() == 3 && Id(words[1]) && of(2)) {
				const auto attack = active ? AttackOf(*Id(words[1]), of(2)) : std::nullopt;
				if (!attack) {
					return "error: no session, or the session does not know that dragon yet";
				}
				const auto quest = RE::TESForm::LookupByID<RE::TESQuest>(attack->quest);
				ours.push_back({ .attack = *attack, .dragon = of(2)->GetHandle(), .began = Clock::now(), .pretended = !quest || !QuestFlags::Runs(*quest) });
				pretended.push_back(*attack);
				return std::format("said key={:08X}", attack->key.id);
			}
			return "error: usage: dragons [next <days> | hold <form id> | home <mound id> | fly <form id> 0|1 | pretend <quest id> <form id>]";
		}
		const auto  next = NextDragon();
		const auto  calendar = RE::Calendar::GetSingleton();
		const float today = calendar && calendar->gameDaysPassed ? calendar->gameDaysPassed->value : 0.0f;
		std::string out = std::format("active={} quests={} days={:.2f} own={:.2f} ours={} theirs={} said={} over={} heard={} stoodDown={} stayed={} waitSaid={} waitHeard={} waitPut={} upSaid={} upHeard={} rose={} letGo={}",
			active ? 1 : 0, senders.size(), next ? next->value - today : 0.0f, OwnDays(), ours.size(), theirs.size(), counts.said, counts.over, counts.heard, counts.stoodDown, counts.stayed,
			counts.waitSaid, counts.waitHeard, counts.waitPut, counts.upSaid, counts.upHeard, counts.rose, counts.letGo);
		for (const auto& on : ours) {
			out += std::format(" | ours {:08X} quest={:08X}", on.attack.key.id, on.attack.quest);
		}
		for (const auto& on : theirs) {
			out += std::format(" | player {}'s {:08X} quest={:08X}", on.player, on.key.id, on.quest);
		}
		return out;
	}
}
