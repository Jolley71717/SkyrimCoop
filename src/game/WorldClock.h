#pragma once

#include "Protocol.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The session's time of day, timescale and weather (docs/DESIGN.md, "Time and weather"; the rules, free of the game, are
// src/game/ClockRules.h). Every game says its clock every 5 s and at once on a change (kClock); the server passes on only
// the clock owner's (the host's game, else the player there longest), and every other game follows it: its hour (a
// sleep or a wait of the owner's is one here too; its own are undone within the day), its timescale, and outside in
// the owner's sky (its worldspace, or one on its climate: a walled city) its weather. Nothing is followed while this
// game's own Sleep/Wait runs. A game in the Helgen opening (ClockRules::OpeningHolds) keeps its own and says nothing,
// and its log says when that starts and ends.
//
// From the tick only (GameThread), and from SKSE's messages on the main thread (BeforeSave, AfterLoad).
namespace WorldClock
{
	using SendFn = std::function<void(std::vector<std::uint8_t>)>;

	// The session let us in as a_playerId: the owner's clock is lined up afresh.
	void Welcomed(std::uint32_t a_playerId);

	// Once a tick while in a session and let in: follows the owner's clock heard, and says ours when it is due.
	void Frame(const SendFn& a_send);

	// Whether our player is in the Helgen opening (ClockRules::OpeningHolds), read now. Main thread.
	[[nodiscard]] bool InHelgen();

	// The owner's clock, from the session (kRemoteClock).
	void Heard(const Protocol::ClockState& a_clock);

	// A friend's weather magic, asked of this game as the clock owner (kRemoteWeatherAsk): set under our sky (held until
	// that friend says it ended, leaves, or ClockRules::MAGIC_HOLD_MAX), or let go.
	void HeardAsk(const Protocol::WeatherAsk& a_ask);

	// Watches our player's magic (TESMagicEffectApplyEvent): a weather it makes while this game follows the owner's sky
	// is asked of the owner. Once, when the game's data is loaded; false when the event source is missing.
	bool Install();

	// A player left: if they kept the clock, this game stops following it until the next owner speaks.
	void Left(std::uint32_t a_playerId);

	// A save is about to be written: our own timescale goes into it, not the owner's (set again on the next tick).
	void BeforeSave();

	// A save was loaded or a new game started: our day count and timescale are the save's; lined up again.
	void AfterLoad();

	// Whether our player is still in the Helgen opening (ClockRules::OpeningHolds).
	[[nodiscard]] bool InOpening();

	// The session ended: our own timescale back, nothing followed.
	void Clear();

	// --- Sleep and wait together (src/game/Rest.h), which decides; this is the one place that moves the clock ---

	// Our hour count: the day count now. None while there is no world.
	[[nodiscard]] std::optional<double> Days();

	// What rest rules ask of the next Frame. hold: the owner's clock is not followed (our own agreed rest is ahead of it).
	// quiet: ours is not said (our menu passes hours nobody agreed to). agreed: a move forward is one the player knows of.
	struct RestSays
	{
		bool hold = false;
		bool quiet = false;
		bool agreed = false;
	};
	void Rest(const RestSays& a_says);

	// As the clock's owner: our clock forward by hours everyone agreed to, over the next ticks. PassLeft: of them, still to go.
	void                 Pass(double a_hours);
	[[nodiscard]] double PassLeft();

	// Our hour (0 with no world), whether another game's clock is followed, and the hours that one is ahead of ours (below 0:
	// behind; none when none is followed). a_rested: how far ahead our own rests can have brought us.
	[[nodiscard]] double                Hour();
	[[nodiscard]] bool                  Follows();
	[[nodiscard]] std::optional<double> Ahead(double a_rested);

	// Hours of our own menu nobody agreed to, taken back at once, when ours is the session's clock (a follower's are undone
	// by the following itself). False when they could not be (across midnight).
	bool TakeBack(double a_hours);

	// Developer channel: `clock` (one line: the hour, the day count, the timescale, the sky, the counts) and `clock pick
	// <clear|cloudy|rain|snow> [n]` (the n-th weather of the base game of that kind that is not the current one, for the
	// rig: both games pick the same), `clock weather <hex>` (this game's own weather changed, not as an override: one the
	// session's weather may undo) and `clock release` (any weather override let go).
	[[nodiscard]] std::string Command(std::string_view a_args);
}
