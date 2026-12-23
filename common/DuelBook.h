#pragma once

#include "Protocol.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <vector>

// Who asked whom for a duel and who fights one (docs/DESIGN.md, "Duels"): the server's book, free of the network
// (tests/DuelTests.cpp). Each change gives what is to be said, and to whom.
class DuelBook
{
public:
	using Clock = std::chrono::steady_clock;
	using News = Protocol::DuelNews;
	using What = Protocol::DuelWhat;

	static constexpr std::chrono::seconds ANSWER_WITHIN{ 30 };
	// After a no, no answer, or a question taken back, the same player is not asked by the same one for this long.
	static constexpr std::chrono::seconds ASK_AGAIN{ 30 };

	struct Told
	{
		std::uint32_t to = 0;  // 0: everyone
		News          news;

		bool operator==(const Told&) const = default;
	};
	using Said = std::vector<Told>;

	// a_can: whether a player is in the session and not down, and the host allows duels.
	template <class Can>
	[[nodiscard]] Said Say(std::uint32_t a_from, const Protocol::DuelSay& a_say, Clock::time_point a_now, Can&& a_can)
	{
		Said out;
		switch (a_say.word) {
		case Protocol::DuelWord::kAsk:
			Ask(out, a_from, a_say.player, a_now, a_can(a_from) && a_can(a_say.player));
			break;
		case Protocol::DuelWord::kYes:
			if (Asks(a_say.player, a_from)) {
				if (a_can(a_from) && a_can(a_say.player)) {
					Begin(out, a_say.player, a_from);
				} else {
					Forget(a_say.player);
					out.push_back({ a_say.player, { What::kCannot, a_say.player, a_from } });
					out.push_back({ a_from, { What::kTakenBack, a_say.player, a_from } });
				}
			}
			break;
		case Protocol::DuelWord::kNo:
			if (Asks(a_say.player, a_from)) {
				Forget(a_say.player);
				refused.push_back({ a_say.player, a_from, a_now + ASK_AGAIN });
				out.push_back({ a_say.player, { What::kRefused, a_say.player, a_from } });
			}
			break;
		case Protocol::DuelWord::kStop:
			TakeBack(out, a_from, a_now);
			Over(out, a_from);
			break;
		}
		return out;
	}

	// One is down: the other won. What they asked, or are asked, is over too.
	[[nodiscard]] Said Down(std::uint32_t a_player)
	{
		Said out;
		Drop(out, a_player);
		if (const auto it = Of(a_player); it != duels.end()) {
			const auto winner = it->first == a_player ? it->second : it->first;
			duels.erase(it);
			out.push_back({ 0, { What::kWon, winner, a_player } });
		}
		return out;
	}

	[[nodiscard]] Said Left(std::uint32_t a_player)
	{
		Said out;
		Drop(out, a_player);
		Over(out, a_player);
		std::erase_if(refused, [&](const Refused& a_one) { return a_one.asker == a_player || a_one.asked == a_player; });
		return out;
	}

	// The host allows no duels any more.
	[[nodiscard]] Said Off()
	{
		Said out;
		while (!asks.empty()) {
			TakeBack(out, asks.front().asker);
		}
		while (!duels.empty()) {
			Over(out, duels.front().first);
		}
		return out;
	}

	[[nodiscard]] Said Tick(Clock::time_point a_now)
	{
		Said out;
		std::erase_if(asks, [&](const Open& a_ask) {
			if (a_now < a_ask.until) {
				return false;
			}
			out.push_back({ a_ask.asker, { What::kNoAnswer, a_ask.asker, a_ask.asked } });
			out.push_back({ a_ask.asked, { What::kNoAnswer, a_ask.asker, a_ask.asked } });
			refused.push_back({ a_ask.asker, a_ask.asked, a_now + ASK_AGAIN });
			return true;
		});
		std::erase_if(refused, [&](const Refused& a_one) { return a_now >= a_one.until; });
		return out;
	}

	void Clear()
	{
		asks.clear();
		duels.clear();
		refused.clear();
	}

