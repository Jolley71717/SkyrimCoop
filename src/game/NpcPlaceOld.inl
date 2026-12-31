// How NpcSync decided what to do about a copy before NpcRules::WhatToPlace: its text as it was, but for the lines that
// took away or logged, which name the answer here. Kept to be compared with the rule, never to decide anything.
// No header of its own: tests/NpcPlaceTests.cpp includes it among its stand-ins for the game, over every combination,
// and NpcSync.cpp in a build for testing (xmake.lua, compare_rules), beside the rule in the game.
namespace OldPlaces
{
	inline void PlaceOfLoadOrder(const Key& key, Copy& copy, const std::optional<StateBuffer::Sampled>& sample, bool want, Clock::time_point a_now, const Showing& showing, DueWork& due)
	{
		const auto& [actor, ours, changed] = showing;
		auto& [work, placing] = due;
		// One of the load order, ours not drawn here (NpcRules::WhoShows).
		const bool made = want && !FormIds::IsRuntime(copy.base) && RE::TESForm::LookupByID<RE::TESNPC>(copy.base);
		if (want && !actor && made && !changed && !ours.coming && a_now >= copy.placeAfter && placing < NpcRules::PLACED_A_TICK && scriptsHooked &&
			OverLoadedCell(sample->state)) {
			++placing;
			work.push_back({ .key = key, .place = true, .base = copy.base, .at = sample->state });
		}
	}

	inline NpcRules::Placing PlaceOrTakeAway(const Key& key, Copy& copy, const std::optional<StateBuffer::Sampled>& sample, HorseRules::CopyIs horseIs,
		NpcRules::Mode mode, bool keepBody, Clock::time_point a_now, const std::optional<Protocol::PlayerState>& a_here,
		const LootRules::SpawnBook::Cut& cutShort, const Showing& showing, DueWork& due)
	{
		auto& [actor, ours, changed] = showing;
		auto& [work, placing] = due;
		auto answer = NpcRules::Placing::kNothing;
		// A spawn's copy is there only while it is mirrored: left to its own AI, another game's summon
		// would be nobody's here. A made NPC's body stays (its runner sends no states of a body).
		const auto told = health.find(key);
		const bool want = horseIs == HorseRules::CopyIs::kShown && NpcRules::PlacesLiving(mode == NpcRules::Mode::kMirror && copy.base != 0, copy.bodyAt.has_value(), told != health.end() && told->second.RunnerDead());
		const bool body = actor && actor->IsDead() && theirMade.contains(key);
		if (copy.leftId == 0 || !RemotePlayers::IsPutBy(copy.leftId) || !RE::TESForm::LookupByID(copy.leftId)) {
			copy.comesSince.reset();
		} else if (!copy.comesSince) {
			copy.comesSince = a_now;
		}
		const bool comes = CopyBack::Awaited(copy.comesSince ? std::optional{ a_now - *copy.comesSince } : std::nullopt);
		if (want) {
			copy.bodyAt.reset();
		}
		if (!key.IsSpawn()) {
			PlaceOfLoadOrder(key, copy, sample, want, a_now, showing, due);
		} else if (want && !actor && !comes && a_now >= copy.placeAfter && (!NpcRules::OfLoadOrder(key) || (scriptsHooked && OverLoadedCell(sample->state)))) {
			work.push_back({ .key = key, .place = true, .base = copy.base, .at = sample->state });
		}
		const bool placed = !work.empty() && work.back().place && work.back().key == key;
		const bool waits = !copy.buffer.snapshots.empty() && NpcRules::PlacedWaits(key.IsSpawn(), mode, a_now - copy.buffer.snapshots.back().stamp);
		if (placed) {
			answer = NpcRules::Placing::kPlace;
		} else if (copy.bodyAt && key.IsSpawn() && cutShort.Has({ key.id, key.spawner })) {
			copy.bodyAt.reset();
			answer = NpcRules::Placing::kForgetBody;
		} else if (!actor && !changed && !ours.coming && copy.bodyAt && copy.base != 0 && a_now >= copy.placeAfter && scriptsHooked && placing < NpcRules::PLACED_A_TICK &&
				   NpcRules::PlacesBody(FromUs(copy.bodyAt, a_here), OverLoadedCell(*copy.bodyAt))) {
			// its body back: placed alive, with no scripts, killed at once by its runner's word (TendCopyHealth's kKill)
			++placing;
			work.push_back({ .key = key, .place = true, .body = true, .base = copy.base, .at = *copy.bodyAt });
			answer = NpcRules::Placing::kPlaceBody;
		} else if (!want && actor && !keepBody && !body && !waits && horseIs != HorseRules::CopyIs::kHeld && NpcRules::SpawnLeaves(mode, a_now - copy.placedAt, copy.bodyBack, copy.takenUp)) {
			answer = NpcRules::Placing::kTakeAway;
		}
		return answer;
	}

	// Its answer alone: what it changes is put back, what it would have had done is dropped.
	inline NpcRules::Placing Answer(const Key& key, Copy& copy, const std::optional<StateBuffer::Sampled>& sample, HorseRules::CopyIs horseIs, NpcRules::Mode mode, bool keepBody,
		Clock::time_point a_now, const std::optional<Protocol::PlayerState>& a_here, const LootRules::SpawnBook::Cut& cutShort, const Showing& showing, std::size_t placing)
	{
		const auto bodyAt = copy.bodyAt;
		const auto comesSince = copy.comesSince;
		DueWork    due;
		due.placing = placing;
		const auto answer = PlaceOrTakeAway(key, copy, sample, horseIs, mode, keepBody, a_now, a_here, cutShort, showing, due);
		copy.bodyAt = bodyAt;
		copy.comesSince = comesSince;
		return answer;
	}
}
