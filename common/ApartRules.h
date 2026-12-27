#pragma once

#include "Protocol.h"

#include <array>
#include <cstdint>
#include <optional>

// A game apart: in the session, but not in its world (docs/DESIGN.md, "Start new with friends"). While a player plays
// their own opening (the ride to Helgen, making the character, the keep: src/game/OpeningRules.h), their game's quests,
// scenes, NPCs, doors and dead are its own, and nothing of another game may touch them: the main quest's next stage said
// by a friend who is out already (MQ102 stage 10 or 12) sets MQ101's last ones and stops the opening under a player still
// in the cart. So that game neither says nor hears anything of the world until its opening is over, then comes into the
// world exactly as a joiner does: the server sends it all it sends after a welcome.
//
// Held at both ends by the one list below: what is not on it is the world's. A new message is the world's unless it is
// put here. No game and no network: tests/ApartTests.cpp.
namespace ApartRules
{
	// The messages of the session itself, which pass whether or not a game is apart.
	[[nodiscard]] constexpr bool OfTheSession(Protocol::MessageType a_type)
	{
		using MT = Protocol::MessageType;
		switch (a_type) {
		case MT::kHello:
		case MT::kWelcome:
		case MT::kReject:
		case MT::kChallenge:
		case MT::kPluginTable:
		case MT::kPlayerJoined:
		case MT::kPlayerLeft:
		case MT::kHeartbeat:
		case MT::kHeartbeatAck:
		case MT::kRoomWord:
		case MT::kRoom:
		case MT::kRoomStart:
		case MT::kApart:
		case MT::kName:
		// Who may come in, who is in with which mods, and the host's rules: not of the world.
		case MT::kPlayerMods:
		case MT::kHostCommand:
		case MT::kHouseDefault:
		case MT::kRemoved:
		case MT::kHostInfo:
		case MT::kRules:
		case MT::kJoinRule:
		case MT::kJoinWait:
		case MT::kJoinRequests:
		case MT::kJoinAnswer:
		// What is typed is for everyone in it, one in their own opening too.
		case MT::kChat:
		case MT::kRemoteChat:
		case MT::kChatRefused:
		// What a player in their opening is like, for the others in theirs: the server passes it between those alone.
		case MT::kOpening:
			return true;
		default:
			return false;
		}
	}

	// The looks from mods (kModLook), in parts. A game says all of them as it comes to others in their opening, and again when
	// one of them comes to where it is, not all the time. LOOK_PARTS is a large look: 47 parts for a head of 32,000 points, and
	// 17 for its sliders, pictures, bones, skin, dyes and what it wears (those seen in the tests' games took 11). Two of
	// them pass at once, the first and one said again, and one more every eight seconds.
	inline constexpr double LOOK_PARTS = 64.0;
	inline constexpr double MOD_LOOK_BURST = 2.0 * LOOK_PARTS;
	inline constexpr double MOD_LOOK_PER_SECOND = LOOK_PARTS / 8.0;
	// Our own game keeps a little under it, for what comes to the server closer together than it went: a look larger than that
	// takes longer and still comes whole.
	inline constexpr double OUR_MOD_LOOK_BURST = MOD_LOOK_BURST * 0.9;
	inline constexpr double OUR_MOD_LOOK_PER_SECOND = MOD_LOOK_PER_SECOND * 0.9;

	// What the server passes on of what a player in their opening is like (Protocol::OpeningPart), and how much of it: each
	// kind has its own budget a player (TokenBucket) and its own size, so that none can crowd out another. A kind that is not
	// here is not passed on, one carried inside another among them.
	struct Carried
	{
		Protocol::MessageType type;
		double                burst;
		double                perSecond;
		std::size_t           most;  // bytes, whole
		bool                  reliable;
	};
	inline constexpr std::array<Carried, 5> CARRIED{ {
		{ Protocol::MessageType::kPlayerState, 30.0, Protocol::STATES_PER_SECOND * 1.25, 256, false },
		{ Protocol::MessageType::kPlayerLooks, 8.0, 2.0, Protocol::MAX_LOOKS_SIZE, true },
		{ Protocol::MessageType::kPlayerFace, 4.0, 1.0, Protocol::MAX_FACE_SIZE, true },
		{ Protocol::MessageType::kPlayerActions, 48.0, 24.0, Protocol::MAX_PLAYER_ACTIONS_SIZE, true },
		{ Protocol::MessageType::kModLook, MOD_LOOK_BURST, MOD_LOOK_PER_SECOND, Protocol::MAX_MOD_LOOK_PART + 64, true },
	} };

	// Its place in CARRIED; none: it is not passed on.
	[[nodiscard]] constexpr std::optional<std::size_t> CarriedAt(Protocol::MessageType a_said, std::size_t a_size)
	{
		for (std::size_t i = 0; i < CARRIED.size(); ++i) {
			if (CARRIED[i].type == a_said) {
				return a_size <= CARRIED[i].most ? std::optional{ i } : std::nullopt;
			}
		}
		return std::nullopt;
	}

	// How often a player's place goes to those who are somewhere else in their opening: it tells them where that player is, and
	// no more. Between two in the same place each one passes, as their figure walks by them.
	inline constexpr double WHERE_BURST = 2.0;
	inline constexpr double WHERE_PER_SECOND = 1.25;

	// Whether a carried message goes to another in their opening. a_where: the sender's place is due for everyone just now.
	[[nodiscard]] constexpr bool GoesTo(Protocol::MessageType a_said, std::uint8_t a_from, std::optional<std::uint8_t> a_to, bool a_where)
	{
		return a_said != Protocol::MessageType::kPlayerState || a_where || (a_to && *a_to == a_from);
	}

	// Our game's side: what to do as its opening begins and ends. The server's word that we are back (the same turn as our
	// last ask) comes before the world it sends, so nothing said before it is taken into ours, and an answer to an ask
	// taken back since (a save from inside the opening loaded meanwhile) opens nothing.
	class Door
	{
	public:
		enum class Do : std::uint8_t
		{
			kNothing,
			kLeave,  // take the session's world down here, then say so (Word)
			kAsk,    // say we are back (Word); the world comes with the answer
		};

		// Let into the session: a_opening, our opening runs now. True: in its world at once.
		[[nodiscard]] bool Welcomed(bool a_opening)
		{
			*this = Door{ .turn = turn };
			shut = a_opening;
			if (shut) {
				++turn;
			}
			return !shut;
		}

		// Each frame in the session.
		[[nodiscard]] Do Step(bool a_opening)
		{
			if (a_opening && (!shut || asked)) {
				const bool wasIn = !shut;
				shut = true;
				asked = false;
				++turn;
				return wasIn ? Do::kLeave : Do::kAsk;
			}
			if (!a_opening && shut && !asked) {
				asked = true;
				++turn;
				return Do::kAsk;
			}
			return Do::kNothing;
		}

		// The word to say after Welcomed (when shut) and after a Step that is not kNothing.
		[[nodiscard]] Protocol::Apart Word() const { return { 0, !asked, turn }; }

		// The server's answer to our own word. True: come into the world now.
		[[nodiscard]] bool Answered(const Protocol::Apart& a_answer)
		{
			if (!shut || !asked || a_answer.on || a_answer.turn != turn) {
				return false;
			}
			shut = asked = false;
			return true;
		}

		[[nodiscard]] bool Shut() const { return shut; }

		// Whether a message goes out or is taken in now.
		[[nodiscard]] bool Passes(Protocol::MessageType a_type) const { return !shut || OfTheSession(a_type); }

		bool          shut = false;
		bool          asked = false;
		std::uint32_t turn = 0;
	};
}
