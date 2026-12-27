#include "game/ActorEngine.h"

#include "ActionLog.h"
#include "Numbers.h"
#include "game/GameThread.h"
#include "game/NpcSync.h"
#include "game/OutOfSight.h"
#include "game/TurnTarget.h"
#include "game/VtableHook.h"

namespace ActorEngine
{
	namespace
	{
		using EngineDrive::Clock;
		using EngineDrive::Snap;
		using EngineDrive::Vec;

		// Actor::ModifyMovementData(delta time, translation, rotation): called by the movement step (+67C380) once, right before
		// it uses both. The game's own (+6B1580) only zeroes the translation in one state of the character controller.
		constexpr std::size_t MODIFY_INDEX = 0x11A;
		using ModifyFn = void (*)(RE::Actor*, float, RE::NiPoint3*, RE::NiPoint3*);
		ModifyFn originalModify = nullptr;

		EngineDrive::Table<const RE::Actor*> table;
		std::atomic<bool>                    on{ true };  // off with `standins move off`: friends are placed each frame
		std::atomic<std::uint64_t>           steps{ 0 };
		std::atomic<std::uint64_t>           snaps{ 0 };
		std::atomic<Snap>                    lastSnap{ Snap::kNone };
		std::atomic<float>                   worst{ 0.0f };  // the most a moved body was off its path across the ground

		// Who moved each actor last (Driven), by form id: one slot each, written by the job threads' steps and our
		// placements, read by describe. A torn read only misdates one answer.
		struct DrivenSlot
		{
			std::atomic<std::uint32_t> id{ 0 };
			std::atomic<std::uint64_t> stepTick{ 0 };
			std::atomic<bool>          stepOurs{ false };
			std::atomic<std::uint64_t> placedTick{ 0 };
			std::atomic<std::uint64_t> pathTick{ 0 };
			std::atomic<float>         pathOff{ 0.0f };
			std::atomic<float>         pathUp{ 0.0f };
			std::atomic<std::uint64_t> heightTick{ 0 };

			std::array<std::atomic<float>, 3> heights{};
			std::array<std::atomic<float>, 3> placedSpeed{};      // its path's, as its owner last placed it
			std::atomic<float>                speedMost{ 0.0f };  // TakeSpeeds
			std::atomic<float>                stepMost{ 0.0f };
			std::atomic<float>                after{ 0.0f };  // NoteAfterStep
		};
		std::array<DrivenSlot, 4096> driven;

		// An actor's slot is its home (its id's hash) or one of the next few, so two actors in the world with one home don't
		// wipe each other's each frame (seen in a game: a copy's placings were gone from describe). Taken: its own, else the
		// first unused or not written for SLOT_KEPT ticks, else its home, started over. Read: its own, else its home.
		constexpr std::size_t   SLOT_WAYS = 8;
		constexpr std::uint64_t SLOT_KEPT = 600;
		DrivenSlot& SlotOf(std::uint32_t a_id, bool a_take)
		{
			constexpr auto relaxed = std::memory_order_relaxed;
			const std::size_t home = (a_id * 2654435761u) >> 20;
			const auto way = [&](std::size_t a_way) -> DrivenSlot& { return driven[(home + a_way) % driven.size()]; };
			for (std::size_t i = 0; i < SLOT_WAYS; ++i) {
				if (way(i).id.load(relaxed) == a_id) {
					return way(i);
				}
			}
			if (!a_take) {
				return way(0);
			}
			const auto start = [&](DrivenSlot& a_slot) -> DrivenSlot& {
				a_slot.stepTick.store(0, relaxed);
				a_slot.placedTick.store(0, relaxed);
				a_slot.pathTick.store(0, relaxed);
				a_slot.heightTick.store(0, relaxed);
				a_slot.speedMost.store(0.0f, relaxed);
				a_slot.stepMost.store(0.0f, relaxed);
				a_slot.after.store(0.0f, relaxed);
				return a_slot;
			};
			const auto now = GameThread::Ticks();
			for (std::size_t i = 0; i < SLOT_WAYS; ++i) {
				auto&      slot = way(i);
				auto       was = slot.id.load(relaxed);
				const auto last = (std::max)(slot.stepTick.load(relaxed), slot.placedTick.load(relaxed));
				if ((was == 0 || last + SLOT_KEPT < now) && slot.id.compare_exchange_strong(was, a_id, relaxed)) {
					return start(slot);
				}
			}
			way(0).id.store(a_id, relaxed);
			return start(way(0));
		}

