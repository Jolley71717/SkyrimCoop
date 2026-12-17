#include "game/RemotePlayers.h"

#include "DevLine.h"
#include "FormIds.h"
#include "game/ActorEngine.h"
#include "game/Gait.h"
#include "game/GaitDrive.h"
#include "game/GameThread.h"
#include "game/LocalPlayer.h"
#include "game/Retire.h"
#include "game/StateBuffer.h"
#include "game/VtableHook.h"

#include <cmath>
#include <deque>
#include <numbers>

// wingdi.h makes a macro of the name of BGSDefaultObjectManager's own function.
#undef GetObject

namespace RemotePlayers
{
	namespace
	{
		using Clock = std::chrono::steady_clock;

		// A stand-in is placed once its friend is this near (game units, about two exterior cells), and taken away past
		// the second: a stand-in in a cell this game has not loaded would stand on nothing.
		constexpr float SHOW_WITHIN = 8000.0f;
		constexpr float HIDE_BEYOND = 10000.0f;
		// After a stand-in is taken away for a save or by its looks changing, the next is placed no sooner than this.
		constexpr auto RESPAWN_AFTER = 250ms;
		// A friend whose race this game lacks (a race mod only they have: their looks name race 0, FormTranslate.h) is
		// shown as a Nord, which every game has (Skyrim.esm's NordRace).
		constexpr RE::FormID NORD_RACE = 0x00013746;

		// How far a stand-in's left foot swung under it lately, in game units (dev `standins`: stride=): whether its legs
		// really move, which none of its graph's variables say. Looked at only while somebody asks.
		struct Stride
		{
			struct Sample
			{
				Clock::time_point at;
				float             ahead;
				float             aside;
				bool              seen;
			};
			std::deque<Sample> samples;

			void Look(RE::Actor* a_actor, Clock::time_point a_now)
			{
				while (!samples.empty() && a_now - samples.front().at > 800ms) {
					samples.pop_front();
				}
				const auto root = a_actor->Get3D();
				const auto foot = root ? root->GetObjectByName("NPC L Foot [Lft ]") : nullptr;
				if (!foot) {
					return;
				}
				const auto  off = foot->world.translate - root->world.translate;
				const float heading = a_actor->GetAngleZ();
				samples.push_back({ a_now, off.x * std::sin(heading) + off.y * std::cos(heading), off.x * std::cos(heading) - off.y * std::sin(heading),
					!root->GetFlags().any(RE::NiAVObject::Flag::kNotVisible) });
			}

			[[nodiscard]] std::string Read(Clock::time_point a_now) const
			{
				if (samples.size() < 5 || a_now - samples.back().at > 500ms) {
					return "none";
				}
				// A body out of view is told so in each animation update (SE 1.7.104 +6B6300 reads the root's "not visible"
				// bit, +F4 bit 20) and its bones stay put: no stride to read, whatever its graph does.
				if (!std::ranges::all_of(samples, &Sample::seen)) {
					return "unseen";
				}
				const auto [back, front] = std::ranges::minmax(samples, {}, &Sample::ahead);
				const auto [left, right] = std::ranges::minmax(samples, {}, &Sample::aside);
				return std::format("{:.0f}", std::hypot(front.ahead - back.ahead, right.aside - left.aside));
			}
		};
		Clock::time_point strideUntil{};  // main thread

		struct Remote
		{
			std::string                          name;
			std::optional<Protocol::PlayerLooks> looks;
			StateBuffer::Buffer                  buffer;  // under lock: the hook reads it

			// The stand-in (main thread), and what the hook keeps of it (under lock).
			RE::ActorHandle   standIn;
			RE::FormID        standInId = 0;
			RE::TESNPC*       base = nullptr;
			bool              dressed = false;
			std::size_t       wornShown = 0;  // of looks->worn, the items the stand-in was dressed in
			Clock::time_point placeAfter{};
			Clock::time_point placedAt{};
			std::uint32_t     placed = 0;

			Gait::Shown   shown;  // under lock
			std::uint64_t drawn = 0;
			std::uint64_t takenEvents = 0;
			std::uint64_t refusedEvents = 0;
			std::string   lastRefused;
			Protocol::PlayerState lastDrawn;
			bool          hasDrawn = false;
			Stride            stride;  // main thread
			ActorEngine::Body body;  // the update hook's alone: how the engine last moved the stand-in (ActorEngine.h)
			Gait::StuckWatch  stuck;  // under lock
			Gait::DriftWatch  sneakDrift, sprintDrift, airDrift;  // under lock
			Gait::Air         air;        // under lock: how it goes up and down while off the ground
			std::string       lastTold;   // under lock: the last event its graph was sent
			std::deque<std::string> heard;  // under lock: the last events its graph got, whoever sent them (GraphEventHook)
		};

		std::mutex                                lock;  // players' buffers and graph state, byActor and retiring
		std::unordered_map<std::uint32_t, Remote> players;
		std::unordered_map<RE::Actor*, std::uint32_t> byActor;   // stand-in -> player id
		std::unordered_map<RE::Actor*, RE::FormID>    retiring;  // stand-ins on their way out -> their form id
		std::atomic<std::size_t>                  standIns{ 0 };
		std::atomic<std::size_t>                  watched{ 0 };  // byActor and retiring: the hook looks only when some

		void CountWatched()  // under lock
		{
			standIns = byActor.size();
			watched = byActor.size() + retiring.size();
		}

		// The stand-ins on their way out of the world (main thread): disabled, then deleted once that is done
		// (src/game/Retire.h), then held until the game lets go of them. The hook keeps their AI off all the while.
		struct Grave
		{
			RE::ActorHandle                  actor;
			RE::FormID                       id = 0;
			Clock::time_point                placedAt{};  // long ago for one this game did not place
			std::optional<Clock::time_point> disabledAt;
			std::uint64_t                    disabledTick = 0;
			bool                             deleted = false;
			bool                             toldStuck = false;
		};
		std::vector<Grave> graveyard;
		// The bodies the game took back with their cell, which it makes again when the cell loads (main thread).
		Retire::Lost  lost;
		std::uint64_t lostBack = 0;  // of them, those that came back and were sent out

		// Stand-ins taken out of the world for the save being written (their form ids), for the co-save; and those the
		// co-save of a loaded save named, removed once the load is done.
		std::vector<RE::FormID> takenForSave;
		std::vector<RE::FormID> namedByLoad;
		bool                    hooked = false;         // the Character update is ours: without it, no stand-in is placed
		bool                    placedThisRun = false;  // a stand-in was placed since the game started
		bool                    coSaveRecord = false;   // the loaded save's co-save has a stand-ins record

		// Whether the save and load sweeps of preset actors have a reason to run: this game placed a stand-in, the
		// loaded save was written with some taken out, or friends are in the session. Otherwise they could only find
		// another mod's actors, and walk every form for nothing.
		bool SweepWanted()
		{
			return placedThisRun || coSaveRecord || !players.empty();
		}

		// The preset base for a race and sex, once looked for (nullptr: there is none).
		std::map<std::pair<RE::FormID, bool>, RE::TESNPC*> bases;

		// ---- the hook ----
		using UpdateFn = void (*)(RE::Actor*, float);
		constexpr std::size_t UPDATE_INDEX = 0xAD;  // Actor::Update
		UpdateFn              originalUpdate = nullptr;
		std::uintptr_t        characterVtable = 0;

		const RE::BSFixedString& Name(std::string_view a_text)
		{
			// The graph's names, made once each (a BSFixedString takes the game's string cache's lock).
			static std::mutex                                       namesLock;
			static std::map<std::string, RE::BSFixedString, std::less<>> names;
			std::scoped_lock                                        l{ namesLock };
			auto                                                    it = names.find(a_text);
			if (it == names.end()) {
				it = names.emplace(std::string{ a_text }, RE::BSFixedString{ a_text }).first;
			}
			return it->second;
		}

		void SetMoveFlags(RE::Actor* a_actor, const Gait::Step& a_step, const Protocol::PlayerState& a_state)
		{
			const auto state = a_actor->AsActorState();
			if (!state) {
				return;
			}
			auto& flags = state->actorState1;
			flags.sneaking = a_step.shown.sneaking ? 1 : 0;
			flags.sprinting = a_step.shown.sprinting ? 1 : 0;
			flags.running = a_step.shown.moving && !a_step.shown.sprinting && a_state.speed > 200.0f ? 1 : 0;
			flags.walking = a_step.shown.moving && a_state.speed <= 200.0f ? 1 : 0;
			flags.movingForward = a_step.shown.moving ? 1 : 0;
		}

