#include "game/SolverRoom.h"

#include "RuntimeFeatures.h"
#include "game/CallHook.h"
#include "game/SolverRoomRules.h"

#include <Windows.h>

namespace SolverRoom
{
	namespace
	{
		using StepFn = int (*)(void*, float);

		constexpr auto WHO = "Physics room"sv;

		// The engine's own keeper of the buffer (made at +10E07C0): part of its memory system, whose address is in a_system.
		struct Keeper
		{
			void*            vtable;
			std::uintptr_t   start;     // 08
			std::uintptr_t   end;       // 10
			std::uintptr_t   next;      // 18
			std::int32_t     loans;     // 20
			std::int32_t     pad24;
			std::uint64_t    most;      // 28: the most ever in use
			void*            gapList;   // 30
			std::int32_t     gaps;      // 38
			std::int32_t     gapRoom;   // 3C
			std::byte        inlineGaps[0x400];
			CRITICAL_SECTION lock;      // 440
		};
		static_assert(offsetof(Keeper, loans) == 0x20);
		static_assert(offsetof(Keeper, gaps) == 0x38);
		static_assert(offsetof(Keeper, lock) == 0x440);
		constexpr std::size_t KEEPER = 0xE0;  // in the memory system

		StepFn           next = nullptr;
		std::uintptr_t   systemAt = 0;    // where the engine keeps its memory system's address
		std::atomic_bool toldNo = false;  // the log has said once that there is no more room to be had

		SolverRoomRules::Buffer Read(const Keeper& a_keeper)
		{
			return { a_keeper.start, a_keeper.end, a_keeper.next, a_keeper.loans, a_keeper.gaps };
		}

		// On the job thread that steps the world.
		void Enlarge(int a_answer)
		{
			const auto system = *reinterpret_cast<const std::uintptr_t*>(systemAt);
			if (!system) {
				return;
			}
			auto&       keeper = *reinterpret_cast<Keeper*>(system + KEEPER);
			std::size_t had = 0;
			std::size_t has = 0;
			bool        refused = false;
			::EnterCriticalSection(&keeper.lock);
			const auto buffer = Read(keeper);
			if (const auto size = SolverRoomRules::Next(a_answer, buffer); size != 0) {
				if (const auto room = reinterpret_cast<std::uintptr_t>(::VirtualAlloc(nullptr, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE))) {
					had = buffer.end - buffer.start;
					has = size;
					keeper.start = room;
					keeper.next = room;
					keeper.end = room + size;
				} else {
					refused = true;
				}
			} else {
				refused = SolverRoomRules::Unused(buffer);  // in use: the next try looks again
			}
			::LeaveCriticalSection(&keeper.lock);
			if (has != 0) {
				logs::warn("{}: a heap of bodies does not fit in the {} MB the game works it out in, where it would have stood still for good: {} MB now", WHO, had >> 20,
					has >> 20);
			} else if (refused && !toldNo.exchange(true)) {
				logs::error("{}: a heap of bodies does not fit in the {} MB the game works it out in, and no more is to be had", WHO, (buffer.end - buffer.start) >> 20);
			}
		}

		int Step(void* a_world, float a_time)
		{
			const auto answer = next(a_world, a_time);
			if (answer == SolverRoomRules::NO_ROOM) {
				Enlarge(answer);
			}
			return answer;
		}
	}

	void Install()
	{
		if (next) {
			return;
		}
		if (RuntimeFeatures::Off("physics-room", REL::Module::IsSE())) {
			return;
		}
		const auto loop = REL::RelocationID(0, 77851).address();  // +104AC30; SE: off, physics-room
		const auto step = REL::RelocationID(0, 61410).address();  // +B5B0B0; SE: off, physics-room
		systemAt = REL::RelocationID(0, 407507).address();        // +325BB70; SE: off, physics-room
		const auto system = *reinterpret_cast<const std::uintptr_t*>(systemAt);
		if (!system || !SolverRoomRules::Sound(Read(*reinterpret_cast<const Keeper*>(system + KEEPER)))) {
			logs::warn("{}: the game's buffer is not as it was read: a heap of too many bodies can still stop the game", WHO);
			return;
		}
		const auto sites = CallHook::Find(loop, CallHook::SizeOf(loop), step, 1, WHO, "the physics' step");
		if (sites.empty()) {
			return;
		}
		CallHook::Write(sites[0], &Step, next);
		logs::info("{}: a heap of bodies too large for the game's {} MB gets more", WHO, [&] {
			const auto buffer = Read(*reinterpret_cast<const Keeper*>(system + KEEPER));
			return (buffer.end - buffer.start) >> 20;
		}());
		if (const auto type = RE::GetINISetting("iSimType:HAVOK"); type && SolverRoomRules::OtherStep(type->GetInteger())) {
			logs::warn("{}: this game's ini has iSimType {}, the physics' multithreaded step, which this does not cover: a heap of too many bodies can still stop the game", WHO, type->GetInteger());
		}
	}
}
