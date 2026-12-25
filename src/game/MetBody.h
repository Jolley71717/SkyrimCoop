#pragma once

#include <cstdint>

// Whom a body of the physics world that a ray or a sweep met belongs to. tests/EngineCallTests.cpp fails where one is read outside the lock.
namespace MetBody
{
	// The layer a body is on, by its own filter.
	[[nodiscard]] inline std::uint32_t LayerOf(const RE::hkpCollidable& a_body) { return static_cast<std::uint32_t>(a_body.broadPhaseHandle.collisionFilterInfo.GetCollisionLayer()); }

	// A body met, as far as it may be read: its layer, and the form id of the reference it belongs to (0: none).
	struct Owner
	{
		std::uint32_t layer = 0;
		RE::FormID    ref = 0;
	};

	// Only under the world's lock (bhkWorld::worldLock), taken before the body was met. The body's link to its 3D is cleared under that
	// lock, for writing (+1047EE0, ID 77802), before the 3D is freed: whoever reads the link under it finds the 3D still there, or no link.
	// That holds too where many are taken out at once (+104E020, ID 77908, to +104E030, ID 77909): the body itself then stays in the world
	// after its 3D is gone, until the end of it (+104A570, ID 77845).
	// No count is taken of the 3D: CommonLib's FindCollidableRef (+404740, ID 26003; SE +3A4DD0, ID 25466) takes one and gives it
	// back, and 3D on its way out, its count at 0 already, would then be deleted a second time (read in the code, not seen in a game).
	// This is that function without the count: the body's 3D (+1051DE0, ID 77988; SE +DAD060, ID 76160), which the engine's projectile
	// with a radius reads so under its lock too (+868130, ID 47299), and up from it to the reference (+2EECE0, ID 19750; SE +2945E0,
	// ID 19323). The reference itself is looked at after the lock: what it is asked may take others.
	[[nodiscard]] inline Owner OwnerOf(const RE::hkpCollidable& a_body)
	{
		using Find = RE::NiAVObject*(const RE::hkpCollidable*);
		static REL::Relocation<Find> find{ RELOCATION_ID(76160, 77988) };  // +1051DE0; SE +DAD060
		const auto object = find(&a_body);
		const auto ref = object ? RE::TESObjectREFR::FindReferenceFor3D(object) : nullptr;
		return { LayerOf(a_body), ref ? ref->GetFormID() : 0 };
	}

	[[nodiscard]] inline RE::TESObjectREFR* RefOf(const Owner& a_owner) { return a_owner.ref ? RE::TESForm::LookupByID<RE::TESObjectREFR>(a_owner.ref) : nullptr; }
}
