#include "game/RemotePlayers.h"

#include "ActionLog.h"
#include "DevLine.h"
#include "FormIds.h"
#include "Numbers.h"
#include "game/ActorEngine.h"
#include "game/Allies.h"
#include "game/CellLists.h"
#include "game/Damage.h"
#include "game/EffectRules.h"
#include "game/Effects.h"
#include "game/EntryHook.h"
#include "game/Face.h"
#include "game/FaceHook.h"
#include "game/FaceRules.h"
#include "game/HeadShape.h"
#include "game/Furniture.h"
#include "game/Gait.h"
#include "game/EngineDelete.h"
#include "game/GaitDrive.h"
#include "game/GameThread.h"
#include "game/GhostRules.h"
#include "game/Duels.h"
#include "game/Gear.h"
#include "game/HeelRules.h"
#include "game/LocalPlayer.h"
#include "game/LootSync.h"
#include "game/MoveActions.h"
#include "game/NpcSync.h"
#include "game/Pairs.h"
#include "game/Knocks.h"
#include "game/OutOfSight.h"
#include "game/Party.h"
#include "game/RaceMenu.h"
#include "game/PlayerHits.h"
#include "game/PeaceRules.h"
#include "game/Reactions.h"
#include "game/Retire.h"
#include "game/CellKeep.h"
#include "game/Changes.h"
#include "game/SpaceRules.h"
#include "game/Riding.h"
#include "game/SpellRules.h"
#include "game/StandInPeace.h"
#include "game/StandInRules.h"
#include "game/StateBuffer.h"
#include "game/ThroughSave.h"
#include "game/VtableHook.h"
#include "game/Water.h"
#include "game/WornShapes.h"

#include <array>
#include <cmath>
#include <deque>
#include <numbers>
#include <unordered_set>
#include <Windows.h>

// wingdi.h makes a macro of the name of BGSDefaultObjectManager's own function.
#undef GetObject

#include <tuple>

namespace RemotePlayers
{
	namespace
	{
		using Clock = std::chrono::steady_clock;

		// After a stand-in is taken away for a save, the next is placed no sooner than this. One replaced by another (its
		// friend's body or face changed) is followed at once, and stands until then (Retire::Stands).
		constexpr auto RESPAWN_AFTER = 250ms;
		// A friend whose race this game lacks (a race mod only they have: their looks name race 0, FormTranslate.h) is
		// shown as a Nord, which every game has (Skyrim.esm's NordRace).
		constexpr RE::FormID NORD_RACE = 0x00013746;
		// What a stand-in holds is read back this often (Gear::Check), and dressed again when it is not what its friend
		// holds, no sooner than REDRESS_COOL after the last time (a hand the game will not fill is not asked every second).
		constexpr auto CHECK_EVERY = 1s;
		constexpr auto REDRESS_COOL = 5s;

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

		// The game's weapon states, as StandInRules reads them.
		static_assert(std::to_underlying(RE::WEAPON_STATE::kSheathed) == std::to_underlying(StandInRules::Weapon::kSheathed) &&
						  std::to_underlying(RE::WEAPON_STATE::kWantToDraw) == std::to_underlying(StandInRules::Weapon::kWantToDraw) &&
						  std::to_underlying(RE::WEAPON_STATE::kDrawing) == std::to_underlying(StandInRules::Weapon::kDrawing) &&
						  std::to_underlying(RE::WEAPON_STATE::kDrawn) == std::to_underlying(StandInRules::Weapon::kDrawn) &&
						  std::to_underlying(RE::WEAPON_STATE::kWantToSheathe) == std::to_underlying(StandInRules::Weapon::kWantToSheathe) &&
						  std::to_underlying(RE::WEAPON_STATE::kSheathing) == std::to_underlying(StandInRules::Weapon::kSheathing),
			"StandInRules::Weapon follows RE::WEAPON_STATE");

		std::optional<StandInRules::Weapon> WeaponOf(RE::Actor* a_actor)
		{
			const auto state = a_actor ? a_actor->AsActorState() : nullptr;
			return state ? std::optional{ static_cast<StandInRules::Weapon>(std::to_underlying(state->GetWeaponState())) } : std::nullopt;
		}

		// The last events each stand-in's graph got, whoever sent them (TraceEvent), for the log's "glided" line. A lock of its
		// own, that nothing else is taken under: events come on any thread, some from code that holds other locks.
		constexpr std::size_t                                   MOST_HEARD = 6;
		std::mutex                                              heardLock;
		std::unordered_map<RE::FormID, std::deque<std::string>> heardBy;

		void NoteHeard(RE::FormID a_id, std::string_view a_event, std::string_view a_how)
		{
			auto             line = std::format("{:%T}:{}{}", std::chrono::floor<std::chrono::milliseconds>(std::chrono::system_clock::now()), a_event, a_how);
			std::scoped_lock l{ heardLock };
			auto&            heard = heardBy[a_id];
			heard.push_back(std::move(line));
			if (heard.size() > MOST_HEARD) {
				heard.pop_front();
			}
		}

		std::string Heard(RE::FormID a_id)
		{
			std::scoped_lock l{ heardLock };
			std::string      out;
			if (const auto it = heardBy.find(a_id); it != heardBy.end()) {
				for (const auto& event : it->second) {
					out += ' ' + event;
				}
			}
			return out;
		}

		// What asked a graph event or a weapon state change, for the rig's log: own calls (this plugin's) are marked.
		thread_local int ownCalls = 0;
		struct Own
		{
			Own() { ++ownCalls; }
			~Own() { --ownCalls; }
		};
		std::atomic<int> traceLines{ 0 };
		std::atomic<int>                heldOff{ 0 };
		std::mutex                      drawnLock;
		StandInRules::DrawnOut          drawnIds;  // stand-ins whose friend has the weapon, spells or fists out (HoldsOffSheathe)
		constexpr int    TRACE_MAX = 400;

		// The middle-high process's hand model loads: pending (+0x1F8 right, +0x1FA left; 0xFFFF none) and last loaded
		// (+0x304, +0x306), Skyrim SE 1.7.104 (StandInRules::EquipNudge). None without middle-high data.
		struct EquipLoad
		{
			std::uint16_t right = 0xFFFF, left = 0xFFFF, loadedRight = 0xFFFF, loadedLeft = 0xFFFF;
			[[nodiscard]] bool Pending() const { return left != 0xFFFF || right != 0xFFFF; }
			[[nodiscard]] std::string Line() const { return std::format("{:04X}/{:04X} loaded={:04X}/{:04X}", right, left, loadedRight, loadedLeft); }
		};

		std::optional<EquipLoad> EquipLoadOf(RE::Actor* a_actor)
		{
			const auto process = a_actor ? a_actor->GetActorRuntimeData().currentProcess : nullptr;
			const auto data = process ? process->middleHigh : nullptr;
			if (!data) {
				return std::nullopt;
			}
			return EquipLoad{ data->unk1F8, data->unk1FA, data->unk304, data->unk306 };
		}

		// The largest heel offset among the models in a 3D: a model's float extra data HH_OFFSET, the one RaceMenu lifts its
		// wearer's "NPC" node by (HeelRules.h). A 3D is walked whole, capped only against one gone wrong.
		void FindHeel(RE::NiAVObject* a_node, float& a_max, std::size_t& a_seen, int a_depth)
		{
			if (!a_node || a_depth > 96 || ++a_seen > 8192) {
				return;
			}
			static const RE::BSFixedString key{ "HH_OFFSET" };
			if (const auto data = a_node->GetExtraData<RE::NiFloatExtraData>(key); data && std::isfinite(data->value)) {
				a_max = (std::max)(a_max, data->value);
			}
			if (const auto node = a_node->AsNode()) {
				for (const auto& child : node->GetChildren()) {
					FindHeel(child.get(), a_max, a_seen, a_depth + 1);
				}
			}
		}

		// What a stand-in shows of its heels (HeelRules::Read): none, noRaceMenu, lifted or flat, then the offset worn and
		// its "NPC" node's height (main thread).
		std::string HeelsOf(RE::Actor* a_actor)
		{
			const auto root = a_actor ? a_actor->Get3D(false) : nullptr;
			if (!root) {
				return "none";
			}
			float       offset = 0.0f;
			std::size_t seen = 0;
			FindHeel(root, offset, seen, 0);
			static const RE::BSFixedString npcName{ "NPC" };
			const auto npc = root->GetObjectByName(npcName);
			const float z = npc ? npc->local.translate.z : 0.0f;
			const bool  raceMenu = GetModuleHandleW(L"skee64.dll") != nullptr;
			return std::format("{}:{:.2f}/{:.2f}", HeelRules::Name(HeelRules::Read(raceMenu, offset, z)), offset, z);
		}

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

		// The figures of friends in our opening (PlaceGhost), under lock, and the ids of those on their way out.
		std::unordered_map<RE::Actor*, RE::FormID> ghosts;
		std::set<RE::FormID>                       ghostsOut;
		// What is known of a friend whose figure walks in our opening, by player: the same as of a stand-in's, in a book of its own,
		// so that nothing said of an opening is ever a stand-in's in the shared world. Under lock what is under it in players.
		std::unordered_map<std::uint32_t, Remote>       figures;
		std::unordered_map<RE::Actor*, std::uint32_t> walkers;  // the figures on their feet, under lock: not those of the cart
		PeaceRules::IdSet<PeaceRules::MAX_WATCHED> ghostIds;  // both, for the hook below on any thread

		// An actor gets its character controller, and its body goes into the physics world, in its InitHavok alone, which the engine
		// reaches by the vtable's slot 66 only (+677000, which calls +66FF80; SE +5D3D20 itself): as its 3D is there (+69A240), as it is placed or changes cell, and again from each
		// update that finds it without (+67BF60). Turned away there, a figure has neither, whenever its 3D is made anew. The engine
		// runs actors without them itself, those outside the range of its physics (+67BF60): their update and movement look for a
		// controller before they use one (+67C380, +689370, +676F60).
		using HavokFn = void (*)(RE::Actor*);
		constexpr std::size_t      HAVOK_INDEX = 0x66;
		HavokFn                    originalHavok = nullptr;
		bool                       havokHooked = false;
		std::atomic<std::uint64_t> havokRefused{ 0 };
		// A figure's blow ends before it is one. The engine strikes at three words of an attack's animation, each with a handler of
		// its own (vtable slot 1): the hit frame (+7CCCC0, which strikes by +6CBEE0: who is hit, the stamina, and the noise that
		// others hear, +69FE50), the word before it that has others raise their guard (+7CCD50), and an arrow let go (+7CDD40).
		// None of the three runs for a figure; only the attack's own step is taken, as the hit frame's handler ends with.
		using WordFn = bool (*)(void*, RE::Actor*, const RE::BSFixedString&);
		constexpr std::size_t      WORD_INDEX = 1;
		WordFn                     originalHitFrame = nullptr;
		WordFn                     originalAnticipate = nullptr;
		WordFn                     originalArrow = nullptr;
		bool                       blowsHooked = false;
		std::atomic<std::uint64_t> blowsRefused{ 0 };
		bool                       RefusesBlow(RE::Actor* a_actor)
		{
			if (!a_actor || !ghostIds.Contains(a_actor->GetFormID())) {
				return false;
			}
			blowsRefused.fetch_add(1, std::memory_order_relaxed);
			return true;
		}
		bool HitFrameHook(void* a_this, RE::Actor* a_actor, const RE::BSFixedString& a_word)
		{
			if (!RefusesBlow(a_actor)) {
				return originalHitFrame(a_this, a_actor, a_word);
			}
			if (const auto state = a_actor->AsActorState(); state && state->GetAttackState() == RE::ATTACK_STATE_ENUM::kSwing) {
				state->actorState1.meleeAttackState = RE::ATTACK_STATE_ENUM::kHit;  // engine-direct: as the handler this stands in for does itself, +7CCCC0
			}
			return true;
		}
		bool AnticipateHook(void* a_this, RE::Actor* a_actor, const RE::BSFixedString& a_word)
		{
			return RefusesBlow(a_actor) || originalAnticipate(a_this, a_actor, a_word);
		}
		bool ArrowHook(void* a_this, RE::Actor* a_actor, const RE::BSFixedString& a_word)
		{
			return RefusesBlow(a_actor) || originalArrow(a_this, a_actor, a_word);
		}

		// The preset one is being placed from, while its id is not known yet: its 3D may be set up on another thread before the call
		// that places it returns. Only stand-ins are made from presets, and in our opening there are none.
		std::atomic<const RE::TESBoundObject*> placingGhost{ nullptr };
		void                       HavokHook(RE::Actor* a_this)
		{
			const auto placing = placingGhost.load(std::memory_order_acquire);
			if (ghostIds.Contains(a_this->GetFormID()) || (placing && a_this->GetObjectReference() == placing)) {
				havokRefused.fetch_add(1, std::memory_order_relaxed);
				return;
			}
			originalHavok(a_this);
		}

		// Whether an actor's bones are posed this frame is said as its graph's update is prepared (+6B6300, SE +60F3A0, the vtable's
		// slot 79): not for one whose 3D was not seen in the last frames. A figure is hidden until it sits, and where it sits is
		// read from its bones: they are posed seen or not.
		using PrepareFn = void (*)(RE::Actor*, RE::BSAnimationUpdateData&);
		constexpr std::size_t PREPARE_INDEX = 0x79;
		PrepareFn             originalPrepare = nullptr;
		bool                  prepareHooked = false;
		void                  PrepareHook(RE::Actor* a_this, RE::BSAnimationUpdateData& a_data)
		{
			originalPrepare(a_this, a_data);
			if (ghostIds.Contains(a_this->GetFormID())) {
				a_data.unk2C = true;
			}
		}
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
		std::vector<Grave> graveyard;
		// The bodies the game took back with their cell, which it makes again when the cell loads (main thread).
		Retire::Lost  lost;
		std::uint64_t lostBack = 0;  // of them, those that came back and were sent out
		PeaceRules::IdSet<Retire::Lost::MOST> bareIds;  // of them, those to be made again without scripts: the hook on any thread asks

		void NoteBare()
		{
			std::vector<std::uint32_t> ids;
			for (const auto& body : lost.All()) {
				if (body.bare) {
					ids.push_back(body.id);
				}
			}
			bareIds.Assign(ids);
		}

		void Remember(RE::FormID a_id, RE::FormID a_base = 0, bool a_bare = false)
		{
			if (const auto dropped = lost.Add(a_id, a_base, a_bare)) {
				logs::warn("Players: more than {} bodies put by with their cells: {:08X} (made of {:08X}) is forgotten, and would be taken for this game's own if it came back",
					Retire::Lost::MOST, dropped->id, dropped->base);
			}
			NoteBare();
		}

		// Actors this game placed (stand-ins, and copies of other games' spawns) taken out of the world for the save being
		// written, for the co-save: each one's form id and its base's; and those the co-save of a loaded save named,
		// removed once the load is done if the id still names an actor of that base.
		struct Taken
		{
			RE::FormID id = 0;
			RE::FormID base = 0;  // 0: a record of version 1, which named stand-ins only (any preset base)
		};
		std::vector<Taken>      takenForSave;
		std::vector<Taken>      namedByLoad;

		// What stays in the world through the save under way, with the engine's temporary flag until the next frame
		// (ThroughSave.h), and its counts: stand-ins kept so (all saves, and the last), those taken out all the same
		// (seated, riding, out of a cell, the book full), and flags taken off after.
		ThroughSave::Book throughSave;
		std::uint64_t     keptThroughSaves = 0;
		std::uint64_t     keptLastSave = 0;
		std::uint64_t     notKeptForSave = 0;
		std::uint64_t     flagsTakenOff = 0;
		std::uint64_t     keptInRide = 0;  // graves still in a ride at a save, kept out of it all the same (Tend)
		// Stand-ins in a cell that is not attached, their change record dropped each frame while it is (no temporary bit:
		// ThroughSave::KeptOutWhileDetached), by id only, and their counts: new to a detached cell, attached again, gone.
		ThroughSave::DetachedWatch detached;
		std::uint64_t              detachedKept = 0;
		std::uint64_t     detachedBack = 0;
		std::uint64_t     detachedGone = 0;

		// BGSSaveLoadGame::RemoveChanges(form id) (+617030, id 35584): the form's entry goes from both change maps, so the
		// save's write (+618260) has nothing of it to write.
		void RemoveChanges(RE::FormID a_id)
		{
			const auto changes = RE::BGSSaveLoadGame::GetSingleton();
			if (!changes || a_id == 0) {
				return;
			}
			using func_t = void(RE::BGSSaveLoadGame*, RE::FormID);
			static REL::Relocation<func_t> func{ REL::RelocationID(34661, 35584) };  // +617030; SE +57BAD0
			func(changes, a_id);
		}

		// A form of ours (a stand-in, the copy of its preset it stands on) kept out of the save under way while it stays in
		// the world: the temporary bit first (from here on the engine adds no record for it, +616CE0), then the record it
		// has goes. False when it is not kept so (the book full, or the bit is the engine's own). A reference is listed with
		// its handle, and found again only through it (TakeFlagsOff).
		bool KeepOutOfSave(RE::TESForm* a_form)
		{
			if (!a_form) {
				return false;
			}
			if (throughSave.Has(a_form)) {
				return true;
			}
			const auto ref = a_form->AsReference();
			const auto flags = throughSave.Keep(a_form->GetFormID(), a_form, a_form->formFlags, ref ? ref->GetHandle().native_handle() : 0);
			if (!flags) {
				return false;
			}
			a_form->formFlags = *flags;
			RemoveChanges(a_form->GetFormID());
			return true;
		}

