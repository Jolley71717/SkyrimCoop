#pragma once

#include "Protocol.h"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

// What calms, frightens, enrages, heartens or paralyses an NPC, held in every game (src/game/MindRules.h;
// docs/DESIGN.md, "Magic on NPCs", "In every game").
//
// The game that runs an NPC says what is on its mind (kNpcMinds) as it changes; the session keeps it. A copy holds the
// same effects, so the followers and the NPCs of its own game leave a calmed one alone and turn on an enraged one. The
// next game to run the NPC goes on with them, with the time they have left: it takes the NPC over the moment its player
// fights it, which a calm or a fear cast on it does. One that joins later hears them all.
//
// Main thread, but for the two hooks (whatever thread adds an effect).
namespace Minds
{
	using SendFn = std::function<void(std::vector<std::uint8_t>, bool)>;

	// At kDataLoaded: the engine's check of an effect it is about to put on, and that check's own conditions, for the
	// effects another game has judged already. The log says why when it does not go in: nothing is carried over then.
	void Install();

	void Started(std::uint32_t a_ourId);
	// Once a tick in a session after the welcome, after NpcSync's and Knocks': ours said, friends' put on, set and ended.
	void Frame(const SendFn& a_send);
	void Heard(const Protocol::NpcMinds& a_msg);
	// A spawn is no more, and its key may be the next one's: nothing the session said of its mind is that one's.
	void SpawnGone(const Protocol::NpcKey& a_key);
	void Renamed(const Protocol::NpcKey& a_old, const Protocol::NpcKey& a_new);  // NpcMade::was
	// Another player left, and their spawns with them: back again under the same number, their game gives those ids out anew.
	void Left(std::uint32_t a_player);
	void Clear();
	// A load or a new game took the world: the session's words stand, and are made so again as each NPC loads.
	void ForgetWorld();

	// While one of these lives, an effect this thread puts on has its magic effect's conditions met: its caster's game asked
	// them (kEffectMet). Its level and what resists it are still asked here.
	class ConditionsMet
	{
	public:
		explicit ConditionsMet(bool a_met);
		~ConditionsMet();
		ConditionsMet(const ConditionsMet&) = delete;
		ConditionsMet& operator=(const ConditionsMet&) = delete;

	private:
		bool before;
	};

	// How many effects of the mind are on an actor here, and the seconds the longest has left (0: none): `describe`.
	struct Held
	{
		std::size_t count = 0;
		float       left = 0;
	};
	[[nodiscard]] Held HeldBy(RE::Actor* a_actor);

	// Developer channel `minds`: counts. `minds <form id>`: what is on that actor's mind here, and the session's word of it.
	[[nodiscard]] std::string Command(std::string_view a_args);
}
