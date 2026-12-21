#include "game/ActorEngine.h"

#include "game/GameThread.h"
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
		// placements, read by describe. A slot taken by another actor starts over; a torn read only misdates one answer.
		struct DrivenSlot
		{
			std::atomic<std::uint32_t> id{ 0 };
			std::atomic<std::uint64_t> stepTick{ 0 };
			std::atomic<bool>          stepOurs{ false };
			std::atomic<std::uint64_t> placedTick{ 0 };
			std::atomic<std::uint64_t> pathTick{ 0 };
			std::atomic<float>         pathOff{ 0.0f };
			std::atomic<float>         pathUp{ 0.0f };
		};
		std::array<DrivenSlot, 4096> driven;

		DrivenSlot& SlotOf(std::uint32_t a_id, bool a_take)
		{
			auto& slot = driven[(a_id * 2654435761u) >> 20];
			if (a_take && slot.id.load(std::memory_order_relaxed) != a_id) {
				slot.stepTick.store(0, std::memory_order_relaxed);
				slot.placedTick.store(0, std::memory_order_relaxed);
				slot.pathTick.store(0, std::memory_order_relaxed);
				slot.id.store(a_id, std::memory_order_relaxed);
			}
			return slot;
		}

		Vec ToVec(const RE::NiPoint3& a_point) { return { a_point.x, a_point.y, a_point.z }; }

		// On the game's job threads: the table's lock only, held for a copy.
		void ModifyHook(RE::Actor* a_this, float a_delta, RE::NiPoint3* a_translation, RE::NiPoint3* a_rotation)
		{
			originalModify(a_this, a_delta, a_translation, a_rotation);
			auto& slot = SlotOf(a_this->GetFormID(), true);
			slot.stepTick.store(GameThread::Ticks(), std::memory_order_relaxed);
			slot.stepOurs.store(false, std::memory_order_relaxed);
			if (!on.load(std::memory_order_relaxed) || !a_translation || !a_rotation) {
				return;
			}
			const auto asked = table.Take(a_this, a_this->GetFormID(), ToVec(a_this->GetPosition()), a_this->GetAngleZ(), a_delta, Clock::now());
			if (!asked) {
				return;
			}
			*a_translation = { asked->local.x, asked->local.y, asked->local.z };
			*a_rotation = { 0.0f, 0.0f, asked->turn };
			slot.stepOurs.store(true, std::memory_order_relaxed);
			steps.fetch_add(1, std::memory_order_relaxed);
		}
	}

	bool Install()
	{
		REL::Relocation<std::uintptr_t> vtable{ RE::VTABLE_Character[0] };
		if (!VtableHook::Slot<ModifyFn>(vtable.address(), MODIFY_INDEX, &ModifyHook, originalModify, "Engine", "Character movement step")) {
			logs::warn("Engine: without the movement step hook, friends are placed each frame as before");
			return false;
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
		const auto found = ToVec(a_actor->GetPosition());
		auto       snap = EngineDrive::Check(found, a_target.position, a_body.space == a_space || !a_body.moved, a_body.controller == controller && a_body.moved,
			table.Stalled(a_actor, id, now));
		if (!EngineDrive::IsAside(found, a_target.position, a_target.velocity)) {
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
			a_actor->SetPosition({ a_target.position.x, a_target.position.y, a_target.position.z }, true);
			NotePlaced(a_actor);
			a_actor->SetHeading(a_target.heading);
			lastSnap = snap;
			a_body.snap = snap;
			a_body.snapAt = now;
			const auto count = ++snaps;
			if (count <= 20) {
				logs::info("Engine: {:08X} put on its path ({}; {:.0f} u off, {:.0f} up or down; {} so far)", id, EngineDrive::Name(snap),
					(a_target.position - found).LengthXY(), std::abs(a_target.position.z - found.z), count);
			}
		} else if (const auto off = (a_target.position - found).LengthXY(); off > worst.load(std::memory_order_relaxed)) {
			worst = off;
		}
		table.Set(a_actor, id, a_target, now);
		a_body = { .controller = controller, .space = a_space, .moved = true, .asideSince = a_body.asideSince, .snap = a_body.snap, .snapAt = a_body.snapAt };
		return true;
	}

	void Release(RE::Actor* a_actor, Body& a_body)
	{
		if (a_body.moved) {
			table.Erase(a_actor);
			a_body = {};
		}
	}

	void NotePlaced(const RE::Actor* a_actor)
	{
		if (a_actor) {
			SlotOf(a_actor->GetFormID(), true).placedTick.store(GameThread::Ticks(), std::memory_order_relaxed);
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
			slot.pathTick.load(std::memory_order_relaxed), slot.pathOff.load(std::memory_order_relaxed), slot.pathUp.load(std::memory_order_relaxed) };
	}

	void Forget(RE::Actor* a_actor) { table.Erase(a_actor); }

	void Clear() { table.Clear(); }

	std::string Describe()
	{
		return std::format("moveEngine={} engSteps={} engSnaps={} engLastSnap={} engWorst={:.1f}", !originalModify ? "unhooked" : On() ? "on" : "off", steps.load(), snaps.load(),
			EngineDrive::Name(lastSnap.load()), worst.load());
	}
}
