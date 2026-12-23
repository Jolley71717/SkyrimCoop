#pragma once

#include "Name.h"
#include "Protocol.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Who waits for the host's word to join (docs/DESIGN.md, "Asking before a player joins"), by player and not by connection: one
// whose connection drops keeps their number and their place for a while, so an answer given meanwhile counts, and coming back
// again and again tells the host nothing new. The server's thread only.
class JoinBook
{
public:
	using Clock = std::chrono::steady_clock;
	// Who a player is, for the answers the host gives about them: the account the transport vouches for, or by address the
	// number their game says (first 0). Both 0: nothing to know them by.
	using Known = std::pair<std::uint64_t, std::uint64_t>;

	struct Asker
	{
		std::uint32_t                    number = 0;
		Known                            known{};
		std::uint64_t                    account = 0;   // for a ban
		std::uint64_t                    identity = 0;  // ... the number their game says
		std::string                      name;          // as they first said it: the one the host answers about
		std::string                      accountName;
		std::optional<bool>              steamFriend;
		Clock::time_point                since{};
		std::optional<Clock::time_point> gone;  // their connection dropped then; none while it stands
	};

	// One asks, or is back: their entry, with its number as before when they are still in the book. nullptr: the book is full.
	Asker* Ask(const Known& a_known, std::uint64_t a_account, std::uint64_t a_identity, std::string_view a_name, Clock::time_point a_now)
	{
		if (a_known != Known{}) {
			if (const auto it = std::ranges::find(askers, a_known, &Asker::known); it != askers.end()) {
				it->gone.reset();
				return &*it;
			}
		}
		if (askers.size() >= Protocol::MAX_JOIN_WAITING) {
			// One who is not even there makes room: the one gone longest.
			auto oldest = askers.end();
			for (auto it = askers.begin(); it != askers.end(); ++it) {
				if (it->gone && (oldest == askers.end() || *it->gone < *oldest->gone)) {
					oldest = it;
				}
			}
			if (oldest == askers.end()) {
				return nullptr;
			}
			askers.erase(oldest);
		}
		const auto number = nextNumber++;
		askers.push_back({ .number = number, .known = a_known, .account = a_account, .identity = a_identity, .name = Name::Shown(a_name, number), .since = a_now });
		return &askers.back();
	}

	[[nodiscard]] Asker* Find(std::uint32_t a_number)
	{
		const auto it = std::ranges::find(askers, a_number, &Asker::number);
		return it != askers.end() ? &*it : nullptr;
	}

	// Their connection dropped. One known by nothing can't be told when they are back, and is forgotten.
	void Gone(std::uint32_t a_number, Clock::time_point a_now)
	{
		if (const auto asker = Find(a_number)) {
			if (asker->known == Known{}) {
				Forget(a_number);
			} else {
				asker->gone = a_now;
			}
		}
	}

	void Forget(std::uint32_t a_number)
	{
		std::erase_if(askers, [&](const auto& a_asker) { return a_asker.number == a_number; });
	}

	// Takes out who has waited too long since they first asked (returned; one not there then, gone set, never heard that nobody
	// answered), and who has been gone too long.
	std::vector<Asker> Tick(Clock::time_point a_now, Clock::duration a_wait, Clock::duration a_remember)
	{
		std::vector<Asker> late;
		std::erase_if(askers, [&](const auto& a_asker) {
			if (a_now - a_asker.since > a_wait) {
				late.push_back(a_asker);
				return true;
			}
			return a_asker.gone && a_now - *a_asker.gone > a_remember;
		});
		return late;
	}

	[[nodiscard]] std::vector<Asker>&       All() { return askers; }  // the first to ask first
	[[nodiscard]] const std::vector<Asker>& All() const { return askers; }

private:
	std::vector<Asker> askers;
	std::uint32_t      nextNumber = 1;
};