		// The end of a character's move: Actor::Move (+689370) hands its controller's new place to the actor's sink of
		// bhkCharacterMoveFinishEvent (+6B21B0, ID 37998; SE +60B620, ID 36973; the vtable's slot 1). The game's own places the
		// reference, and after a landing (the controller's kHitDamage, set by its in-air state's update, +10C7CC0) works out
		// the fall's damage (+6BD530), takes it from the actor's health and has it cry out (+69BC90). A friend's fall hurts
		// them in their own game, which says what health they have left: the stand-in's landing hurts nobody here.
		constexpr std::size_t MOVE_FINISH_VTABLE = 8;  // of Character's: +1923E08; SE +165E5F0
		constexpr std::size_t MOVE_FINISH_INDEX = 1;
		using MoveFinishFn = std::uint64_t (*)(void*, const void*, void*);
		MoveFinishFn               originalMoveFinish = nullptr;
		std::uint32_t              moveFinishOffset = 0;  // the sink's place in the actor, as the vtable's own type data says
		std::atomic<std::uint64_t> landings{ 0 };         // of actors we move, their damage not taken

		std::uint64_t MoveFinishHook(void* a_sink, const void* a_event, void* a_source)
		{
			const auto actor = reinterpret_cast<RE::Actor*>(static_cast<std::byte*>(a_sink) - moveFinishOffset);
			if (const auto controller = actor->GetCharController(); controller && controller->flags.any(RE::CHARACTER_FLAGS::kHitDamage) &&
																	table.Has(actor, actor->GetFormID(), Clock::now())) {
				// engine-direct: the engine clears this flag raw itself, after the damage here (+6B21B0) and in SetPosition (+6770A0)
				controller->flags.reset(RE::CHARACTER_FLAGS::kHitDamage);
				landings.fetch_add(1, std::memory_order_relaxed);
			}
			return originalMoveFinish(a_sink, a_event, a_source);
		}

		// The movement of an actor told what to turn to: the engine's own setter, IMovementSetState's slot 1 in the movement
		// agent's actor state (+11CAC80; SE +10B8E20), through which a combat AI's aim goes, and whatever else sets it on the
		// actor. One that is no number, or lies outside the world, is not passed on: the actor keeps what it was last told
		// (TurnTarget.h, which names the one that does not come by here).
		constexpr std::size_t TURN_VTABLE = 2;  // of MovementAgentActorState's: +1ABD0B0; SE +17F3EA0
		constexpr std::size_t TURN_INDEX = 1;
		using TurnFn = void (*)(void*, const TurnTarget::Target*, float, float);
		TurnFn originalTurn = nullptr;

		// On the game's job threads.
		void TurnHook(void* a_state, const TurnTarget::Target* a_target, float a_first, float a_second)
		{
			if (!a_target || TurnTarget::Holds(*a_target)) {
				originalTurn(a_state, a_target, a_first, a_second);
			}
		}

		// The aim behind most of those words, a bow's or a thrown spell's (CombatProjectileAimController::Update, +80B950, ID
		// 44384; SE +75C760, ID 43162, the vtable's slot 8): its point is what the actor turns to, and what its shot is
		// launched at. One nowhere in the world becomes the target's own place, or no aim at all.
		constexpr std::size_t AIM_INDEX = 8;
		using AimFn = void (*)(RE::CombatProjectileAimController*);
		AimFn originalAim = nullptr;

		void AimHook(RE::CombatProjectileAimController* a_aim)
		{
			originalAim(a_aim);
			if (!a_aim->flags.any(RE::CombatAimController::Flags::kAiming)) {
				return;
			}
			const auto&      p = a_aim->P;
			const auto&      ideal = a_aim->idealAimPosition;
			constexpr auto   FIELD = "the point an actor is to shoot at";
			if (TurnTarget::InWorld(p.x, p.y, p.z, FIELD) && TurnTarget::InWorld(ideal.x, ideal.y, ideal.z, FIELD)) {
				return;
			}
			auto target = a_aim->target.get();
			if (!target && a_aim->combat_control) {
				target = a_aim->combat_control->targetHandle.get();
			}
			const auto to = target ? target->GetPosition() + a_aim->aimOffset : a_aim->basePosition;
			if (!target || !TurnTarget::InWorld(to.x, to.y, to.z, FIELD)) {
				a_aim->flags.reset(RE::CombatAimController::Flags::kAiming);
			}
			a_aim->P = Numbers::Point(to, RE::NiPoint3{}, FIELD);
			a_aim->idealAimPosition = a_aim->P;
		}