		// Where the graph's events are sent from: the stand-in's own update (the hook, by default) or the tick (dev
		// `graph from tick`, a probe for why the graph turns moveStart away).
		std::atomic<bool> eventsFromTick{ false };

		// ---- the graph's Speed and Direction (GaitDrive.h) ----
		// The engine gives an actor's graph its Speed and Direction itself, each time the graph updates, through one
		// channel object per variable: BSTAnimationGraphDataChannel<Actor, float, ActorSpeedChannel>, whose poll (slot 1
		// of its vtable) reads the movement speed in the actor's process (AIProcess middle-high +2A8) over the actor's
		// scale, and <..., ActorDirectionChannel>, the movement direction (+B8) as a fraction of a turn. Every
		// high-process actor's movement job (the process lists' movement jobs, then Actor's movement update) sets both
		// each frame from the actor's movement controller's desired movement, which is none for an actor whose AI never
		// runs: whatever was set on a stand-in's graph read 0 again at its next update, and its legs stood still while it
		// slid along.
		//
		// The polls do more than read (+7C6A10, +7C6D60): as the speed passes 5 a poll puts the default action MoveStart
		// (0x61) or MoveStop (0x62) in the actor's process' queue, and as the direction changes side MoveForward to MoveRight
		// (0x66 to 0x69). Once every channel is polled the graph update (+BC0680) has the actor run its queue (+6B62E0,
		// +6F31A0). Those actions are what starts the walk: they send the graph's event and set its iSyncIdleLocomotion and
		// iSyncForwardState (+6E2250). With the value alone given after the poll a stand-in's legs ran, but its graph turned
		// moveStart away, and SprintStart too at times.
		//
		// So each poll is hooked: for the time of the engine's own poll, a stand-in's process holds its friend's speed and
		// direction. The engine then gives the graph both, and queues the actions, as for any actor. The process gets its own
		// back after: its movement controller still moves it by nothing.
		//
		// A channel: its vtable at 0, the variable's name at 10, the value the graph is given at 18, the channel's own
		// data at 20 (ActorSpeedChannel: the last raw speed and the scale), the actor at 28 (Skyrim SE 1.7.104).
		constexpr std::size_t CHANNEL_POLL_INDEX = 1;
		constexpr std::size_t CHANNEL_VALUE = 0x18;
		constexpr std::size_t CHANNEL_SCALE = 0x24;
		constexpr std::size_t CHANNEL_ACTOR = 0x28;
		constexpr std::size_t PROCESS_DIRECTION = 0xB8;  // radians, what +6AF1B0 reads
		constexpr std::size_t PROCESS_SPEED = 0x2A8;     // what +6AF0D0 reads
		using PollFn = void (*)(void*, bool);
		PollFn originalSpeedPoll = nullptr;
		PollFn originalDirectionPoll = nullptr;

		GaitDrive::Table<const RE::Actor*> drive;
		// The channel values given to stand-ins' graphs (dev `standins`: driven=).
		std::atomic<std::uint64_t> speedsDriven{ 0 };
		std::atomic<std::uint64_t> directionsDriven{ 0 };

		// The values to give a channel's actor, if it is a stand-in this game moves. The polls run as graphs update, on
		// the game's job threads: only the table's own lock is taken (GaitDrive.h), never the players' one.
		std::optional<GaitDrive::Values> DrivenFor(void* a_channel)
		{
			if (watched.load(std::memory_order_relaxed) == 0) {
				return std::nullopt;
			}
			const auto actor = *reinterpret_cast<RE::Actor* const*>(static_cast<std::byte*>(a_channel) + CHANNEL_ACTOR);
			return actor ? drive.Get(actor, actor->GetFormID(), Clock::now()) : std::nullopt;
		}

		float& FloatAt(void* a_object, std::size_t a_offset)
		{
			return *reinterpret_cast<float*>(static_cast<std::byte*>(a_object) + a_offset);
		}

		// The engine's own poll, with a_value in place of what the actor's process holds at a_offset.
		void PollWith(PollFn a_poll, void* a_channel, bool a_flag, std::size_t a_offset, float a_value)
		{
			const auto actor = *reinterpret_cast<RE::Actor* const*>(static_cast<std::byte*>(a_channel) + CHANNEL_ACTOR);
			const auto process = actor->GetActorRuntimeData().currentProcess;
			const auto middle = process ? process->middleHigh : nullptr;
			if (!middle) {
				a_poll(a_channel, a_flag);
				return;
			}
			auto&       held = FloatAt(middle, a_offset);
			const float own = held;
			held = a_value;
			a_poll(a_channel, a_flag);
			held = own;
		}

		void SpeedPoll(void* a_channel, bool a_flag)
		{
			if (const auto values = DrivenFor(a_channel)) {
				PollWith(originalSpeedPoll, a_channel, a_flag, PROCESS_SPEED, values->speed * FloatAt(a_channel, CHANNEL_SCALE));
				FloatAt(a_channel, CHANNEL_VALUE) = values->speed;
				speedsDriven.fetch_add(1, std::memory_order_relaxed);
			} else {
				originalSpeedPoll(a_channel, a_flag);
			}
		}

		void DirectionPoll(void* a_channel, bool a_flag)
		{
			if (const auto values = DrivenFor(a_channel)) {
				PollWith(originalDirectionPoll, a_channel, a_flag, PROCESS_DIRECTION, values->direction * 2.0f * std::numbers::pi_v<float>);
				FloatAt(a_channel, CHANNEL_VALUE) = values->direction;
				directionsDriven.fetch_add(1, std::memory_order_relaxed);
			} else {
				originalDirectionPoll(a_channel, a_flag);
			}
		}

		// Sends a step's events to a stand-in's graph and keeps the count of those taken and turned away. One turned away
		// is sent again next time (what the graph shows stays what it was).
		// The variables a locomotion graph is known by, each as it reads or "none".
		std::string GraphReadings(RE::Actor* a_actor)
		{
			std::string out = std::format("{:08X}", a_actor->GetFormID());
			for (const auto name : { "Speed", "Direction", "SpeedSampled", "TurnDelta", "SpeedWalk", "SpeedRun" }) {
				float v = 0;
				out += a_actor->GetGraphVariableFloat(Name(name), v) ? std::format(" {}={:.2f}", name, v) : std::format(" {}=none", name);
			}
			for (const auto name : { "IsSprinting", "IsSneaking", "bInJumpState", "IsRunning", "bAnimationDriven", "bMotionDriven", "IsEquipping" }) {
				bool v = false;
				out += a_actor->GetGraphVariableBool(Name(name), v) ? std::format(" {}={}", name, v ? 1 : 0) : std::format(" {}=none", name);
			}
			for (const auto name : { "iState", "iSyncIdleLocomotion", "iState_NPCSneaking", "iState_NPCDefault", "iSyncSprintState", "iSyncForwardState" }) {
				std::int32_t v = 0;
				out += a_actor->GetGraphVariableInt(Name(name), v) ? std::format(" {}={}", name, v) : std::format(" {}=none", name);
			}
			return out;
		}

		// A sprint's start and end as the game makes its own player's (+761490, through +7AE440): the default actions 0x41
		// and 0x42, tried. The action picks the event the actor's graph takes as it is now, and sets the sprint's own variables.
		bool SprintAction(RE::Actor* a_actor, bool a_start)
		{
			const auto objects = RE::BGSDefaultObjectManager::GetSingleton();
			const auto action = objects ? objects->GetObject<RE::BGSAction>(a_start ? RE::DEFAULT_OBJECT::kActionSprintStart : RE::DEFAULT_OBJECT::kActionSprintStop) : nullptr;
			const std::unique_ptr<RE::TESActionData> data{ action ? RE::TESActionData::Create() : nullptr };
			if (!data) {
				return false;
			}
			data->source.reset(a_actor);
			data->action = action;
			data->priority = RE::ActionInput::Priority::kTry;
			return data->Process();
		}

