#pragma once

// The three trigger events, which CommonLibSSE-NG names but does not lay out (RE/S/ScriptEventSourceHolder.h). Read from
// the game (1.6.x/1.7.104): the trigger volume's update (+4066C0) fills {the trigger, the reference that came in} and
// sends it through ScriptEventSourceHolder+0x1028 (enter); the script machine's sinks read the trigger at +0 (its handle,
// by its form type at +0x1A) and the reference at +8 (the Papyrus argument): +9E0000 (TESTriggerEvent, "OnTrigger",
// SkyrimVM+0x158), +9E01A0 (TESTriggerEnterEvent, "OnTriggerEnter", +0x160), +9E0340 (TESTriggerLeaveEvent,
// "OnTriggerLeave", +0x168). Both are smart pointers the sender holds a reference on.
namespace RE
{
	struct TESTriggerEvent
	{
		NiPointer<TESObjectREFR> caster;  // 00: the trigger
		NiPointer<TESObjectREFR> target;  // 08: the reference in it
	};
	static_assert(sizeof(TESTriggerEvent) == 0x10);

	struct TESTriggerEnterEvent
	{
		NiPointer<TESObjectREFR> caster;  // 00: the trigger
		NiPointer<TESObjectREFR> target;  // 08: the reference that came in
	};
	static_assert(sizeof(TESTriggerEnterEvent) == 0x10);

	struct TESTriggerLeaveEvent
	{
		NiPointer<TESObjectREFR> caster;  // 00: the trigger
		NiPointer<TESObjectREFR> target;  // 08: the reference that left
	};
	static_assert(sizeof(TESTriggerLeaveEvent) == 0x10);
}
