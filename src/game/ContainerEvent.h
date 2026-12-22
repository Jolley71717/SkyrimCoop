#pragma once

#include <RE/Skyrim.h>

// The reference a TESContainerChangedEvent names: an item that keeps its own reference in an inventory (a persistent one), or
// the one a dropped item became; 0 for none. The event holds its form id. CommonLibSSE-NG declares it an ObjectRefHandle, and
// a handle's lookup of a form id finds nothing, or another reference. The engine's own senders: +23F640 (an item gained: the
// id at +14 of the reference its extra data names) and +2310F0 (an item dropped), the same in 1.5.97 (+1ECE20,
// ID 15909).
namespace ContainerEvent
{
	[[nodiscard]] inline RE::FormID NamedReference(const RE::TESContainerChangedEvent& a_event)
	{
		return static_cast<RE::FormID>(a_event.reference.native_handle());
	}
}