		void TellGraph(RE::Actor* a_actor, std::uint32_t a_player, const Gait::Step& a_step, const Gait::Shown& a_was)
		{
			if (a_step.events.empty()) {
				return;
			}
			std::vector<std::string_view> turned;
			std::uint64_t                 taken = 0;
			for (const auto event : a_step.events) {
				const bool sprint = event == "SprintStart" || event == "SprintStop";
				if ((sprint && SprintAction(a_actor, event == "SprintStart")) || a_actor->NotifyAnimationGraph(Name(event))) {
					++taken;
				} else {
					turned.push_back(event);
				}
			}
			const std::string refused{ turned.empty() ? std::string_view{} : turned.back() };
			// What the graph is doing as it turns an event away, read before the lock: nothing of the game is called under it.
			// Once for each event it goes on turning away: that one is sent again every update.
			const auto isNews = [&] {
				std::scoped_lock l{ lock };
				const auto       player = players.find(a_player);
				return player != players.end() && player->second.lastRefused != refused;
			};
			const std::string readings = !turned.empty() && isNews() ? GraphReadings(a_actor) : std::string{};
			std::scoped_lock  l{ lock };
			const auto        player = players.find(a_player);
			if (player == players.end() || player->second.standInId != a_actor->GetFormID()) {
				return;
			}
			auto& remote = player->second;
			if (remote.takenEvents == 0 && taken > 0) {
				logs::info("Players: player {}'s stand-in {:08X}: its graph took its first event ({} of {}{})", a_player, remote.standInId, taken,
					a_step.events.size(), refused.empty() ? "" : "; turned away " + refused);
			}
			remote.takenEvents += taken;
			remote.lastTold = a_step.events.back();
			if (!refused.empty()) {
				remote.shown = Gait::After(a_was, a_step.shown, turned);
				++remote.refusedEvents;
				if (remote.lastRefused != refused) {
					logs::info("Players: player {}'s stand-in {:08X}: its graph turned {} away ({} times so far; sent from the {}):{}", a_player, remote.standInId,
						refused, remote.refusedEvents, eventsFromTick ? "tick" : "update", readings.substr(std::min<std::size_t>(readings.size(), 8)));
				}
				remote.lastRefused = refused;
			} else {
				remote.shown = a_step.shown;
			}
		}

		// What an NPC does of itself. The hooked update is not all of an actor's AI: the process lists run the rest on their
		// own (+679D50, for an actor with kProcessMe; its process' part is +6E67C0 -> +704C70), and there one that stands is
		// given a random pose, one that talks or listens a gesture, one whose package begins or ends a path a turn. Each is a
		// default action tried on it, and the idles under those hold its graph (bAnimationDriven) until it is told to stop.
		// An NPC's AI tells it before it walks; nothing told a stand-in's, so its graph turned moveStart away and it glided,
		// hand on hip (seen on the rig: MotionDrivenIdle, IdleHDLeft, IdleHDRightAngry, NPC_TurnToWalkLeft90 and 180 before
		// each hold). A player's own character does none of it, so a stand-in is kept from those actions, whoever tries them:
		// every action of every actor is done by +6DFBC0.
		//
		// kProcessMe can't be taken off instead: without it the game no longer calls the update we move the stand-in in
		// (+7833D0 calls the no-AI one).
		constexpr std::array KEPT_ACTIONS{ RE::DEFAULT_OBJECT::kActionIdle, RE::DEFAULT_OBJECT::kActionIdleWarn, RE::DEFAULT_OBJECT::kActionTalkingIdle,
			RE::DEFAULT_OBJECT::kActionListenIdle, RE::DEFAULT_OBJECT::kActionPathStart, RE::DEFAULT_OBJECT::kActionPathEnd };
		constexpr std::array<std::uint8_t, 6> ACTION_START{ 0x40, 0x57, 0x48, 0x83, 0xEC, 0x30 };  // push rdi; sub rsp,30h (Skyrim SE 1.7.104)
		using ActionFn = bool (*)(void*, RE::TESActionData*);
		ActionFn                   originalAction = nullptr;
		std::atomic<std::uint64_t> drivenKept{ 0 };  // StartIdleAnimationDriven turned away (dev `standins`: drivenKept=)
		std::atomic<std::uint64_t> posesKept{ 0 };   // actions of an NPC's own kept from stand-ins (posesKept=)
		std::atomic<std::uint64_t> freed{ 0 };      // graphs freed by FreeStuck (freed=)
		std::atomic<std::uint64_t> retold{ 0 };     // sneaks and sprints told again by Compare (retold=)

		// A stand-in of ours, in the world or on its way out, by its form id too: the game may have put another actor where a
		// freed one was. Under lock.
		bool IsOurs(RE::Actor* a_actor)
		{
			if (const auto gone = retiring.find(a_actor); gone != retiring.end() && gone->second == a_actor->GetFormID()) {
				return true;
			}
			const auto it = byActor.find(a_actor);
			const auto player = it != byActor.end() ? players.find(it->second) : players.end();
			return player != players.end() && player->second.standInId == a_actor->GetFormID();
		}

		bool ActionHook(void* a_this, RE::TESActionData* a_data)
		{
			if (a_data && a_data->action && a_data->source && watched.load(std::memory_order_relaxed) != 0) {
				if (const auto actor = a_data->source->As<RE::Actor>()) {
					bool ours = false;
					{
						std::scoped_lock l{ lock };
						ours = IsOurs(actor);
					}
					const auto objects = ours ? RE::BGSDefaultObjectManager::GetSingleton() : nullptr;
					const bool named = a_data->animObjIdle != nullptr;  // an idle asked for by name (ActionIdle is its action too)
					if (objects && !named && std::ranges::any_of(KEPT_ACTIONS, [&](const auto a_kept) { return objects->GetObject<RE::BGSAction>(a_kept) == a_data->action; })) {
						posesKept.fetch_add(1, std::memory_order_relaxed);
						return false;  // what the engine is told when no idle of the action fits
					}
				}
			}
			return originalAction(a_this, a_data);
		}

		// ---- the graph event hook: IAnimationGraphManagerHolder::NotifyAnimationGraph of every Character ----
		// The holder's vtable is Character's fourth (TESObjectREFR's bases: TESForm, BSHandleRefObject,
		// BSTEventSink<BSAnimationGraphEvent>, IAnimationGraphManagerHolder); slot 1 is the notify, for whoever sends.
		using NotifyFn = bool (*)(RE::IAnimationGraphManagerHolder*, const RE::BSFixedString&);
		NotifyFn              originalNotify = nullptr;
		constexpr std::size_t MOST_HEARD = 6;

		bool GraphEventHook(RE::IAnimationGraphManagerHolder* a_this, const RE::BSFixedString& a_event)
		{
			const auto name = a_event.c_str();
			if (!name || watched.load(std::memory_order_relaxed) == 0) {
				return originalNotify(a_this, a_event);
			}
			const auto actor = static_cast<RE::Actor*>(static_cast<RE::TESObjectREFR*>(a_this));
			{
				std::scoped_lock l{ lock };
				if (!IsOurs(actor)) {
					// not a stand-in: below, without the lock
				} else if (Gait::KeptFrom(name)) {
					drivenKept.fetch_add(1, std::memory_order_relaxed);
					return false;
				}
			}
			const bool       taken = originalNotify(a_this, a_event);
			std::scoped_lock l{ lock };
			if (const auto it = byActor.find(actor); it != byActor.end()) {
				if (const auto player = players.find(it->second); player != players.end() && player->second.standInId == actor->GetFormID()) {
					auto& heard = player->second.heard;
					heard.push_back(std::format("{:%T}:{}{}", std::chrono::floor<std::chrono::milliseconds>(std::chrono::system_clock::now()), name, taken ? "" : "(turned away)"));
					if (heard.size() > MOST_HEARD) {
						heard.pop_front();
					}
				}
			}
			return taken;
		}

