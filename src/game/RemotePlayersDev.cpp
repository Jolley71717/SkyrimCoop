#include "game/RemotePlayers.h"

#include "ActionLog.h"
#include "DevLine.h"
#include "Protocol.h"
#include "game/ActorEngine.h"
#include "game/EngineDelete.h"
#include "game/Face.h"
#include "game/FaceRules.h"
#include "game/Gear.h"
#include "game/HeadShape.h"
#include "game/HeelRules.h"
#include "game/LocalPlayer.h"
#include "game/RemotePlayersParts.h"
#include "game/SpaceRules.h"
#include "game/StandInRules.h"
#include "game/Water.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <deque>
#include <format>
#include <mutex>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>
#include <Windows.h>

// What the developer channel is told of the stand-ins and asks of them, and the trace of what their graphs are sent. The main
// thread, but for the trace (heardLock).
namespace RemotePlayers
{
	inline namespace Parts
	{
		Clock::time_point strideUntil{};  // main thread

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

		std::atomic<int> traceLines{ 0 };
		constexpr int    TRACE_MAX = 400;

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
