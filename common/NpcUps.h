#pragma once

#include "Protocol.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <vector>

// The dead a spell has up again for a while (Raise Zombie, Dead Thrall), as the server keeps them (docs/DESIGN.md, "Raised
// dead"). The session has such an NPC dead all along (common/NpcFates.h); what is kept here is that its body is up, and whose:
// - its caster's game runs it, whoever ran it before, until that game says it fell. Nobody else is given it meanwhile;
// - the first word the server takes has it: a second player who raised the same body at the same moment is told so, and
//   their game puts its own down. Once it fell, anyone may raise it again, its last caster too;
// - one that lives in another game is never taken for a zombie: that body is dead in the caster's world alone, and stays
//   the caster's alone;
// - it falls for everyone when its caster's game leaves.
// No game and no network here: tests/RaisedTests.cpp.
namespace NpcUps
{
	enum class Took : std::uint8_t
	{
		kUp,      // it is up, and the sender's
		kHealth,  // it was theirs already: its health
		kTaken,   // another player has it up
		kLives,   // it lives in a game that runs it
		kRefused,  // another game's spawn, or no room
	};

	class Book
	{
	public:
		static constexpr std::size_t MOST = 256;

		// a_owner: who runs it now (0: nobody). a_dead: the session has it dead.
		Took Up(std::uint32_t a_player, const Protocol::NpcUp& a_up, std::uint32_t a_owner, bool a_dead)
		{
			if (a_player == 0 || a_up.key.id == 0) {
				return Took::kRefused;
			}
			if (const auto it = ups.find(a_up.key); it != ups.end()) {
				if (it->second.player != a_player) {
					return Took::kTaken;
				}
				it->second.share = a_up.share;
				return Took::kHealth;  // (of the life it was taken in: another life's word never comes here, Server)
			}
			if (a_up.key.IsSpawn() && a_up.key.spawner != a_player) {
				return Took::kRefused;  // a spawn is run by its spawner's game alone
			}
			if (!a_dead && a_owner != 0 && a_owner != a_player) {
				return Took::kLives;
			}
			if (ups.size() >= MOST) {
				return Took::kRefused;
			}
			ups.emplace(a_up.key, One{ a_player, a_up.share, a_up.life });
			return Took::kUp;
		}

		// True when it was up and theirs: it is down now.
		bool Down(std::uint32_t a_player, const Protocol::NpcKey& a_key)
		{
			const auto it = ups.find(a_key);
			if (it == ups.end() || it->second.player != a_player) {
				return false;
			}
			ups.erase(it);
			return true;
		}

		[[nodiscard]] bool Has(const Protocol::NpcKey& a_key) const { return ups.contains(a_key); }
		// Whose it is (0: it is not up).
		[[nodiscard]] std::uint32_t Whose(const Protocol::NpcKey& a_key) const
		{
			const auto it = ups.find(a_key);
			return it == ups.end() ? 0 : it->second.player;
		}

		// A player left: those of theirs, down now.
		std::vector<Protocol::NpcKey> Left(std::uint32_t a_player)
		{
			std::vector<Protocol::NpcKey> out;
			std::erase_if(ups, [&](const auto& a_one) {
				if (a_one.second.player != a_player) {
					return false;
				}
				out.push_back(a_one.first);
				return true;
			});
			return out;
		}

		// A spawn its spawner's engine deleted.
		void Gone(const Protocol::NpcKey& a_key) { ups.erase(a_key); }

		[[nodiscard]] std::vector<Protocol::NpcUp> All() const
		{
			std::vector<Protocol::NpcUp> out;
			out.reserve(ups.size());
			for (const auto& [key, one] : ups) {
				out.push_back({ .player = one.player, .key = key, .what = Protocol::UpWhat::kUp, .share = one.share, .life = one.life });
			}
			return out;
		}

		void                      Clear() { ups.clear(); }
		[[nodiscard]] std::size_t Size() const { return ups.size(); }

	private:
		struct One
		{
			std::uint32_t player = 0;
			float         share = 1;
			std::uint32_t life = 0;  // whose body it is
		};
		std::map<Protocol::NpcKey, One> ups;
	};
}
