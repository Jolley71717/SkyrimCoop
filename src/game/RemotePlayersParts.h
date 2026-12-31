#pragma once

#include "BodyShapes.h"
#include "ModLooks.h"
#include "Protocol.h"
#include "game/ActorEngine.h"
#include "game/CellRules.h"
#include "game/EngineDrive.h"
#include "game/Face.h"
#include "game/FaceRules.h"
#include "game/Gait.h"
#include "game/GaitDrive.h"
#include "game/HeadShape.h"
#include "game/NpcRules.h"
#include "game/PeaceRules.h"
#include "game/PlayerHits.h"
#include "game/Retire.h"
#include "game/RideRules.h"
#include "game/SpaceRules.h"
#include "game/StandInRules.h"
#include "game/StateBuffer.h"
#include "game/ThroughSave.h"
#include "game/VtableHook.h"
#include "game/WaterRules.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <deque>
#include <format>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

// What the files of RemotePlayers share among themselves, and nobody else: another module asks RemotePlayers.h. What only one of
// them uses stays in that one.
namespace RemotePlayers
{
	inline namespace Parts
	{
		using Clock = std::chrono::steady_clock;

		// After a stand-in is taken away for a save, the next is placed no sooner than this. One replaced by another (its
		// friend's body or face changed) is followed at once, and stands until then (Retire::Stands).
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

		struct Remote
		{
			std::string                          name;
			std::optional<Protocol::PlayerLooks> looks;  // its race: the one it is shown with (shownAs)
			std::optional<StandInRules::Body>    shownAs;  // the race it is shown with and the preset that is made from
			StateBuffer::Buffer                  buffer;  // under lock: the hook reads it

			// The stand-in (main thread), and what the hook keeps of it (under lock).
			RE::ActorHandle   standIn;
			RE::FormID        standInId = 0;
			RE::TESNPC*       base = nullptr;
			bool              dressed = false;
			std::size_t       wornShown = 0;  // of looks->worn, the items the stand-in was dressed in
			std::size_t       wornInstead = 0;  // and those of the base game it wears for some this game lacks
			Clock::time_point placeAfter{};
			Clock::time_point placedAt{};
			std::uint32_t     placed = 0;
			std::string       tagShown;  // the name the stand-in shows now: its friend's, with their health when hurt (Party::Tag)
			// Its friend's status has said travelling since (none: it doesn't), whether that ran past SpaceRules::TRAVEL_HIDES_FOR,
			// the stand-in's 3D watched while it should be shown, and when it is next checked to be in the cell under it.
			std::optional<Clock::time_point> travelSince;
			bool                             travelCapped = false;
			SpaceRules::Drawn                drawnWatch;
			Clock::time_point                nextCellCheck{};
			SpaceRules::Why                  why = SpaceRules::Why::kNoState;  // the last judgement (`standins`)

			Gait::Shown   shown;  // under lock
			std::uint64_t drawn = 0;
			std::uint64_t takenEvents = 0;
			std::uint64_t refusedEvents = 0;
			std::string   lastRefused;
			// In water (under lock): the engine's swim starts and stops SetSwimming made (Water::SwimPlaced), of those the
			// actions not performed, and how often the engine's update moved it off the height it is shown at (OffDepth).
			WaterRules::SwimTold swimTold;  // what its graph has taken of them
			std::uint64_t swimTaken = 0;
			std::uint64_t swimRefused = 0;
			std::uint64_t swimNone = 0;  // ... those the game's data has none for (WaterRules::SwimAnswer): never, for a person
			std::uint64_t refloats = 0;
			float         drift = 0.0f;  // the engine's last update's move off its height while swimming (OffDepth's a_drift)
			Protocol::PlayerState lastDrawn;
			bool          hasDrawn = false;
			Stride            stride;  // main thread
			ActorEngine::Body body;  // the update hook's alone: how the engine last moved the stand-in (ActorEngine.h)
			EngineDrive::HandBack handBack;  // the same: how far a pair's end left it off its place
			Gait::StuckWatch  stuck;  // under lock
			bool              heldByAnimation = false;  // its graph's bAnimationDriven as last read (under lock)
			std::string       lastEvent;                // the last event its graph was sent, "-" before it if turned away (under lock)
			std::optional<Clock::time_point> lastEventAt;
			Gait::DriftWatch  sneakDrift, sprintDrift;  // under lock
			Gait::Air         air;  // under lock: how it goes up and down while off the ground
			std::optional<Clock::time_point> actedAt;  // when its last action was played (under lock; Gait::Doing::acting)

			// What its friend does (Acted): played on its graph at the moment the stand-in is drawn at (under lock).
			NpcRules::ActionQueue   actions;
			StandInRules::ActCounts played;
			StandInRules::ActCounts refused;  // its graph turned them away
			std::uint64_t           actionsIn = 0;
			std::uint64_t           actionsUnplaced = 0;  // came while it had no stand-in here: not played
			std::string             lastActionRefused;
			std::vector<std::pair<NpcRules::Event, Clock::time_point>> again;  // actions its graph turned away, tried again a while (StandInRules::ACTION_RETRY)
			std::vector<std::pair<NpcRules::Event, Clock::time_point>> waiting;  // cast steps its caster is not ready for yet, tried again as long (PlayAction)
			float                   aim = 0.0f;  // the pitch it aims at (StandInRules::AimPitch)
			// What it did here, its friend's game being the one that deals it all (the hooks and event sinks, under lock):
			// effects of its spells refused and let take hold (on itself), its blows and casts, health its blows took
			// here (none expected: its damage is nothing) and gave back.
			std::uint64_t magicRefused = 0;
			std::uint64_t magicKept = 0;
			// What the world did to it here (StandInPeace.h): effects anyone put on it, refused, hits that still landed on
			// it (none expected: weapons and spells pass through it, PeaceRules.h), and the health anyone or anything took
			// from it (a blade, an arrow, a trap, a fall), given back at once in the health damage hook (wounds, how much).
			std::uint64_t magicOnRefused = 0;
			std::uint64_t hitsOn = 0;
			std::uint64_t woundsOn = 0;
			float         healthBack = 0.0f;
			std::uint64_t blows = 0;
			std::uint64_t casts = 0;
			std::uint64_t damaged = 0;
			float         dealt = 0.0f;
			float         undone = 0.0f;

			// What it holds (main thread): the gear it was dressed for, read back now and then.
			Protocol::NpcGear       gear;
			std::size_t             gearMissing = 0;
			std::size_t             refusedForms = 0;  // named forms no player wears or holds there: left out
			NpcRules::GearShown     held;
			bool                    checked = false;
			std::uint32_t           voiceShown = 0;
			std::uint32_t           voiceWanted = 0;     // its friend's voice, as the looks name it (0: none ready)
			bool                    voiceJudged = false;  // named (not unnamed): the stand-in's is checked against it
			std::uint32_t           baseShouts = 0;       // the shouts its base kept when it was placed (Gear::BaseShouts: never changed)
			std::uint64_t           redressed = 0;
			std::uint64_t           ammoGiven = 0;
			std::vector<Protocol::Worn> wornLogged;  // the worn list last said in the log
			Clock::time_point       nextCheck{};
			Clock::time_point       redressAfter{};
			// Its stand-ins that fell here (died, bled out, were knocked out: StandInRules::Falls), each taken away and a
			// new one placed; how the last one fell.
			StandInRules::Falls     falls;
			StandInRules::Fall      lastFall = StandInRules::Fall::kStanding;

			// Its face (main thread): what its friend's game sent, whether it goes on (FaceRules::Fits), the copy of the
			// preset it stands on with it (none: the preset itself), the face that copy shows (its hash; 0: the preset's),
			// how its head is watched, and whether its friend's face was given up here for the session.
			std::optional<Protocol::PlayerFace> face;
			std::uint64_t                       facesIn = 0;
			FaceRules::Fit                      fit = FaceRules::Fit::kNoFace;
			RE::TESNPC*                         copy = nullptr;
			std::uint32_t                       faceShown = 0;
			std::uint32_t                       faceTried = 0;  // the face it was placed for (WantedFace; shown or not)
			float                               weightShown = 0.0f;
			FaceRules::Watch                    watch;
			bool                                faceGivenUp = false;
			std::uint64_t                       faceRemakes = 0;
			Clock::time_point                   faceRemakeAfter{};
			std::vector<RE::ActorHandle>        foes;  // FoesOf it, until they are turned on the next one
			// Its face tint (Face::Tint, the dark face's fix): the colour it is given, when it is next looked at (its 3D may
			// be built again), the face materials given it and whether that was said.
			std::uint32_t                       tintColor = 0;
			Clock::time_point                   tintAt{};
			std::uint64_t                       tintsSet = 0;
			bool                                tintSaid = false;
			// What looks mods add to it (common/ModLooks.h; main thread): the runs still coming in, its friend's sliders once a
			// whole one came, and whether the stand-in has them (RaceMenu). Looked at again every MOD_LOOKS_EVERY: another
			// mod here may give it a body of its own, and is not fought for ever.
			std::array<ModLooks::Assembler, Protocol::MOD_LOOK_KINDS> modLooksIn;
			std::optional<std::vector<ModLooks::Slider>>              sliders;
			bool                                                      slidersShown = false;
			std::optional<std::vector<ModLooks::Overlay>>             overlays;
			bool                                                      overlaysShown = false;
			std::optional<HeadShape::Shape>                           head;
			bool                                                      headShown = false;
			std::optional<std::vector<ModLooks::Bone>>                bones;
			bool                                                      bonesShown = false;
			std::optional<std::vector<ModLooks::Skin>>                skins;
			bool                                                      skinsShown = false;
			std::vector<ModLooks::Dye>                                dyes;
			std::vector<BodyShapes::Print>                            shapes;
			std::uint32_t                                             slidersAgain = 0;
			Clock::time_point                                         modLooksAt{};
			StandInRules::DrawFix   drawFix;  // its weapon drawn or put away as its friend's is (the game's own way)
			StandInRules::EquipNudge equipNudge;  // an equip whose model load stays pending, finished the game's own way
			// Frames (not asks) that told it again, as the game's own update would: one slow draw counts dozens (under lock).
			std::uint64_t           drawsFinished = 0;
		};

		extern thread_local int ownCalls;
		struct Own
		{
			Own() { ++ownCalls; }
			~Own() { --ownCalls; }
		};

		// The middle-high process's hand model loads: pending (+0x1F8 right, +0x1FA left; 0xFFFF none) and last loaded
		// (+0x304, +0x306), Skyrim SE 1.7.104 (StandInRules::EquipNudge). None without middle-high data.
		struct EquipLoad
		{
			std::uint16_t right = 0xFFFF, left = 0xFFFF, loadedRight = 0xFFFF, loadedLeft = 0xFFFF;
			[[nodiscard]] bool Pending() const { return left != 0xFFFF || right != 0xFFFF; }
			[[nodiscard]] std::string Line() const { return std::format("{:04X}/{:04X} loaded={:04X}/{:04X}", right, left, loadedRight, loadedLeft); }
		};

		// The stand-ins on their way out of the world (main thread): disabled, then deleted once that is done
		// (src/game/Retire.h), then held until the game lets go of them. The hook keeps their AI off all the while.
		struct Grave
		{
			RE::ActorHandle                  actor;
			RE::FormID                       id = 0;
			RE::FormID                       base = 0;    // what it was placed from: a load only removes an actor of that base
			Clock::time_point                placedAt{};  // long ago for one this game did not place
			std::optional<Clock::time_point> disabledAt;
			std::uint64_t                    disabledTick = 0;
			bool                             deleted = false;
			bool                             toldStuck = false;
			bool                             toldHeld = false;  // the log said once it waits for its cell or a load
			bool                             heldNow = false;   // its cell is not attached or only just, or a load: out of sight (Retire::MayTouch)
			CellRules::Refusal               refusal;           // the cells do not list it right: it is not given to the collector
			// The copy of a preset it stood on with its friend's face (Face.h), until its 3D is gone and it is deleted: no
			// other face is written into that copy meanwhile (FaceRules::CopyBook, a_inUse).
			const RE::TESNPC* copy = nullptr;
			// Off its mount, or its rider off it, before it is disabled (Riding::Release): our player on it is waited for.
			// One our player rides is listed as retiring (its AI off) only once our player is off: it still runs its own.
			RideRules::Leave leave;
			bool             rideFree = false;
			bool             listed = false;  // in retiring
			// The friend whose next stand-in this one stands in for until that is to be seen, and since when (Retire::Stands).
			std::optional<std::uint32_t> standsFor;
			Clock::time_point            replacedAt{};
			std::uint32_t                nextTicks = 0;  // ticks in a row that one was to be seen
			bool                         looks = false;  // it still has its friend's looks from RaceMenu and what they have out (LooksGo)
			bool                         bare = false;   // placed without its base's scripts (Retire::Lost::Body::bare)
		};

		constexpr auto                   REPAIR_OURS_AFTER = 2s;
		// A friend's changed face makes a new stand-in no sooner than this after the last (a face editor's last steps).
		constexpr auto FACE_REMAKE_COOL = 2s;

		// ---- RemotePlayers.cpp's: the players, the hook of the update and placing (main thread; under lock, and the atomics, any) ----
		extern std::mutex lock;
		extern std::unordered_map<std::uint32_t, Remote> players;
		extern std::unordered_map<RE::Actor*, std::uint32_t> byActor;
		extern std::unordered_map<RE::Actor*, RE::FormID> retiring;
		extern std::atomic<std::size_t> standIns;
		extern std::atomic<std::size_t> watched;
		extern std::atomic<std::size_t> copies;
		extern PeaceRules::IdSet<PeaceRules::MAX_WATCHED> watchedIds;
		extern bool hooked;
		extern std::uint64_t travelTaken;
		extern std::uint64_t travelCapped;
		extern std::uint64_t recelled;
		extern std::uint64_t recelledMounts;
		extern std::uint64_t no3dTaken;
		extern bool placedThisRun;
		extern std::uintptr_t characterVtable;
		extern std::atomic<bool> eventsFromTick;

		bool Watching();
		void CountWatched();
		Remote* RemoteOf(const RE::TESObjectREFR* a_ref);
		RE::TESNPC* BaseFor(RE::FormID a_race, bool a_female);
		StandInRules::RaceFacts RaceFactsOf(RE::FormID a_race, bool a_female);
		bool IsStandInBase(const RE::TESBoundObject* a_base);
		bool IsCurrentStandIn(const RE::Actor* a_actor);
		bool SameSpace(const Protocol::PlayerState& a_a, const Protocol::PlayerState& a_b);
		float Distance(const Protocol::PlayerState& a_a, const Protocol::PlayerState& a_b);
		void Neutralise(RE::Actor* a_actor);
		void KeepFull(RE::Actor* a_actor);
		void BlockActivation(RE::Actor* a_actor);
		bool IsBeast(const Remote& a_remote);
		void Stands(Remote& a_remote, RE::Actor* a_actor, RE::TESNPC* a_preset, RE::TESNPC* a_base);

		// ---- RemotePlayersGraph.cpp's: the graph and what is played on it (the engine's threads; hooked on the main one) ----
		constexpr std::size_t CHANNEL_POLL_INDEX = 1;
		using PollFn = void (*)(void*, bool);
		extern PollFn originalSpeedPoll;
		extern PollFn originalDirectionPoll;
		extern GaitDrive::Table<const RE::Actor*> drive;
		extern std::atomic<std::uint64_t> speedsDriven;
		extern std::atomic<std::uint64_t> directionsDriven;
		extern PollFn originalTurnDeltaPoll;
		extern PollFn originalPitchDeltaPoll;
		extern PollFn originalTargetSpeedPoll;
		extern std::atomic<std::uint64_t> flightDriven;
		extern PollFn originalPitchPoll;
		extern std::atomic<std::uint64_t> pitchesDriven;
		extern std::atomic<std::uint64_t> jumpsMade;
		extern std::atomic<std::uint64_t> jumpsRefused;
		extern std::atomic<std::uint64_t> posesKept;
		extern std::atomic<std::uint64_t> drivenKept;
		extern std::atomic<std::uint64_t> drivenKeptCopies;
		extern std::atomic<std::uint64_t> freed;
		extern std::atomic<std::uint64_t> retold;
		extern std::atomic<bool> silenced;
		extern std::atomic<std::uint64_t> linesHushed;

		const RE::BSFixedString& Name(std::string_view a_text);
		void SpeedPoll(void* a_channel, bool a_flag);
		void DirectionPoll(void* a_channel, bool a_flag);
		void TurnDeltaPoll(void* a_channel, bool a_flag);
		void PitchDeltaPoll(void* a_channel, bool a_flag);
		void TargetSpeedPoll(void* a_channel, bool a_flag);
		void PitchPoll(void* a_channel, bool a_flag);
		std::string GraphReadings(RE::Actor* a_actor);
		void TellGraph(RE::Actor* a_actor, std::uint32_t a_player, const Gait::Step& a_step);
		bool HookIdlePick();
		bool HookActions();
		void HookDialogueItem();
		Gait::Doing DoingOf(RE::Actor* a_actor, const Protocol::PlayerState& a_state, bool a_seated, std::optional<Clock::time_point> a_actedAt);
		bool FreeStuck(RE::Actor* a_actor, std::uint32_t a_player, bool a_moving, bool a_may, const ActorEngine::Body& a_body);
		void Compare(RE::Actor* a_actor, std::uint32_t a_player, bool a_may);
		void PlayActions(RE::Actor* a_actor, std::uint32_t a_player, const std::vector<NpcRules::Event>& a_events);

		// ---- RemotePlayersMagic.cpp's: what a stand-in deals and takes (any thread) ----
		using HealthDamageFn = void (*)(RE::Actor*, RE::Actor*, float);
		constexpr std::size_t HEALTH_DAMAGE_INDEX = 0x104;  // Actor::HandleHealthDamage
		extern std::atomic<bool> characterMagicHooked;
		extern std::atomic<bool> playerMagicHooked;
		extern HealthDamageFn originalCharacterHealthDamage;
		extern HealthDamageFn originalPlayerHealthDamage;
		extern std::uint64_t ourHitsElsewhere;
		extern RE::FormID lastHitElsewhere;

		void HookCharacterMagic(RE::Actor* a_standIn);
		void HookPlayerMagic();
		void CharacterHealthDamage(RE::Actor* a_this, RE::Actor* a_attacker, float a_damage);
		void PlayerHealthDamage(RE::Actor* a_this, RE::Actor* a_attacker, float a_damage);

		// ---- RemotePlayersLeaving.cpp's: the ways out (main thread) ----
		extern std::vector<Grave> graveyard;
		extern Retire::Lost lost;
		extern std::uint64_t lostBack;
		extern ThroughSave::Book throughSave;
		extern std::uint64_t keptThroughSaves;
		extern std::uint64_t keptLastSave;
		extern std::uint64_t notKeptForSave;
		extern std::uint64_t flagsTakenOff;
		extern std::uint64_t keptInRide;
		extern ThroughSave::DetachedWatch detached;
		extern std::uint64_t detachedKept;
		extern std::uint64_t detachedBack;
		extern std::uint64_t detachedGone;
		extern std::uint64_t presetsPutBack;
		extern std::uint64_t presetsNamed;
		extern std::uint64_t putBackLoading;
		extern std::uint64_t heldForCell;

		void NoteBare();
		void SendOut(RE::Actor* a_actor, Clock::time_point a_placedAt, bool a_bare = false);
		bool FadingIn(RE::Actor* a_actor);
		std::string Seen(RE::Actor* a_actor);
		void StandsNoMore(Remote& a_remote);
		void TakeAway(std::uint32_t a_id, Remote& a_remote, std::string_view a_why, bool a_replaced = false);
		std::vector<RE::Actor*> PresetActors();

		// ---- RemotePlayersLooks.cpp's: faces, clothes and what is held (main thread; the drawn ones any, under drawnLock) ----
		extern std::atomic<int> heldOff;
		extern std::mutex drawnLock;
		extern StandInRules::DrawnOut drawnIds;
		extern std::uint64_t facesGivenUp;
		extern std::uint64_t oursGivenUp;
		extern std::optional<Clock::time_point> repairOursAt;
		extern bool oursRepaired;

		std::optional<StandInRules::Weapon> WeaponOf(RE::Actor* a_actor);
		std::optional<EquipLoad> EquipLoadOf(RE::Actor* a_actor);
		void NoteDrawn(RE::Actor* a_actor, bool a_drawn);
		std::uint32_t WantedFace(const Remote& a_remote, const RE::TESNPC* a_preset);
		RE::TESNPC* BaseWithFace(std::uint32_t a_id, Remote& a_remote, RE::TESNPC* preset);
		void TintStep(std::uint32_t a_id, Remote& a_remote, RE::Actor* a_actor, Clock::time_point a_now);
		void ModLooksStep(std::uint32_t a_id, Remote& a_remote, RE::Actor* a_actor, Clock::time_point a_now);
		void RepairOursIfGone(Clock::time_point a_now);
		void Dress(std::uint32_t a_id, Remote& a_remote, RE::Actor* a_actor);
		void Check(std::uint32_t a_id, Remote& a_remote, RE::Actor* a_actor, Clock::time_point a_now);
		void FixDraw(std::uint32_t a_id, Remote& a_remote, RE::Actor* a_actor, const Protocol::PlayerState& a_state, Clock::time_point a_now);

		// ---- RemotePlayersFigures.cpp's: the opening's figures (main thread; the hooks any) ----
		using HavokFn = void (*)(RE::Actor*);
		constexpr std::size_t HAVOK_INDEX = 0x66;
		using WordFn = bool (*)(void*, RE::Actor*, const RE::BSFixedString&);
		constexpr std::size_t WORD_INDEX = 1;
		using PrepareFn = void (*)(RE::Actor*, RE::BSAnimationUpdateData&);
		constexpr std::size_t PREPARE_INDEX = 0x79;
		extern std::unordered_map<RE::Actor*, RE::FormID> ghosts;
		extern std::set<RE::FormID> ghostsOut;
		extern std::unordered_map<std::uint32_t, Remote> figures;
		extern std::unordered_map<RE::Actor*, std::uint32_t> walkers;
		extern PeaceRules::IdSet<PeaceRules::MAX_WATCHED> ghostIds;
		extern HavokFn originalHavok;
		extern bool havokHooked;
		extern WordFn originalHitFrame;
		extern WordFn originalAnticipate;
		extern WordFn originalArrow;
		extern bool blowsHooked;
		extern PrepareFn originalPrepare;
		extern bool prepareHooked;

		bool HitFrameHook(void* a_this, RE::Actor* a_actor, const RE::BSFixedString& a_word);
		bool AnticipateHook(void* a_this, RE::Actor* a_actor, const RE::BSFixedString& a_word);
		bool ArrowHook(void* a_this, RE::Actor* a_actor, const RE::BSFixedString& a_word);
		void HavokHook(RE::Actor* a_this);
		void PrepareHook(RE::Actor* a_this, RE::BSAnimationUpdateData& a_data);
		bool WalkFigure(RE::Actor* a_this, float a_delta);

		// ---- RemotePlayersDev.cpp's: what the developer channel is told (heardLock: any thread) ----
		extern Clock::time_point strideUntil;
		extern std::mutex heardLock;
		extern std::unordered_map<RE::FormID, std::deque<std::string>> heardBy;

		void NoteHeard(RE::FormID a_id, std::string_view a_event, std::string_view a_how);
		std::string Heard(RE::FormID a_id);

		template <class Fn>
		bool HookSlot(std::uintptr_t a_vtable, std::size_t a_index, Fn a_hook, Fn& a_original, std::string_view a_what)
		{
			return VtableHook::Slot(a_vtable, a_index, a_hook, a_original, "Players", a_what);
		}

		// A placed stand-in's face: placed again (no sooner than FACE_REMAKE_COOL after the last time) when the face it
		// should show is not the one it was placed for (a face came, changed, or was given up), and its head watched while
		// it stands on a copy (FaceRules::Watch): built again once, then its friend's face given up for the session when
		// it shows none, or when our own player's head went while it stood there. True: taken away (placed again soon), by a_goes,
		// which is told why.
		template <class Goes>
		bool FaceStep(std::uint32_t a_id, Remote& a_remote, RE::Actor* a_actor, Clock::time_point a_now, const Goes& a_goes)
		{
			if (WantedFace(a_remote, a_remote.base) != a_remote.faceTried) {
				if (a_now < a_remote.faceRemakeAfter) {
					return false;
				}
				a_remote.faceRemakeAfter = a_now + FACE_REMAKE_COOL;
				++a_remote.faceRemakes;
				a_goes("their face changed");
				return true;
			}
			if (IsBeast(a_remote)) {
				return false;  // no head to watch or to give a tint
			}
			TintStep(a_id, a_remote, a_actor, a_now);
			if (!a_remote.copy) {
				return false;
			}
			using Step = FaceRules::Watch::Step;
			const auto                    ourHead = Face::OurHead();
			const FaceRules::Watch::Facts facts{
				.loaded = a_actor->Is3DLoaded(),
				.head = Face::HasHead(a_actor),
				.oursLoaded = ourHead.loaded,
				.oursHead = ourHead.head,
				.oursJudged = ourHead.judged,
			};
			const auto step = a_remote.watch.Next(facts, a_now);
			switch (step) {
			case Step::kNone:
				return false;
			case Step::kBuilt:
				logs::info("Face: player {}'s stand-in {:08X} has its head (copy {:08X} of preset {:08X})", a_id, a_remote.standInId, a_remote.copy->GetFormID(),
					a_remote.base ? a_remote.base->GetFormID() : 0);
				return false;
			case Step::kRebuild:
				logs::warn("Face: player {}'s stand-in {:08X} shows no head {} s after its 3D loaded; its 3D is built again", a_id, a_remote.standInId,
					std::chrono::duration_cast<std::chrono::seconds>(FaceRules::Watch::NO_HEAD_FOR).count());
				Face::Rebuild(a_actor);
				return false;
			case Step::kGiveUp:
			case Step::kGiveUpOurs:
				break;
			}
			const bool ours = step == Step::kGiveUpOurs;
			a_remote.faceGivenUp = true;
			if (ours) {
				++oursGivenUp;
				repairOursAt = a_now + REPAIR_OURS_AFTER;
				logs::warn("Face: our own player's head went while player {}'s stand-in {:08X} stood on a copy of its preset; their face is given up here for the session",
					a_id, a_remote.standInId);
			} else {
				++facesGivenUp;
				logs::warn("Face: player {}'s stand-in {:08X} still shows no head after its 3D was built again; their face is given up here for the session (the preset's)",
					a_id, a_remote.standInId);
			}
			a_goes("its face showed no head");
			return true;
		}

		// A stand-in's blows and casts as the game reports them (dev `actions`: blows=, casts=): what the rig compares with
		// what its friend did.
		struct DeedSink final : RE::BSTEventSink<RE::TESHitEvent>, RE::BSTEventSink<RE::TESSpellCastEvent>
		{
			RE::BSEventNotifyControl ProcessEvent(const RE::TESHitEvent* a_event, RE::BSTEventSource<RE::TESHitEvent>*) override
			{
				if (a_event && Watching()) {
					std::scoped_lock l{ lock };
					if (const auto remote = RemoteOf(a_event->cause.get())) {
						++remote->blows;
					}
					// A hit that landed on a stand-in (anyone's: none should, PeaceRules.h), for `peace`.
					const auto target = a_event->target.get();
					const auto cause = a_event->cause.get();
					if (const auto remote = RemoteOf(target)) {
						// One source per hit (PlayerHitRules): what lands on a friend is decided in their own game, from its copy of the
						// dealer; here it is refused (its effects at AddTarget, its health given back), counted.
						PlayerHits::CountStandInHit();
						if (++remote->hitsOn == 1) {
							logs::info("Players: stand-in {:08X} was hit here by {:08X}: refused here, its friend's game decides what lands on them (the first; counted in `peace` and `playerhits`)", remote->standInId,
								cause ? cause->GetFormID() : 0u);
						}
					} else if (target && cause && target != cause && target->IsActor() && cause == RE::PlayerCharacter::GetSingleton() &&
							   !watchedIds.Contains(target->GetFormID())) {
						++ourHitsElsewhere;  // someone else: a bystander behind a stand-in, say (the rig's)
						lastHitElsewhere = target->GetFormID();
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}

			RE::BSEventNotifyControl ProcessEvent(const RE::TESSpellCastEvent* a_event, RE::BSTEventSource<RE::TESSpellCastEvent>*) override
			{
				if (a_event && Watching()) {
					std::scoped_lock l{ lock };
					if (const auto remote = RemoteOf(a_event->object.get())) {
						++remote->casts;
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		extern DeedSink deedSink;
	}

	// RemotePlayersLooks.cpp's: a part of what looks mods add, of a stand-in's friend or of a figure's (main thread).
	void KeepModLook(Remote& remote, const Protocol::ModLookPart& a_part);
}
