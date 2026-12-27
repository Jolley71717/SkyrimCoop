#pragma once

#include <atomic>
#include <cmath>
#include <cstddef>
#include <mutex>
#include <set>
#include <string>
#include <string_view>

// The one gate no number that is none (NaN) or endless passes, on its way off the wire (Protocol::Reader::F32) or into the
// engine (every engine write of src/game: tests/NumberTests.cpp holds the list). The value is refused, the last good one
// kept, and the log told once for each field. The engine looks at none of this itself: a heading worked out from an
// endless point is NaN, and its turn of a heading into one circle then never ends (docs/DESIGN.md, "A fault of the game's own: a turn without an end").
namespace Numbers
{
	// Who is told of a field's first refusal: the plugin's log. None in the server and the tests.
	using SayFn = void (*)(std::string_view a_field);
	inline std::atomic<SayFn>       say{ nullptr };
	inline std::atomic<std::size_t> refused{ 0 };  // all of them

	inline constexpr std::size_t MOST_SAID = 128;  // fields: a stranger's packets can't fill the log

	inline void Refuse(std::string_view a_field)
	{
		refused.fetch_add(1, std::memory_order_relaxed);
		static std::mutex                         lock;
		static std::set<std::string, std::less<>> said;
		{
			std::scoped_lock l{ lock };
			if (said.size() >= MOST_SAID || said.contains(a_field)) {
				return;
			}
			said.emplace(a_field);
		}
		if (const auto fn = say.load()) {
			fn(a_field);
		}
	}

	template <class... T>
	[[nodiscard]] bool All(T... a_values)
	{
		return (std::isfinite(a_values) && ...);
	}

	// Whether all of a_values are numbers; if not, a_field is refused, and the caller leaves the engine as it is.
	template <class... T>
	[[nodiscard]] bool Good(std::string_view a_field, T... a_values)
	{
		if (All(a_values...)) {
			return true;
		}
		Refuse(a_field);
		return false;
	}

	// a_value, or a_kept (what the engine has now) in its place; 0 if that is no number either.
	[[nodiscard]] inline float Or(float a_value, float a_kept, std::string_view a_field)
	{
		return Good(a_field, a_value) ? a_value : All(a_kept) ? a_kept : 0.0f;
	}

	// The largest angle taken, in radians: some sixteen turns either way, far past any the game or a mod gives, which keeps
	// its own within one circle.
	inline constexpr float MOST_ANGLE = 100.0f;

	template <class... T>
	[[nodiscard]] bool AllAngles(T... a_values)
	{
		return ((std::abs(a_values) <= MOST_ANGLE) && ...);  // (false for one that is no number)
	}

	// Or, for a heading or a pitch: every one the engine is given passes here or Turn.
	[[nodiscard]] inline float Angle(float a_value, float a_kept, std::string_view a_field)
	{
		if (AllAngles(a_value)) {
			return a_value;
		}
		Refuse(a_field);
		return AllAngles(a_kept) ? a_kept : 0.0f;
	}

	// Angle of all three, whole, as Point keeps a point.
	template <class P>
	[[nodiscard]] P Turn(const P& a_value, const P& a_kept, std::string_view a_field)
	{
		if (AllAngles(a_value.x, a_value.y, a_value.z)) {
			return a_value;
		}
		Refuse(a_field);
		auto out = a_kept;
		for (auto* v : { &out.x, &out.y, &out.z }) {
			*v = AllAngles(*v) ? *v : 0.0f;
		}
		return out;
	}

	// The same of a point, whole: never one axis of the new with two of the old.
	template <class P>
	[[nodiscard]] P Point(const P& a_value, const P& a_kept, std::string_view a_field)
	{
		if (Good(a_field, a_value.x, a_value.y, a_value.z)) {
			return a_value;
		}
		auto out = a_kept;
		for (auto* v : { &out.x, &out.y, &out.z }) {
			*v = All(*v) ? *v : 0.0f;
		}
		return out;
	}
}