		std::atomic<std::uint64_t> stoppedSteps{ 0 };  // of them, those of one not placed just then: it took no step
		std::atomic<std::uint64_t> wildSteps{ 0 };  // the engine's own steps of actors we place that were faster than MOST_SPEED

		// The highest speed kept: one that is no number stays the highest (Infinity).
		void Raise(std::atomic<float>& a_most, float a_speed)
		{
			const float speed = Numbers::All(a_speed) ? a_speed : std::numeric_limits<float>::infinity();
			for (auto was = a_most.load(std::memory_order_relaxed); speed > was && !a_most.compare_exchange_weak(was, speed, std::memory_order_relaxed);) {
			}
		}

		// Its character controller's speed as the engine gives it to whoever aims at it (+677190; SE the same slot, 0x86).
		std::optional<float> ControllerSpeed(RE::Actor* a_actor)
		{
			if (!a_actor->GetCharController()) {
				return std::nullopt;
			}
			RE::NiPoint3 speed;
			a_actor->GetLinearVelocity(speed);
			return speed.Length();
		}

		// Whether its step goes up and down, and is pitched as it is: a flyer's and a swimmer's. The controller takes the step
		// so in those two states of its own (+1064D20: it puts the pitch on the step there, and keeps its height).
		bool Pitched(RE::Actor* a_actor)
		{
			if (const auto controller = a_actor->GetCharController()) {
				const auto is = controller->context.currentState;
				if (is == RE::hkpCharacterStateType::kFlying || is == RE::hkpCharacterStateType::kSwimming) {
					return true;
				}
			}
			const auto state = a_actor->AsActorState();
			const auto fly = state ? state->GetFlyState() : RE::FLY_STATE::kNone;
			return fly != RE::FLY_STATE::kNone && fly != RE::FLY_STATE::kPerching;
		}

		// An actor its owner placed within this many ticks is still placed: its update may miss a frame its step has.
		constexpr std::uint64_t PLACED_TICKS = 3;

		// The step of one that is placed each frame (an NPC's copy, a friend in water): its path's, not its own animation's.
		// A dragon's graph gave steps of 3,000 units a frame there, a speed of 136,700 a second: likely
		// the glide of a landing, whose goal in the world the engine never sets for a copy (+6B6920).
		void PlacedStep(RE::Actor* a_actor, const DrivenSlot& a_slot, float a_delta, RE::NiPoint3& a_translation, RE::NiPoint3& a_rotation)
		{
			constexpr auto         relaxed = std::memory_order_relaxed;
			const EngineDrive::Vec velocity{ a_slot.placedSpeed[0].load(relaxed), a_slot.placedSpeed[1].load(relaxed), a_slot.placedSpeed[2].load(relaxed) };
			const auto             step = EngineDrive::PlacedStep(velocity, a_actor->GetAngleZ(), a_actor->GetAngleX(), Pitched(a_actor), a_delta);
			a_translation = Numbers::Point(RE::NiPoint3{ step.x, step.y, step.z }, RE::NiPoint3{}, "a placed actor's step");
			// Nor its animation's turn: its owner sets its heading and pitch as it places it. The step (+67C380) only adds this to
			// those two (or to the controller's), before it moves the actor by them; its process has been told of the turn by then.
			a_rotation = {};
		}