		// The temporary bit off every form kept through the last save that is still the same form. Once the save is written:
		// at the next frame, the next save's start, a load. A reference is found through its handle, never its id: one the
		// engine deleted meanwhile, with the bit, stays in the forms' map under its id, freed (ThroughSave.h,
		// KeptOutWhileDetached: +64DAB0, +1E5D60, +1E6BD0). The handle is freed before the reference is (+64DAB0), and
		// the NiPointer it gives holds the reference until its flags are written.
		void TakeFlagsOff()
		{
			if (throughSave.Empty()) {
				return;
			}
			const auto                                    kept = throughSave.Size();
			std::vector<RE::NiPointer<RE::TESObjectREFR>> held;
			held.reserve(kept);
			const auto back = throughSave.TakeBack([&](const ThroughSave::Book::Entry& a_entry) -> const void* {
				if (a_entry.handle == 0) {
					return RE::TESForm::LookupByID(a_entry.id);  // a base form of ours (a preset's copy): no unload frees it
				}
				auto ref = RE::TESObjectREFR::LookupByHandle(a_entry.handle);
				if (!ref || ref.get() != a_entry.form || ref->GetFormID() != a_entry.id) {
					if (!ref && RE::TESForm::LookupByID(a_entry.id) == a_entry.form) {
						// Deleted with the bit: its id still names its address in the forms' map (compared, never read).
						logs::warn("Save: {:08X}, kept through the save, was deleted before the bit came off: its id is left in the forms' map", a_entry.id);
					}
					return nullptr;
				}
				held.push_back(ref);
				return ref.get();
			});
			for (const auto& entry : back) {
				// The same form as it was kept (TakeBack compared it; a reference held above): only its flags are written.
				auto* const form = static_cast<RE::TESForm*>(const_cast<void*>(entry.form));
				form->formFlags = ThroughSave::Without(form->formFlags);
			}
			flagsTakenOff += back.size();
			if (back.size() != kept) {
				logs::warn("Save: {} of the {} form(s) kept through the save are no longer there after it", kept - back.size(), kept);
			}
		}

		// Of an actor reached through its handle this frame (held by the NiPointer the handle gave): a deleted reference's
		// parent cell is not read.
		ThroughSave::InCell InCellOf(RE::Actor* a_actor)
		{
			const bool there = a_actor && !a_actor->IsDeleted();
			const auto cell = there ? a_actor->GetParentCell() : nullptr;
			return { .there = there, .cell = cell != nullptr, .attached = cell && cell->IsAttached() };
		}

