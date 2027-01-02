#include "game/RemotePlayers.h"

#include "ActionLog.h"
#include "Numbers.h"
#include "Protocol.h"
#include "game/ActorEngine.h"
#include "game/CellLists.h"
#include "game/Face.h"
#include "game/FaceRules.h"
#include "game/Gait.h"
#include "game/GaitDrive.h"
#include "game/GhostRules.h"
#include "game/MoveActions.h"
#include "game/NpcRules.h"
#include "game/PeaceRules.h"
#include "game/RaceMenu.h"
#include "game/Reactions.h"
#include "game/RemotePlayersParts.h"
#include "game/Retire.h"
#include "game/StandInPeace.h"
#include "game/StandInRules.h"
#include "game/StateBuffer.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <format>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

// The figures of friends in our opening (GhostRules.h): placed, moved, dressed and let go, never one of the shared world's
// stand-ins. The main thread; the hooks that keep them out of the physics and from dealing blows run on the engine's.
namespace RemotePlayers
{
	inline namespace Parts
	{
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
		HavokFn                    originalHavok = nullptr;
		bool                       havokHooked = false;
		std::atomic<std::uint64_t> havokRefused{ 0 };

		// A figure's blow ends before it is one. The engine strikes at three words of an attack's animation, each with a handler of
		// its own (vtable slot 1): the hit frame (+7CCCC0, which strikes by +6CBEE0: who is hit, the stamina, and the noise that
		// others hear, +69FE50), the word before it that has others raise their guard (+7CCD50), and an arrow let go (+7CDD40).
		// None of the three runs for a figure; only the attack's own step is taken, as the hit frame's handler ends with.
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
		PrepareFn             originalPrepare = nullptr;
		bool                  prepareHooked = false;
		void                  PrepareHook(RE::Actor* a_this, RE::BSAnimationUpdateData& a_data)
		{
			originalPrepare(a_this, a_data);
			if (ghostIds.Contains(a_this->GetFormID())) {
				a_data.unk2C = true;
			}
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
}