		// On the game's job threads: the table's lock only, held for a copy.
		void ModifyHook(RE::Actor* a_this, float a_delta, RE::NiPoint3* a_translation, RE::NiPoint3* a_rotation)
		{
			originalModify(a_this, a_delta, a_translation, a_rotation);
			auto& slot = SlotOf(a_this->GetFormID(), true);
			slot.stepTick.store(GameThread::Ticks(), std::memory_order_relaxed);
			slot.stepOurs.store(false, std::memory_order_relaxed);
			if (const auto speed = ControllerSpeed(a_this)) {
				Raise(slot.speedMost, *speed);
			}
			float own = 0.0f;
			if (a_translation && a_rotation) {
				own = EngineDrive::SpeedOf(ToVec(*a_translation), a_delta);
				Raise(slot.stepMost, own);
				*a_translation = Numbers::Point(*a_translation, RE::NiPoint3{}, "the engine's own step");
				*a_rotation = Numbers::Turn(*a_rotation, RE::NiPoint3{}, "the engine's own turn");
			}
			// One of ours out of sight goes nowhere, whatever their AI had begun (OutOfSight.h).
			if (a_translation && a_rotation && OutOfSight::Has(a_this->GetFormID())) {
				*a_translation = {};
				*a_rotation = {};
				return;
			}
			if (!a_translation || !a_rotation) {
				return;
			}
			const auto asked = on.load(std::memory_order_relaxed) ?
			                       table.Take(a_this, a_this->GetFormID(), ToVec(a_this->GetPosition()), a_this->GetAngleZ(), a_delta, Clock::now()) :
			                       std::nullopt;
			if (!asked) {
				const auto placed = slot.placedTick.load(std::memory_order_relaxed);
				const bool ours = placed != 0 || NpcSync::OthersCopy(a_this);
				const bool lately = placed != 0 && placed + PLACED_TICKS >= GameThread::Ticks();
				const auto whose = EngineDrive::WhoseStep(lately, ours, own, !lately && ours && NpcSync::Adrift(a_this));
				if (ours && !(own <= EngineDrive::MOST_SPEED)) {
					const bool stopped = whose == EngineDrive::StepOf::kNone;
					const auto stops = stopped ? stoppedSteps.fetch_add(1, std::memory_order_relaxed) : 0;
					const auto count = wildSteps.fetch_add(1, std::memory_order_relaxed);
					if (stopped ? stops < 20 : count < 10) {
						logs::info("Engine: {:08X} is placed by us, and its own step went at {:.0f} u/s: it {}", a_this->GetFormID(), own,
							stopped ? "takes none, not placed just now" : "has its path's speed instead");
					}
				}
				if (whose == EngineDrive::StepOf::kPath) {
					PlacedStep(a_this, slot, a_delta, *a_translation, *a_rotation);
				} else if (whose == EngineDrive::StepOf::kNone) {
					*a_translation = {};
					*a_rotation = {};
				}
			}
			if (!asked || !Numbers::Good("a stand-in's step", asked->local.x, asked->local.y, asked->local.z, asked->turn, asked->speed, asked->direction)) {
				return;
			}
			*a_translation = { asked->local.x, asked->local.y, asked->local.z };
			*a_rotation = { 0.0f, 0.0f, asked->turn };
			// How fast and which way it goes: the step has just written its AI's answer to that (+67C380: 0, a stand-in's AI does
			// nothing), and Actor::Move (+689370), next, picks the idles of its fall and landing by it. By the engine's own
			// virtual for it, which the step ends with too (slot 0x11E, +6B16B0, ID 37994; SE the same slot).
			const std::array<float, 2> going{ asked->speed, asked->direction };
			a_this->UpdateFeedbackGraphSpeedAndDirection(reinterpret_cast<const RE::ActorMotionFeedbackOutput&>(going));
			slot.stepOurs.store(true, std::memory_order_relaxed);
			steps.fetch_add(1, std::memory_order_relaxed);
		}
	}

	bool Install()
	{
		Numbers::say = [](std::string_view a_field) { logs::error("Numbers: {} value was no number, or no place in the world: refused, the last good one kept (said once of each)", a_field); };
		REL::Relocation<std::uintptr_t> turn{ RE::VTABLE_MovementAgentActorState[TURN_VTABLE] };
		if (!VtableHook::Slot<TurnFn>(turn.address(), TURN_INDEX, &TurnHook, originalTurn, "Engine", "movement's turn target")) {
			logs::warn("Engine: an aim at a point that is none may stop the game");
		}
		REL::Relocation<std::uintptr_t> aim{ RE::VTABLE_CombatProjectileAimController[0] };
		if (!VtableHook::Slot<AimFn>(aim.address(), AIM_INDEX, &AimHook, originalAim, "Engine", "bow's aim")) {
			logs::warn("Engine: a bow may be aimed at a point that is none");
		}
		REL::Relocation<std::uintptr_t> vtable{ RE::VTABLE_Character[0] };
		if (!VtableHook::Slot<ModifyFn>(vtable.address(), MODIFY_INDEX, &ModifyHook, originalModify, "Engine", "Character movement step")) {
			logs::warn("Engine: without the movement step hook, friends are placed each frame as before");
			return false;
		}
		REL::Relocation<std::uintptr_t> finish{ RE::VTABLE_Character[MOVE_FINISH_VTABLE] };
		moveFinishOffset = reinterpret_cast<const RE::RTTI::CompleteObjectLocator* const*>(finish.address())[-1]->offset;
		if (!VtableHook::Slot<MoveFinishFn>(finish.address(), MOVE_FINISH_INDEX, &MoveFinishHook, originalMoveFinish, "Engine", "Character move's end")) {
			logs::warn("Engine: a friend's stand-in that lands from high up may be hurt here for a moment");
		}
		return true;
	}