		// Each frame (after TakeFlagsOff): the change record of each of our stand-ins in a cell that is not attached is
		// dropped, so the cell's unload keeps nothing of it (ThroughSave::KeptOutWhileDetached, finding F2 of the TLA+
		// specs). No temporary bit, no pointer kept from one frame to the next: each actor is reached through its handle
		// (ThroughSave.h tells of the crash the bit and an id lookup made). a_all: a load; the watch is let go of.
		void KeepDetachedOut(bool a_all)
		{
			if (a_all) {
				detached.Clear();
				return;
			}
			std::vector<std::uint32_t> inDetached;
			std::vector<std::uint32_t> there;
			const auto look = [&](RE::Actor* a_actor) {
				const auto where = InCellOf(a_actor);
				if (!where.there) {
					return;
				}
				const auto formId = a_actor->GetFormID();
				there.push_back(formId);
				if (!ThroughSave::KeptOutWhileDetached(where) || throughSave.Has(a_actor)) {
					return;
				}
				RemoveChanges(formId);
				if (!detached.Has(formId) && std::ranges::find(inDetached, formId) == inDetached.end()) {
					++detachedKept;
					logs::info("Players: stand-in {:08X} is in a detached cell {:08X}: its change record is dropped each frame until it is attached again ({} so far)",
						formId, a_actor->GetParentCell()->GetFormID(), detachedKept);
				}
				inDetached.push_back(formId);
			};
			for (auto& [id, remote] : players) {
				if (remote.standInId == 0) {
					continue;
				}
				if (const auto actor = remote.standIn.get(); actor && actor->GetFormID() == remote.standInId) {
					look(actor.get());
				}
			}
			for (const auto& grave : graveyard) {
				if (const auto actor = grave.actor.get(); actor && actor->GetFormID() == grave.id && !grave.deleted) {
					look(actor.get());
				}
			}
			const auto frame = detached.Look(inDetached, there);
			detachedBack += frame.back;
			detachedGone += frame.gone;
			if (frame.gone != 0) {
				logs::info("Players: {} stand-in(s) last seen in a detached cell are no longer there ({} so far)", frame.gone, detachedGone);
			}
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

		// Faces (Face.h): stand-ins whose friend's face was given up for no head or for ours gone, the stand-ins given
		// their preset back as their base on the way out (so no save ever holds one standing on a copy), and our own
		// head asked back once, a while after a stand-in seemed to take it.
		std::uint64_t                    facesGivenUp = 0;
		std::uint64_t                    oursGivenUp = 0;
		std::uint64_t                    presetsPutBack = 0;
		std::uint64_t                    presetsNamed = 0;   // stand-ins on a copy sent out, their preset named for the co-save
		std::uint64_t                    putBackLoading = 0;  // ... given their preset back before a save while their 3D was still loading
		std::uint64_t                    heldForCell = 0;     // ... left as they were for a while: their cell detached, or a load (Retire::MayTouch)
		std::optional<Clock::time_point> repairOursAt;
		bool                             oursRepaired = false;
		constexpr auto                   REPAIR_OURS_AFTER = 2s;
		// A friend's changed face makes a new stand-in no sooner than this after the last (a face editor's last steps).
		constexpr auto FACE_REMAKE_COOL = 2s;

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

		template <class Fn>
		bool HookSlot(std::uintptr_t a_vtable, std::size_t a_index, Fn a_hook, Fn& a_original, std::string_view a_what)
		{
			return VtableHook::Slot(a_vtable, a_index, a_hook, a_original, "Players", a_what);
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

		// ---- a stand-in deals nothing here (StandInRules::MagicKept; docs/DESIGN.md, "Players") ----
		// Its friend's game deals every blow, shot and spell of theirs; one dealt here too would land twice. Its weapons do
		// no damage (kAttackDamageMult 0, Neutralise), and the effects of its spells, enchantments, poisons and shouts are
		// refused as they are put on an actor: MagicTarget::AddTarget (slot 1 of an actor's magic target vtable), hooked
		// for Character (read from a stand-in, a Character, when the first is placed) and for our player (read from the
		// player). Any health its blows still take (an arrow, say) is given back and counted (HandleHealthDamage).
		using AddTargetFn = bool (*)(RE::MagicTarget*, RE::MagicTarget::AddTargetData&);
		constexpr std::size_t ADD_TARGET_INDEX = 1;
		std::atomic<std::uint64_t> alliesSpared{ 0 };     // effects of a friend on a friend's companion, or of theirs on ours, refused
		std::atomic<std::uint64_t> allyBlowsSpared{ 0 };  // ... and blows, given back
		std::atomic<std::uint64_t> friendsHelped{ 0 };    // friends' spells that helped our player
		std::atomic<std::uint64_t> friendsHurt{ 0 };      // friends' spells and blows that hurt our player, friendly fire on
		AddTargetFn           originalCharacterAddTarget = nullptr;
		AddTargetFn           originalPlayerAddTarget = nullptr;
		bool                  characterMagicTried = false;
		std::atomic<bool>     characterMagicHooked{ false };
		std::atomic<bool>     playerMagicHooked{ false };

		// Whether an effect takes hold on a_target by its own conditions, which the engine asks after this (+5D1DA0, by +5D1C10). A
		// cloak's is tried on everybody near its bearer each second (+5C41B0), and its harm asks whether that one is an enemy
		// (IsHostileToActor): a friend's flame atronach strikes nobody by walking past. Asked on the engine's own thread for it.
		bool EffectHolds(const RE::Effect& a_effect, RE::Actor* a_target, RE::Actor* a_caster)
		{
			const auto holds = [&](const RE::TESCondition& a_conditions) { return !a_conditions.head || a_conditions.IsTrue(a_target, a_caster); };
			return (!a_effect.baseEffect || holds(a_effect.baseEffect->conditions)) && holds(a_effect.conditions);
		}

		// Whether an effect may take hold on a_this (PeaceRules::JudgeMagic): a stand-in's on anyone else is refused (its
		// friend's game deals it), and so is anyone's on a stand-in (a spell, a shout, a trap's, a hazard's, our player's
		// heal: its friend is not here; what is meant for them goes to their game, PlayerHits); a stand-in's own on itself, of
		// a kind MagicKept keeps, holds. Counted on its stand-in. On whatever thread the game adds effects; the lock is
		// taken only when one of the two is a stand-in or on its way out (watchedIds, read with no lock).
		bool LetMagic(RE::MagicTarget* a_this, const RE::MagicTarget::AddTargetData& a_data)
		{
			if (!a_this || Effects::Applying() || PlayerHits::Applying()) {
				return true;  // (Applying: a friend's effect on an NPC we run, or their Slow Time, put on by Effects with their stand-in as caster; or
				              // an NPC's hit on our player that its runner's game sent, put on by PlayerHits)
			}
			if (!Watching()) {
				return true;
			}
			// The caster when it is an actor (a trap or a hazard casts too: never a stand-in).
			const auto casterRef = a_data.caster;
			const auto caster = casterRef && casterRef->IsActor() ? static_cast<RE::Actor*>(casterRef) : nullptr;
			const auto targetRef = a_this->MagicTargetIsActor() ? a_this->GetTargetStatsObject() : nullptr;
			const auto target = targetRef && targetRef->IsActor() ? static_cast<RE::Actor*>(targetRef) : nullptr;
			const bool onItself = caster && caster->AsMagicTarget() == a_this;
			const bool casterWatched = caster && watchedIds.Contains(caster->GetFormID());
			const bool targetWatched = !onItself && target && watchedIds.Contains(target->GetFormID());
			const auto base = a_data.effect ? a_data.effect->baseEffect : nullptr;
			const auto archetype = base ? static_cast<std::int32_t>(std::to_underlying(base->GetArchetype())) : StandInRules::kArchNone;
			// A copy of an NPC another game runs makes or moves nothing here (SpellRules::JudgeCopyMagic): its runner's
			// game makes the real summon, the real raised corpse. Asked only of the archetypes that would (NpcSync's
			// lookup of its copies takes no lock: an id set).
			if (caster && !casterWatched && SpellRules::Judged(archetype) && NpcSync::RefusesCopyMagic(caster, archetype)) {
				return false;
			}
			if (target && Changes::Unseen(target->GetFormID())) {
				return false;  // it is something else in its runner's game: nobody is there
			}
			const bool harmful = base && base->data.flags.any(RE::EffectSetting::EffectSettingData::Flag::kHostile, RE::EffectSetting::EffectSettingData::Flag::kDetrimental);
			// Friendly fire is off: our player's or their companions' spell, its blast, its burn and the hazard it leaves do
			// nothing to a friend's companion, nor a friend's companion's to ours.
			if (harmful && Allies::Between(caster, target)) {
				alliesSpared.fetch_add(1, std::memory_order_relaxed);
				return false;
			}
			if (harmful && caster && target && Allies::IsFriends(caster->GetFormID()) && EffectHolds(*a_data.effect, target, caster)) {
				StandInPeace::Struck(caster, target);
			}
			// Our player's on a copy of an NPC another game runs: what that game deals (all but an absorb and what makes or moves
			// something here) is held back, or taken here too, and sent to it (Effects.h). Our player's on themselves: a Slow
			// Time is said.
			if (onItself) {
				Effects::NoteSelf(caster, a_data, archetype);
			} else if (caster && target && Effects::Forwards(caster, target, a_data, archetype)) {
				return false;
			}
			// One pipe for a target-actor effect on a player (PlayerHitRules): a copy's or a stand-in's on our player is its own
			// game's to send, and an NPC of ours's, or our player's own that helps (Healing Hands), on a friend's stand-in is sent
			// to that friend's game (it is refused here below, as every effect on a stand-in is).
			if (caster && target && !onItself) {
				if (target->IsPlayerRef() && PlayerHits::RefusesFromCopy(caster, a_data)) {
					return false;
				}
				if (targetWatched && !casterWatched) {
					PlayerHits::NoteOnStandIn(caster, target, a_data);
				}
			}
			if (!casterWatched && !targetWatched) {
				return true;
			}
			std::scoped_lock l{ lock };
			const auto       leaving = [](RE::Actor* a_actor) {
				const auto gone = a_actor ? retiring.find(a_actor) : retiring.end();
				return gone != retiring.end() && gone->second == a_actor->GetFormID();
			};
			if (leaving(caster) || (!onItself && leaving(target))) {
				return false;  // on its way out: nothing of it takes hold anywhere, and nothing takes hold on it
			}
			const auto casterRemote = caster ? RemoteOf(caster) : nullptr;
			const auto targetRemote = !onItself && target ? RemoteOf(target) : nullptr;
			const bool helpsUs = casterRemote && target && target->IsPlayerRef() &&
			                     EffectRules::HelpsPlayer(archetype, harmful, a_data.magicItem && a_data.magicItem->GetCastingType() == RE::MagicSystem::CastingType::kConstantEffect);
			switch (PeaceRules::JudgeMagic(casterRemote != nullptr, targetRemote != nullptr, onItself, StandInRules::MagicKept(onItself, archetype), helpsUs,
				casterRemote && harmful && target && target->IsPlayerRef() && Duels::EffectHarms(casterRemote->standInId, archetype))) {
			case PeaceRules::Magic::kHarms:
				if (friendsHurt.fetch_add(1, std::memory_order_relaxed) == 0) {
					logs::info("Players: stand-in {:08X}'s spell harms our player, the first (friendly fire is on, or a duel)", casterRemote->standInId);
				}
				return true;
			case PeaceRules::Magic::kHelps:
				if (friendsHelped.fetch_add(1, std::memory_order_relaxed) == 0) {
					logs::info("Players: stand-in {:08X}'s spell helps our player, the first (a friend's heal)", casterRemote->standInId);
				}
				return true;
			case PeaceRules::Magic::kKept:
				++casterRemote->magicKept;
				return true;
			case PeaceRules::Magic::kRefused:
				++casterRemote->magicRefused;
				return false;
			case PeaceRules::Magic::kRefusedOn:
				if (++targetRemote->magicOnRefused == 1) {
					logs::info("Players: stand-in {:08X}: an effect put on it here was refused, the first (its friend is not here; counted in `peace`)", targetRemote->standInId);
				}
				if (casterRemote) {
					++casterRemote->magicRefused;  // one stand-in's on another: its friend's game deals it, too
				}
				return false;
			case PeaceRules::Magic::kLet:
				break;
			}
			return true;
		}

		bool CharacterAddTarget(RE::MagicTarget* a_this, RE::MagicTarget::AddTargetData& a_data)
		{
			if (!LetMagic(a_this, a_data) || !originalCharacterAddTarget(a_this, a_data)) {
				return false;
			}
			Changes::Touched(a_this, a_data);
			Effects::NoteLook(a_this, a_data);
			return true;
		}

		bool PlayerAddTarget(RE::MagicTarget* a_this, RE::MagicTarget::AddTargetData& a_data)
		{
			if (!LetMagic(a_this, a_data) || !originalPlayerAddTarget(a_this, a_data)) {
				return false;
			}
			Effects::NoteLook(a_this, a_data);
			return true;
		}

		// Character's magic target vtable, read from a placed stand-in (a Character: Place checks), so no index into the
		// class's list of vtables is assumed. Main thread, once a run.
		void HookCharacterMagic(RE::Actor* a_standIn)
		{
			if (characterMagicTried) {
				return;
			}
			characterMagicTried = true;
			const auto target = a_standIn->AsMagicTarget();
			if (!target) {
				logs::warn("Players: a stand-in has no magic target: its spells' effects are not held back");
				return;
			}
			const auto vtable = *reinterpret_cast<const std::uintptr_t*>(target);
			REL::Relocation<std::uintptr_t> listed{ RE::VTABLE_Character[4] };
			if (vtable != listed.address()) {
				logs::info("Players: Character's magic target vtable is not its fifth listed one (game+{:X} vs game+{:X}); the object's is hooked",
					vtable - REL::Module::get().base(), listed.address() - REL::Module::get().base());
			}
			characterMagicHooked = HookSlot<AddTargetFn>(vtable, ADD_TARGET_INDEX, &CharacterAddTarget, originalCharacterAddTarget, "Character magic target's add");
			if (!characterMagicHooked) {
				logs::warn("Players: stand-ins' spells, enchantments and shouts take hold on NPCs here as well as in their friend's game");
			}
		}

		void HookPlayerMagic()
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto target = player ? player->AsMagicTarget() : nullptr;
			if (!target) {
				logs::warn("Players: no player magic target yet: stand-ins' spells may take hold on our player");
				return;
			}
			const auto vtable = *reinterpret_cast<const std::uintptr_t*>(target);
			playerMagicHooked = HookSlot<AddTargetFn>(vtable, ADD_TARGET_INDEX, &PlayerAddTarget, originalPlayerAddTarget, "player's magic target's add");
			if (!playerMagicHooked) {
				logs::warn("Players: stand-ins' spells, enchantments and shouts take hold on our player");
			}
		}

		using HealthDamageFn = void (*)(RE::Actor*, RE::Actor*, float);
		constexpr std::size_t HEALTH_DAMAGE_INDEX = 0x104;  // Actor::HandleHealthDamage
		HealthDamageFn        originalCharacterHealthDamage = nullptr;
		HealthDamageFn        originalPlayerHealthDamage = nullptr;

		// Health a stand-in's blow took here: counted, and given back (its friend's game deals that blow), before the
		// engine's own handling of it (+6CC3D0), which kills one whose health is gone. An effect's is let be: the only ones
		// of a stand-in that take hold are its friend's, put on an NPC we run by their game's word (Effects), and its own.
		void BeforeHealthDamage(RE::Actor* a_target, RE::Actor* a_attacker, float a_damage)
		{
			if (!a_attacker || a_attacker == a_target || a_damage == 0.0f || Damage::InEffect()) {
				return;
			}
			// A friend's companion's blow on our player or on ours (its effects are refused as they land, LetMagic). Our
			// own side's blow on a friend's companion falls on a copy: set back with the rest of it (DamageRules::Judge).
			if (Allies::IsFriends(a_attacker->GetFormID()) && Allies::Between(a_attacker, a_target)) {
				allyBlowsSpared.fetch_add(1, std::memory_order_relaxed);
				if (const auto values = a_target->AsActorValueOwner(); values && !a_target->IsDead()) {
					values->RestoreActorValue(RE::ActorValue::kHealth, Numbers::Or(std::abs(a_damage), 0.0f, "a friend's blow taken back"));
				}
				return;
			}
			if (!Watching()) {
				return;
			}
			if (a_target->IsPlayerRef() && Duels::Harms(a_attacker->GetFormID()) && watchedIds.Contains(a_attacker->GetFormID())) {
				friendsHurt.fetch_add(1, std::memory_order_relaxed);
				return;  // it counts here: no other game deals it
			}
			const float amount = std::abs(a_damage);
			{
				std::scoped_lock l{ lock };
				const auto       remote = RemoteOf(a_attacker);
				if (!remote) {
					return;
				}
				++remote->damaged;
				remote->dealt += amount;
				if (remote->damaged == 1) {
					logs::warn("Players: stand-in {:08X} took {:.1f} health from {:08X} here; given back (its friend's game deals its blows)", remote->standInId, amount,
						a_target->GetFormID());
				}
			}
			const auto values = a_target->AsActorValueOwner();
			if (values && !a_target->IsDead()) {
				values->RestoreActorValue(RE::ActorValue::kHealth, Numbers::Or(amount, 0.0f, "a stand-in's blow taken back"));
				std::scoped_lock l{ lock };
				if (const auto remote = RemoteOf(a_attacker)) {
					remote->undone += amount;
				}
			}
		}

		// Our player's hits that landed on an actor that is no stand-in while stand-ins are here (TESHitEvent; under lock):
		// the rig tells a bystander its spell passed through a stand-in into from a crime of the stand-in's (`peace`).
		std::uint64_t ourHitsElsewhere = 0;
		RE::FormID    lastHitElsewhere = 0;

		// All the health a stand-in has lost here, given back (its damage modifier to 0): how much. Its friend's game is the
		// one that is hurt; here it never weakens, kneels or falls. Any thread (the engine's hit and damage jobs).
		float GiveBackHealth(RE::Actor* a_standIn)
		{
			const auto values = a_standIn->AsActorValueOwner();
			if (!values || a_standIn->IsDead()) {
				return 0.0f;
			}
			const float lost = -a_standIn->GetActorValueModifier(RE::ACTOR_VALUE_MODIFIER::kDamage, RE::ActorValue::kHealth);
			if (lost <= 0.0f) {
				return 0.0f;
			}
			values->RestoreActorValue(RE::ActorValue::kHealth, Numbers::Or(lost, 0.0f, "a stand-in's health"));
			return lost;
		}

		// A wound on a stand-in (any attacker, none included: a trap, a hazard, a fall), its health given back: counted on it.
		void CountWound(RE::Actor* a_standIn, RE::Actor* a_attacker, float a_damage, float a_back)
		{
			std::scoped_lock l{ lock };
			const auto       remote = RemoteOf(a_standIn);
			if (!remote) {
				return;  // on its way out: given back all the same
			}
			remote->healthBack += a_back;
			if (++remote->woundsOn == 1) {
				logs::warn("Players: stand-in {:08X} lost {:.1f} health here to {:08X}; given back (weapons should pass through it; counted in `peace`)", remote->standInId,
					std::abs(a_damage), a_attacker ? a_attacker->GetFormID() : 0u);
			}
		}

		void CharacterHealthDamage(RE::Actor* a_this, RE::Actor* a_attacker, float a_damage)
		{
			// A stand-in hurt here by anyone or anything (the ghost flag should let no weapon reach it; this holds when it
			// does not): its health given back before the engine's own handling, which then sees it whole (no kneeling, no
			// fall, no kill move), and again after, for anything that handling took. Its friend's game is the one hurt.
			const bool standIn = a_this && a_damage != 0.0f && watched.load(std::memory_order_relaxed) != 0 && watchedIds.Contains(a_this->GetFormID());
			float      back = standIn ? GiveBackHealth(a_this) : 0.0f;
			if (!standIn) {
				BeforeHealthDamage(a_this, a_attacker, a_damage);
			}
			originalCharacterHealthDamage(a_this, a_attacker, a_damage);
			if (standIn) {
				back += GiveBackHealth(a_this);
				CountWound(a_this, a_attacker, a_damage, back);
			}
		}

		void PlayerHealthDamage(RE::Actor* a_this, RE::Actor* a_attacker, float a_damage)
		{
			BeforeHealthDamage(a_this, a_attacker, a_damage);
			originalPlayerHealthDamage(a_this, a_attacker, a_damage);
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
		DeedSink deedSink;

		// Said in each update that shows a friend's state, of a stand-in and of a figure: whether they have it out. The engine tells
		// an actor with no fight to put its weapon away in every update of its process (+704C70, ID 39637, whichever update it gets
		// itself), and what turns that away (ActionHook, HoldsOffSheathe) asks this.
		void NoteDrawn(RE::Actor* a_actor, bool a_drawn)
		{
			std::scoped_lock held{ drawnLock };
			drawnIds.Shown(a_actor->GetFormID(), a_drawn);
		}

		// A figure on its feet, in its own update: put on its path each frame, as it has no controller for the engine to move it by,
		// its legs driven by the same channels and actions as a stand-in's. False: it is none of those.
		bool WalkFigure(RE::Actor* a_this, float a_delta)
		{
			std::optional<StateBuffer::Sampled> sample;
			std::array<float, 3>                way{};
			Gait::Step                          step;
			std::vector<NpcRules::Event>        actions;
			std::uint32_t                       playerId = 0;
			{
				std::scoped_lock l{ lock };
				const auto       walk = walkers.find(a_this);
				const auto       it = walk != walkers.end() ? figures.find(walk->second) : figures.end();
				if (it == figures.end() || it->second.standInId != a_this->GetFormID()) {
					return false;
				}
				playerId = it->first;
				auto&      figure = it->second;
				const auto now = Clock::now();
				sample = figure.buffer.Sample(now);
				if (sample) {
					way = figure.buffer.PathVelocity(now);
					figure.air.See((sample->state.flags & Protocol::kJumping) != 0, (std::max)(way[2], figure.buffer.PathVelocity(now + StateBuffer::PATH_SPAN)[2]));
					step = Gait::Next(figure.shown, sample->state, sample->held, figure.air);
					actions = figure.actions.DueEvents(now - StateBuffer::Buffer::Delay());
				}
			}
			if (!sample || !a_this->Is3DLoaded()) {
				a_this->UpdateNoAI(a_delta);
				return true;
			}
			const auto& to = sample->state;
			a_this->SetPosition(Numbers::Point(RE::NiPoint3{ to.x, to.y, to.z }, a_this->GetPosition(), "a figure's place"), true);  // engine-direct: it has no controller for the engine's step; the game's own placing, +6770A0
			ActorEngine::NotePlaced(a_this, { way[0], way[1], way[2] });
			a_this->SetHeading(Numbers::Angle(to.heading, a_this->GetAngleZ(), "a figure's heading"));
			a_this->data.angle.x = Numbers::Angle(StandInRules::AimPitch(to), a_this->data.angle.x, "a figure's aim");  // engine-direct: its AI, whose turn (+6740B0) would pitch it, is held
			ShowMoves(a_this, Gait::Bits(step, to));
			GaitDrive::Values values{ step.speed, step.direction };
			values.look = true;
			values.lookPitch = Gait::LookPitch(to);
			DriveLegs(a_this, values);
			a_this->UpdateNoAI(a_delta);
			StandInPeace::AfterUpdate(a_this);
			const Own                                      own;
			std::vector<std::pair<std::string_view, bool>> results;
			for (const auto event : step.events) {
				const auto teller = Gait::TellerOf(event);
				ActionLog::Often("animation event or action by", a_this);
				results.emplace_back(event, teller == Gait::Teller::kSneak ? MoveActions::Sneak(a_this, event == Gait::SNEAK_START) :
				                            teller == Gait::Teller::kSprint ? MoveActions::Sprint(a_this, event == Gait::SPRINT_START) :
				                                                              a_this->NotifyAnimationGraph(Name(event)));  // engine-direct: a jump's own events, as a stand-in placed each frame gets them: +675110 needs a controller
			}
			// GhostRules::Plays' events alone, with no stagger: none is a cast's or a shot's. What its graph turned away is not counted.
			std::erase_if(actions, [&](const auto& a_action) { return !Reactions::Play(a_this, a_action); });
			const bool drawn = (to.flags & Protocol::kWeaponDrawn) != 0;
			(void)RemotePlayers::FinishDraw(a_this, drawn);
			NoteDrawn(a_this, drawn);
			std::scoped_lock l{ lock };
			if (const auto it = figures.find(playerId); it != figures.end() && it->second.standInId == a_this->GetFormID()) {
				it->second.shown = Gait::Settle(step.shown, results);
				++it->second.drawn;
				for (const auto& action : actions) {
					it->second.played.Add(action.name);
				}
			}
			return true;
		}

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

		bool IsCurrentStandIn(const RE::Actor* a_actor);

		// Whether a_base is a body's that was placed from a_placed (a form id; 0: a stand-in). A stand-in's may be its
		// preset or the copy of it that has its friend's face; an NPC placed from a leveled list stands on a base made as
		// the game ran, another one each time it is made.
		bool IsBodyBase(const RE::TESBoundObject* a_base, RE::FormID a_placed)
		{
			if (!a_base) {
				return false;
			}
			if (a_placed == 0 || IsStandInBase(RE::TESForm::LookupByID<RE::TESNPC>(a_placed))) {
				return IsStandInBase(a_base);
			}
			return a_base->GetFormID() == a_placed || (FormIds::IsRuntime(a_placed) && FormIds::IsRuntime(a_base->GetFormID()) && a_base->Is(RE::FormType::NPC));
		}

		bool InGraveyard(RE::FormID a_id)
		{
			return std::ranges::any_of(graveyard, [&](const Grave& a_grave) { return a_grave.id == a_id; });
		}

		// Sent on its way out of the world (Retire.h): disabled at the next tend, deleted once that is done. a_placedAt:
		// when it was placed (one whose 3D is still loading waits for it); long ago for one this game did not place.
		void SendOut(RE::Actor* a_actor, Clock::time_point a_placedAt, bool a_bare = false)
		{
			const auto id = a_actor->GetFormID();
			if (InGraveyard(id)) {
				return;
			}
			// Off its mount first, or its rider off it (Riding.h): no actor leaves the world still in a ride with one that
			// stays, above all a horse our player rides (RideRules.h, "An actor leaving the world"). The first step now;
			// the graveyard's tend asks again until it is free, and disables it only then.
			RideRules::Leave leave;
			const bool       rideFree = Riding::Release(a_actor, leave);
			// And out of its furniture (Furniture.h), for the same reason.
			Furniture::Release(a_actor);
			// And out of any paired animation playing here (Pairs.h): the other actor is let go with it.
			Pairs::Release(a_actor);
			// And out of a knock held here (Knocks.h): its Paralysis value taken back.
			Knocks::Release(a_actor);
			// The co-save names the preset even for one standing on a copy of it: it has the preset back before any save
			// (PutPresetBack), and a load looks for an actor of that base.
			const auto base = a_actor->GetObjectReference();
			const auto preset = Face::PresetOf(base);
			const auto named = preset ? static_cast<const RE::TESBoundObject*>(preset) : base;
			presetsNamed += preset ? 1 : 0;
			graveyard.push_back({ .actor = a_actor->GetHandle(),
				.id = id,
				.base = named ? named->GetFormID() : 0,
				.placedAt = a_placedAt,
				.copy = preset ? base->As<RE::TESNPC>() : nullptr,
				.leave = leave,
				.rideFree = rideFree,
				.listed = !leave.OurPlayer(),
				.bare = a_bare });
			if (leave.OurPlayer()) {
				return;  // listed as retiring once our player is off (Tend)
			}
			std::scoped_lock l{ lock };
			retiring[a_actor] = id;
			CountWatched();
		}

		// A stand-in standing on a copy of its preset (its friend's face) is given the preset back as its base on its way
		// out, so a save written while it is still there (disabled, not yet deleted) holds a plain preset actor, which loads
		// as one and the load's sweep removes: never an actor on a form made at run time (docs/DESIGN.md, "Nothing of the
		// session in a save"). Only once it is out of the world or going: at the delete step (its 3D gone) and before a save
		// (disabled in the same frame). The engine's own base setter is not called: it would set the actor up again.
		void PutPresetBack(RE::Actor* a_actor)
		{
			const auto preset = a_actor ? Face::PresetOf(a_actor->GetObjectReference()) : nullptr;
			if (!preset) {
				return;
			}
			a_actor->data.objectReference = preset;
			++presetsPutBack;
		}

		// What a lost body's id is now (Retire::Lost::Judge). One with no handle or cell is still being taken back (+2DC620
		// takes the handles; the object may stay listed for a while).
		Retire::Lost::Look LookAtLost(const Retire::Lost::Body& a_body)
		{
			const auto form = RE::TESForm::LookupByID(a_body.id);
			const auto actor = form ? form->As<RE::Actor>() : nullptr;
			const auto changes = RE::BGSSaveLoadGame::GetSingleton();
			const auto cell = actor ? actor->GetParentCell() : nullptr;
			return Retire::Lost::Judge({
				.form = form != nullptr,
				.idInUse = changes && changes->IsFormIDInUse(a_body.id),
				.ours = actor && IsBodyBase(actor->GetObjectReference(), a_body.base),
				.held = actor && (IsCurrentStandIn(actor) || actor->IsDeleted() || InGraveyard(a_body.id)),
				.here = actor && actor->IsHandleValid() && cell,
				.cellLoading = cell && !cell->IsAttached(),
			});
		}

		void LetGo(const Grave& a_grave)
		{
			{
				std::scoped_lock h{ heardLock };
				heardBy.erase(a_grave.id);
			}
			std::scoped_lock l{ lock };
			std::erase_if(retiring, [&](const auto& a_entry) { return a_entry.second == a_grave.id; });
			CountWatched();
		}

		// An actor's disable, run now. Actor::Disable (+6754E0, the vtable's 0x89) only queues a task (+6693D0, kind 0x50)
		// that the main thread runs at ProcessLists' next drain (+667270 -> +669920) as the reference's own disable,
		// +2F2D70. SKSE runs its tasks, our tick among them, right after that drain in the same hook (skse64 1.7.104
		// +198F0 calls +667270 first), so a queued disable waits a whole frame, and any load begun meanwhile (a coc, a
		// door, a fast travel, a quest's MoveTo of the player) unloads its cell first: the actor goes (id 0) and the task
		// then made a movement controller of none and read through it (+6A5360 -> +6B6F30 -> +794D20, the crash at
		// +7964D0; the gate of 2026-12-20, and the full-8 run of 2026-12-18). Run here, it is what the drain would run, on
		// the thread and at the point of the frame it would run it (and what +66BFC0 itself does when tasks are not queued).
		void DisableNow(RE::Actor* a_actor)
		{
			using disable_t = void(RE::TESObjectREFR*);
			static REL::Relocation<disable_t> disable{ REL::RelocationID(19374, 19801) };  // +2F2D70; SE +2986B0
			if (a_actor && !a_actor->IsPlayerRef()) {
				disable(a_actor);
			}
		}

		// What one that stood on for its friend's next kept so long is let go of: as it is disabled, before a save is written, or as
		// its cell lets go of it. RaceMenu must keep nothing of it (RaceMenu::Forget), and taken sooner it stood there without.
		void LooksGo(Grave& a_grave, RE::Actor* a_actor)
		{
			if (!std::exchange(a_grave.looks, false)) {
				return;
			}
			if (a_actor) {
				RaceMenu::Forget(a_actor);
			}
			std::scoped_lock held{ drawnLock };
			drawnIds.Gone(a_grave.id);
		}

		// Whether the game still fades an actor in, see-through meanwhile. Each actor's process begins so (+71B5F0, ID 39703; SE +6750F0,
		// ID 38675), and the update of its process brings it up in fActorTeleportFadeSeconds, half a second (+6FE1F0, ID 39457; SE ID 38459).
		bool FadingIn(RE::Actor* a_actor)
		{
			using State = RE::HighProcessData::FADE_STATE;
			const auto process = a_actor->GetActorRuntimeData().currentProcess;
			const auto state = process && process->high ? process->high->fadeState.get() : State::kNormal;
			return state == State::kIn || state == State::kTeleportIn;
		}

		// What is to be seen of a stand-in now, for the log and the dev channel: whether its 3D is in, how far its process has it
		// faded in (0 to 1; none: no high process), and the 3D's own fade, which the drawing raises (+14E5F60).
		std::string Seen(RE::Actor* a_actor)
		{
			const auto process = a_actor ? a_actor->GetActorRuntimeData().currentProcess : nullptr;
			const auto node = a_actor ? a_actor->Get3D() : nullptr;
			const auto fade = node ? node->AsFadeNode() : nullptr;
			return std::format("3d={} fading={} faded={} node={}", a_actor && a_actor->Is3DLoaded() ? 1 : 0, a_actor && FadingIn(a_actor) ? 1 : 0,
				process && process->high ? std::format("{:.2f}", process->high->fadeAlpha) : "none",
				fade ? std::format("{:.2f}", fade->GetRuntimeData().currentFade) : "none");
		}

		// Whether a replaced stand-in still stands, its friend's next one not to be seen yet. Never into a save.
		bool StandsStill(Grave& a_grave, bool a_save, Clock::time_point a_now)
		{
			if (!a_grave.standsFor) {
				return false;
			}
			const auto it = players.find(*a_grave.standsFor);
			const auto next = it != players.end() ? it->second.standIn.get() : nullptr;
			const auto process = next ? next->GetActorRuntimeData().currentProcess : nullptr;
			const bool seen = next && Retire::NextSeen({
				.has3D = next->Is3DLoaded(),
				.dressed = it->second.dressed,
				.process = process && process->high,
				.fadingIn = FadingIn(next.get()),
			});
			a_grave.nextTicks = seen ? a_grave.nextTicks + 1 : 0;
			const Retire::Swap swap{
				.shown = it != players.end() && it->second.why == SpaceRules::Why::kShown,
				.nextTicks = a_grave.nextTicks,
				.since = a_now - a_grave.replacedAt,
			};
			const bool stands = !a_save && Retire::Stands(swap);
			if (!stands) {
				logs::info("Players: stand-in {:08X} gives way after {} ms ({}), its friend's next one {:08X} {}", a_grave.id,
					std::chrono::duration_cast<std::chrono::milliseconds>(a_now - a_grave.replacedAt).count(), Retire::WhyGoes(swap, a_save), next ? next->GetFormID() : 0, Seen(next.get()));
				a_grave.standsFor.reset();  // for good: a later change is another body's
			}
			return stands;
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
			const bool inWorld = LocalPlayer::InWorld();  // a load under way: nothing is disabled or deleted (Retire.h)
			std::erase_if(graveyard, [&](Grave& a_grave) {
				const auto actor = a_grave.actor.get();
				if (!actor || actor->GetFormID() != a_grave.id) {
					logs::info("Players: stand-in {:08X} is gone{} (the game let go of it)", a_grave.id, a_grave.deleted ? "" : " before it was deleted");
					LooksGo(a_grave, nullptr);
					LetGo(a_grave);
					if (!a_grave.deleted) {
						Remember(a_grave.id, a_grave.base, a_grave.bare);  // its cell's changes may have it: it would come back with the cell
					}
					return true;
				}
				if (a_save) {
					takenForSave.push_back({ a_grave.id, a_grave.base });
				}
				if (a_grave.deleted) {
					return false;  // held until the game frees it, so the hook never runs its AI meanwhile
				}
				const auto cell = actor->GetParentCell();
				const bool attached = cell && cell->IsAttached();
				CellLists::Note(actor.get(), cell);
				const bool stands = !a_grave.disabledAt && StandsStill(a_grave, a_save, now);
				if (!stands || !attached) {
					LooksGo(a_grave, actor.get());
				}
				if (!a_grave.rideFree && !a_grave.disabledAt) {
					if (!Riding::Release(actor.get(), a_grave.leave)) {
						if (a_save) {
							// Still in a ride: kept out of the save first, as any grave is below (the engine's AddChange
							// +616CE0 adds no record for a form with the temporary bit, RemoveChanges +617030 drops the one
							// it has). Returning before that wrote it on the run-time copy of its preset, a base no load
							// has (the TLA+ spec SavePath, finding F1).
							const auto base = actor->GetObjectReference();
							const bool kept = KeepOutOfSave(actor.get()) && (!Face::PresetOf(base) || KeepOutOfSave(base));
							if (!kept) {
								PutPresetBack(actor.get());
							}
							++keptInRide;
							logs::info("Players: {:08X} is still in a ride with our player: left as it is for this save, {} (the co-save names it; {} so far)", a_grave.id,
								kept ? "kept out of it" : "on its preset", keptInRide);
						}
						return false;
					}
					a_grave.rideFree = true;
				}
				if (!a_grave.listed && !a_grave.leave.OurPlayer()) {
					a_grave.listed = true;
					std::scoped_lock l{ lock };
					retiring[actor.get()] = a_grave.id;
					CountWatched();
				}
				const Retire::Facts facts{
					.has3D = actor->Is3DLoaded(),
					.sincePlaced = now - a_grave.placedAt,
					.sinceDisabled = a_grave.disabledAt ? std::optional{ now - *a_grave.disabledAt } : std::nullopt,
					.ticksSinceDisabled = a_grave.disabledAt ? tick - a_grave.disabledTick : 0,
					.cellAttached = attached,
					.inWorld = inWorld,
					.cellTicks = CellLists::AttachedTicks(cell),
					.stands = stands,
					.inOurMenu = a_grave.disabledAt && LootSync::MenuOpenOn(a_grave.id),
				};
				if (facts.inOurMenu) {
					LootSync::ShutMenuOn(a_grave.id);  // it opened just as the body went
				}
				a_grave.heldNow = !Retire::MayTouch(facts);
				// Its 3D may come in again with the cell, and its friend's next one may stand there already.
				if (const auto root = Retire::Hides(facts) ? actor->Get3D() : nullptr; root && !root->GetAppCulled()) {
					root->SetAppCulled(true);
				}
				if (a_grave.heldNow && !a_grave.toldHeld) {
					// Its disable's task would run after the load unloads its cell (Retire.h): the game takes it with the
					// cell (it is gone, then remembered as lost), or it is disabled once the cell is attached again.
					a_grave.toldHeld = true;
					++heldForCell;
					logs::info("Players: stand-in {:08X} left as it is for now: {} ({} so far)", a_grave.id,
						!facts.inWorld ? "our player is not in the world (a load)" : cell ? std::format("its cell {:08X} is {}", cell->GetFormID(), attached ? "only just attached" : "not attached") : std::string{ "it has no cell" },
						heldForCell);
				}
				switch (Retire::Next(facts)) {
				case Retire::Step::kDisable:
					DisableNow(actor.get());
					a_grave.disabledAt = now;
					a_grave.disabledTick = tick;
					logs::info("Players: stand-in {:08X} disabled{}; deleted once the game has taken it out", a_grave.id, a_save ? " before the save" : "");
					break;
				case Retire::Step::kDelete:
					{
						if (!a_grave.refusal.Due(now)) {
							break;
						}
						if (const auto listing = EngineDelete::ListingOf(actor.get()); !CellRules::MayCollect(listing, true)) {
							const auto say = a_grave.refusal.Refused(now);
							if (say == CellRules::Refusal::Say::kFirst) {
								logs::warn("Players: stand-in {:08X} is not given to the game to free yet: {} (its cell: {:08X}); looked at again", a_grave.id,
									CellRules::Name(listing), cell ? cell->GetFormID() : 0);
							} else if (say == CellRules::Refusal::Say::kGaveUp) {
								logs::error("Players: stand-in {:08X} is left disabled and not deleted: {} (its cell: {:08X})", a_grave.id, CellRules::Name(listing),
									cell ? cell->GetFormID() : 0);
							}
							break;
						}
						if (!EngineDelete::MayNow(actor.get(), EngineDelete::Kind::kActor, a_save)) {
							break;  // kept out of this save below, as any other is; deleted at a later tick
						}
						PutPresetBack(actor.get());
						a_grave.copy = nullptr;  // its 3D is gone: the copy may hold another face now
						if (EngineDelete::Delete(actor.get(), EngineDelete::Kind::kActor, a_save) == EngineDelete::Done::kCollected) {
							// Its id may be the next placed one's: the books let go of it now, not when the actor is found gone.
							logs::info("Players: stand-in {:08X} marked for deletion and given to the game to free, {} ms and {} ticks after it was disabled", a_grave.id,
								std::chrono::duration_cast<std::chrono::milliseconds>(*facts.sinceDisabled).count(), facts.ticksSinceDisabled);
							LetGo(a_grave);
							return true;
						}
					}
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
						logs::info("Players: stand-in {:08X} is still loading its 3D: kept out of this save, deleted after it (the co-save names it too)", a_grave.id);
					}
					break;
				}
				if (a_save && !a_grave.deleted) {
					// On its way out, it is kept out of the save as one that stays is (ThroughSave.h): the save holds nothing
					// of it, whatever step it is at, even one still loading its 3D, and it goes on its way out after the
					// save. Its base is left as it is (a copy's head may still be built from it on a job thread).
					const auto base = actor->GetObjectReference();
					if (KeepOutOfSave(actor.get()) && (!Face::PresetOf(base) || KeepOutOfSave(base))) {
						return false;
					}
				}
				if (a_save) {
					// The save holds it on its preset, whatever step it is at. One still loading its 3D (never disabled)
					// may be building its head from the copy on a job thread as its base changes: counted and said, so a
					// rig run sees whether it happens (its copy stays in use, never written again, until it is deleted).
					if (!a_grave.disabledAt && a_grave.copy && actor->GetObjectReference() == a_grave.copy) {
						++putBackLoading;
						logs::warn("Players: stand-in {:08X} given its preset back for the save while its 3D was still loading from copy {:08X} ({} times so far)", a_grave.id,
							a_grave.copy->GetFormID(), putBackLoading);
					}
					PutPresetBack(actor.get());
				}
				return false;
			});
		}

		// Nothing stands here for them any more.
		void StandsNoMore(Remote& a_remote)
		{
			a_remote.standIn = {};
			a_remote.dressed = false;
			a_remote.checked = false;
			a_remote.wornShown = 0;
			a_remote.voiceShown = 0;
			a_remote.voiceWanted = 0;
			a_remote.voiceJudged = false;
			a_remote.drawFix.Reset();
			a_remote.copy = nullptr;
			a_remote.faceShown = 0;
			a_remote.faceTried = 0;
			a_remote.watch = {};
			a_remote.equipNudge.Reset();
			a_remote.drawnWatch.Reset();
			a_remote.slidersShown = a_remote.overlaysShown = a_remote.headShown = a_remote.bonesShown = a_remote.skinsShown = false;
		}

		// Out of the world, never both disabled and deleted in one frame (Retire.h): its AI stays off meanwhile. a_replaced:
		// its friend is to be shown on another at once, and this one stands until that is to be seen.
		void TakeAway(std::uint32_t a_id, Remote& a_remote, std::string_view a_why, bool a_replaced = false)
		{
			const auto actor = a_remote.standIn.get();
			const bool same = actor && actor->GetFormID() == a_remote.standInId;
			const bool stands = same && a_replaced && actor->Is3DLoaded();  // else one before it may still stand for them
			if (same) {
				Duels::StandInGoes(a_remote.standInId);
				drive.Erase(actor.get());
				ActorEngine::Forget(actor.get());
				a_remote.body = {};
				if (!stands) {
					RaceMenu::Forget(actor.get());
				}
				WornShapes::Gone(actor.get());
				SendOut(actor.get(), a_remote.placedAt);
				if (stands) {
					for (auto& grave : graveyard) {
						if (grave.id == a_remote.standInId) {
							grave.standsFor = a_id;
							grave.replacedAt = Clock::now();
							grave.looks = true;  // it keeps its looks, and its hands up, while it stands (LooksGo)
						} else if (grave.standsFor == a_id) {
							grave.standsFor.reset();  // one body of a friend at a time
						}
					}
				}
				logs::info("Players: player {}'s stand-in {:08X} taken away ({})", a_id, a_remote.standInId, a_why);
			} else {
				Remember(a_remote.standInId);
			}
			if (!stands) {
				std::scoped_lock held{ drawnLock };
				drawnIds.Gone(a_remote.standInId);
			}
			{
				std::scoped_lock l{ lock };
				for (auto it = byActor.begin(); it != byActor.end();) {
					it = it->second == a_id ? byActor.erase(it) : std::next(it);
				}
				CountWatched();
				a_remote.shown = {};
				a_remote.standInId = 0;
				a_remote.handBack = {};    // it was the way of the body that goes
				a_remote.actions.Clear();  // no stand-in plays them now
			}
			StandsNoMore(a_remote);
			a_remote.placeAfter = Clock::now() + (a_replaced ? Clock::duration::zero() : Clock::duration{ RESPAWN_AFTER });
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

		// Whether its friend's face goes on a stand-in of the race it is shown with (FaceRules::Fits), and the face it should show
		// then (its hash; 0: the preset's). The wanted face leaves out a full copy book: a stand-in placed with its preset's
		// face for that reason is not placed again and again.
		FaceRules::Fit FitOf(const Remote& a_remote, const RE::TESNPC* a_preset, bool a_full)
		{
			return FaceRules::Fits(a_remote.face, a_remote.shownAs ? a_remote.shownAs->race : 0, a_preset && a_preset->IsFemale(), a_remote.faceGivenUp, a_full);
		}

		std::uint32_t WantedFace(const Remote& a_remote, const RE::TESNPC* a_preset)
		{
			return FitOf(a_remote, a_preset, false) == FaceRules::Fit::kOwn ? FaceRules::Hash(*a_remote.face) : 0;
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

		// Whether an actor stands on that copy: a stand-in here, or one on its way out whose 3D may still be built from it.
		bool CopyInUse(const RE::TESNPC* a_copy)
		{
			const auto on = [&](const auto& a_entry) { return a_entry.second.copy == a_copy; };
			return std::ranges::any_of(players, on) || std::ranges::any_of(figures, on) ||
			       std::ranges::any_of(graveyard, [&](const Grave& a_grave) { return a_grave.copy == a_copy; });
		}

		// What it is placed from: its preset, or the copy of it with its friend's face.
		RE::TESNPC* BaseWithFace(std::uint32_t a_id, Remote& a_remote, RE::TESNPC* preset)
		{
			// Its friend's face, on a copy of the preset, when the face is for that preset's race and sex (FaceRules::Fits).
			auto fit = FitOf(a_remote, preset, Face::Full());
			RE::TESNPC* base = preset;
			if (fit == FaceRules::Fit::kOwn) {
				const auto copy = Face::CopyFor(a_id, preset, *a_remote.face, a_remote.looks->weight, CopyInUse);
				if (copy.base) {
					base = copy.base;
				} else if (copy.full) {
					fit = FaceRules::Fit::kFull;
				} else {
					fit = FaceRules::Fit::kGivenUp;  // the game made no copy: its preset's face (Face.cpp says it once)
				}
			} else if (IsBeast(a_remote)) {
				// A beast's body: its race and that race's skin on the copy, no face (its race draws none). The colour of its
				// body is its friend's as a person, as on their own player; middle grey changes nothing.
				Protocol::PlayerFace none{ .race = a_remote.shownAs->race, .female = a_remote.looks->female };
				const auto           race = RE::TESForm::LookupByID<RE::TESRace>(none.race);
				none.skin = race && race->skin ? race->skin->GetFormID() : 0;
				none.bodyTint = a_remote.face ? a_remote.face->bodyTint : 0x00808080;
				const auto copy = Face::CopyFor(a_id, preset, none, a_remote.looks->weight, CopyInUse);
				if (!copy.base) {
					a_remote.shownAs = StandInRules::Body{ NORD_RACE, NORD_RACE };  // said by Face.cpp; a person rather than nobody
				} else {
					base = copy.base;
				}
			}
			a_remote.fit = fit;
			a_remote.faceTried = WantedFace(a_remote, preset);
			if (base != preset && !IsBeast(a_remote)) {
				HeadShape::Give(base, a_remote.head.value_or(HeadShape::Shape{}));  // for its head from the first; none: a copy used again keeps no other's
			}
			return base;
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

		// A stand-in's face tint, once its head is built and every TINT_EVERY after (its 3D may be built again): the
		// friend's skin tone on a copy that shows their face, the neutral grey on its preset's own face (FaceRules::
		// FaceTintColor). The engine gives a head built at run time no tint of its own (the dark face).
		// A head the game drew from the friend's own layers as it built it (FaceHook.h) is left as it is.
		constexpr auto                   TINT_EVERY = 1s;
		std::optional<Clock::time_point> rebuildAsked;  // dev faces rebuild first: when it was asked for
		void TintStep(std::uint32_t a_id, Remote& a_remote, RE::Actor* a_actor, Clock::time_point a_now)
		{
			// The time first: looking for the head goes through the whole 3D. A new stand-in's is due at once (Place), so its head
			// is looked for each frame only until it is there.
			if (a_now < a_remote.tintAt || !a_actor->Is3DLoaded() || !Face::HasHead(a_actor)) {
				return;
			}
			if (rebuildAsked && a_remote.placedAt > *rebuildAsked) {
				rebuildAsked.reset();
				logs::info("Face: player {}'s stand-in {:08X} asked for its 3D again on the first frame its head is there (dev faces rebuild first)", a_id, a_remote.standInId);
				Face::Rebuild(a_actor);
				return;
			}
			a_remote.tintAt = a_now + TINT_EVERY;
			const bool onCopy = a_remote.copy && a_remote.face && a_actor->GetActorBase() == a_remote.copy;
			a_remote.tintColor = onCopy ? FaceRules::FaceTintColor(*a_remote.face) : FaceRules::TINT_GREY;
			const auto tinted = Face::Tint(a_actor, a_remote.tintColor, onCopy ? a_remote.copy : nullptr);
			a_remote.tintsSet += tinted.set;
			if (tinted.set > 0) {
				logs::info("Face: player {}'s stand-in {:08X} given its face tint {:08X} ({}; {} of {} face material(s), which had {})", a_id, a_remote.standInId, a_remote.tintColor,
					onCopy ? "their skin tone" : "the neutral grey", tinted.set, tinted.materials, tinted.was);
				a_remote.tintSaid = true;
			} else if (!tinted.made && !a_remote.tintSaid) {
				logs::warn("Face: no face tint texture of colour {:08X} for player {}'s stand-in {:08X}; its face is drawn as the engine left it", a_remote.tintColor, a_id, a_remote.standInId);
				a_remote.tintSaid = true;
			}
		}

		// What looks mods add to a placed stand-in, given once and looked at again now and then.
		constexpr auto          MOD_LOOKS_EVERY = 2s;
		constexpr std::uint32_t MOD_LOOKS_AGAIN = 5;
		void ModLooksStep(std::uint32_t a_id, Remote& a_remote, RE::Actor* a_actor, Clock::time_point a_now)
		{
			if (a_now < a_remote.modLooksAt) {
				return;
			}
			a_remote.modLooksAt = a_now + MOD_LOOKS_EVERY;
			if (a_remote.overlays && !a_remote.overlaysShown) {
				a_remote.overlaysShown = true;
				if (const auto on = RaceMenu::ShowOverlays(a_actor, *a_remote.overlays)) {
					logs::info("RaceMenu: player {}'s stand-in {:08X}: {} of the {} pictures on their skin can be shown here (the others' textures or slots are not here)", a_id, a_remote.standInId, *on,
						a_remote.overlays->size());
				}
			}
			if (a_remote.bones && !a_remote.bonesShown) {
				a_remote.bonesShown = true;
				if (RaceMenu::ShowBones(a_actor, *a_remote.bones)) {
					logs::info("RaceMenu: player {}'s stand-in {:08X} given their {} changes of bones", a_id, a_remote.standInId, a_remote.bones->size());
				}
			}
			if (a_remote.skins && !a_remote.skinsShown) {
				a_remote.skinsShown = true;
				if (const auto again = RaceMenu::ShowSkins(a_actor, *a_remote.skins)) {
					logs::info("RaceMenu: player {}'s stand-in {:08X} given what their skin is drawn with, on {} sets of slots", a_id, a_remote.standInId, a_remote.skins->size());
					if (*again) {
						Face::Rebuild(a_actor);
					}
				}
			}
			if (RaceMenu::ShowDyes(a_actor, a_remote.dyes)) {
				logs::info("RaceMenu: the dyes of what player {}'s stand-in {:08X} wears changed: built again with them", a_id, a_remote.standInId);
				Face::Rebuild(a_actor);
			}
			// A head built from now on has it (the hook on the game's head building); one it has already is given it here.
			if (a_remote.head && !a_remote.headShown && a_remote.copy) {
				HeadShape::Give(a_remote.copy, *a_remote.head);
				if (const auto on = HeadShape::Show(a_actor, *a_remote.head)) {
					a_remote.headShown = true;
					logs::info("Face: player {}'s stand-in {:08X} has the shape of {} of their head's {} parts (the others' meshes are not here)", a_id, a_remote.standInId, *on,
						a_remote.head->size());
				}
			}
			if (!a_remote.sliders) {
				return;
			}
			if (!a_remote.slidersShown) {
				a_remote.slidersShown = true;
				if (RaceMenu::ShowSliders(a_actor, *a_remote.sliders)) {
					logs::info("RaceMenu: player {}'s stand-in {:08X} given their {} body sliders", a_id, a_remote.standInId, a_remote.sliders->size());
				}
			} else if (a_remote.slidersAgain < MOD_LOOKS_AGAIN && !RaceMenu::SlidersHold(a_actor)) {
				++a_remote.slidersAgain;
				logs::info("RaceMenu: something here changed the body of player {}'s stand-in {:08X}: given theirs again ({} of {})", a_id, a_remote.standInId, a_remote.slidersAgain,
					MOD_LOOKS_AGAIN);
				(void)RaceMenu::ShowSliders(a_actor, *a_remote.sliders);
			}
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

		// Our own head asked back once, a while after a stand-in seemed to take it, if it is still gone then.
		void RepairOursIfGone(Clock::time_point a_now)
		{
			if (!repairOursAt || a_now < *repairOursAt) {
				return;
			}
			repairOursAt.reset();
			const auto ours = Face::OurHead();
			if (!oursRepaired && ours.loaded && ours.judged && !ours.head) {
				oursRepaired = Face::RepairOurs();  // never a beast form's, first person's or a face editor's 3D
			}
		}

		// ---- what a stand-in wears and holds ----
		// Another player's game named it: kept only where a player could have it (StandInRules::KeptInHand, KeptInQuiver,
		// KeptAsVoice; worn: playable armor, or a piece no player picks but a mod puts on them, if it is made for the
		// friend's race: no creature's skin is). Never a runtime form
		// (FF): that ID is another game's, and here names something else or nothing (FormTranslate drops them; this holds
		// for any that get through). What is not is left out (worn) or read as nothing held, and counted.
		const RE::TESObjectARMO* WearableArmor(RE::TESForm* a_form, RE::TESRace* a_race)
		{
			const auto armor = a_form ? a_form->As<RE::TESObjectARMO>() : nullptr;
			return armor && (armor->GetPlayable() || (a_race && armor->GetArmorAddon(a_race))) ? armor : nullptr;
		}

		// What a form is, as StandInRules' rules for hands, the quiver and the voice take it.
		StandInRules::Holdable HoldableOf(const RE::TESForm* a_form)
		{
			using K = StandInRules::Holdable::Kind;
			StandInRules::Holdable out;
			if (!a_form) {
				return out;
			}
			out.kind = K::kOther;
			if (a_form->GetFormType() == RE::FormType::Scroll) {
				out.kind = K::kScroll;  // a scroll is a SpellItem too: said first
			} else if (const auto weapon = a_form->As<RE::TESObjectWEAP>()) {
				out.kind = K::kWeapon;
				out.playable = weapon->GetPlayable();
				out.bound = weapon->IsBound();
			} else if (const auto spell = a_form->GetFormType() == RE::FormType::Spell ? a_form->As<RE::SpellItem>() : nullptr) {
				const auto type = spell->GetSpellType();
				using ST = RE::MagicSystem::SpellType;
				if (type == ST::kSpell) {
					out.kind = K::kSpell;
				} else if (type == ST::kPower || type == ST::kLesserPower || type == ST::kVoicePower) {
					out.kind = K::kPower;
				}
			} else if (a_form->Is(RE::FormType::Shout)) {
				out.kind = K::kShout;
			} else if (const auto light = a_form->As<RE::TESObjectLIGH>()) {
				out.kind = light->CanBeCarried() ? K::kTorch : K::kOther;
			} else if (const auto ammo = a_form->As<RE::TESAmmo>()) {
				out.kind = K::kAmmo;
				out.playable = ammo->GetPlayable();
			} else if (const auto armor = a_form->As<RE::TESObjectARMO>()) {
				out.kind = K::kShield;
				out.playable = armor->GetPlayable();
			}
			return out;
		}

		// a_instead: the pieces of the base game put in for ones this game lacks (StandInRules::InsteadOf).
		Protocol::PlayerLooks Allowed(const Protocol::PlayerLooks& a_looks, std::size_t& a_refused, std::size_t& a_instead)
		{
			const auto lookup = [](std::uint32_t a_id) { return a_id != 0 && !FormIds::IsRuntime(a_id) ? RE::TESForm::LookupByID(a_id) : nullptr; };
			auto       out = a_looks;
			const auto race = lookup(out.race);
			a_refused += std::erase_if(out.worn, [&](Protocol::Worn& a_piece) {
				if (a_piece.id == 0) {
					return false;
				}
				const auto armor = WearableArmor(lookup(a_piece.id), race ? race->As<RE::TESRace>() : nullptr);
				if (armor) {
					a_piece.slots = armor->GetSlotMask().underlying();  // as this game's own record says
				}
				return !armor;
			});
			const auto instead = StandInRules::InsteadOf(out.worn);
			std::erase_if(out.worn, [](const Protocol::Worn& a_piece) { return a_piece.id == 0; });
			for (const auto id : instead) {
				if (WearableArmor(lookup(id), nullptr)) {
					out.worn.emplace_back(id);
					++a_instead;
				}
			}
			const auto keep = [&](std::uint32_t& a_id, bool a_ok) {
				if (a_id != 0 && !FormIds::IsRuntime(a_id) && !a_ok) {
					a_id = 0;
					++a_refused;
				}
			};
			const auto right = HoldableOf(lookup(out.right));
			const auto left = HoldableOf(lookup(out.left));
			keep(out.right, StandInRules::KeptInHand(right));
			keep(out.left, StandInRules::KeptInHand(left));
			// A conjured weapon kept in a hand lets its own (non-playable) ammunition into the quiver.
			const bool boundInHand = (out.right != 0 && right.bound) || (out.left != 0 && left.bound);
			keep(out.ammo, StandInRules::KeptInQuiver(HoldableOf(lookup(out.ammo)), boundInHand));
			keep(out.voice, StandInRules::KeptAsVoice(HoldableOf(lookup(out.voice))));
			return out;
		}

		// A stand-in whose friend shoots all evening is never out of arrows (StandInRules::AmmoToAdd).
		void TopUpAmmo(Remote& a_remote, RE::Actor* a_actor)
		{
			const auto ammo = a_remote.gear.ammo != 0 && !FormIds::IsRuntime(a_remote.gear.ammo) ? RE::TESForm::LookupByID<RE::TESAmmo>(a_remote.gear.ammo) : nullptr;
			if (!ammo) {
				return;
			}
			if (const auto add = StandInRules::AmmoToAdd(Gear::CountOf(a_actor, ammo->GetFormID())); add > 0) {
				ActionLog::Did("give an item to", a_actor);
				a_actor->AddObjectToContainer(ammo, nullptr, add, nullptr);
				a_remote.ammoGiven += static_cast<std::uint64_t>(add);
			}
		}

		// Dressed in what its friend wears and holds (Gear::Dress, given what it lacks: it is this game's own and never
		// saved), its friend's voice ready, its quiver full.
		void Dress(std::uint32_t a_id, Remote& a_remote, RE::Actor* a_actor)
		{
			if (!a_actor->Is3DLoaded()) {
				return;
			}
			std::size_t refused = 0;
			std::size_t instead = 0;
			const auto  looks = Allowed(*a_remote.looks, refused, instead);
			a_remote.wornInstead = instead;
			a_remote.refusedForms = refused;
			a_remote.gear = StandInRules::GearFor(looks);
			const auto dressed = Gear::Dress(a_remote.gear, true, a_actor);
			a_remote.gearMissing = dressed.missing;
			TopUpAmmo(a_remote, a_actor);
			// Its friend's voice, or none when they have none ready; one their game could not name is left as it is.
			a_remote.voiceWanted = looks.voice;
			a_remote.voiceJudged = (looks.unnamed & Protocol::kVoiceUnnamed) == 0;
			if (a_remote.voiceJudged && Gear::SetVoice(a_actor, looks.voice, true)) {
				a_remote.voiceShown = looks.voice;
			}
			a_remote.dressed = true;
			a_remote.checked = false;
			a_remote.nextCheck = Clock::now() + 250ms;  // read back once the equips are done
			// Said when what it wears changed (a hand's change, many a fight, is counted only: dev `actions`).
			if (a_remote.wornLogged != a_remote.looks->worn || refused + dressed.skipped > 0) {
				a_remote.wornLogged = a_remote.looks->worn;
				logs::info("Players: player {}'s stand-in {:08X} dressed: {} put on, {} taken off, {} worn items named; {} unknown here, {} no player could have there, {} of the base game for ones of mods not here", a_id,
					a_remote.standInId, dressed.equipped, dressed.unequipped, a_remote.looks->worn.size(), dressed.skipped, refused, instead);
			}
		}

		// What it holds, read back: dressed again (no sooner than REDRESS_COOL) when it is not what its friend's looks say
		// (the game put the preset's outfit back, a hand it could not fill, an equip that did not take), its damage kept
		// nothing, its quiver full.
		void Check(std::uint32_t a_id, Remote& a_remote, RE::Actor* a_actor, Clock::time_point a_now)
		{
			a_remote.nextCheck = a_now + CHECK_EVERY;
			a_remote.held = Gear::Check(a_remote.gear, a_actor);
			a_remote.wornShown = a_remote.held.matched - (std::min)(a_remote.held.matched, a_remote.wornInstead);
			a_remote.checked = true;
			const auto voice = Gear::VoiceOf(a_actor);
			a_remote.voiceShown = voice ? voice->GetFormID() : 0;
			Neutralise(a_actor);
			TopUpAmmo(a_remote, a_actor);
			// A voice that did not take, or that the game cleared, is drift as a hand is.
			const bool voiceDrifted = StandInRules::VoiceDrifted(a_remote.voiceWanted, !a_remote.voiceJudged, a_remote.voiceShown);
			if ((!a_remote.held.Complete(a_remote.gearMissing) || voiceDrifted) && a_now >= a_remote.redressAfter) {
				a_remote.redressAfter = a_now + REDRESS_COOL;
				a_remote.dressed = false;
				if (a_remote.redressed++ == 0) {
					logs::info("Players: player {}'s stand-in {:08X} does not hold what its friend does ({} short, {} extra, voice {:08X} for {:08X}): dressed again", a_id,
						a_remote.standInId, a_remote.held.Short(), a_remote.held.extra, a_remote.voiceShown, a_remote.voiceWanted);
				}
			}
		}

		// Its weapon, spells or fists drawn or put away as its friend's are, the game's own way (StandInRules::DrawFix):
		// told the moment they part, once it holds what its friend holds, and again if the state went back.
		void FixDraw(std::uint32_t a_id, Remote& a_remote, RE::Actor* a_actor, const Protocol::PlayerState& a_state, Clock::time_point a_now)
		{
			const auto weapon = WeaponOf(a_actor);
			if (!weapon) {
				return;
			}
			const bool wanted = RideRules::ShowsDrawn((a_state.flags & Protocol::kWeaponDrawn) != 0, Riding::GettingOn(a_actor));
			const bool ready = a_remote.dressed && a_remote.checked && a_actor->Is3DLoaded();
			// An equip whose hands' models stay pending holds every draw back (StandInRules::EquipNudge): finished the
			// game's own way.
			const Own own;
			if (const auto load = EquipLoadOf(a_actor); ready && load && a_remote.equipNudge.Due(load->Pending(), a_now)) {
				a_actor->OnItemEquipped(false);
				const auto after = EquipLoadOf(a_actor);
				if (a_remote.equipNudge.nudges <= 3) {
					logs::info("Players: player {}'s stand-in {:08X} had an equip pending (hand loads {}), finished it: now {}; weapon state {}", a_id,
						a_remote.standInId, load->Line(), after ? after->Line() : std::string{ "none" }, std::to_underlying(*weapon));
				}
				return;  // its state read again on the next tick
			}
			using A = StandInRules::DrawFix::Ask;
			const auto ask = a_remote.drawFix.Due(wanted, *weapon, ready, a_now);
			if (ask == A::kNone) {
				return;
			}
			a_actor->DrawWeaponMagicHands(wanted);
			const auto now = WeaponOf(a_actor);
			if (ask == A::kFirst ? a_remote.drawFix.asks <= 2 : a_remote.drawFix.fixes <= 3) {
				logs::info("Players: player {}'s stand-in {:08X} told to {} ({}; its weapon state {} -> {}{})", a_id, a_remote.standInId,
					wanted ? "draw" : "put away", ask == A::kFirst ? "its friend did" : "the last time did not hold", std::to_underlying(*weapon),
					now ? static_cast<int>(std::to_underlying(*now)) : -1,
					ask == A::kAgain ? std::format("; {} times so far", a_remote.drawFix.fixes) : std::string{});
			}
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

	// A part of what mods add to a friend's looks, kept with the rest known of them.
	static void KeepModLook(Remote& remote, const Protocol::ModLookPart& a_part)
	{
		const auto whole = remote.modLooksIn[static_cast<std::size_t>(a_part.kind)].Add(a_part);
		if (!whole) {
			return;
		}
		switch (a_part.kind) {
		case Protocol::ModLookKind::kSliders:
			if (auto sliders = ModLooks::DecodeSliders(*whole)) {
				logs::info("RaceMenu: player {}'s body has {} sliders", a_part.player, sliders->size());
				remote.sliders = std::move(*sliders);
				remote.slidersShown = false;
				remote.slidersAgain = 0;
				remote.modLooksAt = {};
			}
			break;
		case Protocol::ModLookKind::kOverlays:
			if (auto overlays = ModLooks::DecodeOverlays(*whole)) {
				logs::info("RaceMenu: player {}'s skin has {} pictures laid over it", a_part.player, overlays->size());
				remote.overlays = std::move(*overlays);
				remote.overlaysShown = false;
				remote.modLooksAt = {};
			}
			break;
		case Protocol::ModLookKind::kHead:
			if (auto head = ModLooks::DecodeHead(*whole)) {
				logs::info("Face: player {}'s head has the shape of {} parts, {} bytes", a_part.player, head->size(), whole->size());
				remote.head = std::move(*head);
				remote.headShown = false;
				remote.modLooksAt = {};
			}
			break;
		case Protocol::ModLookKind::kBones:
			if (auto bones = ModLooks::DecodeBones(*whole)) {
				logs::info("RaceMenu: player {} has {} changes of bones", a_part.player, bones->size());
				remote.bones = std::move(*bones);
				remote.bonesShown = false;
				remote.modLooksAt = {};
			}
			break;
		case Protocol::ModLookKind::kSkin:
			if (auto skins = ModLooks::DecodeSkins(*whole)) {
				logs::info("RaceMenu: player {}'s skin is drawn with something else on {} sets of slots", a_part.player, skins->size());
				remote.skins = std::move(*skins);
				remote.skinsShown = false;
				remote.modLooksAt = {};
			}
			break;
		case Protocol::ModLookKind::kDyes:
			if (auto dyes = ModLooks::DecodeDyes(*whole)) {
				logs::info("RaceMenu: player {} wears {} dyed pieces", a_part.player, dyes->size());
				remote.dyes = std::move(*dyes);
				remote.modLooksAt = {};
			}
			break;
		case Protocol::ModLookKind::kShapes:
			if (auto shapes = BodyShapes::DecodePrints(*whole)) {
				remote.shapes = std::move(*shapes);
			}
			break;
		case Protocol::ModLookKind::kShapeWanted:
			if (const auto wanted = BodyShapes::DecodeWanted(*whole)) {
				WornShapes::Asked(a_part.player, *wanted);
			}
			break;
		case Protocol::ModLookKind::kShapePlaces:
			if (auto places = BodyShapes::DecodePlaces(*whole)) {
				WornShapes::Came(a_part.player, std::move(*places));
			}
			break;
		}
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

	void SendOutReturned()
	{
		if (!LocalPlayer::InWorld()) {
			return;  // a load is under way, which may be making them now: they stay on the list, and the scan passes over them
		}
		const auto before = lost.All().size();
		const auto returned = lost.Returned(LookAtLost);
		for (const auto id : returned) {
			if (const auto actor = RE::TESForm::LookupByID<RE::Actor>(id)) {
				if (NpcSync::TakeUp(actor)) {
					continue;  // it shows its friend's spawn again
				}
				++lostBack;
				logs::info("Players: old {} {:08X} came back with its cell: sent out ({} so far)", IsStandInBase(actor->GetObjectReference()) ? "stand-in" : "copy of an NPC", id, lostBack);
				SendOut(actor, Clock::now(), bareIds.Contains(id));
			}
		}
		if (lost.All().size() != before) {
			NoteBare();  // last: one sent out is still bare, should it go with its cell once more
		}
	}

	void TendGraveyard()
	{
		CellLists::Tick();  // first: what is attached now, and since when
		TakeFlagsOff();  // the save is written by the next frame: what stayed through it loses the temporary flag first
		RaceMenu::AfterSave();  // ... and has its looks from mods with RaceMenu again
		RaceMenu::Tend();
		KeepDetachedOut(false);
		EngineDelete::Tick();
		Tend(false);
	}

	void ReplacedLooksGo()
	{
		for (auto& grave : graveyard) {
			LooksGo(grave, grave.actor.get().get());
		}
		// And a figure's in our opening, which is no stand-in of theirs either.
		for (auto& [id, figure] : figures) {
			if (const auto actor = figure.standIn.get(); actor && figure.standInId != 0 && actor->GetFormID() == figure.standInId) {
				RaceMenu::Forget(actor.get());
			}
		}
	}

	bool DisableQueued()
	{
		return std::ranges::any_of(graveyard, [](const Grave& a_grave) {
			const auto actor = a_grave.actor.get();
			return !a_grave.deleted && actor && actor->GetFormID() == a_grave.id &&
			       Retire::DisableQueued({ .has3D = actor->Is3DLoaded(), .sinceDisabled = a_grave.disabledAt ? std::optional{ Clock::now() - *a_grave.disabledAt } : std::nullopt });
		});
	}

	void ForgetStandIns()
	{
		TakeFlagsOff();  // before anything is handed to the load: no form of ours keeps the temporary flag into it
		KeepDetachedOut(true);
		drive.Clear();
		ActorEngine::Clear();
		RaceMenu::ForgetAll();
		Face::ForgetCopies();  // a load may free the copies made before it: new ones are made
		std::scoped_lock l{ lock };
		const auto forget = [](Remote& remote) {
			remote.standIn = {};
			remote.standInId = 0;
			remote.body = {};
			remote.handBack = {};
			remote.copy = nullptr;
			remote.faceShown = 0;
			remote.faceTried = 0;
			remote.watch = {};
			remote.slidersShown = remote.overlaysShown = remote.headShown = remote.bonesShown = remote.skinsShown = false;
			remote.dressed = false;
			remote.shown = {};
			remote.buffer.Clear();  // the states before the load are of another moment
		};
		for (auto& [id, remote] : players) {
			forget(remote);
		}
		for (auto& [id, figure] : figures) {
			forget(figure);
		}
		walkers.clear();
		byActor.clear();
		// Those on their way out go with the world too: the load lets go of every reference this game placed.
		retiring.clear();
		ghosts.clear();
		graveyard.clear();
		EngineDelete::Forget();
		CellLists::Forget();
		{
			std::scoped_lock h{ heardLock };
			heardBy.clear();
		}
		{
			std::scoped_lock held{ drawnLock };
			drawnIds.Clear();
		}
		bareIds.Assign({});
		lost.Clear();  // the loaded save's own are named by its co-save (AfterLoad)
		CountWatched();
	}

	void AfterSave()
	{
		TakeFlagsOff();
	}

	void BeforeSave()
	{
		takenForSave.clear();
		TakeFlagsOff();  // a flag an earlier save left (no frame ran since) comes off first
		keptLastSave = 0;
		std::size_t taken = 0;
		std::size_t kept = 0;
		for (auto& [id, remote] : players) {
			if (remote.standInId == 0) {
				continue;
			}
			// One standing in a cell stays where it is, drawn, kept out of the save all the same (ThroughSave.h): taken out
			// and placed anew, the friend vanished at every save. One still loading its 3D stays too and finishes after.
			const auto       actor = remote.standIn.get();
			const bool       there = actor && actor->GetFormID() == remote.standInId && !actor->IsDeleted();
			const ThroughSave::StandIn facts{
				.there = there,
				.disabled = there && actor->IsDisabled(),
				.anchored = there && actor->GetParentCell() != nullptr,
				.seated = there && Furniture::Held(actor.get()),
				.riding = there && (Riding::Seated(actor.get()) || Riding::Boarding(actor.get())),
			};
			if (ThroughSave::Stays(facts)) {
				const auto base = actor->GetObjectReference();
				// The stand-in first, then the copy of its preset it stands on (its friend's face), so the save names neither.
				if (KeepOutOfSave(actor.get()) && (!Face::PresetOf(base) || KeepOutOfSave(base))) {
					++kept;
					++keptLastSave;
					++keptThroughSaves;
					// Named in the co-save all the same: should a save ever hold it, a load of that save removes it.
					takenForSave.push_back({ actor->GetFormID(), Face::PresetOf(base) ? Face::PresetOf(base)->GetFormID() : (base ? base->GetFormID() : 0) });
					logs::info("Players: player {}'s stand-in {:08X} stays in the world through the save, kept out of it", id, remote.standInId);
					continue;
				}
			}
			++notKeptForSave;
			logs::info("Players: player {}'s stand-in {:08X} is taken out for the save (there={} disabled={} in a cell={} seated={} riding={})", id, remote.standInId, facts.there,
				facts.disabled, facts.anchored, facts.seated, facts.riding);
			TakeAway(id, remote, "a save is written");
			++taken;
		}
		// The figures in our opening, which the game saves in by itself: they stay, kept out of the save, or go.
		std::vector<std::pair<RE::Actor*, RE::FormID>> standing;
		{
			std::scoped_lock l{ lock };
			standing.assign(ghosts.begin(), ghosts.end());
		}
		for (const auto& [pointer, id] : standing) {
			const auto actor = RE::TESForm::LookupByID<RE::Actor>(id);
			if (!actor || actor != pointer || actor->IsDeleted()) {
				continue;
			}
			const auto base = actor->GetObjectReference();
			// It first, then the copy of its preset it stands on, as a stand-in: the save names neither.
			const auto preset = Face::PresetOf(base);
			if (KeepOutOfSave(actor) && (!preset || KeepOutOfSave(base))) {
				takenForSave.push_back({ id, preset ? preset->GetFormID() : (base ? base->GetFormID() : 0) });
				logs::info("Opening: figure {:08X} stays through the save, kept out of it", id);
			} else {
				SendOut(actor, {});
				++taken;
			}
		}
		// A friend's horse that our player has (docs/DESIGN.md, "Your own horse") stays under them, kept out of the save: a load that
		// finds no mount there has them on foot. The last resort asks our player off it, as for any copy.
		if (const auto horse = NpcSync::Borrowed()) {
			const auto base = horse->GetObjectReference();
			if (KeepOutOfSave(horse.get())) {
				takenForSave.push_back({ horse->GetFormID(), base ? base->GetFormID() : 0 });
				logs::info("Players: the friend's horse {:08X} our player has stays through the save, kept out of it", horse->GetFormID());
			} else {
				SendOut(horse.get(), {});
				++taken;
			}
		}
		// And any other placed preset actor (one an earlier save brought back that a sweep missed): none is saved.
		for (const auto actor : SweepWanted() ? PresetActors() : std::vector<RE::Actor*>{}) {
			if (!actor->IsDisabled() && !InGraveyard(actor->GetFormID()) && !throughSave.Has(actor)) {
				SendOut(actor, {});
				++taken;
			}
		}
		RaceMenu::BeforeSave();  // those that stay: RaceMenu writes what it holds of any actor into its own co-save
		// Each taken out is disabled now, and kept out of the save while it goes; none is deleted in the same frame
		// (Retire.h: that crashed both games). Those disabled a while ago are deleted now; the others a second after the
		// save, and the co-save names them all, so a load of this save removes any it kept.
		Tend(true);
		// And those put by with an unloaded cell: the save keeps them there, and they would come back with it.
		if (const auto left = Retire::NameWithLost(takenForSave, lost.All()); left > 0) {
			logs::warn("Save: {} placed actor(s) too many for the co-save's list of {}: a load of this save may bring them back", left, Retire::SAVED_MOST);
		}
		if (taken > 0 || !takenForSave.empty() || !players.empty()) {
			logs::info("Save: {} stand-in(s) stay in the world through the save, kept out of it; {} taken out (placed again after); {} named in the co-save; {} form(s) with the temporary flag until the next frame",
				kept, taken, takenForSave.size(), throughSave.Size());
		}
	}

	void WriteCoSave(SKSE::SerializationInterface* a_intf)
	{
		if (takenForSave.empty()) {
			return;
		}
		if (!a_intf->OpenRecord(COSAVE_STANDINS, COSAVE_STANDINS_VERSION)) {
			logs::warn("Co-save: could not open the stand-ins record");
			GameThread::SaveFailed();
			return;
		}
		// Version 2: the count, then each actor's form id and its base's.
		const auto count = static_cast<std::uint32_t>(takenForSave.size());
		a_intf->WriteRecordData(&count, sizeof(count));
		for (const auto& taken : takenForSave) {
			a_intf->WriteRecordData(&taken.id, sizeof(taken.id));
			a_intf->WriteRecordData(&taken.base, sizeof(taken.base));
		}
		logs::info("Co-save: {} placed actor id(s) written (stand-ins, copies of spawns), to be removed should a load bring any back", count);
		takenForSave.clear();
	}

	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		namedByLoad.clear();
		coSaveRecord = true;
		// Version 1 (before NPC copies): the ids alone, all stand-ins. Version 2: id and base, each.
		const std::uint32_t each = a_version == 1 ? sizeof(RE::FormID) : 2 * sizeof(RE::FormID);
		std::uint32_t       count = 0;
		if ((a_version != 1 && a_version != COSAVE_STANDINS_VERSION) || a_length < sizeof(count) || a_intf->ReadRecordData(&count, sizeof(count)) != sizeof(count) ||
			count > Retire::SAVED_MOST || a_length != sizeof(count) + count * each) {
			logs::warn("Co-save: a stand-ins record that can't be read (version {}, {} bytes); the load's sweep still runs", a_version, a_length);
			return;
		}
		for (std::uint32_t i = 0; i < count; ++i) {
			Taken taken;
			if (a_intf->ReadRecordData(&taken.id, sizeof(taken.id)) != sizeof(taken.id) ||
				(a_version != 1 && a_intf->ReadRecordData(&taken.base, sizeof(taken.base)) != sizeof(taken.base))) {
				logs::warn("Co-save: the stand-ins record ended after {} of {} actors; the load's sweep still runs", i, count);
				break;
			}
			namedByLoad.push_back(taken);
		}
		logs::info("Co-save: this save was written with {} placed actor(s) taken out", count);
	}

	void AfterLoad()
	{
		std::size_t named = 0;
		// Backwards: the save names those put by the newest first, and past Lost::MOST the first remembered is the one forgotten.
		for (const auto& taken : std::views::reverse(namedByLoad)) {
			// Only an actor of the base it was placed from (a record of version 1: any preset base): the save's form ids
			// are its own, and one this game placed holds the id it was saved with.
			const auto actor = RE::TESForm::LookupByID<RE::Actor>(taken.id);
			const auto base = actor ? actor->GetObjectReference() : nullptr;
			const bool ours = IsBodyBase(base, taken.base);
			if (ours && !actor->IsDeleted()) {
				SendOut(actor, {});
				++named;
			} else if (!actor) {
				Remember(taken.id, taken.base);  // in no loaded cell, if the save kept it at all: sent out when its cell loads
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

	void HookMagic(RE::Actor* a_character)
	{
		if (a_character && !a_character->IsPlayerRef()) {
			HookCharacterMagic(a_character);
		}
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

	bool IsFigureId(RE::FormID a_id)
	{
		return ghostIds.Contains(a_id);
	}

	bool GhostsReady()
	{
		return hooked && havokHooked && prepareHooked;
	}

	static RE::Actor* PutGhost(RE::TESNPC* base, const RE::NiPoint3& a_at, float a_heading)
	{
		ActionLog::Did("place a figure of", base);
		placingGhost.store(base, std::memory_order_release);
		const auto placed = CellLists::PlaceActor(base);
		const auto actor = placed.get();
		if (actor) {
			std::scoped_lock l{ lock };
			ghosts[actor] = actor->GetFormID();
			CountWatched();
		}
		placingGhost.store(nullptr, std::memory_order_release);  // by its id from here on
		if (!actor) {
			logs::warn("Opening: the game placed no figure");
			return nullptr;
		}
		lost.Forget(actor->GetFormID());
		NoteBare();
		if (*reinterpret_cast<std::uintptr_t*>(actor) != characterVtable) {
			logs::warn("Opening: the figure {:08X} is not a Character; taken away", actor->GetFormID());
			GhostGoes(actor->GetFormID(), actor, base->GetFormID(), Clock::now());
			return nullptr;
		}
		actor->SetPosition(Numbers::Point(a_at, actor->GetPosition(), "a figure's place"), true);  // engine-direct: the game's own placing, +6770A0
		ActorEngine::NotePlaced(actor);
		actor->SetHeading(Numbers::Angle(a_heading, actor->GetAngleZ(), "a figure's heading"));
		BlockActivation(actor);
		Neutralise(actor);
		HookCharacterMagic(actor);
		placedThisRun = true;
		return actor;
	}

	RE::Actor* PlaceGhost(RE::FormID a_race, bool a_female, const RE::NiPoint3& a_at, float a_heading)
	{
		auto base = BaseFor(a_race, a_female);
		base = base ? base : BaseFor(NORD_RACE, a_female);  // a race with no preset, or one this game lacks: a person rather than nobody
		return GhostsReady() && base ? PutGhost(base, a_at, a_heading) : nullptr;
	}

	bool FiguresReady()
	{
		return GhostsReady() && blowsHooked;
	}

	static Remote& FigureOf(std::uint32_t a_playerId)
	{
		if (const auto it = figures.find(a_playerId); it != figures.end()) {
			return it->second;
		}
		std::scoped_lock l{ lock };
		return figures[a_playerId];
	}

	void FigureMoved(std::uint32_t a_playerId, const Protocol::PlayerState& a_state)
	{
		auto&            figure = FigureOf(a_playerId);
		std::scoped_lock l{ lock };
		(void)figure.buffer.Push(a_state, Clock::now());
	}

	bool FigureLooked(std::uint32_t a_playerId, const Protocol::PlayerLooks& a_looks)
	{
		auto& figure = FigureOf(a_playerId);
		auto  looks = a_looks;
		figure.shownAs = StandInRules::BodyFor(RaceFactsOf(a_looks.race, a_looks.female), figure.shownAs, NORD_RACE);
		looks.race = figure.shownAs->race;
		const auto change = figure.looks ? StandInRules::Compare(*figure.looks, looks) : StandInRules::Change::kRemake;
		figure.looks = looks;
		figure.dressed = figure.dressed && change == StandInRules::Change::kSame;
		return figure.standInId == 0 || change != StandInRules::Change::kRemake;
	}

	void FigureFaced(std::uint32_t a_playerId, const Protocol::PlayerFace& a_face)
	{
		if (a_face.race != 0) {
			if (const auto body = StandInRules::BodyOf(RaceFactsOf(a_face.race, a_face.female), NORD_RACE); !body || body->beast) {
				return;
			}
		}
		FigureOf(a_playerId).face = a_face;  // one that stands already is placed again with it (TendFigure)
	}

	void FigureModLooked(std::uint32_t a_playerId, const Protocol::ModLookPart& a_part)
	{
		// The shapes of what is worn are asked for and answered in the shared world alone.
		if (a_part.kind != Protocol::ModLookKind::kShapes && a_part.kind != Protocol::ModLookKind::kShapeWanted && a_part.kind != Protocol::ModLookKind::kShapePlaces) {
			KeepModLook(FigureOf(a_playerId), a_part);
		}
	}

	void FigureActed(std::uint32_t a_playerId, const std::vector<Protocol::PlayerAction>& a_actions)
	{
		auto&            figure = FigureOf(a_playerId);
		const auto       now = Clock::now();
		std::scoped_lock l{ lock };
		if (figure.standInId == 0) {
			return;
		}
		for (const auto& action : a_actions) {
			if (GhostRules::Plays(action.event, action.stagger.has_value())) {
				figure.actions.Push(NpcRules::Event{ action.event, std::nullopt }, action.sentMs ? figure.buffer.sender.At(action.sentMs) : std::nullopt, now);
			}
		}
	}

	RE::Actor* PlaceFigure(std::uint32_t a_playerId, const Protocol::PlayerState& a_at)
	{
		auto& figure = FigureOf(a_playerId);
		if (!FiguresReady() || !figure.looks) {
			return nullptr;
		}
		const auto preset = BaseFor(figure.shownAs ? figure.shownAs->preset : NORD_RACE, figure.looks->female);
		if (!preset) {
			return nullptr;
		}
		const auto base = BaseWithFace(a_playerId, figure, preset);
		const auto actor = PutGhost(base, { a_at.x, a_at.y, a_at.z }, a_at.heading);
		if (!actor) {
			return nullptr;
		}
		Stands(figure, actor, preset, base);
		std::scoped_lock l{ lock };
		figure.standInId = actor->GetFormID();
		figure.shown = {};
		figure.actions.Clear();
		walkers[actor] = a_playerId;
		return actor;
	}

	bool TendFigure(std::uint32_t a_playerId, RE::Actor* a_actor)
	{
		auto& figure = FigureOf(a_playerId);
		if (figure.standInId == 0 || figure.standInId != a_actor->GetFormID() || !figure.looks) {
			return false;
		}
		const auto                          now = Clock::now();
		std::optional<StateBuffer::Sampled> sample;
		{
			std::scoped_lock l{ lock };
			figure.buffer.Frame(now);
			sample = figure.buffer.Sample(now);
		}
		RepairOursIfGone(now);
		if (FaceStep(a_playerId, figure, a_actor, now, [](std::string_view) {})) {
			return false;
		}
		if (!a_actor->Is3DLoaded()) {
			return true;
		}
		if (!IsBeast(figure)) {
			ModLooksStep(a_playerId, figure, a_actor, now);
		}
		if (!figure.dressed) {
			Dress(a_playerId, figure, a_actor);
		} else if (now >= figure.nextCheck) {
			Check(a_playerId, figure, a_actor, now);
		}
		KeepFull(a_actor);
		if (sample) {
			FixDraw(a_playerId, figure, a_actor, sample->state, now);
		}
		return true;
	}

	void ForgetFigure(std::uint32_t a_playerId)
	{
		std::scoped_lock l{ lock };
		figures.erase(a_playerId);
	}

	void Fade(RE::Actor* a_actor, float a_alpha)
	{
		// As Papyrus' SetAlpha does it (+A02200): the actor's own share of its alpha, then the engine reckons the whole anew.
		const auto process = a_actor->GetActorRuntimeData().currentProcess;
		if (process && process->middleHigh) {
			process->middleHigh->alphaMult = Numbers::Or((std::clamp)(a_alpha, 0.0f, 1.0f), 1.0f, "a figure's alpha");  // engine-direct: the function Papyrus' own is made of is this one write, +7270D0
			a_actor->UpdateAlpha();
		}
	}

	bool IsSeen(std::uint32_t a_playerId)
	{
		const auto it = players.find(a_playerId);
		const auto actor = it != players.end() ? it->second.standIn.get() : nullptr;
		const auto process = actor ? actor->GetActorRuntimeData().currentProcess : nullptr;
		return actor && Retire::NextSeen({
							.has3D = actor->Is3DLoaded(),
							.dressed = it->second.dressed,
							.process = process && process->high,
							.fadingIn = FadingIn(actor.get()),
						});
	}

	std::string DescribeWalk(std::uint32_t a_playerId, RE::Actor* a_actor)
	{
		if (!a_actor) {
			return "walk=none";
		}
		std::string out;
		for (const auto name : { "Speed", "Direction" }) {
			float v = 0.0f;
			out += std::format(" graph{}={}", name, a_actor->GetGraphVariableFloat(Name(name), v) ? std::format("{:.2f}", v) : "none");
		}
		for (const auto name : { "bAnimationDriven", "IsSneaking", "IsSprinting", "bInJumpState" }) {
			bool v = false;
			out += std::format(" {}={}", name, a_actor->GetGraphVariableBool(Name(name), v) ? (v ? "1" : "0") : "none");
		}
		const auto       weapon = WeaponOf(a_actor);
		std::scoped_lock l{ lock };
		const auto       it = figures.find(a_playerId);
		return it == figures.end() ? "walk=none" + out :
		                             std::format("walk=1 moved={} face={} worn={}/{} weapon={} acted={} blowsRefused={}", it->second.drawn, FaceRules::FitName(it->second.fit), it->second.wornShown,
										 it->second.looks ? it->second.looks->worn.size() : 0, weapon ? static_cast<int>(std::to_underlying(*weapon)) : -1, it->second.played.Total(), blowsRefused.load()) + out;
	}

	void GhostGoes(RE::FormID a_id, RE::Actor* a_actor, RE::FormID a_base, std::chrono::steady_clock::time_point a_placedAt)
	{
		{
			std::scoped_lock held{ drawnLock };
			drawnIds.Gone(a_id);
		}
		{
			std::scoped_lock l{ lock };
			std::erase_if(ghosts, [&](const auto& a_ghost) { return a_ghost.second == a_id; });
			for (auto it = walkers.begin(); it != walkers.end();) {
				const auto figure = figures.find(it->second);
				if (figure == figures.end() || figure->second.standInId != a_id) {
					++it;
					continue;
				}
				figure->second.standInId = 0;
				figure->second.shown = {};
				figure->second.actions.Clear();
				StandsNoMore(figure->second);
				it = walkers.erase(it);
			}
			if (a_actor) {
				ghostsOut.insert(a_id);  // no body on its way out either
			} else {
				CountWatched();
			}
		}
		if (a_actor) {
			drive.Erase(a_actor);
			RaceMenu::Forget(a_actor);
			SendOut(a_actor, a_placedAt);
		} else {
			const auto preset = Face::PresetOf(RE::TESForm::LookupByID<RE::TESNPC>(a_base));
			PutBy(a_id, preset ? preset->GetFormID() : a_base, false);  // its cell's changes may have it: it would come back with the cell
		}
	}

	std::uint64_t PhysicsRefused()
	{
		return havokRefused.load(std::memory_order_relaxed);
	}

	bool IsStandInId(RE::FormID a_id)
	{
		return watched.load(std::memory_order_relaxed) != 0 && watchedIds.Contains(a_id);
	}

	bool AnyStandIn()
	{
		return watched.load(std::memory_order_relaxed) != 0;
	}

	std::string Peace()
	{
		// What each stand-in's game objects say, read before the lock (the engine's own reads).
		struct Read
		{
			int        ghost = -1;         // the engine's Actor::IsGhost
			int        processGhost = -1;  // the flag StandInPeace keeps on, in its process's cached values (-1: no process)
			int        inCombat = -1;
			RE::FormID target = 0;  // its own combat target (none expected: it picks none)
			RE::FormID crime = 0;   // its crime faction (its preset's)
			float      health = -1.0f;  // its health now and at most (kept full: KeepFull, the health damage hook)
			float      healthMax = -1.0f;
			int        dead = -1;
			int        bleedout = -1;  // kneeling (an essential actor brought down)
		};
		std::unordered_map<std::uint32_t, Read> reads;
		for (const auto& [id, remote] : players) {
			if (const auto actor = remote.standIn.get(); actor && actor->GetFormID() == remote.standInId) {
				const auto process = actor->GetActorRuntimeData().currentProcess;
				const auto cached = process ? process->cachedValues : nullptr;
				const auto target = actor->GetActorRuntimeData().currentCombatTarget.get();
				const auto crime = actor->GetCrimeFaction();
				const auto values = actor->AsActorValueOwner();
				const auto state = actor->AsActorState();
				reads[id] = { actor->IsGhost() ? 1 : 0, cached ? (cached->flags.all(RE::CachedValues::Flags::kActorIsGhost) ? 1 : 0) : -1, actor->IsInCombat() ? 1 : 0,
					target ? target->GetFormID() : 0u, crime ? crime->GetFormID() : 0u, values ? values->GetActorValue(RE::ActorValue::kHealth) : -1.0f,
					actor->GetActorValueMax(RE::ActorValue::kHealth), actor->IsDead() ? 1 : 0, state ? (state->IsBleedingOut() ? 1 : 0) : -1 };
			}
		}
		std::scoped_lock l{ lock };
		std::string      out = std::format(" ourHitsElsewhere={} lastHitElsewhere={:08X} alliesSpared={} allyBlowsSpared={} friendsHelped={} friendsHurt={}", ourHitsElsewhere, lastHitElsewhere,
			alliesSpared.load(), allyBlowsSpared.load(), friendsHelped.load(), friendsHurt.load());
		for (const auto& [id, remote] : players) {
			const auto read = reads.contains(id) ? reads[id] : Read{};
			out += std::format(" | standin player={} id={:08X} ghost={} processGhost={} inCombat={} combatTarget={:08X} crimeFaction={:08X} hp={:.1f} hpMax={:.1f} dead={}"
							   " bleedout={} hitsOn={} woundsOn={} healthBack={:.1f} magicOn={} blows={} magicRefused={} fell={} fellWaits={} lastFall={}",
				id, remote.standInId, read.ghost, read.processGhost, read.inCombat, read.target, read.crime, read.health, read.healthMax, read.dead, read.bleedout,
				remote.hitsOn, remote.woundsOn, remote.healthBack, remote.magicOnRefused, remote.blows, remote.magicRefused, remote.falls.total, remote.falls.waits,
				StandInRules::FallName(remote.lastFall));
		}
		return out;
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

	// Actor::Update ends so (Skyrim SE 1.7.104): while the weapon state is kWantToDraw or kWantToSheathe it calls
	// DrawWeaponMagicHands again with that wish. UpdateNoAI, all a stand-in or a copy gets, does not. A stand-in is told its
	// friend's wish instead (StandInRules::FinishWish).
	bool FinishDraw(RE::Actor* a_actor, std::optional<bool> a_friendDrawn)
	{
		const Own own;
		const auto weapon = WeaponOf(a_actor);
		const auto again = weapon ? StandInRules::FinishWish(*weapon, a_friendDrawn) : std::nullopt;
		if (!again) {
			return false;
		}
		a_actor->DrawWeaponMagicHands(*again);
		return true;
	}

	std::optional<bool> FriendDrawn(RE::FormID a_id)
	{
		if (!IsStandInId(a_id)) {
			return std::nullopt;
		}
		std::scoped_lock l{ drawnLock };
		return drawnIds.Has(a_id);
	}

	void TraceEvent(RE::TESObjectREFR* a_ref, const char* a_event, bool a_taken)
	{
		if (a_event && a_ref && IsStandInId(a_ref->GetFormID())) {
			NoteHeard(a_ref->GetFormID(), a_event, a_taken ? "" : "(turned away)");
		}
		if (!a_event || !a_ref || a_ref->GetFormID() < 0xFF000000 || traceLines.load(std::memory_order_relaxed) >= TRACE_MAX || !Watching()) {
			return;
		}
		const auto actor = a_ref->As<RE::Actor>();
		if (!actor || actor == RE::PlayerCharacter::GetSingleton() || !IsStandInBase(actor->GetObjectReference())) {
			return;
		}
		std::string lower{ a_event };
		std::ranges::transform(lower, lower.begin(), [](unsigned char a_c) { return static_cast<char>(std::tolower(a_c)); });
		constexpr std::array words{ "weap", "equip", "sheath", "draw", "attack", "cast", "block", "bash", "bow", "magic", "idle", "stagger", "interrupt" };
		if (std::ranges::none_of(words, [&](std::string_view a_w) { return lower.contains(a_w); })) {
			return;
		}
		++traceLines;
		const auto weapon = WeaponOf(actor);
		logs::info("Players: trace stand-in {:08X} graph event {} {} by {} (weapon state {}, thread {})", actor->GetFormID(), a_event, a_taken ? "taken" : "turned away",
			ownCalls > 0 ? "us" : "the game", weapon ? static_cast<int>(std::to_underlying(*weapon)) : -1, GetCurrentThreadId());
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

	bool HoldsOffSheathe(RE::TESObjectREFR* a_ref, const char* a_event)
	{
		if (!a_event || !a_ref || ownCalls > 0 || a_ref->GetFormID() < 0xFF000000 || !StandInRules::HoldsOffSheathe(a_event, false, true)) {
			return false;
		}
		std::scoped_lock l{ drawnLock };
		if (!drawnIds.Has(a_ref->GetFormID())) {
			return false;
		}
		if (heldOff.fetch_add(1, std::memory_order_relaxed) < 3) {
			logs::info("Players: stand-in {:08X}: the game's {} turned away, its friend has it out", a_ref->GetFormID(), a_event);
		}
		return true;
	}

	void TraceState(RE::Actor* a_actor)
	{
		static std::mutex                     traceLock;
		static std::unordered_map<RE::FormID, int> last;
		const auto                            weapon = WeaponOf(a_actor);
		const int                             now = weapon ? static_cast<int>(std::to_underlying(*weapon)) : -1;
		if (traceLines.load(std::memory_order_relaxed) >= TRACE_MAX) {
			return;
		}
		std::scoped_lock l{ traceLock };
		const auto [it, added] = last.try_emplace(a_actor->GetFormID(), now);
		if (!added && it->second != now) {
			++traceLines;
			logs::info("Players: trace stand-in {:08X} weapon state {} -> {} (thread {})", a_actor->GetFormID(), it->second, now, GetCurrentThreadId());
			it->second = now;
		}
	}

	void TakeOut(RE::Actor* a_actor, std::chrono::steady_clock::time_point a_placedAt, bool a_bare)
	{
		LootSync::ShutMenuOn(a_actor->GetFormID());
		drive.Erase(a_actor);
		SendOut(a_actor, a_placedAt, a_bare);
	}

	void PutBy(RE::FormID a_id, RE::FormID a_base, bool a_bare)
	{
		if (a_base != 0) {
			Remember(a_id, a_base, a_bare);
		}
	}

	void NotPutBy(RE::FormID a_id)
	{
		lost.Forget(a_id);
		NoteBare();
	}

	bool MadeAgainBare(RE::FormID a_id)
	{
		return bareIds.Contains(a_id);
	}

	bool IsPutBy(RE::FormID a_id)
	{
		return lost.Has(a_id);
	}

	std::string DescribeHeads()
	{
		std::string out;
		for (const auto& [id, remote] : players) {
			const auto actor = remote.standIn.get();
			out += std::format(" | player={} headSent={} headShown={}", id, remote.head ? remote.head->size() : 0, remote.headShown ? 1 : 0);
			if (actor && remote.head) {
				out += " " + HeadShape::Compare(actor.get(), *remote.head);
			}
		}
		return out;
	}

	std::string Describe()
	{
		strideUntil = Clock::now() + 30s;
		std::size_t disabled = 0;
		std::size_t deleted = 0;
		std::size_t held = 0;  // not deleted, its cell detached: out of sight until the game takes it with the cell
		for (const auto& grave : graveyard) {
			disabled += grave.disabledAt && !grave.deleted ? 1 : 0;
			deleted += grave.deleted ? 1 : 0;  // marked only (EngineDelete::Done::kMarked)
			held += !grave.deleted && grave.heldNow ? 1 : 0;
		}
		// Given to the game and not freed yet: still in memory, though out of the books here.
		const auto unfreed = EngineDelete::Waiting(EngineDelete::Kind::kActor);
		std::string out = std::format("players={} standins={} leaving={} (disabled={} deleted={} held={}) lost={} (back={}) driven speed={} direction={} pitch={} flight={} channels={} posesKept={} drivenKept={} drivenKeptCopies={} freed={} retold={} jumps={} jumpsRefused={} from={} travelTaken={} travelCapped={} recelled={} recelledMounts={} no3dTaken={} keptThroughSave={} keptLastSave={} notKeptForSave={} savingFlags={} flagsTakenOff={} keptInRide={} detachedKept={} detachedNow={} detachedBack={} detachedGone={} {}",
			players.size(), standIns.load(), graveyard.size() + unfreed, disabled, deleted + unfreed, held, lost.All().size(), lostBack, speedsDriven.load(), directionsDriven.load(), pitchesDriven.load(), flightDriven.load(), drive.Size(), posesKept.load(), drivenKept.load(), drivenKeptCopies.load(), freed.load(), retold.load(), jumpsMade.load(), jumpsRefused.load(), eventsFromTick ? "tick" : "hook", travelTaken, travelCapped,
			recelled, recelledMounts, no3dTaken, keptThroughSaves, keptLastSave, notKeptForSave, throughSave.Size(), flagsTakenOff, keptInRide, detachedKept, detached.Size(), detachedBack, detachedGone, ActorEngine::Describe());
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
			// Where it looks: its friend's pitch as drawn (degrees, up positive), its graph's Pitch (the channel's value,
			// PitchPoll) and its graph's bHeadTracking (the LookAt channel: the engine's own head tracking, not driven).
			bool       tracking = false;
			const bool hasTracking = actor && actor->GetGraphVariableBool(Name("bHeadTracking"), tracking);
			const auto look = std::format(" sentPitch={} graphPitch={} lookAt={}", remote.hasDrawn ? std::to_string(remote.lastDrawn.pitch) : "none",
				graphFloat("Pitch", "{:.1f}"), hasTracking ? (tracking ? "1" : "0") : "none");
			out += std::format(" | player {} standin={:08X} placed={} dressed={} at={} target={} graphSpeed={} graphDir={} graphSampled={} shown={}{}{}{}{} stride={} drawn={} refused={}{} taken={} states={} newest={} dist={}",
				id, remote.standInId, remote.placed, remote.dressed ? 1 : 0, at,
				remote.hasDrawn ? std::format("({:.0f},{:.0f},{:.0f}) speed={:.0f} dir={:.3f} flags={:#04x}", remote.lastDrawn.x, remote.lastDrawn.y, remote.lastDrawn.z, remote.lastDrawn.speed,
					Protocol::UnpackDirection(remote.lastDrawn.direction), remote.lastDrawn.flags) : "none",
				graphFloat("Speed", "{:.0f}"), graphFloat("Direction", "{:.3f}"), graphFloat("SpeedSampled", "{:.0f}"), remote.shown.moving ? "m" : "-", remote.shown.sneaking ? "s" : "-", remote.shown.sprinting ? "r" : "-",
				remote.shown.inAir ? "j" : "-", remote.shown.swimming ? "w" : "-", remote.stride.Read(Clock::now()), remote.drawn, remote.refusedEvents, remote.lastRefused.empty() ? "" : " last=" + remote.lastRefused, remote.takenEvents,
				remote.buffer.snapshots.size(),
				newest ? std::format("({:.0f},{:.0f},{:.0f}) in {:08X}", newest->x, newest->y, newest->z, newest->cell ? newest->cell : newest->worldspace) : "none",
				here && newest ? std::format("{:.0f}", SameSpace(*here, *newest) ? Distance(*here, *newest) : -1.0f) : "?");
			// Whose name the stand-in shows (never the name itself: friend = its player's, base = its preset's own),
			// and whether this game's crosshair is on it (the rig's activation check).
			std::string_view named = "none";
			bool             aimed = false;
			// And whether the game would offer it talk (talk=1: its "Talk" prompt; CanTalkToPlayer, as +686770 reads it)
			// and whether its activation is blocked (blocked=1), the rig's check that a friend is no NPC to talk to.
			int talk = -1;
			int blocked = -1;
			if (actor) {
				talk = actor->CanTalkToPlayer() ? 1 : 0;
				const auto flags = actor->extraList.GetByType<RE::ExtraFlags>();
				blocked = flags && flags->flags.all(RE::ExtraFlags::Flag::kBlockActivate, RE::ExtraFlags::Flag::kBlockPlayerActivate) ? 1 : 0;
				const auto shown = actor->GetDisplayFullName();
				const auto baseName = remote.base ? remote.base->GetName() : nullptr;
				const std::string_view text = shown ? shown : "";
				named = text.empty() ? "empty" : (!remote.name.empty() && (text == remote.name || text == remote.tagShown)) ? "friend" : (baseName && text == baseName) ? "base" : "other";
				if (const auto pick = RE::CrosshairPickData::GetSingleton()) {
					aimed = pick->GetActiveTarget().get().get() == actor.get();
				}
			}
			// Its cell against the one under it (outside: in=1 when they are the same; the rig's check that none is left behind).
			std::string cellNote = "none";
			if (const auto cell = actor ? actor->GetParentCell() : nullptr) {
				const auto tes = RE::TES::GetSingleton();
				const auto under = cell->IsInteriorCell() || !tes ? cell : tes->GetCell(actor->GetPosition());
				cellNote = std::format("{:08X}(in={})", cell->GetFormID(), under == cell ? 1 : 0);
			}
			// What it wears: how many of the items its friend's game named it was dressed in, their form IDs in this game as
			// the looks named them (wornIds), and the armor the stand-in really has on (equippedIds: what the rig checks).
			std::string wornIds;
			if (remote.looks) {
				for (const auto& [item, slots, kind] : remote.looks->worn) {
					wornIds += std::format("{}{:08X}", wornIds.empty() ? "" : ",", item);
				}
			}
			const auto on = equipped.find(id);
			// silent=1: the engine makes it no line of its own (DialogueItemHook); hushed: lines refused, all stand-ins.
			out += std::format(" why={} cell={} named={} aimed={} talk={} blocked={} silent={} hushed={} race={:08X} worn={}/{} wornIds={} equippedIds={}", SpaceRules::WhyName(remote.why), cellNote, named, aimed ? 1 : 0,
				talk < 0 ? "none" : std::to_string(talk), blocked < 0 ? "none" : std::to_string(blocked), talk < 0 ? "none" : (silenced.load() ? "1" : "0"), linesHushed.load(), remote.looks ? remote.looks->race : 0u, remote.wornShown,
				remote.looks ? remote.looks->worn.size() : 0u, wornIds.empty() ? "none" : wornIds, on == equipped.end() || on->second.empty() ? "none" : on->second);
			out += look;
			out += " " + Seen(actor.get());
			for (const auto& grave : graveyard) {  // the one before it, while it stands for this one
				if (grave.standsFor == id) {
					out += std::format(" before={:08X} {}", grave.id, Seen(grave.actor.get().get()));
				}
			}
		}
		return out;
	}

	std::string Actions()
	{
		std::string out = std::format("magicHooks character={} player={}", characterMagicHooked ? 1 : 0, playerMagicHooked ? 1 : 0);
		// What each stand-in's game objects say, read before the lock (the game's own locks).
		struct Read
		{
			int         drawnNow = -1;  // its weapon drawn (1), put away (0), no stand-in (-1)
			float       angleX = 0.0f;
			std::uint32_t baseShouts = 0;  // the shouts its base keeps now (Gear::BaseShouts)
			int         weaponState = -1;  // the game's weapon state (StandInRules::Weapon), -1: none
			std::string process = "none";   // its process: high, low (no middle-high data), none
			int         responses = -1;     // its process has the animation event handlers (1) or not (0)
			std::string equipLoad = "none";  // its hands' model loads, pending and loaded (EquipLoad)
			std::string heels = "none";      // its heels shown, the offset worn and its "NPC" node's height (HeelsOf)
		};
		std::unordered_map<std::uint32_t, Read> reads;
		for (const auto& [id, remote] : players) {
			if (const auto actor = remote.standIn.get(); actor && actor->GetFormID() == remote.standInId) {
				const auto weapon = WeaponOf(actor.get());
				Read read{ weapon ? (*weapon == StandInRules::Weapon::kDrawn ? 1 : 0) : -1, actor->GetAngleX(), Gear::BaseShouts(actor.get()) };
				read.weaponState = weapon ? static_cast<int>(std::to_underlying(*weapon)) : -1;
				if (const auto process = actor->GetActorRuntimeData().currentProcess) {
					read.process = process->InHighProcess() ? "high" : process->middleHigh ? "middle" : "low";
					read.responses = process->middleHigh ? (process->middleHigh->animResponse ? 1 : 0) : 0;
				}
				if (const auto load = EquipLoadOf(actor.get())) {
					read.equipLoad = load->Line();
				}
				read.heels = HeelsOf(actor.get());
				reads[id] = read;
			}
		}
		std::scoped_lock l{ lock };
		for (const auto& [id, remote] : players) {
			const auto read = reads.contains(id) ? reads[id] : Read{};
			const auto wanted = remote.hasDrawn ? ((remote.lastDrawn.flags & Protocol::kWeaponDrawn) != 0 ? 1 : 0) : -1;
			const auto handOk = [&](bool a_ok) { return remote.checked ? (a_ok ? "1" : "0") : "?"; };
			out += std::format(" | player {} standin={:08X} in={} unplaced={} waiting={} lost={} played={} byKind={} refused={} refusedKinds={}{} drawn={} wanted={} drawFixes={} weaponState={} drawAsks={} drawsFinished={} process={} responses={} equipLoad={} equipNudges={}"
							   " aim={:.2f} angleX={:.2f} right={:08X}:{} left={:08X}:{} ammo={:08X}:{} voice={:08X}/{:08X} gearOk={} missing={} refusedForms={} redressed={} heels={} baseShouts={}/{}"
							   " ammoGiven={} magicRefused={} magicKept={} blows={} casts={} damaged={} dealt={:.1f} undone={:.1f}",
				id, remote.standInId, remote.actionsIn, remote.actionsUnplaced, remote.actions.Size(), remote.actions.Dropped(), remote.played.Total(),
				remote.played.Line(), remote.refused.Total(), remote.refused.Line(), remote.lastActionRefused.empty() ? "" : " lastRefused=" + remote.lastActionRefused,
				read.drawnNow, wanted, remote.drawFix.fixes, read.weaponState, remote.drawFix.asks, remote.drawsFinished, read.process, read.responses, read.equipLoad, remote.equipNudge.nudges, remote.aim, read.angleX, remote.gear.right, handOk(remote.held.right), remote.gear.left,
				handOk(remote.held.left), remote.gear.ammo, handOk(remote.held.ammo), remote.looks ? remote.looks->voice : 0u, remote.voiceShown,
				remote.checked ? (remote.held.Complete(remote.gearMissing) && !StandInRules::VoiceDrifted(remote.voiceWanted, !remote.voiceJudged, remote.voiceShown) ? "1" : "0") : "?",
				remote.gearMissing, remote.refusedForms, remote.redressed, read.heels, read.baseShouts, remote.baseShouts,
				remote.ammoGiven, remote.magicRefused, remote.magicKept, remote.blows, remote.casts, remote.damaged, remote.dealt, remote.undone);
		}
		return out;
	}

	std::string Faces(const std::function<std::uint32_t(const Protocol::PlayerFace&)>& a_sessionHash)
	{
		std::string out = std::format("facesGivenUp={} oursGivenUp={} presetsPutBack={} presetsNamed={} putBackLoading={} heldForCell={} oursRepaired={} {}", facesGivenUp, oursGivenUp,
			presetsPutBack, presetsNamed, putBackLoading, heldForCell, oursRepaired ? 1 : 0, Face::DescribeTints());
		for (const auto& [id, remote] : players) {
			const auto actor = remote.standIn.get();
			const bool here = actor && actor->GetFormID() == remote.standInId;
			const auto on = here ? actor->GetActorBase() : nullptr;
			out += std::format(" | player {} face={} paints={} sessionFace={:08X} in={} fit={} standin={:08X} base={:08X} preset={:08X} copy={:08X} shown={:08X} ownBase={} head={} watch={} givenUp={} remakes={}", id,
				remote.face ? std::format("{:08X}", FaceRules::Hash(*remote.face)) : std::string{ "none" }, remote.face ? remote.face->paints.size() : 0u, remote.face && a_sessionHash ? a_sessionHash(*remote.face) : 0u, remote.facesIn, FaceRules::FitName(remote.fit), remote.standInId,
				on ? on->GetFormID() : 0u, remote.base ? remote.base->GetFormID() : 0u, remote.copy ? remote.copy->GetFormID() : 0u, remote.faceShown,
				here && remote.copy && on == remote.copy ? 1 : 0, here && Face::HasHead(actor.get()) ? 1 : 0, remote.watch.State(), remote.faceGivenUp ? 1 : 0, remote.faceRemakes);
			// Its face tint as its 3D has it now: the face materials with ours of the colour it was given, of all of them, and
			// what one without it has (the dark face: a head built at run time gets none of its own).
			{
				const auto tint = here ? Face::TintShown(actor.get(), remote.tintColor, on == remote.copy ? remote.copy : nullptr) : Face::Tinted{};
				out += std::format(" tint={:08X} tintShown={}/{} tintOther={} tintsSet={} painted={} tintShared={}", remote.tintColor, tint.set, tint.materials, tint.was.empty() ? "-" : tint.was,
					remote.tintsSet, tint.painted ? 1 : 0, tint.ours ? 1 : 0);
			}
			// What its built head shows, read from its 3D: the copy's head parts under its face node, none of the preset's
			// the copy left out, its hair the colour that came. Then what the copy holds against what came (all equal when
			// the face went on the form whole; it says nothing of what the engine built from it).
			if (remote.face && remote.copy) {
				out += " " + FaceRules::Line(Face::Shown3D(here ? actor.get() : nullptr, remote.copy, remote.base, remote.face->hairRgb));
				if (const auto shown = Face::ReadBase(remote.copy)) {
					const auto agreement = FaceRules::Compare(*remote.face, *shown);
					out += std::format(" agree={} {}", agreement.All() ? 1 : 0, FaceRules::Line(agreement));
				}
			}
		}
		return out;
	}

	std::string RebuildFace(bool a_first)
	{
		if (a_first) {
			rebuildAsked = Clock::now();
			return "asked: the next stand-in placed has its 3D built again on the first frame its head is there";
		}
		std::size_t asked = 0;
		for (const auto& [id, actor] : StandIns()) {
			Face::Rebuild(actor.get());
			++asked;
		}
		return std::format("rebuilt={}", asked);
	}

	std::string Strays()
	{
		const auto  actors = PresetActors();
		std::size_t live = 0;
		std::size_t held = 0;
		std::string list;
		for (const auto actor : actors) {
			if (actor->IsDisabled()) {
				continue;
			}
			++live;
			// A friend's stand-in on its way out whose cell is detached (or a load under way) is left to the game, which takes
			// it with its cell (Retire::MayTouch: touching it then crashed the game at a coc): held, not a stray. `standins`
			// counts the same ones (held=).
			const bool isHeld = std::ranges::any_of(graveyard, [&](const Grave& a_grave) { return a_grave.id == actor->GetFormID() && !a_grave.deleted && a_grave.heldNow; });
			held += isHeld ? 1 : 0;
			if (list.size() < 400) {
				// A cell's unloading takes its actors' handles away (+2DC620) and may leave the object behind for a while: one
				// with no handle, cell or 3D is out of the world though it is still listed.
				const auto cell = actor->GetParentCell();
				list += std::format(" {:08X}({}handle={},cell={:08X},attached={},3d={},refs={})", actor->GetFormID(), IsCurrentStandIn(actor) ? "ours," : isHeld ? "held," : "",
					actor->IsHandleValid() ? 1 : 0, cell ? cell->GetFormID() : 0, cell && cell->IsAttached() ? 1 : 0, actor->Is3DLoaded() ? 1 : 0, actor->QRefCount());
			}
		}
		std::size_t ours = 0;
		for (const auto& [id, remote] : players) {
			ours += remote.standInId != 0 ? 1 : 0;
		}
		return std::format("strays={} standins={} held={} presetActors={}{}", live - (std::min)(live, ours + held), ours, held, live, list);
	}

	std::optional<SwimAnswers> SwimAnswersOf(const RE::Actor* a_actor)
	{
		std::scoped_lock l{ lock };
		for (const auto& [id, remote] : players) {
			if (a_actor && remote.standInId != 0 && remote.standInId == a_actor->GetFormID()) {
				return SwimAnswers{ remote.swimTaken, remote.swimRefused, remote.swimNone };
			}
		}
		return std::nullopt;
	}

	std::string Swim()
	{
		// What each stand-in's game objects say, read before the lock (the game's own locks).
		struct Read
		{
			int                  swimming = -1;  // its actor state's bit (-1: no stand-in)
			int                  engineSwimming = -1;
			int                  inWater = -1;
			int                  charState = -1;  // its character controller's state (hkpCharacterStateType; 5 is swimming)
			float                z = 0.0f;
			float                pitch = 0.0f;  // its angle x, up positive, in degrees
			std::string          body = "none";  // its body's rise as drawn (Water::BodyRiseText)
			std::optional<float> water;
			RE::NiPoint3         at;
			float                submerged = -1.0f;  // the engine's share of it under water (GetSubmergedLevel)
			int                  waterRef = -1;      // the water holds it as in it (Water::HeldByWater)
		};
		std::unordered_map<std::uint32_t, Read> reads;
		for (const auto& [id, remote] : players) {
			const auto actor = remote.standIn.get();
			if (!actor || actor->GetFormID() != remote.standInId) {
				continue;
			}
			Read read;
			const auto state = actor->AsActorState();
			read.swimming = state && state->IsSwimming() ? 1 : 0;
			const auto& data = actor->GetActorRuntimeData();
			read.engineSwimming = read.swimming;  // the actor state's bit, SetSwimming's alone (Water::SwimPlaced)
			read.inWater = data.boolBits.all(RE::Actor::BOOL_BITS::kInWater) ? 1 : 0;
			if (const auto controller = actor->GetCharController()) {
				read.charState = static_cast<int>(std::to_underlying(controller->context.currentState));
			}
			const auto at = actor->GetPosition();
			read.z = at.z;
			read.pitch = -actor->GetAngleX() * 180.0f / std::numbers::pi_v<float>;
			read.body = Water::BodyRiseText(actor.get());
			read.water = Water::HeightAt(at, actor->GetParentCell());
			read.at = at;
			if (const auto cell = actor->GetParentCell()) {
				const float submerged = actor->GetSubmergedLevel(at.z, cell);
				read.submerged = std::isfinite(submerged) ? submerged : -1.0f;
			}
			read.waterRef = Water::HeldByWater(actor.get()) ? 1 : 0;
			reads[id] = read;
		}
		std::string      out;
		std::scoped_lock l{ lock };
		for (const auto& [id, remote] : players) {
			const auto  read = reads.contains(id) ? reads[id] : Read{};
			const auto& friendState = remote.lastDrawn;
			const bool  known = remote.hasDrawn && read.swimming >= 0;
			out += std::format(" | player {} standin={:08X} friendSwims={} friendUnder={} shown={} swimming={} engineSwimming={} inWater={} charState={} z={} friendZ={} depthErr={}"
							   " water={} pitch={} friendPitch={} friendSpeed={} body={} swimTaken={} swimRefused={} swimNone={} refloats={} drift={:.0f}"
							   " waterRef={} submerged={:.2f} at={} gap={}",
				id, remote.standInId, remote.hasDrawn ? ((friendState.flags & Protocol::kSwimming) != 0 ? 1 : 0) : -1,
				remote.hasDrawn ? ((friendState.flags & Protocol::kUnderwater) != 0 ? 1 : 0) : -1, remote.shown.swimming ? "w" : "-", read.swimming,
				read.engineSwimming, read.inWater, read.charState, known ? std::format("{:.0f}", read.z) : "none",
				remote.hasDrawn ? std::format("{:.0f}", friendState.z) : "none", known ? std::format("{:.0f}", read.z - friendState.z) : "none",
				read.water ? std::format("{:.0f}", *read.water) : "none", known ? std::format("{:.0f}", read.pitch) : "none",
				remote.hasDrawn ? std::to_string(friendState.pitch) : "none", remote.hasDrawn ? std::format("{:.0f}", friendState.speed) : "none", read.body, remote.swimTaken, remote.swimRefused, remote.swimNone,
				remote.refloats, remote.drift, read.waterRef, read.submerged,
				known ? std::format("({:.0f},{:.0f},{:.0f})", read.at.x, read.at.y, read.at.z) : "none",
				// The stand-in from its friend's state as drawn now (the state buffer's delay behind its friend's own place).
				known ? std::format("{:.0f}", std::hypot(read.at.x - friendState.x, read.at.y - friendState.y, read.at.z - friendState.z)) : "none");
		}
		return out;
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
			return "error: usage: graph <player id> [vars | weapon | equip | active | event <name> | float <name> | bool <name> | int <name>] | graph self [the same] | graph from hook|tick";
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
			ActionLog::Often("animation event to", actor);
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
		if (what == "weapon") {
			// What a draw, an attack, a block and a cast are known by: the game's weapon state and the graph's own.
			const auto weapon = WeaponOf(actor.get());
			std::string out = std::format("{:08X} weaponState={}", actor->GetFormID(), weapon ? static_cast<int>(std::to_underlying(*weapon)) : -1);
			const auto load = EquipLoadOf(actor.get());
			out += std::format(" equipLoad={}", load ? load->Line() : std::string{ "none" });
			for (const auto name : { "iRightHandType", "iLeftHandType", "iEquippedItemState", "iWantBlock", "iState", "iLeftHandEquipped" }) {
				std::int32_t v = 0;
				out += actor->GetGraphVariableInt(Name(name), v) ? std::format(" {}={}", name, v) : std::format(" {}=none", name);
			}
			for (const auto name : { "bEquipOk", "IsEquipping", "IsUnequipping", "IsAttackReady", "IsAttacking", "IsBlocking", "IsCastingRight", "IsCastingLeft",
					 "bWantCastLeft", "bWantCastRight", "bAllowRotation", "bAnimationDriven", "IsStaggering", "IsRecoiling", "bInJumpState" }) {
				bool v = false;
				out += actor->GetGraphVariableBool(Name(name), v) ? std::format(" {}={}", name, v ? 1 : 0) : std::format(" {}=none", name);
			}
			return out;
		}
		if (what == "equip" && !self) {
			// The game's own end of an equip (Actor::OnItemEquipped), once: what it changes in the hand loads and the weapon state.
			const auto line = [&] {
				const auto weapon = WeaponOf(actor.get());
				const auto load = EquipLoadOf(actor.get());
				return std::format("weaponState={} equipLoad={}", weapon ? static_cast<int>(std::to_underlying(*weapon)) : -1, load ? load->Line() : std::string{ "none" });
			};
			const auto before = line();
			actor->OnItemEquipped(false);
			return std::format("{:08X} equip: before {} after {}", actor->GetFormID(), before, line());
		}
		if (what == "active") {
			// The graph's active nodes by name (its states among them): where it stands when it turns events away.
			RE::BSTSmartPointer<RE::BSAnimationGraphManager> manager;
			if (!actor->GetAnimationGraphManager(manager) || !manager) {
				return std::format("{:08X} active: no graph", actor->GetFormID());
			}
			RE::BSSpinLockGuard guard{ manager->GetRuntimeData().updateLock };  // never while the graph updates
			const auto          index = manager->GetRuntimeData().activeGraph;
			if (index >= manager->graphs.size() || !manager->graphs[index]) {
				return std::format("{:08X} active: no graph", actor->GetFormID());
			}
			const auto behavior = manager->graphs[index]->behaviorGraph;
			if (!behavior || !behavior->activeNodes) {
				return std::format("{:08X} active: no behavior", actor->GetFormID());
			}
			const auto& nodes = *behavior->activeNodes;
			std::string out = std::format("{:08X} active={}:", actor->GetFormID(), nodes.size());
			for (std::int32_t i = 0; i < nodes.size(); ++i) {
				// The node's name is not read: the layout of an active node's template is not one this build can trust (a
				// bad pointer crashed the game here), so its address is all it says.
				out += std::format(" {:X}", reinterpret_cast<std::uintptr_t>(nodes[i].nodeTemplate));
				if (out.size() > 3000) {
					out += " ...";
					break;
				}
			}
			return out;
		}
		return GraphReadings(actor.get());
	}
}