		// The function's entry is made a jump to ours; its first two instructions, with a jump to the rest, are the original. Only if
		// it starts as it should: in another version of the game, or hooked by another plugin, it may not.
		bool HookActions()
		{
			const auto entry = REL::RelocationID(0, 38949).address();
			if (std::memcmp(reinterpret_cast<const void*>(entry), ACTION_START.data(), ACTION_START.size()) != 0) {
				logs::warn("Players: the game's doing of an action does not start as it should: not hooked, stand-ins may be held by poses");
				return false;
			}
			SKSE::AllocTrampoline(64);
			auto& trampoline = SKSE::GetTrampoline();
			constexpr std::array<std::uint8_t, 6> JUMP{ 0xFF, 0x25, 0x00, 0x00, 0x00, 0x00 };  // jmp [rip+0]; where to
			const auto rest = entry + ACTION_START.size();
			const auto gateway = static_cast<std::uint8_t*>(trampoline.allocate(ACTION_START.size() + JUMP.size() + sizeof(rest)));
			std::memcpy(gateway, ACTION_START.data(), ACTION_START.size());
			std::memcpy(gateway + ACTION_START.size(), JUMP.data(), JUMP.size());
			std::memcpy(gateway + ACTION_START.size() + JUMP.size(), &rest, sizeof(rest));
			originalAction = reinterpret_cast<ActionFn>(gateway);
			trampoline.write_branch<5>(entry, &ActionHook);
			logs::info("Hooks: hooked the doing of an action");
			return true;
		}

		// Whatever else left a stand-in's graph driven by an animation: the idle it plays is stopped at once, as the game
		// does (+6F0E30, AIProcess::StopCurrentIdle). True: freed now, and it is to be given no speed for this update, so
		// that the engine starts its walk again.
		bool FreeStuck(RE::Actor* a_actor, std::uint32_t a_player, bool a_moving)
		{
			bool driven = false;
			(void)a_actor->GetGraphVariableBool(Name("bAnimationDriven"), driven);
			std::string told, heard;
			{
				std::scoped_lock l{ lock };
				const auto       player = players.find(a_player);
				if (player == players.end() || !player->second.stuck.Check(driven, a_moving, Clock::now())) {
					return false;
				}
				told = player->second.lastTold;
				for (const auto& event : player->second.heard) {
					heard += ' ' + event;
				}
			}
			const auto process = a_actor->GetActorRuntimeData().currentProcess;
			if (!process || !process->high || !process->middleHigh) {
				return false;
			}
			const auto idle = process->middleHigh->lastIdlePlayed;
			const auto count = ++freed;
			if (count <= 20) {
				logs::info("Players: player {}'s stand-in {:08X} glided, its graph held by an animation (last idle {:08X}, last told {}; its graph got, UTC:{}): stopped ({} so far):{}", a_player,
					a_actor->GetFormID(), idle ? idle->GetFormID() : 0, told.empty() ? "nothing" : told, heard.empty() ? " nothing" : heard, count, GraphReadings(a_actor));
			}
			process->StopCurrentIdle(a_actor, true);
			return true;
		}

		// Compares what a stand-in's graph does with what it was told, after it was told: its IsSneaking and IsSprinting. One
		// that took the event and left the state since (or never came to it) is told again at the next update. One still in a
		// jump (bInJumpState) whose friend is on the ground is told the jump's end.
		void Compare(RE::Actor* a_actor, std::uint32_t a_player)
		{
			bool sneaks = false, sprints = false;
			const bool hasSneak = a_actor->GetGraphVariableBool(Name("IsSneaking"), sneaks);
			const bool hasSprint = a_actor->GetGraphVariableBool(Name("IsSprinting"), sprints);
			bool jumps = false;
			(void)a_actor->GetGraphVariableBool(Name("bInJumpState"), jumps);
			bool land = false;
			{
				std::scoped_lock l{ lock };
				const auto       player = players.find(a_player);
				if (player == players.end() || player->second.standInId != a_actor->GetFormID() || player->second.shown.inAir) {
					return;
				}
				land = jumps && player->second.airDrift.Check(false, true, Clock::now());
				if (!jumps) {
					(void)player->second.airDrift.Check(false, false, Clock::now());
				}
			}
			if (land) {
				const bool taken = a_actor->NotifyAnimationGraph(Name("JumpLandEnd"));
				if (const auto count = ++retold; count <= 20) {
					logs::info("Players: player {}'s stand-in {:08X} is still in a jump on the ground: told JumpLandEnd ({}; {} so far)", a_player,
						a_actor->GetFormID(), taken ? "taken" : "turned away", count);
				}
			}
			std::scoped_lock l{ lock };
			const auto       player = players.find(a_player);
			if (player == players.end() || player->second.standInId != a_actor->GetFormID()) {
				return;
			}
			auto&      remote = player->second;
			const auto now = Clock::now();
			const auto check = [&](bool a_has, Gait::DriftWatch& a_watch, bool& a_told, bool a_reads, std::string_view a_what) {
				if (!a_has || !a_watch.Check(a_told, a_reads, now)) {
					return;
				}
				const auto count = ++retold;
				if (count <= 20) {
					logs::info("Players: player {}'s stand-in {:08X} was told {} {} and reads {}: told again ({} so far)", a_player, remote.standInId, a_what, a_told ? 1 : 0,
						a_reads ? 1 : 0, count);
				}
				a_told = a_reads;  // what it shows: Gait::Next sends the event again
			};
			check(hasSneak, remote.sneakDrift, remote.shown.sneaking, sneaks, "sneaking");
			check(hasSprint, remote.sprintDrift, remote.shown.sprinting, sprints, "sprinting");
		}

		void UpdateHook(RE::Actor* a_this, float a_delta)
		{
			if (watched.load(std::memory_order_relaxed) == 0) {
				originalUpdate(a_this, a_delta);
				return;
			}
			std::optional<StateBuffer::Sampled> sample;
			EngineDrive::Vec                    velocity;  // its path's
			ActorEngine::Body                   body;
			Gait::Step                          step;
			Gait::Shown                         was;
			bool                                ours = false;
			std::uint32_t                       playerId = 0;
			const bool                          eventsHere = !eventsFromTick.load(std::memory_order_relaxed);
			{
				std::scoped_lock l{ lock };
				if (const auto gone = retiring.find(a_this); gone != retiring.end() && gone->second == a_this->GetFormID()) {
					ours = true;  // on its way out: still no AI of its own, and no longer moved
				} else if (const auto it = byActor.find(a_this); it != byActor.end()) {
					if (const auto player = players.find(it->second); player != players.end() && player->second.standInId == a_this->GetFormID()) {
						ours = true;
						playerId = it->second;
						auto& remote = player->second;
						sample = remote.buffer.Sample(Clock::now());
						if (sample) {
							const auto way = remote.buffer.PathVelocity(Clock::now());
							velocity = { way[0], way[1], way[2] };
							body = remote.body;
							was = remote.shown;
							remote.air.See((sample->state.flags & Protocol::kJumping) != 0, velocity.z);
							step = Gait::Next(remote.shown, sample->state, sample->held, remote.air);
							if (eventsHere) {
								remote.shown = step.shown;  // else the tick tells the graph (TellGraph from Frame)
							}
							remote.lastDrawn = sample->state;
							remote.hasDrawn = true;
							++remote.drawn;
						}
					}
				}
			}
			if (!ours) {
				originalUpdate(a_this, a_delta);
				return;
			}
			// Its own update never runs; where its friend is, the engine's no-AI update places its 3D. (Its process' part of
			// the AI does run: see ActionHook.)
			if (sample) {
				// On the ground the engine's own movement step may carry it there (ActorEngine.h). In the air or in water it is
				// placed, as it is whenever the engine can't: its character controller would keep it on the ground.
				const auto& to = sample->state;
				const bool  ground = (to.flags & (Protocol::kJumping | Protocol::kSwimming)) == 0;
				if (!ground) {
					ActorEngine::Release(a_this, body);
				}
				if (!ground || !ActorEngine::Move(a_this, { { to.x, to.y, to.z }, velocity, to.heading }, to.cell ? to.cell : to.worldspace, body)) {
					a_this->SetPosition({ to.x, to.y, to.z }, true);
					a_this->SetHeading(to.heading);
				}
				{
					std::scoped_lock l{ lock };
					if (const auto player = players.find(playerId); player != players.end() && player->second.standInId == a_this->GetFormID()) {
						player->second.body = body;
					}
				}
				SetMoveFlags(a_this, step, sample->state);
				// What its graph's Speed and Direction channels give it from now on (SpeedPoll, DirectionPoll).
				const bool again = FreeStuck(a_this, playerId, step.speed > 0.0f);
				drive.Set(a_this, a_this->GetFormID(), { again ? 0.0f : step.speed, step.direction }, Clock::now());
			}
			a_this->UpdateNoAI(a_delta);
			if (sample && eventsHere) {
				TellGraph(a_this, playerId, step, was);
			}
			if (sample) {
				Compare(a_this, playerId);
			}
		}

