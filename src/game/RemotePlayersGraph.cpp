#include "game/RemotePlayers.h"

#include "ActionLog.h"
#include "Numbers.h"
#include "Protocol.h"
#include "game/ActorEngine.h"
#include "game/EngineDrive.h"
#include "game/EntryHook.h"
#include "game/Furniture.h"
#include "game/Gait.h"
#include "game/GaitDrive.h"
#include "game/MoveActions.h"
#include "game/NpcRules.h"
#include "game/Reactions.h"
#include "game/RemotePlayersParts.h"
#include "game/Riding.h"
#include "game/StandInRules.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <format>
#include <map>
#include <mutex>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <Windows.h>

// wingdi.h makes a macro of the name of BGSDefaultObjectManager's own function.
#undef GetObject

// What a stand-in's graph is told and what it is kept from: the speed, direction, pitch and flight its channels are given, its friend's
// steps, actions and casts, the idles and lines the engine would pick for it, and the way out when it is stuck. The hooks run on
// the engine's threads.
namespace RemotePlayers
{
	inline namespace Parts
	{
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
		constexpr std::size_t CHANNEL_VALUE = 0x18;
		constexpr std::size_t CHANNEL_SCALE = 0x24;
		constexpr std::size_t CHANNEL_ACTOR = 0x28;
		constexpr std::size_t PROCESS_DIRECTION = 0xB8;  // radians, what +6AF1B0 reads
		constexpr std::size_t PROCESS_SPEED = 0x2A8;     // what +6AF0D0 reads
		PollFn originalSpeedPoll = nullptr;
		PollFn originalDirectionPoll = nullptr;

		GaitDrive::Table<const RE::Actor*> drive;
		// The channel values given to stand-ins' graphs (dev `standins`: driven=).
		std::atomic<std::uint64_t> speedsDriven{ 0 };
		std::atomic<std::uint64_t> directionsDriven{ 0 };

		// The values to give a channel's actor, if it is a stand-in or an NPC copy this game moves. The polls run as graphs
		// update, on the game's job threads: only the table's own lock is taken (GaitDrive.h), never the players' one.
		std::optional<GaitDrive::Values> DrivenFor(void* a_channel, std::size_t a_actorAt = CHANNEL_ACTOR)
		{
			if (!Watching()) {
				return std::nullopt;
			}
			const auto actor = *reinterpret_cast<RE::Actor* const*>(static_cast<std::byte*>(a_channel) + a_actorAt);
			return actor ? drive.Get(actor, actor->GetFormID(), Clock::now()) : std::nullopt;
		}

		float& FloatAt(void* a_object, std::size_t a_offset)
		{
			return *reinterpret_cast<float*>(static_cast<std::byte*>(a_object) + a_offset);
		}

		// The engine's own poll, with a_value in place of what the actor's process holds at a_offset.
		void PollWith(PollFn a_poll, void* a_channel, bool a_flag, std::size_t a_offset, float a_value, std::size_t a_actorAt = CHANNEL_ACTOR)
		{
			const auto actor = *reinterpret_cast<RE::Actor* const*>(static_cast<std::byte*>(a_channel) + a_actorAt);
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

		// ---- a flyer's graph: TurnDelta, PitchDelta and TargetSpeed (Protocol::NpcGraph) ----
		// A dragon's flight graph blends by three more channels' values: <..., ActorTurnDeltaChannel>, <..., ActorPitchDeltaChannel>
		// and <..., ActorTargetSpeedChannel>, read from the actor's movement as Speed is, so none of them moves for a copy whose
		// AI is off (it flew straight, its wings as at rest). They are hooked as Speed's is, and a copy of a flyer in the air
		// has its runner's values written after the engine's. Where each keeps its actor, from its poll (Skyrim SE 1.7.104):
		// TurnDelta at 28, as Speed does, its last raw turn being at 20 (+6C0980); PitchDelta and TargetSpeed, which keep no
		// data of their own, at 20 (+6C07F0, +6C08E0). The dev command `standins` counts what was driven.
		constexpr std::size_t               BARE_CHANNEL_ACTOR = 0x20;
		PollFn                              originalTurnDeltaPoll = nullptr;
		PollFn                              originalPitchDeltaPoll = nullptr;
		PollFn                              originalTargetSpeedPoll = nullptr;
		std::atomic<std::uint64_t>          flightDriven{ 0 };

		std::optional<GaitDrive::Values> FlightFor(void* a_channel, std::size_t a_actorAt)
		{
			if (!drive.AnyFlight() || !Watching()) {
				return std::nullopt;
			}
			const auto actor = *reinterpret_cast<RE::Actor* const*>(static_cast<std::byte*>(a_channel) + a_actorAt);
			const auto values = actor ? drive.Get(actor, actor->GetFormID(), Clock::now()) : std::nullopt;
			return values && values->flight ? values : std::nullopt;
		}

		void TurnDeltaPoll(void* a_channel, bool a_flag)
		{
			originalTurnDeltaPoll(a_channel, a_flag);
			if (const auto values = FlightFor(a_channel, CHANNEL_ACTOR)) {
				FloatAt(a_channel, CHANNEL_VALUE) = values->turnDelta;
				flightDriven.fetch_add(1, std::memory_order_relaxed);
			}
		}

		void PitchDeltaPoll(void* a_channel, bool a_flag)
		{
			originalPitchDeltaPoll(a_channel, a_flag);
			if (const auto values = FlightFor(a_channel, BARE_CHANNEL_ACTOR)) {
				FloatAt(a_channel, CHANNEL_VALUE) = values->pitchDelta;
				flightDriven.fetch_add(1, std::memory_order_relaxed);
			}
		}

		void TargetSpeedPoll(void* a_channel, bool a_flag)
		{
			originalTargetSpeedPoll(a_channel, a_flag);
			if (const auto values = FlightFor(a_channel, BARE_CHANNEL_ACTOR)) {
				FloatAt(a_channel, CHANNEL_VALUE) = values->targetSpeed;
				flightDriven.fetch_add(1, std::memory_order_relaxed);
			}
		}

		// ---- where a friend looks: the graph's Pitch (Gait::LookPitch) ----
		// The game gives its own player's graph the pitch it looks at through <..., ActorPitchChannel>: its poll (+6C07A0)
		// reads the process' pitch (middle-high +B0, through +7C6B70 and +6AF1D0) times the game's 57.29578 (+182480C), and
		// for the player only, the movement update (+67C380) sets that pitch to minus its angle x each frame (+723430). A
		// stand-in is no player, so its graph read its movement controller's pitch: level. The poll is hooked as Speed's
		// is: for the time of the engine's own poll a stand-in's process holds its friend's pitch, the engine makes the
		// graph's value of it, and the process gets its own back. The channel keeps no data of its own: its actor is at 20
		// (+6B0650 builds it). NPC copies are left to the engine: their runner sends their angle x, which is not what an
		// NPC's channel reads (its movement controller's pitch, set in the air or water only).
		constexpr std::size_t      PROCESS_PITCH = 0xB0;  // radians, up positive: what +6AF1D0 reads
		PollFn                     originalPitchPoll = nullptr;
		std::atomic<std::uint64_t> pitchesDriven{ 0 };

		void PitchPoll(void* a_channel, bool a_flag)
		{
			const auto values = DrivenFor(a_channel, BARE_CHANNEL_ACTOR);
			if (values && values->look) {
				PollWith(originalPitchPoll, a_channel, a_flag, PROCESS_PITCH, values->lookPitch, BARE_CHANNEL_ACTOR);
				pitchesDriven.fetch_add(1, std::memory_order_relaxed);
			} else {
				originalPitchPoll(a_channel, a_flag);
			}
		}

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

		std::atomic<std::uint64_t> jumpsMade{ 0 };     // stand-ins' jumps the engine made (MoveActions::Jump; dev `standins`: jumps=)
		std::atomic<std::uint64_t> jumpsRefused{ 0 };  // and those it did not make, each time asked (jumpsRefused=)

		// ---- a friend's cast, the game's way (StandInRules::CastPlayOf, CastDoOf) ----
		// A hand's cast is its magic caster's: the graph's cast events only follow it. The caster asked for a cast as the
		// player's attack press asks it (+7B1FB0): MagicCaster's request (+5CA260) sets the spell and the target (none: a
		// stand-in aims as its friend does), the state 1, and calls RequestCastImpl (+5BF370), which sets the graph's
		// bWantCastLeft/Right. The graph's BeginCast annotation then starts the charge (+7CC870) and the caster does the
		// hand's actions; its update runs in the process update a stand-in gets (+679D50 calls Actor +6D7850, which updates
		// each caster).
		bool AskCast(RE::MagicCaster* a_caster, RE::MagicItem* a_spell)
		{
			using Fn = bool (*)(RE::MagicCaster*, RE::MagicItem*, RE::TESObjectREFR*, std::uint8_t);
			static REL::Relocation<Fn> ask{ REL::RelocationID(33623, 34401) };  // +5CA260; SE +54C300
			return ask(a_caster, a_spell, nullptr, 0);
		}

		// Both hands' one spell, as a dual cast: the actor's own dual request (+6D6930: both hands the same spell, no caster
		// under way; the left caster asked, dual), as the player's dual press does it.
		bool AskDualCast(RE::Actor* a_actor)
		{
			using Fn = bool (*)(RE::Actor*, RE::TESObjectREFR*);
			static REL::Relocation<Fn> ask{ REL::RelocationID(37813, 38762) };  // +6D6930; SE +631F20
			return ask(a_actor, nullptr);
		}

		// A ready fire-and-forget spell let go, as the player's release does it (+7B3FE0, state 3): the caster's state 4 and
		// its StartCastImpl (+5CDC00), which does the hand's release action.
		void StartCast(RE::MagicCaster* a_caster)
		{
			using Fn = void (*)(RE::MagicCaster*);
			static REL::Relocation<Fn> start{ REL::RelocationID(33665, 34445) };  // +5CDC00; SE +54FA30
			start(a_caster);
		}

		// The hand's spell and caster an event names (the left one for a dual cast), or none.
		std::pair<RE::MagicItem*, RE::MagicCaster*> HandCaster(RE::Actor* a_actor, StandInRules::CastHand a_hand)
		{
			const bool right = a_hand == StandInRules::CastHand::kRight;
			const auto spell = a_actor->GetActorRuntimeData().selectedSpells[right ? RE::Actor::SlotTypes::kRightHand : RE::Actor::SlotTypes::kLeftHand];
			const auto caster = spell ? a_actor->GetMagicCaster(right ? RE::MagicSystem::CastingSource::kRightHand : RE::MagicSystem::CastingSource::kLeftHand) : nullptr;
			return { spell, caster };
		}

		enum class Played : std::uint8_t
		{
			kTaken,
			kRefused,  // counted turned away, tried again a while (ACTION_RETRY)
			kWaits,    // its caster is not there yet: tried again a while, counted turned away only if it never gets there
		};

		// A friend's action on its stand-in: a hand's cast step on that hand's caster (CastDoOf), any other event, and a cast
		// step of a hand that holds no spell, bare on its graph (Reactions::Play: a stagger as far and the same way as its
		// friend's).
		Played PlayAction(RE::Actor* a_actor, const NpcRules::Event& a_event)
		{
			const auto bare = [&] { return Reactions::Play(a_actor, a_event) ? Played::kTaken : Played::kRefused; };
			const auto cast = StandInRules::CastPlayOf(a_event.name);
			const auto [spell, caster] = cast ? HandCaster(a_actor, cast->hand) : std::pair<RE::MagicItem*, RE::MagicCaster*>{};
			if (!caster) {
				return bare();
			}
			const auto taken = [](bool a_taken) { return a_taken ? Played::kTaken : Played::kRefused; };
			const bool held = spell->GetCastingType() == RE::MagicSystem::CastingType::kConcentration;
			switch (StandInRules::CastDoOf(cast->step, caster->state.underlying(), held)) {
			case StandInRules::CastDo::kAsk:
				return taken(cast->hand == StandInRules::CastHand::kDual ? AskDualCast(a_actor) : AskCast(caster, spell));
			case StandInRules::CastDo::kCast:
				StartCast(caster);
				return Played::kTaken;
			case StandInRules::CastDo::kInterrupt:
				ActionLog::Did("interrupt a cast", 0u);
				caster->InterruptCast(false);
				return Played::kTaken;
			case StandInRules::CastDo::kShown:
				return Played::kTaken;
			case StandInRules::CastDo::kWait:
				return Played::kWaits;
			case StandInRules::CastDo::kBare:
				break;
			}
			return bare();
		}

		// What a stand-in's hands read when a cast step of its friend's was turned away: each hand's spell and caster state,
		// and the graph variables its magic goes by (RequestCastImpl's bWantCast*, the cast-ready bM?h_Ready +6CBC60, the
		// hands' equip types +6D9A20 sets), each as it reads or "none".
		std::string MagicReadings(RE::Actor* a_actor)
		{
			std::string out;
			for (const auto hand : { StandInRules::CastHand::kLeft, StandInRules::CastHand::kRight }) {
				const auto [spell, caster] = HandCaster(a_actor, hand);
				out += std::format("{}{}={:08X}/{}", out.empty() ? "" : " ", hand == StandInRules::CastHand::kLeft ? "left" : "right", spell ? spell->GetFormID() : 0,
					caster ? std::to_string(caster->state.underlying()) : "-");
			}
			for (const auto name : { "bWantCastLeft", "bWantCastRight", "bMLh_Ready", "bMRh_Ready", "IsEquipping" }) {
				bool v = false;
				out += a_actor->GetGraphVariableBool(Name(name), v) ? std::format(" {}={}", name, v ? 1 : 0) : std::format(" {}=none", name);
			}
			for (const auto name : { "iLeftHandEquipped", "iRightHandEquipped", "iLeftHandType", "iRightHandType" }) {
				std::int32_t v = 0;
				out += a_actor->GetGraphVariableInt(Name(name), v) ? std::format(" {}={}", name, v) : std::format(" {}=none", name);
			}
			if (const auto state = a_actor->AsActorState()) {
				out += std::format(" weapon={}", std::to_underlying(state->GetWeaponState()));
			}
			return out;
		}

		// Sends a step's events to a stand-in's graph and keeps the count of those taken and turned away. A start turned away
		// is sent again next time, alone (Gait::Settle).
		void TellGraph(RE::Actor* a_actor, std::uint32_t a_player, const Gait::Step& a_step)
		{
			if (a_step.events.empty()) {
				return;
			}
			std::vector<std::pair<std::string_view, bool>> results;
			results.reserve(a_step.events.size());
			std::string   refused;
			std::uint64_t taken = 0;
			std::uint64_t refusals = 0;
			const Own own;
			for (const auto event : a_step.events) {
				// placed each frame (dev: standins move off, or no hook) its controller makes no fall or landing: the graph is told
				auto       teller = Gait::TellerOf(event);
				const bool jumpy = teller == Gait::Teller::kJump || teller == Gait::Teller::kEngine;
				if (jumpy && !ActorEngine::On()) {
					teller = Gait::Teller::kGraph;
				}
				if (teller == Gait::Teller::kEngine) {
					results.emplace_back(event, true);
					continue;
				}
				if (teller == Gait::Teller::kJump) {
					// Refused while the body is still up from the last one, or by the action's own conditions (a stagger, a swing):
					// asked again as long as its friend goes up (Gait::Settle), and not after.
					const bool jumped = MoveActions::Jump(a_actor);
					jumped ? ++jumpsMade : ++jumpsRefused;
					results.emplace_back(event, jumped);
					continue;
				}
				ActionLog::Often("animation event or action by", a_actor);
				const bool ok = teller == Gait::Teller::kSneak  ? MoveActions::Sneak(a_actor, event == Gait::SNEAK_START) :
				                teller == Gait::Teller::kSprint ? MoveActions::Sprint(a_actor, event == Gait::SPRINT_START) :
				                                                  a_actor->NotifyAnimationGraph(Name(event));  // engine-direct: only the jumps of a stand-in placed each frame (dev: standins move off), which +675110 can't carry
				results.emplace_back(event, ok);
				if (ok) {
					++taken;
				} else {
					refused = event;
					++refusals;
				}
			}
			const auto settled = Gait::Settle(a_step.shown, results);
			// What the graph is doing as it turns an event away, read before the lock: nothing of the game is called under it.
			// Once for each event it goes on turning away: that one is sent again every update.
			const auto isNews = [&] {
				std::scoped_lock l{ lock };
				const auto       player = players.find(a_player);
				return player != players.end() && player->second.lastRefused != refused;
			};
			const std::string readings = !refused.empty() && isNews() ? GraphReadings(a_actor) : std::string{};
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
			remote.shown = settled;
			remote.lastEvent = std::format("{}{}", results.back().second ? "" : "-", results.back().first);
			remote.lastEventAt = Clock::now();
			if (!refused.empty()) {
				remote.refusedEvents += refusals;
				if (remote.lastRefused != refused) {
					logs::info("Players: player {}'s stand-in {:08X}: its graph turned {} away ({} times so far; sent from the {}):{}", a_player, remote.standInId,
						refused, remote.refusedEvents, eventsFromTick ? "tick" : "update", readings.substr(std::min<std::size_t>(readings.size(), 8)));
				}
				remote.lastRefused = refused;
			}
		}

		// Standing poses. The hooked update is not all of an actor's AI: the process lists run the rest on their own (+679D50,
		// for an actor with kProcessMe; its process' part is +6E67C0 -> +704C70), and there an actor that stands is given a
		// random pose (+6F22F0, which tries the default action ActionIdle through +6F0A20). Six in ten of a person's are "animation driven"
		// (the game's idles AnimationDrivenIdleRoot: a hand on the hip), which a graph leaves only when told to stop. An
		// NPC's AI tells it before it walks; nothing told a stand-in's, so its graph turned the walk and SprintStart away
		// and it glided along, hand on hip. A player's own character has none of these poses, so a stand-in is given none.
		//
		// A copy of an NPC another game runs is no different: its own process picks poses here that its runner's NPC does not
		// make, on top of those that come as its runner's graph events (NpcSync). So it is given none either while this game
		// moves it (the leg channels' table knows it: GaitDrive.h). Not in or by furniture, nor on the way in or out: each
		// game's engine plays the furniture's own idles (Furniture.h), and this pick is what makes them.
		//
		// The pick is stopped where every way to it ends: AIProcess::SetupSpecialIdle (+6F0A20), asked for ActionIdle (0x40)
		// with no idle named. +6F22F0 asks it from four places (+706C93 and +705221 in +704C70, +746AAE, +8F8767), and
		// +6F1BF0, +6F1FD0, +70D2F0, +7319D0, +788C60, +7FADF0 and others ask it themselves. An idle asked for by name (a
		// script's, a furniture's, a killmove's) goes through, the first few said: the next to look at if one still sticks.
		//
		// kProcessMe can't be taken off instead: without it the game no longer calls the update we move the stand-in in
		// (+7833D0 calls the no-AI one).
		// Its first instruction (mov [rsp+18h], r8d), of the 5 bytes a jump takes and the same wherever it stands.
		constexpr std::array<std::uint8_t, 5> SPECIAL_IDLE_START{ 0x44, 0x89, 0x44, 0x24, 0x18 };
		constexpr std::size_t                 OTHER_IDLES = 12;  // the idles let through that are said, each once
		using SpecialIdleFn = bool (*)(RE::AIProcess*, RE::Actor*, RE::DEFAULT_OBJECT, RE::TESIdleForm*, bool, bool, RE::TESObjectREFR*);
		SpecialIdleFn              originalSpecialIdle = nullptr;
		std::vector<std::pair<std::uint32_t, RE::FormID>> otherIdles;  // under lock
		std::atomic<std::uint64_t> heldOffCopies{ 0 };  // sheathes of the game's own turned away from copies of NPCs (KeptOut)
		std::atomic<std::uint64_t> posesKept{ 0 };  // picks not made for stand-ins and copies (dev `standins`: posesKept=)
		std::atomic<std::uint64_t> drivenKept{ 0 };  // StartIdleAnimationDriven turned away from stand-ins (dev `standins`: drivenKept=)
		std::atomic<std::uint64_t> drivenKeptCopies{ 0 };  // and from copies of NPCs (drivenKeptCopies=)
		std::atomic<std::uint64_t> freed{ 0 };      // graphs freed by FreeStuck (freed=)
		std::atomic<std::uint64_t> retold{ 0 };     // sneaks and sprints told again by Compare (retold=)

		// A stand-in of ours, in the world or on its way out, by its form id too: the game may have put another actor where a
		// freed one was. Under lock.
		bool IsOursUnderLock(RE::Actor* a_actor)
		{
			if (const auto gone = retiring.find(a_actor); gone != retiring.end() && gone->second == a_actor->GetFormID()) {
				return true;
			}
			if (const auto ghost = ghosts.find(a_actor); ghost != ghosts.end() && ghost->second == a_actor->GetFormID()) {
				return true;
			}
			const auto it = byActor.find(a_actor);
			const auto player = it != byActor.end() ? players.find(it->second) : players.end();
			return player != players.end() && player->second.standInId == a_actor->GetFormID();
		}

		// Whether the game has this actor in, or on its way in or out of, a seat, a bed or a saddle.
		bool SitsOrRides(RE::Actor* a_actor)
		{
			const auto state = a_actor->AsActorState();
			return state && state->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal;
		}

		// A stand-in or a copy of an NPC this game moves. Any thread.
		bool IsMoved(RE::Actor* a_actor)
		{
			if (copies.load(std::memory_order_relaxed) != 0 && drive.Get(a_actor, a_actor->GetFormID(), Clock::now())) {
				return true;
			}
			if (watched.load(std::memory_order_relaxed) == 0) {
				return false;
			}
			std::scoped_lock l{ lock };
			return IsOursUnderLock(a_actor);
		}

		bool SpecialIdleHook(RE::AIProcess* a_process, RE::Actor* a_actor, RE::DEFAULT_OBJECT a_action, RE::TESIdleForm* a_idle, bool a_check, bool a_force, RE::TESObjectREFR* a_target)
		{
			if (a_actor && Watching() && IsMoved(a_actor)) {
				if (a_action == RE::DEFAULT_OBJECT::kActionIdle && !a_idle) {
					if (!Furniture::Held(a_actor) && !SitsOrRides(a_actor)) {
						posesKept.fetch_add(1, std::memory_order_relaxed);
						return false;  // what it says itself when there is no pose to give
					}
				} else {
					const std::pair key{ static_cast<std::uint32_t>(a_action), a_idle ? a_idle->GetFormID() : 0 };
					bool            isNew = false;
					{
						std::scoped_lock l{ lock };
						if (otherIdles.size() < OTHER_IDLES && std::ranges::find(otherIdles, key) == otherIdles.end()) {
							otherIdles.push_back(key);
							isNew = true;
						}
					}
					if (isNew) {
						logs::info("Players: {:08X} given an idle by the game: action {:02X}, idle {:08X} (let through)", a_actor->GetFormID(), key.first, key.second);
					}
				}
			}
			return originalSpecialIdle(a_process, a_actor, a_action, a_idle, a_check, a_force, a_target);
		}

		// A function's entry made a jump to ours (src/game/EntryHook.h).
		template <class Fn, std::size_t N>
		bool HookEntry(std::uintptr_t a_entry, const std::array<std::uint8_t, N>& a_start, Fn a_ours, Fn& a_original, std::string_view a_what)
		{
			return EntryHook::Hook(a_entry, a_start, a_ours, a_original, "Players", a_what, "stand-ins may be held by poses");
		}

		bool HookIdlePick()
		{
			return HookEntry<SpecialIdleFn>(REL::RelocationID(38290, 39256).address(), SPECIAL_IDLE_START, &SpecialIdleHook, originalSpecialIdle,  // +6F0A20; SE +64B140
				"pick of a standing pose");
		}

		// What else an NPC does of itself: one that talks or listens is given a gesture, one whose package begins or ends a path
		// a turn, one that warns a warning, each a default action tried on it, and the idles under those hold its graph
		// (bAnimationDriven) as a pose does (seen on the rig before a hold: MotionDrivenIdle, IdleHDLeft, IdleHDRightAngry,
		// NPC_TurnToWalkLeft90 and 180). A player's own character does none of it, so a stand-in is kept from those actions,
		// whoever tries them: every action of every actor is done by +6DFBC0 (TESActionData::Process, +78DB80, and 13 more
		// calls). Stand-ins only: a copy's gestures are its runner's to say (NpcSync).
		//
		// The pose's action also carries the idles asked for by name: +6F0A20 puts the idle in the data (+48, animObjIdle)
		// before it is done, and the queued one keeps it (+71BDF0). Our kill moves are played so (Pairs: PlayIdle). Those go
		// through here as they do in SpecialIdleHook, and so does the pose of one that sits or rides.
		// SE (1.5.97): the same function is +63AF10 (37996; TESActionData::Process, +6E6120, is a jump to it), its own start.
		constexpr std::array<std::uint8_t, 6> ACTION_START{ 0x40, 0x57, 0x48, 0x83, 0xEC, 0x30 };  // push rdi; sub rsp, 30h (Skyrim SE 1.7.104)
		constexpr std::array<std::uint8_t, 6> ACTION_START_SE{ 0x48, 0x89, 0x5C, 0x24, 0x10, 0x56 };  // mov [rsp+10h], rbx; push rsi
		using ActionFn = bool (*)(void*, RE::TESActionData*);
		ActionFn originalAction = nullptr;

		// Which of Gait's acts an action is.
		std::optional<Gait::Act> ActOf(const RE::BGSAction* a_action)
		{
			constexpr std::array ACTS{
				std::pair{ RE::DEFAULT_OBJECT::kActionIdle, Gait::Act::kPose },
				std::pair{ RE::DEFAULT_OBJECT::kActionIdleWarn, Gait::Act::kWarning },
				std::pair{ RE::DEFAULT_OBJECT::kActionTalkingIdle, Gait::Act::kTalking },
				std::pair{ RE::DEFAULT_OBJECT::kActionListenIdle, Gait::Act::kListening },
				std::pair{ RE::DEFAULT_OBJECT::kActionPathStart, Gait::Act::kPathStart },
				std::pair{ RE::DEFAULT_OBJECT::kActionPathEnd, Gait::Act::kPathEnd },
			};
			const auto objects = RE::BGSDefaultObjectManager::GetSingleton();
			if (objects) {
				for (const auto& [object, act] : ACTS) {
					if (objects->GetObject<RE::BGSAction>(object) == a_action) {
						return act;
					}
				}
			}
			return std::nullopt;
		}

		bool IsSheathe(const RE::BGSAction* a_action)
		{
			const auto objects = RE::BGSDefaultObjectManager::GetSingleton();
			return objects && objects->GetObject<RE::BGSAction>(RE::DEFAULT_OBJECT::kActionSheath) == a_action;
		}

		// The same for a copy of an NPC: without a fight here the game put its weapon away as soon as it was out (seen in a game:
		// told to draw every few seconds, and away when looked at).
		bool KeptOut(RE::TESActionData* a_data)
		{
			if (ownCalls != 0 || copies.load(std::memory_order_relaxed) == 0 || !IsSheathe(a_data->action)) {
				return false;
			}
			const auto actor = a_data->source->As<RE::Actor>();
			if (!actor || !drive.Drawn(actor, actor->GetFormID(), Clock::now())) {
				return false;
			}
			if (heldOffCopies.fetch_add(1, std::memory_order_relaxed) < 3) {
				logs::info("NPCs: copy {:08X}: the game's putting away turned away, its runner has it out", actor->GetFormID());
			}
			return true;
		}

		bool ActionHook(void* a_this, RE::TESActionData* a_data)
		{
			if (a_data && a_data->action && a_data->source && KeptOut(a_data)) {
				return false;
			}
			if (a_data && a_data->action && a_data->source && watched.load(std::memory_order_relaxed) != 0) {
				const auto actor = a_data->source->As<RE::Actor>();
				bool       ours = false;
				if (actor && watchedIds.Contains(actor->GetFormID())) {
					std::scoped_lock l{ lock };
					ours = IsOursUnderLock(actor);
				}
				const auto act = ours ? ActOf(a_data->action) : std::nullopt;
				if (act && Gait::ActKept(*act, a_data->animObjIdle != nullptr, Furniture::Held(actor) || SitsOrRides(actor))) {
					posesKept.fetch_add(1, std::memory_order_relaxed);
					return false;  // what the engine is told when no idle of the action fits
				}
				// The game puts away what its friend has out (Actor::DrawWeaponMagicHands, +675930, ID 37279; SE +5D27A0, ID 36289:
				// the sheathe is this action), again each frame as it is drawn again. Which event that is, is the race's own: a
				// person's Unequip, a vampire lord's WeapUnEquip, a werewolf's weapUnequip (the idles under ActionSheath).
				if (ours && ownCalls == 0 && IsSheathe(a_data->action) && RemotePlayers::FriendDrawn(actor->GetFormID()).value_or(false)) {
					if (heldOff.fetch_add(1, std::memory_order_relaxed) < 3) {
						logs::info("Players: stand-in {:08X}: the game's putting away turned away, its friend has it out", actor->GetFormID());
					}
					return false;
				}
			}
			return originalAction(a_this, a_data);
		}

		bool HookActions()
		{
			return HookEntry<ActionFn>(REL::RelocationID(37996, 38949).address(), REL::Module::IsSE() ? ACTION_START_SE : ACTION_START, &ActionHook,  // +6DFBC0; SE +63AF10
				originalAction, "doing of an action");
		}

		// A stand-in never speaks of itself: no Hello, idle chatter, combat bark or comment on the player. Every line an
		// actor says is made into a DialogueItem by TESTopic::GetDialogueItem (+3EF230, AE 25541; SE +38F9A0, 25014: the one
		// caller of DialogueItem's constructor, +5EC490 AE 35220 / SE +56C9D0 34413), its second argument the speaker. Its
		// callers: the greeting (SE +5D9BF0 36376 -> +644820 38202), reached from AIProcess's greet update (SE +65E6A0 38601:
		// Hello within fAIMinGreetingDistance once its greeting timer ran out, the Idle subtype on its chatter timer); every
		// line by subtype (SE +64ED60 38350 -> +664650 38611: combat, detection, favors, comments); NPC-to-NPC talk and
		// scenes. Each takes no item (0) as nothing found to say and says nothing. The engine has no setting that does the
		// same for every one: the actor's kCanSpeak is rewritten each update (SE +609A90 36952), the package's interrupt
		// flags (SE +5D17C0 36262) are its package's, and a base with no voice type fails only the lines whose conditions
		// name one. A friend's own lines are played at its stand-in as sounds (Conversations: Play), never through the
		// dialogue system, so they are untouched. Both lines start the same: mov r11, rsp; push rdi; push r14; push r15.
		constexpr std::array<std::uint8_t, 8> DIALOGUE_ITEM_START{ 0x4C, 0x8B, 0xDC, 0x57, 0x41, 0x56, 0x41, 0x57 };
		using DialogueItemFn = void* (*)(void*, RE::TESObjectREFR*, void*, void*, void*, void*);
		DialogueItemFn             originalDialogueItem = nullptr;
		std::atomic<bool>          silenced{ false };  // the hook is in (dev `standins`: silent=)
		std::atomic<std::uint64_t> linesHushed{ 0 };   // lines the engine would have had a stand-in say (hushed=)

		void* DialogueItemHook(void* a_topic, RE::TESObjectREFR* a_speaker, void* a_target, void* a_info, void* a_5, void* a_6)
		{
			if (a_speaker && watched.load(std::memory_order_relaxed) != 0 && watchedIds.Contains(a_speaker->GetFormID())) {
				if (const auto actor = a_speaker->As<RE::Actor>()) {
					bool ours = false;
					{
						std::scoped_lock l{ lock };
						ours = IsOursUnderLock(actor);
					}
					if (ours) {
						linesHushed.fetch_add(1, std::memory_order_relaxed);
						return nullptr;
					}
				}
			}
			return originalDialogueItem(a_topic, a_speaker, a_target, a_info, a_5, a_6);
		}

		void HookDialogueItem()
		{
			if (EntryHook::Hook<DialogueItemFn>(REL::RelocationID(25014, 25541).address(), DIALOGUE_ITEM_START, &DialogueItemHook,  // +3EF230; SE +38F9A0
					originalDialogueItem, "Players", "making of a dialogue line", "stand-ins may greet and chatter as NPCs do")) {
				silenced = true;
			}
		}

		// What else has hold of a stand-in than its walk (Gait::Doing). a_seated: in the saddle or held by furniture; its own sit
		// state too, which covers getting on and off a mount. a_actedAt: when its friend's last action was played on it.
		Gait::Doing DoingOf(RE::Actor* a_actor, const Protocol::PlayerState& a_state, bool a_seated, std::optional<Clock::time_point> a_actedAt)
		{
			const auto state = a_actor->AsActorState();
			return {
				.seated = a_seated || (state && state->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal),
				.swimming = (a_state.flags & Protocol::kSwimming) != 0,
				.inAir = (a_state.flags & Protocol::kJumping) != 0 || a_actor->IsInMidair(),
				.acting = (a_actedAt && Clock::now() - *a_actedAt < Gait::ACTED) ||
				          (state && (state->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone || state->IsStaggered() || state->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal)),
			};
		}

		// Whatever else left a stand-in's graph driven by an animation: the idle it plays is stopped at once, as the game
		// does (+6F0E30, AIProcess::StopCurrentIdle). True: freed now, and it is to be given no speed for this update, so
		// that the engine starts its walk again.
		// a_may: Gait::MayCorrect (an attack's, a stagger's or a chair's animation rightly drives it).
		// a_body: how the engine last moved it, for the log: each time an animation takes hold is said, the first 20.
		int  heldSaid = 0;  // under lock
		bool FreeStuck(RE::Actor* a_actor, std::uint32_t a_player, bool a_moving, bool a_may, const ActorEngine::Body& a_body)
		{
			bool driven = false;
			(void)a_actor->GetGraphVariableBool(Name("bAnimationDriven"), driven);
			const auto now = Clock::now();
			bool       stuck = false;
			bool       isNews = false;
			std::string last;
			std::string told, heard;
			{
				std::scoped_lock l{ lock };
				const auto       player = players.find(a_player);
				if (player == players.end()) {
					return false;
				}
				auto& remote = player->second;
				stuck = remote.stuck.Check(driven && a_may, a_moving, now);
				told = remote.lastEvent;
				isNews = driven && !remote.heldByAnimation && a_may && heldSaid < 20;
				remote.heldByAnimation = driven;
				if (isNews) {
					++heldSaid;
					const auto ago = [&](Clock::time_point a_when) { return std::chrono::duration_cast<std::chrono::milliseconds>(now - a_when).count(); };
					last = std::format("last event {}, last put on its path {}",
						remote.lastEventAt ? std::format("{} {} ms ago", remote.lastEvent, ago(*remote.lastEventAt)) : "none",
						a_body.snap != EngineDrive::Snap::kNone ? std::format("{} {} ms ago", EngineDrive::Name(a_body.snap), ago(a_body.snapAt)) : "never");
				}
			}
			if (isNews) {
				float turn = 0.0f;
				(void)a_actor->GetGraphVariableFloat(Name("TurnDelta"), turn);
				const auto process = a_actor->GetActorRuntimeData().currentProcess;
				const auto idle = process && process->middleHigh ? process->middleHigh->lastIdlePlayed : nullptr;
				logs::info("Players: player {}'s stand-in {:08X}: an animation took hold of its graph while its friend {}: {}; TurnDelta {:.2f}, last idle {:08X} ({})", a_player,
					a_actor->GetFormID(), a_moving ? "moves" : "stands", last, turn, idle ? idle->GetFormID() : 0, heldSaid);
			}
			if (!stuck) {
				return false;
			}
			heard = Heard(a_actor->GetFormID());
			const auto process = a_actor->GetActorRuntimeData().currentProcess;
			if (!process || !process->high || !process->middleHigh) {
				return false;
			}
			const auto idle = process->middleHigh->lastIdlePlayed;
			const auto count = ++freed;
			if (count <= 20) {
				logs::info("Players: player {}'s stand-in {:08X} {}, its graph held by an animation (last idle {:08X}, last told {}; its graph got, UTC:{}): stopped ({} so far):{}", a_player,
					a_actor->GetFormID(), a_moving ? "glided" : "stood", idle ? idle->GetFormID() : 0, told.empty() ? "nothing" : told, heard.empty() ? " nothing" : heard, count, GraphReadings(a_actor));
			}
			process->StopCurrentIdle(a_actor, true);
			return true;
		}

		// Compares what a stand-in's graph does with what it was told, after it was told: its IsSneaking and IsSprinting. One
		// that took the event and left the state since (or never came to it) is told again at the next update.
		// a_may: Gait::MayCorrect; while not, the counts start over.
		void Compare(RE::Actor* a_actor, std::uint32_t a_player, bool a_may)
		{
			bool sneaks = false, sprints = false;
			const bool hasSneak = a_actor->GetGraphVariableBool(Name("IsSneaking"), sneaks);
			const bool hasSprint = a_actor->GetGraphVariableBool(Name("IsSprinting"), sprints);
			std::scoped_lock l{ lock };
			const auto       player = players.find(a_player);
			if (player == players.end() || player->second.standInId != a_actor->GetFormID()) {
				return;
			}
			auto& remote = player->second;
			if (!a_may) {
				remote.sneakDrift = {};
				remote.sprintDrift = {};
				return;
			}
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

		// Plays a friend's actions that are due on their stand-in's graph, and counts each by kind, played or turned away.
		void PlayActions(RE::Actor* a_actor, std::uint32_t a_player, const std::vector<NpcRules::Event>& a_events)
		{
			const auto now = Clock::now();
			// What its graph turned away last time and still counts, then the new ones.
			std::vector<std::pair<NpcRules::Event, Clock::time_point>> todo;
			std::vector<std::pair<NpcRules::Event, Clock::time_point>> waited;  // tried again, whose time ran out
			std::size_t                                                 retries = 0;  // the first ones in todo: turned away before, counted then
			{
				std::scoped_lock l{ lock };
				if (const auto player = players.find(a_player); player != players.end() && player->second.standInId == a_actor->GetFormID()) {
					for (auto& [event, born] : player->second.again) {
						if (now - born < StandInRules::ACTION_RETRY) {
							todo.emplace_back(std::move(event), born);
						}
					}
					retries = todo.size();
					for (auto& [event, born] : player->second.waiting) {
						(now - born < StandInRules::ACTION_RETRY ? todo : waited).emplace_back(std::move(event), born);
					}
					player->second.again.clear();
					player->second.waiting.clear();
				}
			}
			const bool gettingOn = !a_events.empty() && Riding::GettingOn(a_actor);
			for (const auto& event : a_events) {
				const auto& animation = event.name;  // the graph's event
				if (StandInRules::LeavesOut(animation, gettingOn)) {
					logs::info("Players: player {}'s stand-in {:08X} gets on a horse: its friend's {} is left out", a_player, a_actor->GetFormID(), animation);
					continue;
				}
				todo.emplace_back(event, now);
			}
			if (todo.empty() && waited.empty()) {
				return;
			}
			const Own own;
			struct Result
			{
				std::string_view event;
				Played           played = Played::kTaken;
				bool             retry = false;     // tried before: counted and logged the first time it was turned away
				std::string      readings;          // a cast step turned away: what its hands read (MagicReadings)
			};
			std::vector<Result> results;
			results.reserve(todo.size() + waited.size());
			for (std::size_t i = 0; i < todo.size(); ++i) {
				const auto& event = todo[i].first;
				const auto  played = PlayAction(a_actor, event);
				const bool  cast = StandInRules::CastPlayOf(event.name).has_value();
				results.push_back({ event.name, played, i < retries, played == Played::kRefused && cast ? MagicReadings(a_actor) : std::string{} });
			}
			// A cast step that waited all its time for its caster: turned away after all.
			for (const auto& [event, born] : waited) {
				results.push_back({ event.name, Played::kRefused, false, MagicReadings(a_actor) });
			}
			std::scoped_lock l{ lock };
			const auto       player = players.find(a_player);
			if (player == players.end() || player->second.standInId != a_actor->GetFormID()) {
				return;
			}
			auto& remote = player->second;
			remote.lastEvent = std::format("{}{}", results.back().played == Played::kTaken ? "" : "-", results.back().event);
			remote.lastEventAt = Clock::now();
			for (std::size_t i = 0; i < results.size(); ++i) {
				const auto& [event, played, retry, readings] = results[i];
				if (played == Played::kTaken) {
					if (remote.played.Total() == 0) {
						logs::info("Players: player {}'s stand-in {:08X} played its friend's first action ({})", a_player, remote.standInId, event);
					}
					remote.played.Add(event);
				} else if (played == Played::kWaits) {
					if (i < todo.size() && now - todo[i].second < StandInRules::ACTION_RETRY) {
						remote.waiting.emplace_back(todo[i]);
					}
				} else {
					if (!retry && (remote.refused.Total() == 0 || remote.lastActionRefused != event)) {
						logs::info("Players: player {}'s stand-in {:08X}: its graph turned its friend's {} away ({} turned away so far){}{}", a_player, remote.standInId, event,
							remote.refused.Total() + 1, readings.empty() ? "" : "; its hands: ", readings);
					}
					if (!retry) {
						remote.refused.Add(event);
					}
					remote.lastActionRefused = std::string{ event };
					if (i < todo.size() && now - todo[i].second < StandInRules::ACTION_RETRY) {
						remote.again.emplace_back(todo[i]);
					}
				}
			}
		}
	}

	void DriveLegs(RE::Actor* a_actor, GaitDrive::Values a_values)
	{
		// All a graph is given of ours (the channels' polls) comes by here: one bad value, and it keeps the last good ones, then
		// the engine's own (GaitDrive::FRESH).
		if (Numbers::Good("an actor's walk or flight", a_values.speed, a_values.direction, a_values.turnDelta, a_values.pitchDelta, a_values.targetSpeed, a_values.lookPitch)) {
			drive.Set(a_actor, a_actor->GetFormID(), a_values, Clock::now());
		}
	}

	void StopLegs(RE::Actor* a_actor)
	{
		drive.Erase(a_actor);
	}

	void ShowMoves(RE::Actor* a_actor, const Gait::MoveBits& a_bits)
	{
		const auto state = a_actor ? a_actor->AsActorState() : nullptr;
		if (!state) {
			return;
		}
		auto& flags = state->actorState1;
		const bool sprinted = flags.sprinting != 0;
		flags.sprinting = a_bits.sprinting ? 1 : 0;
		flags.running = a_bits.running ? 1 : 0;
		flags.walking = a_bits.walking ? 1 : 0;
		flags.movingForward = a_bits.forward ? 1 : 0;
		if (sprinted != a_bits.sprinting) {
			MoveActions::DropSpeeds(a_actor);  // as the engine does right after it writes this bit (the end of +6B5520)
		}
	}

	bool KeepsDriven(RE::TESObjectREFR* a_ref, const char* a_event)
	{
		if (!a_event || !a_ref || !Watching() || !Gait::KeptFrom(a_event)) {
			return false;
		}
		const auto id = a_ref->GetFormID();
		if (IsStandInId(id)) {
			drivenKept.fetch_add(1, std::memory_order_relaxed);
			NoteHeard(id, a_event, "(kept from it)");
			return true;
		}
		// A copy moved by its runner's states has its legs' values set each frame; one the engine has, or left to its own
		// AI, has none.
		if (copies.load(std::memory_order_relaxed) != 0 && drive.Get(static_cast<RE::Actor*>(a_ref), id, Clock::now())) {
			drivenKeptCopies.fetch_add(1, std::memory_order_relaxed);
			return true;
		}
		return false;
	}
}
