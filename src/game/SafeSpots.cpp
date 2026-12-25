#include "game/SafeSpots.h"

#include "game/Followers.h"
#include "game/LocalPlayer.h"
#include "game/RemotePlayers.h"
#include "game/Traps.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace SafeSpots
{
	namespace
	{
		using SafeSpot::Met;
		using SafeSpot::Point;

		constexpr float CHEST = 64.0f;          // above the feet: over kerbs and stairs, under a lintel
		constexpr float GROUND_ABOVE = 32.0f;   // the ground is looked for from this far above a place ...
		constexpr float GROUND_BELOW = 128.0f;  // ... to this far under it
		constexpr float PAST = 2.0f;            // a ray goes on this far behind what does not count
		constexpr int   PASSED = 6;             // such things one ray goes past
		constexpr int   LOOKS_A_FRAME = 8;      // of a search, each a row of rays: the engine turns picks away once a frame's took too long
		constexpr float LANDED_WITHIN = 512.0f; // a queue the engine leaves set after the move lands on our player's own spot (as Party's)

		SafeSpot::Way               way;
		SafeSpot::Clock::time_point lookedAt{};  // whether a place is due

		// A search over some frames: what each question was answered is kept, and the search goes over them again up to the first
		// one open. The questions come in the same order while the way is as it was; it begins anew when a look is added (one thrown over a rail).
		struct Answer
		{
			Met  met;
			bool yes = false;
		};
		std::vector<Answer>  answers;
		std::optional<Point> answersFor;  // where our player lay

		std::chrono::duration<double, std::milli> longest{};   // frame of this search
		int                                       frames = 0;  // of it

		Point ToPoint(const RE::NiPoint3& a_at) { return { a_at.x, a_at.y, a_at.z }; }

		// What does not shut a way though a ray meets it: people and beasts, loose things, and a door anybody can open
		// (one whose use a script blocks, or a locked one, nobody can).
		bool Passes(RE::TESObjectREFR* a_ref)
		{
			if (!a_ref) {
				return false;
			}
			if (a_ref->As<RE::Actor>()) {
				return true;
			}
			const auto base = a_ref->GetBaseObject();
			if (!base) {
				return false;
			}
			if (base->Is(RE::FormType::Door)) {
				const auto lock = a_ref->GetLock();
				return !a_ref->IsActivationBlocked() && (!lock || !lock->IsLocked());
			}
			return base->IsInventoryObject() || base->Is(RE::FormType::MovableStatic);
		}

		RE::TESObjectCELL* CellAt(RE::PlayerCharacter* a_player, const Point& a_at)
		{
			const auto cell = a_player->GetParentCell();
			if (!cell || cell->IsInteriorCell()) {
				return cell;
			}
			const auto tes = RE::TES::GetSingleton();
			return tes ? tes->GetCell({ a_at.x, a_at.y, a_at.z }) : nullptr;
		}

		// The engine's own pick (bhkWorld::PickObject, slot 0x33, +104BE80), on the character controllers' layer in our
		// player's own collision group: it meets what stops our player, an invisible wall too, and never their own body (as Pings).
		Met Ray(RE::PlayerCharacter* a_player, Point a_from, const Point& a_to)
		{
			const auto cell = CellAt(a_player, a_from);
			const auto end = CellAt(a_player, a_to);
			const auto physics = cell && cell->IsAttached() && end && end->IsAttached() ? cell->GetbhkWorld() : nullptr;
			if (!physics) {
				return { Met::kFar };
			}
			const float scale = RE::bhkWorld::GetWorldScale();
			RE::CFilter own{};
			a_player->GetCollisionFilterInfo(own);
			for (int i = 0; i < PASSED; ++i) {
				const float length = SafeSpot::Between(a_from, a_to);
				if (length <= PAST) {
					return {};
				}
				RE::bhkPickData pick;
				pick.rayInput.from = RE::hkVector4{ a_from.x * scale, a_from.y * scale, a_from.z * scale, 0.0f };
				pick.rayInput.to = RE::hkVector4{ a_to.x * scale, a_to.y * scale, a_to.z * scale, 0.0f };
				pick.rayInput.filterInfo.SetSystemGroup(own.GetSystemGroup());
				pick.rayInput.filterInfo.SetCollisionLayer(RE::COL_LAYER::kCharController);
				physics->PickObject(pick);
				if (pick.pickFailed) {
					return { Met::kLater };
				}
				if (!pick.rayOutput.HasHit()) {
					return {};
				}
				const auto ref = RE::TESHavokUtilities::FindCollidableRef(*pick.rayOutput.rootCollidable);
				if (!Passes(ref)) {
					return { Met::kThing, ref ? ref->GetFormID() : 0 };
				}
				const float on = (std::min)(1.0f, pick.rayOutput.hitFraction + PAST / length);
				a_from = { a_from.x + (a_to.x - a_from.x) * on, a_from.y + (a_to.y - a_from.y) * on, a_from.z + (a_to.z - a_from.z) * on };
			}
			return {};
		}

		Met Along(RE::PlayerCharacter* a_player, const Point& a_from, const Point& a_to)
		{
			const float length = std::hypot(a_to.x - a_from.x, a_to.y - a_from.y);
			const float across = length > 1.0f ? (a_from.y - a_to.y) / length : 1.0f;
			const float along = length > 1.0f ? (a_to.x - a_from.x) / length : 0.0f;
			Met         met;
			for (const float aside : SafeSpot::RAYS_ASIDE) {
				const float x = across * aside, y = along * aside;
				const Met   one = Ray(a_player, { a_from.x + x, a_from.y + y, a_from.z + CHEST }, { a_to.x + x, a_to.y + y, a_to.z + CHEST });
				if (one.what == Met::kThing) {
					return one;
				}
				if (one.what != Met::kNothing) {
					met = one;
				}
			}
			return met;
		}

		Met Down(RE::PlayerCharacter* a_player, const Point& a_at)
		{
			return Ray(a_player, { a_at.x, a_at.y, a_at.z + GROUND_ABOVE }, { a_at.x, a_at.y, a_at.z - GROUND_BELOW });
		}

		// Whether our player stands there in peace: nothing they would be put back into, and nowhere they may not be (a house
		// they were told to leave, a cell).
		bool Calm(RE::PlayerCharacter* a_player)
		{
			const auto state = a_player->AsActorState();
			const auto ui = RE::UI::GetSingleton();
			const auto controls = RE::ControlMap::GetSingleton();
			const auto& data = a_player->GetPlayerRuntimeData();
			return state && !a_player->IsDead() && !state->IsBleedingOut() && state->GetKnockState() == RE::KNOCK_STATE_ENUM::kNormal && !a_player->IsInCombat() &&
			       !a_player->IsInMidair() && !state->IsSwimming() && !a_player->IsOnMount() && !(ui && ui->GameIsPaused()) && controls && controls->IsMovementControlsEnabled() &&
			       !(data.currentPrisonFaction && data.jailSentence > 0) && !a_player->IsTrespassing();
		}

		// A script of a trap's name on it, its parents' too (TrapBase, TrapTriggerBase and theirs): what Traps shares, and all it does not.
		bool ScriptedTrap(RE::TESObjectREFR* a_ref)
		{
			const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			const auto policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			if (!policy) {
				return false;
			}
			const auto          handle = policy->GetHandleForObject(a_ref->GetFormType(), a_ref);
			RE::BSSpinLockGuard guard{ vm->attachedScriptsLock };
			const auto          it = vm->attachedScripts.find(handle);
			if (it == vm->attachedScripts.end()) {
				return false;
			}
			for (const auto& script : it->second) {
				const auto object = script.get();
				int        depth = 0;
				for (const RE::BSScript::ObjectTypeInfo* type = object ? object->GetTypeInfo() : nullptr; type && depth < 16; type = type->GetParent(), ++depth) {
					const auto name = type->GetName();
					if (name && _strnicmp(name, "trap", 4) == 0) {
						return true;
					}
				}
			}
			return false;
		}

		bool Safe(RE::PlayerCharacter* a_player, const Point& a_at)
		{
			const RE::NiPoint3 at{ a_at.x, a_at.y, a_at.z };
			const auto         cell = CellAt(a_player, a_at);
			const auto         lists = RE::ProcessLists::GetSingleton();
			if (!cell || !cell->IsAttached() || !lists) {
				return false;
			}
			for (const auto* handles : { &lists->highActorHandles, &lists->middleHighActorHandles }) {
				for (const auto& handle : *handles) {
					const auto actor = handle.get();
					if (!actor || actor.get() == a_player || actor->IsDead() || actor->IsDisabled() || actor->IsDeleted() || !actor->Is3DLoaded() || RemotePlayers::IsOurs(actor.get()) ||
						Followers::IsFollower(actor->GetFormID()) || at.GetDistance(actor->GetPosition()) > SafeSpot::HOSTILE_NEAR) {
						continue;
					}
					if (actor->IsHostileToActor(a_player)) {
						return false;
					}
				}
			}
			std::vector<RE::NiPointer<RE::TESObjectREFR>> around;  // their scripts are looked at after the cell's own lock is let go
			cell->ForEachReferenceInRange(at, SafeSpot::TRAP_NEAR, [&](RE::TESObjectREFR* a_ref) {
				if (a_ref && !a_ref->IsDisabled() && !a_ref->IsDeleted()) {
					around.emplace_back(a_ref);
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
			return std::ranges::none_of(around, [](const auto& a_ref) { return a_ref->Is(RE::FormType::PlacedHazard) || Traps::IsTrap(a_ref.get()) || ScriptedTrap(a_ref.get()); });
		}
	}

	std::optional<SafeSpot::Place> PlaceOf(RE::PlayerCharacter* a_player)
	{
		const auto cell = a_player->GetParentCell();
		if (!cell) {
			return std::nullopt;
		}
		if (cell->IsInteriorCell()) {
			return SafeSpot::Place{ .cell = cell->GetFormID() };
		}
		const auto world = a_player->GetWorldspace();
		return world ? std::optional{ SafeSpot::Place{ .world = world->GetFormID() } } : std::nullopt;
	}

	void Walk(RE::PlayerCharacter* a_player, SafeSpot::Clock::time_point a_now, bool a_up)
	{
		if (MoveWaits(a_player)) {
			return;
		}
		const auto changed = [] {
			answers.clear();
			answersFor.reset();
		};
		const auto place = PlaceOf(a_player);
		const auto at = ToPoint(a_player->GetPosition());
		if (!place || !std::isfinite(at.x) || !std::isfinite(at.y) || !std::isfinite(at.z)) {
			return;
		}
		const bool looks = a_now - lookedAt >= SafeSpot::LOOK_EVERY;
		const bool calm = looks && a_up && Calm(a_player);
		if (looks) {
			lookedAt = a_now;
		}
		if (!looks || !way.Due(*place, at, calm)) {
			if (way.Passed(*place, at)) {
				changed();
			}
			return;
		}
		changed();
		SafeSpot::Sample sample{ .at = at, .heading = a_player->GetAngleZ(), .calm = calm };
		sample.ground = Down(a_player, at).what == Met::kThing;
		if (const auto stands = way.Keep(*place, sample, [&](const Point& a_from, const Point& a_to) { return Along(a_player, a_from, a_to); })) {
			logs::info("SafeSpots: {:08X} stands in the step our player just took to ({:.0f},{:.0f},{:.0f})", stands->ref, at.x, at.y, at.z);
		}
	}

	std::optional<Protocol::GroupDown> Offer(RE::PlayerCharacter* a_player)
	{
		const auto place = PlaceOf(a_player);
		const auto lies = ToPoint(a_player->GetPosition());
		if (!place) {
			return std::nullopt;
		}
		if (!answersFor || SafeSpot::Between(*answersFor, lies) > SafeSpot::STEP) {
			answers.clear();
			answersFor = lies;
			longest = {};
			frames = 0;
		}
		const auto  began = SafeSpot::Clock::now();
		std::size_t next = 0;
		int         looks = 0;
		bool        open = false;  // a question has no answer yet: what comes after it is not asked
		const auto  ask = [&](auto&& a_make) -> Answer {
			if (next < answers.size()) {
				return answers[next++];
			}
			if (open) {
				return { .met = { Met::kLater } };
			}
			const Answer made = a_make();
			if (made.met.what == Met::kLater) {
				open = true;
				return made;
			}
			answers.push_back(made);
			++next;
			return made;
		};
		const auto cast = [&](auto&& a_ray) {
			return ask([&]() -> Answer { return { .met = ++looks > LOOKS_A_FRAME ? Met{ Met::kLater } : a_ray() }; }).met;
		};
		const auto found = way.Find(
			*place, *answersFor, [&](const Point& a_from, const Point& a_to) { return cast([&] { return Along(a_player, a_from, a_to); }); },
			[&](const Point& a_at) {
				// Not known (kLater, kFar) is no ground gone: the search ends as open, or at the next step.
				return cast([&] { return Down(a_player, a_at); }).what != Met::kNothing;
			},
			[&](const Point& a_at) { return ask([&]() -> Answer { return { .yes = Safe(a_player, a_at) }; }).yes; });
		longest = (std::max)(longest, std::chrono::duration<double, std::milli>(SafeSpot::Clock::now() - began));
		++frames;
		if (open || found.later) {
			return std::nullopt;
		}
		if (static bool said = false; !std::exchange(said, true)) {
			logs::info("SafeSpots: the way back ({} places) was looked at in {} frames, the longest took {:.2f} ms", way.Size(), frames, longest.count());
		}
		answers.clear();
		answersFor.reset();
		Protocol::GroupDown word{ .kind = Protocol::GroupDown::kOffer, .cell = place->cell, .world = place->world, .lies = { lies.x, lies.y, lies.z }, .shut = found.shut };
		if (found.spot) {
			word.spot = true;
			word.at = { found.spot->at.x, found.spot->at.y, found.spot->at.z };
			word.heading = found.spot->heading;
		}
		return word;
	}

	bool MoveWaits(RE::PlayerCharacter* a_player)
	{
		// The engine's own queue for our player, taken by their next update (+743090; 1.5.97 the same field).
		const auto& target = a_player->GetPlayerRuntimeData().queuedTargetLoc;
		if (!target.isValid) {
			return false;
		}
		const auto cell = a_player->GetParentCell();
		const bool inside = cell && cell->IsInteriorCell();
		if (target.interior ? target.interior != cell : (inside || target.world != a_player->GetWorldspace())) {
			return true;
		}
		return target.location.GetDistance(a_player->GetPosition()) > LANDED_WITHIN;
	}

	std::size_t Kept() { return way.Size(); }

	void Clear()
	{
		way.Clear();
		answers.clear();
		answersFor.reset();
		lookedAt = {};
	}
}