		// ---- placing and taking away ----
		RE::TESNPC* BaseFor(RE::FormID a_race, bool a_female)
		{
			const auto key = std::pair{ a_race, a_female };
			if (const auto it = bases.find(key); it != bases.end()) {
				return it->second;
			}
			RE::TESNPC* best = nullptr;
			if (const auto data = RE::TESDataHandler::GetSingleton()) {
				for (const auto npc : data->GetFormArray<RE::TESNPC>()) {
					if (!npc || !npc->IsPreset() || !npc->race || npc->race->GetFormID() != a_race || npc->IsFemale() != a_female) {
						continue;
					}
					if (!best || npc->GetFormID() < best->GetFormID()) {
						best = npc;  // the lowest id: every game picks the same one
					}
				}
			}
			bases.emplace(key, best);
			if (best) {
				logs::info("Players: stand-ins of race {:08X} ({}) are made from preset {:08X}", a_race, a_female ? "female" : "male", best->GetFormID());
			} else {
				logs::warn("Players: no character-creation preset of race {:08X} ({}): no stand-in can be made for it", a_race, a_female ? "female" : "male");
			}
			return best;
		}

		bool IsStandInBase(const RE::TESBoundObject* a_base)
		{
			const auto npc = a_base ? a_base->As<RE::TESNPC>() : nullptr;
			return npc && npc->IsPreset();
		}

		bool IsCurrentStandIn(const RE::Actor* a_actor);

		bool InGraveyard(RE::FormID a_id)
		{
			return std::ranges::any_of(graveyard, [&](const Grave& a_grave) { return a_grave.id == a_id; });
		}

		// Sent on its way out of the world (Retire.h): disabled at the next tend, deleted once that is done. a_placedAt:
		// when it was placed (one whose 3D is still loading waits for it); long ago for one this game did not place.
		void SendOut(RE::Actor* a_actor, Clock::time_point a_placedAt)
		{
			const auto id = a_actor->GetFormID();
			if (InGraveyard(id)) {
				return;
			}
			graveyard.push_back({ .actor = a_actor->GetHandle(), .id = id, .placedAt = a_placedAt });
			std::scoped_lock l{ lock };
			retiring[a_actor] = id;
			CountWatched();
		}

		// Those the game took back and made again with their cell are sent out, in the tick they are first seen in. One with
		// no handle or cell is still being taken back (+2DC620 takes the handles; the object may stay listed for a while).
		void SendOutReturned()
		{
			for (const auto id : lost.Returned([](std::uint32_t a_id) {
					 const auto form = RE::TESForm::LookupByID(a_id);
					 if (!form) {
						 return Retire::Lost::Look::kAway;
					 }
					 const auto actor = form->As<RE::Actor>();
					 if (!actor || !IsStandInBase(actor->GetObjectReference()) || IsCurrentStandIn(actor) || actor->IsDeleted() || InGraveyard(a_id)) {
						 return Retire::Lost::Look::kNotOurs;
					 }
					 return actor->IsHandleValid() && actor->GetParentCell() ? Retire::Lost::Look::kBack : Retire::Lost::Look::kAway;
				 })) {
				if (const auto actor = RE::TESForm::LookupByID<RE::Actor>(id)) {
					++lostBack;
					logs::info("Players: old stand-in {:08X} came back with its cell: sent out ({} so far)", id, lostBack);
					SendOut(actor, Clock::now());
				}
			}
		}

		void LetGo(const Grave& a_grave)
		{
			std::scoped_lock l{ lock };
			std::erase_if(retiring, [&](const auto& a_entry) { return a_entry.second == a_grave.id; });
			CountWatched();
		}

		// The graveyard's step for this tick: each stand-in on its way out is disabled, deleted or let go of, as
		// Retire::Next says. a_save: before a save; every one still there is named in the co-save.
		void Tend(bool a_save)
		{
			if (graveyard.empty()) {
				return;
			}
			const auto now = Clock::now();
			const auto tick = GameThread::Ticks();
			std::erase_if(graveyard, [&](Grave& a_grave) {
				const auto actor = a_grave.actor.get();
				if (!actor || actor->GetFormID() != a_grave.id) {
					logs::info("Players: stand-in {:08X} is gone{} (the game let go of it)", a_grave.id, a_grave.deleted ? "" : " before it was deleted");
					LetGo(a_grave);
					if (!a_grave.deleted) {
						lost.Add(a_grave.id);  // its cell's changes may have it: it would come back with the cell
					}
					return true;
				}
				if (a_save) {
					takenForSave.push_back(a_grave.id);
				}
				if (a_grave.deleted) {
					return false;  // held until the game frees it, so the hook never runs its AI meanwhile
				}
				const Retire::Facts facts{
					.has3D = actor->Is3DLoaded(),
					.sincePlaced = now - a_grave.placedAt,
					.sinceDisabled = a_grave.disabledAt ? std::optional{ now - *a_grave.disabledAt } : std::nullopt,
					.ticksSinceDisabled = a_grave.disabledAt ? tick - a_grave.disabledTick : 0,
				};
				switch (Retire::Next(facts)) {
				case Retire::Step::kDisable:
					actor->Disable();
					a_grave.disabledAt = now;
					a_grave.disabledTick = tick;
					logs::info("Players: stand-in {:08X} disabled{}; deleted once the game has taken it out", a_grave.id, a_save ? " before the save" : "");
					break;
				case Retire::Step::kDelete:
					actor->SetDelete(true);
					a_grave.deleted = true;
					logs::info("Players: stand-in {:08X} marked for deletion, {} ms and {} ticks after it was disabled", a_grave.id,
						std::chrono::duration_cast<std::chrono::milliseconds>(*facts.sinceDisabled).count(), facts.ticksSinceDisabled);
					break;
				case Retire::Step::kWait:
					if (Retire::Stuck(facts) && !a_grave.toldStuck) {
						a_grave.toldStuck = true;
						logs::warn("Players: stand-in {:08X} was disabled {} s ago and still has its 3D; left disabled, not deleted", a_grave.id,
							std::chrono::duration_cast<std::chrono::seconds>(*facts.sinceDisabled).count());
					} else if (a_save && !a_grave.disabledAt) {
						logs::info("Players: stand-in {:08X} is still loading its 3D: left as it is for this save (the co-save names it)", a_grave.id);
					}
					break;
				}
				return false;
			});
		}

		// Out of the world, never both disabled and deleted in one frame (Retire.h): its AI stays off meanwhile.
		void TakeAway(std::uint32_t a_id, Remote& a_remote, std::string_view a_why)
		{
			const auto actor = a_remote.standIn.get();
			const bool same = actor && actor->GetFormID() == a_remote.standInId;
			if (same) {
				drive.Erase(actor.get());
				ActorEngine::Forget(actor.get());
				a_remote.body = {};
				SendOut(actor.get(), a_remote.placedAt);
				logs::info("Players: player {}'s stand-in {:08X} taken away ({})", a_id, a_remote.standInId, a_why);
			} else {
				lost.Add(a_remote.standInId);
			}
			{
				std::scoped_lock l{ lock };
				for (auto it = byActor.begin(); it != byActor.end();) {
					it = it->second == a_id ? byActor.erase(it) : std::next(it);
				}
				CountWatched();
				a_remote.shown = {};
				a_remote.standInId = 0;
			}
			a_remote.standIn = {};
			a_remote.dressed = false;
			a_remote.wornShown = 0;
			a_remote.placeAfter = Clock::now() + RESPAWN_AFTER;
		}

		bool SameSpace(const Protocol::PlayerState& a_a, const Protocol::PlayerState& a_b)
		{
			return a_a.cell == a_b.cell && a_a.worldspace == a_b.worldspace;
		}

		float Distance(const Protocol::PlayerState& a_a, const Protocol::PlayerState& a_b)
		{
			return std::hypot(a_a.x - a_b.x, a_a.y - a_b.y, a_a.z - a_b.z);
		}

