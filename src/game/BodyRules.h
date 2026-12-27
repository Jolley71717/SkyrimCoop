#pragma once

#include "Protocol.h"
#include "game/ObjectRules.h"

#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstdint>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

// Bodies of the dead, the rules (docs/DESIGN.md, "Bodies"; the game's side is src/game/Bodies.cpp, the server's
// common/BodyBook.h):
// - Bones are named by a hash of their node's name (NameHash): the skeleton is the race's, the same in every game.
// - A body is sent and laid whole or not at all (Whole, LaysWhole): a ragdoll some of whose bones are moved far from the
//   others is pulled back together by its constraints with huge impulses (it tears itself apart, the class of the
//   sister project's NaN ragdoll that froze a host's physics).
// - The runner's body settles once no bone moved more than MOVE_EPSILON for STILL_FOR (never before MIN_FALL after the
//   death, nor while its animation still has it: a move's clip can hold a dead one still), or GIVE_UP after it (a body on a
//   slope that slides for ever).
// - A copy is laid where the runner's lies only when it is more than CORPSE_SLACK off (two games' ragdolls rarely fall
//   the same; a few units is not worth a twitch), loaded within APPLY_RANGE of where the runner's lies or fallen through
//   the ground below it (MayLay), out of any pair and
//   in its ragdoll for DEAD_FOR (Down: its own fall is over), and dead in the same life the rest is of (Waiting).
// - It is never seen to jump: while it, or the place it would be laid, is in our player's view it waits (LayingOf), and is
//   laid once neither is. Only one our player could not reach to search (Reached: nobody can stand by it, as the navmesh of
//   its cell says), while the runner's lies where they can, is laid in view.
// - One our player can reach to search is never laid where they could not (the runner's fell through the floor, say): what it
//   carries would be out of their reach. It is left where it lies, in view or not, until another rest of it is heard.
// No game here: tests/BodyTests.cpp.
namespace BodyRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;
	using ObjectRules::Vec;

	inline constexpr float MOVE_EPSILON = 2.0f;   // units: a bone that moved less is still
	inline constexpr auto  STILL_FOR = 1s;
	inline constexpr auto  MIN_FALL = 500ms;
	inline constexpr auto  GIVE_UP = 10s;
	inline constexpr float CORPSE_SLACK = 96.0f;
	inline constexpr float APPLY_RANGE = ObjectRules::WRITE_JUMP;
	inline constexpr float FALLEN_BELOW = 1000.0f;  // this far under the runner's it fell through the ground
	inline constexpr auto  DEAD_FOR = 2s;
	inline constexpr auto  FALL_WAIT = 3s;  // a fall heard before the copy died here waits this long for its death
	inline constexpr auto  FALL_READ_WAIT = 1s;  // the runner's fall is read once its ragdoll starts, or this long after the death
	inline constexpr float REF_SLACK = 8.0f;     // a copy's reference this far from the runner's is moved there with its bones
	inline constexpr float UNDER_FLOOR = 64.0f;  // a bone this far under the navmesh is under the floor (it lies a little over the ground)
	inline constexpr float VIEW_EDGE = 0.15f;    // of the view: a bone this near outside its edge is in it (its limb's width)
	inline constexpr std::size_t MAX_WAITING = 512;

	// A bone's name (ObjectRules::NameHash: FNV-1a over the node's name, lower-cased).
	using ObjectRules::NameHash;

	[[nodiscard]] inline Vec At(const Protocol::Bone& a_bone) { return { a_bone.x, a_bone.y, a_bone.z }; }

	// Whether a bone has no place or turn that can be: not finite, outside the world, or no rotation.
	[[nodiscard]] inline bool Broken(const Protocol::Bone& a_bone)
	{
		return !Protocol::InWorld(a_bone.x) || !Protocol::InWorld(a_bone.y) || !Protocol::InWorld(a_bone.z) || !Protocol::QuatHolds(a_bone.rot);
	}
	// A bone's rotation as physics has it: brought to length 1 if it is a rotation, else left as it is. Normalized makes "no
	// rotation" of a broken one, which would pass for a whole bone.
	[[nodiscard]] inline Protocol::Quat RotationOf(const Protocol::Quat& a_raw)
	{
		return Protocol::QuatHolds(a_raw) ? ObjectRules::Normalized(a_raw) : a_raw;
	}
	[[nodiscard]] inline bool AnyBroken(const std::vector<Protocol::Bone>& a_bones) { return std::ranges::any_of(a_bones, Broken); }

	// Whether no two bones share a name (a bone named twice can't be told from its twin: the body is not laid).
	[[nodiscard]] inline bool Distinct(const std::vector<Protocol::Bone>& a_bones)
	{
		for (std::size_t i = 0; i < a_bones.size(); ++i) {
			for (std::size_t j = i + 1; j < a_bones.size(); ++j) {
				if (a_bones[i].name == a_bones[j].name) {
					return false;
				}
			}
		}
		return true;
	}

	// What a body found below an actor's root is, by its collision object.
	enum class Part : std::uint8_t
	{
		kRagdoll,  // a blended one: a bone of the ragdoll, as every bone in the skeletons of the game's, its DLCs' and its Creations' races
		kHung,     // an attachment's: the engine gives it to a thing it hangs on somebody (a weapon, a shield; a quiver keeps no body: +21F3B0, +104DA10)
		kPlain,    // neither: a second body of such a thing, or a bone of a mod's skeleton
		kPlainBone // a plain one with a bone of the ragdoll below it: the skeleton's, not a thing hung on it
	};

	// Whether a body is of the ragdoll, judged beside all those found with it. What somebody wears or carries hangs below the
	// root too, with a body named by its id in this game's load order ("Weapon  (0001397E)"): that name is not the race's, and
	// need not be the same for one person in two games (a mod's weapon, another one worn, one taken). A skeleton
	// with plain bones of its own, or with no blended one (a mod's), keeps every plain body rather than be laid in part.
	template <class T>
	[[nodiscard]] auto OfRagdoll(const std::vector<T>& a_found)
	{
		const bool plainToo = std::ranges::any_of(a_found, [](const T& a_one) { return a_one.part == Part::kPlainBone; }) ||
		                      std::ranges::none_of(a_found, [](const T& a_one) { return a_one.part == Part::kRagdoll; });
		return [plainToo](const T& a_one) { return a_one.part == Part::kRagdoll || (plainToo && a_one.part != Part::kHung); };
	}

	// The ragdoll's own bodies: what a copy is compared by.
	template <class T>
	void KeepRagdoll(std::vector<T>& a_found)
	{
		std::erase_if(a_found, std::not_fn(OfRagdoll(a_found)));
	}

	// The bodies found under an actor, parted: its ragdoll's, a broken one too (it refuses the whole: FitOf), and what it carries,
	// but not a carried thing with a broken pose: that is left as it is, never pushed or written, and no reason not to lay the body.
	template <class T>
	struct Parted
	{
		std::vector<T> ragdoll;
		std::vector<T> carried;
	};
	template <class T>
	[[nodiscard]] Parted<T> PartedOf(const std::vector<T>& a_found)
	{
		Parted<T>  out;
		const auto ofRagdoll = OfRagdoll(a_found);
		for (const auto& one : a_found) {
			if (ofRagdoll(one)) {
				out.ragdoll.push_back(one);
			} else if (!Broken(one.bone)) {
				out.carried.push_back(one);
			}
		}
		return out;
	}
	// Whether a body just laid reads back right: every bone written is there and none is broken, and no carried thing is lost.
	[[nodiscard]] inline bool ReadsBack(const std::vector<Protocol::Bone>& a_ragdoll, std::size_t a_carried, std::size_t a_wroteRagdoll, std::size_t a_wroteCarried)
	{
		return a_ragdoll.size() == a_wroteRagdoll && !AnyBroken(a_ragdoll) && a_carried >= a_wroteCarried;
	}

	// What the runner says of them: the ragdoll, and what it carries too, since 0.3.2 lays a body only if every body it finds
	// there, the weapon's too, is named in the rest. Not a carried thing that would keep the whole body from being said: one
	// whose name another body has (a dagger in each hand), one with a broken pose, or any where all are more than MAX_BONES.
	template <class T>
	void KeepSaid(std::vector<T>& a_found)
	{
		const auto ofRagdoll = OfRagdoll(a_found);
		const auto all = a_found;
		std::erase_if(a_found, [&](const T& a_one) {
			const auto& bone = a_one.bone;
			return !ofRagdoll(a_one) && (Broken(bone) || std::ranges::count_if(all, [&](const T& a_other) { return a_other.bone.name == bone.name; }) > 1);
		});
		if (a_found.size() > Protocol::MAX_BONES) {
			std::erase_if(a_found, std::not_fn(ofRagdoll));
		}
	}

	// The bones a body sends: every one or none. None when there are none, more than MAX_BONES, one unnamed or not
	// finite, or two of one name.
	[[nodiscard]] inline std::optional<std::vector<Protocol::Bone>> Whole(const std::vector<Protocol::Bone>& a_bones)
	{
		if (a_bones.empty() || a_bones.size() > Protocol::MAX_BONES || !Distinct(a_bones)) {
			return std::nullopt;
		}
		for (const auto& bone : a_bones) {
			if (bone.name == 0 || Broken(bone)) {
				return std::nullopt;
			}
		}
		return a_bones;
	}

	// Whether a copy whose ragdoll has a_here can be laid from a rest of a_there, and if not, why and for which bone here:
	// every bone here is named in the rest once (a rest may name more: another game's skeleton can have bones this one
	// lacks), no two here share a name, and none here is broken. A broken one refuses the whole: laid without it, the rest of
	// the ragdoll would be pulled back to it, and a good pose written over it does not mend what physics keeps of it besides.
	enum class Fit : std::uint8_t
	{
		kWhole,
		kNoBones,     // no ragdoll here
		kBrokenHere,  // a bone here with no place or turn that can be (Broken)
		kTwiceHere,   // two bones here share a name
		kNotInRest,   // a bone here the rest does not name
		kTwiceInRest  // one the rest names more than once
	};
	struct Fitting
	{
		Fit           fit = Fit::kWhole;
		std::uint32_t name = 0;  // the bone's (NameHash)
	};
	[[nodiscard]] inline Fitting FitOf(const std::vector<Protocol::Bone>& a_here, const std::vector<Protocol::Bone>& a_there)
	{
		if (a_here.empty()) {
			return { Fit::kNoBones, 0 };
		}
		const auto named = [](const std::vector<Protocol::Bone>& a_bones, std::uint32_t a_name) {
			return std::count_if(a_bones.begin(), a_bones.end(), [&](const Protocol::Bone& a_bone) { return a_bone.name == a_name; });
		};
		if (const auto broken = std::ranges::find_if(a_here, Broken); broken != a_here.end()) {
			return { Fit::kBrokenHere, broken->name };
		}
		for (const auto& bone : a_here) {
			if (named(a_here, bone.name) > 1) {
				return { Fit::kTwiceHere, bone.name };
			}
		}
		for (const auto& bone : a_here) {
			if (const auto times = named(a_there, bone.name); times != 1) {
				return { times == 0 ? Fit::kNotInRest : Fit::kTwiceInRest, bone.name };
			}
		}
		return {};
	}
	[[nodiscard]] inline bool LaysWhole(const std::vector<Protocol::Bone>& a_here, const std::vector<Protocol::Bone>& a_there)
	{
		return FitOf(a_here, a_there).fit == Fit::kWhole;
	}
	[[nodiscard]] inline std::string_view Say(Fit a_fit)
	{
		switch (a_fit) {
		case Fit::kNoBones:
			return "no ragdoll here";
		case Fit::kBrokenHere:
			return "a bone here has a broken pose";
		case Fit::kTwiceHere:
			return "two bones here share a name";
		case Fit::kNotInRest:
			return "the rest does not name a bone here";
		case Fit::kTwiceInRest:
			return "the rest names a bone twice";
		default:
			return "whole";
		}
	}

	// Where a copy's carried things are laid with it: a weapon lies loose by its dead owner, so one left behind as the body is
	// laid would lie far from it. Each goes where the rest says the thing of its name lies; one the rest does not name takes
	// the place of a thing the runner's carried and this copy does not (the same weapon named otherwise, or another), in their
	// order. None: the rest has no more places, or it is farther than a report may move a thing; it stays where it is. Never a
	// reason not to lay the body.
	[[nodiscard]] inline std::vector<std::optional<Protocol::Bone>> PlacesOf(const std::vector<Protocol::Bone>& a_carried, const std::vector<Protocol::Bone>& a_ragdoll,
		const std::vector<Protocol::Bone>& a_there)
	{
		std::vector<Protocol::Bone> free;
		std::ranges::copy_if(a_there, std::back_inserter(free), [&](const Protocol::Bone& a_bone) {
			return std::ranges::none_of(a_ragdoll, [&](const Protocol::Bone& a_own) { return a_own.name == a_bone.name; });
		});
		std::vector<std::optional<Protocol::Bone>> places(a_carried.size());
		for (const bool byName : { true, false }) {
			for (std::size_t i = 0; i < a_carried.size(); ++i) {
				const auto it = std::ranges::find_if(free, [&](const Protocol::Bone& a_bone) { return !byName || a_bone.name == a_carried[i].name; });
				if (!places[i] && it != free.end()) {
					places[i] = *it;
					free.erase(it);
				}
			}
		}
		for (std::size_t i = 0; i < places.size(); ++i) {
			if (places[i] && !(ObjectRules::Distance(At(*places[i]), At(a_carried[i])) <= ObjectRules::WRITE_JUMP)) {
				places[i].reset();
			}
		}
		return places;
	}

	// Where the carried things go back to when a laying went wrong: where each lay before anything was moved (a_before, by
	// name, two alike one each), and one that was not there then where it is now.
	[[nodiscard]] inline std::vector<std::optional<Protocol::Bone>> BackOf(const std::vector<Protocol::Bone>& a_now, std::vector<Protocol::Bone> a_before)
	{
		std::vector<std::optional<Protocol::Bone>> back;
		for (const auto& now : a_now) {
			const auto it = std::ranges::find_if(a_before, [&](const Protocol::Bone& a_bone) { return a_bone.name == now.name; });
			back.emplace_back(it != a_before.end() ? *it : now);
			if (it != a_before.end()) {
				a_before.erase(it);
			}
		}
		return back;
	}

	// The farthest any bone named in both lies from its other (none named in both: none).
	[[nodiscard]] inline std::optional<float> Farthest(const std::vector<Protocol::Bone>& a_here, const std::vector<Protocol::Bone>& a_there)
	{
		std::optional<float> farthest;
		for (const auto& there : a_there) {
			for (const auto& here : a_here) {
				if (here.name == there.name) {
					const auto d = ObjectRules::Distance(At(here), At(there));
					farthest = farthest ? (std::max)(*farthest, d) : d;
					break;
				}
			}
		}
		return farthest;
	}

	// How a body lies beside another it was laid as: how far as a whole (its a_root's way from the other's), which bone lies
	// furthest from its place once that way is taken off it, and the most the length between a bone and the one it hangs on
	// (a_joints, by name) differs from the other's: a limb that settled otherwise keeps its lengths, a body pulled apart does not.
	struct Beside
	{
		Vec           way;
		std::uint32_t furthest = 0;  // the bone's name; 0: every one in its place, or a_root is not in both
		float         off = 0;
		float         stretch = 0;
		std::uint32_t joints = 0;    // how many lengths were compared: with none, stretch says nothing
	};
	[[nodiscard]] inline Beside BesideOf(const std::vector<Protocol::Bone>& a_here, const std::vector<Protocol::Bone>& a_there, std::uint32_t a_root,
		const std::vector<std::pair<std::uint32_t, std::uint32_t>>& a_joints)
	{
		const auto named = [](const std::vector<Protocol::Bone>& a_bones, std::uint32_t a_name) {
			const auto it = std::ranges::find_if(a_bones, [&](const Protocol::Bone& a_bone) { return a_bone.name == a_name; });
			return it != a_bones.end() ? &*it : nullptr;
		};
		Beside     out;
		const auto root = named(a_here, a_root);
		const auto rootThere = named(a_there, a_root);
		if (!root || !rootThere) {
			return out;
		}
		out.way = { root->x - rootThere->x, root->y - rootThere->y, root->z - rootThere->z };
		for (const auto& bone : a_here) {
			if (const auto there = named(a_there, bone.name)) {
				const auto off = ObjectRules::Distance(At(bone), Vec{ there->x + out.way.x, there->y + out.way.y, there->z + out.way.z });
				if (off > out.off) {
					out.off = off;
					out.furthest = bone.name;
				}
			}
		}
		for (const auto& [name, on] : a_joints) {
			const auto bone = named(a_here, name);
			const auto upper = named(a_here, on);
			const auto there = named(a_there, name);
			const auto upperThere = named(a_there, on);
			if (bone && upper && there && upperThere) {
				++out.joints;
				out.stretch = (std::max)(out.stretch, std::abs(ObjectRules::Distance(At(*bone), At(*upper)) - ObjectRules::Distance(At(*there), At(*upperThere))));
			}
		}
		return out;
	}

	// Whether a copy lying a_here is laid as its runner's a_there: more than CORPSE_SLACK off somewhere. One with a broken bone
	// lies nowhere: FitOf refuses it.
	[[nodiscard]] inline bool NeedsLaying(const std::vector<Protocol::Bone>& a_here, const std::vector<Protocol::Bone>& a_there)
	{
		const auto farthest = Farthest(a_here, a_there);
		return AnyBroken(a_here) || (farthest && *farthest > CORPSE_SLACK);
	}
	// The same with what it carries: also when the body lies near enough, but a thing of a name in the rest does not.
	[[nodiscard]] inline bool NeedsLaying(const std::vector<Protocol::Bone>& a_here, const std::vector<Protocol::Bone>& a_carried, const std::vector<Protocol::Bone>& a_there)
	{
		return NeedsLaying(a_here, a_there) || (Farthest(a_here, a_there) && NeedsLaying(a_carried, a_there));
	}

	// A floor's piece, from the navmesh: where somebody can stand.
	struct Floor
	{
		Vec a, b, c;
	};

	// The point of a_floor nearest a_p.
	[[nodiscard]] inline Vec Nearest(const Floor& a_floor, const Vec& a_p)
	{
		const auto ab = a_floor.b - a_floor.a, ac = a_floor.c - a_floor.a;
		const auto side = [&](const Vec& a_from, const Vec& a_to) {
			const auto along = a_to - a_from;
			const auto length2 = ObjectRules::Dot(along, along);
			const auto t = length2 > 0.0f ? std::clamp(ObjectRules::Dot(a_p - a_from, along) / length2, 0.0f, 1.0f) : 0.0f;
			return a_from + along * t;
		};
		// inside its three sides: the point under a_p on its plane
		const auto  ap = a_p - a_floor.a;
		const float d00 = ObjectRules::Dot(ab, ab), d01 = ObjectRules::Dot(ab, ac), d11 = ObjectRules::Dot(ac, ac);
		const float d20 = ObjectRules::Dot(ap, ab), d21 = ObjectRules::Dot(ap, ac);
		const float area = d00 * d11 - d01 * d01;
		if (area > 0.0f) {
			const float v = (d11 * d20 - d01 * d21) / area, w = (d00 * d21 - d01 * d20) / area;
			if (v >= 0.0f && w >= 0.0f && v + w <= 1.0f) {
				return a_floor.a + ab * v + ac * w;
			}
		}
		auto best = side(a_floor.a, a_floor.b);
		for (const auto& one : { side(a_floor.b, a_floor.c), side(a_floor.c, a_floor.a) }) {
			if (ObjectRules::Distance(one, a_p) < ObjectRules::Distance(best, a_p)) {
				best = one;
			}
		}
		return best;
	}

	// Whether somebody standing on a_floor can search a body whose bone lies at a_bone: within a_reach (how far the game lets
	// a player activate), and the bone not under the floor (a body that fell through it).
	[[nodiscard]] inline bool Reached(const Floor& a_floor, const Vec& a_bone, float a_reach)
	{
		const auto at = Nearest(a_floor, a_bone);
		return ObjectRules::Distance(at, a_bone) <= a_reach && at.z - a_bone.z <= UNDER_FLOOR;
	}

	// The space round a body's bones, a_reach more on every side: a floor's piece wholly outside it is in reach of none of
	// them, and is not looked at (a cell's navmesh has thousands).
	struct Box
	{
		Vec low, high;
	};
	[[nodiscard]] inline Box BoxOf(const std::vector<Protocol::Bone>& a_bones, float a_reach)
	{
		constexpr float NOWHERE = 1.0e30f;
		Box             box{ { NOWHERE, NOWHERE, NOWHERE }, { -NOWHERE, -NOWHERE, -NOWHERE } };
		for (const auto& bone : a_bones) {
			const auto at = At(bone);
			box.low = { (std::min)(box.low.x, at.x - a_reach), (std::min)(box.low.y, at.y - a_reach), (std::min)(box.low.z, at.z - a_reach) };
			box.high = { (std::max)(box.high.x, at.x + a_reach), (std::max)(box.high.y, at.y + a_reach), (std::max)(box.high.z, at.z + a_reach) };
		}
		return box;
	}
	[[nodiscard]] constexpr bool Outside(const Box& a_box, const Floor& a_floor)
	{
		const auto past = [](float a_a, float a_b, float a_c, float a_low, float a_high) {
			return (a_a < a_low && a_b < a_low && a_c < a_low) || (a_a > a_high && a_b > a_high && a_c > a_high);
		};
		return past(a_floor.a.x, a_floor.b.x, a_floor.c.x, a_box.low.x, a_box.high.x) || past(a_floor.a.y, a_floor.b.y, a_floor.c.y, a_box.low.y, a_box.high.y) ||
		       past(a_floor.a.z, a_floor.b.z, a_floor.c.z, a_box.low.z, a_box.high.z);
	}

	// Whether a player can swim to a bone at height a_bone: under the water's surface there and not under the ground (none:
	// not known, inside). A lake's bed has no navmesh, and a body on it can be searched all the same.
	[[nodiscard]] constexpr bool Swum(float a_bone, std::optional<float> a_water, std::optional<float> a_ground)
	{
		return a_water && a_bone < *a_water && (!a_ground || *a_ground - a_bone <= UNDER_FLOOR);
	}

	// A body waiting in view, looked at every so often: at rest once no bone moved MOVE_EPSILON for STILL_FOR (or after
	// GIVE_UP of sliding), and from then on moved when a bone is CORPSE_SLACK from there: dragged, blasted or taken away by a
	// quest here since. Its runner's place is old news then, and it is never pulled back to it.
	class Lying
	{
	public:
		enum class State : std::uint8_t
		{
			kFalling,
			kAtRest,
			kMoved,
		};
		[[nodiscard]] State Look(const std::vector<Protocol::Bone>& a_bones, Clock::time_point a_now)
		{
			if (atRest) {
				return Farthest(bones, a_bones).value_or(0.0f) > CORPSE_SLACK ? State::kMoved : State::kAtRest;
			}
			if (!first) {
				first = a_now;
			}
			if (bones.empty() || Farthest(bones, a_bones).value_or(0.0f) > MOVE_EPSILON) {
				bones = a_bones;
				since = a_now;
			}
			atRest = a_now - since >= STILL_FOR || a_now - *first >= GIVE_UP;
			return atRest ? State::kAtRest : State::kFalling;
		}

	private:
		std::vector<Protocol::Bone>      bones;  // as last seen moving; once at rest, where it came to rest
		Clock::time_point                since{};
		std::optional<Clock::time_point> first;
		bool                             atRest = false;
	};

	// Whether a body lying still can be reached, asked again only once it moved MOVE_EPSILON from where it was asked.
	class Asked
	{
	public:
		template <class Fn>
		[[nodiscard]] bool Of(const std::vector<Protocol::Bone>& a_bones, Fn&& a_ask)
		{
			if (!answer || Farthest(bones, a_bones).value_or(0.0f) > MOVE_EPSILON) {
				bones = a_bones;
				answer = a_ask();
			}
			return *answer;
		}

	private:
		std::vector<Protocol::Bone> bones;
		std::optional<bool>         answer;
	};

	// Whether a body at a_here may be laid at a_there: not across the map, but from any depth under it. One that fell through
	// the ground falls 2,600 u a second, and is out of any range before both bodies are at rest.
	[[nodiscard]] inline bool MayLay(const Vec& a_here, const Vec& a_there)
	{
		if (!ObjectRules::Finite(a_here) || !ObjectRules::Finite(a_there)) {
			return false;
		}
		const bool fell = a_here.z < a_there.z - FALLEN_BELOW;
		return ObjectRules::Distance({ a_here.x, a_here.y, fell ? a_there.z : a_here.z }, a_there) <= APPLY_RANGE;
	}

	// What becomes of a copy that needs laying. a_seen: it, or where it would lie, is in our player's view. a_reachedHere,
	// a_reachedThere: asked only as far as needed (each goes through a cell's navmesh).
	enum class Laying : std::uint8_t
	{
		kLay,
		kWait,   // in view: later
		kLeave,  // it can be searched here and could not be there: it stays, for good unless another rest is heard
	};
	template <class Here, class There>
	[[nodiscard]] constexpr Laying LayingOf(bool a_seen, Here&& a_reachedHere, There&& a_reachedThere)
	{
		if (!a_reachedThere()) {
			return a_reachedHere() ? Laying::kLeave : a_seen ? Laying::kWait : Laying::kLay;
		}
		return a_seen && a_reachedHere() ? Laying::kWait : Laying::kLay;
	}

	// How long a copy has lain here, for a rest that waits: its own fall is over once it was in its ragdoll, and in no pair,
	// for DEAD_FOR. A kill move's kill can come while its clip still has the victim, and the engine puts every one in a pair on
	// its mark each frame, a dead one too (Bodies.cpp): laid then, it would be pulled back. One whose ragdoll never starts is
	// taken as it is GIVE_UP after its death.
	class Down
	{
	public:
		[[nodiscard]] bool Look(bool a_dead, bool a_inPair, bool a_ragdolling, Clock::time_point a_now)
		{
			if (!a_dead || a_inPair) {
				died.reset();
				fell.reset();
				return false;
			}
			died = died.value_or(a_now);
			if (!fell && (a_ragdolling || a_now - *died >= GIVE_UP)) {
				fell = a_now;
			}
			return fell && a_now - *fell >= DEAD_FOR;
		}

	private:
		std::optional<Clock::time_point> died;  // first seen dead and out of a pair
		std::optional<Clock::time_point> fell;  // first seen in its ragdoll since
	};

	// The runner's body, from its death to its rest.
	class Settle
	{
	public:
		Settle() = default;
		Settle(const std::vector<Protocol::Bone>& a_bones, Clock::time_point a_now) :
			died(a_now), lastMove(a_now), still(a_bones)
		{}

		// The newest look at its bones: true once it is at rest. a_ragdolling: physics has it, not its animation any more.
		bool Look(const std::vector<Protocol::Bone>& a_bones, bool a_ragdolling, Clock::time_point a_now)
		{
			if (rested) {
				return true;
			}
			const auto farthest = Farthest(a_bones, still);
			if (!a_ragdolling || !farthest || *farthest > MOVE_EPSILON || a_bones.size() != still.size()) {
				still = a_bones;
				lastMove = a_now;
			}
			const bool stillLongEnough = a_now - lastMove >= STILL_FOR && a_now - died >= MIN_FALL;
			rested = stillLongEnough || a_now - died >= GIVE_UP;
			gaveUp = rested && !stillLongEnough;
			return rested;
		}

		[[nodiscard]] const std::vector<Protocol::Bone>& Bones() const { return still; }
		[[nodiscard]] bool                               GaveUp() const { return gaveUp; }

	private:
		Clock::time_point           died{};
		Clock::time_point           lastMove{};
		std::vector<Protocol::Bone> still;
		bool                        rested = false;
		bool                        gaveUp = false;
	};

	// The velocity a fall carries: finite, at most MAX_OBJECT_SPEED.
	[[nodiscard]] inline Vec Capped(const Vec& a_v)
	{
		const auto speed = ObjectRules::Length(a_v);
		if (!std::isfinite(speed)) {
			return {};
		}
		return speed > Protocol::MAX_OBJECT_SPEED ? a_v * (Protocol::MAX_OBJECT_SPEED / speed) : a_v;
	}

	[[nodiscard]] inline Protocol::Body FallOf(const Protocol::NpcKey& a_key, std::uint32_t a_cell, std::uint32_t a_worldspace, const Vec& a_at, const Vec& a_velocity)
	{
		Protocol::Body body;
		body.key = a_key;
		body.kind = Protocol::BodyKind::kFall;
		body.cell = a_cell;
		body.worldspace = a_worldspace;
		body.x = a_at.x;
		body.y = a_at.y;
		body.z = a_at.z;
		const auto v = Capped(a_velocity);
		body.vx = v.x;
		body.vy = v.y;
		body.vz = v.z;
		return body;
	}

	// A rest: none when the body can't be sent whole (Whole), or a bone lies past MAX_BONE_REACH (a body that does not
	// hold is never said).
	[[nodiscard]] inline std::optional<Protocol::Body> RestOf(const Protocol::NpcKey& a_key, std::uint32_t a_cell, std::uint32_t a_worldspace, const Vec& a_at,
		const std::vector<Protocol::Bone>& a_bones)
	{
		auto whole = Whole(a_bones);
		if (!whole) {
			return std::nullopt;
		}
		Protocol::Body body;
		body.key = a_key;
		body.kind = Protocol::BodyKind::kRest;
		body.cell = a_cell;
		body.worldspace = a_worldspace;
		body.x = a_at.x;
		body.y = a_at.y;
		body.z = a_at.z;
		body.bones = std::move(*whole);
		if (!Protocol::BodyHolds(body)) {
			return std::nullopt;
		}
		return body;
	}

	// What a game heard of bodies it has not laid yet: the newest rest of each (at most MAX_WAITING; past it the newest
	// is refused and counted), and each fall until its copy dies here or FALL_WAIT passes. A rest is of one life: one the session
	// had dead and has alive again (raised, or its cell brought it back) takes its rest along, or its next body would be laid
	// where the last one lay. Not one only alive here: its death may still be on its way, or its kill move playing.
	class Waiting
	{
	public:
		void Rest(const Protocol::Body& a_body)
		{
			if (rests.size() >= MAX_WAITING && !rests.contains(a_body.key)) {
				++refused;
				return;
			}
			rests[a_body.key] = { a_body };
		}
		// It fell anew (raised and killed again, perhaps): a rest still waiting was of the fall before.
		void Fall(const Protocol::Body& a_body, Clock::time_point a_now)
		{
			rests.erase(a_body.key);
			falls[a_body.key] = { a_body, a_now + FALL_WAIT };
		}
		void Forget(const Protocol::NpcKey& a_key)
		{
			rests.erase(a_key);
			falls.erase(a_key);
		}
		void Clear()
		{
			rests.clear();
			falls.clear();
		}

		// Each rest a_lay laid (true) leaves, and so does one whose NPC lives again (a_dead: the session has it dead; counted).
		template <class Dead, class Fn>
		std::size_t TryRests(Dead&& a_dead, Fn&& a_lay)
		{
			std::size_t laid = 0;
			for (auto it = rests.begin(); it != rests.end();) {
				const bool dead = a_dead(it->first);
				if (!dead && it->second.dead) {
					it = rests.erase(it);
					++risen;
					continue;
				}
				it->second.dead = dead;
				if (a_lay(it->second.body)) {
					it = rests.erase(it);
					++laid;
				} else {
					++it;
				}
			}
			return laid;
		}
		// Each fall a_push pushed (true) leaves, and so does one past FALL_WAIT (counted).
		template <class Fn>
		std::size_t TryFalls(Clock::time_point a_now, Fn&& a_push)
		{
			std::size_t pushed = 0;
			for (auto it = falls.begin(); it != falls.end();) {
				if (a_push(it->second.body)) {
					it = falls.erase(it);
					++pushed;
				} else if (a_now >= it->second.until) {
					it = falls.erase(it);
					++late;
				} else {
					++it;
				}
			}
			return pushed;
		}

		[[nodiscard]] std::size_t Rests() const { return rests.size(); }
		[[nodiscard]] std::size_t Falls() const { return falls.size(); }
		[[nodiscard]] bool        HasRest(const Protocol::NpcKey& a_key) const { return rests.contains(a_key); }

		std::uint64_t refused = 0, late = 0, risen = 0;

	private:
		struct Lies
		{
			Protocol::Body body;
			bool           dead = false;  // the session had it dead since this was heard
		};
		struct Fallen
		{
			Protocol::Body    body;
			Clock::time_point until{};
		};
		std::map<Protocol::NpcKey, Lies>   rests;
		std::map<Protocol::NpcKey, Fallen> falls;
	};
}
