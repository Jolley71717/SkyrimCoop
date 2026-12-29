#include "game/SafeSpots.h"

#include "game/Followers.h"
#include "game/LocalPlayer.h"
#include "game/MetBody.h"
#include "game/RemotePlayers.h"
#include "game/Traps.h"
#include "game/Water.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <limits>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace SafeSpots
{
	namespace
	{
		using MetBody::LayerOf;
		using MetBody::Owner;
		using MetBody::OwnerOf;
		using MetBody::RefOf;
		using SafeSpot::Met;
		using SafeSpot::Point;

		constexpr float CHEST = 64.0f;          // above the feet: over kerbs and stairs, under a lintel
		constexpr float GROUND_ABOVE = 32.0f;   // the ground is looked for from this far above a place ...
		constexpr float GROUND_BELOW = 128.0f;  // ... to this far under it
		constexpr float PAST = 2.0f;            // a ray goes on this far behind what does not count
		constexpr int   PASSED = 6;             // such things one ray goes past
		constexpr int   TRIGGERS = 32;          // ... and trigger boxes, which hold no one up
		constexpr int   LOOKS_A_FRAME = 8;      // of a search, each a sweep or a ray: the engine turns rays away once a frame's took too long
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

		// What the physics world was asked since the game started (dev channel `downed`).
		struct Asked
		{
			std::uint64_t rays = 0, sweeps = 0, met = 0, owners = 0;
		};
		Asked asked;

		std::chrono::duration<double, std::milli> longest{};   // frame of this search
		int                                       frames = 0;  // of it

		Point ToPoint(const RE::NiPoint3& a_at) { return { a_at.x, a_at.y, a_at.z }; }

		// What a sweep or a ray met belongs to.
		SafeSpot::Kind KindOf(RE::TESObjectREFR* a_ref)
		{
			using SafeSpot::Kind;
			if (!a_ref) {
				return Kind::kFixed;
			}
			if (a_ref->As<RE::Actor>()) {
				return Kind::kActor;
			}
			const auto base = a_ref->GetBaseObject();
			if (!base) {
				return Kind::kFixed;
			}
			if (base->Is(RE::FormType::Door)) {
				const auto lock = a_ref->GetLock();
				return !a_ref->IsActivationBlocked() && (!lock || !lock->IsLocked()) ? Kind::kOpen : Kind::kShut;
			}
			if (base->Is(RE::FormType::Activator) || base->Is(RE::FormType::TalkingActivator)) {
				return Kind::kActivator;
			}
			return base->IsInventoryObject() || base->Is(RE::FormType::MovableStatic) ? Kind::kLoose : Kind::kFixed;
		}

		// The trigger volumes among the collision layers, by the load order's own records.
		std::uint64_t TriggerLayers()
		{
			static const std::uint64_t mask = [] {
				std::uint64_t out = SafeSpot::TRIGGER_LAYERS;
				if (const auto data = RE::TESDataHandler::GetSingleton()) {
					for (const auto layer : data->GetFormArray<RE::BGSCollisionLayer>()) {
						if (layer && layer->collisionIdx < 64 && layer->flags.any(RE::BGSCollisionLayer::FLAG::kTriggerVolume)) {
							out |= std::uint64_t{ 1 } << layer->collisionIdx;
						}
					}
				}
				return out;
			}();
			return mask;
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
			for (int i = 0, triggers = 0; i < PASSED; ++i) {
				const float length = SafeSpot::Between(a_from, a_to);
				if (length <= PAST) {
					return {};
				}
				RE::bhkPickData pick;
				pick.rayInput.from = RE::hkVector4{ a_from.x * scale, a_from.y * scale, a_from.z * scale, 0.0f };
				pick.rayInput.to = RE::hkVector4{ a_to.x * scale, a_to.y * scale, a_to.z * scale, 0.0f };
				pick.rayInput.filterInfo.SetSystemGroup(own.GetSystemGroup());
				pick.rayInput.filterInfo.SetCollisionLayer(RE::COL_LAYER::kCharController);
				Owner owner;
				++asked.rays;
				{
					// The pick takes this lock itself and lets it go before it returns. A reader within a reader always gets in: a writer
					// that waits leaves no mark, it only tries again until nobody reads (+CE3250 and +CE32D0; SE +C072D0 and +C07350).
					RE::BSReadLockGuard guard{ physics->worldLock };
					physics->PickObject(pick);
					if (pick.pickFailed) {
						return { Met::kLater };
					}
					if (!pick.rayOutput.HasHit()) {
						return {};
					}
					owner = OwnerOf(*pick.rayOutput.rootCollidable);
				}
				++asked.met;
				++asked.owners;
				if (SafeSpot::Triggers(owner.layer, TriggerLayers())) {
					i -= ++triggers <= TRIGGERS ? 1 : 0;  // not one of PASSED
				} else if (const auto kind = KindOf(RefOf(owner)); !SafeSpot::Passes(owner.layer, kind)) {
					return { Met::kThing, owner.ref, SafeSpot::Moves(kind) };
				}
				const float on = (std::min)(1.0f, pick.rayOutput.hitFraction + PAST / length);
				a_from = { a_from.x + (a_to.x - a_from.x) * on, a_from.y + (a_to.y - a_from.y) * on, a_from.z + (a_to.z - a_from.z) * on };
			}
			return {};
		}

		// The bodies a sweep meets, each once. Laid out as hkpCdPointCollector (its destructor, AddCdPoint and Reset in this order).
		struct Bodies
		{
			virtual ~Bodies() = default;
			virtual void AddCdPoint(const RE::hkpCdPoint& a_point)
			{
				const auto root = [](const RE::hkpCdBody* a_body) {
					while (a_body && a_body->parent) {
						a_body = a_body->parent;
					}
					return static_cast<const RE::hkpCollidable*>(a_body);
				};
				const auto body = root(a_point.cdBodyA) == own ? root(a_point.cdBodyB) : root(a_point.cdBodyA);
				if (!body || SafeSpot::Triggers(LayerOf(*body), triggers) || std::find(met.begin(), met.begin() + count, body) != met.begin() + count) {
					return;
				}
				if (count == met.size()) {
					more = true;
					return;
				}
				met[count++] = body;
			}
			virtual void Reset() {}

			float                                    earlyOutDistance = (std::numeric_limits<float>::max)();  // 08: all of them, not the first alone
			std::uint32_t                            pad0C = 0;
			const RE::hkpCollidable*                 own = nullptr;
			std::uint64_t                            triggers = 0;  // the layers left out
			std::array<const RE::hkpCollidable*, 32> met{};
			std::size_t                              count = 0;
			bool                                     more = false;
		};
		static_assert(offsetof(Bodies, earlyOutDistance) == 0x08);

		// A ball of this radius swept along the step at the height of the chest, by the world's own linear cast (+B59D80; 1.5.97
		// +A7B4C0), set up as the engine does for a projectile with a radius (+868130; 1.5.97 +7BBF90): a sphere shape and a
		// collidable of its own that are in no world, under the world's read lock. The layer and the group are the rays': shapes
		// and rays are asked by the same function what they meet (+107C870).
		Met Along(RE::PlayerCharacter* a_player, const Point& a_from, const Point& a_to, float a_wide)
		{
			const auto cell = CellAt(a_player, a_from);
			const auto end = CellAt(a_player, a_to);
			const auto physics = cell && cell->IsAttached() && end && end->IsAttached() ? cell->GetbhkWorld() : nullptr;
			const auto world = physics ? physics->GetWorld1() : nullptr;
			if (!world) {
				return { Met::kFar };
			}
			if (SafeSpot::Between(a_from, a_to) < 1.0f) {
				return {};
			}
			const float scale = RE::bhkWorld::GetWorldScale();
			RE::CFilter filter{};
			{
				RE::CFilter own{};
				a_player->GetCollisionFilterInfo(own);
				filter.SetSystemGroup(own.GetSystemGroup());
				filter.SetCollisionLayer(RE::COL_LAYER::kCharController);
			}

			alignas(16) std::byte memory[sizeof(RE::hkpSphereShape)]{};
			using Make = RE::hkpSphereShape*(void*, float);
			static REL::Relocation<Make> make{ RELOCATION_ID(59663, 60349) };  // +B3A8F0; SE +A5C510
			const auto                   ball = make(memory, a_wide * scale);

			alignas(16) float at[16]{ 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, a_from.x * scale, a_from.y * scale, (a_from.z + CHEST) * scale, 0 };  // an hkTransform
			static_assert(sizeof(at) == sizeof(RE::hkTransform));

			alignas(16) std::byte room[sizeof(RE::hkpCollidable)]{};
			const auto            body = reinterpret_cast<RE::hkpCollidable*>(room);
			body->shape = ball;
			body->shapeKey = RE::HK_INVALID_SHAPE_KEY;
			body->motion = at;
			body->forceCollideOntoPpu = 8;
			body->broadPhaseHandle.ownerOffset = static_cast<std::int8_t>(-static_cast<int>(offsetof(RE::hkpCollidable, broadPhaseHandle)));
			body->broadPhaseHandle.objectQualityType = -1;
			body->broadPhaseHandle.collisionFilterInfo = filter;
			body->boundingVolumeData.min[0] = 1;  // none worked out (+B3B520)
			body->allowedPenetrationDepth = -1.0f;

			RE::hkpLinearCastInput input{};
			input.to = RE::hkVector4{ a_to.x * scale, a_to.y * scale, (a_to.z + CHEST) * scale, 0.0f };
			input.maxExtraPenetration = input.startPointTolerance = std::numeric_limits<float>::epsilon();

			Bodies met;
			met.own = body;
			met.triggers = TriggerLayers();
			std::array<Owner, std::tuple_size_v<decltype(met.met)>> owners{};
			++asked.sweeps;
			{
				RE::BSReadLockGuard guard{ physics->worldLock };
				auto&               collector = reinterpret_cast<RE::hkpCdPointCollector&>(met);
				world->LinearCast(body, input, collector, &collector);  // what it stands in at the start counts too
				for (std::size_t i = 0; i < met.count; ++i) {
					owners[i] = OwnerOf(*met.met[i]);
				}
			}
			asked.met += met.count;
			asked.owners += met.count;
			Met stands = met.more ? Met{ .what = Met::kThing, .moves = true } : Met{};  // more than it holds: what they are is not known
			for (std::size_t i = 0; i < met.count; ++i) {
				const auto kind = KindOf(RefOf(owners[i]));
				if (SafeSpot::Passes(owners[i].layer, kind)) {
					continue;
				}
				if (stands.what == Met::kNothing || (SafeSpot::Moves(kind) && !stands.moves)) {
					stands = { Met::kThing, owners[i].ref, SafeSpot::Moves(kind) };  // the gate is named, not the wall beside it
				}
			}
			return stands;
		}

		// The radius of our player's own body (a werewolf's is another), as their character controller was made with.
		float Body(RE::PlayerCharacter* a_player)
		{
			const auto  controller = a_player->GetCharController();
			const float radius = controller ? controller->radius / RE::bhkWorld::GetWorldScale() : 0.0f;
			return radius >= 4.0f && radius <= 64.0f ? radius : SafeSpot::BODY;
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

		bool Safe(RE::PlayerCharacter* a_player, const SafeSpot::Sample& a_sample)
		{
			const RE::NiPoint3 at{ a_sample.at.x, a_sample.at.y, a_sample.at.z };
			const auto         cell = CellAt(a_player, a_sample.at);
			const auto         lists = RE::ProcessLists::GetSingleton();
			if (!cell || !cell->IsAttached() || !lists || SafeSpot::Drowned(at.z, a_sample.water, Water::HeightAt(at, cell))) {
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
		const float body = Body(a_player);
		const auto  sweep = [&](const Point& a_from, const Point& a_to, float a_wide) { return Along(a_player, a_from, a_to, a_wide); };
		const bool  looks = a_now - lookedAt >= SafeSpot::LOOK_EVERY;
		const bool  calm = looks && a_up && Calm(a_player);
		if (looks) {
			lookedAt = a_now;
		}
		if (!looks || !way.Due(*place, at, calm)) {
			if (way.Passed(*place, at, body, sweep)) {
				changed();
			}
			return;
		}
		changed();
		SafeSpot::Sample sample{ .at = at, .heading = a_player->GetAngleZ(), .calm = calm };
		sample.ground = Down(a_player, at).what == Met::kThing;
		sample.water = Water::HeightAt(a_player->GetPosition(), a_player->GetParentCell());
		if (const auto stands = way.Keep(*place, sample, body, sweep)) {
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
			*place, *answersFor, Body(a_player), [&](const Point& a_from, const Point& a_to, float a_wide) { return cast([&] { return Along(a_player, a_from, a_to, a_wide); }); },
			[&](const Point& a_at) {
				// Not known (kLater, kFar) is no ground gone: the search ends as open, or at the next step.
				return cast([&] { return Down(a_player, a_at); }).what != Met::kNothing;
			},
			[&](const SafeSpot::Sample& a_sample) { return ask([&]() -> Answer { return { .yes = Safe(a_player, a_sample) }; }).yes; });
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

	std::string Describe()
	{
		return std::format("way={} rays={} sweeps={} met={} owners={}", way.Size(), asked.rays, asked.sweeps, asked.met, asked.owners);
	}

	void Clear()
	{
		way.Clear();
		answers.clear();
		answersFor.reset();
		lookedAt = {};
	}
}
