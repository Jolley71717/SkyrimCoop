#include "game/RemotePlayers.h"

#include "ActionLog.h"
#include "FormIds.h"
#include "Numbers.h"
#include "Protocol.h"
#include "game/ActorEngine.h"
#include "game/Allies.h"
#include "game/CellKeep.h"
#include "game/CellLists.h"
#include "game/EngineDrive.h"
#include "game/FaceHook.h"
#include "game/FaceRules.h"
#include "game/Furniture.h"
#include "game/Gait.h"
#include "game/GaitDrive.h"
#include "game/Gear.h"
#include "game/Knocks.h"
#include "game/LocalPlayer.h"
#include "game/NpcRules.h"
#include "game/NpcSync.h"
#include "game/OutOfSight.h"
#include "game/Pairs.h"
#include "game/Party.h"
#include "game/PeaceRules.h"
#include "game/RemotePlayersParts.h"
#include "game/RideRules.h"
#include "game/Riding.h"
#include "game/SpaceRules.h"
#include "game/SpellRules.h"
#include "game/StandInPeace.h"
#include "game/StandInRules.h"
#include "game/StateBuffer.h"
#include "game/Water.h"
#include "game/WaterRules.h"
#include "game/WornShapes.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace RemotePlayers
{
	inline namespace Parts
	{
		// The life states StandInRules names (a stand-in that fell here), the game's own numbers.
		using LS = RE::ACTOR_LIFE_STATE;
		static_assert(StandInRules::kLifeAlive == std::to_underlying(LS::kAlive) && StandInRules::kLifeDying == std::to_underlying(LS::kDying) &&
						  StandInRules::kLifeDead == std::to_underlying(LS::kDead) && StandInRules::kLifeUnconscious == std::to_underlying(LS::kUnconcious) &&
						  StandInRules::kLifeReanimate == std::to_underlying(LS::kReanimate) && StandInRules::kLifeRecycle == std::to_underlying(LS::kRecycle) &&
						  StandInRules::kLifeRestrained == std::to_underlying(LS::kRestrained) &&
						  StandInRules::kLifeEssentialDown == std::to_underlying(LS::kEssentialDown) && StandInRules::kLifeBleedout == std::to_underlying(LS::kBleedout),
			"StandInRules' life states are the game's");

		// The kinds of magic effect StandInRules names, the game's own numbers.
		using ArchetypeID = RE::EffectArchetypes::ArchetypeID;
		static_assert(StandInRules::kArchNone == std::to_underlying(ArchetypeID::kNone) && StandInRules::kValueModifier == std::to_underlying(ArchetypeID::kValueModifier) &&
					  StandInRules::kScript == std::to_underlying(ArchetypeID::kScript) && StandInRules::kDualValueModifier == std::to_underlying(ArchetypeID::kDualValueModifier) &&
					  StandInRules::kCommandSummoned == std::to_underlying(ArchetypeID::kCommandSummoned) &&
					  StandInRules::kInvisibility == std::to_underlying(ArchetypeID::kInvisibility) && StandInRules::kLight == std::to_underlying(ArchetypeID::kLight) &&
					  StandInRules::kDarkness == std::to_underlying(ArchetypeID::kDarkness) && StandInRules::kNightEye == std::to_underlying(ArchetypeID::kNightEye) &&
					  StandInRules::kBoundWeapon == std::to_underlying(ArchetypeID::kBoundWeapon) &&
					  StandInRules::kSummonCreature == std::to_underlying(ArchetypeID::kSummonCreature) &&
					  StandInRules::kDetectLife == std::to_underlying(ArchetypeID::kDetectLife) && StandInRules::kReanimate == std::to_underlying(ArchetypeID::kReanimate) &&
					  StandInRules::kValueAndParts == std::to_underlying(ArchetypeID::kValueAndParts) &&
					  StandInRules::kAccumulateMagnitude == std::to_underlying(ArchetypeID::kAccumulateMagnitude) &&
					  StandInRules::kPeakValueModifier == std::to_underlying(ArchetypeID::kPeakValueModifier) && StandInRules::kCloak == std::to_underlying(ArchetypeID::kCloak) &&
					  StandInRules::kSpawnHazard == std::to_underlying(ArchetypeID::kSpawnHazard) && StandInRules::kEtherealize == std::to_underlying(ArchetypeID::kEtherealize) &&
					  StandInRules::kSpawnScriptedRef == std::to_underlying(ArchetypeID::kSpawnScriptedRef),
			"StandInRules' magic effect kinds are the game's");
		static_assert(SpellRules::kArchNone == std::to_underlying(ArchetypeID::kNone) && SpellRules::kArchCommandSummoned == std::to_underlying(ArchetypeID::kCommandSummoned) &&
					  SpellRules::kArchLock == std::to_underlying(ArchetypeID::kLock) && SpellRules::kArchOpen == std::to_underlying(ArchetypeID::kOpen) &&
					  SpellRules::kArchBoundWeapon == std::to_underlying(ArchetypeID::kBoundWeapon) &&
					  SpellRules::kArchSummonCreature == std::to_underlying(ArchetypeID::kSummonCreature) &&
					  SpellRules::kArchTelekinesis == std::to_underlying(ArchetypeID::kTelekinesis) && SpellRules::kArchReanimate == std::to_underlying(ArchetypeID::kReanimate) &&
					  SpellRules::kArchSlowTime == std::to_underlying(ArchetypeID::kSlowTime) &&
					  SpellRules::kArchSpawnScriptedRef == std::to_underlying(ArchetypeID::kSpawnScriptedRef) &&
					  SpellRules::kArchGrabActor == std::to_underlying(ArchetypeID::kGrabActor),
			"SpellRules' magic effect kinds are the game's");

		// The game's weapon states, as StandInRules reads them.
		static_assert(std::to_underlying(RE::WEAPON_STATE::kSheathed) == std::to_underlying(StandInRules::Weapon::kSheathed) &&
						  std::to_underlying(RE::WEAPON_STATE::kWantToDraw) == std::to_underlying(StandInRules::Weapon::kWantToDraw) &&
						  std::to_underlying(RE::WEAPON_STATE::kDrawing) == std::to_underlying(StandInRules::Weapon::kDrawing) &&
						  std::to_underlying(RE::WEAPON_STATE::kDrawn) == std::to_underlying(StandInRules::Weapon::kDrawn) &&
						  std::to_underlying(RE::WEAPON_STATE::kWantToSheathe) == std::to_underlying(StandInRules::Weapon::kWantToSheathe) &&
						  std::to_underlying(RE::WEAPON_STATE::kSheathing) == std::to_underlying(StandInRules::Weapon::kSheathing),
			"StandInRules::Weapon follows RE::WEAPON_STATE");

		// What asked a graph event or a weapon state change, for the rig's log: own calls (this plugin's) are marked.
		thread_local int ownCalls = 0;
		std::mutex                                lock;  // players' buffers and graph state, byActor and retiring
		std::unordered_map<std::uint32_t, Remote> players;
		std::unordered_map<RE::Actor*, std::uint32_t> byActor;   // stand-in -> player id
		std::unordered_map<RE::Actor*, RE::FormID>    retiring;  // stand-ins on their way out -> their form id
		std::atomic<std::size_t>                  standIns{ 0 };
		std::atomic<std::size_t>                  watched{ 0 };  // byActor and retiring: the hook looks only when some
		// Copies of other games' NPCs this game shows (NpcSync): while there are some, the hook asks NpcSync about every
		// other Character, and the leg channels look them up.
		std::atomic<std::size_t> copies{ 0 };

		bool Watching()
		{
			return watched.load(std::memory_order_relaxed) != 0 || copies.load(std::memory_order_relaxed) != 0;
		}

		// The form ids of byActor and retiring, for the hooks that ask with no lock (IsStandInId; PeaceRules::IdSet).
		PeaceRules::IdSet<PeaceRules::MAX_WATCHED> watchedIds;
		bool                                       watchedOverflowTold = false;

		void CountWatched()  // under lock
		{
			standIns = byActor.size();
			watched = byActor.size() + retiring.size() + ghosts.size();
			std::vector<std::uint32_t> ids;
			ids.reserve(watched);
			std::erase_if(ghostsOut, [](RE::FormID a_id) { return std::ranges::none_of(retiring, [&](const auto& a_gone) { return a_gone.second == a_id; }); });
			std::vector<std::uint32_t> bodiless{ ghostsOut.begin(), ghostsOut.end() };
			for (const auto& [actor, id] : ghosts) {
				ids.push_back(id);
				bodiless.push_back(id);
			}
			ghostIds.Assign(bodiless);
			for (const auto& [actor, playerId] : byActor) {
				if (const auto player = players.find(playerId); player != players.end() && player->second.standInId != 0) {
					ids.push_back(player->second.standInId);
				}
			}
			for (const auto& [actor, id] : retiring) {
				ids.push_back(id);
			}
			if (!watchedIds.Assign(ids) && !watchedOverflowTold) {
				watchedOverflowTold = true;
				logs::warn("Players: more than {} stand-ins at once: the world's AI may treat the rest as people of this game", PeaceRules::MAX_WATCHED);
			}
		}

		// The player whose stand-in a_ref is, if it is one now (under lock).
		Remote* RemoteOf(const RE::TESObjectREFR* a_ref)
		{
			if (!a_ref || !a_ref->IsActor()) {
				return nullptr;
			}
			const auto actor = const_cast<RE::Actor*>(static_cast<const RE::Actor*>(a_ref));
			const auto it = byActor.find(actor);
			if (it == byActor.end()) {
				return nullptr;
			}
			const auto player = players.find(it->second);
			return player != players.end() && player->second.standInId == actor->GetFormID() ? &player->second : nullptr;
		}

		bool                    hooked = false;         // the Character update is ours: without it, no stand-in is placed
		// Stand-ins taken away because their friend's status said travelling, statuses that said it past
		// SpaceRules::TRAVEL_HIDES_FOR, stand-ins moved into the cell under them, and ones taken away with no 3D (main thread).
		std::uint64_t travelTaken = 0;
		std::uint64_t travelCapped = 0;
		std::uint64_t recelled = 0;
		std::uint64_t recelledMounts = 0;  // a seated stand-in's mount moved instead
		std::uint64_t no3dTaken = 0;
		bool                    placedThisRun = false;  // a stand-in was placed since the game started

		// The preset base for a race and sex, once looked for (nullptr: there is none).
		std::map<std::pair<RE::FormID, bool>, RE::TESNPC*> bases;

		// ---- the hook ----
		using UpdateFn = void (*)(RE::Actor*, float);
		constexpr std::size_t UPDATE_INDEX = 0xAD;  // Actor::Update
		UpdateFn              originalUpdate = nullptr;
		std::uintptr_t        characterVtable = 0;

		// Where the graph's events are sent from: the stand-in's own update (the hook, by default) or the tick (dev
		// `graph from tick`, a probe for why the graph turns moveStart away).
		std::atomic<bool> eventsFromTick{ false };

		void UpdateHook(RE::Actor* a_this, float a_delta)
		{
			// A getting up asked for by the furniture tick is started here, in the actor's own update, on its thread (its
			// sit state shares a word with states the update writes): every actor kind, stand-in or copy (Furniture.h).
			Furniture::BeforeUpdate(a_this);
			// One of ours out of sight does nothing while they are (OutOfSight.h).
			if (OutOfSight::Has(a_this->GetFormID())) {
				if (ghostIds.Contains(a_this->GetFormID()) && WalkFigure(a_this, a_delta)) {
					return;
				}
				a_this->UpdateNoAI(a_delta);
				return;
			}
			if (!Watching()) {
				originalUpdate(a_this, a_delta);
				return;
			}
			std::optional<StateBuffer::Sampled> sample;
			EngineDrive::Vec                    velocity;  // its path's
			ActorEngine::Body                   body;
			EngineDrive::HandBack               handBack;
			WaterRules::SwimTold                swimTold;
			Gait::Step                          step;
			bool                                ours = false;
			std::uint32_t                       playerId = 0;
			std::vector<NpcRules::Event>        actions;
			float                               aim = 0.0f;
			std::optional<Clock::time_point>    actedAt;
			const bool                          eventsHere = !eventsFromTick.load(std::memory_order_relaxed);
			// Seated on the copy of its friend's horse (Riding.h): the engine carries it in the saddle, so it is not placed,
			// turned or told its walk (its actions still play: a mounted swing, a bow from the saddle). Getting on it too
			// (Riding::Boarding): placed at its friend's saddle height it falls, and the drive puts it back up there (RideRules::Seat).
			// The same in furniture (Furniture.h): in it, getting in or out, or waiting by the furniture its friend is in,
			// the engine and the furniture's marker place it, not its friend's states.
			const bool                          seated = Riding::Seated(a_this) || Riding::Boarding(a_this) || Furniture::Held(a_this) || Pairs::Held(a_this) || Knocks::Held(a_this);
			{
				std::scoped_lock l{ lock };
				if (const auto gone = retiring.find(a_this); gone != retiring.end() && gone->second == a_this->GetFormID()) {
					ours = true;  // on its way out: still no AI of its own, and no longer moved
				} else if (const auto ghost = ghosts.find(a_this); ghost != ghosts.end() && ghost->second == a_this->GetFormID()) {
					ours = true;  // a figure in our opening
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
							handBack = remote.handBack;
							swimTold = remote.swimTold;
							// How fast it goes up from here on, not up to here: its jump starts as its friend's does on the path it is
							// drawn along, not once they are off the ground (the states ahead are here already: Delay).
							remote.air.See((sample->state.flags & Protocol::kJumping) != 0,
								(std::max)(velocity.z, remote.buffer.PathVelocity(Clock::now() + StateBuffer::PATH_SPAN)[2]));
							step = Gait::Next(remote.shown, sample->state, sample->held, remote.air);
							if (seated) {
								step.events.clear();
							} else if (eventsHere) {
								remote.shown = step.shown;  // else the tick tells the graph (TellGraph from Frame)
							}
							remote.lastDrawn = sample->state;
							remote.hasDrawn = true;
							++remote.drawn;
							// Its friend's actions, each at the moment it was done, as the stand-in is drawn (a delay behind),
							// told its graph where its legs' events are (the tick, in tick mode: Frame).
							if (eventsHere) {
								actions = remote.actions.DueEvents(Clock::now() - StateBuffer::Buffer::Delay());
								if (!actions.empty()) {
									remote.actedAt = Clock::now();
								}
							}
							actedAt = remote.actedAt;
							aim = remote.aim = StandInRules::AimPitch(sample->state);
						}
					}
				}
			}
			if (!ours) {
				// A copy of an NPC another game runs, moved by its runner's states (NpcSync); any other actor, or a copy
				// left to its own AI, gets the game's own update.
				if (copies.load(std::memory_order_relaxed) == 0 || !NpcSync::UpdateCopy(a_this, a_delta)) {
					originalUpdate(a_this, a_delta);
				}
				return;
			}
			// Its own update never runs; where its friend is, the engine's no-AI update places its 3D. (Its process' part of
			// the AI does run: see SpecialIdleHook and ActionHook.)
			// One that fell here (StandInRules::FallOf: killed by a console or a script, brought down) is no longer its
			// friend's: it is neither placed nor told its friend's walk and actions (a body would be dragged along), and the
			// next tick takes it away and places another (Frame).
			const auto lifeState = a_this->AsActorState();
			if (lifeState && StandInRules::FallOf(std::to_underlying(lifeState->GetLifeState()), false) != StandInRules::Fall::kStanding) {
				sample.reset();
			}
			Gait::Doing doing;
			if (sample) {
				const auto& to = sample->state;
				ActorEngine::NoteHeight(a_this, 0);
				// Out of a pair (a kill move) it goes to its friend's place in a short while, not in one frame.
				if (Pairs::Held(a_this)) {
					handBack.Held();
				}
				const auto place = seated ? EngineDrive::HandBack::Shift{} :
				                            handBack.Next(ActorEngine::ToVec(a_this->GetPosition()), a_this->GetAngleZ(), { to.x, to.y, to.z }, to.heading, Clock::now());
				if (const auto left = handBack.Took()) {
					Pairs::NoteHandBack(a_this, *left);
				}
				const EngineDrive::Vec at{ to.x + place.off.x, to.y + place.off.y, to.z + place.off.z };
				const float            heading = to.heading + place.turn;
				doing = DoingOf(a_this, to, seated, actedAt);
				// On its feet and in the air the engine's own movement step carries it there (ActorEngine.h). In water it is
				// placed, as it is whenever the engine can't. Seated, the engine's furniture or saddle has it: neither.
				const bool walks = Gait::EngineWalks(doing);
				if (!walks) {
					ActorEngine::Release(a_this, body);
				}
				const auto height = (to.flags & Protocol::kJumping) == 0 ? EngineDrive::Height::kGround : sample->held ? EngineDrive::Height::kHeld : EngineDrive::Height::kAir;
				if (walks && handBack.Low(ActorEngine::ToVec(a_this->GetPosition()), at, height == EngineDrive::Height::kGround, Clock::now())) {
					Pairs::NoteLifted(a_this, at.z - a_this->GetPositionZ());
					ActorEngine::Release(a_this, body);  // so that Move, next, puts it on its path
				}
				if (!seated && (!walks || !ActorEngine::Move(a_this, { at, velocity, heading, height }, to.cell ? to.cell : to.worldspace, body))) {
					ActionLog::Often("move", a_this);
					a_this->SetPosition(Numbers::Point(RE::NiPoint3{ at.x, at.y, at.z }, a_this->GetPosition(), "a stand-in's place"), true);  // engine-direct: where the engine's step can't have it (water); the game's own placing, +6770A0
					ActorEngine::NotePlaced(a_this, velocity);
					a_this->SetHeading(Numbers::Angle(heading, a_this->GetAngleZ(), "a stand-in's heading"));
				}
				ActorEngine::NoteHeight(a_this, 1);
				{
					std::scoped_lock l{ lock };
					if (const auto player = players.find(playerId); player != players.end() && player->second.standInId == a_this->GetFormID()) {
						player->second.body = body;
						player->second.handBack = handBack;
					}
				}
				bool again = false;
				if (!seated) {
					// Aimed where its friend aims while a weapon or a spell is out (the way its arrows and spells leave), pitched
					// as its friend swims under water, level otherwise.
					a_this->data.angle.x = Numbers::Angle(aim, a_this->data.angle.x, "a stand-in's aim");  // engine-direct: its AI, whose turn (+6740B0) would pitch it, is held
					ShowMoves(a_this, Gait::Bits(step, to));
					again = FreeStuck(a_this, playerId, step.speed > 0.0f, Gait::MayCorrect(doing), body);
				}
				// What its graph's Speed, Direction and Pitch channels give it from now on (SpeedPoll, DirectionPoll, PitchPoll).
				GaitDrive::Values values{ again ? 0.0f : step.speed, step.direction };
				values.look = true;
				values.lookPitch = Gait::LookPitch(to);
				DriveLegs(a_this, values);
			}
			// Getting in or out of furniture, the engine's own update runs for it (its sit procedure is the AI's), for a few
			// seconds at most (SitRules::ENTRY_MAX, STAND_WAIT).
			if (Furniture::Assisted(a_this) || Pairs::Held(a_this) || Knocks::Held(a_this)) {
				originalUpdate(a_this, a_delta);
			} else {
				// Its swim as the engine's own update would make it (that update does not run for it): by the water here.
				if (sample && !seated && SwimsAsMode(a_this)) {
					const auto swam = Water::SwimPlaced(a_this, (sample->state.flags & Protocol::kSwimming) != 0, swimTold);
					{
						std::scoped_lock l{ lock };
						if (const auto player = players.find(playerId); player != players.end() && player->second.standInId == a_this->GetFormID()) {
							auto& remote = player->second;
							remote.swimTold = swimTold;
							remote.swimTaken += swam.started || swam.stopped ? 1 : 0;
							remote.swimRefused += swam.refused ? 1 : 0;
							remote.swimNone += swam.none ? 1 : 0;
							if ((swam.started || swam.stopped) && (remote.swimTaken <= 4 || remote.swimTaken % 50 == 0)) {
								logs::info("Players: player {}'s stand-in {:08X} {} swimming (the engine's swim {} {}; {} so far)", playerId, remote.standInId,
									swam.started ? "starts" : "stops", swam.started ? "start" : "stop", swam.refused ? "refused" : swam.none ? "not in the game's data" : "performed", remote.swimTaken);
							} else if (swam.again && (!swam.refused || remote.swimRefused <= 4)) {
								logs::info("Players: player {}'s stand-in {:08X}'s swim {} asked again: {}", playerId, remote.standInId, swimTold.Shown() == swam.refused ? "stop" : "start",
									swam.refused ? "refused" : swam.none ? "not in the game's data" : "performed");
							}
						}
					}
				}
				a_this->UpdateNoAI(a_delta);
			}
			if (sample) {
				ActorEngine::NoteHeight(a_this, 2);
			}
			// Weapons and spells pass through it, after whatever its update did (StandInPeace.h).
			StandInPeace::AfterUpdate(a_this);
			// In water: whether the engine kept it at its friend's depth (Gait::Refloat; counted, not put back).
			if (sample) {
				float      drift = 0.0f;
				const bool held = OffDepth(a_this, sample->state, &drift);
				if ((sample->state.flags & Protocol::kSwimming) != 0) {
					std::scoped_lock l{ lock };
					if (const auto player = players.find(playerId); player != players.end() && player->second.standInId == a_this->GetFormID()) {
						player->second.drift = drift;
						player->second.refloats += held ? 1 : 0;
					}
				}
			}
			if (sample && eventsHere) {
				TellGraph(a_this, playerId, step);
			}
			if (sample && eventsHere) {
				PlayActions(a_this, playerId, actions);
			}
			if (sample) {
				Compare(a_this, playerId, Gait::MayCorrect(doing));
			}
			// A draw or a sheathe its graph turned away is asked again, as the game's own update would, with its friend's
			// wish (FinishDraw); away while it gets on a horse.
			const bool drawn = sample && RideRules::ShowsDrawn((sample->state.flags & Protocol::kWeaponDrawn) != 0, Riding::GettingOn(a_this));
			if (sample && RemotePlayers::FinishDraw(a_this, drawn)) {
				std::scoped_lock l{ lock };
				if (const auto player = players.find(playerId); player != players.end() && player->second.standInId == a_this->GetFormID()) {
					++player->second.drawsFinished;
				}
			}
			if (sample) {
				RemotePlayers::TraceState(a_this);
				NoteDrawn(a_this, drawn);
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
				logs::info("Players: race {:08X} ({}) has no character-creation preset of its own", a_race, a_female ? "female" : "male");
			}
			return best;
		}

		StandInRules::RaceFacts RaceFactsOf(RE::FormID a_race, bool a_female)
		{
			const auto race = a_race != 0 && !FormIds::IsRuntime(a_race) ? RE::TESForm::LookupByID<RE::TESRace>(a_race) : nullptr;
			if (!race) {
				return {};
			}
			const auto faceRace = race->morphRace ? race->morphRace->GetFormID() : 0;
			return { .race = a_race,
				.preset = BaseFor(a_race, a_female) != nullptr,
				.faceHead = race->data.flags.any(RE::RACE_DATA::Flag::kFaceGenHead),
				.faceRace = faceRace,
				.faceRacePreset = faceRace != 0 && BaseFor(faceRace, a_female) != nullptr,
				.ownBody = HasBody(race, a_female) };
		}

		bool IsStandInBase(const RE::TESBoundObject* a_base)
		{
			const auto npc = a_base ? a_base->As<RE::TESNPC>() : nullptr;
			return npc && npc->IsPreset();
		}

		// The stand-in is named as its friend is, with their health when hurt (Party::Tag): the name the game gives what the
		// crosshair is on and the one over its head (FriendMarkers).
		void ShowName(std::uint32_t a_id, Remote& a_remote, RE::Actor* a_actor)
		{
			auto tag = Party::Tag(a_id, a_remote.name);
			if (tag.empty() || tag == a_remote.tagShown) {
				return;
			}
			a_actor->SetDisplayName(tag, true);
			a_remote.tagShown = std::move(tag);
		}

		// A stand-in outside kept in the cell under it (CellKeep.h): placed in our player's cell and moved by its position
		// alone, it would stay in the cell it was placed in, and go when the game lets that cell go. One in the saddle has
		// its mount moved instead (the copy of its friend's horse); one in furniture or a kill move stays.
		void KeepInCell(std::uint32_t a_id, RE::Actor* a_actor)
		{
			const auto moved = CellKeep::Keep(a_actor);
			if (!moved) {
				return;
			}
			++(moved->mount ? recelledMounts : recelled);
			logs::info("Players: player {}'s stand-in{} moved from cell {:08X} into {:08X}, the one under it", a_id, moved->mount ? std::format("'s mount {:08X}", moved->actor) : "",
				moved->from, moved->to);
		}

		bool SameSpace(const Protocol::PlayerState& a_a, const Protocol::PlayerState& a_b)
		{
			return a_a.cell == a_b.cell && a_a.worldspace == a_b.worldspace;
		}

		float Distance(const Protocol::PlayerState& a_a, const Protocol::PlayerState& a_b)
		{
			return std::hypot(a_a.x - a_b.x, a_a.y - a_b.y, a_a.z - a_b.z);
		}

		// What makes a stand-in deal nothing: its weapons' damage nothing (kAttackDamageMult; its spells' effects are refused
		// by the magic target hooks). What keeps it up is KeepFull and the health damage hook: its health, magicka and stamina
		// kept full (its friend's game is the one that is hurt, tires and runs out of magicka; a stand-in that did would stop
		// casting or power attacking while its friend goes on).
		// Not an essential flag on the actor: the engine works that one out again from its base and its quest alias each
		// process update and at the start of a kill (+673F30; SE +5D0E30), so one set here is gone before anything asks. Only
		// its base's flag would hold, on a game form others share, and all it could change is a kill that takes no health into
		// a bleedout: either way it fell here, and another is placed (StandInRules::FallOf). The console's kill was seen to do
		// nothing to a stand-in.
		void Neutralise(RE::Actor* a_actor)
		{
			if (const auto values = a_actor->AsActorValueOwner()) {
				values->SetActorValue(RE::ActorValue::kAttackDamageMult, 0.0f);
			}
		}

		void KeepFull(RE::Actor* a_actor)
		{
			const auto values = a_actor->AsActorValueOwner();
			if (!values) {
				return;
			}
			for (const auto value : { RE::ActorValue::kHealth, RE::ActorValue::kMagicka, RE::ActorValue::kStamina }) {
				if (const float lost = -a_actor->GetActorValueModifier(RE::ACTOR_VALUE_MODIFIER::kDamage, value); lost > 0.0f) {
					values->RestoreActorValue(value, Numbers::Or(lost, 0.0f, "a stand-in's health, magicka or stamina"));
				}
			}
		}

		// Talking, pickpocketing, trading, follower commands and looting its body (a dead actor's container menu is an
		// activation too): all blocked. And no "Talk" prompt over it. The blocks stop the activation (ActivateRef +2F11B0,
		// AE 19796, turns one away on kBlockActivate), but the crosshair's prompt (+757A70, AE 40621) reads none of these
		// flags: it shows what the base's GetActivateText gives, and TESNPC's (+3C1000, AE 24716) gives "Talk" whenever the
		// actor can talk to the player (+686770, AE 37469: its ExtraCanTalkToPlayer, else its race's allow-PC-dialogue
		// flag, which every playable race has). So that is turned off on the stand-in itself, as Papyrus' AllowPCDialogue
		// does (the engine's setter +1701C0, AE 11981; SE 11841; CommonLib's Actor::AllowPCDialogue writes the same extra): with
		// it off and our player not sneaking, the game gives no prompt at all. Sneaking gives "Pickpocket" (the race's flag,
		// unless a teammate) and a body "Search": StandInPeace's hook of GetActivateText gives none over a stand-in.
		void BlockActivation(RE::Actor* a_actor)
		{
			a_actor->extraList.SetExtraFlags(static_cast<RE::ExtraFlags::Flag>(
				std::to_underlying(RE::ExtraFlags::Flag::kBlockActivate) | std::to_underlying(RE::ExtraFlags::Flag::kBlockPlayerActivate) |
				std::to_underlying(RE::ExtraFlags::Flag::kBlockActivateText)), true);
			a_actor->AllowPCDialogue(false);
		}

		// Whether a stand-in fell here (StandInRules::FallOf): its life state, and the engine's own word on its death.
		StandInRules::Fall FallOf(RE::Actor* a_actor)
		{
			const auto state = a_actor->AsActorState();
			return StandInRules::FallOf(state ? std::to_underlying(state->GetLifeState()) : StandInRules::kLifeAlive, a_actor->IsDead());
		}

		// Its friend is a beast now: nothing of their face, their skin or their body's shape goes on it (Face, RaceMenu, HeadShape).
		bool IsBeast(const Remote& a_remote) { return a_remote.shownAs && a_remote.shownAs->beast; }

		// Those our game runs that fight the stand-in of a friend who changes: turned on the one placed for their new body.
		std::vector<RE::ActorHandle> FoesOf(RE::Actor* a_standIn)
		{
			std::vector<RE::ActorHandle> out;
			const auto                   handle = a_standIn ? a_standIn->GetHandle() : RE::ActorHandle{};
			for (const auto& [key, actor] : NpcSync::RunActors()) {
				if (handle && actor->GetActorRuntimeData().currentCombatTarget == handle) {
					out.push_back(actor->GetHandle());
				}
			}
			return out;
		}

		void TurnFoes(std::uint32_t a_id, Remote& a_remote, RE::Actor* a_actor)
		{
			if (a_remote.foes.empty() || !a_actor->Is3DLoaded()) {
				return;
			}
			std::size_t turned = 0;
			for (const auto& handle : std::exchange(a_remote.foes, {})) {
				const auto foe = handle.get();
				turned += foe && !foe->IsDead() && StandInPeace::TurnOn(foe.get(), a_actor) ? 1 : 0;
			}
			logs::info("Players: {} who fought player {} before they changed fight on ({:08X})", turned, a_id, a_remote.standInId);
		}

		// It stands here now, with nothing on it yet.
		void Stands(Remote& a_remote, RE::Actor* a_actor, RE::TESNPC* a_preset, RE::TESNPC* a_base)
		{
			a_remote.standIn = a_actor->GetHandle();
			a_remote.base = a_preset;
			a_remote.copy = a_base != a_preset ? a_base : nullptr;
			a_remote.faceShown = a_remote.copy && !IsBeast(a_remote) ? FaceRules::Hash(*a_remote.face) : 0;
			a_remote.weightShown = a_remote.looks->weight;
			a_remote.watch = {};
			a_remote.dressed = false;
			a_remote.checked = false;
			a_remote.wornShown = 0;
			a_remote.voiceShown = 0;
			a_remote.voiceWanted = 0;
			a_remote.voiceJudged = false;
			a_remote.drawFix.Reset();
			a_remote.equipNudge.Reset();
			a_remote.placedAt = Clock::now();
			a_remote.tintAt = {};  // a new head is looked at as soon as it is there
			++a_remote.placed;
		}

		void Place(std::uint32_t a_id, Remote& a_remote, const Protocol::PlayerState& a_at)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto preset = BaseFor(a_remote.shownAs ? a_remote.shownAs->preset : NORD_RACE, a_remote.looks->female);
			if (!preset || !player) {
				a_remote.placeAfter = Clock::now() + 10s;  // said once in the log; looked at again now and then
				return;
			}
			const auto base = BaseWithFace(a_id, a_remote, preset);
			ActionLog::Did("place a copy of", base);
			const auto placed = CellLists::PlaceActor(base);
			const auto actor = placed.get();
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
			const auto figure = figures.find(a_id);  // from our opening, which goes in the frame this one is drawn in
			if ((figure != figures.end() && figure->second.standInId != 0) || std::ranges::any_of(graveyard, [&](const Grave& a_grave) { return a_grave.standsFor == a_id; })) {
				// It takes over from one still standing: no fade in for it. The game's own way, as it does with a reference it
				// has just placed (+365360, ID 22575; SE +307FE0, ID 22092): its Load3D (+2E9EE0, ID 19727; SE +28FB90, ID
				// 19300) then ends the fade and takes the bit off. In a loaded cell the process that fades is made before the 3D is
				// queued (+2D6F80; SE +27D490). Should it miss, the old one stands until the fade is over.
				actor->formFlags |= RE::TESForm::RecordFlags::kDisableFade;  // engine-direct: the game sets this bit directly too, +365360
			}
			lost.Forget(actor->GetFormID());
			NoteBare();
			ActionLog::Did("move", actor);
			actor->SetPosition(Numbers::Point(RE::NiPoint3{ a_at.x, a_at.y, a_at.z }, actor->GetPosition(), "a new stand-in's place"), true);  // engine-direct: the game's own placing, +6770A0
			ActorEngine::NotePlaced(actor);
			actor->SetHeading(Numbers::Angle(a_at.heading, actor->GetAngleZ(), "a new stand-in's heading"));
			// Nothing a player does to a stand-in reaches the preset NPC under it: talking, pickpocketing, trading,
			// follower commands and any other activation are all one activation, blocked here (BlockActivation). It is
			// a friend, not an NPC with dialogue of its own.
			BlockActivation(actor);
			a_remote.tagShown.clear();
			ShowName(a_id, a_remote, actor);
			Neutralise(actor);
			a_remote.baseShouts = Gear::BaseShouts(actor);
			HookCharacterMagic(actor);
			placedThisRun = true;
			Stands(a_remote, actor, preset, base);
			{
				std::scoped_lock l{ lock };
				a_remote.standInId = actor->GetFormID();
				byActor[actor] = a_id;
				CountWatched();
				a_remote.shown = {};
				a_remote.actions.Clear();
				a_remote.aim = 0.0f;
			}
			Allies::LookSoon();  // their companions are judged by it from the next tick on (StandInPeace)
			logs::info("Players: player {}'s stand-in {:08X} placed (base {:08X}, preset {:08X}, face {}) at ({:.0f},{:.0f},{:.0f}) in {:08X}", a_id, a_remote.standInId,
				base->GetFormID(), preset->GetFormID(), FaceRules::FitName(a_remote.fit), a_at.x, a_at.y, a_at.z, a_at.cell ? a_at.cell : a_at.worldspace);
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
		if (!HookSlot<UpdateFn>(characterVtable, UPDATE_INDEX, &UpdateHook, originalUpdate, "Character update")) {
			logs::error("Players: without the Character update hook no stand-in is placed");
			return false;
		}
		hooked = true;
		// Without it no friend is shown in our opening: a figure there must never have a body.
		havokHooked = HookSlot<HavokFn>(characterVtable, HAVOK_INDEX, &HavokHook, originalHavok, "Character body in the physics");
		prepareHooked = HookSlot<PrepareFn>(characterVtable, PREPARE_INDEX, &PrepareHook, originalPrepare, "Character animation update");
		{
			// Without all three no friend walks in our opening: a swing there must never be a blow.
			REL::Relocation<std::uintptr_t> hitFrame{ RE::VTABLE_HitFrameHandler[0] };
			REL::Relocation<std::uintptr_t> anticipate{ RE::VTABLE_AnticipateAttackHandler[0] };
			REL::Relocation<std::uintptr_t> arrow{ RE::VTABLE_ArrowReleaseHandler[0] };
			blowsHooked = HookSlot<WordFn>(hitFrame.address(), WORD_INDEX, &HitFrameHook, originalHitFrame, "hit frame of an attack") &&
			              HookSlot<WordFn>(anticipate.address(), WORD_INDEX, &AnticipateHook, originalAnticipate, "word before a hit frame") &&
			              HookSlot<WordFn>(arrow.address(), WORD_INDEX, &ArrowHook, originalArrow, "arrow let go");
		}
		HookIdlePick();
		HookActions();
		HookDialogueItem();
		ActorEngine::Install();  // without it, stand-ins are placed each frame as before
		// Without these, stand-ins are placed and moved as before; their legs stand still.
		REL::Relocation<std::uintptr_t> speedChannel{ RE::VTABLE_BSTAnimationGraphDataChannel_Actor_float_ActorSpeedChannel_[0] };
		REL::Relocation<std::uintptr_t> directionChannel{ RE::VTABLE_BSTAnimationGraphDataChannel_Actor_float_ActorDirectionChannel_[0] };
		const bool speed = HookSlot<PollFn>(speedChannel.address(), CHANNEL_POLL_INDEX, &SpeedPoll, originalSpeedPoll, "graph's Speed channel");
		const bool direction = speed && HookSlot<PollFn>(directionChannel.address(), CHANNEL_POLL_INDEX, &DirectionPoll, originalDirectionPoll, "graph's Direction channel");
		if (!direction) {
			logs::warn("Players: the graph's {} channel is not ours: stand-ins' legs won't follow their friends'", speed ? "Direction" : "Speed");
		}
		// Without it, a stand-in's graph is level whatever its friend looks at: its aim and upper body don't follow.
		REL::Relocation<std::uintptr_t> pitchChannel{ RE::VTABLE_BSTAnimationGraphDataChannel_Actor_float_ActorPitchChannel_[0] };
		if (!HookSlot<PollFn>(pitchChannel.address(), CHANNEL_POLL_INDEX, &PitchPoll, originalPitchPoll, "graph's Pitch channel")) {
			logs::warn("Players: the graph's Pitch channel is not ours: stand-ins won't look or aim up and down as their friends do");
		}
		// Without these, a copied dragon flies where its runner's does, its wings and turns its own graph's.
		REL::Relocation<std::uintptr_t> turnDeltaChannel{ RE::VTABLE_BSTAnimationGraphDataChannel_Actor_float_ActorTurnDeltaChannel_[0] };
		REL::Relocation<std::uintptr_t> pitchDeltaChannel{ RE::VTABLE_BSTAnimationGraphDataChannel_Actor_float_ActorPitchDeltaChannel_[0] };
		REL::Relocation<std::uintptr_t> targetSpeedChannel{ RE::VTABLE_BSTAnimationGraphDataChannel_Actor_float_ActorTargetSpeedChannel_[0] };
		if (!HookSlot<PollFn>(turnDeltaChannel.address(), CHANNEL_POLL_INDEX, &TurnDeltaPoll, originalTurnDeltaPoll, "graph's TurnDelta channel") ||
			!HookSlot<PollFn>(pitchDeltaChannel.address(), CHANNEL_POLL_INDEX, &PitchDeltaPoll, originalPitchDeltaPoll, "graph's PitchDelta channel") ||
			!HookSlot<PollFn>(targetSpeedChannel.address(), CHANNEL_POLL_INDEX, &TargetSpeedPoll, originalTargetSpeedPoll, "graph's TargetSpeed channel")) {
			logs::warn("Players: a flight channel is not ours: copied dragons fly where their runners' do, but bank and flap as their own graphs say");
		}
		// What a stand-in does to others here: nothing (its spells' effects on Character are hooked once one is placed).
		HookPlayerMagic();
		if (!HookSlot<HealthDamageFn>(characterVtable, HEALTH_DAMAGE_INDEX, &CharacterHealthDamage, originalCharacterHealthDamage, "Character health damage")) {
			logs::warn("Players: health a stand-in's blow takes from an NPC here is not given back");
		}
		if (const auto player = RE::PlayerCharacter::GetSingleton()) {
			const auto playerVtable = *reinterpret_cast<const std::uintptr_t*>(player);
			if (playerVtable == characterVtable ||
				!HookSlot<HealthDamageFn>(playerVtable, HEALTH_DAMAGE_INDEX, &PlayerHealthDamage, originalPlayerHealthDamage, "player's health damage")) {
				logs::warn("Players: health a stand-in's blow takes from our player is not given back");
			}
		}
		if (const auto events = RE::ScriptEventSourceHolder::GetSingleton()) {
			events->AddEventSink<RE::TESHitEvent>(&deedSink);
			events->AddEventSink<RE::TESSpellCastEvent>(&deedSink);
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

	void Named(std::uint32_t a_playerId, std::string_view a_name)
	{
		std::scoped_lock l{ lock };
		if (const auto it = players.find(a_playerId); it != players.end()) {
			it->second.name = std::string{ a_name };
		}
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
		auto& remote = it->second;
		// The race it is shown with: one with no body here (a mod's beast this game lacks) leaves it as it was, still standing.
		auto looks = a_looks;
		remote.shownAs = StandInRules::BodyFor(RaceFactsOf(a_looks.race, a_looks.female), remote.shownAs, NORD_RACE);
		looks.race = remote.shownAs->race;
		if (looks.race != a_looks.race) {
			logs::info("Players: player {}'s race {:08X} has no body here: shown as race {:08X}", a_playerId, a_looks.race, looks.race);
		}
		const auto change = remote.looks ? StandInRules::Compare(*remote.looks, looks) : StandInRules::Change::kRemake;
		const bool body = !remote.looks || change == StandInRules::Change::kRemake || remote.looks->worn != looks.worn;
		remote.looks = looks;
		if (body) {
			// Said when the body or the armor changed; a hand's change (many a fight) only re-dresses.
			logs::info("Players: player {}'s looks: race {:08X}, {}, {} worn items", a_playerId, a_looks.race, a_looks.female ? "female" : "male", a_looks.worn.size());
		}
		if (remote.standInId == 0 || change == StandInRules::Change::kSame) {
			return;
		}
		if (change == StandInRules::Change::kRemake) {
			remote.foes = FoesOf(remote.standIn.get().get());
			TakeAway(a_playerId, remote, "their body changed", true);  // another race, sex or weight: another preset, another body
		} else {
			remote.dressed = false;  // the same stand-in, dressed again in the next frame
		}
	}

	void Faced(std::uint32_t a_playerId, const Protocol::PlayerFace& a_face)
	{
		const auto it = players.find(a_playerId);
		if (it == players.end()) {
			return;
		}
		auto& remote = it->second;
		++remote.facesIn;
		if (remote.face && *remote.face == a_face) {
			return;
		}
		if (a_face.race != 0) {
			if (const auto body = StandInRules::BodyOf(RaceFactsOf(a_face.race, a_face.female), NORD_RACE); !body || body->beast) {
				return;  // a werewolf's: the face they have as a person is kept for when they are one again
			}
		}
		remote.face = a_face;
		logs::info("Players: player {}'s face {:08X}: race {:08X}, {}, {} head parts, {} tints", a_playerId, FaceRules::Hash(a_face), a_face.race,
			a_face.female ? "female" : "male", a_face.headParts.size(), a_face.tints.size());
		// A stand-in already there is placed again with it in the next frame (FaceStep), when it is one that goes on.
	}

	void ModLooked(const Protocol::ModLookPart& a_part)
	{
		if (const auto it = players.find(a_part.player); it != players.end()) {
			KeepModLook(it->second, a_part);
		}
	}

	void Acted(std::uint32_t a_playerId, const std::vector<Protocol::PlayerAction>& a_actions)
	{
		const auto     now = Clock::now();
		std::scoped_lock l{ lock };
		const auto     it = players.find(a_playerId);
		if (it == players.end()) {
			return;
		}
		auto& remote = it->second;
		remote.actionsIn += a_actions.size();
		if (remote.standInId == 0) {
			remote.actionsUnplaced += a_actions.size();  // no stand-in here to play them (elsewhere, or far)
			return;
		}
		for (const auto& action : a_actions) {
			remote.actions.Push(NpcRules::Event{ action.event, action.stagger }, action.sentMs ? remote.buffer.sender.At(action.sentMs) : std::nullopt, now);
		}
	}

	void Frame()
	{
		FaceHook::Frame();
		if (players.empty()) {
			return;
		}
		const auto now = Clock::now();
		RepairOursIfGone(now);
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
			// One that fell here (StandInRules::Falls): taken away at once and another placed, its friend being up. A pair it
			// is held in (a kill move) ends first. Until then it is a body wearing its friend's gear, and never looted: its
			// activation, blocked when it was placed, is blocked again in case a script opened it (BlockActivation).
			if (actor && remote.standInId != 0 && FallOf(actor.get()) != StandInRules::Fall::kStanding) {
				BlockActivation(actor.get());
			}
			if (actor && remote.standInId != 0 && !Pairs::Held(actor.get())) {
				if (const auto fall = FallOf(actor.get()); fall != StandInRules::Fall::kStanding) {
					const auto wait = remote.falls.Fell(now);
					remote.lastFall = fall;
					if (remote.falls.total <= 3 || wait != Clock::duration::zero()) {
						logs::warn("Players: player {}'s stand-in {:08X} is {} here (life state {}): taken away, another placed{} ({} so far)", id, remote.standInId,
							StandInRules::FallName(fall), actor->AsActorState() ? std::to_underlying(actor->AsActorState()->GetLifeState()) : 0u,
							wait != Clock::duration::zero() ? " in 10 s: they keep falling" : "", remote.falls.total);
					}
					TakeAway(id, remote, fall == StandInRules::Fall::kDead ? "it died here" : "it fell here");
					remote.placeAfter = now + RESPAWN_AFTER + wait;
					continue;
				}
			}
			// Whether it is wanted (SpaceRules::Judge): its friend's status taking them through a door, a fast travel or a load
			// takes it away at once, before their first state from the other side.
			const auto status = Party::StatusOf(id);
			const bool travelling = status && (status->flags & Protocol::kStatusTravelling) != 0;
			if (!travelling) {
				remote.travelSince.reset();
				remote.travelCapped = false;
			} else if (!remote.travelSince) {
				remote.travelSince = now;
			} else if (!remote.travelCapped && now - *remote.travelSince >= SpaceRules::TRAVEL_HIDES_FOR) {
				remote.travelCapped = true;
				++travelCapped;
				logs::warn("Players: player {}'s status has said travelling for {} s: their states say where they are from now on", id,
					std::chrono::duration_cast<std::chrono::seconds>(SpaceRules::TRAVEL_HIDES_FOR).count());
			}
			const SpaceRules::Seen seen{ .hereInWorld = here.has_value(),
				.haveState = sample.has_value(),
				.haveLooks = remote.looks.has_value(),
				.sameSpace = here && sample && SameSpace(*here, sample->state),
				.distance = here && sample ? Distance(*here, sample->state) : 0.0f,
				.placed = actor != nullptr,
				.travellingFor = remote.travelSince ? std::optional<Clock::duration>{ now - *remote.travelSince } : std::nullopt };
			remote.why = SpaceRules::Judge(seen);
			if (remote.why != SpaceRules::Why::kShown) {
				if (actor) {
					travelTaken += remote.why == SpaceRules::Why::kTravelling ? 1 : 0;
					TakeAway(id, remote, SpaceRules::WhyName(remote.why));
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
			if (FaceStep(id, remote, actor.get(), now, [&](std::string_view a_why) { TakeAway(id, remote, a_why, true); })) {
				continue;  // placed again with the face it should show
			}
			if (remote.drawnWatch.Tick(actor->Is3DLoaded(), now)) {
				// In the world but drawn nowhere (its cell let go): placed again where we are.
				++no3dTaken;
				TakeAway(id, remote, "no 3D");
				continue;
			}
			if (now >= remote.nextCellCheck) {
				remote.nextCellCheck = now + SpaceRules::CELL_CHECK_EVERY;
				KeepInCell(id, actor.get());
			}
			if (!IsBeast(remote)) {
				ModLooksStep(id, remote, actor.get(), now);
				WornShapes::Step(id, actor.get(), remote.shapes);
			}
			TurnFoes(id, remote, actor.get());
			if (!remote.dressed) {
				Dress(id, remote, actor.get());
			} else if (now >= remote.nextCheck && actor->Is3DLoaded()) {
				Check(id, remote, actor.get(), now);
			}
			if (now < strideUntil) {
				remote.stride.Look(actor.get(), now);
			}
			KeepFull(actor.get());
			ShowName(id, remote, actor.get());  // their health on it when it changed (their status)
			FixDraw(id, remote, actor.get(), sample->state, now);
			if (eventsFromTick && actor->Is3DLoaded()) {
				Gait::Step  step;
				std::vector<NpcRules::Event> actions;
				{
					std::scoped_lock l{ lock };
					step = Gait::Next(remote.shown, sample->state, sample->held, remote.air);
					if (Riding::Seated(actor.get()) || Riding::Boarding(actor.get()) || Furniture::Held(actor.get()) || Pairs::Held(actor.get()) || Knocks::Held(actor.get())) {
						step.events.clear();  // in the saddle (Riding.h) or furniture (Furniture.h): its walk is told again once it is out
					} else {
						remote.shown = step.shown;
					}
					actions = remote.actions.DueEvents(now - StateBuffer::Buffer::Delay());
					if (!actions.empty()) {
						remote.actedAt = now;
					}
				}
				TellGraph(actor.get(), id, step);
				PlayActions(actor.get(), id, actions);  // its friend's actions from the tick too, as its legs' events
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
		{
			std::scoped_lock held{ drawnLock };
			drawnIds.Clear();
		}
		std::scoped_lock l{ lock };
		players.clear();
		byActor.clear();
		CountWatched();
	}

	std::size_t Count()
	{
		return players.size();
	}

	bool IsOurs(const RE::Actor* a_actor)
	{
		if (!a_actor) {
			return false;
		}
		std::scoped_lock l{ lock };
		const auto       actor = const_cast<RE::Actor*>(a_actor);
		return byActor.contains(actor) || retiring.contains(actor) || ghosts.contains(actor);
	}

	bool IsStandInId(RE::FormID a_id)
	{
		return watched.load(std::memory_order_relaxed) != 0 && watchedIds.Contains(a_id);
	}

	bool AnyStandIn()
	{
		return watched.load(std::memory_order_relaxed) != 0;
	}

	bool MadeAsStandIn(const RE::Actor* a_actor)
	{
		return a_actor && a_actor->GetFormID() >= 0xFF000000 && a_actor != RE::PlayerCharacter::GetSingleton() &&
		       IsStandInBase(a_actor->GetObjectReference());
	}

	bool HasBody(const RE::TESRace* a_race, bool a_female)
	{
		const auto sex = a_female ? RE::SEXES::kFemale : RE::SEXES::kMale;
		const auto named = [](const char* a_path) { return a_path && *a_path; };
		return a_race->skin && named(a_race->skeletonModels[sex].GetModel()) && named(a_race->behaviorGraphs[sex].GetModel());
	}

	RE::NiPointer<RE::Actor> StandInOf(std::uint32_t a_playerId)
	{
		RE::ActorHandle handle;
		RE::FormID      id = 0;
		{
			std::scoped_lock l{ lock };
			const auto       it = players.find(a_playerId);
			if (it == players.end()) {
				return {};
			}
			handle = it->second.standIn;
			id = it->second.standInId;
		}
		auto actor = handle.get();
		if (!actor || id == 0 || actor->GetFormID() != id) {
			return {};
		}
		return actor;
	}

	std::string NameOf(std::uint32_t a_playerId)
	{
		std::scoped_lock l{ lock };
		const auto       it = players.find(a_playerId);
		return it == players.end() ? std::string{} : it->second.name;
	}

	std::optional<bool> Vampire(std::uint32_t a_playerId)
	{
		constexpr RE::FormID VAMPIRE = 0x000A82BB;  // the keyword every vampire race has, the vampire lord's too
		const auto           it = players.find(a_playerId);
		const auto           race = it != players.end() && it->second.looks ? RE::TESForm::LookupByID<RE::TESRace>(it->second.looks->race) : nullptr;
		return race ? std::optional{ race->HasKeywordID(VAMPIRE) } : std::nullopt;
	}

	bool GoesOn(std::uint32_t a_playerId)
	{
		std::scoped_lock l{ lock };
		const auto       it = players.find(a_playerId);
		const auto       sampled = it != players.end() ? it->second.buffer.Sample(Clock::now()) : std::nullopt;
		return sampled && !sampled->held;
	}

	std::vector<std::pair<std::uint32_t, RE::NiPointer<RE::Actor>>> StandIns()
	{
		std::vector<std::tuple<std::uint32_t, RE::ActorHandle, RE::FormID>> placed;
		{
			std::scoped_lock l{ lock };
			for (const auto& [playerId, remote] : players) {
				if (remote.standInId != 0) {
					placed.emplace_back(playerId, remote.standIn, remote.standInId);
				}
			}
		}
		std::vector<std::pair<std::uint32_t, RE::NiPointer<RE::Actor>>> out;
		for (const auto& [playerId, handle, id] : placed) {
			if (auto actor = handle.get(); actor && actor->GetFormID() == id) {
				out.emplace_back(playerId, std::move(actor));
			}
		}
		return out;
	}

	std::uint32_t PlayerOf(const RE::Actor* a_actor)
	{
		if (!a_actor) {
			return 0;
		}
		std::scoped_lock l{ lock };
		const auto       it = byActor.find(const_cast<RE::Actor*>(a_actor));
		return it == byActor.end() ? 0 : it->second;
	}

	std::optional<Clock::time_point> SenderTime(std::uint32_t a_playerId, std::uint32_t a_sentMs)
	{
		if (a_sentMs == 0) {
			return std::nullopt;
		}
		std::scoped_lock l{ lock };
		const auto       it = players.find(a_playerId);
		return it != players.end() ? it->second.buffer.sender.At(a_sentMs) : std::nullopt;
	}

	std::vector<Protocol::PlayerState> FriendStates(bool a_awake)
	{
		std::vector<Protocol::PlayerState> out;
		std::scoped_lock                   l{ lock };
		for (const auto& [id, remote] : players) {
			if (!remote.buffer.snapshots.empty() && !(a_awake && Party::Stopped(id))) {
				out.push_back(remote.buffer.snapshots.back().state);
			}
		}
		return out;
	}

	std::vector<Friend> Friends()
	{
		std::vector<Friend> out;
		std::scoped_lock    l{ lock };
		for (const auto& [id, remote] : players) {
			Friend shown{ .id = id, .name = remote.name, .standIn = remote.standIn };
			if (!remote.buffer.snapshots.empty()) {
				shown.state = remote.buffer.snapshots.back().state;
			}
			out.push_back(std::move(shown));
		}
		return out;
	}

	void SetCopies(std::size_t a_count)
	{
		copies.store(a_count, std::memory_order_relaxed);
	}

	bool SwimsAsMode(const RE::Actor* a_actor)
	{
		const auto race = a_actor ? a_actor->GetRace() : nullptr;
		return !race || race->data.flags.any(RE::RACE_DATA::Flag::kWalks);
	}

	bool OffDepth(RE::Actor* a_actor, const Protocol::PlayerState& a_state, float* a_drift)
	{
		if ((a_state.flags & Protocol::kSwimming) == 0 || !a_actor) {
			return false;
		}
		const float after = a_actor->GetPositionZ();
		if (a_drift) {
			*a_drift = after - a_state.z;
		}
		return Gait::Refloat(a_state, a_state.z, after);
	}
}