		void Place(std::uint32_t a_id, Remote& a_remote, const Protocol::PlayerState& a_at)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto race = a_remote.looks->race;  // none, or a runtime form (another game's ID): a Nord
			const auto base = BaseFor(race != 0 && !FormIds::IsRuntime(race) ? race : NORD_RACE, a_remote.looks->female);
			if (!base || !player) {
				a_remote.placeAfter = Clock::now() + 10s;  // said once in the log; looked at again now and then
				return;
			}
			const auto placed = player->PlaceObjectAtMe(base, false);
			const auto actor = placed ? placed->As<RE::Actor>() : nullptr;
			if (!actor) {
				logs::warn("Players: the game placed no actor for player {}", a_id);
				a_remote.placeAfter = Clock::now() + 5s;
				return;
			}
			if (*reinterpret_cast<std::uintptr_t*>(actor) != characterVtable) {
				logs::warn("Players: the stand-in {:08X} is not a Character; taken away", actor->GetFormID());
				SendOut(actor, Clock::now());
				a_remote.placeAfter = Clock::now() + 30s;
				return;
			}
			actor->SetPosition({ a_at.x, a_at.y, a_at.z }, true);
			actor->SetHeading(a_at.heading);
			// Nothing a player does to a stand-in reaches the preset NPC under it: talking, pickpocketing, trading,
			// follower commands and any other activation are all one activation, blocked here (the prompt is hidden
			// too where the game knows that flag). It is a friend, not an NPC with dialogue of its own.
			actor->extraList.SetExtraFlags(static_cast<RE::ExtraFlags::Flag>(
				std::to_underlying(RE::ExtraFlags::Flag::kBlockActivate) | std::to_underlying(RE::ExtraFlags::Flag::kBlockPlayerActivate) |
				std::to_underlying(RE::ExtraFlags::Flag::kBlockActivateText)), true);
			if (!a_remote.name.empty()) {
				actor->SetDisplayName(a_remote.name, true);
			}
			placedThisRun = true;
			a_remote.standIn = actor->GetHandle();
			a_remote.base = base;
			a_remote.dressed = false;
			a_remote.wornShown = 0;
			a_remote.placedAt = Clock::now();
			++a_remote.placed;
			{
				std::scoped_lock l{ lock };
				a_remote.standInId = actor->GetFormID();
				byActor[actor] = a_id;
				CountWatched();
				a_remote.shown = {};
			}
			logs::info("Players: player {}'s stand-in {:08X} placed (base {:08X}) at ({:.0f},{:.0f},{:.0f}) in {:08X}", a_id, a_remote.standInId, base->GetFormID(),
				a_at.x, a_at.y, a_at.z, a_at.cell ? a_at.cell : a_at.worldspace);
		}

		void Dress(std::uint32_t a_id, Remote& a_remote, RE::Actor* a_actor)
		{
			const auto manager = RE::ActorEquipManager::GetSingleton();
			if (!manager || !a_actor->Is3DLoaded()) {
				return;
			}
			std::size_t worn = 0;
			for (const auto id : a_remote.looks->worn) {
				// Another player's game named it: only armor a player can wear (no creature skins, no non-playable
				// pieces), and never a runtime form (FF): that ID is another game's, and here names something else or
				// nothing (FormTranslate drops them; this holds for any that get through).
				if (FormIds::IsRuntime(id)) {
					continue;
				}
				const auto armor = RE::TESForm::LookupByID<RE::TESObjectARMO>(id);
				if (!armor || !armor->GetPlayable()) {
					continue;
				}
				a_actor->AddObjectToContainer(armor, nullptr, 1, nullptr);
				manager->EquipObject(a_actor, armor, nullptr, 1, nullptr, false, true, false, true);
				++worn;
			}
			a_remote.dressed = true;
			a_remote.wornShown = worn;
			logs::info("Players: player {}'s stand-in {:08X} dressed in {} of {} worn items", a_id, a_remote.standInId, worn, a_remote.looks->worn.size());
		}

		// The placed actors of a preset base in the loaded game: stand-ins, or ones a save brought back.
		std::vector<RE::Actor*> PresetActors()
		{
			std::vector<RE::Actor*> out;
			const auto [map, mapLock] = RE::TESForm::GetAllForms();
			if (!map) {
				return out;
			}
			RE::BSReadLockGuard guard{ mapLock };
			for (const auto& [id, form] : *map) {
				if (!form || !form->IsActor() || id < 0xFF000000 || form->IsDeleted()) {
					continue;
				}
				const auto actor = static_cast<RE::Actor*>(form);
				if (actor != RE::PlayerCharacter::GetSingleton() && IsStandInBase(actor->GetObjectReference())) {
					out.push_back(actor);
				}
			}
			return out;
		}

