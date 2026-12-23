#pragma once

#include "FormIds.h"
#include "Protocol.h"

#include <cstddef>
#include <cstdint>
#include <unordered_set>
#include <vector>

// The trigger areas the group has set off this session (docs/DESIGN.md, "Trigger areas"): kept by the server for whoever was not
// there, so a player who walks in later has it start for them and does not start it for everyone a second time. Free of the
// game and of the transports: tests/TriggerTests.cpp. Kept as the doors are (RefBook.h): until the session ends or the host
// is in another world, whatever save of the same one it loads. The host's game adds those its save remembers (kHostTriggers).
class TriggerBook
{
public:
	explicit TriggerBook(std::size_t a_max = Protocol::MAX_TRIGGERS) : max(a_max) {}

	enum class Take : std::uint8_t
	{
		kNew,
		kKnown,
		kRefused,  // no area of the load order
		kFull,     // it keeps what it has
	};

	// A set-off passed on.
	Take Add(std::uint32_t a_ref)
	{
		if (a_ref == 0 || FormIds::IsRuntime(a_ref)) {
			return Take::kRefused;
		}
		if (known.contains(a_ref)) {
			return Take::kKnown;
		}
		if (order.size() >= max) {
			return Take::kFull;
		}
		known.insert(a_ref);
		order.push_back(a_ref);
		return Take::kNew;
	}

	// The host's game put it back as it was made: there to walk into again.
	void Forget(std::uint32_t a_ref)
	{
		if (known.erase(a_ref) != 0) {
			std::erase(order, a_ref);
		}
	}

	void Clear()
	{
		known.clear();
		order.clear();
	}

	[[nodiscard]] const std::vector<std::uint32_t>& All() const { return order; }  // oldest first
	[[nodiscard]] std::size_t                       Size() const { return order.size(); }

private:
	std::size_t                       max;
	std::unordered_set<std::uint32_t> known;
	std::vector<std::uint32_t>        order;
};