	[[nodiscard]] bool Fights(std::uint32_t a_player) const
	{
		return std::ranges::any_of(duels, [&](const Duel& a_duel) { return a_duel.first == a_player || a_duel.second == a_player; });
	}

private:
	struct Open
	{
		std::uint32_t     asker = 0, asked = 0;
		Clock::time_point until;
	};
	struct Refused
	{
		std::uint32_t     asker = 0, asked = 0;
		Clock::time_point until;
	};
	struct Duel
	{
		std::uint32_t first = 0, second = 0;
	};

	[[nodiscard]] bool Asks(std::uint32_t a_asker, std::uint32_t a_asked) const
	{
		return std::ranges::any_of(asks, [&](const Open& a_ask) { return a_ask.asker == a_asker && a_ask.asked == a_asked; });
	}

	[[nodiscard]] std::vector<Duel>::iterator Of(std::uint32_t a_player)
	{
		return std::ranges::find_if(duels, [&](const Duel& a_duel) { return a_duel.first == a_player || a_duel.second == a_player; });
	}

	void Ask(Said& a_out, std::uint32_t a_from, std::uint32_t a_to, Clock::time_point a_now, bool a_can)
	{
		if (Asks(a_from, a_to)) {
			return;  // asked already
		}
		if (a_can && a_from != a_to && Asks(a_to, a_from) && !Fights(a_from) && !Fights(a_to)) {
			Begin(a_out, a_to, a_from);  // each asked the other: that is a yes
			return;
		}
		// One question at a time for the one asked, so nobody answers another than they read.
		const bool waits = std::ranges::any_of(asks, [&](const Open& a_ask) { return a_ask.asked == a_to; });
		const bool soon = std::ranges::any_of(refused, [&](const Refused& a_one) { return a_one.asker == a_from && a_one.asked == a_to && a_now < a_one.until; });
		if (!a_can || a_from == a_to || Fights(a_from) || Fights(a_to) || waits || soon) {
			a_out.push_back({ a_from, { What::kCannot, a_from, a_to } });
			return;
		}
		TakeBack(a_out, a_from, a_now);
		asks.push_back({ a_from, a_to, a_now + ANSWER_WITHIN });
		a_out.push_back({ a_to, { What::kAsked, a_from, a_to } });
		a_out.push_back({ a_from, { What::kWaits, a_from, a_to } });
	}

	void Begin(Said& a_out, std::uint32_t a_asker, std::uint32_t a_asked)
	{
		Forget(a_asker);
		Drop(a_out, a_asker);
		Drop(a_out, a_asked);
		duels.push_back({ a_asker, a_asked });
		a_out.push_back({ 0, { What::kBegan, a_asker, a_asked } });
	}

	void Forget(std::uint32_t a_asker)
	{
		std::erase_if(asks, [&](const Open& a_ask) { return a_ask.asker == a_asker; });
	}

	// What a player asked: the one asked is told that it is off. a_now: they took it back themselves.
	void TakeBack(Said& a_out, std::uint32_t a_asker, std::optional<Clock::time_point> a_now = std::nullopt)
	{
		std::erase_if(asks, [&](const Open& a_ask) {
			if (a_ask.asker != a_asker) {
				return false;
			}
			a_out.push_back({ a_ask.asked, { What::kTakenBack, a_ask.asker, a_ask.asked } });
			a_out.push_back({ a_ask.asker, { What::kTakenBack, a_ask.asker, a_ask.asked } });
			if (a_now) {
				refused.push_back({ a_ask.asker, a_ask.asked, *a_now + ASK_AGAIN });
			}
			return true;
		});
	}

	// Every question a player is in, either way.
	void Drop(Said& a_out, std::uint32_t a_player)
	{
		TakeBack(a_out, a_player);
		std::erase_if(asks, [&](const Open& a_ask) {
			if (a_ask.asked != a_player) {
				return false;
			}
			a_out.push_back({ a_ask.asker, { What::kCannot, a_ask.asker, a_ask.asked } });
			a_out.push_back({ a_ask.asked, { What::kTakenBack, a_ask.asker, a_ask.asked } });
			return true;
		});
	}

	void Over(Said& a_out, std::uint32_t a_player)
	{
		if (const auto it = Of(a_player); it != duels.end()) {
			a_out.push_back({ 0, { What::kOver, it->first, it->second } });
			duels.erase(it);
		}
	}

	std::vector<Open>    asks;
	std::vector<Duel>    duels;
	std::vector<Refused> refused;
};
