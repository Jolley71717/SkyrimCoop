#include "game/Reactions.h"

#include "game/Allies.h"
#include "game/EngineAction.h"
#include "game/Furniture.h"
#include "game/NpcSync.h"
#include "game/Pairs.h"
#include "game/ReactionRules.h"
#include "net/FormsCommand.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <format>
#include <mutex>

namespace Reactions
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		using Kind = ReactionRules::Kind;
		constexpr std::size_t KINDS = static_cast<std::size_t>(Kind::kCount);

		std::atomic<bool> active{ false };
		std::uint32_t     ourId = 0;

		// Set while we play an event on a stand-in or a copy ourselves (Play): the hook on that thread hears it as ours.
		thread_local bool playing = false;

		std::mutex                    lock;  // judge and the counts below it
		ReactionRules::Judge          judge;
		std::atomic<std::uint64_t>    playedHere{ 0 };  // reactions our own play put on a copy or a stand-in (never sent)

		// Main thread.
		ReactionRules::Outbox outbox;
		ReactionRules::Echoes echoes;
		ReactionRules::Gate   gate;
		std::array<std::uint64_t, KINDS> sentByKind{};
		std::uint64_t notCopies = 0;     // judged ours, but on an actor that is no copy of another game's NPC
		std::uint64_t in = 0;            // a friend's reactions that came
		std::array<std::uint64_t, KINDS> playedByKind{};
		std::uint64_t refused = 0;       // the graph turned it away
		std::uint64_t tooSoon = 0;       // the same kind on that NPC within RUNNER_GAP
		std::uint64_t notReactions = 0;  // a name that is no reaction
		std::uint64_t notRun = 0;        // an NPC we do not run (any more)
		std::uint64_t notHere = 0;       // run by us, but not loaded
		std::uint64_t busy = 0;          // dead, in a kill move, or in furniture the engine plays
		std::array<bool, KINDS> toldPlayed{};

		// The engine's stagger done here (Show). Any thread.
		ReactionRules::ActionEvents actionEvents;  // the events the engine's actions can end in: written once, by Install
		std::atomic<std::uint64_t> byName{ 0 };    // reactions that are none of those: played by their event's name
		std::atomic<std::uint64_t> staggers{ 0 };
		std::atomic<std::uint64_t> staggersAlready{ 0 };
		std::atomic<std::uint64_t> staggersCannot{ 0 };
		std::atomic<std::uint64_t> staggersTurnedAway{ 0 };

		std::size_t Index(Kind a_kind) { return static_cast<std::size_t>(a_kind); }

		std::string ByKind(const std::array<std::uint64_t, KINDS>& a_counts)
		{
			std::string out;
			for (std::size_t i = 1; i < KINDS; ++i) {
				if (a_counts[i] != 0) {
					out += std::format("{}{}:{}", out.empty() ? "" : ",", ReactionRules::KindName(static_cast<Kind>(i)), a_counts[i]);
				}
			}
			return out.empty() ? "none" : out;
		}

		const RE::BSFixedString& MagnitudeName()
		{
			static const RE::BSFixedString name{ "staggerMagnitude" };
			return name;
		}

		const RE::BSFixedString& DirectionName()
		{
			static const RE::BSFixedString name{ "staggerDirection" };
			return name;
		}

		// Our player's hits, either way: what makes a copy's reaction ours (ReactionRules::Judge).
		struct HitSink final : RE::BSTEventSink<RE::TESHitEvent>
		{
			RE::BSEventNotifyControl ProcessEvent(const RE::TESHitEvent* a_event, RE::BSTEventSource<RE::TESHitEvent>*) override
			{
				if (!a_event || !active.load(std::memory_order_relaxed)) {
					return RE::BSEventNotifyControl::kContinue;
				}
				const auto target = a_event->target.get();
				const auto cause = a_event->cause.get();
				if (!target || !cause) {
					return RE::BSEventNotifyControl::kContinue;
				}
				const RE::TESObjectREFR* other = cause->IsPlayerRef() ? target : target->IsPlayerRef() ? cause : nullptr;
				// A blow between friends (a friend's companion and our player) does nothing in their game: no stagger goes there.
				if (other && other->IsActor() && !Allies::IsFriends(other->GetFormID())) {
					std::scoped_lock l{ lock };
					judge.Touched(other->GetFormID(), Clock::now());
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		HitSink hitSink;

		// An NPC a friend's reaction is never played on: dead, in a kill move, in furniture the engine plays, and any state
		// a stagger's graph event could seem to end while the state stays: down (bleeding out, essential down, knocked out,
		// restrained: any life state but alive or a spell's thrall), knocked down or getting up (a ragdoll), in a saddle
		// or getting on or off, or a dragon in flight.
		bool Busy(RE::Actor* a_actor)
		{
			if (a_actor->IsDead() || Pairs::EventsStay(a_actor) || Furniture::EngineOwnsEvents(a_actor) || a_actor->IsOnMount()) {
				return true;
			}
			const auto state = a_actor->AsActorState();
			if (!state) {
				return true;
			}
			using FS = RE::FLY_STATE;
			const auto fly = state->GetFlyState();
			const auto life = state->GetLifeState();
			return (life != RE::ACTOR_LIFE_STATE::kAlive && life != RE::ACTOR_LIFE_STATE::kReanimate) || state->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal ||
			       state->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal || fly == FS::kTakeOff || fly == FS::kCruising || fly == FS::kHovering ||
			       fly == FS::kLanding || fly == FS::kAction;
		}

		void SetStagger(RE::Actor* a_actor, const Protocol::Stagger& a_stagger)
		{
			const auto values = ReactionRules::Unpack(a_stagger);
			// engine-direct: the engine's stagger writes these two itself just before its action, +69FC00
			a_actor->SetGraphVariableFloat(MagnitudeName(), values.magnitude);
			// engine-direct: as the line above, +69FC00
			a_actor->SetGraphVariableFloat(DirectionName(), values.direction);
		}

		// The engine's stagger (+69FC00, ID 37710; SE +5FA1B0, 36700) step by step: its checks, the size and way on the graph,
		// the default action ActionStaggerStart tried, and once that took the actor marked staggered, for as long as the
		// engine's own timer says (or until its graph's stagger ends). Not that function itself: it works the size out again
		// with the perks of the one who strikes and the one struck, and the way from where the striker stands; here both are
		// known, as they were where the stagger happened.
		// True: staggered, or staggering already (nothing to try again).
		bool EngineStagger(RE::Actor* a_actor, const std::optional<Protocol::Stagger>& a_stagger)
		{
			const auto state = a_actor->AsActorState();
			auto&      runtime = a_actor->GetActorRuntimeData();
			if (!state) {
				return false;
			}
			switch (ReactionRules::StaggerOf({ .has3D = a_actor->Is3DLoaded(),
				.hasProcess = runtime.currentProcess != nullptr,
				.staggered = state->IsStaggered(),
				.paralyzed = runtime.boolBits.all(RE::Actor::BOOL_BITS::kParalyzed),
				.dead = a_actor->IsDead(),
				.life = std::to_underlying(state->GetLifeState()),
				.knock = std::to_underlying(state->GetKnockState()) })) {
			case ReactionRules::StaggerDo::kAlready:
				++staggersAlready;
				return true;
			case ReactionRules::StaggerDo::kCannot:
				++staggersCannot;
				return false;
			case ReactionRules::StaggerDo::kStagger:
				break;
			}
			if (a_stagger) {
				SetStagger(a_actor, *a_stagger);
			}
			if (!EngineAction::Do(a_actor, RE::DEFAULT_OBJECT::kActionStaggerStart, RE::ActionInput::Priority::kTry)) {
				++staggersTurnedAway;
				return false;
			}
			// engine-direct: the engine has no setter for it, its stagger sets the bit in place once the action took, +69FC00
			state->actorState2.staggered = 1;
			// How long the bit may stay at most: the process clears it when this runs out.
			using timer_t = void(RE::AIProcess*);
			static REL::Relocation<timer_t> startTimer{ REL::RelocationID(38977, 40040) };  // +7286F0; SE +682220
			startTimer(runtime.currentProcess);
			++staggers;
			return true;
		}

		// A reaction shown on a_actor as the engine starts it. A blocked hit (+69FA60; SE +5F9F80) and a recoil (+69FB20; SE
		// +5FA080) are their default action, tried, and nothing more.
		bool Show(RE::Actor* a_actor, std::string_view a_event, const std::optional<Protocol::Stagger>& a_stagger)
		{
			using Action = ReactionRules::Action;
			using Object = RE::DEFAULT_OBJECT;
			const auto action = ReactionRules::ActionOf(a_event, actionEvents);
			if (!action) {
				if (a_stagger) {
					SetStagger(a_actor, *a_stagger);
				}
				++byName;
				// engine-direct: a mod's own reaction event, which no idle of the engine's actions has: no action to do, +6DFBC0
				return a_actor->NotifyAnimationGraph(RE::BSFixedString{ a_event });
			}
			switch (*action) {
			case Action::kStagger:
				return EngineStagger(a_actor, a_stagger);
			case Action::kBlockHit:
				return EngineAction::Do(a_actor, Object::kActionBlockHit, RE::ActionInput::Priority::kTry);
			case Action::kRecoil:
				return EngineAction::Do(a_actor, Object::kActionRecoil, RE::ActionInput::Priority::kTry);
			case Action::kRecoilLarge:
				return EngineAction::Do(a_actor, Object::kActionLargeRecoil, RE::ActionInput::Priority::kTry);
			case Action::kCount:
				break;
			}
			return false;
		}
	}

	void Install()
	{
		using Object = RE::DEFAULT_OBJECT;
		actionEvents = { EngineAction::EventsOf(Object::kActionStaggerStart), EngineAction::EventsOf(Object::kActionBlockHit), EngineAction::EventsOf(Object::kActionRecoil),
			EngineAction::EventsOf(Object::kActionLargeRecoil) };
		logs::info("Reactions: graph events of the game's actions: stagger {}, blocked hit {}, recoil {}, large recoil {}", actionEvents[0].size(), actionEvents[1].size(),
			actionEvents[2].size(), actionEvents[3].size());
		if (const auto events = RE::ScriptEventSourceHolder::GetSingleton()) {
			events->AddEventSink<RE::TESHitEvent>(&hitSink);
		}
	}

	void Started(std::uint32_t a_ourId)
	{
		Clear();
		ourId = a_ourId;
		active.store(true, std::memory_order_relaxed);
	}

	void HeardGraph(RE::Actor* a_actor, std::string_view a_event)
	{
		if (!a_actor || !active.load(std::memory_order_relaxed) || !ReactionRules::IsReaction(a_event)) {
			return;
		}
		if (playing) {
			playedHere.fetch_add(1, std::memory_order_relaxed);
			return;
		}
		if (a_actor->IsPlayerRef()) {
			return;  // our player's own go as its actions (PlayerActions)
		}
		ReactionRules::Heard heard{ a_actor->GetFormID(), std::string{ a_event }, StaggerOf(a_actor, a_event), Clock::now() };
		std::scoped_lock l{ lock };
		judge.Heard(std::move(heard));
	}

	std::optional<Protocol::Stagger> StaggerOf(RE::Actor* a_actor, std::string_view a_event)
	{
		if (!a_actor || ReactionRules::KindOf(a_event) != Kind::kStagger) {
			return std::nullopt;
		}
		float      magnitude = 0.0f;
		float      direction = 0.0f;
		const bool hasMagnitude = a_actor->GetGraphVariableFloat(MagnitudeName(), magnitude);
		const bool hasDirection = a_actor->GetGraphVariableFloat(DirectionName(), direction);
		if (!hasMagnitude && !hasDirection) {
			return std::nullopt;  // a graph with neither (a creature's may lack them): played as it comes
		}
		return ReactionRules::Pack(magnitude, direction);
	}

	bool Play(RE::Actor* a_actor, const NpcRules::Event& a_event)
	{
		if (!a_actor) {
			return false;
		}
		const bool was = playing;
		playing = true;
		const bool taken = Show(a_actor, a_event.name, a_event.stagger);
		playing = was;
		return taken;
	}

	bool Echo(const Protocol::NpcKey& a_key, std::string_view a_event, Clock::time_point a_now)
	{
		const auto kind = ReactionRules::KindOf(a_event);
		return kind != Kind::kNone && echoes.Echo(a_key, kind, a_now);
	}

	void Frame(const SendFn& a_send)
	{
		if (!active.load(std::memory_order_relaxed) || !a_send) {
			return;
		}
		const auto                        now = Clock::now();
		std::vector<ReactionRules::Heard> ours;
		{
			std::scoped_lock l{ lock };
			ours = judge.Ours(now);
		}
		for (auto& reaction : ours) {
			const auto actor = RE::TESForm::LookupByID<RE::Actor>(reaction.id);
			const auto key = actor ? NpcSync::KeyOf(actor) : std::nullopt;
			const auto runner = key ? NpcSync::RunnerOf(*key) : 0;
			if (!key || runner == 0 || runner == ourId) {
				// Not a copy: an NPC we run sends its own reactions as its actions; one nobody runs is its own game's.
				++notCopies;
				continue;
			}
			const auto kind = ReactionRules::KindOf(reaction.event);
			if (outbox.Add({ *key, reaction.event, reaction.stagger }, now)) {
				echoes.Ours(*key, kind, now);
				++sentByKind[Index(kind)];
				if (sentByKind[Index(kind)] == 1) {
					logs::info("Reactions: our player's first {} on a copy ({:08X}, {}) sent to its runner, player {}", ReactionRules::KindName(kind), reaction.id,
						reaction.event, runner);
				}
			}
		}
		if (auto list = outbox.Take(); !list.empty()) {
			a_send(Protocol::Encode(Protocol::NpcReactions{ .player = 0, .reactions = std::move(list) }), true);
		}
		echoes.Forget(now);
		gate.Forget(now);
	}

	void Heard(const Protocol::NpcReactions& a_msg)
	{
		if (!active.load(std::memory_order_relaxed) || a_msg.player == ourId) {
			return;
		}
		const auto now = Clock::now();
		std::vector<std::pair<Protocol::NpcKey, RE::NiPointer<RE::Actor>>> run;
		bool                                                                 listed = false;
		for (const auto& reaction : a_msg.reactions) {
			++in;
			if (NpcSync::RunnerOf(reaction.key) != ourId) {
				++notRun;
				continue;
			}
			if (!listed) {
				run = NpcSync::RunActors();
				listed = true;
			}
			const auto it = std::ranges::find_if(run, [&](const auto& a_pair) { return a_pair.first == reaction.key; });
			if (it == run.end() || !it->second) {
				++notHere;
				continue;
			}
			const auto actor = it->second.get();
			if (Busy(actor)) {
				++busy;
				continue;
			}
			switch (gate.Judge(reaction.key, reaction.event, now)) {
			case ReactionRules::Play::kNotReaction:
				++notReactions;
				continue;
			case ReactionRules::Play::kTooSoon:
				++tooSoon;
				continue;
			case ReactionRules::Play::kPlay:
				break;
			}
			// Played as the NPC's own: its graph's event goes to its copies as its others do (NpcSync), with the stagger's
			// size and way set here, and the friend whose blow it was skips it there (Echo).
			const auto kind = ReactionRules::KindOf(reaction.event);
			if (Show(actor, reaction.event, reaction.stagger)) {
				++playedByKind[Index(kind)];
				if (!toldPlayed[Index(kind)]) {
					toldPlayed[Index(kind)] = true;
					logs::info("Reactions: player {}'s first {} played on our NPC {:08X} ({})", a_msg.player, ReactionRules::KindName(kind), actor->GetFormID(),
						reaction.event);
				}
			} else {
				++refused;
			}
		}
	}

	void Clear()
	{
		active.store(false, std::memory_order_relaxed);
		{
			std::scoped_lock l{ lock };
			judge.Clear();
		}
		outbox.Clear();
		echoes.Clear();
		gate.Clear();
	}

	std::string PlayCommand(const std::vector<std::string_view>& a_words)
	{
		constexpr std::string_view usage = "usage: reactions play <local id> <event> [<magnitude> [<direction>]]";
		if (a_words.size() < 3 || a_words.size() > 5) {
			return std::string{ usage };
		}
		const auto id = FormsCommand::ParseHex(a_words[1]);
		const auto actor = id ? RE::TESForm::LookupByID<RE::Actor>(*id) : nullptr;
		if (!actor || actor->IsPlayerRef()) {
			return "refused: no such actor";
		}
		if (!ReactionRules::IsReaction(a_words[2])) {
			return "refused: no reaction's event";
		}
		const auto number = [](std::string_view a_word) -> std::optional<float> {
			float out = 0.0f;
			return std::from_chars(a_word.data(), a_word.data() + a_word.size(), out).ec == std::errc{} ? std::optional{ out } : std::nullopt;
		};
		std::optional<Protocol::Stagger> stagger;
		if (a_words.size() > 3) {
			const auto magnitude = number(a_words[3]);
			const auto direction = a_words.size() > 4 ? number(a_words[4]) : std::optional{ 0.0f };
			if (!magnitude || !direction) {
				return std::string{ usage };
			}
			stagger = ReactionRules::Pack(*magnitude, *direction);
		}
		if (Busy(actor)) {
			return std::format("busy id={:08X}", actor->GetFormID());
		}
		const bool done = Show(actor, a_words[2], stagger);
		return std::format("played id={:08X} done={}", actor->GetFormID(), done ? 1 : 0);
	}

	std::string Describe()
	{
		std::scoped_lock l{ lock };
		return std::format(
			"active={} ours: sent={} byKind={} judgedOurs={} notOurs={} notCopies={} heardDropped={} dropped={} waiting={} touching={} playedHere={} echoesSkipped={}"
			" | theirs: in={} played={} refused={} tooSoon={} notReactions={} notRun={} notHere={} busy={}"
			" | staggers done={} already={} cannot={} turnedAway={} events={} byName={}",
			active.load() ? 1 : 0, outbox.sent, ByKind(sentByKind), judge.ours, judge.notOurs, notCopies, judge.dropped, outbox.dropped, judge.Waiting(),
			judge.Touching(), playedHere.load(), echoes.echoes, in, ByKind(playedByKind), refused, tooSoon, notReactions, notRun, notHere, busy, staggers.load(), staggersAlready.load(),
			staggersCannot.load(), staggersTurnedAway.load(), actionEvents[0].size(), byName.load());
	}
}