	bool On() { return originalModify && on.load(std::memory_order_relaxed); }

	bool SetOn(bool a_on)
	{
		if (a_on && !originalModify) {
			return false;
		}
		on = a_on;
		table.Clear();
		steps = 0;
		snaps = 0;
		lastSnap = Snap::kNone;
		worst = 0.0f;
		landings = 0;
		logs::info("Engine: friends are {} from now on", a_on ? "moved by the engine's own movement step" : "placed each frame");
		return true;
	}

	bool Move(RE::Actor* a_actor, const EngineDrive::Target& a_target, std::uint32_t a_space, Body& a_body)
	{
		const auto controller = On() && a_actor->Is3DLoaded() ? a_actor->GetCharController() : nullptr;
		if (!controller) {
			Release(a_actor, a_body);
			return false;
		}
		const auto now = Clock::now();
		const auto id = a_actor->GetFormID();
		ActionLog::Often("walk", id);
		const auto found = ToVec(a_actor->GetPosition());
		auto       snap = EngineDrive::Check(found, a_target.position, a_body.space == a_space || !a_body.moved, a_body.controller == controller && a_body.moved,
			table.Stalled(a_actor, id, now), a_target.height);
		const bool inAir = a_target.height != EngineDrive::Height::kGround;
		if (!EngineDrive::IsAside(found, a_target.position, a_target.velocity, inAir || a_actor->IsInMidair())) {
			a_body.asideSince.reset();
		} else if (!a_body.asideSince) {
			a_body.asideSince = now;
		} else if (snap == Snap::kNone && now - *a_body.asideSince > EngineDrive::ASIDE) {
			snap = Snap::kAside;
		}
		{
			auto& slot = SlotOf(id, true);
			slot.pathOff.store((a_target.position - found).LengthXY(), std::memory_order_relaxed);
			slot.pathUp.store(a_target.position.z - found.z, std::memory_order_relaxed);
			slot.pathTick.store(GameThread::Ticks(), std::memory_order_relaxed);
		}
		if (snap != Snap::kNone) {
			a_body.asideSince.reset();
			a_actor->SetPosition(Numbers::Point(RE::NiPoint3{ a_target.position.x, a_target.position.y, a_target.position.z }, a_actor->GetPosition(), "a stand-in's place on its path"), true);
			NotePlaced(a_actor);
			a_actor->SetHeading(Numbers::Angle(a_target.heading, a_actor->GetAngleZ(), "a stand-in's heading on its path"));
			// Whatever it falls from here on, it falls from here. SetPosition (+6770A0) just set where its fall began to 0, and
			// the controller's in-air state (+10C7CC0) notes a new start only when it is higher: below 0, where much of the
			// land is, never. It then takes the fall for none and, after a second of it, for standing on the ground: the
			// body hung in the air. A jump and a step off a ledge set the start themselves (+10C8030, +10C82D0). SE: +E1D5C0,
			// +E1D960, +E1DC30.
			const auto fall = EngineDrive::FallFrom(a_target.position);
			controller->fallStartHeight = Numbers::Or(fall.start, a_actor->GetPositionZ(), "where a fall starts");  // engine-direct: as the engine's own raw write where a jump begins, +10C8030
			controller->fallTime = Numbers::Or(fall.time, 0.0f, "how long a fall lasts");  // engine-direct: as the in-air state's own raw write when a fall is over, +10C7CC0
			if (a_target.height == EngineDrive::Height::kAir && Numbers::Good("a stand-in's speed in the air", a_target.velocity.x, a_target.velocity.y, a_target.velocity.z)) {
				// Put into a fall or a jump under way: it goes on at its friend's speed. SetPosition just gave the controller none
				// by this same call (+6770A0, the controller's vtable 7), and it would drop behind again at once.
				const float scale = RE::bhkWorld::GetWorldScale();
				controller->SetLinearVelocityImpl({ a_target.velocity.x * scale, a_target.velocity.y * scale, a_target.velocity.z * scale, 0.0f });
			}
			lastSnap = snap;
			a_body.snap = snap;
			a_body.snapAt = now;
			const auto count = ++snaps;
			if (++a_body.said <= 20) {  // of each: a count of all would fall silent in a long session, and a lane reads this line
				ActionLog::Did("put on its path", id);
				logs::info("Engine: {:08X} put on its path ({}; {:.0f} u off, {:.0f} up or down; {} so far)", id, EngineDrive::Name(snap),
					(a_target.position - found).LengthXY(), std::abs(a_target.position.z - found.z), count);
			}
		} else if (const auto off = (a_target.position - found).LengthXY(); off > worst.load(std::memory_order_relaxed)) {
			worst = off;
		}
		table.Set(a_actor, id, a_target, now);
		a_body = { .controller = controller, .space = a_space, .moved = true, .asideSince = a_body.asideSince, .snap = a_body.snap, .snapAt = a_body.snapAt, .said = a_body.said };
		return true;
	}