		bool IsCurrentStandIn(const RE::Actor* a_actor)
		{
			for (const auto& [id, remote] : players) {
				if (remote.standInId != 0 && remote.standInId == a_actor->GetFormID()) {
					return true;
				}
			}
			return false;
		}
	}

	bool Install()
	{
		REL::Relocation<std::uintptr_t> vtable{ RE::VTABLE_Character[0] };
		characterVtable = vtable.address();
		if (!VtableHook::Put<UpdateFn>(characterVtable, UPDATE_INDEX, &UpdateHook, originalUpdate, "Character update")) {
			logs::error("Players: without the Character update hook no stand-in is placed");
			return false;
		}
		hooked = true;
		HookActions();
		REL::Relocation<std::uintptr_t> holder{ RE::VTABLE_Character[3] };
		(void)VtableHook::Put<NotifyFn>(holder.address(), 1, &GraphEventHook, originalNotify, "graph events of characters");
		ActorEngine::Install();  // without it, stand-ins are placed each frame as before
		// Without these, stand-ins are placed and moved as before; their legs stand still.
		REL::Relocation<std::uintptr_t> speedChannel{ RE::VTABLE_BSTAnimationGraphDataChannel_Actor_float_ActorSpeedChannel_[0] };
		REL::Relocation<std::uintptr_t> directionChannel{ RE::VTABLE_BSTAnimationGraphDataChannel_Actor_float_ActorDirectionChannel_[0] };
		const bool speed = VtableHook::Put<PollFn>(speedChannel.address(), CHANNEL_POLL_INDEX, &SpeedPoll, originalSpeedPoll, "graph's Speed channel");
		const bool direction = speed && VtableHook::Put<PollFn>(directionChannel.address(), CHANNEL_POLL_INDEX, &DirectionPoll, originalDirectionPoll, "graph's Direction channel");
		if (!direction) {
			logs::warn("Players: the graph's {} channel is not ours: stand-ins' legs won't follow their friends'", speed ? "Direction" : "Speed");
		}
		return true;
	}

	void Joined(std::uint32_t a_playerId, std::string_view a_name)
	{
		std::scoped_lock l{ lock };
		auto& remote = players[a_playerId];
		remote.name = std::string{ a_name };
		// A player who joins again starts their state count over: what the buffer held would turn every new one away.
		remote.buffer = {};
		logs::info("Players: player {} joined ({} here now)", a_playerId, players.size());
	}

	void Left(std::uint32_t a_playerId)
	{
		const auto it = players.find(a_playerId);
		if (it == players.end()) {
			return;
		}
		TakeAway(a_playerId, it->second, "left");
		std::scoped_lock l{ lock };
		players.erase(a_playerId);
		logs::info("Players: player {} left ({} here now)", a_playerId, players.size());
	}

	void Moved(std::uint32_t a_playerId, const Protocol::PlayerState& a_state)
	{
		std::scoped_lock l{ lock };
		if (const auto it = players.find(a_playerId); it != players.end()) {
			it->second.buffer.Push(a_state, Clock::now());
		}
	}

	void Looked(std::uint32_t a_playerId, const Protocol::PlayerLooks& a_looks)
	{
		const auto it = players.find(a_playerId);
		if (it == players.end()) {
			return;
		}
		auto&      remote = it->second;
		const bool changed = remote.looks && *remote.looks != a_looks;
		remote.looks = a_looks;
		logs::info("Players: player {}'s looks: race {:08X}, {}, {} worn items", a_playerId, a_looks.race, a_looks.female ? "female" : "male", a_looks.worn.size());
		if (changed && remote.standInId != 0) {
			TakeAway(a_playerId, remote, "their looks changed");
		}
	}

	void Frame()
	{
		if (players.empty()) {
			return;
		}
		const auto now = Clock::now();
		const auto here = LocalPlayer::InWorld() ? LocalPlayer::Read() : std::nullopt;
		for (auto& [id, remote] : players) {
			std::optional<StateBuffer::Sampled> sample;
			{
				std::scoped_lock l{ lock };
				remote.buffer.Frame(now);
				sample = remote.buffer.Sample(now);
			}
			const auto actor = remote.standIn.get();
			if (remote.standInId != 0 && (!actor || actor->GetFormID() != remote.standInId || actor->IsDeleted() || actor->IsDisabled())) {
				// The game let it go (its cell unloaded, a load): placed again when it may be.
				logs::info("Players: player {}'s stand-in {:08X} is gone from the world", id, remote.standInId);
				TakeAway(id, remote, "gone");
				continue;
			}
			const bool wanted = here && sample && remote.looks && SameSpace(*here, sample->state) && Distance(*here, sample->state) < (actor ? HIDE_BEYOND : SHOW_WITHIN);
			if (!wanted) {
				if (actor) {
					TakeAway(id, remote, !here ? "this game left the world" : !sample ? "no recent state" : "elsewhere");
				}
				continue;
			}
			if (!actor) {
				// Without the hook a stand-in would run its own AI: none is placed.
				if (hooked && now >= remote.placeAfter) {
					Place(id, remote, sample->state);
				}
				continue;
			}
			if (!remote.dressed) {
				Dress(id, remote, actor.get());
			}
			if (now < strideUntil) {
				remote.stride.Look(actor.get(), now);
			}
			if (eventsFromTick && actor->Is3DLoaded()) {
				Gait::Step  step;
				Gait::Shown was;
				{
					std::scoped_lock l{ lock };
					was = remote.shown;
					step = Gait::Next(was, sample->state, sample->held, remote.air);
					remote.shown = step.shown;
				}
				TellGraph(actor.get(), id, step, was);
			}
		}
	}

	void Clear()
	{
		for (auto& [id, remote] : players) {
			TakeAway(id, remote, "the session ended");
		}
		// The graveyard goes on (TendGraveyard, each tick, session or not).
		drive.Clear();
		ActorEngine::Clear();
		std::scoped_lock l{ lock };
		players.clear();
		byActor.clear();
		CountWatched();
	}

	void TendGraveyard()
	{
		SendOutReturned();
		Tend(false);
	}

	void ForgetStandIns()
	{
		drive.Clear();
		ActorEngine::Clear();
		std::scoped_lock l{ lock };
		for (auto& [id, remote] : players) {
			remote.standIn = {};
			remote.standInId = 0;
			remote.body = {};
			remote.dressed = false;
			remote.shown = {};
			remote.buffer.Clear();  // the states before the load are of another moment
		}
		byActor.clear();
		// Those on their way out go with the world too: the load lets go of every reference this game placed.
		retiring.clear();
		graveyard.clear();
		lost.Clear();  // the loaded save's own are named by its co-save (AfterLoad)
		CountWatched();
	}

	void BeforeSave()
	{
		takenForSave.clear();
		std::size_t taken = 0;
		for (auto& [id, remote] : players) {
			if (remote.standInId != 0) {
				TakeAway(id, remote, "a save is written");
				++taken;
			}
		}
		// And any other placed preset actor (one an earlier save brought back that a sweep missed): none is saved.
		for (const auto actor : SweepWanted() ? PresetActors() : std::vector<RE::Actor*>{}) {
			if (!actor->IsDisabled() && !InGraveyard(actor->GetFormID())) {
				SendOut(actor, {});
				++taken;
			}
		}
		// Each is disabled now, so none stands in the world the save is made of; none is deleted in the same frame
		// (Retire.h: that crashed both games). Those disabled a while ago are deleted now; the others a second after the
		// save, and the co-save names them all, so a load of this save removes any it kept.
		Tend(true);
		// And those put by with an unloaded cell: the save keeps them there, and they would come back with it.
		for (const auto id : lost.Ids()) {
			if (std::ranges::find(takenForSave, id) == takenForSave.end()) {
				takenForSave.push_back(id);
			}
		}
		if (taken > 0 || !takenForSave.empty() || !players.empty()) {
			logs::info("Save: {} stand-in(s) taken out of the world before the save, {} named in the co-save; placed again after", taken, takenForSave.size());
		}
	}

	void WriteCoSave(SKSE::SerializationInterface* a_intf)
	{
		if (takenForSave.empty()) {
			return;
		}
		if (!a_intf->OpenRecord(COSAVE_STANDINS, COSAVE_STANDINS_VERSION)) {
			logs::warn("Co-save: could not open the stand-ins record");
			return;
		}
		const auto count = static_cast<std::uint32_t>(takenForSave.size());
		a_intf->WriteRecordData(&count, sizeof(count));
		a_intf->WriteRecordData(takenForSave.data(), static_cast<std::uint32_t>(takenForSave.size() * sizeof(RE::FormID)));
		logs::info("Co-save: {} stand-in id(s) written, to be removed should a load bring any back", count);
		takenForSave.clear();
	}

	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		namedByLoad.clear();
		coSaveRecord = true;
		std::uint32_t count = 0;
		if (a_version != COSAVE_STANDINS_VERSION || a_length < sizeof(count) || a_intf->ReadRecordData(&count, sizeof(count)) != sizeof(count) ||
			count > 1024 || a_length != sizeof(count) + count * sizeof(RE::FormID)) {
			logs::warn("Co-save: a stand-ins record that can't be read (version {}, {} bytes); the load's sweep still runs", a_version, a_length);
			return;
		}
		namedByLoad.resize(count);
		const auto bytes = count * static_cast<std::uint32_t>(sizeof(RE::FormID));
		if (const auto read = a_intf->ReadRecordData(namedByLoad.data(), bytes); read != bytes) {
			logs::warn("Co-save: the stand-ins record gave {} of {} bytes; the load's sweep still runs", read, bytes);
		}
		logs::info("Co-save: this save was written with {} stand-in(s) taken out", count);
	}

	void AfterLoad()
	{
		std::size_t named = 0;
		for (const auto id : namedByLoad) {
			const auto actor = RE::TESForm::LookupByID<RE::Actor>(id);
			if (actor && IsStandInBase(actor->GetObjectReference()) && !actor->IsDeleted()) {
				SendOut(actor, {});
				++named;
			} else if (!actor) {
				lost.Add(id);  // in no loaded cell, if the save kept it at all: sent out when its cell loads
			}
		}
		std::size_t swept = 0;
		for (const auto actor : SweepWanted() ? PresetActors() : std::vector<RE::Actor*>{}) {
			if (!IsCurrentStandIn(actor) && !actor->IsDisabled() && !InGraveyard(actor->GetFormID())) {
				SendOut(actor, {});
				++swept;
			}
		}
		if (named + swept > 0) {
			// Those the co-save names are expected (a save is written with them on their way out); one it does not is not.
			spdlog::log(swept > 0 ? spdlog::level::warn : spdlog::level::info, "Load: removed {} stand-in(s) the save brought back ({} named by the co-save, {} found by the sweep)", named + swept, named, swept);
		} else {
			logs::info("Load: no stand-in in this save (the co-save named {}{})", namedByLoad.size(), SweepWanted() ? "" : "; no sweep: no session or stand-in in this game");
		}
		namedByLoad.clear();
		coSaveRecord = false;
	}

	std::size_t Count()
	{
		return players.size();
	}

	RE::Actor* StandInOf(std::uint32_t a_playerId)
	{
		const auto it = players.find(a_playerId);
		if (it == players.end()) {
			return nullptr;
		}
		const auto actor = it->second.standIn.get();
		if (!actor || actor->IsDisabled() || actor->IsDeleted() || !actor->Is3DLoaded()) {
			return nullptr;
		}
		return actor.get();
	}

	std::string Describe()
	{
		strideUntil = Clock::now() + 30s;
		std::size_t disabled = 0;
		std::size_t deleted = 0;
		for (const auto& grave : graveyard) {
			disabled += grave.disabledAt && !grave.deleted ? 1 : 0;
			deleted += grave.deleted ? 1 : 0;
		}
		std::string out = std::format("players={} standins={} leaving={} (disabled={} deleted={}) lost={} (back={}) driven speed={} direction={} channels={} posesKept={} drivenKept={} freed={} retold={} from={} {}", players.size(),
			standIns.load(), graveyard.size(), disabled, deleted, lost.Ids().size(), lostBack, speedsDriven.load(), directionsDriven.load(), drive.Size(), posesKept.load(), drivenKept.load(), freed.load(), retold.load(), eventsFromTick ? "tick" : "hook", ActorEngine::Describe());
		const auto  here = LocalPlayer::Read();
		// What each stand-in really has on: the armor its inventory holds as worn, not what its friend's looks named (the
		// rig's `forms` step checks an item is on the actor). Read before the lock: the game's inventory has its own.
		std::unordered_map<std::uint32_t, std::string> equipped;
		for (const auto& [id, remote] : players) {
			const auto actor = remote.standIn.get();
			if (!actor) {
				continue;
			}
			std::vector<RE::FormID> ids;
			for (const auto& [item, data] : actor->GetInventory([](RE::TESBoundObject& a_object) { return a_object.IsArmor(); })) {
				if (data.first > 0 && data.second && data.second->IsWorn()) {
					ids.push_back(item->GetFormID());
				}
			}
			std::ranges::sort(ids);
			auto& list = equipped[id];
			for (const auto item : ids) {
				list += std::format("{}{:08X}", list.empty() ? "" : ",", item);
			}
		}
		std::scoped_lock l{ lock };
		for (const auto& [id, remote] : players) {
			const auto actor = remote.standIn.get();
			std::string at = "none";
			if (actor) {
				const auto p = actor->GetPosition();
				at = std::format("({:.0f},{:.0f},{:.0f}) heading={:.3f}", p.x, p.y, p.z, actor->GetAngleZ());
			}
			// What its graph reads now: Speed and Direction (the channels' values, its friend's while it is driven) and the
			// SpeedSampled its graph made of them (what its legs cycle at).
			const auto graphFloat = [&](std::string_view a_name, std::string_view a_format) -> std::string {
				float v = 0.0f;
				return actor && actor->GetGraphVariableFloat(Name(a_name), v) ? std::vformat(a_format, std::make_format_args(v)) : std::string{ "none" };
			};
			const auto& newest = remote.buffer.snapshots.empty() ? std::optional<Protocol::PlayerState>{} : std::optional{ remote.buffer.snapshots.back().state };
			out += std::format(" | player {} standin={:08X} placed={} dressed={} at={} target={} graphSpeed={} graphDir={} graphSampled={} shown={}{}{}{} stride={} drawn={} refused={}{} taken={} states={} newest={} dist={}",
				id, remote.standInId, remote.placed, remote.dressed ? 1 : 0, at,
				remote.hasDrawn ? std::format("({:.0f},{:.0f},{:.0f}) speed={:.0f} dir={:.3f} flags={:#04x}", remote.lastDrawn.x, remote.lastDrawn.y, remote.lastDrawn.z, remote.lastDrawn.speed,
					Protocol::UnpackDirection(remote.lastDrawn.direction), remote.lastDrawn.flags) : "none",
				graphFloat("Speed", "{:.0f}"), graphFloat("Direction", "{:.3f}"), graphFloat("SpeedSampled", "{:.0f}"), remote.shown.moving ? "m" : "-", remote.shown.sneaking ? "s" : "-", remote.shown.sprinting ? "r" : "-",
				remote.shown.inAir ? "j" : "-", remote.stride.Read(Clock::now()), remote.drawn, remote.refusedEvents, remote.lastRefused.empty() ? "" : " last=" + remote.lastRefused, remote.takenEvents,
				remote.buffer.snapshots.size(),
				newest ? std::format("({:.0f},{:.0f},{:.0f}) in {:08X}", newest->x, newest->y, newest->z, newest->cell ? newest->cell : newest->worldspace) : "none",
				here && newest ? std::format("{:.0f}", SameSpace(*here, *newest) ? Distance(*here, *newest) : -1.0f) : "?");
			// Whose name the stand-in shows (never the name itself: friend = its player's, base = its preset's own),
			// and whether this game's crosshair is on it (the rig's activation check).
			std::string_view named = "none";
			bool             aimed = false;
			if (actor) {
				const auto shown = actor->GetDisplayFullName();
				const auto baseName = remote.base ? remote.base->GetName() : nullptr;
				const std::string_view text = shown ? shown : "";
				named = text.empty() ? "empty" : (!remote.name.empty() && text == remote.name) ? "friend" : (baseName && text == baseName) ? "base" : "other";
				if (const auto pick = RE::CrosshairPickData::GetSingleton()) {
					aimed = pick->GetActiveTarget().get().get() == actor.get();
				}
			}
			// What it wears: how many of the items its friend's game named it was dressed in, their form IDs in this game as
			// the looks named them (wornIds), and the armor the stand-in really has on (equippedIds: what the rig checks).
			std::string wornIds;
			if (remote.looks) {
				for (const auto item : remote.looks->worn) {
					wornIds += std::format("{}{:08X}", wornIds.empty() ? "" : ",", item);
				}
			}
			const auto on = equipped.find(id);
			out += std::format(" named={} aimed={} race={:08X} worn={}/{} wornIds={} equippedIds={}", named, aimed ? 1 : 0, remote.looks ? remote.looks->race : 0u, remote.wornShown,
				remote.looks ? remote.looks->worn.size() : 0u, wornIds.empty() ? "none" : wornIds, on == equipped.end() || on->second.empty() ? "none" : on->second);
		}
		return out;
	}

	std::string Strays()
	{
		const auto  actors = PresetActors();
		std::size_t live = 0;
		std::string list;
		for (const auto actor : actors) {
			if (actor->IsDisabled()) {
				continue;
			}
			++live;
			if (list.size() < 400) {
				// A cell's unloading takes its actors' handles away (+2DC620) and may leave the object behind for a while: one
				// with no handle, cell or 3D is out of the world though it is still listed.
				const auto cell = actor->GetParentCell();
				list += std::format(" {:08X}({}handle={},cell={:08X},attached={},3d={},refs={})", actor->GetFormID(), IsCurrentStandIn(actor) ? "ours," : "",
					actor->IsHandleValid() ? 1 : 0, cell ? cell->GetFormID() : 0, cell && cell->IsAttached() ? 1 : 0, actor->Is3DLoaded() ? 1 : 0, actor->QRefCount());
			}
		}
		std::size_t ours = 0;
		for (const auto& [id, remote] : players) {
			ours += remote.standInId != 0 ? 1 : 0;
		}
		return std::format("strays={} standins={} presetActors={}{}", live - (std::min)(live, ours), ours, live, list);
	}

	std::string Graph(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		if (words.size() == 2 && words[0] == "from" && (words[1] == "hook" || words[1] == "tick")) {
			eventsFromTick = words[1] == "tick";
			logs::info("Players: the stand-ins' graph events are sent from the {} from now on", eventsFromTick ? "tick" : "update hook");
			return std::format("graph events from the {}", words[1]);
		}
		const bool self = !words.empty() && words[0] == "self";  // this game's own player, to compare a stand-in with
		const auto id = words.empty() || self ? std::nullopt : DevLine::Number(words[0]);
		if (!id && !self) {
			return "error: usage: graph <player id> [vars | event <name> | float <name> | bool <name> | int <name>] | graph self [the same] | graph from hook|tick";
		}
		RE::NiPointer<RE::Actor> actor;
		if (self) {
			actor.reset(RE::PlayerCharacter::GetSingleton());
		} else if (const auto it = players.find(static_cast<std::uint32_t>(*id)); it != players.end()) {
			actor = it->second.standIn.get();
		}
		if (!actor) {
			return "error: that player has no stand-in";
		}
		const auto what = words.size() > 1 ? words[1] : std::string_view{ "vars" };
		if (what == "event" && words.size() == 3) {
			const bool taken = actor->NotifyAnimationGraph(Name(words[2]));
			logs::info("Players: graph event {} sent to {:08X}: {}", words[2], actor->GetFormID(), taken ? "taken" : "refused");
			return std::format("event {} {}", words[2], taken ? "taken" : "refused");
		}
		if ((what == "float" || what == "bool" || what == "int") && words.size() == 3) {
			if (what == "float") {
				float v = 0;
				return actor->GetGraphVariableFloat(Name(words[2]), v) ? std::format("{}={}", words[2], v) : std::format("{}: none", words[2]);
			}
			if (what == "bool") {
				bool v = false;
				return actor->GetGraphVariableBool(Name(words[2]), v) ? std::format("{}={}", words[2], v ? 1 : 0) : std::format("{}: none", words[2]);
			}
			std::int32_t v = 0;
			return actor->GetGraphVariableInt(Name(words[2]), v) ? std::format("{}={}", words[2], v) : std::format("{}: none", words[2]);
		}
		return GraphReadings(actor.get());
	}
}
