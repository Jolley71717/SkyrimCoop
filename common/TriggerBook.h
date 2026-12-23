#pragma once

#include "FormIds.h"
#include "Protocol.h"

#include <cstddef>
#include <cstdint>
#include <unordered_set>
#include <vector>

// The trigger areas the group has set off this session (docs/DESIGN.md, "Trigger areas"): kept by the server for whoever was not
// there, so a player who walks in later has it start for them and does not start it for everyone a second time. Free of the
// game and of the transports: tests/TriggerTests.cpp. Kept until the session ends or the host's world is a new one.
class TriggerBook
{
public:
	explicit TriggerBook(std::size_t a_max = Protocol::MAX_TRIGGERS) : max(a_max) {}

	// A set-off passed on: true when it is new here. A full book keeps what it has.
	bool Add(std::uint32_t a_ref)
	{
		if (a_ref == 0 || FormIds::IsRuntime(a_ref) || order.size() >= max || !known.insert(a_ref).second) {
			return false;
		}
		order.push_back(a_ref);
		return true;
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
