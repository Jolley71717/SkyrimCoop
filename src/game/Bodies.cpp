#include "game/Bodies.h"

#include "ActionLog.h"
#include "DevLine.h"
#include "Numbers.h"
#include "game/ActorEngine.h"
#include "game/BodyRules.h"
#include "game/CameraView.h"
#include "game/MarkerRules.h"
#include "game/NpcSync.h"
#include "game/Pairs.h"
#include "game/SharedRolls.h"
#include "game/Water.h"
#include "net/FormsCommand.h"

#include <algorithm>
#include <chrono>
#include <format>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <xmmintrin.h>

namespace Bodies
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		using namespace std::chrono_literals;
		using BodyRules::Vec;
		using Key = Protocol::NpcKey;

		// The runners' bodies are looked at this often while they settle, and the waiting rests tried this often.
		constexpr auto        WATCH_EVERY = 250ms;
		constexpr auto        LAY_EVERY = 500ms;
		constexpr std::size_t MAX_WATCHED = 64;
		// A skeleton is walked whole: the cap is only against a 3D gone wrong, far past any real skeleton (an extended
		// skeleton has several hundred nodes). A walk cut short would leave bones out, and a body is laid whole or not.
		constexpr std::size_t MAX_NODES = 8192;
		constexpr int         MAX_DEPTH = 96;

		std::uint32_t ourId = 0;
		bool          active = false;

		// A body below an actor's root: its name and pose, its body here, and what it is (BodyRules::OfRagdoll).
		struct BoneBody
		{
			Protocol::Bone    bone;
			RE::bhkRigidBody* body = nullptr;
			RE::BSFixedString node;
			BodyRules::Part   part = BodyRules::Part::kPlain;
			RE::NiAVObject*   at = nullptr;  // its node, and the nearest one above it with a body of the ragdoll: for the probe,
			RE::NiAVObject*   on = nullptr;  // good only while the 3D is
		};

		struct Watch
		{
			BodyRules::Settle settle;
			bool              handedOver = false;  // another game runs it now (counted once)
		};

		std::map<Key, Clock::time_point>  dying;      // deaths this game said, their fall not read yet: since when
		std::map<Key, Watch>              watches;    // our NPCs' bodies settling
		std::map<Key, BodyRules::Down>    down;       // copies with a rest waiting: how long each has lain here
		// Copies whose laying waits for our player to look away: how each lies, and whether it, and its runner's place, can be reached.
		struct Wait
		{
			BodyRules::Lying lying;
			BodyRules::Asked here;
			BodyRules::Asked there;
			bool             said = false;
		};
		std::map<Key, Wait> inView;
		BodyRules::Waiting                waiting;
		std::vector<Protocol::Body>       outbox;
		std::optional<Clock::time_point>  nextWatch;
		std::optional<Clock::time_point>  nextLay;

		struct Counts
		{
			std::uint64_t deaths = 0, fallsSent = 0, fallsEarly = 0, restsSent = 0, gaveUp = 0, notWhole = 0, lost = 0, unwatched = 0, handedOver = 0;
			std::uint64_t fallsHeard = 0, restsHeard = 0, catchUps = 0, fallsPushed = 0, laid = 0, left = 0, ours = 0, tooFar = 0, partial = 0, moved = 0;
			std::uint64_t restored = 0, badPoses = 0, waitedSeen = 0, laidSeen = 0, movedSince = 0, outOfReach = 0;
		};
		Counts counts;

		// Of which life of a levelled NPC a body of ours is (Protocol::Body::life).
		std::uint32_t LifeOfBody(const Key& a_key) { return a_key.IsSpawn() ? 0 : SharedRolls::LifeHere(a_key.id, true); }

		// ---- the engine ----

		// Every rigid body below a_node, those of worn and carried things too: the engine hangs a weapon under the skeleton with
		// its mesh's body and names its node "Weapon  (<its form id>)" (+21A4B0); a bow's body is on a node inside,
		// Bow_MidBone. A quiver has none: the engine takes them off as it hangs it (+21F3B0, +104DA10). The mesh's
		// collision object is a plain one; hanging it, the engine moves the body to a new bhkAttachmentCollisionObject (+21F3B0
		// calls +21F1D0; +6C7E50 does the same; 1.5.97: +1CD130 ID 15567, +623D00 ID 37585). That class is a blended one too, as a
		// ragdoll's bones are, and alone answers AsBhkAttachmentCollisionObject (vtable slot 0x14; +107F9E0, 1.5.97 +DD9A80 ID 76700).
		void FindBones(RE::NiAVObject* a_node, std::vector<BoneBody>& a_out, std::size_t& a_seen, int a_depth, RE::NiAVObject* a_on = nullptr)
		{
			if (!a_node || a_depth > MAX_DEPTH || ++a_seen > MAX_NODES) {
				return;
			}
			if (const auto collision = a_node->collisionObject.get()) {
				if (const auto niCollision = netimmerse_cast<RE::bhkNiCollisionObject*>(collision)) {
					if (const auto body = niCollision->body ? netimmerse_cast<RE::bhkRigidBody*>(niCollision->body.get()) : nullptr) {
						BoneBody one;
						one.bone.name = BodyRules::NameHash(std::string_view{ a_node->name.c_str() ? a_node->name.c_str() : "" });
						one.body = body;
						one.node = a_node->name;
						one.part = collision->AsBhkAttachmentCollisionObject() ? BodyRules::Part::kHung :
						           collision->AsBhkBlendCollisionObject()      ? BodyRules::Part::kRagdoll :
						                                                         BodyRules::Part::kPlain;
						one.at = a_node;
						one.on = a_on;
						if (one.part == BodyRules::Part::kRagdoll) {
							a_on = a_node;
						}
						a_out.push_back(one);
					}
				}
			}
			const auto below = a_out.size();
			if (const auto node = a_node->AsNode()) {
				for (const auto& child : node->GetChildren()) {
					FindBones(child.get(), a_out, a_seen, a_depth + 1, a_on);
				}
			}
			if (below > 0 && a_out[below - 1].at == a_node && a_out[below - 1].part == BodyRules::Part::kPlain &&
				std::any_of(a_out.begin() + static_cast<std::ptrdiff_t>(below), a_out.end(), [](const BoneBody& a_one) { return a_one.part == BodyRules::Part::kRagdoll; })) {
				a_out[below - 1].part = BodyRules::Part::kPlainBone;
			}
		}

		Vec FromHavok(const RE::hkVector4& a_v, float a_scale)
		{
			alignas(16) float f[4];
			_mm_store_ps(f, a_v.quad);
			return { f[0] * a_scale, f[1] * a_scale, f[2] * a_scale };
		}

		// Which of an actor's bodies: its ragdoll's, those its runner says (KeepSaid), or every one.
		enum class Take
		{
			kRagdoll,
			kSaid,
			kAll
		};

		// An actor's bones, with their poses in game units (a broken one too, counted: BodyRules::Broken, whoever asks refuses the whole).
		std::vector<BoneBody> BonesOf(RE::Actor* a_actor, Take a_take = Take::kRagdoll)
		{
			std::vector<BoneBody> found;
			std::size_t           seen = 0;
			FindBones(a_actor ? a_actor->Get3D() : nullptr, found, seen, 0);
			const auto inverse = RE::bhkWorld::GetWorldScaleInverse();
			for (auto& one : found) {
				RE::hkVector4    at;
				RE::hkQuaternion rot;
				one.body->GetPosition(at);
				one.body->GetRotation(rot);
				alignas(16) float q[4];
				_mm_store_ps(q, rot.vec.quad);
				const auto p = FromHavok(at, inverse);
				one.bone.x = p.x;
				one.bone.y = p.y;
				one.bone.z = p.z;
				one.bone.rot = BodyRules::RotationOf({ q[0], q[1], q[2], q[3] });
			}
			if (a_take == Take::kRagdoll) {
				BodyRules::KeepRagdoll(found);
			} else if (a_take == Take::kSaid) {
				BodyRules::KeepSaid(found);
			}
			counts.badPoses += std::ranges::count_if(found, [](const BoneBody& a_one) { return BodyRules::Broken(a_one.bone); });
			return found;
		}

		std::vector<Protocol::Bone> JustBones(const std::vector<BoneBody>& a_bones)
		{
			std::vector<Protocol::Bone> out;
			out.reserve(a_bones.size());
			for (const auto& one : a_bones) {
				out.push_back(one.bone);
			}
			return out;
		}

		// All of an actor's bodies parted: its ragdoll's, and what it carries.
		BodyRules::Parted<BoneBody> PartedOf(RE::Actor* a_actor) { return BodyRules::PartedOf(BonesOf(a_actor, Take::kAll)); }

		// Why a body is not laid whole, for the log: the case and the bone.
		std::string WhyNot(const BodyRules::Fitting& a_fitting, const std::vector<BoneBody>& a_bones)
		{
			const auto it = std::find_if(a_bones.begin(), a_bones.end(), [&](const BoneBody& a_one) { return a_one.bone.name == a_fitting.name; });
			const auto node = it != a_bones.end() ? it->node.c_str() : nullptr;
			return std::format("{} ({})", BodyRules::Say(a_fitting.fit), node ? node : "-");
		}

		// The bone of that name in a list (none: not in it).
		const Protocol::Bone* Named(const std::vector<Protocol::Bone>& a_bones, std::uint32_t a_name)
		{
			const auto it = std::find_if(a_bones.begin(), a_bones.end(), [&](const Protocol::Bone& a_bone) { return a_bone.name == a_name; });
			return it != a_bones.end() ? &*it : nullptr;
		}

		// The pelvis: the bone whose node name holds "pelvis", else the first (a creature's root).
		const BoneBody* Pelvis(RE::Actor* a_actor, const std::vector<BoneBody>& a_bones)
		{
			if (a_bones.empty()) {
				return nullptr;
			}
			(void)a_actor;
			for (const auto& one : a_bones) {
				if (one.bone.name == BodyRules::NameHash("NPC Pelvis [Pelv]") || one.bone.name == BodyRules::NameHash("Pelvis")) {
					return &one;
				}
			}
			return &a_bones.front();
		}

		Vec VelocityOf(RE::bhkRigidBody* a_body)
		{
			const auto hk = a_body ? a_body->GetRigidBody() : nullptr;
			return hk ? FromHavok(hk->motion.linearVelocity, RE::bhkWorld::GetWorldScaleInverse()) : Vec{};
		}

		std::pair<std::uint32_t, std::uint32_t> SpaceOf(const RE::TESObjectREFR* a_ref)
		{
			const auto cell = a_ref->GetParentCell();
			if (cell && cell->IsInteriorCell()) {
				return { cell->GetFormID(), 0 };
			}
			const auto world = a_ref->GetWorldspace();
			return { 0, world ? world->GetFormID() : 0 };
		}

		Vec At(const RE::TESObjectREFR* a_ref)
		{
			const auto p = a_ref->GetPosition();
			return { p.x, p.y, p.z };
		}

		// Whether any of these bones is in our player's view: inside its edges and a little past them, a wall before it or not.
		// With no camera nothing can be said: taken as seen.
		bool Seen(const std::vector<Protocol::Bone>& a_bones)
		{
			const auto camera = RE::Main::WorldRootCamera();
			return !camera || std::ranges::any_of(a_bones, [&](const Protocol::Bone& a_bone) {
				const auto at = CameraView::Project(camera, { a_bone.x, a_bone.y, a_bone.z });
				return at && MarkerRules::InView(at->x, at->y, BodyRules::VIEW_EDGE);
			});
		}

		// How far the game lets a player activate (fActivatePickLength, 180 unless an ini says otherwise).
		float ActivateReach()
		{
			const auto ini = RE::INISettingCollection::GetSingleton();
			const auto setting = ini ? ini->GetSetting("fActivatePickLength:Interface") : nullptr;
			const auto reach = setting ? setting->GetFloat() : 0.0f;
			return std::isfinite(reach) && reach > 0.0f ? reach : 180.0f;
		}

		// Whether a player can swim to one of these bones.
		bool Swum(const std::vector<Protocol::Bone>& a_bones, RE::TESObjectCELL* a_cell)
		{
			const auto tes = RE::TES::GetSingleton();
			return tes && a_cell && std::ranges::any_of(a_bones, [&](const Protocol::Bone& a_bone) {
				const RE::NiPoint3 at{ a_bone.x, a_bone.y, a_bone.z };
				float              land = 0.0f;
				const bool         known = !a_cell->IsInteriorCell() && tes->GetLandHeight(at, land) && std::isfinite(land);
				return BodyRules::Swum(at.z, Water::HeightAt(at, a_cell), known ? std::optional{ land } : std::nullopt);
			});
		}

		// Whether somebody can stand near enough to one of these bones to search the body, or swim to it, by the water and the navmesh of the cell it lies in
		// (TESObjectCELL::navMeshes, +2BCD60 reads it; a mesh's vertices 12 bytes each, its triangles 16, as +11DF890 (SE
		// +10CC730, ID 88646) takes a triangle's corners). A cell with none says nothing: reached.
		bool Reached(const RE::TESObjectREFR* a_ref, const std::vector<Protocol::Bone>& a_bones)
		{
			auto cell = a_ref->GetParentCell();
			if (const auto tes = RE::TES::GetSingleton(); tes && cell && !cell->IsInteriorCell() && !a_bones.empty()) {
				const auto& first = a_bones.front();
				if (const auto at = tes->GetCell({ first.x, first.y, first.z })) {
					cell = at;
				}
			}
			const auto meshes = cell ? cell->GetRuntimeData().navMeshes : nullptr;
			if (!meshes || meshes->navMeshes.empty()) {
				return true;
			}
			if (Swum(a_bones, cell)) {
				return true;
			}
			const auto reach = ActivateReach();
			const auto box = BodyRules::BoxOf(a_bones, reach);
			const auto corner = [](const RE::BSNavmesh& a_mesh, std::uint16_t a_i) {
				const auto& p = a_mesh.vertices[a_i].location;
				return Vec{ p.x, p.y, p.z };
			};
			for (const auto& mesh : meshes->navMeshes) {
				if (!mesh) {
					continue;
				}
				for (const auto& triangle : mesh->triangles) {
					const auto& v = triangle.vertices;
					if (triangle.triangleFlags.any(RE::BSNavmeshTriangle::TriangleFlag::kDeleted) || v[0] >= mesh->vertices.size() || v[1] >= mesh->vertices.size() ||
						v[2] >= mesh->vertices.size()) {
						continue;
					}
					const BodyRules::Floor floor{ corner(*mesh, v[0]), corner(*mesh, v[1]), corner(*mesh, v[2]) };
					if (BodyRules::Outside(box, floor)) {
						continue;
					}
					if (std::ranges::any_of(a_bones, [&](const Protocol::Bone& a_bone) { return BodyRules::Reached(floor, BodyRules::At(a_bone), reach); })) {
						return true;
					}
				}
			}
			return false;
		}

		// Writes each bone's pose (and a velocity) under its world's lock.
		template <class Fn>
		void Locked(RE::Actor* a_actor, Fn&& a_write)
		{
			const auto cell = a_actor->GetParentCell();
			const auto world = cell ? cell->GetbhkWorld() : nullptr;
			if (world) {
				RE::BSWriteLockGuard guard{ world->worldLock };
				a_write();
			} else {
				a_write();
			}
		}

		RE::hkVector4 ToHavok(const Vec& a_v)
		{
			const auto scale = RE::bhkWorld::GetWorldScale();
			return RE::hkVector4{ a_v.x * scale, a_v.y * scale, a_v.z * scale, 0.0f };
		}

		// ---- ours ----

		// Whether an actor's ragdoll has started: the engine says so, or its pelvis is a body physics moves.
		bool Ragdolling(RE::Actor* a_actor, const BoneBody* a_pelvis)
		{
			if (a_actor->IsInRagdollState()) {
				return true;
			}
			const auto hk = a_pelvis && a_pelvis->body ? a_pelvis->body->GetRigidBody() : nullptr;
			return hk && ObjectRules::Loose(static_cast<ObjectRules::Motion>(hk->motion.type.underlying()));
		}

		// Every death this game said (NpcSync: one it ran as it died, and one that died here while nobody ran it, said once
		// its claim was granted): its fall once its ragdoll starts (the blow's velocity, not the death animation's), or
		// FALL_READ_WAIT after the death; its rest once it settles.
		void WatchOurs(Clock::time_point a_now)
		{
			for (const auto& key : NpcSync::TakeDeathsSaid()) {
				++counts.deaths;
				dying.try_emplace(key, a_now);
			}
			for (auto it = dying.begin(); it != dying.end();) {
				const auto key = it->first;
				const auto actor = NpcSync::ActorOf(key);
				if (!actor || !actor->Is3DLoaded() || !actor->IsDead()) {
					++counts.lost;  // unloaded or raised before it fell
					it = dying.erase(it);
					continue;
				}
				const auto bones = BonesOf(actor.get());
				const auto pelvis = Pelvis(actor.get(), bones);
				const bool started = Ragdolling(actor.get(), pelvis);
				if (!started && a_now - it->second < BodyRules::FALL_READ_WAIT) {
					++it;
					continue;
				}
				if (!started) {
					++counts.fallsEarly;  // no ragdoll yet: what its pelvis has now
				}
				const auto [cell, worldspace] = SpaceOf(actor.get());
				auto fall = BodyRules::FallOf(key, cell, worldspace, At(actor.get()), pelvis ? VelocityOf(pelvis->body) : Vec{});
				fall.life = LifeOfBody(key);
				if (Protocol::BodyHolds(fall)) {
					outbox.push_back(fall);
					++counts.fallsSent;
				}
				if (watches.size() < MAX_WATCHED) {
					watches[key] = Watch{ BodyRules::Settle{ JustBones(bones), a_now } };
				} else {
					++counts.unwatched;
				}
				it = dying.erase(it);
			}
		}

		// Our bodies settling: said once at rest, even if the NPC changed hands meanwhile (the server takes the rest from
		// the game that said its fall).
		void SettleOurs(Clock::time_point a_now)
		{
			for (auto it = watches.begin(); it != watches.end();) {
				const auto& key = it->first;
				const auto  actor = NpcSync::ActorOf(key);
				if (!actor || !actor->Is3DLoaded() || !actor->IsDead()) {
					++counts.lost;  // unloaded or raised: nothing to say
					it = watches.erase(it);
					continue;
				}
				if (!it->second.handedOver && NpcSync::RunnerOf(key) != ourId) {
					it->second.handedOver = true;
					++counts.handedOver;  // still ours to say: we said its fall
				}
				const auto bones = BonesOf(actor.get());
				const bool falls = Ragdolling(actor.get(), Pelvis(actor.get(), bones)) && !Pairs::Held(actor.get());  // (a pair no copy is in is not known)
				if (!it->second.settle.Look(JustBones(bones), falls, a_now)) {
					++it;
					continue;
				}
				if (it->second.settle.GaveUp()) {
					++counts.gaveUp;
				}
				const auto [cell, worldspace] = SpaceOf(actor.get());
				if (auto rest = BodyRules::RestOf(key, cell, worldspace, At(actor.get()), JustBones(BonesOf(actor.get(), Take::kSaid)))) {
					rest->life = LifeOfBody(key);
					outbox.push_back(*rest);
					++counts.restsSent;
				} else {
					++counts.notWhole;  // more than MAX_BONES, a bone named twice or gone wrong: never sent in part
				}
				it = watches.erase(it);
			}
		}

		// ---- theirs ----

		// A copy that died here: every bone given its runner's fall, and what it carries, loose from now on.
		bool Push(const Protocol::Body& a_fall)
		{
			if (NpcSync::RunnerOf(a_fall.key) == ourId) {
				return true;
			}
			const auto actor = NpcSync::ActorOf(a_fall.key);
			if (!actor || !actor->Is3DLoaded() || !actor->IsDead() || LifeOfBody(a_fall.key) != a_fall.life) {
				return false;  // (a body of an older life here is another's: it stays as it lies)
			}
			const auto [bones, carried] = PartedOf(actor.get());
			const auto pelvis = Pelvis(actor.get(), bones);
			const auto hk = pelvis && pelvis->body ? pelvis->body->GetRigidBody() : nullptr;
			if (!hk || !ObjectRules::Loose(static_cast<ObjectRules::Motion>(hk->motion.type.underlying()))) {
				return false;  // not in its ragdoll yet
			}
			if (BodyRules::AnyBroken(JustBones(bones))) {
				logs::info("Bodies: {:08X} is not pushed as it falls: a bone here has a broken pose", a_fall.key.id);
				return true;  // no push without the broken bone, nor of it
			}
			if (!Numbers::Good("a falling body's speed", a_fall.vx, a_fall.vy, a_fall.vz)) {
				return true;
			}
			const auto velocity = ToHavok(BodyRules::Capped({ a_fall.vx, a_fall.vy, a_fall.vz }));
			Locked(actor.get(), [&] {
				for (const auto* list : { &bones, &carried }) {
					for (const auto& one : *list) {
						one.body->SetLinearVelocity(velocity);
					}
				}
			});
			++counts.fallsPushed;
			return true;
		}

		// A copy dead here a moment: laid where its runner's lies, when it is far off.
		bool Lay(const Protocol::Body& a_rest, RE::PlayerCharacter* a_player, Clock::time_point a_now)
		{
			if (NpcSync::RunnerOf(a_rest.key) == ourId) {
				++counts.ours;
				return true;  // ours now: our own body is the truth
			}
			const auto actor = NpcSync::ActorOf(a_rest.key);
			if (!actor || !actor->Is3DLoaded() || !actor->IsDead() || LifeOfBody(a_rest.key) != a_rest.life) {
				down.erase(a_rest.key);
				inView.erase(a_rest.key);
				return false;
			}
			const auto [cell, worldspace] = SpaceOf(actor.get());
			const bool sameSpace = (cell != 0 && cell == a_rest.cell) || (worldspace != 0 && worldspace == a_rest.worldspace);
			const Vec  there{ a_rest.x, a_rest.y, a_rest.z };
			if (!sameSpace || ObjectRules::Distance(At(actor.get()), there) > BodyRules::APPLY_RANGE ||
				ObjectRules::Distance(At(a_player), there) > ObjectRules::APPLY_RANGE) {
				return false;
			}
			const auto [bones, carriedBefore] = PartedOf(actor.get());
			// Not while a move has it: a kill inside the clip (+7CD430) leaves the dead one in its pair, whose update puts every one in
			// it on its mark each frame and asks of none whether it is dead (+54E9C0).
			const bool inPair = Pairs::Held(actor.get());
			if (!down[a_rest.key].Look(true, inPair, Ragdolling(actor.get(), Pelvis(actor.get(), bones)), a_now)) {
				if (inPair) {
					inView.erase(a_rest.key);  // where the move leaves it is judged anew
				}
				return false;  // its own fall here is not over
			}
			if (bones.empty()) {
				return false;
			}
			const auto here = JustBones(bones);
			if (!BodyRules::NeedsLaying(here, JustBones(carriedBefore), a_rest.bones)) {
				++counts.left;
				return true;
			}
			// Whole or not at all: every ragdoll body here is named in the rest once, and none is broken.
			if (const auto fitting = BodyRules::FitOf(here, a_rest.bones); fitting.fit != BodyRules::Fit::kWhole) {
				++counts.partial;
				logs::info("Bodies: {:08X}'s rest names {} bones, this game's ragdoll has {}, {}: left as it lies", a_rest.key.id, a_rest.bones.size(), bones.size(),
					WhyNot(fitting, bones));
				return true;
			}
			for (const auto& one : bones) {
				const auto to = Named(a_rest.bones, one.bone.name);
				if (ObjectRules::Distance(BodyRules::At(*to), BodyRules::At(one.bone)) > ObjectRules::WRITE_JUMP) {
					++counts.tooFar;
					return true;  // a report never pulls a body across the map
				}
			}
			// Never seen to jump: it waits while it, what it carries, or where they would lie, is in view.
			const bool seen = Seen(here) || Seen(JustBones(carriedBefore)) || Seen(a_rest.bones);
			auto       wait = inView.find(a_rest.key);
			if (seen && wait == inView.end()) {
				wait = inView.try_emplace(a_rest.key).first;
			}
			if (wait != inView.end() && wait->second.lying.Look(here, a_now) == BodyRules::Lying::State::kMoved) {
				++counts.movedSince;
				logs::info("Bodies: {:08X} was moved here since it came to rest: left where it is", a_rest.key.id);
				return true;
			}
			const bool waited = wait != inView.end();  // not yet: asked this once, for it is laid or left now
			const auto laying = BodyRules::LayingOf(
				seen, [&] { return waited ? wait->second.here.Of(here, [&] { return Reached(actor.get(), here); }) : Reached(actor.get(), here); },
				[&] { return waited ? wait->second.there.Of(a_rest.bones, [&] { return Reached(actor.get(), a_rest.bones); }) : Reached(actor.get(), a_rest.bones); });
			if (laying == BodyRules::Laying::kLeave) {
				++counts.outOfReach;
				logs::info("Bodies: {:08X} lies {:.0f} u from where its runner's does, and nobody could search it there: left where it is", a_rest.key.id,
					BodyRules::Farthest(here, a_rest.bones).value_or(0.0f));
				return true;
			}
			if (laying == BodyRules::Laying::kWait) {
				if (!std::exchange(wait->second.said, true)) {
					++counts.waitedSeen;
					logs::info("Bodies: {:08X} lies {:.0f} u from where its runner's does, in our player's view: laid once out of it", a_rest.key.id,
						BodyRules::Farthest(here, a_rest.bones).value_or(0.0f));
				}
				return false;
			}
			// The reference first, to where the runner's lies: loot, activation, a cell's reload and the save follow it, not
			// its bones.
			const auto from = At(actor.get());
			if (ObjectRules::Distance(from, there) > BodyRules::REF_SLACK) {
				ActionLog::Often("move", actor);
				actor->SetPosition(Numbers::Point(RE::NiPoint3{ there.x, there.y, there.z }, actor->GetPosition(), "a body's place"), true);  // engine-direct: the game's own placing, +6770A0
				ActorEngine::NotePlaced(actor.get());
				++counts.moved;
			}
			// Its bones found again: the move may have rebuilt its 3D (another cell), and the bodies found before it with
			// it. Still whole, or left (the reference goes back).
			const auto [fresh, carried] = PartedOf(actor.get());
			if (const auto fitting = BodyRules::FitOf(JustBones(fresh), a_rest.bones); fitting.fit != BodyRules::Fit::kWhole) {
				if (ObjectRules::Distance(At(actor.get()), from) > BodyRules::REF_SLACK) {
					ActionLog::Often("move", actor);
					actor->SetPosition(Numbers::Point(RE::NiPoint3{ from.x, from.y, from.z }, actor->GetPosition(), "a body's place before"), true);  // engine-direct: the game's own placing, +6770A0
					ActorEngine::NotePlaced(actor.get());
				}
				++counts.partial;
				logs::info("Bodies: {:08X}'s ragdoll changed as its reference moved, {}: left as it lies", a_rest.key.id, WhyNot(fitting, fresh));
				return true;
			}
			// Each bone's pose by name from a_from (every one is there: LaysWhole), and each carried thing's (none: left where it
			// is), written with no velocity under the world's lock. Nothing between this write and the read-back below rebuilds
			// the 3D, so the bodies hold.
			const auto put = [](RE::bhkRigidBody* a_body, const Protocol::Bone& a_to) {
				const auto place = BodyRules::At(a_to);
				if (!Numbers::Good("a bone's pose", place.x, place.y, place.z, a_to.rot.x, a_to.rot.y, a_to.rot.z, a_to.rot.w)) {
					return;
				}
				auto             at = ToHavok(place);
				RE::hkQuaternion rot;
				rot.vec = RE::hkVector4{ a_to.rot.x, a_to.rot.y, a_to.rot.z, a_to.rot.w };
				a_body->SetPositionAndRotation(at, rot);
				a_body->SetLinearVelocity(RE::hkVector4{ 0.0f });
				a_body->SetAngularVelocity(RE::hkVector4{ 0.0f });
			};
			const auto write = [&](const std::vector<Protocol::Bone>& a_from, const std::vector<std::optional<Protocol::Bone>>& a_carried) {
				Locked(actor.get(), [&] {
					for (const auto& one : fresh) {
						if (const auto to = Named(a_from, one.bone.name)) {  // none only in putting back, for a bone the 3D did not have before the move
							put(one.body, *to);
						}
					}
					for (std::size_t i = 0; i < carried.size(); ++i) {
						if (a_carried[i]) {
							put(carried[i].body, *a_carried[i]);
						}
					}
				});
			};
			const auto places = BodyRules::PlacesOf(JustBones(carried), JustBones(fresh), a_rest.bones);
			write(a_rest.bones, places);
			// Read back: a bone that came out broken, or a body that is gone, puts every bone, and the reference, back where they lay.
			if (const auto after = PartedOf(actor.get()); !BodyRules::ReadsBack(JustBones(after.ragdoll), after.carried.size(), fresh.size(), carried.size())) {
				write(here, BodyRules::BackOf(JustBones(carried), JustBones(carriedBefore)));
				ActionLog::Often("move", actor);
				actor->SetPosition(Numbers::Point(RE::NiPoint3{ from.x, from.y, from.z }, actor->GetPosition(), "a body's place before"), true);  // engine-direct: the game's own placing, +6770A0
				ActorEngine::NotePlaced(actor.get());
				++counts.restored;
				logs::warn("Bodies: {:08X} laid where its runner's lies read back wrong: every bone put back where it lay", a_rest.key.id);
				return true;
			}
			actor->AddChange(static_cast<std::uint32_t>(RE::TESObjectREFR::ChangeFlags::kHavokMoved));
			++counts.laid;
			counts.laidSeen += seen ? 1 : 0;
			logs::info("Bodies: {:08X} laid where its runner's lies, {}; {} of {} carried with it", a_rest.key.id, seen ? "in view: our player could not reach it" : "out of view",
				std::ranges::count_if(places, [](const auto& a_place) { return a_place.has_value(); }), places.size());
			return true;
		}

		std::string Hex(std::uint32_t a_id) { return std::format("{:08X}", a_id); }

		std::string Probe(std::string_view a_id)
		{
			const auto id = FormsCommand::ParseHex(a_id);
			if (!id) {
				return "usage: bodies probe <form id>";
			}
			const auto actor = RE::TESForm::LookupByID<RE::Actor>(*id);
			if (!actor) {
				return std::format("probe {}: no actor", Hex(*id));
			}
			const auto bones = BonesOf(actor);
			const auto pelvis = Pelvis(actor, bones);
			std::string out = std::format("probe {} loaded={} dead={} ragdoll={} bones={}", Hex(*id), actor->Is3DLoaded() ? 1 : 0, actor->IsDead() ? 1 : 0,
				actor->IsInRagdollState() ? 1 : 0, bones.size());
			if (pelvis) {
				const auto v = VelocityOf(pelvis->body);
				const auto hk = pelvis->body->GetRigidBody();
				out += std::format(" pelvis=({:.1f},{:.1f},{:.1f}) v=({:.0f},{:.0f},{:.0f}) motion={}", pelvis->bone.x, pelvis->bone.y, pelvis->bone.z, v.x, v.y, v.z,
					hk ? static_cast<int>(hk->motion.type.underlying()) : -1);
			}
			if (const auto key = NpcSync::KeyOf(actor)) {
				out += std::format(" runner={} watched={} restWaiting={}", NpcSync::RunnerOf(*key), watches.contains(*key) ? 1 : 0, waiting.HasRest(*key) ? 1 : 0);
			}
			// What it wears and carries: each body below its root that is not its ragdoll's, the bone it hangs on, and how far
			// from that bone its body (Havok) and its node (as drawn) are.
			for (const auto& one : PartedOf(actor).carried) {
				const auto on = std::ranges::find_if(bones, [&](const BoneBody& a_bone) { return one.on && a_bone.at == one.on; });
				out += std::format(" carried=\"{}\" at=({:.1f},{:.1f},{:.1f})", one.node.c_str() ? one.node.c_str() : "", one.bone.x, one.bone.y, one.bone.z);
				if (on != bones.end()) {
					out += std::format(" on=\"{}\" bodyOff={:.1f} drawnOff={:.1f}", on->node.c_str() ? on->node.c_str() : "",
						ObjectRules::Distance(BodyRules::At(one.bone), BodyRules::At(on->bone)), one.at->world.translate.GetDistance(on->at->world.translate));
				}
			}
			return out;
		}

		// How two bodies lie to each other: over the ragdoll's bones named in both, the least and the most the first lies from
		// the second along each axis (alike and only moved: the two are the same); how far the first's pelvis lies from the second's,
		// the bone furthest from its place beside that, and the most a joint's length differs (BodyRules::BesideOf); what they carry,
		// in its order.
		std::string Apart(std::string_view a_first, std::string_view a_second)
		{
			const auto first = FormsCommand::ParseHex(a_first);
			const auto second = FormsCommand::ParseHex(a_second);
			const auto one = first ? RE::TESForm::LookupByID<RE::Actor>(*first) : nullptr;
			const auto other = second ? RE::TESForm::LookupByID<RE::Actor>(*second) : nullptr;
			if (!one || !other) {
				return "apart: no actor";
			}
			const auto a = PartedOf(one);
			const auto b = PartedOf(other);
			const auto there = JustBones(b.ragdoll);
			int        both = 0;
			Vec        least;
			Vec        most;
			for (const auto& bone : a.ragdoll) {
				if (const auto to = Named(there, bone.bone.name)) {
					const Vec d{ bone.bone.x - to->x, bone.bone.y - to->y, bone.bone.z - to->z };
					least = both ? Vec{ (std::min)(least.x, d.x), (std::min)(least.y, d.y), (std::min)(least.z, d.z) } : d;
					most = both ? Vec{ (std::max)(most.x, d.x), (std::max)(most.y, d.y), (std::max)(most.z, d.z) } : d;
					++both;
				}
			}
			std::vector<std::pair<std::uint32_t, std::uint32_t>> joints;
			for (const auto& bone : a.ragdoll) {
				if (const auto on = std::ranges::find_if(a.ragdoll, [&](const BoneBody& a_other) { return bone.on && a_other.at == bone.on; }); on != a.ragdoll.end()) {
					joints.emplace_back(bone.bone.name, on->bone.name);
				}
			}
			const auto pelvis = Pelvis(one, a.ragdoll);
			const auto beside = BodyRules::BesideOf(JustBones(a.ragdoll), there, pelvis ? pelvis->bone.name : 0, joints);
			const auto furthest = std::ranges::find_if(a.ragdoll, [&](const BoneBody& a_bone) { return beside.furthest && a_bone.bone.name == beside.furthest; });
			const auto furthestName = furthest != a.ragdoll.end() ? furthest->node.c_str() : nullptr;
			std::string out = std::format("apart {} {} bones={} x={:.1f},{:.1f} y={:.1f},{:.1f} z={:.1f},{:.1f} pelvis={:.1f},{:.1f},{:.1f} furthest=\"{}\" off={:.1f} stretch={:.1f} joints={} carries={},{}",
				Hex(*first), Hex(*second), both, least.x, most.x, least.y, most.y, least.z, most.z, beside.way.x, beside.way.y, beside.way.z, furthestName ? furthestName : "",
				beside.off, beside.stretch, beside.joints, a.carried.size(), b.carried.size());
			for (std::size_t i = 0; i < (std::min)(a.carried.size(), b.carried.size()); ++i) {
				const auto& mine = a.carried[i];
				const auto& theirs = b.carried[i];
				out += std::format(" carried={} at={:.1f},{:.1f},{:.1f}", mine.bone.name == theirs.bone.name ? "same" : "other", mine.bone.x - theirs.bone.x,
					mine.bone.y - theirs.bone.y, mine.bone.z - theirs.bone.z);
			}
			return out;
		}
	}

	void Started(std::uint32_t a_ourId)
	{
		Clear();
		ourId = a_ourId;
		active = true;
	}

	void Frame(const SendFn& a_send)
	{
		if (!active) {
			return;
		}
		const auto player = RE::PlayerCharacter::GetSingleton();
		if (!player || !player->Is3DLoaded()) {
			return;
		}
		const auto now = Clock::now();
		WatchOurs(now);
		if (!nextWatch || now >= *nextWatch) {
			nextWatch = now + WATCH_EVERY;
			SettleOurs(now);
			waiting.TryFalls(now, [&](const Protocol::Body& a_fall) { return Push(a_fall); });
		}
		if (!nextLay || now >= *nextLay) {
			nextLay = now + LAY_EVERY;
			waiting.TryRests(NpcSync::DeadInSession, [&](const Protocol::Body& a_rest) { return Lay(a_rest, player, now); });
			// done with (laid, left as it lies, ours, forgotten): the next death starts anew
			std::erase_if(down, [](const auto& a_entry) { return !waiting.HasRest(a_entry.first); });
			std::erase_if(inView, [](const auto& a_entry) { return !waiting.HasRest(a_entry.first); });
		}
		for (std::size_t first = 0; first < outbox.size(); first += Protocol::MAX_BODIES) {
			Protocol::Bodies msg;
			const auto       end = (std::min)(outbox.size(), first + Protocol::MAX_BODIES);
			msg.bodies.assign(outbox.begin() + static_cast<std::ptrdiff_t>(first), outbox.begin() + static_cast<std::ptrdiff_t>(end));
			a_send(Protocol::Encode(msg), true);
		}
		outbox.clear();
	}

	void Heard(const Protocol::Bodies& a_msg)
	{
		if (!active || (a_msg.sender != 0 && a_msg.sender == ourId)) {
			return;
		}
		const auto now = Clock::now();
		if (a_msg.full) {
			waiting.Clear();
			++counts.catchUps;
		}
		for (const auto& body : a_msg.bodies) {
			if (!body.key.IsSpawn() && body.life < SharedRolls::SessionLife(body.key.id)) {
				continue;  // of a life that is over
			}
			inView.erase(body.key);  // news of it: where it lay is judged anew
			if (body.kind == Protocol::BodyKind::kFall) {
				++counts.fallsHeard;
				waiting.Fall(body, now);
			} else {
				++counts.restsHeard;
				waiting.Rest(body);
			}
		}
	}

	void NextLife(const Protocol::NpcKey& a_key)
	{
		waiting.Forget(a_key);
		down.erase(a_key);
		inView.erase(a_key);
	}

	void Clear()
	{
		active = false;
		dying.clear();
		watches.clear();
		down.clear();
		inView.clear();
		waiting.Clear();
		outbox.clear();
		nextWatch.reset();
		nextLay.reset();
	}

	void ForgetWorld()
	{
		dying.clear();
		watches.clear();
		down.clear();
		inView.clear();
		outbox.clear();
	}

	std::string Command(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		if (!words.empty() && words[0] == "apart") {
			return words.size() == 3 ? Apart(words[1], words[2]) : "usage: bodies apart <form id> <form id>";
		}
		if (!words.empty() && words[0] == "probe") {
			return words.size() == 2 ? Probe(words[1]) : "usage: bodies probe <form id>";
		}
		if (!words.empty()) {
			return "usage: bodies [probe <form id> | apart <form id> <form id>]";
		}
		const auto& c = counts;
		return std::format(
			"bodies active={} | ours deaths={} fallsSent={} fallsEarly={} restsSent={} gaveUp={} notWhole={} lost={} unwatched={} handedOver={} dying={} watched={} | "
			"theirs fallsHeard={} restsHeard={} catchUps={} fallsPushed={} fallsLate={} laid={} moved={} left={} partial={} restored={} ours={} far={} waitingRests={} "
			"waitingFalls={} waitingRefused={} risen={} waitedSeen={} laidSeen={} movedSince={} outOfReach={} | badPoses={}",
			active ? 1 : 0, c.deaths, c.fallsSent, c.fallsEarly, c.restsSent, c.gaveUp, c.notWhole, c.lost, c.unwatched, c.handedOver, dying.size(), watches.size(),
			c.fallsHeard, c.restsHeard, c.catchUps, c.fallsPushed, waiting.late, c.laid, c.moved, c.left, c.partial, c.restored, c.ours, c.tooFar, waiting.Rests(),
			waiting.Falls(), waiting.refused, waiting.risen, c.waitedSeen, c.laidSeen, c.movedSince, c.outOfReach, c.badPoses);
	}
}