	void Release(RE::Actor* a_actor, Body& a_body)
	{
		if (a_body.moved) {
			table.Erase(a_actor);
			a_body = { .said = a_body.said };
		}
	}

	void NotePlaced(const RE::Actor* a_actor, const EngineDrive::Vec& a_velocity)
	{
		if (a_actor) {
			auto&      slot = SlotOf(a_actor->GetFormID(), true);
			const auto velocity = EngineDrive::Bounded(a_velocity);
			slot.placedSpeed[0].store(velocity.x, std::memory_order_relaxed);
			slot.placedSpeed[1].store(velocity.y, std::memory_order_relaxed);
			slot.placedSpeed[2].store(velocity.z, std::memory_order_relaxed);
			slot.placedTick.store(GameThread::Ticks(), std::memory_order_relaxed);
		}
	}

	Speeds TakeSpeeds(RE::Actor* a_actor)
	{
		auto& slot = SlotOf(a_actor->GetFormID(), false);
		if (slot.id.load(std::memory_order_relaxed) != a_actor->GetFormID()) {
			return { .now = ControllerSpeed(a_actor) };
		}
		const EngineDrive::Vec path{ slot.placedSpeed[0].load(std::memory_order_relaxed), slot.placedSpeed[1].load(std::memory_order_relaxed), slot.placedSpeed[2].load(std::memory_order_relaxed) };
		return { ControllerSpeed(a_actor), slot.speedMost.exchange(0.0f, std::memory_order_relaxed), slot.stepMost.exchange(0.0f, std::memory_order_relaxed), path.Length(), slot.after.load(std::memory_order_relaxed) };
	}

	std::optional<float> NoteAfterStep(RE::Actor* a_actor)
	{
		const auto speed = ControllerSpeed(a_actor);
		SlotOf(a_actor->GetFormID(), true).after.store(speed.value_or(0.0f), std::memory_order_relaxed);
		return speed;
	}

	void NoteHeight(const RE::Actor* a_actor, std::size_t a_moment)
	{
		auto& slot = SlotOf(a_actor->GetFormID(), true);
		if (a_moment < slot.heights.size()) {
			slot.heights[a_moment].store(a_actor->GetPositionZ(), std::memory_order_relaxed);
			slot.heightTick.store(GameThread::Ticks(), std::memory_order_relaxed);
		}
	}

	Driven DrivenOf(const RE::Actor* a_actor)
	{
		if (!a_actor) {
			return {};
		}
		const auto  id = a_actor->GetFormID();
		const auto& slot = SlotOf(id, false);
		if (slot.id.load(std::memory_order_relaxed) != id) {
			return {};
		}
		return { slot.stepTick.load(std::memory_order_relaxed), slot.stepOurs.load(std::memory_order_relaxed), slot.placedTick.load(std::memory_order_relaxed),
			slot.pathTick.load(std::memory_order_relaxed), slot.pathOff.load(std::memory_order_relaxed), slot.pathUp.load(std::memory_order_relaxed),
			slot.heightTick.load(std::memory_order_relaxed),
			{ slot.heights[0].load(std::memory_order_relaxed), slot.heights[1].load(std::memory_order_relaxed), slot.heights[2].load(std::memory_order_relaxed) } };
	}

	void Forget(RE::Actor* a_actor) { table.Erase(a_actor); }

	void Clear()
	{
		table.Clear();
		for (auto& slot : driven) {
			slot.placedTick.store(0, std::memory_order_relaxed);
		}
	}

	std::string Describe()
	{
		return std::format("moveEngine={} engSteps={} engSnaps={} engLastSnap={} engWorst={:.1f} engLandings={} engWild={} engStopped={} badNumbers={}", !originalModify ? "unhooked" : On() ? "on" : "off", steps.load(),
			snaps.load(), EngineDrive::Name(lastSnap.load()), worst.load(), landings.load(), wildSteps.load(), stoppedSteps.load(), Numbers::refused.load());
	}
}
