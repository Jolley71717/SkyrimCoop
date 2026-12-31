#include "Test.h"

#include "SourceTree.h"

#include "FormTranslate.h"
#include "NpcBook.h"
#include "ServerFixture.h"
#include "game/NpcRules.h"
#include "game/PlaceRules.h"
#include "game/Prediction.h"
#include "game/StateBuffer.h"

#include <limits>
#include <string>
#include <vector>

// Shared NPCs (docs/DESIGN.md, "NPCs"): their messages, the server's book of who runs each, what each game decides
// about the NPCs near its player, and the server passing on only a runner's word.

using namespace std::chrono_literals;

namespace
{
	using MT = Protocol::MessageType;
	using Why = Protocol::ClaimWhy;
	using Steady = std::chrono::steady_clock;

	constexpr std::uint8_t Type(MT a_type) { return static_cast<std::uint8_t>(a_type); }

	constexpr Protocol::NpcKey GUARD{ 0x00012345, 0 };
	constexpr Protocol::NpcKey WOLF{ 0x00023456, 0 };
	constexpr Protocol::NpcKey ATRONACH_OF_1{ 0xFF000801, 1 };

	Protocol::PlayerState StateAt(std::uint32_t a_sequence, float a_x)
	{
		Protocol::PlayerState state;
		state.sequence = a_sequence;
		state.worldspace = 0x3C;
		state.x = a_x;
		state.y = 20.0f;
		state.z = 30.0f;
		state.heading = 1.5f;
		state.speed = 150.0f;
		state.sentMs = 77;
		state.direction = 32;
		state.pitch = -10;
		state.flags = Protocol::kWeaponDrawn | Protocol::kFlying;
		return state;
	}

	Protocol::NpcClaims Claims(std::initializer_list<Protocol::NpcClaim> a_claims)
	{
		return Protocol::NpcClaims{ .claims = a_claims };
	}

	// Every message of type T the server sent a_peer so far, decoded, with whether it went reliably.
	template <class T, class Decode>
	std::vector<std::pair<T, bool>> SentOf(Fixture& a_fixture, PeerId a_peer, MT a_type, Decode a_decode)
	{
		std::vector<std::pair<T, bool>> out;
		for (auto& sent : a_fixture.fake->TakeSent(a_peer)) {
			if (Protocol::PeekType(sent.data) == a_type) {
				if (auto msg = a_decode(sent.data)) {
					out.emplace_back(std::move(*msg), sent.reliable);
				}
			}
		}
		return out;
	}

	std::vector<std::pair<Protocol::NpcOwners, bool>> OwnersSent(Fixture& a_fixture, PeerId a_peer)
	{
		return SentOf<Protocol::NpcOwners>(a_fixture, a_peer, MT::kNpcOwners, Protocol::DecodeNpcOwners);
	}

	// Two players in a session, everything they were sent so far forgotten.
	void TwoIn(Fixture& a_f)
	{
		REQUIRE(a_f.Join(1, Fixture::MakeHello("Ada")));
		REQUIRE(a_f.Join(2, Fixture::MakeHello("Bo")));
		REQUIRE(a_f.fake->Settle());
		(void)a_f.fake->Take(1);
		(void)a_f.fake->Take(2);
	}
}

// ---- the messages ----

TEST("npc protocol: claims, owners, states, actions and gear read back as they were written")
{
	const auto claims = Claims({ { GUARD, Why::kHave }, { WOLF, Why::kFight }, { ATRONACH_OF_1, Why::kFollower }, { GUARD, Why::kRelease } });
	CHECK(Protocol::DecodeNpcClaims(Protocol::Encode(claims)) == claims);
	CHECK(Protocol::PeekType(Protocol::Encode(claims)) == MT::kNpcClaims);

	const Protocol::NpcOwners owners{ .full = true, .owners = { { GUARD, 1 }, { WOLF, 0 }, { ATRONACH_OF_1, 1 } } };
	CHECK(Protocol::DecodeNpcOwners(Protocol::Encode(owners)) == owners);

	const Protocol::NpcStates states{ .runner = 2, .npcs = { { GUARD, 0x00013BBF, StateAt(5, 10.0f) }, { ATRONACH_OF_1, 0x000204C0, StateAt(9, -40.0f) } } };
	CHECK(Protocol::DecodeNpcStates(Protocol::Encode(states)) == states);
	// A dragon's, its flight values with it (protocol 26), and a body that died flying and still crashes.
	const Protocol::NpcGraph flight{ .turnDelta = -1234, .pitchDelta = 567, .targetSpeed = 1800 };
	const Protocol::NpcGraph crash{ .turnDelta = 12, .pitchDelta = -3, .targetSpeed = 0, .crash = true };
	const Protocol::NpcGraph lands{ .turnDelta = 5, .pitchDelta = 6, .targetSpeed = 700, .landing = true };
	const Protocol::NpcStates dragons{ .runner = 2, .npcs = { { WOLF, 0x000F77F8, StateAt(3, 20.0f), flight }, { GUARD, 0x000F77F8, StateAt(4, 20.0f), crash }, { ATRONACH_OF_1, 0x000F77F8, StateAt(5, 20.0f), lands } } };
	CHECK(Protocol::DecodeNpcStates(Protocol::Encode(dragons)) == dragons);
	// One a script hides by a value, that value 0 and the most, and nothing else of the state touched.
	const Protocol::NpcGraph shown{ .landing = true, .mark = std::uint8_t{ 0 } }, hidden{ .crash = true, .mark = Protocol::MOST_MARK };
	const Protocol::NpcStates marked{ .runner = 2, .npcs = { { GUARD, 0x0001B07C, StateAt(3, 20.0f), shown }, { WOLF, 0x0001B07C, StateAt(4, 20.0f), hidden } } };
	CHECK(Protocol::DecodeNpcStates(Protocol::Encode(marked)) == marked);
	CHECK(Protocol::Encode(marked).size() == Protocol::Encode(states).size());

	const Protocol::NpcActions actions{ .runner = 2, .actions = { { GUARD, 1234, "attackStart" }, { WOLF, 0, "FlyStartCruise" } } };
	CHECK(Protocol::DecodeNpcActions(Protocol::Encode(actions)) == actions);

	const Protocol::NpcGear gear{ .runner = 2, .key = GUARD, .worn = { { 0x00012E49, 0x4 }, { 0x00012E4B, 0x80 } }, .right = 0x00012EB7, .left = 0x00012EB6, .ammo = 0x0001397D, .unnamed = Protocol::kAmmoUnnamed, .unnamedSlots = 0x2 };
	CHECK(Protocol::DecodeNpcGear(Protocol::Encode(gear)) == gear);
	// A mage's: a spell in each hand and a shout ready (protocol 21), the voice unnamed or not.
	const Protocol::NpcGear mage{ .runner = 2, .key = GUARD, .right = 0x00012FCD, .left = 0x0002F3B8, .voice = 0x00013E07 };
	CHECK(Protocol::DecodeNpcGear(Protocol::Encode(mage)) == mage);
	const Protocol::NpcGear unnamedVoice{ .runner = 2, .key = GUARD, .right = 0x00012FCD, .unnamed = Protocol::kVoiceUnnamed };
	CHECK(Protocol::DecodeNpcGear(Protocol::Encode(unnamedVoice)) == unnamedVoice);
}

TEST("npc protocol: the longest of each message fits its limit, and one past a limit, or cut short, is refused")
{
	Protocol::NpcOwners all{ .full = true };
	for (std::uint32_t i = 0; i < Protocol::MAX_NPCS; ++i) {
		all.owners.push_back({ { 0x00100000 + i, 0 }, 1 });
	}
	const auto allBytes = Protocol::Encode(all);
	CHECK(allBytes.size() <= Protocol::MAX_NPC_OWNERS_SIZE);
	CHECK(Protocol::DecodeNpcOwners(allBytes) == all);

	Protocol::NpcStates states;
	for (std::uint32_t i = 0; i < Protocol::MAX_NPC_STATES; ++i) {
		states.npcs.push_back({ { 0x00100000 + i, 0 }, 0x00013BBF, StateAt(i + 1, 10.0f), { .turnDelta = -32767, .pitchDelta = 32767, .targetSpeed = 32767, .crash = true } });
	}
	const auto stateBytes = Protocol::Encode(states);
	CHECK(stateBytes.size() <= Protocol::MAX_NPC_STATES_SIZE);
	CHECK(stateBytes.size() <= 1200u);
	CHECK(Protocol::DecodeNpcStates(stateBytes) == states);

	Protocol::NpcActions actions;
	for (std::uint32_t i = 0; i < Protocol::MAX_NPC_ACTIONS; ++i) {
		actions.actions.push_back({ { 0x00100000 + i, 0 }, i, std::string(Protocol::MAX_EVENT_NAME, 'a') });
	}
	const auto actionBytes = Protocol::Encode(actions);
	CHECK(actionBytes.size() <= Protocol::MAX_NPC_ACTIONS_SIZE);
	CHECK(Protocol::DecodeNpcActions(actionBytes) == actions);

	// One past a count: the encoder writes no more than the limit, so the count byte is forged.
	auto tooMany = Protocol::Encode(Claims({ { GUARD, Why::kHave } }));
	tooMany[1] = static_cast<std::uint8_t>((Protocol::MAX_NPC_CLAIMS + 1) & 0xFF);
	tooMany[2] = static_cast<std::uint8_t>((Protocol::MAX_NPC_CLAIMS + 1) >> 8);
	CHECK(!Protocol::DecodeNpcClaims(tooMany));

	for (auto bytes : { Protocol::Encode(Claims({ { GUARD, Why::kHave } })), allBytes, stateBytes, actionBytes,
			 Protocol::Encode(Protocol::NpcGear{ .key = GUARD, .worn = { { 1, 4 }, { 2, 8 } } }) }) {
		bytes.pop_back();
		const auto type = Protocol::PeekType(bytes);
		REQUIRE(type);
		switch (*type) {
		case MT::kNpcClaims:
			CHECK(!Protocol::DecodeNpcClaims(bytes));
			break;
		case MT::kNpcOwners:
			CHECK(!Protocol::DecodeNpcOwners(bytes));
			break;
		case MT::kNpcStates:
			CHECK(!Protocol::DecodeNpcStates(bytes));
			break;
		case MT::kNpcActions:
			CHECK(!Protocol::DecodeNpcActions(bytes));
			break;
		default:
			CHECK(!Protocol::DecodeNpcGear(bytes));
			break;
		}
	}
}

TEST("npc protocol: a claim of no NPC or of an unknown reason, a state of no NPC or nowhere, and an empty event are refused")
{
	CHECK(!Protocol::DecodeNpcClaims(Protocol::Encode(Claims({ { { 0, 0 }, Why::kHave } }))));
	auto unknownWhy = Protocol::Encode(Claims({ { GUARD, Why::kHave } }));
	unknownWhy.back() = Protocol::CLAIM_WHY_COUNT;
	CHECK(!Protocol::DecodeNpcClaims(unknownWhy));

	CHECK(!Protocol::DecodeNpcStates(Protocol::Encode(Protocol::NpcStates{ .npcs = { { { 0, 0 }, 0, StateAt(1, 1.0f) } } })));
	auto nowhere = StateAt(1, 1.0f);
	nowhere.x = std::numeric_limits<float>::quiet_NaN();
	CHECK(!Protocol::DecodeNpcStates(Protocol::Encode(Protocol::NpcStates{ .npcs = { { GUARD, 0, nowhere } } })));

	CHECK(!Protocol::DecodeNpcActions(Protocol::Encode(Protocol::NpcActions{ .actions = { { GUARD, 1, "" } } })));
	CHECK(!Protocol::DecodeNpcActions(Protocol::Encode(Protocol::NpcActions{ .actions = { { { 0, 0 }, 1, "attackStart" } } })));
	// Gear of no NPC reads (the translation leaves that for an NPC the other game lacks); its reader skips it.
	CHECK(Protocol::DecodeNpcGear(Protocol::Encode(Protocol::NpcGear{ .key = {} })));
	// An unnamed bit this version does not know is refused.
	auto unknownBit = Protocol::Encode(Protocol::NpcGear{ .key = GUARD });
	unknownBit[unknownBit.size() - 5] = 0x10;
	CHECK(!Protocol::DecodeNpcGear(unknownBit));
	unknownBit[unknownBit.size() - 5] = Protocol::kAllUnnamed;
	CHECK(Protocol::DecodeNpcGear(unknownBit));
	unknownBit[unknownBit.size() - 5] = Protocol::kAllLooksUnnamed;  // the voice's bit too (protocol 21)
	CHECK(Protocol::DecodeNpcGear(unknownBit));
}

TEST("npc protocol: every NPC message carries forms")
{
	for (const auto type : { MT::kNpcClaims, MT::kNpcOwners, MT::kNpcStates, MT::kNpcActions, MT::kNpcGear }) {
		CHECK(FormTranslate::CarriesForms(type));
	}
}

// ---- each game's edge ----

namespace
{
	using Names = std::vector<std::string>;

	// The host's and a guest's load orders: B.esp is 03 in the host's game and 01 in the guest's; Extra.esp is the
	// host's alone.
	struct Edges
	{
		Names           host = Protocol::ComparedLoadOrder({ "Skyrim.esm", "Update.esm", "A.esp", "B.esp", "Extra.esp" }, {});
		Names           guest = Protocol::ComparedLoadOrder({ "Skyrim.esm", "B.esp", "Update.esm", "A.esp" }, {});
		Names           session;
		FormIds::Mapper hostEdge;
		FormIds::Mapper guestEdge;

		Edges()
		{
			FormIds::Extend(session, host);
			FormIds::Extend(session, guest);
			hostEdge = FormIds::Mapper(host, session);
			guestEdge = FormIds::Mapper(guest, session);
		}

		// What the guest reads of a_packet the host sent (the server passes it on as it is).
		std::vector<std::uint8_t> HostToGuest(const std::vector<std::uint8_t>& a_packet, FormTranslate::Result* a_in = nullptr) const
		{
			auto out = FormTranslate::Translate(hostEdge, FormTranslate::Way::kToSession, a_packet);
			const auto wire = out.kind == FormTranslate::Result::Kind::kChanged ? out.packet : a_packet;
			auto       in = FormTranslate::Translate(guestEdge, FormTranslate::Way::kToLocal, wire);
			auto       read = in.kind == FormTranslate::Result::Kind::kChanged ? in.packet : wire;
			if (a_in) {
				*a_in = std::move(in);
			}
			return read;
		}
	};
}

TEST("npc form translate: an NPC of a plugin both games have is named as each game's own, and one only the sender has is left out")
{
	const Edges e;
	const Protocol::NpcKey ofB{ 0x03000ABC, 0 };      // B.esp's reference in the host's numbering
	const Protocol::NpcKey ofExtra{ 0x04000ABC, 0 };  // Extra.esp's: the guest lacks it
	const Protocol::NpcKey ofSkyrim{ 0x00013BBF, 0 };
	const Protocol::NpcKey spawn{ 0xFF000801, 1 };    // the host's game's own runtime reference: never translated

	const auto claims = Protocol::DecodeNpcClaims(e.HostToGuest(Protocol::Encode(Claims({ { ofB, Why::kHave }, { ofExtra, Why::kHave }, { ofSkyrim, Why::kFight }, { spawn, Why::kFollower } }))));
	REQUIRE(claims);
	REQUIRE(claims->claims.size() == 3u);
	CHECK((claims->claims[0].key == Protocol::NpcKey{ 0x01000ABC, 0 }));
	CHECK(claims->claims[1].key == ofSkyrim);
	CHECK(claims->claims[1].why == Why::kFight);
	CHECK(claims->claims[2].key == spawn);

	const auto owners = Protocol::DecodeNpcOwners(e.HostToGuest(Protocol::Encode(Protocol::NpcOwners{ .full = true, .owners = { { ofExtra, 1 }, { ofB, 1 } } })));
	REQUIRE(owners);
	CHECK(owners->full);
	REQUIRE(owners->owners.size() == 1u);
	CHECK(owners->owners[0].key.id == 0x01000ABCu);

	// A state: its NPC, its place and its base as the guest's; one somewhere the guest lacks is left out (no copy can
	// stand there), and a base the guest lacks reads 0.
	auto inB = StateAt(3, 5.0f);
	inB.worldspace = 0x03000D74;
	auto inExtra = StateAt(4, 5.0f);
	inExtra.worldspace = 0x04000D74;
	FormTranslate::Result in;
	const auto states = Protocol::DecodeNpcStates(e.HostToGuest(
		Protocol::Encode(Protocol::NpcStates{ .npcs = { { ofB, 0x03000900, inB }, { ofSkyrim, 0x04000900, inB }, { ofSkyrim, 0x00013BBF, inExtra } } }), &in));
	REQUIRE(states);
	REQUIRE(states->npcs.size() == 2u);
	CHECK(states->npcs[0].key.id == 0x01000ABCu);
	CHECK(states->npcs[0].base == 0x01000900u);
	CHECK(states->npcs[0].state.worldspace == 0x01000D74u);
	CHECK(states->npcs[1].key == ofSkyrim);
	CHECK(states->npcs[1].base == 0u);

	const auto actions = Protocol::DecodeNpcActions(e.HostToGuest(Protocol::Encode(Protocol::NpcActions{ .actions = { { ofExtra, 5, "attackStart" }, { ofB, 6, "blockStart" } } })));
	REQUIRE(actions);
	REQUIRE(actions->actions.size() == 1u);
	CHECK(actions->actions[0].key.id == 0x01000ABCu);
	CHECK(actions->actions[0].event == "blockStart");

	// Gear: worn items and held objects the guest lacks go, said as unnamed (their body slots, the hand), never as
	// nothing worn or an empty hand; gear of an NPC it lacks names none.
	const auto gear = Protocol::DecodeNpcGear(e.HostToGuest(Protocol::Encode(
		Protocol::NpcGear{ .key = ofB, .worn = { { 0x00012E49, 0x4 }, { 0x04000901, 0x1 | 0x2 } }, .right = 0x04000902, .left = 0x03000903, .ammo = 0 })));
	REQUIRE(gear);
	CHECK(gear->key.id == 0x01000ABCu);
	CHECK(gear->worn == std::vector<Protocol::WornItem>({ { 0x00012E49, 0x4 } }));
	CHECK(gear->unnamedSlots == 0x3u);
	CHECK(gear->right == 0u);
	CHECK(gear->left == 0x01000903u);
	CHECK(gear->unnamed == Protocol::kRightUnnamed);  // the left's is known, and no ammunition is none, not unnamed
	CHECK(gear->voice == 0u);
	// The voice the same way (protocol 21): a shout or power of B.esp is renumbered; one of Extra.esp, which the guest
	// lacks, is 0 said as unnamed (the copy keeps its own ready), never as none.
	const auto voiced = Protocol::DecodeNpcGear(e.HostToGuest(Protocol::Encode(Protocol::NpcGear{ .key = ofB, .voice = 0x03000904 })));
	REQUIRE(voiced);
	CHECK(voiced->voice == 0x01000904u);
	CHECK(voiced->unnamed == 0u);
	const auto unvoiced = Protocol::DecodeNpcGear(e.HostToGuest(Protocol::Encode(Protocol::NpcGear{ .key = ofB, .voice = 0x04000905 })));
	REQUIRE(unvoiced);
	CHECK(unvoiced->voice == 0u);
	CHECK(unvoiced->unnamed == Protocol::kVoiceUnnamed);
	const auto lacked = Protocol::DecodeNpcGear(e.HostToGuest(Protocol::Encode(Protocol::NpcGear{ .key = ofExtra, .worn = { { 0x00012E49, 0x4 } } })));
	REQUIRE(lacked);
	CHECK(lacked->key.id == 0u);
}

// ---- who runs each (the server's book) ----

TEST("npc book: the first to ask runs it; another asking is refused; its runner asking again keeps it")
{
	NpcBook::Book book;
	const auto    t = Steady::now();
	CHECK(book.Claim(1, { GUARD, Why::kHave }, t) == NpcBook::Outcome::kGranted);
	CHECK(book.Owner(GUARD) == 1u);
	CHECK(book.Runs(1, GUARD));
	CHECK(!book.Runs(2, GUARD));
	CHECK(!book.Runs(0, WOLF));
	CHECK(book.Claim(2, { GUARD, Why::kHave }, t + 1min) == NpcBook::Outcome::kRefused);
	CHECK(book.Claim(1, { GUARD, Why::kHave }, t + 1min) == NpcBook::Outcome::kKept);
	CHECK(book.Owner(GUARD) == 1u);
}

TEST("npc book: a fight takes an NPC over, but not within the cooldown, nor from a runner who fought it lately")
{
	NpcBook::Book book;
	const auto    t = Steady::now();
	REQUIRE(book.Claim(1, { GUARD, Why::kHave }, t) == NpcBook::Outcome::kGranted);
	// It just came to player 1: player 2's fight waits.
	CHECK(book.Claim(2, { GUARD, Why::kFight }, t + 1s) == NpcBook::Outcome::kRefused);
	CHECK(book.Claim(2, { GUARD, Why::kFight }, t + NpcBook::TAKEOVER_COOLDOWN) == NpcBook::Outcome::kGranted);
	CHECK(book.Owner(GUARD) == 2u);
	// Player 2 fights it; player 1 fights it too: it stays with player 2 while player 2 keeps fighting.
	const auto later = t + NpcBook::TAKEOVER_COOLDOWN * 2;
	CHECK(book.Claim(2, { GUARD, Why::kFight }, later) == NpcBook::Outcome::kKept);
	CHECK(book.Claim(1, { GUARD, Why::kFight }, later + 2s) == NpcBook::Outcome::kRefused);
	// Player 2 stopped fighting it: player 1's next blow takes it.
	CHECK(book.Claim(1, { GUARD, Why::kFight }, later + NpcBook::TAKEOVER_COOLDOWN) == NpcBook::Outcome::kGranted);
	CHECK(book.Owner(GUARD) == 1u);
	// A plain ask never takes one over.
	CHECK(book.Claim(2, { GUARD, Why::kHave }, later + 1h) == NpcBook::Outcome::kRefused);
}

TEST("npc book: a follower goes to its player's game, and stays with the first player it follows")
{
	NpcBook::Book book;
	const auto    t = Steady::now();
	REQUIRE(book.Claim(1, { GUARD, Why::kHave }, t) == NpcBook::Outcome::kGranted);
	CHECK(book.Claim(2, { GUARD, Why::kFollower }, t + 10s) == NpcBook::Outcome::kGranted);
	CHECK(book.Owner(GUARD) == 2u);
	// It follows player 2 (player 2's game says so every FOLLOWER_EVERY): player 1's follower claim and fights don't take it.
	CHECK(book.Claim(2, { GUARD, Why::kFollower }, t + 25s) == NpcBook::Outcome::kKept);
	CHECK(book.Claim(2, { GUARD, Why::kFollower }, t + 40s) == NpcBook::Outcome::kKept);
	CHECK(book.Claim(2, { GUARD, Why::kFollower }, t + 55s) == NpcBook::Outcome::kKept);
	CHECK(book.Claim(1, { GUARD, Why::kFollower }, t + 1min) == NpcBook::Outcome::kRefused);
	CHECK(book.Claim(1, { GUARD, Why::kFight }, t + 1min) == NpcBook::Outcome::kRefused);
	CHECK(book.Owner(GUARD) == 2u);
}

// A runner says its NPC follows its player every FOLLOWER_EVERY; the book holds it as a follower a little over two of them.
static_assert(NpcBook::FOLLOWS_LAPSE > 2 * NpcRules::FOLLOWER_EVERY);

TEST("npc book: a follower its runner hired after it had it is held as one: a friend's stray blow or talk does not take it")
{
	NpcBook::Book book;
	const auto    t = Steady::now();
	// Player 1's game got Lydia because its player was nearest (a plain ask), then its player hired her.
	REQUIRE(book.Claim(1, { GUARD, Why::kHave }, t) == NpcBook::Outcome::kGranted);
	CHECK(book.Claim(1, { GUARD, Why::kFollower }, t + 1min) == NpcBook::Outcome::kKept);
	// Player 2 hits her by accident in a fight, or talks to her: refused.
	CHECK(book.Claim(2, { GUARD, Why::kFight }, t + 1min + 1s) == NpcBook::Outcome::kRefused);
	// Her runner says so again every FOLLOWER_EVERY: still refused long after.
	CHECK(book.Claim(1, { GUARD, Why::kFollower }, t + 1min + NpcRules::FOLLOWER_EVERY) == NpcBook::Outcome::kKept);
	CHECK(book.Claim(1, { GUARD, Why::kFollower }, t + 1min + 2 * NpcRules::FOLLOWER_EVERY) == NpcBook::Outcome::kKept);
	CHECK(book.Claim(2, { GUARD, Why::kFight }, t + 1min + 2 * NpcRules::FOLLOWER_EVERY + 1s) == NpcBook::Outcome::kRefused);
	CHECK(book.Owner(GUARD) == 1u);
}

TEST("npc book: a follower dismissed by its runner's player is no longer held: a friend who hired her has her")
{
	const auto t = Steady::now();
	{
		// Player 1's game got her as a follower; its player dismissed her and its game says so (kHave).
		NpcBook::Book book;
		REQUIRE(book.Claim(1, { GUARD, Why::kFollower }, t) == NpcBook::Outcome::kGranted);
		CHECK(book.Claim(2, { GUARD, Why::kFollower }, t + 10s) == NpcBook::Outcome::kRefused);
		CHECK(book.Claim(1, { GUARD, Why::kHave }, t + 11s) == NpcBook::Outcome::kKept);
		// Player 2 hired her in their own game: theirs at the next ask.
		CHECK(book.Claim(2, { GUARD, Why::kFollower }, t + 12s) == NpcBook::Outcome::kGranted);
		CHECK(book.Owner(GUARD) == 2u);
	}
	{
		// Its runner never says either (its game lost track of her): she is held no longer than FOLLOWS_LAPSE.
		NpcBook::Book book;
		REQUIRE(book.Claim(1, { GUARD, Why::kFollower }, t) == NpcBook::Outcome::kGranted);
		CHECK(book.Claim(2, { GUARD, Why::kFight }, t + NpcBook::FOLLOWS_LAPSE - 1s) == NpcBook::Outcome::kRefused);
		CHECK(book.Claim(2, { GUARD, Why::kFight }, t + NpcBook::FOLLOWS_LAPSE) == NpcBook::Outcome::kGranted);
		CHECK(book.Owner(GUARD) == 2u);
	}
	{
		// A fight claim of its runner's says nothing of following: she stays held.
		NpcBook::Book book;
		REQUIRE(book.Claim(1, { GUARD, Why::kFollower }, t) == NpcBook::Outcome::kGranted);
		CHECK(book.Claim(1, { GUARD, Why::kFight }, t + 10s) == NpcBook::Outcome::kKept);
		CHECK(book.Claim(2, { GUARD, Why::kFollower }, t + 20s) == NpcBook::Outcome::kRefused);
	}
}

TEST("npc book: a spawn is only ever its spawner's")
{
	NpcBook::Book book;
	const auto    t = Steady::now();
	CHECK(book.Claim(2, { ATRONACH_OF_1, Why::kHave }, t) == NpcBook::Outcome::kRefused);
	CHECK(book.Owner(ATRONACH_OF_1) == 0u);
	CHECK(book.Claim(1, { ATRONACH_OF_1, Why::kFollower }, t) == NpcBook::Outcome::kGranted);
	CHECK(book.Claim(2, { ATRONACH_OF_1, Why::kFight }, t + 1h) == NpcBook::Outcome::kRefused);
	CHECK(book.Owner(ATRONACH_OF_1) == 1u);
}

TEST("npc book: only its runner lets an NPC go; a player who leaves lets go of all theirs")
{
	NpcBook::Book book;
	const auto    t = Steady::now();
	REQUIRE(book.Claim(1, { GUARD, Why::kHave }, t) == NpcBook::Outcome::kGranted);
	REQUIRE(book.Claim(1, { ATRONACH_OF_1, Why::kHave }, t) == NpcBook::Outcome::kGranted);
	REQUIRE(book.Claim(2, { WOLF, Why::kHave }, t) == NpcBook::Outcome::kGranted);
	CHECK(book.Claim(2, { GUARD, Why::kRelease }, t) == NpcBook::Outcome::kIgnored);
	CHECK(book.Claim(2, { WOLF, Why::kRelease }, t) == NpcBook::Outcome::kReleased);
	CHECK(book.Owner(WOLF) == 0u);
	CHECK(book.Claim(1, { WOLF, Why::kHave }, t) == NpcBook::Outcome::kGranted);

	auto left = book.Leave(1);
	std::ranges::sort(left);
	CHECK((left == std::vector<Protocol::NpcKey>{ GUARD, WOLF, ATRONACH_OF_1 }));
	CHECK(book.Size() == 0u);
	CHECK(book.All().empty());
}

TEST("npc book: no more than MAX_NPCS are run at once")
{
	NpcBook::Book book;
	const auto    t = Steady::now();
	for (std::uint32_t i = 0; i < Protocol::MAX_NPCS; ++i) {
		REQUIRE(book.Claim(1, { { 0x00100000 + i, 0 }, Why::kHave }, t) == NpcBook::Outcome::kGranted);
	}
	CHECK(book.Claim(2, { GUARD, Why::kHave }, t) == NpcBook::Outcome::kIgnored);
	CHECK(book.Size() == Protocol::MAX_NPCS);
	CHECK(book.All().size() == Protocol::MAX_NPCS);
}

TEST("npc book: neither of a paired animation changes hands in it, and it does again after")
{
	NpcBook::Book book;
	const auto    t = Steady::now();
	REQUIRE(book.Claim(1, { GUARD, Why::kHave }, t) == NpcBook::Outcome::kGranted);
	const auto move = t + 10s;  // long past the cooldown, nobody fought it: a fight would take it
	book.Paired(GUARD, move);
	CHECK(book.Claim(2, { GUARD, Why::kFight }, move + 1s) == NpcBook::Outcome::kRefused);
	CHECK(book.Claim(2, { GUARD, Why::kFollower }, move + 2s) == NpcBook::Outcome::kRefused);
	CHECK(book.Owner(GUARD) == 1u);
	// Its runner may still let go of it (it left), and one nobody runs is anyone's.
	CHECK(book.Claim(1, { GUARD, Why::kRelease }, move + 3s) == NpcBook::Outcome::kReleased);
	CHECK(book.Claim(2, { GUARD, Why::kFight }, move + 3s) == NpcBook::Outcome::kGranted);
	// It outlived a pair (a vampire's feeding): a fight takes it once that is over, however often pairs of it are said.
	for (auto at = move + 20s; at < move + 20s + NpcBook::PAIR_KEEPS; at += 1s) {
		book.Paired(GUARD, at);
	}
	CHECK(book.Claim(1, { GUARD, Why::kFight }, move + 20s + NpcBook::PAIR_KEEPS - 1ms) == NpcBook::Outcome::kRefused);
	CHECK(book.Claim(1, { GUARD, Why::kFight }, move + 20s + NpcBook::PAIR_KEEPS) == NpcBook::Outcome::kGranted);
}

TEST("npc rules: our player's kill move on a friend's NPC does not take it over in the move, nor is its graph reset in it")
{
	using namespace NpcRules;
	const auto t = Steady::now();
	// The blow that began the move is a fight with it.
	Facts theirs{ .owner = Owner::kOther, .ours = 90.0f, .nearestFriend = 100.0f, .fighting = true };
	CHECK(Decide(theirs, t) == Ask::kFight);
	theirs.inPair = true;
	CHECK(Decide(theirs, t) == Ask::kNone);
	// One of ours in a pair is not let go of either, however much nearer a friend is.
	Facts ours{ .owner = Owner::kUs, .nearestFriend = 100.0f };
	CHECK(Decide(ours, t) == Ask::kRelease);
	ours.inPair = true;
	CHECK(Decide(ours, t) == Ask::kNone);
	// Handed over all the same (the claim was on its way): its graph is left alone until the move is over, or it is dead of it.
	CHECK(ResetWaitsForPair(true, true, false));
	CHECK(ResetWaitsForPair(true, false, true));
	CHECK(!ResetWaitsForPair(true, false, false));
	CHECK(!ResetWaitsForPair(false, true, true));
}

// ---- what each game decides ----

TEST("npc rules: nobody runs it: the nearest player's game asks first, any game after a wait, a fight or a follower at once")
{
	using namespace NpcRules;
	const auto t = Steady::now();
	Facts      nearer{ .owner = Owner::kNobody, .unownedSince = t, .ours = 300.0f, .nearestFriend = 2000.0f };
	CHECK(Decide(nearer, t) == Ask::kHave);
	Facts farther{ .owner = Owner::kNobody, .unownedSince = t, .ours = 3000.0f, .nearestFriend = 300.0f };
	CHECK(Decide(farther, t) == Ask::kNone);
	CHECK(Decide(farther, t + CLAIM_ANYWAY_AFTER) == Ask::kHave);
	// Within the margin counts as nearest: two players side by side both ask, and the server takes the first.
	Facts close{ .owner = Owner::kNobody, .unownedSince = t, .ours = 400.0f + CLAIM_MARGIN, .nearestFriend = 400.0f };
	CHECK(Decide(close, t) == Ask::kHave);
	// No friend in its space: ours to ask for.
	Facts alone{ .owner = Owner::kNobody, .unownedSince = t, .ours = 5000.0f };
	CHECK(Decide(alone, t) == Ask::kHave);
	auto fighting = farther;
	fighting.fighting = true;
	CHECK(Decide(fighting, t) == Ask::kFight);
	auto following = farther;
	following.followsUs = true;
	CHECK(Decide(following, t) == Ask::kFollower);
	// Not again within CLAIM_EVERY.
	nearer.lastClaim = t;
	CHECK(Decide(nearer, t + CLAIM_EVERY / 2) == Ask::kNone);
	CHECK(Decide(nearer, t + CLAIM_EVERY) == Ask::kHave);
}

TEST("npc rules: another game runs it: a fight asks every two seconds, a follower every fifteen, else nothing")
{
	using namespace NpcRules;
	const auto t = Steady::now();
	Facts      other{ .owner = Owner::kOther, .ours = 100.0f, .nearestFriend = 5000.0f };
	CHECK(Decide(other, t) == Ask::kNone);  // nearer than its runner's player, but it stays where it is
	other.fighting = true;
	CHECK(Decide(other, t) == Ask::kFight);
	other.lastClaim = t;
	CHECK(Decide(other, t + 1s) == Ask::kNone);
	CHECK(Decide(other, t + FIGHT_EVERY) == Ask::kFight);
	Facts follower{ .owner = Owner::kOther, .ours = 100.0f, .followsUs = true, .lastClaim = t };
	CHECK(Decide(follower, t + 10s) == Ask::kNone);
	CHECK(Decide(follower, t + FOLLOWER_EVERY) == Ask::kFollower);
}

TEST("npc rules: the runner lets go of an NPC its player left behind for a friend near it, but never a follower or one it fights")
{
	using namespace NpcRules;
	const auto t = Steady::now();
	Facts      near{ .owner = Owner::kUs, .ours = 500.0f, .nearestFriend = 100.0f };
	CHECK(Decide(near, t) == Ask::kNone);
	Facts behind{ .owner = Owner::kUs, .ours = HANDOFF_FAR + 1.0f, .nearestFriend = 200.0f };
	CHECK(Decide(behind, t) == Ask::kRelease);
	// A dragon's body still falling is kept by the game that sends its crash, then let go.
	Facts crashing = behind;
	crashing.crashing = true;
	CHECK(Decide(crashing, t) == Ask::kNone);
	Facts crashingRidden = crashing;
	crashingRidden.riddenThere = true;
	CHECK(Decide(crashingRidden, t) == Ask::kNone);
	// Far, but the friend is no nearer by the margin: it stays.
	Facts both{ .owner = Owner::kUs, .ours = HANDOFF_FAR + 1.0f, .nearestFriend = HANDOFF_FAR };
	CHECK(Decide(both, t) == Ask::kNone);
	// Through a door our player didn't take, a friend there: theirs. Nobody there: it stays.
	Facts elsewhere{ .owner = Owner::kUs, .nearestFriend = 300.0f };
	CHECK(Decide(elsewhere, t) == Ask::kRelease);
	Facts lonely{ .owner = Owner::kUs };
	CHECK(Decide(lonely, t) == Ask::kNone);
	auto follower = behind;
	follower.followsUs = true;
	follower.saidFollows = t;  // the book has heard it follows us (the next test)
	CHECK(Decide(follower, t) == Ask::kNone);
	auto fought = behind;
	fought.fighting = true;
	CHECK(Decide(fought, t) == Ask::kFight);  // its runner's own fight keeps it where it is
	CHECK(WhyOf(Ask::kRelease) == Why::kRelease);
	CHECK(WhyOf(Ask::kHave) == Why::kHave);
	CHECK(WhyOf(Ask::kFight) == Why::kFight);
	CHECK(WhyOf(Ask::kFollower) == Why::kFollower);
}

TEST("npc rules: the runner says its NPC follows its player as it starts and every fifteen seconds, and says when it stopped")
{
	using namespace NpcRules;
	const auto t = Steady::now();
	// Hired after we got it with a plain ask: said at once, however we got it.
	Facts hired{ .owner = Owner::kUs, .ours = 200.0f, .nearestFriend = 300.0f, .followsUs = true, .lastClaim = t - 1s };
	CHECK(Decide(hired, t) == Ask::kFollower);
	// Said: not again within FOLLOWER_EVERY, again after it.
	hired.saidFollows = t;
	hired.lastClaim = t;
	CHECK(Decide(hired, t + FOLLOWER_EVERY - 1s) == Ask::kNone);
	CHECK(Decide(hired, t + FOLLOWER_EVERY) == Ask::kFollower);
	// Our player hits it by accident: the fight is said between the follower's turns, the follower's turn first.
	auto hit = hired;
	hit.fighting = true;
	CHECK(Decide(hit, t + 3s) == Ask::kFight);
	CHECK(Decide(hit, t + FOLLOWER_EVERY) == Ask::kFollower);
	// Dismissed: said once (kHave), then nothing (the caller forgets saidFollows after a kHave).
	auto dismissed = hired;
	dismissed.followsUs = false;
	CHECK(Decide(dismissed, t + 2s) == Ask::kHave);
	dismissed.saidFollows.reset();
	dismissed.lastClaim = t + 2s;
	CHECK(Decide(dismissed, t + 3s) == Ask::kNone);
	// One that never followed us is never said to: nothing changes for it.
	Facts plain{ .owner = Owner::kUs, .ours = 200.0f, .nearestFriend = 300.0f };
	CHECK(Decide(plain, t) == Ask::kNone);
}

TEST("npc rules: an NPC let go of for a friend whose game lacks it is not asked for again, so it never trades back and forth")
{
	using namespace NpcRules;
	const auto t = Steady::now();
	// The host runs a bandit its player left 6500 u behind; the VM's player stands 300 u from it, but the VM's game does
	// not list it (disabled in its save, or not among its loaded actors). The host lets go of it ...
	const Facts run{ .owner = Owner::kUs, .ours = 6500.0f, .nearestFriend = 300.0f };
	CHECK(Decide(run, t) == Ask::kRelease);
	// ... and nobody runs it two seconds on: the host's game does not ask for it again, now or later.
	const Facts after{ .owner = Owner::kNobody, .unownedSince = t - 2s, .ours = 6500.0f, .nearestFriend = 300.0f, .lastClaim = t - 1s };
	CHECK(Decide(after, t) == Ask::kNone);
	CHECK(Decide(after, t + 1min) == Ask::kNone);
	// The same through a door: our player in another space, a friend in its own.
	const Facts elsewhere{ .owner = Owner::kNobody, .unownedSince = t - 2s, .nearestFriend = 300.0f };
	CHECK(Decide(elsewhere, t) == Ask::kNone);
	// Once our player comes back near (or the friend walks off), it is ours to ask for again.
	auto back = after;
	back.ours = 400.0f;
	CHECK(Decide(back, t) == Ask::kHave);
	auto gone = after;
	gone.nearestFriend.reset();
	CHECK(Decide(gone, t) == Ask::kHave);
	// A fight still takes it at once.
	auto fought = after;
	fought.fighting = true;
	CHECK(Decide(fought, t) == Ask::kFight);
	// Far, but no friend nearer by the margin: the wait still lets any game that has it ask.
	const Facts farBoth{ .owner = Owner::kNobody, .unownedSince = t - 2s, .ours = 6500.0f, .nearestFriend = 5800.0f };
	CHECK(Decide(farBoth, t) == Ask::kHave);
}

TEST("npc rules: while a menu has our world stand still, the NPCs near a friend are let go of after five seconds, and none is asked for")
{
	using namespace NpcRules;
	const auto t = Steady::time_point{} + 1h;
	Facts      run;
	run.owner = Owner::kUs;
	run.ours = 200.0f;
	run.nearestFriend = 900.0f;
	run.stopped = 4900ms;
	CHECK(Decide(run, t) == Ask::kNone);
	run.stopped = STOPPED_AFTER;
	CHECK(Decide(run, t) == Ask::kRelease);
	run.lastClaim = t;
	CHECK(Decide(run, t + CLAIM_EVERY / 2) == Ask::kNone);
	run.lastClaim.reset();
	auto going = run;
	going.stopped.reset();
	CHECK(Decide(going, t) == Ask::kNone);  // our world runs: it stays
	auto lonely = run;
	lonely.nearestFriend.reset();
	CHECK(Decide(lonely, t) == Ask::kNone);  // nobody there to run it (or their world stands still too)
	lonely.nearestFriend = STOPPED_FRIEND_WITHIN + 1.0f;
	CHECK(Decide(lonely, t) == Ask::kNone);
	auto held = run;
	held.held = true;
	CHECK(Decide(held, t) == Ask::kNone);  // the merchant whose goods the menu shows
	auto follower = run;
	follower.followsUs = true;
	follower.saidFollows = t;
	CHECK(Decide(follower, t) == Ask::kNone);
	auto spawn = run;
	spawn.spawn = true;
	CHECK(Decide(spawn, t) == Ask::kNone);  // no other game has it: two of it else

	// Let go of, it is the friend's to ask for, not ours again; and when we go on, no sooner than the usual rules say.
	auto left = run;
	left.owner = Owner::kNobody;
	left.unownedSince = t;
	CHECK(Decide(left, t + 1min) == Ask::kNone);
	left.stopped.reset();
	CHECK(Decide(left, t + 1min) == Ask::kHave);
	auto theirs = run;
	theirs.owner = Owner::kOther;
	theirs.stopped.reset();
	CHECK(Decide(theirs, t) == Ask::kNone);  // the friend's now: not traded back
	auto paired = run;
	paired.inPair = true;
	CHECK(Decide(paired, t) == Ask::kNone);  // the menu came up in a kill move: it goes over after the move
	auto dead = left;
	dead.stopped = 10s;
	dead.fighting = dead.held = true;
	CHECK(Decide(dead, t) == Ask::kFight);  // its death is ours to say
}

TEST("npc rules: a menu gives away no witness of our player's crime and no one in a scene of ours, and seeks none of a friend's")
{
	using namespace NpcRules;
	const auto t = Steady::time_point{} + 1h;
	Facts      witness{ .owner = Owner::kUs, .ours = 200.0f, .nearestFriend = 300.0f, .sought = true };
	witness.stopped = 1min;
	CHECK(Decide(witness, t) == Ask::kCrime);  // and it is still said, so a friend's crime does not take it
	witness.lastClaim = t;
	CHECK(Decide(witness, t + 1s) == Ask::kNone);
	auto theirs = witness;
	theirs.owner = Owner::kOther;
	CHECK(Decide(theirs, t + FIGHT_EVERY) == Ask::kNone);  // nothing it would do here happens while our world stands still
	theirs.stopped.reset();
	CHECK(Decide(theirs, t + FIGHT_EVERY) == Ask::kCrime);

	Facts guard{ .owner = Owner::kUs, .ours = 200.0f, .nearestFriend = 300.0f, .staged = true };
	guard.stopped = 1min;
	guard.held = true;  // in a scene here (NpcSync)
	CHECK(Decide(guard, t) == Ask::kScene);
	guard.staged = false;  // anyone else in one
	CHECK(Decide(guard, t) == Ask::kNone);
	guard.held = false;
	CHECK(Decide(guard, t) == Ask::kRelease);

	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto sync = SourceTree::Read(*root / "src" / "game" / "NpcSyncOurs.cpp");
	CHECK(sync.contains("(a_stopped && facts.owner == NpcRules::Owner::kUs && actor->GetCurrentScene() != nullptr)"));
}

TEST("protocol: being in a menu and in the opening are two things a status says, beside each other")
{
	using namespace Protocol;
	constexpr std::array flags{ kStatusTravelling, kStatusInside, kStatusOpening, kStatusInMenu };
	unsigned             all = 0;
	for (const auto flag : flags) {
		CHECK((all & flag) == 0);
		all |= flag;
	}
	CHECK(all == kStatusAllFlags);
	const PlayerStatus both{ .flags = static_cast<std::uint8_t>(kStatusOpening | kStatusInMenu), .level = 3 };
	const auto         read = DecodePlayerStatus(Encode(both));
	REQUIRE(read);
	CHECK(*read == both);
}

TEST("npc rules: a fight is not lost to a menu: ours is kept but no longer said, and a friend who fights it too has it")
{
	using namespace NpcRules;
	const auto t = Steady::time_point{} + 1h;
	Facts      fought;
	fought.owner = Owner::kUs;
	fought.ours = 200.0f;
	fought.nearestFriend = 300.0f;
	fought.fighting = true;
	CHECK(Decide(fought, t) == Ask::kFight);
	fought.stopped = 100ms;
	CHECK(Decide(fought, t) == Ask::kNone);
	fought.stopped = 1min;
	CHECK(Decide(fought, t) == Ask::kNone);  // never let go of
	auto alone = fought;
	alone.nearestFriend.reset();
	CHECK(Decide(alone, t) == Ask::kFight);
	auto talked = fought;
	talked.held = true;
	CHECK(Decide(talked, t) == Ask::kFight);  // a talk's menu: it stays with who talks

	// The server's side: our last word of it is as old as the menu, so the friend's blow takes it over.
	NpcBook::Book book;
	CHECK(book.Claim(1, { WOLF, Why::kFight }, t) == NpcBook::Outcome::kGranted);
	CHECK(book.Claim(1, { WOLF, Why::kFight }, t + 10s) == NpcBook::Outcome::kKept);
	CHECK(book.Claim(2, { WOLF, Why::kFight }, t + 14s) == NpcBook::Outcome::kRefused);
	CHECK(book.Claim(2, { WOLF, Why::kFight }, t + 10s + NpcBook::TAKEOVER_COOLDOWN) == NpcBook::Outcome::kGranted);
	auto back = fought;
	back.owner = Owner::kOther;
	CHECK(Decide(back, t) == Ask::kNone);  // it still targets our player here, whose world stands still
	back.stopped.reset();
	CHECK(Decide(back, t) == Ask::kFight);  // our player is back in the fight
}

TEST("npc rules: a fight is not over because our player read their bag for a minute in the middle of it")
{
	using namespace NpcRules;
	const auto t = Steady::time_point{} + 1h;
	CHECK(FoughtLately(t, t + FIGHT_HOLD - 1s, std::nullopt));
	CHECK(!FoughtLately(t, t + FIGHT_HOLD, std::nullopt));
	CHECK(FoughtLately(t, t + 1min, 1min - 3s));   // the last blow three seconds before the menu
	CHECK(!FoughtLately(t, t + 1min, 1min - 11s));  // over before it

	// And the menu shut: the first look after it has the whole menu between the last blow and now.
	StoppedClock clock;
	const auto   opened = t + 3s;
	clock.See(false, opened - 1s);
	CHECK(clock.Over() == Steady::duration{ 0 });
	clock.See(true, opened);
	clock.See(true, opened + 30s);
	CHECK(clock.Over() == Steady::duration{ 0 });
	const auto shut = opened + 1min;
	REQUIRE(!clock.See(false, shut));
	CHECK(clock.Over() == Steady::duration{ 1min });
	const auto last = FightGoesOn(t, shut, clock.Over());
	CHECK(FoughtLately(last, shut, std::nullopt));
	CHECK(FoughtLately(last, shut + FIGHT_HOLD - 4s, std::nullopt));
	CHECK(!FoughtLately(last, shut + FIGHT_HOLD - 3s, std::nullopt));  // three of its seconds had passed before the menu
	CHECK(FightGoesOn(shut - 1s, shut, clock.Over()) == shut);  // a blow while it was up is never of the time to come
	clock.See(false, shut + 1s);
	CHECK(clock.Over() == Steady::duration{ 0 });  // once

	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto sync = SourceTree::Read(*root / "src" / "game" / "NpcSync.cpp");
	const auto goes = sync.find("FightsGoOn(now, stood);");
	CHECK((goes != std::string::npos && goes < sync.find("ForgetOldFights(now, stopped);")));
	CHECK(SourceTree::Read(*root / "src" / "game" / "NpcSyncOurs.cpp").contains("(a_stopped && facts.owner == NpcRules::Owner::kUs && OurMount(actor.get(), player))"));
}

TEST("npc rules: a menu shut as an NPC is handed over, a friend who leaves with it, and both in a menu: one game runs it, never two or none for good")
{
	using namespace NpcRules;
	using NpcBook::Outcome;
	const auto t = Steady::time_point{} + 1h;
	Facts      ours;
	ours.owner = Owner::kUs;
	ours.ours = 200.0f;
	ours.nearestFriend = 400.0f;
	ours.stopped = STOPPED_AFTER;
	Facts friends;  // the friend's game, whose world goes on; our player in a menu is no friend near to it
	friends.owner = Owner::kOther;
	friends.ours = 400.0f;

	// Shut just after we let go: both games ask, the server gives it to the one it hears first and tells the other.
	NpcBook::Book book;
	REQUIRE(book.Claim(1, { GUARD, Why::kHave }, t - 1min) == Outcome::kGranted);
	REQUIRE(Decide(ours, t) == Ask::kRelease);
	REQUIRE(book.Claim(1, { GUARD, Why::kRelease }, t) == Outcome::kReleased);
	ours.owner = friends.owner = Owner::kNobody;
	ours.unownedSince = friends.unownedSince = t;
	ours.stopped.reset();
	friends.nearestFriend = 200.0f;
	CHECK(Decide(ours, t) == Ask::kHave);
	CHECK(Decide(friends, t) == Ask::kHave);  // within CLAIM_MARGIN of the nearest
	CHECK(book.Claim(2, { GUARD, Why::kHave }, t + 50ms) == Outcome::kGranted);
	CHECK(book.Claim(1, { GUARD, Why::kHave }, t + 60ms) == Outcome::kRefused);
	CHECK(book.Owner(GUARD) == 2);

	// The friend leaves while we are still in the menu: nobody's, and ours to ask for again, there being nobody else.
	CHECK(book.Leave(2).size() == 1);
	Facts left = ours;
	left.stopped = 1min;
	left.nearestFriend.reset();
	CHECK(Decide(left, t + 10s) == Ask::kHave);
	CHECK(book.Claim(1, { GUARD, Why::kHave }, t + 10s) == Outcome::kGranted);

	// Both in a menu: neither lets go of what it runs (the friend is left out of the nearest), and what nobody runs may
	// be had by either. Out of theirs, the friend is near again, and ours lets it go to them.
	Facts both = ours;
	both.owner = Owner::kUs;
	both.stopped = 1min;
	both.nearestFriend.reset();
	CHECK(Decide(both, t + 1min) == Ask::kNone);
	both.nearestFriend = 400.0f;
	CHECK(Decide(both, t + 1min) == Ask::kRelease);
}

TEST("npc rules: how long our world has stood still is counted from its first look, and starts over")
{
	using namespace NpcRules;
	const auto   t = Steady::time_point{} + 1h;
	StoppedClock clock;
	CHECK(!clock.See(false, t));
	CHECK(clock.See(true, t + 1s) == Steady::duration{ 0 });
	CHECK(clock.See(true, t + 7s) == Steady::duration{ 6s });
	CHECK(!clock.See(false, t + 8s));
	CHECK(clock.See(true, t + 9s) == Steady::duration{ 0 });
}

TEST("npc rules: a spawn is kept by its spawner's game while it has it, and asked for at once when nobody runs it")
{
	using namespace NpcRules;
	const auto t = Steady::now();
	// A conjurer's atronach: its player far, a friend near. It is no other game's to run, so it is never let go of.
	const Facts ours{ .owner = Owner::kUs, .ours = 9000.0f, .nearestFriend = 100.0f, .spawn = true };
	CHECK(Decide(ours, t) == Ask::kNone);
	auto lost = ours;
	lost.ours.reset();
	CHECK(Decide(lost, t) == Ask::kNone);
	const Facts nobody{ .owner = Owner::kNobody, .unownedSince = t, .ours = 9000.0f, .nearestFriend = 100.0f, .spawn = true };
	CHECK(Decide(nobody, t) == Ask::kHave);
	auto asked = nobody;
	asked.lastClaim = t;
	CHECK(Decide(asked, t + CLAIM_EVERY / 2) == Ask::kNone);
	CHECK(Decide(asked, t + CLAIM_EVERY) == Ask::kHave);
}

TEST("npc rules: an actor made as the game ran is shared when our player or an NPC we run commands it")
{
	using namespace NpcRules;
	CHECK(SharedAsSpawn(Commander::kOurPlayer));  // our conjured atronach, our thrall
	CHECK(SharedAsSpawn(Commander::kOurNpc));     // a necromancer's raised corpse, a conjurer follower's familiar
	CHECK(!SharedAsSpawn(Commander::kOther));     // another game's NPC's summon: that game shares it
	CHECK(!SharedAsSpawn(Commander::kNobody));    // a quest's or an encounter's: each game makes its own
}

TEST("npc rules: states go 20 a second near a friend or in a fight where one is, else 10, and once a second where none is")
{
	using namespace NpcRules;
	CHECK(SendEvery(true, FAST_WITHIN + 1.0f) == Clock::duration{ FAST_EVERY });
	CHECK(SendEvery(false, 1000.0f) == Clock::duration{ FAST_EVERY });
	CHECK(SendEvery(false, FAST_WITHIN + 1.0f) == Clock::duration{ SLOW_EVERY });
	CHECK(SendEvery(false, std::nullopt) == Clock::duration{ ALONE_EVERY });
	CHECK(SendEvery(true, std::nullopt) == Clock::duration{ ALONE_EVERY });  // our own player's fight: nobody else sees it
	CHECK(SendEvery(false, std::nullopt, true) == Clock::duration{ SLOW_EVERY });
	// What the readers of a place call recent holds a few lost ones.
	CHECK(StateBuffer::STALE_AFTER >= 4 * ALONE_EVERY);
	CHECK(PLACED_WAITS >= 4 * ALONE_EVERY);
	CHECK(Clock::duration{ PlaceRules::AWAY_EVERY } == Clock::duration{ ALONE_EVERY });
}

TEST("npc rules: a friend coming into its space has its state at once, not at the end of the slow second")
{
	using namespace NpcRules;
	CHECK(SendsNow(true, true, false));
	CHECK(SendsNow(false, true, true));
	CHECK(!SendsNow(false, true, false));
	CHECK(!SendsNow(false, false, true));  // at its rate already
}

TEST("npc rules: from the state a friend coming in has at once, the next ones go at the fast pace")
{
	using namespace NpcRules;
	const Clock::time_point t0{ std::chrono::hours{ 1 } };
	const auto              due = t0 + std::chrono::milliseconds{ 900 };  // the slow second's end, as the friend comes in
	CHECK(NextState(t0, due, FAST_EVERY) == t0 + FAST_EVERY);
	CHECK(NextState(t0, t0, FAST_EVERY) == t0 + FAST_EVERY);
	CHECK(NextState(t0 + std::chrono::milliseconds{ 10 }, t0, FAST_EVERY) == t0 + FAST_EVERY);  // a frame late: the pace is kept
	CHECK(NextState(due, t0, FAST_EVERY) == due + FAST_EVERY);                                   // long late: none is made up for
}

TEST("npc sync: only friends count for how often a state goes, and an NPC with none is looked at each frame for one")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto sync = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/NpcSyncOurs.cpp"));
	const auto from = sync.find("void SendOurs(");
	REQUIRE(from != std::string::npos);
	const auto body = sync.substr(from, sync.find("\n\t\t}\n", from) - from);
	CHECK(!body.contains("a_here"));
	CHECK(body.contains("NpcRules::SendsNow(due, npc.alone,") && body.contains("npc.alone = !nearest;"));
	CHECK(body.contains("npc.nextState = NpcRules::NextState(a_now, npc.nextState, every);"));
	// Whether it flies is asked before that wait: one that dies just after its take-off is no body on the ground.
	const auto flies = body.find("npc.flying = Flying(");
	CHECK(flies != std::string::npos && flies < body.find("NpcRules::SendsNow("));
}

TEST("npc rules: a far copy loaded here is placed at its runner's once it strayed past FAR_SNAP")
{
	using namespace NpcRules;
	CHECK(FarSnaps(Mode::kFar, true, FAR_SNAP + 1.0f));
	CHECK(!FarSnaps(Mode::kFar, true, FAR_SNAP));        // near enough: its own AI walks it
	CHECK(!FarSnaps(Mode::kFar, false, 5000.0f));        // a body lies where it fell
	CHECK(!FarSnaps(Mode::kMirror, true, 5000.0f));      // the update hook places a mirrored one
	CHECK(!FarSnaps(Mode::kSilent, true, 5000.0f));      // no recent state to place it by
	CHECK(!FarSnaps(Mode::kElsewhere, true, 5000.0f));   // its runner has it in another space
	CHECK(!FarSnaps(Mode::kTalking, true, 5000.0f));
}

TEST("npc rules: a copy placed for an NPC whose own is elsewhere is not in a talk when our player presses on it")
{
	using namespace NpcRules;
	const auto pressed = [](bool a_placed) { return CopyMode(true, true, 100.0f, false, true, TalksWithUs(true, false, a_placed)); };
	CHECK(pressed(false) == Mode::kTalking);  // our own reference talks by its own AI
	CHECK(pressed(true) == Mode::kMirror);    // the placed one is shut to activation: moved on, and so never taken away for it
	CHECK(SpawnLeaves(Mode::kTalking, 10s));  // what a talk would do to it
	CHECK(!TalksWithUs(true, true, false));   // nor a friend's spawn, placed or a twin
	CHECK(!TalksWithUs(false, false, false));
}

TEST("npc rules: the host's game asks for an NPC its quest sent elsewhere, and only while another game runs it")
{
	using namespace NpcRules;
	const auto now = Clock::now();
	Facts      facts{ .owner = Owner::kOther, .ours = 100.0f, .sent = true };
	CHECK(Decide(facts, now) == Ask::kCrime);  // not as a fight, which would take a guard after its runner's player, or in a scene there
	facts.lastClaim = now;
	CHECK(Decide(facts, now + 1s) == Ask::kNone);
	CHECK(Decide(facts, now + FIGHT_EVERY) == Ask::kCrime);
	facts.stopped = 1s;  // our world stands still: it could not run it
	CHECK(Decide(facts, now + FIGHT_EVERY) == Ask::kNone);
	facts.stopped.reset();
	facts.sent = false;
	CHECK(Decide(facts, now + FIGHT_EVERY) == Ask::kNone);
}

TEST("npc rules: a copy follows its runner only with a recent state in our player's space and reach")
{
	using namespace NpcRules;
	CHECK(CopyMode(true, true, 1000.0f) == Mode::kMirror);
	CHECK(CopyMode(false, true, 1000.0f) == Mode::kSilent);
	CHECK(CopyMode(true, false, std::nullopt) == Mode::kElsewhere);
	CHECK(CopyMode(true, true, MIRROR_WITHIN + 1.0f) == Mode::kFar);
	// A flyer in the air is followed further: a dragon circling wide over the fight.
	CHECK(CopyMode(true, true, MIRROR_WITHIN + 1.0f, true) == Mode::kMirror);
	CHECK(CopyMode(true, true, FLYER_MIRROR_WITHIN, true) == Mode::kMirror);
	CHECK(CopyMode(true, true, FLYER_MIRROR_WITHIN + 1.0f, true) == Mode::kFar);
	CHECK(CopyMode(true, false, std::nullopt, true) == Mode::kElsewhere);
	CHECK(CopyMode(false, true, 1000.0f, true) == Mode::kSilent);
	// The speaker of our player's talk runs its own AI, wherever its runner has it: it says its lines in its own update.
	CHECK(CopyMode(true, true, 1000.0f, false, true, true) == Mode::kTalking);
	CHECK(CopyMode(false, true, 1000.0f, false, true, true) == Mode::kTalking);
	CHECK(CopyMode(true, false, std::nullopt, false, true, true) == Mode::kTalking);
	CHECK(CopyMode(true, true, 1000.0f, false, true, false) == Mode::kMirror);
	CHECK(ModeName(Mode::kTalking) == "talking");
	// Past MIRROR_WITHIN only over a loaded cell: the loaded grid can end nearer than FLYER_MIRROR_WITHIN.
	CHECK(CopyMode(true, true, MIRROR_WITHIN + 1.0f, true, false) == Mode::kFar);
	CHECK(CopyMode(true, true, MIRROR_WITHIN, true, false) == Mode::kMirror);
	CHECK(CopyMode(true, true, MIRROR_WITHIN + 1.0f, false, true) == Mode::kFar);
	CHECK(ModeName(Mode::kMirror) == "mirror");
	CHECK(ModeName(Mode::kFar) == "far");
}

TEST("npc rules: a copy waiting by its runner's furniture is held only near its runner, one in furniture always")
{
	using namespace NpcRules;
	CHECK(!FurnitureHolds(false, false, 0.0f));
	CHECK(!FurnitureHolds(false, true, 0.0f));
	CHECK(FurnitureHolds(true, true, 250.0f));  // in it, or getting in or out: the engine and the marker place it
	CHECK(FurnitureHolds(true, false, WAIT_BY_MOST));
	CHECK(!FurnitureHolds(true, false, WAIT_BY_MOST + 1.0f));  // waiting by it, far off its runner: placed
	CHECK(!FurnitureHolds(true, false, 252.0f));
}

TEST("npc protocol: a graph's flight values are packed to their units, and a value the graph cannot hold is 0 or held at the end")
{
	CHECK(Protocol::PackGraphValue(0.5f, Protocol::GRAPH_DELTA_SCALE) == 500);
	CHECK(Protocol::PackGraphValue(-1.2346f, Protocol::GRAPH_DELTA_SCALE) == -1235);
	CHECK(Protocol::UnpackGraphValue(-1235, Protocol::GRAPH_DELTA_SCALE) == -1.235f);
	CHECK(Protocol::PackGraphValue(1800.4f, Protocol::GRAPH_SPEED_SCALE) == 1800);
	CHECK(Protocol::PackGraphValue(1.0e9f, Protocol::GRAPH_SPEED_SCALE) == 32767);
	CHECK(Protocol::PackGraphValue(-1.0e9f, Protocol::GRAPH_SPEED_SCALE) == -32767);
	CHECK(Protocol::PackGraphValue(std::numeric_limits<float>::quiet_NaN(), Protocol::GRAPH_DELTA_SCALE) == 0);
	CHECK(Protocol::PackGraphValue(std::numeric_limits<float>::infinity(), Protocol::GRAPH_DELTA_SCALE) == 0);
}

TEST("npc rules: a flyer that dies in the air is followed while its body falls and slides, until it lies still")
{
	using namespace NpcRules;
	const Clock::time_point t0{ 100s };
	Crash crash;
	crash.Died(true, t0);
	CHECK(crash.Started());
	CHECK(crash.Active());
	// It falls: each state further on.
	CHECK(crash.Follow(0.0f, 0.0f, 3000.0f, t0));
	CHECK(crash.Follow(0.0f, 100.0f, 2500.0f, t0 + 50ms));
	CHECK(crash.Follow(0.0f, 400.0f, 0.0f, t0 + 2s));
	// It slides to a stop, twitching less than CRASH_STILL: still followed until CRASH_STILL_FOR has passed.
	CHECK(crash.Follow(0.0f, 402.0f, 0.0f, t0 + 2s + 500ms));
	CHECK(crash.Follow(0.0f, 403.0f, 1.0f, t0 + 2s + 999ms));
	CHECK(!crash.Follow(0.0f, 403.0f, 1.0f, t0 + 3s));
	CHECK(!crash.Active());
	// Over for good: a body that moves again (a spell throws it) is not followed again.
	CHECK(!crash.Follow(0.0f, 900.0f, 0.0f, t0 + 4s));
	// Seen dead again each frame: only the first death counts.
	crash.Died(true, t0 + 5s);
	CHECK(!crash.Active());
	// Raised, and shot down again: followed again.
	crash.Reset();
	crash.Died(true, t0 + 10s);
	CHECK(crash.Follow(0.0f, 0.0f, 0.0f, t0 + 10s));
}

TEST("npc rules: a body that never stops (caught on a slope) is followed CRASH_MOST at most, and one that died on the ground not at all")
{
	using namespace NpcRules;
	const Clock::time_point t0{ 100s };
	Crash slope;
	slope.Died(true, t0);
	float y = 0.0f;
	auto  t = t0;
	for (; t < t0 + CRASH_MOST; t += 50ms, y += 10.0f) {
		CHECK(slope.Follow(0.0f, y, 0.0f, t));
	}
	CHECK(!slope.Follow(0.0f, y, 0.0f, t0 + CRASH_MOST));

	Crash ground;
	ground.Died(false, t0);
	CHECK(ground.Started());
	CHECK(!ground.Active());
	CHECK(!ground.Follow(0.0f, 0.0f, 0.0f, t0));
}

TEST("npc rules: a copy holds its runner's death while crash states come, or its last state that said it flies is fresh")
{
	using namespace NpcRules;
	const Clock::time_point t0{ 100s };
	CHECK(!HoldsDeath(std::nullopt, std::nullopt, t0));
	CHECK(HoldsDeath(t0, std::nullopt, t0 + CRASH_FRESH - 1ms));
	CHECK(!HoldsDeath(t0, std::nullopt, t0 + CRASH_FRESH));
	// The death came before the first crash state: its last flying state holds it meanwhile.
	CHECK(HoldsDeath(std::nullopt, t0, t0 + 100ms));
	CHECK(!HoldsDeath(std::nullopt, t0, t0 + CRASH_FRESH));
	CHECK(HoldsDeath(t0 + 400ms, t0, t0 + 600ms));
}

TEST("npc rules: a spawn's copy lying dead near our player is kept as long as its runner has it; far, elsewhere or gone it goes")
{
	using namespace NpcRules;
	CHECK(KeepsSpawnBody(true, 1000.0f));
	CHECK(KeepsSpawnBody(true, MIRROR_WITHIN));
	CHECK(!KeepsSpawnBody(false, 1000.0f));                // alive: mirrored or not, as ever
	CHECK(!KeepsSpawnBody(true, MIRROR_WITHIN + 1.0f));    // our player went far
	CHECK(!KeepsSpawnBody(true, std::nullopt));            // another space
}

TEST("npc rules: a body our player went away from is owed, whoever runs it, until its spawner's game deleted it; one that went beside them is not")
{
	using namespace NpcRules;
	CHECK(OwesBody(true, true, false, MIRROR_WITHIN + 1.0f));
	CHECK(OwesBody(true, true, false, std::nullopt));    // through a door
	CHECK(!OwesBody(true, true, false, 1000.0f));        // the game took it before our player's eyes: a dead summon dissolved
	CHECK(!OwesBody(false, true, false, std::nullopt));  // it was not dead
	CHECK(!OwesBody(true, false, false, std::nullopt));  // ours, or one of the load order nobody runs: our world has its own
	CHECK(!OwesBody(true, true, true, std::nullopt));    // its runner's engine deleted it
}

TEST("npc rules: a friend's body nobody runs any more is kept, through a save and our player's way back, until it is deleted or never dies here")
{
	// Its friend had left the session, or gone away from it, as a save was written beside it: it did not come back, and its loot was gone.
	using namespace NpcRules;
	CHECK(KeepsUnrunBody(false, true, false, 1h, 0));                   // owed: however long
	CHECK(KeepsUnrunBody(false, false, true, 0ms, 0));                  // placed again, not dead yet
	CHECK(!KeepsUnrunBody(false, false, true, BODY_BACK_WAIT, 0));      // its kill never came: no living one of nobody's
	CHECK(!KeepsUnrunBody(false, false, false, 0ms, 0));                // no body: a summon goes as its friend leaves
	CHECK(!KeepsUnrunBody(true, true, false, 1h, 0));                   // its spawner's engine deleted it
	CHECK(!KeepsUnrunBody(true, false, true, 0ms, 0));
	CHECK(KeepsUnrunBody(false, true, false, 1h, MAX_UNRUN_BODIES - 1));
	CHECK(!KeepsUnrunBody(false, true, false, 1h, MAX_UNRUN_BODIES));
	CHECK(!CopyGoes(true, false, false, KeepsUnrunBody(false, true, false, 1h, 0)));
	CHECK(CopyGoes(true, false, true, KeepsUnrunBody(true, true, false, 1h, 0)));
}

TEST("npc rules: a body owed is never placed as a living one off the last state before its death")
{
	// The state stays good for five seconds: one back, or a save, that soon placed it with its scripts, whose second death it was.
	using namespace NpcRules;
	CHECK(!PlacesLiving(true, true, true));
	CHECK(PlacesLiving(true, true, false));   // raised in its runner's game
	CHECK(PlacesLiving(true, false, true));   // no body was here: placed, and killed by its runner's word
	CHECK(PlacesLiving(true, false, false));
	CHECK(!PlacesLiving(false, false, false));
	CHECK(!PlacesLiving(false, true, false));
}

TEST("npc rules: a body owed is placed once our player is near it and its ground is there, a step nearer than it goes at")
{
	using namespace NpcRules;
	CHECK(PlacesBody(1000.0f, true));
	CHECK(PlacesBody(BODY_PLACED_WITHIN, true));
	CHECK(!PlacesBody(BODY_PLACED_WITHIN + 1.0f, true));
	CHECK(!PlacesBody(1000.0f, false));
	CHECK(!PlacesBody(std::nullopt, true));
	CHECK(KeepsSpawnBody(true, BODY_PLACED_WITHIN));  // placed there, it stays
}

TEST("npc rules: a spawn's body our container menu shows is kept however far; a living one never (TLA+ KillLoot F3)")
{
	using namespace NpcRules;
	CHECK(KeepsSpawnBody(true, MIRROR_WITHIN + 1.0f, true));
	CHECK(KeepsSpawnBody(true, std::nullopt, true));
	CHECK(!KeepsSpawnBody(false, 1000.0f, true));
	CHECK(!KeepsSpawnBody(true, MIRROR_WITHIN + 1.0f, false));  // shut: it goes
}

TEST("npc rules: a spawn's body opened to be searched is blocked again once it lives; one never opened is left as it is (TLA+ KillLoot F5)")
{
	using namespace NpcRules;
	CHECK(BlocksAgain(true, false));    // raised: blocked again
	CHECK(!BlocksAgain(true, true));    // still a body: searched as before
	CHECK(!BlocksAgain(false, false));  // blocked since it was placed
	CHECK(!BlocksAgain(false, true));
}

TEST("npc rules: a body is not dressed in its runner's gear, and a copy that stands again is dressed again")
{
	using namespace NpcRules;
	Dressing dressing;
	bool     geared = false;
	// Alive: dressed as its runner's NPC is.
	CHECK(dressing.Allowed(true, geared));
	CHECK(!dressing.Down());
	geared = true;
	CHECK(dressing.Allowed(true, geared));
	CHECK(geared);
	// A body (a dragon whose skin this game's death scripts took off): its runner's gear is neither put on nor checked,
	// for as long as it lies there.
	CHECK(!dressing.Allowed(false, geared));
	CHECK(dressing.Down());
	CHECK(!dressing.Allowed(false, geared));
	CHECK(geared);  // what it wears is left alone
	// Raised: dressed again from its runner's gear, whatever it wore as a body, and once only.
	CHECK(dressing.Allowed(true, geared));
	CHECK(!geared);
	CHECK(!dressing.Down());
	geared = true;
	CHECK(dressing.Allowed(true, geared));
	CHECK(geared);
}

TEST("npc rules: the session's dead is not killed here in a kill move or while its runner's body crashes, and is after")
{
	using namespace NpcRules;
	static_assert(KillsSessionDeadNow(false, false));
	static_assert(!KillsSessionDeadNow(true, false));
	static_assert(!KillsSessionDeadNow(false, true));
	static_assert(!KillsSessionDeadNow(true, true));
	// The death word comes while the copy still flies, then crash states follow it: not killed until they stop.
	const Clock::time_point t0{ 100s };
	CHECK(!KillsSessionDeadNow(false, HoldsDeath(std::nullopt, t0, t0 + 250ms)));
	CHECK(!KillsSessionDeadNow(false, HoldsDeath(t0 + 3s, t0, t0 + 3s + 250ms)));
	CHECK(KillsSessionDeadNow(false, HoldsDeath(t0 + 3s, t0, t0 + 3s + CRASH_FRESH)));
	// A copy that never flew (no crash, no flight) is killed at once.
	CHECK(KillsSessionDeadNow(false, HoldsDeath(std::nullopt, std::nullopt, t0)));
}

TEST("npc rules: a copy plays its runner's events but not the walk's own, whatever their case, nor names no graph takes")
{
	using namespace NpcRules;
	CHECK(Replayed("attackStart"));
	CHECK(Replayed("bowAttackStart"));
	CHECK(Replayed("FlyStartCruise"));
	CHECK(Replayed("blockStart"));
	for (const auto local : LOCAL_EVENTS) {
		CHECK(!Replayed(local));
	}
	CHECK(!Replayed("MOVESTART"));
	CHECK(!Replayed("sprintstop"));
	// The movement controller's own (+6A92A0), sent by every actor's engine as it walks: never its runner's fight.
	CHECK(!Replayed("CyclicFreeze"));
	CHECK(!Replayed("cycliccrossblend"));
	CHECK(!Replayed(""));
	CHECK(!Replayed(std::string(Protocol::MAX_EVENT_NAME + 1, 'a')));
	CHECK(!Replayed("attack\nStart"));
}

TEST("npc rules: a copy's turned-away events: the last few named in one word, and the first ones logged")
{
	using namespace NpcRules;
	RecentNames recent;
	CHECK(recent.Line() == "none");
	recent.Add("attackStart");
	CHECK(recent.Line() == "attackStart");
	recent.Add("odd name,here");
	CHECK(recent.Line() == "attackStart,odd_name_here");
	for (const auto name : { "a", "b", "c", "d" }) {
		recent.Add(name);
	}
	CHECK(recent.Line() == "a,b,c,d");  // only the last MAX, oldest first
	recent.Add("");
	CHECK(recent.Line() == "b,c,d,_");

	CHECK(RefusalsToLog(0, 0, 3) == 3u);
	CHECK(RefusalsToLog(REFUSALS_LOGGED - 2, 0, 5) == 2u);  // the copy's cap
	CHECK(RefusalsToLog(REFUSALS_LOGGED, 0, 1) == 0u);
	CHECK(RefusalsToLog(0, REFUSALS_LOGGED_ALL - 1, 5) == 1u);  // the session's cap
	CHECK(RefusalsToLog(0, REFUSALS_LOGGED_ALL + 7, 5) == 0u);
	CHECK(RefusalsToLog(0, 0, 0) == 0u);
}

TEST("npc rules: a copy's events play when it is drawn at their time, in order, and stale ones are dropped")
{
	using namespace NpcRules;
	const auto  t = Steady::now();
	ActionQueue queue;
	queue.Push("attackStart", t + 100ms, t);
	queue.Push("blockStart", t + 50ms, t);
	queue.Push("now", std::nullopt, t);  // no time: at once
	CHECK(queue.Size() == 3u);
	CHECK(queue.Due(t) == std::vector<std::string>{ "now" });
	CHECK(queue.Due(t + 60ms) == std::vector<std::string>{ "blockStart" });
	CHECK(queue.Due(t + 60ms).empty());
	CHECK(queue.Due(t + 100ms) == std::vector<std::string>{ "attackStart" });
	// A clock read far ahead is held to STALE; one that waits past STALE is dropped.
	queue.Push("far", t + 1h, t);
	CHECK(queue.Due(t + ActionQueue::STALE) == std::vector<std::string>{ "far" });
	queue.Push("old", t, t);
	CHECK(queue.Due(t + ActionQueue::STALE + 1ms).empty());
	CHECK(queue.Dropped() == 1u);
	// No more than MAX wait.
	for (std::size_t i = 0; i < ActionQueue::MAX + 5; ++i) {
		queue.Push("e", t, t);
	}
	CHECK(queue.Size() == ActionQueue::MAX);
	CHECK(queue.Dropped() == 6u);
	queue.Clear();
	CHECK(queue.Size() == 0u);
}

namespace
{
	// Skyrim.esm's guard gear, for the gear tests: a cuirass (body), boots (feet), a helmet (head), a shield, a sword, a
	// bow, a torch, arrows.
	constexpr std::uint32_t CUIRASS = 0x00012E49, BOOTS = 0x00012E4B, HELMET = 0x00012E4D, SHIELD = 0x00012EB6;
	constexpr std::uint32_t SWORD = 0x00012EB7, BOW = 0x0001397E, TORCH = 0x0001D4EC, ARROWS = 0x0001397D;
	constexpr std::uint32_t BODY = 0x4, FEET = 0x80, HEAD = 0x1, SHIELD_SLOT = 0x200;

	std::vector<NpcRules::GearItem> Items(std::initializer_list<NpcRules::GearItem> a_items) { return a_items; }
}

TEST("npc rules: a copy puts on what it carries of its runner's gear; only a spawn's copy is given what it lacks")
{
	using namespace NpcRules;
	const Protocol::NpcGear gear{ .key = GUARD, .worn = { { CUIRASS, BODY }, { BOOTS, FEET }, { 0xFF000900, HEAD }, { CUIRASS, BODY } }, .right = SWORD, .left = 0, .ammo = ARROWS };
	// It wears the cuirass already and carries the boots and the sword; the arrows it lacks.
	const Wearing              now{ .armor = { { CUIRASS, CUIRASS, BODY } } };
	const std::vector<Count>   carried{ { CUIRASS, 1 }, { BOOTS, 1 }, { SWORD, 1 } };
	const auto                 real = PlanGear(gear, now, carried, false);
	CHECK(real.equip == Items({ { BOOTS, Hand::kNone }, { SWORD, Hand::kRight } }));
	CHECK(real.add.empty());
	CHECK(real.unequip.empty());
	CHECK(real.missing == 1u);
	const auto spawn = PlanGear(gear, now, carried, true);
	CHECK(spawn.equip == Items({ { BOOTS, Hand::kNone }, { SWORD, Hand::kRight }, { ARROWS, Hand::kNone } }));
	CHECK(spawn.add == std::vector<Count>({ { ARROWS, 1 } }));
	CHECK(spawn.missing == 0u);
	// All on already: nothing to do.
	const Wearing dressed{ .armor = { { CUIRASS, CUIRASS, BODY }, { BOOTS, BOOTS, FEET } }, .right = SWORD, .ammo = ARROWS };
	const auto    none = PlanGear(gear, dressed, carried, false);
	CHECK(none.equip.empty());
	CHECK(none.unequip.empty());
	CHECK(none.missing == 0u);
}

TEST("npc rules: a copy takes off what its runner's NPC put away: a torch, a helmet, a shield, a bow swapped for a sword")
{
	using namespace NpcRules;
	const std::vector<Count> carried{ { CUIRASS, 1 }, { HELMET, 1 }, { SHIELD, 1 }, { SWORD, 1 }, { BOW, 1 }, { TORCH, 1 }, { ARROWS, 20 } };
	// Dusk: the guard lit a torch, and the copy holds it. Dawn: the runner's guard put it away (left 0).
	const Wearing night{ .armor = { { CUIRASS, CUIRASS, BODY } }, .right = SWORD, .left = TORCH };
	const auto    dawn = PlanGear({ .key = GUARD, .worn = { { CUIRASS, BODY } }, .right = SWORD }, night, carried, false);
	CHECK(dawn.unequip == Items({ { TORCH, Hand::kLeft } }));
	CHECK(dawn.equip.empty());
	// A helmet taken off, a shield put away: worn armor the runner's list no longer has.
	const Wearing armed{ .armor = { { CUIRASS, CUIRASS, BODY }, { HELMET, HELMET, HEAD }, { SHIELD, SHIELD, SHIELD_SLOT } }, .right = SWORD, .left = SHIELD };
	const auto    bare = PlanGear({ .key = GUARD, .worn = { { CUIRASS, BODY } }, .right = SWORD }, armed, carried, false);
	CHECK(bare.unequip == Items({ { HELMET, Hand::kNone }, { SHIELD, Hand::kNone } }));  // the shield once, as armor
	CHECK(bare.equip.empty());
	// A bow swapped for a sword: the bow comes off, the sword goes on; the arrows too.
	const Wearing archer{ .armor = { { CUIRASS, CUIRASS, BODY } }, .right = BOW, .ammo = ARROWS };
	const auto    melee = PlanGear({ .key = GUARD, .worn = { { CUIRASS, BODY } }, .right = SWORD }, archer, carried, false);
	CHECK(melee.unequip == Items({ { BOW, Hand::kRight }, { ARROWS, Hand::kNone } }));
	CHECK(melee.equip == Items({ { SWORD, Hand::kRight } }));
	// ... and with a sword the copy does not carry, it keeps its bow rather than fight barehanded; the arrows, which the
	// runner's NPC has none of, come off.
	const auto lacking = PlanGear({ .key = GUARD, .worn = { { CUIRASS, BODY } }, .right = 0x00099999 }, archer, carried, false);
	CHECK(lacking.unequip == Items({ { ARROWS, Hand::kNone } }));
	CHECK(lacking.equip.empty());
	CHECK(lacking.missing == 1u);
	// A spawn's copy is given the sword, so its bow comes off.
	const auto spawn = PlanGear({ .key = GUARD, .right = 0x00099999 }, archer, carried, true);
	CHECK(spawn.unequip == Items({ { CUIRASS, Hand::kNone }, { BOW, Hand::kRight }, { ARROWS, Hand::kNone } }));
	CHECK(spawn.add == std::vector<Count>({ { 0x00099999, 1 } }));
}

TEST("npc rules: a copy keeps what its runner's game could not name to it, never left bare for a mod it lacks")
{
	using namespace NpcRules;
	const std::vector<Count> carried{ { CUIRASS, 1 }, { HELMET, 1 }, { SWORD, 1 }, { BOW, 1 } };
	const Wearing            now{ .armor = { { CUIRASS, CUIRASS, BODY }, { HELMET, HELMET, HEAD } }, .right = SWORD, .left = BOW };
	// The runner's NPC wears a mod's cuirass and holds a weapon made as its game ran: the copy keeps its cuirass and sword.
	const auto keep = PlanGear({ .key = GUARD, .worn = { { HELMET, HEAD } }, .right = 0, .left = 0, .unnamed = Protocol::kRightUnnamed, .unnamedSlots = BODY }, now, carried, false);
	CHECK(keep.unequip == Items({ { BOW, Hand::kLeft } }));  // the left hand is empty there, not unnamed
	CHECK(keep.equip.empty());
	// A runtime armor of the copy's own counts as the plugin armor it was made from.
	const Wearing enchanted{ .armor = { { 0xFF000A00, CUIRASS, BODY } } };
	const auto    same = PlanGear({ .key = GUARD, .worn = { { CUIRASS, BODY } } }, enchanted, carried, false);
	CHECK(same.unequip.empty());
	CHECK(same.equip.empty());
	// One with no plugin armor behind it is never compared, so never taken off.
	const Wearing odd{ .armor = { { 0xFF000A01, 0, BODY } } };
	CHECK(PlanGear({ .key = GUARD }, odd, carried, false).unequip.empty());
}

TEST("npc rules: a weapon in both hands is put in both, which takes two of it")
{
	using namespace NpcRules;
	const Protocol::NpcGear twin{ .key = GUARD, .right = SWORD, .left = SWORD };
	// Two carried: both hands.
	CHECK(PlanGear(twin, {}, { { SWORD, 2 } }, false).equip == Items({ { SWORD, Hand::kRight }, { SWORD, Hand::kLeft } }));
	// One carried: the right only; the left is missing.
	const auto one = PlanGear(twin, {}, { { SWORD, 1 } }, false);
	CHECK(one.equip == Items({ { SWORD, Hand::kRight } }));
	CHECK(one.missing == 1u);
	// Held in the right already: the left only.
	CHECK(PlanGear(twin, { .right = SWORD }, { { SWORD, 2 } }, false).equip == Items({ { SWORD, Hand::kLeft } }));
	// A spawn's copy is given the two it lacks, no more.
	const auto spawn = PlanGear(twin, {}, {}, true);
	CHECK(spawn.equip == Items({ { SWORD, Hand::kRight }, { SWORD, Hand::kLeft } }));
	CHECK(spawn.add == std::vector<Count>({ { SWORD, 1 }, { SWORD, 1 } }));
	// Moved from the right hand to the left: off the right first, then into the left.
	const auto moved = PlanGear({ .key = GUARD, .left = SWORD }, { .right = SWORD }, { { SWORD, 1 } }, false);
	CHECK(moved.unequip == Items({ { SWORD, Hand::kRight } }));
	CHECK(moved.equip == Items({ { SWORD, Hand::kLeft } }));
}

TEST("npc rules: a two-handed weapon or spell is the right hand's alone, however the game reports it")
{
	using namespace NpcRules;
	constexpr std::uint32_t GREATSWORD = 0x0001359D, RITUAL = 0x0010F7EC;
	// Reported in both hands: the right only (a bow, a greatsword, a ritual spell).
	CHECK((OneReportEach(BOW, BOW, true, true) == Hands{ BOW, 0 }));
	CHECK((OneReportEach(GREATSWORD, GREATSWORD, true, true) == Hands{ GREATSWORD, 0 }));
	CHECK((OneReportEach(RITUAL, RITUAL, true, true) == Hands{ RITUAL, 0 }));
	// Reported in one hand: still the right's.
	CHECK((OneReportEach(BOW, 0, true, false) == Hands{ BOW, 0 }));
	CHECK((OneReportEach(0, BOW, false, true) == Hands{ BOW, 0 }));
	// One-handed in both hands (dual wielding, dual casting) stays in both; a sword and a shield or torch are untouched.
	CHECK((OneReportEach(SWORD, SWORD, false, false) == Hands{ SWORD, SWORD }));
	CHECK((OneReportEach(SWORD, SHIELD, false, false) == Hands{ SWORD, SHIELD }));
	CHECK((OneReportEach(SWORD, TORCH, false, false) == Hands{ SWORD, TORCH }));
	CHECK((OneReportEach(0, 0, false, false) == Hands{ 0, 0 }));
}

TEST("npc rules: sword to bow and bow to sword, each carried once, needs nothing more and lacks nothing")
{
	using namespace NpcRules;
	const std::vector<Count> carried{ { CUIRASS, 1 }, { SWORD, 1 }, { BOW, 1 }, { ARROWS, 20 } };
	// Both sides report a bow as the right hand's alone (OneReportEach).
	const auto bow = OneReportEach(BOW, BOW, true, true);
	const auto sword = OneReportEach(SWORD, 0, false, false);
	// A guard draws its bow: the sword comes off, the bow goes in the right, the arrows on. No second bow wanted.
	const auto draw = PlanGear({ .key = GUARD, .worn = { { CUIRASS, BODY } }, .right = bow.right, .left = bow.left, .ammo = ARROWS },
		{ .armor = { { CUIRASS, CUIRASS, BODY } }, .right = sword.right, .left = sword.left }, carried, false);
	CHECK(draw.unequip == Items({ { SWORD, Hand::kRight } }));
	CHECK(draw.equip == Items({ { BOW, Hand::kRight }, { ARROWS, Hand::kNone } }));
	CHECK(draw.add.empty());
	CHECK(draw.missing == 0u);
	// ... and back to the sword: the bow comes off once, the sword goes on.
	const auto back = PlanGear({ .key = GUARD, .worn = { { CUIRASS, BODY } }, .right = sword.right, .left = sword.left },
		{ .armor = { { CUIRASS, CUIRASS, BODY } }, .right = bow.right, .left = bow.left, .ammo = ARROWS }, carried, false);
	CHECK(back.unequip == Items({ { BOW, Hand::kRight }, { ARROWS, Hand::kNone } }));
	CHECK(back.equip == Items({ { SWORD, Hand::kRight } }));
	CHECK(back.missing == 0u);
	// A spawn's copy (a Dremora's greatsword) is given one, not two.
	constexpr std::uint32_t GREATSWORD = 0x0001359D;
	const auto              great = OneReportEach(GREATSWORD, GREATSWORD, true, true);
	const auto              spawn = PlanGear({ .key = GUARD, .right = great.right, .left = great.left }, {}, {}, true);
	CHECK(spawn.equip == Items({ { GREATSWORD, Hand::kRight } }));
	CHECK(spawn.add == std::vector<Count>({ { GREATSWORD, 1 } }));
	CHECK(spawn.missing == 0u);
}

TEST("npc rules: a copy's gear read back is complete only with all of it on but what it lacks, and nothing left on")
{
	using namespace NpcRules;
	const Protocol::NpcGear gear{ .key = GUARD, .worn = { { CUIRASS, BODY }, { HELMET, HEAD }, { SHIELD, SHIELD_SLOT } }, .right = SWORD, .left = SHIELD, .ammo = ARROWS };
	const Wearing           all{ .armor = { { CUIRASS, CUIRASS, BODY }, { HELMET, HELMET, HEAD }, { SHIELD, SHIELD, SHIELD_SLOT } }, .right = SWORD, .left = SHIELD, .ammo = ARROWS };
	const auto              ok = CheckGear(gear, all);
	CHECK(ok.named == 3u);
	CHECK(ok.matched == 3u);
	CHECK(ok.extra == 0u);
	CHECK(ok.Complete(0));
	// An equip the game refused: the helmet is not on. Short by one: complete only if the copy lacked it.
	auto noHelmet = all;
	noHelmet.armor.erase(noHelmet.armor.begin() + 1);
	CHECK(!CheckGear(gear, noHelmet).Complete(0));
	CHECK(CheckGear(gear, noHelmet).Complete(1));
	// The shield lacking: counted once (as armor), and the left hand holds nothing else: complete with one missing.
	Wearing noShield{ .armor = { { CUIRASS, CUIRASS, BODY }, { HELMET, HELMET, HEAD } }, .right = SWORD, .ammo = ARROWS };
	CHECK(CheckGear(gear, noShield).Short() == 1u);
	CHECK(CheckGear(gear, noShield).Complete(1));
	// A bow left in hand by an unequip that did nothing: the right hand differs, whatever is worn.
	auto bow = all;
	bow.right = BOW;
	CHECK(!CheckGear(gear, bow).right);
	CHECK(!CheckGear(gear, bow).Complete(0));
	// A torch in the left hand where the shield is not on: the copy keeps its own there when it lacks the shield, which
	// is short once already, so it is complete only if the shield was lacked.
	auto torch = noShield;
	torch.left = TORCH;
	CHECK(CheckGear(gear, torch).left);
	CHECK(!CheckGear(gear, torch).Complete(0));
	CHECK(CheckGear(gear, torch).Complete(1));
	// A torch still in the left hand with the shield on: the hand differs.
	auto both = all;
	both.left = TORCH;
	CHECK(!CheckGear(gear, both).left);
	// The helmet the runner's NPC took off, still on: left on, never complete, whatever it lacks.
	const Protocol::NpcGear bare{ .key = GUARD, .worn = { { CUIRASS, BODY }, { SHIELD, SHIELD_SLOT } }, .right = SWORD, .left = SHIELD, .ammo = ARROWS };
	CHECK(CheckGear(bare, all).extra == 1u);
	CHECK(!CheckGear(bare, all).Complete(5));
	// ... unless the runner's game could not name what it wears there (its own kept: PlanGear never takes it off).
	auto unnamedHead = bare;
	unnamedHead.unnamedSlots = HEAD;
	CHECK(CheckGear(unnamedHead, all).Complete(0));
	// A hand the runner's game could not name is not judged, nor the arrows.
	auto unnamedHands = gear;
	unnamedHands.unnamed = static_cast<std::uint8_t>(Protocol::kRightUnnamed | Protocol::kAmmoUnnamed);
	auto own = all;
	own.right = BOW;
	own.ammo = 0;
	CHECK(CheckGear(unnamedHands, own).Complete(0));
	// An enchanted copy of the cuirass (a runtime form made from it) counts as the cuirass.
	auto enchanted = all;
	enchanted.armor[0] = { 0xFF000A00, CUIRASS, BODY };
	CHECK(CheckGear(gear, enchanted).Complete(0));
}

TEST("npc rules: a copy whose outfit roll differs keeps its own where it lacks its runner's, never left bare, and is judged dressed")
{
	using namespace NpcRules;
	// A bandit's leveled outfit: hide armor in the runner's game, fur armor in this one.
	constexpr std::uint32_t HIDE = 0x00013911, FUR = 0x0006F393, ROBE = 0x0001BE1A, DAGGER = 0x0001397F;
	const Protocol::NpcGear hide{ .key = GUARD, .worn = { { HIDE, BODY } } };
	const Wearing           fur{ .armor = { { FUR, FUR, BODY } } };
	// It carries its fur only: the fur stays on, the hide armor is missing.
	const auto keep = PlanGear(hide, fur, { { FUR, 1 } }, false);
	CHECK(keep.unequip.empty());
	CHECK(keep.equip.empty());
	CHECK(keep.missing == 1u);
	CHECK(CheckGear(hide, fur).extra == 0u);
	CHECK(CheckGear(hide, fur).Complete(1));
	CHECK(!CheckGear(hide, fur).Complete(0));
	// A runner's NPC with no helmet still takes the copy's helmet off; the fur stays.
	const Wearing furHelmet{ .armor = { { FUR, FUR, BODY }, { HELMET, HELMET, HEAD } } };
	const auto    bareHead = PlanGear(hide, furHelmet, { { FUR, 1 }, { HELMET, 1 } }, false);
	CHECK(bareHead.unequip == Items({ { HELMET, Hand::kNone } }));
	CHECK(bareHead.missing == 1u);
	CHECK(CheckGear(hide, furHelmet).extra == 1u);  // the helmet left on is still caught
	// It carries the hide armor too: the fur comes off and the hide goes on; if the game refused the hide, it is short.
	const auto swap = PlanGear(hide, fur, { { FUR, 1 }, { HIDE, 1 } }, false);
	CHECK(swap.unequip == Items({ { FUR, Hand::kNone } }));
	CHECK(swap.equip == Items({ { HIDE, Hand::kNone } }));
	CHECK(swap.missing == 0u);
	CHECK(!CheckGear(hide, fur).Complete(swap.missing));
	// A lacked item over two slots (a robe with its boots) keeps the copy's own in both.
	const Wearing furBoots{ .armor = { { FUR, FUR, BODY }, { BOOTS, BOOTS, FEET } } };
	const Protocol::NpcGear robe{ .key = GUARD, .worn = { { ROBE, BODY | FEET } } };
	CHECK(PlanGear(robe, furBoots, { { FUR, 1 }, { BOOTS, 1 } }, false).unequip.empty());
	CHECK(CheckGear(robe, furBoots).Complete(1));
	// A spawn's copy is given the hide armor, so its fur comes off.
	const auto spawn = PlanGear(hide, fur, {}, true);
	CHECK(spawn.unequip == Items({ { FUR, Hand::kNone } }));
	CHECK(spawn.add == std::vector<Count>({ { HIDE, 1 } }));
	CHECK(spawn.equip == Items({ { HIDE, Hand::kNone } }));
	// The hands too: dual swords where the copy carries one sword and a dagger: the dagger stays in the left.
	const Protocol::NpcGear twin{ .key = GUARD, .right = SWORD, .left = SWORD };
	const Wearing           held{ .right = SWORD, .left = DAGGER };
	const auto              hands = PlanGear(twin, held, { { SWORD, 1 }, { DAGGER, 1 } }, false);
	CHECK(hands.unequip.empty());
	CHECK(hands.equip.empty());
	CHECK(hands.missing == 1u);
	CHECK(CheckGear(twin, held).Complete(1));
	// A shield the copy lacks: the torch in its left hand stays, counted once (the shield).
	const Protocol::NpcGear shield{ .key = GUARD, .worn = { { SHIELD, SHIELD_SLOT } }, .right = SWORD, .left = SHIELD };
	const Wearing           torch{ .right = SWORD, .left = TORCH };
	const auto              lit = PlanGear(shield, torch, { { SWORD, 1 }, { TORCH, 1 } }, false);
	CHECK(lit.unequip.empty());
	CHECK(lit.missing == 1u);
	CHECK(CheckGear(shield, torch).Complete(1));
}

TEST("npc rules: a copy follows its runner again after the NPC changed hands and came back, whatever the runner numbered it")
{
	using namespace NpcRules;
	const auto start = Steady::now();
	// The runner numbers each NPC's states for the whole session: having it again (its loaded entry made anew) goes on.
	Sequences numbers;
	for (std::uint32_t i = 1; i <= 5; ++i) {
		CHECK(numbers.Next(GUARD) == i);
	}
	CHECK(numbers.Next(WOLF) == 1u);  // each NPC its own
	CHECK(numbers.Next(GUARD) == 6u);
	numbers.Clear();  // a new session
	CHECK(numbers.Next(GUARD) == 1u);

	// The watcher's copy held states 1..N of runner 1; the NPC went to nobody and back to runner 1, whose numbers
	// started over (a runner built before the session-long count, or any other reason): the copy takes them.
	Feed                feed;
	StateBuffer::Buffer buffer;
	REQUIRE(feed.From(1));  // the first states: nothing held to drop
	for (std::uint32_t i = 1; i <= 50; ++i) {
		REQUIRE(buffer.Push(StateAt(i, static_cast<float>(i)), start + std::chrono::milliseconds(50 * i)));
	}
	CHECK(!feed.From(1));  // the same runner, no change of hands: kept
	CHECK(!buffer.Push(StateAt(1, 0.0f), start + 3s));  // what a copy that kept its states would do: refuse it
	feed.HandsChanged();   // to nobody
	feed.HandsChanged();   // and back to runner 1
	REQUIRE(feed.From(1));
	buffer.Clear();
	CHECK(buffer.Push(StateAt(1, 0.0f), start + 3s));
	CHECK(buffer.Push(StateAt(2, 1.0f), start + 3s + 50ms));
	CHECK(!feed.From(1));
	// Another runner: dropped as before.
	CHECK(feed.From(2));
}

TEST("npc rules: every kind of actor is told apart, the most telling first")
{
	using namespace NpcRules;
	CHECK(KindOf(false, false, false, false, true) == Kind::kHuman);
	CHECK(KindOf(false, false, false, false, false) == Kind::kCreature);
	CHECK(KindOf(false, false, true, false, false) == Kind::kDragon);
	CHECK(KindOf(false, false, false, true, false) == Kind::kHorse);
	CHECK(KindOf(false, true, false, true, true) == Kind::kFollower);
	CHECK(KindOf(true, true, true, false, true) == Kind::kSummon);
	std::set<std::string_view> names;
	for (std::size_t i = 0; i < static_cast<std::size_t>(Kind::kCount); ++i) {
		names.insert(KindName(static_cast<Kind>(i)));
	}
	CHECK((names == std::set<std::string_view>{ "human", "creature", "dragon", "horse", "follower", "summon" }));
}

TEST("npc rules: an event's time on its runner's clock falls among that runner's states' stamps")
{
	Prediction::SenderClock clock;
	CHECK(!clock.At(5));
	const auto t = Steady::now();
	const auto first = clock.Next(t, 1000);
	REQUIRE(clock.At(1000));
	CHECK(*clock.At(1000) == first);
	CHECK(*clock.At(1030) == first + 30ms);
	CHECK(*clock.At(970) == first - 30ms);
	// Across the wrap of the sender's millisecond count.
	Prediction::SenderClock wrapping;
	const auto              w = wrapping.Next(t, 0xFFFFFFF0u);
	CHECK(*wrapping.At(0x00000010u) == w + 32ms);
}

// ---- the server ----

TEST("npc server: the first to claim runs it and everyone hears; a refused claimant hears who runs it")
{
	Fixture f;
	TwoIn(f);
	f.fake->Deliver(1, Protocol::Encode(Claims({ { GUARD, Why::kHave }, { ATRONACH_OF_1, Why::kFollower } })));
	REQUIRE(f.fake->Settle());
	for (const PeerId peer : { 1u, 2u }) {
		const auto told = OwnersSent(f, peer);
		REQUIRE(told.size() == 1u);
		CHECK(told[0].second);
		CHECK(!told[0].first.full);
		CHECK(told[0].first.owners == std::vector<Protocol::NpcOwner>({ { GUARD, 1 }, { ATRONACH_OF_1, 1 } }));
	}

	// Bo asks for both: the guard is Ada's, the atronach Ada's spawn. Only Bo is told.
	f.fake->Deliver(2, Protocol::Encode(Claims({ { GUARD, Why::kHave }, { ATRONACH_OF_1, Why::kFight } })));
	REQUIRE(f.fake->Settle());
	CHECK(OwnersSent(f, 1).empty());
	const auto refused = OwnersSent(f, 2);
	REQUIRE(refused.size() == 1u);
	CHECK(refused[0].first.owners == std::vector<Protocol::NpcOwner>({ { GUARD, 1 }, { ATRONACH_OF_1, 1 } }));

	// Ada asks again: nothing to tell.
	f.fake->Deliver(1, Protocol::Encode(Claims({ { GUARD, Why::kHave } })));
	REQUIRE(f.fake->Settle());
	CHECK(f.fake->Take(1).empty());
	CHECK(f.fake->Take(2).empty());
}

TEST("npc server: only an NPC's runner's states, events and gear are passed on, named as theirs")
{
	Fixture f;
	TwoIn(f);
	f.fake->Deliver(1, Protocol::Encode(Claims({ { GUARD, Why::kHave } })));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(1);
	(void)f.fake->Take(2);

	// Ada runs the guard, not the wolf: the wolf's state is dropped, the guard's passed on to Bo only, unreliably.
	const Protocol::NpcStates states{ .runner = 99, .npcs = { { GUARD, 0x00013BBF, StateAt(1, 5.0f) }, { WOLF, 0, StateAt(1, 6.0f) } } };
	f.fake->Deliver(1, Protocol::Encode(states));
	// Bo's word on the guard is nobody's.
	f.fake->Deliver(2, Protocol::Encode(Protocol::NpcStates{ .npcs = { { GUARD, 0, StateAt(2, 7.0f) } } }));
	f.fake->Deliver(2, Protocol::Encode(Protocol::NpcActions{ .actions = { { GUARD, 1, "attackStart" } } }));
	f.fake->Deliver(2, Protocol::Encode(Protocol::NpcGear{ .key = GUARD, .worn = { { 0x00012E49, 0x4 } } }));
	REQUIRE(f.fake->Settle());
	CHECK(f.fake->Take(1).empty());
	const auto heard = SentOf<Protocol::NpcStates>(f, 2, MT::kNpcStates, Protocol::DecodeNpcStates);
	REQUIRE(heard.size() == 1u);
	CHECK(!heard[0].second);
	CHECK(heard[0].first.runner == 1u);
	REQUIRE(heard[0].first.npcs.size() == 1u);
	CHECK(heard[0].first.npcs[0] == states.npcs[0]);

	const Protocol::NpcActions actions{ .actions = { { GUARD, 40, "attackStart" }, { WOLF, 41, "attackStart" } } };
	f.fake->Deliver(1, Protocol::Encode(actions));
	const Protocol::NpcGear gear{ .key = GUARD, .worn = { { 0x00012E49, 0x4 } }, .right = 0x00012EB7 };
	f.fake->Deliver(1, Protocol::Encode(gear));
	REQUIRE(f.fake->Settle());
	CHECK(f.fake->Take(1).empty());
	const auto sent = f.fake->TakeSent(2);
	REQUIRE(sent.size() == 2u);
	const auto actionsOut = Protocol::DecodeNpcActions(sent[0].data);
	REQUIRE(actionsOut);
	CHECK(sent[0].reliable);
	CHECK(actionsOut->runner == 1u);
	CHECK(actionsOut->actions == std::vector<Protocol::NpcAction>({ { GUARD, 40, "attackStart" } }));
	const auto gearOut = Protocol::DecodeNpcGear(sent[1].data);
	REQUIRE(gearOut);
	CHECK(sent[1].reliable);
	auto expected = gear;
	expected.runner = 1;
	CHECK(*gearOut == expected);
}

TEST("npc server: one who joins later hears who runs each NPC and its gear; a player who leaves lets go of theirs")
{
	Fixture f;
	TwoIn(f);
	f.fake->Deliver(1, Protocol::Encode(Claims({ { GUARD, Why::kHave }, { ATRONACH_OF_1, Why::kHave } })));
	f.fake->Deliver(2, Protocol::Encode(Claims({ { WOLF, Why::kHave } })));
	REQUIRE(f.fake->Settle());
	const Protocol::NpcGear gear{ .key = GUARD, .worn = { { 0x00012E49, 0x4 } } };
	f.fake->Deliver(1, Protocol::Encode(gear));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(1);
	(void)f.fake->Take(2);

	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	REQUIRE(f.fake->Settle());
	const auto sent = f.fake->TakeSent(3);
	std::optional<Protocol::NpcOwners> owners;
	std::vector<Protocol::NpcGear>     gears;
	for (const auto& packet : sent) {
		if (Protocol::PeekType(packet.data) == MT::kNpcOwners) {
			owners = Protocol::DecodeNpcOwners(packet.data);
		} else if (Protocol::PeekType(packet.data) == MT::kNpcGear) {
			gears.push_back(*Protocol::DecodeNpcGear(packet.data));
		}
	}
	REQUIRE(owners);
	CHECK(owners->full);
	CHECK(owners->owners == std::vector<Protocol::NpcOwner>({ { GUARD, 1 }, { WOLF, 2 }, { ATRONACH_OF_1, 1 } }));
	REQUIRE(gears.size() == 1u);
	CHECK(gears[0].key == GUARD);
	CHECK(gears[0].runner == 1u);
	(void)f.fake->Take(1);
	(void)f.fake->Take(2);

	// Ada leaves: her guard and her atronach are nobody's, and the others hear it.
	f.fake->Drop(1);
	REQUIRE(f.fake->Settle());
	for (const PeerId peer : { 2u, 3u }) {
		const auto told = OwnersSent(f, peer);
		REQUIRE(told.size() == 1u);
		CHECK(told[0].first.owners == std::vector<Protocol::NpcOwner>({ { GUARD, 0 }, { ATRONACH_OF_1, 0 } }));
	}
	CHECK(f.LoggedSoon("server: the 2 NPC(s) player 1 ran are nobody's now"));
	// Bo may take the guard now.
	f.fake->Deliver(2, Protocol::Encode(Claims({ { GUARD, Why::kHave } })));
	REQUIRE(f.fake->Settle());
	const auto toBo = OwnersSent(f, 2);
	REQUIRE(toBo.size() == 1u);
	CHECK(toBo[0].first.owners == std::vector<Protocol::NpcOwner>({ { GUARD, 2 } }));
}

TEST("npc server: a runner lets go, and everyone hears the NPC is nobody's; another's release changes nothing")
{
	Fixture f;
	TwoIn(f);
	f.fake->Deliver(1, Protocol::Encode(Claims({ { GUARD, Why::kHave } })));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(1);
	(void)f.fake->Take(2);
	f.fake->Deliver(2, Protocol::Encode(Claims({ { GUARD, Why::kRelease } })));
	REQUIRE(f.fake->Settle());
	CHECK(f.fake->Take(1).empty());
	CHECK(f.fake->Take(2).empty());
	f.fake->Deliver(1, Protocol::Encode(Claims({ { GUARD, Why::kRelease } })));
	REQUIRE(f.fake->Settle());
	for (const PeerId peer : { 1u, 2u }) {
		const auto told = OwnersSent(f, peer);
		REQUIRE(told.size() == 1u);
		CHECK(told[0].first.owners == std::vector<Protocol::NpcOwner>({ { GUARD, 0 } }));
	}
}

TEST("npc protocol 45: a spawn's end (kGone) and the owners' gone list read back; a gone NPC of no spawn, or a list past its limit, is refused")
{
	static_assert(Protocol::VERSION >= 45);
	static_assert(static_cast<std::uint8_t>(Why::kGone) == 4 && static_cast<std::uint8_t>(Why::kCrime) == 5 && static_cast<std::uint8_t>(Why::kScene) == 6 && Protocol::CLAIM_WHY_COUNT == 8);
	const auto claims = Claims({ { ATRONACH_OF_1, Why::kGone } });
	CHECK(Protocol::DecodeNpcClaims(Protocol::Encode(claims)) == claims);
	auto unknown = Protocol::Encode(claims);
	unknown.back() = Protocol::CLAIM_WHY_COUNT;
	CHECK(!Protocol::DecodeNpcClaims(unknown));

	const Protocol::NpcOwners owners{ .owners = { { ATRONACH_OF_1, 0 }, { WOLF, 2 } }, .gone = { ATRONACH_OF_1 } };
	CHECK(Protocol::DecodeNpcOwners(Protocol::Encode(owners)) == owners);
	const Protocol::NpcOwners none{ .owners = { { WOLF, 0 } } };
	CHECK(Protocol::DecodeNpcOwners(Protocol::Encode(none)) == none);
	// Each gone key is a spawn: a load-order NPC is never deleted by a summon's end.
	CHECK(!Protocol::DecodeNpcOwners(Protocol::Encode(Protocol::NpcOwners{ .gone = { WOLF } })));
	auto cut = Protocol::Encode(owners);
	cut.pop_back();
	CHECK(!Protocol::DecodeNpcOwners(cut));
	Protocol::NpcOwners many;
	for (std::uint32_t i = 0; i < Protocol::MAX_NPC_CLAIMS + 5; ++i) {
		many.gone.push_back({ 0xFF000900 + i, 1 });
	}
	const auto manyBytes = Protocol::Encode(many);
	const auto read = Protocol::DecodeNpcOwners(manyBytes);
	REQUIRE(read);
	CHECK(read->gone.size() == Protocol::MAX_NPC_CLAIMS);  // the encoder writes no more than the limit
	auto forged = manyBytes;
	forged[4] = static_cast<std::uint8_t>(Protocol::MAX_NPC_CLAIMS + 1);
	CHECK(!Protocol::DecodeNpcOwners(forged));
}

TEST("npc rules: another actor under a known run-time form id is a new one, as is any once the engine freed the old one")
{
	const int one = 0, other = 0;
	CHECK(!NpcRules::Reborn(&one, &one));
	CHECK(NpcRules::Reborn(&one, &other));
	CHECK(NpcRules::Reborn(nullptr, &one));
}

TEST("npc book: a spawn's end (kGone) is its spawner's alone to say; it lets the spawn go and is told even when let go of already")
{
	NpcBook::Book book;
	const auto    t = Steady::now();
	REQUIRE(book.Claim(1, { ATRONACH_OF_1, Why::kHave }, t) == NpcBook::Outcome::kGranted);
	CHECK(book.Claim(2, { ATRONACH_OF_1, Why::kGone }, t) == NpcBook::Outcome::kIgnored);  // not its spawner
	CHECK(book.Owner(ATRONACH_OF_1) == 1u);
	CHECK(book.Claim(1, { ATRONACH_OF_1, Why::kGone }, t) == NpcBook::Outcome::kGone);
	CHECK(book.Owner(ATRONACH_OF_1) == 0u);
	// Released first (it unloaded as it died), then deleted: the copies kept as a body still hear it is gone.
	CHECK(book.Claim(1, { ATRONACH_OF_1, Why::kGone }, t) == NpcBook::Outcome::kGone);
	// Its form id handed out again to its spawner's next spawn: that one is its spawner's as ever.
	CHECK(book.Claim(1, { ATRONACH_OF_1, Why::kHave }, t) == NpcBook::Outcome::kGranted);
	// A load-order NPC said gone: no spawn of the claimant's, so a plain release.
	REQUIRE(book.Claim(2, { WOLF, Why::kHave }, t) == NpcBook::Outcome::kGranted);
	CHECK(book.Claim(1, { WOLF, Why::kGone }, t) == NpcBook::Outcome::kIgnored);
	CHECK(book.Claim(2, { WOLF, Why::kGone }, t) == NpcBook::Outcome::kReleased);
	CHECK(book.Owner(WOLF) == 0u);
}

TEST("npc server: a spawn its spawner's engine deleted is nobody's, and everyone hears it is gone; a dead one's fate goes with it")
{
	Fixture f;
	TwoIn(f);
	f.fake->Deliver(1, Protocol::Encode(Claims({ { ATRONACH_OF_1, Why::kHave } })));
	f.fake->Deliver(1, Protocol::Encode(Protocol::NpcDeaths{ .deaths = { { .key = ATRONACH_OF_1 } } }));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(1);
	(void)f.fake->Take(2);
	f.fake->Deliver(2, Protocol::Encode(Claims({ { ATRONACH_OF_1, Why::kGone } })));
	REQUIRE(f.fake->Settle());
	CHECK(f.fake->Take(1).empty());
	CHECK(f.fake->Take(2).empty());
	f.fake->Deliver(1, Protocol::Encode(Claims({ { ATRONACH_OF_1, Why::kGone } })));
	REQUIRE(f.fake->Settle());
	for (const PeerId peer : { 1u, 2u }) {
		const auto told = OwnersSent(f, peer);
		REQUIRE(told.size() == 1u);
		CHECK(told[0].second);
		CHECK(told[0].first.owners == std::vector<Protocol::NpcOwner>({ { ATRONACH_OF_1, 0 } }));
		CHECK(told[0].first.gone == std::vector<Protocol::NpcKey>({ ATRONACH_OF_1 }));
	}
	// A plain release tells nobody it is gone.
	f.fake->Deliver(1, Protocol::Encode(Claims({ { ATRONACH_OF_1, Why::kHave } })));
	REQUIRE(f.fake->Settle());
	(void)f.fake->Take(1);
	(void)f.fake->Take(2);
	f.fake->Deliver(1, Protocol::Encode(Claims({ { ATRONACH_OF_1, Why::kRelease } })));
	REQUIRE(f.fake->Settle());
	const auto told = OwnersSent(f, 2);
	REQUIRE(told.size() == 1u);
	CHECK(told[0].first.gone.empty());
	// One who joins now hears of no death of it: the dead summon went with its end (its id may be a new one's).
	REQUIRE(f.Join(3, Fixture::MakeHello("Cy")));
	REQUIRE(f.fake->Settle());
	for (const auto& [deaths, reliable] : SentOf<Protocol::NpcDeaths>(f, 3, MT::kNpcDeaths, Protocol::DecodeNpcDeaths)) {
		for (const auto& death : deaths.deaths) {
			CHECK(death.key != ATRONACH_OF_1);
		}
	}
}

TEST("npc rules: a spawn its runner said gone goes at once, a body too, save under our open container menu; other bodies keep the keep")
{
	using namespace NpcRules;
	// The body keep: a dragon's (not gone) is kept; a summon's deleted in its runner's game is not, near or fresh.
	CHECK(KeepsSpawnBody(true, 1000.0f, false, false));
	CHECK(!KeepsSpawnBody(true, 1000.0f, false, true));
	CHECK(KeepsSpawnBody(true, 1000.0f, true, true));  // our menu shows it (TLA+ KillLoot F3)
	// Whether the copy goes.
	CHECK(!CopyGoes(true, true, false, false));  // nobody runs it a short while: kept, its own AI showing it
	CHECK(CopyGoes(true, true, true, false));    // gone: at once, fresh or not
	CHECK(CopyGoes(true, false, false, false));  // nobody's a while
	CHECK(CopyGoes(false, true, false, false));  // run here now
	CHECK(!CopyGoes(true, false, false, true));  // a body kept
	CHECK(!CopyGoes(true, true, true, true));    // gone, but under our open menu
}

TEST("npc rules: a spell leaves a hand by a deselect that empties both, so a hand filled again keeps the other's spell")
{
	using namespace NpcRules;
	constexpr std::uint32_t FLAMES = 0x00012FCD, SPARKS = 0x0002DD2A, WARD = 0x0005D173;
	const auto              isSpell = [&](std::uint32_t a_id) { return a_id == FLAMES || a_id == SPARKS || a_id == WARD; };
	const std::vector<Count> carried{ { FLAMES, 2 }, { SPARKS, 2 }, { WARD, 2 }, { SWORD, 1 }, { SHIELD, 1 } };
	const Wearing            dual{ .armor = { { CUIRASS, CUIRASS, BODY } }, .right = FLAMES, .left = FLAMES };
	const auto               gearOf = [](std::uint32_t a_right, std::uint32_t a_left) {
		return Protocol::NpcGear{ .key = GUARD, .worn = { { CUIRASS, BODY } }, .right = a_right, .left = a_left };
	};

	// Flames in both hands, the right swapped for a sword: the sword goes straight into the right hand's slot (no
	// deselect, which would empty the left too); the left keeps its flames.
	{
		const auto gear = gearOf(SWORD, FLAMES);
		const auto plan = PlanGear(gear, dual, carried, false);
		CHECK(plan.unequip == Items({ { FLAMES, Hand::kRight } }));
		CHECK(plan.equip == Items({ { SWORD, Hand::kRight } }));
		const auto steps = StepsOf(plan, dual, gear, isSpell);
		CHECK(steps.unequip.empty());
		CHECK(steps.deselect.empty());
		CHECK(steps.reselect.empty());
	}
	// The left swapped for a ward: the ward replaces the flames in the left; the right keeps its flames.
	{
		const auto gear = gearOf(FLAMES, WARD);
		const auto plan = PlanGear(gear, dual, carried, false);
		CHECK(plan.equip == Items({ { WARD, Hand::kLeft } }));
		const auto steps = StepsOf(plan, dual, gear, isSpell);
		CHECK(steps.deselect.empty());
		CHECK(steps.reselect.empty());
	}
	// The left swapped for a shield (worn armor, put on with no hand named): the shield fills the left.
	{
		const Protocol::NpcGear gear{ .key = GUARD, .worn = { { CUIRASS, BODY }, { SHIELD, SHIELD_SLOT } }, .right = FLAMES, .left = SHIELD };
		const auto              plan = PlanGear(gear, dual, carried, false);
		CHECK(plan.unequip == Items({ { FLAMES, Hand::kLeft } }));
		CHECK(plan.equip == Items({ { SHIELD, Hand::kNone } }));
		const auto steps = StepsOf(plan, dual, gear, isSpell);
		CHECK(steps.deselect.empty());
		CHECK(steps.reselect.empty());
	}
	// The left emptied: the flames are deselected (out of both hands) and put back in the right, which keeps them.
	{
		const auto gear = gearOf(FLAMES, 0);
		const auto plan = PlanGear(gear, dual, carried, false);
		const auto steps = StepsOf(plan, dual, gear, isSpell);
		CHECK(steps.deselect == Items({ { FLAMES, Hand::kLeft } }));
		CHECK(steps.reselect == Items({ { FLAMES, Hand::kRight } }));
	}
	// Both emptied: deselected once, put back nowhere.
	{
		const auto gear = gearOf(0, 0);
		const auto plan = PlanGear(gear, dual, carried, false);
		CHECK(plan.unequip.size() == 2u);
		const auto steps = StepsOf(plan, dual, gear, isSpell);
		CHECK(steps.deselect == Items({ { FLAMES, Hand::kRight } }));
		CHECK(steps.reselect.empty());
	}
	// Two different spells, the right emptied: the deselect leaves the left's sparks, so nothing is put back.
	{
		const Wearing mixed{ .armor = { { CUIRASS, CUIRASS, BODY } }, .right = FLAMES, .left = SPARKS };
		const auto    gear = gearOf(0, SPARKS);
		const auto    plan = PlanGear(gear, mixed, carried, false);
		const auto    steps = StepsOf(plan, mixed, gear, isSpell);
		CHECK(steps.deselect == Items({ { FLAMES, Hand::kRight } }));
		CHECK(steps.reselect.empty());
	}
	// A weapon taken off is no spell: unequipped as the plan says.
	{
		const Wearing armed{ .armor = { { CUIRASS, CUIRASS, BODY } }, .right = SWORD, .left = FLAMES };
		const auto    gear = gearOf(0, FLAMES);
		const auto    plan = PlanGear(gear, armed, carried, false);
		const auto    steps = StepsOf(plan, armed, gear, isSpell);
		CHECK(steps.unequip == Items({ { SWORD, Hand::kRight } }));
		CHECK(steps.deselect.empty());
		CHECK(steps.reselect.empty());
	}
}

TEST("gear check: a copy whose hands hold other than its runner's is dressed again, a few times for one gear")
{
	NpcRules::GearShown shown;
	CHECK(!NpcRules::RedressesHands(shown, 0));  // its hands are its runner's: never
	shown.right = false;                         // its own game equipped its own weapon over the runner's spell
	CHECK(NpcRules::RedressesHands(shown, 0));
	CHECK(NpcRules::RedressesHands(shown, NpcRules::HAND_REDRESSES - 1));
	CHECK(!NpcRules::RedressesHands(shown, NpcRules::HAND_REDRESSES));  // a hand it lacks: given up
	shown.right = true;
	shown.left = false;
	CHECK(NpcRules::RedressesHands(shown, 1));
	// Worn armor short or ammo different, hands right: not this rule's (the check only says it).
	NpcRules::GearShown armor{ .named = 3, .matched = 1, .ammo = false };
	CHECK(!NpcRules::RedressesHands(armor, 0));
}

TEST("npc rules: a spawn's copy not mirrored is taken away at once, but one just placed and now elsewhere (SPAWN_LEAVE_AFTER)")
{
	using namespace NpcRules;
	CHECK(SpawnLeaves(Mode::kSilent, 0ms));                        // its runner sends no states: a summon dead or gone
	CHECK(SpawnLeaves(Mode::kFar, 0ms));
	CHECK(SpawnLeaves(Mode::kSilent, 10s));
	CHECK(!SpawnLeaves(Mode::kElsewhere, 260ms));                  // the made horse's copy, 0.26 s after its place
	CHECK(!SpawnLeaves(Mode::kElsewhere, SPAWN_LEAVE_AFTER - 1ms));
	CHECK(SpawnLeaves(Mode::kElsewhere, SPAWN_LEAVE_AFTER));       // through a door for real
}

TEST("npc rules: a friend's NPC whose own reference is not drawn here is shown by a placed copy, and ours is the one as soon as it is drawn")
{
	using namespace NpcRules;
	// At home far away, in another cell, switched off, dead unseen in our story, or not in memory: a copy, ours left alone.
	CHECK(WhoShows({}, false) == ShownBy::kPlaced);
	// Drawn here (we walked into its home, a quest brought it): ours, never two; the copy gives way.
	CHECK(WhoShows({ .drawn = true }, false) == ShownBy::kOurs);
	// Its cell is here and its 3D a moment away: no copy placed for that moment.
	CHECK(WhoShows({ .coming = true }, false) == ShownBy::kWaits);
	// The copy lies dead here: its body stays, whatever ours does.
	CHECK(WhoShows({ .drawn = true }, true) == ShownBy::kPlaced);
	CHECK(WhoShows({ .coming = true }, true) == ShownBy::kPlaced);
	// Until ours is dead here too: never two bodies of one.
	CHECK(WhoShows({ .drawn = true, .dead = true }, true) == ShownBy::kOurs);
	CHECK(WhoShows({ .dead = true }, true) == ShownBy::kPlaced);  // dead in some other cell: it shows nothing here
}

TEST("npc rules: a friend's NPC that is something else in the friend's game is shown by no placed copy, ours loaded or not")
{
	using namespace NpcRules;
	// Ours, drawn, stands for it unseen.
	CHECK(WhoShows({ .drawn = true }, false, true) == ShownBy::kOurs);
	// Ours far away, or being drawn, or a follower's kept apart from the friend's (no longer "drawn" then): the copy goes at once.
	CHECK(WhoShows({}, false, true) == ShownBy::kNobody);
	CHECK(WhoShows({ .coming = true }, false, true) == ShownBy::kNobody);
	// A body lies where it fell.
	CHECK(WhoShows({}, true, true) == ShownBy::kPlaced);
	// Itself again: a copy as before.
	CHECK(WhoShows({}, false, false) == ShownBy::kPlaced);
}

TEST("npc rules: our own NPC in a cell we left is not drawn here, though the game keeps its 3D: a friend's is shown by a copy")
{
	using namespace NpcRules;
	const auto by = [](OursRead a_read) { return WhoShows(OursHere(a_read), false); };
	// Its home just left (alone, or with the friend who brings it along): kept in the cell buffer, 3D and all.
	CHECK(by({ .on = true, .has3D = true }) == ShownBy::kPlaced);
	CHECK(by({ .on = true, .has3D = true, .attached = true }) == ShownBy::kOurs);
	// Back into its home: no copy placed for the moment its cell needs, and one placed stays that long.
	CHECK(by({ .on = true, .has3D = true, .attaching = true }) == ShownBy::kWaits);
	CHECK(by({ .on = true, .attached = true }) == ShownBy::kWaits);
	CHECK(by({ .on = true, .attached = true, .waited = OURS_WAITS - 1ms }) == ShownBy::kWaits);
	CHECK(by({ .on = true, .attached = true, .waited = OURS_WAITS }) == ShownBy::kPlaced);  // its 3D never came
	CHECK(by({ .on = true, .has3D = true, .attached = true, .waited = OURS_WAITS }) == ShownBy::kOurs);
	// Moved along outside, its old cell let go under it a moment before CellKeep puts it in the next: still ours.
	CHECK(by({ .on = true, .has3D = true, .overHere = true }) == ShownBy::kOurs);
	// Switched off, its cell here or not, its 3D still there or gone; or not in memory.
	CHECK(by({ .has3D = true, .attached = true }) == ShownBy::kPlaced);
	CHECK(by({ .attached = true }) == ShownBy::kPlaced);
	CHECK(by({}) == ShownBy::kPlaced);
	CHECK(OursHere({ .on = true, .has3D = true, .dead = true }).dead);
	CHECK(!OursHere({ .on = true, .has3D = true, .dead = true }).drawn);
}

TEST("npc rules: an NPC at home in a cell we left is not ours to run, so the friend whose game has it elsewhere gets it, and shows it here")
{
	using namespace NpcRules;
	const OursRead home{ .on = true, .has3D = true, .attached = true };
	const OursRead left{ .on = true, .has3D = true };  // the cell only let go into the buffer: middle-high process, its 3D kept
	CHECK(HereToRun(home, {}));
	CHECK(!HereToRun(left, {}));
	// Were it still held here, nothing else would let go of it: no friend is in that cell, theirs stands beside us elsewhere.
	Facts held;
	held.owner = Owner::kUs;
	CHECK(Decide(held, Clock::now()) == Ask::kNone);
	// Let go of, the friend's game asks for it and runs it, and a copy shows it here: never both, never neither.
	CHECK(WhoShows(OursHere(left), false) == ShownBy::kPlaced);
	CHECK(WhoShows(OursHere(home), false) == ShownBy::kOurs);
	// Our own follower, still in the room our player just walked out of, stays ours until it is through the door.
	CHECK(HereToRun(left, { .followsUs = true }));
	CHECK(!HereToRun({}, { .followsUs = true }));
	// One we run that is in the middle of something stays until that is over: a fight that may follow us through the door, a
	// mount under a rider of ours, a kill move, a body falling. One another game runs is never kept, or taken back, for it.
	CHECK(HereToRun(left, { .runHere = true, .fighting = true }));
	CHECK(HereToRun(left, { .runHere = true, .ridden = true }));
	CHECK(HereToRun(left, { .runHere = true, .inPair = true }));
	CHECK(HereToRun(left, { .runHere = true, .crashing = true }));
	CHECK(!HereToRun(left, { .runHere = true }));
	CHECK(!HereToRun(left, { .fighting = true, .ridden = true, .inPair = true, .crashing = true }));
	// A cell being put in the scene, and an actor moved along outside over an attached one.
	CHECK(HereToRun({ .on = true, .has3D = true, .attaching = true }, {}));
	CHECK(HereToRun({ .on = true, .has3D = true, .overHere = true }, {}));
	// Without 3D, or switched off, as before.
	CHECK(!HereToRun({ .on = true, .attached = true }, {}));
	CHECK(!HereToRun({ .has3D = true, .attached = true }, {}));
}

TEST("npc rules: an NPC that dies in a cell our player left is this game's to say, once, but a friend who runs it alive keeps it unless a script or our player killed it")
{
	using namespace NpcRules;
	constexpr std::uint32_t BARD = 0x13491;
	const auto              t = Steady::now();
	const OursRead          left{ .on = true, .has3D = true };
	const auto              keeps = [&](LeftBehind& a_left, bool a_dead, bool a_aliveUnrun, bool a_said, Clock::time_point a_at, Kill a_kill = {}, bool a_friendRuns = false) {
		const bool owed = a_left.Owes(BARD, a_dead, a_aliveUnrun, a_kill, a_friendRuns, a_said, a_at);
		a_left.ScanDone();
		return HereToRun(left, { .deathOwed = owed });
	};
	// Left alive: not kept. Dead there: kept while nobody runs it, and asked for.
	LeftBehind behind;
	CHECK(!keeps(behind, false, true, false, t));
	CHECK(keeps(behind, true, false, false, t + 20s));
	CHECK(SaysDeath(true, false, false, true));
	CHECK(SaysDeath(false, false, false, true));
	CHECK(keeps(behind, true, false, false, t + 21s));  // until it is said
	CHECK(!keeps(behind, true, false, true, t + 22s));
	CHECK(!SaysDeath(true, false, true, true));
	CHECK(!keeps(behind, true, false, false, t + 23s));  // once
	// Never granted (it follows a friend): given up, and not begun again.
	LeftBehind refused;
	CHECK(!keeps(refused, false, true, false, t));
	CHECK(keeps(refused, true, false, false, t + 1s));
	CHECK(keeps(refused, true, false, false, t + 1s + AWAY_DEATH_FOR - 1ms));
	CHECK(!keeps(refused, true, false, false, t + 1s + AWAY_DEATH_FOR));
	CHECK(!keeps(refused, true, false, false, t + 5min));
	// It died in the very moment we left, between two scans.
	LeftBehind atTheDoor;
	CHECK(keeps(atTheDoor, true, true, false, t));
	// A body that lay there before is nobody's to say; nor one that was here again, or out of the buffer, in between.
	LeftBehind before;
	CHECK(!keeps(before, true, false, false, t));
	LeftBehind back;
	CHECK(!keeps(back, false, true, false, t));
	back.ScanDone();
	CHECK(!keeps(back, true, false, false, t + 1s));
	// While a friend runs it: a fall's, or an NPC's blow's (the engine goes on with fights in that cell), is not owed, not even
	// in the moment we left, nor once they let go of it; a script's is, and our player's.
	constexpr Kill SCRIPTS{ .noBlow = true }, OURS{ .ours = true };
	LeftBehind     fell;
	CHECK(!keeps(fell, false, true, false, t));
	CHECK(!keeps(fell, true, false, false, t + 2s, {}, true));
	CHECK(!keeps(fell, true, false, false, t + 3s, {}, false));
	LeftBehind fellAtTheDoor;
	CHECK(!keeps(fellAtTheDoor, true, true, false, t, {}, true));
	LeftBehind byScript;
	CHECK(!keeps(byScript, false, true, false, t));
	CHECK(keeps(byScript, true, false, false, t + 2s, SCRIPTS, true));
	LeftBehind byUs;
	CHECK(!keeps(byUs, false, true, false, t));
	CHECK(keeps(byUs, true, false, false, t + 2s, OURS, true));
	// Nobody's as it died, then taken by a friend before it was said: given up for good, unless a script or our player killed it.
	LeftBehind taken;
	CHECK(!keeps(taken, false, true, false, t));
	CHECK(keeps(taken, true, false, false, t + 1s));
	CHECK(!keeps(taken, true, false, false, t + 2s, {}, true));
	CHECK(!keeps(taken, true, false, false, t + 3s));
	for (const auto& kill : { SCRIPTS, OURS }) {
		LeftBehind kept;
		CHECK(!keeps(kept, false, true, false, t));
		CHECK(keeps(kept, true, false, false, t + 1s, kill));
		CHECK(keeps(kept, true, false, false, t + 2s, kill, true));
	}
	// As before for one here: said only when nobody ran it and we saw it alive.
	CHECK(SaysDeath(false, true, false, false));
	CHECK(!SaysDeath(true, true, false, false));
	CHECK(!SaysDeath(false, false, false, false));
	CHECK(!SaysDeath(false, true, true, false));
}

TEST("npc book: two games let go of an NPC at once, and whichever comes back first has it, however often")
{
	NpcBook::Book book;
	const auto    t = Steady::now();
	for (std::uint32_t i = 0; i < 6; ++i) {
		const std::uint32_t first = 1 + i % 2, other = 3 - first;
		const auto          at = t + i * 200ms;
		CHECK(book.Claim(first, { GUARD, Why::kHave }, at) == NpcBook::Outcome::kGranted);  // no cooldown: nobody ran it
		CHECK(book.Claim(first, { GUARD, Why::kRelease }, at + 100ms) == NpcBook::Outcome::kReleased);
		CHECK(book.Claim(other, { GUARD, Why::kRelease }, at + 100ms) == NpcBook::Outcome::kIgnored);
		CHECK(!book.Runs(first, GUARD));
		CHECK(!book.Runs(other, GUARD));
	}
}

TEST("npc rules: a copy of a load-order NPC gets none of its base's scripts, from the call that places it on; every other reference does")
{
	using namespace NpcRules;
	CHECK(!TakesScripts(true, false));  // inside the placing call: its id is noted only after it
	CHECK(!TakesScripts(false, true));  // made ready again later, or a body placed again
	CHECK(TakesScripts(false, false));  // our own NPCs, a spawn's copy, anything else
}

TEST("npc rules: a placed copy's kill leaves the count of its base's dead as it was, so the one death counts once")
{
	using namespace NpcRules;
	CHECK(DeadCountKept(0, 1) == 0);
	CHECK(DeadCountKept(4, 5) == 4);
	CHECK(DeadCountKept(4, 4) == 4);  // the kill did not take, or counted another base
}

TEST("npc rules: a load-order NPC's placed copy waits through a hand-over, a spawn's does not, and neither stays for one gone far")
{
	using namespace NpcRules;
	CHECK(PlacedWaits(false, Mode::kSilent, PLACED_WAITS - 1ms));
	CHECK(!PlacedWaits(false, Mode::kSilent, PLACED_WAITS));  // nobody's for long: it goes
	CHECK(!PlacedWaits(true, Mode::kSilent, 0ms));            // a summon left to itself would fight us
	CHECK(!PlacedWaits(false, Mode::kFar, 0ms));              // its runner went far away with it
	CHECK(!PlacedWaits(false, Mode::kElsewhere, 0ms));        // through a door
}

TEST("npc rules: a let-go copy's graph is reset only once our player has been in the world LOAD_SETTLE")
{
	using namespace NpcRules;
	CHECK(GraphResetWaits(false, 10s));                 // a loading screen
	CHECK(GraphResetWaits(true, 0ms));                  // the VM's freeze: 11 NPCs handed over inside the load
	CHECK(GraphResetWaits(true, LOAD_SETTLE - 1ms));
	CHECK(!GraphResetWaits(true, LOAD_SETTLE));
}

TEST("npc rules: a spawn's body placed again after a save stays until it dies, or BODY_BACK_WAIT")
{
	using namespace NpcRules;
	CHECK(!SpawnLeaves(Mode::kSilent, 48ms, true));                // the rig's copy, taken away 48 ms after it came back
	CHECK(!SpawnLeaves(Mode::kFar, BODY_BACK_WAIT - 1ms, true));
	CHECK(SpawnLeaves(Mode::kSilent, BODY_BACK_WAIT, true));        // the kill never came
	CHECK(SpawnLeaves(Mode::kSilent, 48ms, false));
	// One that came back with its cell, its runner's states on their way: as long as one just placed. Far, they have come.
	CHECK(!SpawnLeaves(Mode::kSilent, 0ms, false, true));
	CHECK(!SpawnLeaves(Mode::kSilent, SPAWN_LEAVE_AFTER - 1ms, false, true));
	CHECK(SpawnLeaves(Mode::kSilent, SPAWN_LEAVE_AFTER, false, true));
	CHECK(SpawnLeaves(Mode::kFar, 0ms, false, true));
}

TEST("npc rules: a spawn's key run again after its end was said is another NPC's: the copy placed for the old one goes")
{
	using NpcRules::KeyHolder;
	CHECK(KeyHolder::Granted(true, true));
	CHECK(!KeyHolder::Granted(false, true));  // handed over, or run again after an unload: the same NPC
	CHECK(!KeyHolder::Granted(true, false));  // our own NPC shows it (a twin), or nothing does: nothing placed to take away
}

TEST("npc rules: a spawn of ours let go of has ended once its id is free or another NPC's, not while it is only away")
{
	constexpr NpcRules::LeftSpawn body{ 0x23ABE, true };
	constexpr NpcRules::LeftSpawn living{ 0x23ABE, false };
	CHECK(!body.Ended(true, true, std::nullopt, false));   // unloaded, its handle still finds it
	CHECK(!body.Ended(false, true, std::nullopt, false));  // its reference put away: the save's records keep its id
	CHECK(body.Ended(false, false, std::nullopt, false));  // deleted: the engine may give its id out
	CHECK(!body.Ended(false, true, 0x23ABE, true));        // the body loaded again
	CHECK(body.Ended(false, true, 0x23ABE, false));        // the next one of its kind lives
	CHECK(body.Ended(false, true, 0x133C6, true));         // another kind
	CHECK(!body.Ended(false, true, 0u, true));             // a base no other game knows tells nothing
	CHECK(body.Ended(false, true, 0u, false));
	CHECK(!living.Ended(false, true, 0x23ABE, false));     // loaded again; one just like it can't be told from it
	CHECK(!living.Ended(false, true, 0x23ABE, true));      // it died away from our player
}

TEST("npc rules: an NPC found under a watched id is judged as it is seen, once, and the end of one never seen again waits for its release")
{
	constexpr std::uint32_t             ID = 0xFF000D80;
	constexpr std::uint32_t             OTHER = 0xFF000D81;
	NpcRules::LeftSpawns<std::uint32_t> left;
	bool                                runs = true, there = true, held = true;
	const auto                          ends = [&] {
		return left.Ends([&](std::uint32_t) { return runs; }, [&](std::uint32_t, std::uint32_t a_handle) { return a_handle != 0 && there; }, [&](std::uint32_t) { return held; });
	};
	left.Leave(ID, 7, { 0x23ABE, true });
	CHECK(!left.Seen(OTHER, 8, 0x23ABE, false));
	CHECK(!left.Seen(ID, 7, 0x23ABE, false));  // the same reference
	CHECK(!left.Seen(ID, 9, 0x23ABE, true));   // loaded again, dead by now
	CHECK(left.Size() == 1u);                  // watched on, as it is now
	left.WorldGone();
	// A save from before its death: said gone before it is said again, though the load gave its reference the handle it had.
	CHECK(left.Seen(ID, 9, 0x23ABE, false));
	CHECK(!left.Seen(ID, 9, 0x23ABE, false));  // and never after
	held = false;
	runs = false;
	CHECK(ends().empty());

	left.Leave(ID, 7, { 0x23ABE, true });
	left.Leave(OTHER, 0, { 0x23ABE, true });
	runs = true;
	CHECK(ends().empty());  // still ours by the server's word
	runs = false;
	CHECK(ends() == std::vector<std::uint32_t>({ OTHER }));
	there = false;
	held = true;
	CHECK(ends().empty());  // put away, its id kept for it
	held = false;
	CHECK(ends() == std::vector<std::uint32_t>({ ID }));
	CHECK(ends().empty());
}

TEST("npc rules: another base said by a spawn's own spawner is another NPC, once; another runner's reading of its copy is not")
{
	NpcRules::KeyHolder holder;
	CHECK(!holder.Said(0x23ABE, 1, 1));
	CHECK(!holder.Said(0x23ABE, 1, 1));
	CHECK(!holder.Said(0x133C6, 2, 1));  // player 2 runs it now
	CHECK(!holder.Said(0x23ABE, 1, 1));  // and player 1 again
	CHECK(!holder.Said(0, 1, 1));        // a base the reader lacks
	CHECK(holder.Said(0x133C6, 1, 1));
	CHECK(!holder.Said(0x133C6, 1, 1));
	NpcRules::KeyHolder named;
	CHECK(!named.Said(0x23ABE, 1, 0));  // a load-order NPC: its id is its own for good
	CHECK(!named.Said(0x133C6, 1, 0));
}

TEST("npc rules: a copy that flies while its runner stands is told to land, straight, then the other way, then its flight is ended")
{
	using Grounding = NpcRules::Grounding;
	using Step = Grounding::Step;
	const NpcRules::Clock::time_point t0{ 100s };
	Grounding                         one;
	CHECK(one.Next(true, true, false, t0) == Step::kNone);
	CHECK(one.Next(true, true, false, t0 + Grounding::AFTER - 1ms) == Step::kNone);
	auto at = t0 + Grounding::AFTER;
	CHECK(one.Next(true, true, false, at) == Step::kStraight);
	CHECK(one.Next(true, true, false, at + Grounding::BETWEEN - 1ms) == Step::kNone);
	CHECK(one.Next(true, true, false, at += Grounding::BETWEEN) == Step::kHasty);
	CHECK(one.Next(true, true, false, at += Grounding::BETWEEN) == Step::kState);
	CHECK(one.Next(true, true, false, at += Grounding::BETWEEN) == Step::kState);  // it rose again: again
	// Its runner rises, it lands, or something else has it: from the start.
	for (int i = 0; i < 3; ++i) {
		CHECK(one.Next(i != 0, i != 1, i == 2, at) == Step::kNone);
		CHECK(one.Next(true, true, false, at) == Step::kNone);
		CHECK(one.Next(true, true, false, at += Grounding::AFTER) == Step::kStraight);
	}
}

TEST("npc rules: a copy that stands while its runner flies is told to take off, and one turned away is not waited for")
{
	using TakingOff = NpcRules::TakingOff;
	using Step = TakingOff::Step;
	const NpcRules::Clock::time_point t0{ 100s };
	TakingOff                         one;
	CHECK(one.Next(true, true, false, t0) == Step::kNone);
	CHECK(one.Next(true, true, false, t0 + TakingOff::AFTER - 1ms) == Step::kNone);
	auto at = t0 + TakingOff::AFTER;
	CHECK(one.Next(true, true, false, at) == Step::kStraight);
	CHECK(one.Next(true, true, false, at + TakingOff::BETWEEN - 1ms) == Step::kNone);
	CHECK(one.Next(true, true, false, at += TakingOff::BETWEEN) == Step::kPlain);
	one.TurnedAway(at);
	CHECK(one.Next(true, true, false, at += 1ms) == Step::kState);
	CHECK(one.Next(true, true, false, at += TakingOff::BETWEEN) == Step::kState);  // it stands again: again
	// Its runner lands or perches, it flies, or something else has it: from the start.
	for (int i = 0; i < 3; ++i) {
		CHECK(one.Next(i != 0, i != 1, i == 2, at) == Step::kNone);
		CHECK(one.Next(true, true, false, at) == Step::kNone);
		CHECK(one.Next(true, true, false, at += TakingOff::AFTER) == Step::kStraight);
	}
}

namespace
{
	// A copy's flight, tick by tick, as the game keeps it: its graph takes no take-off while it lands, and its fly state is
	// what the graph's words make it. Everything it is told goes in a list.
	struct FlightModel
	{
		using Fly = NpcRules::Fly;
		using Land = NpcRules::Grounding::Step;
		using Rise = NpcRules::TakingOff::Step;
		static constexpr auto TICK = 16ms;

		NpcRules::Clock::time_point                 now{ 100s };
		NpcRules::FlightMend                        mend;
		Fly                                         copy = Fly::kCruising;
		bool                                        takes = true;  // its graph, on the ground
		std::vector<std::pair<std::chrono::milliseconds, int>> told;  // since the start; a landing's step, or 10 and a take-off's
		NpcRules::Clock::time_point                 start = now;

		void Run(std::chrono::milliseconds a_for, bool a_runnerStands, bool a_runnerLands)
		{
			for (const auto end = now + a_for; now < end; now += TICK) {
				const auto [land, rise] = mend.Next(a_runnerStands, a_runnerLands, copy, false, now);
				const auto at = std::chrono::duration_cast<std::chrono::milliseconds>(now - start);
				if (land != Land::kNone) {
					told.emplace_back(at, static_cast<int>(land));
				}
				if (rise != Rise::kNone) {
					told.emplace_back(at, 10 + static_cast<int>(rise));
					if (rise == Rise::kState) {
						copy = Fly::kCruising;
					} else if (takes && copy != Fly::kLanding) {
						copy = Fly::kTakeOff;
					} else {
						mend.TurnedAway(now);
					}
				}
			}
		}
	};
}

TEST("npc rules: a copy that is down before its runner is not told to take off as its runner touches down")
{
	using Fly = NpcRules::Fly;
	// As a game had it, from its log: the copy's landing began, ended on the ground 2.6 s later, and 1.3 s after that its
	// runner was down. Its own landing alone holds the order back (its runner's word of it late), and so does its runner's.
	for (const bool runnerSays : { false, true }) {
		FlightModel one;
		one.Run(1000ms, false, false);
		if (!runnerSays) {
			one.copy = Fly::kLanding;
		}
		one.Run(2600ms, false, runnerSays);
		one.copy = Fly::kPerching;  // its fly state then
		one.Run(1300ms, false, runnerSays);
		CHECK(one.told.empty());
		one.copy = Fly::kNone;
		one.Run(20s, true, false);
		CHECK(one.told.empty());  // so nothing to land again either
	}
}

TEST("npc rules: a take-off a copy truly missed is still made up, once its landing is over")
{
	using Fly = NpcRules::Fly;
	// Its runner landed, stood for a moment and rose: the event came while the copy still landed and was turned away.
	FlightModel one;
	one.copy = Fly::kLanding;
	one.Run(1000ms, false, true);
	one.Run(500ms, true, false);
	one.Run(500ms, false, false);
	one.copy = Fly::kNone;
	one.Run(NpcRules::LANDING_LASTS + 900ms, false, false);
	CHECK(one.told.empty());
	one.Run(200ms, false, false);
	REQUIRE(one.told.size() == 1);
	CHECK(one.told[0].second == 10 + static_cast<int>(NpcRules::TakingOff::Step::kStraight));
	CHECK(one.copy == Fly::kTakeOff);
	one.copy = Fly::kCruising;
	one.Run(40s, false, false);
	CHECK(one.told.size() == 1);
	// No landing of its own before (it stood for long): after a second, and a graph that takes neither event has its flight begun.
	FlightModel other;
	other.copy = Fly::kNone;
	other.takes = false;
	other.Run(NpcRules::TakingOff::AFTER + 100ms, false, false);
	CHECK(other.told.size() == 3);
	CHECK(other.copy == Fly::kCruising);
	other.Run(40s, false, false);
	CHECK(other.told.size() == 3);
}

TEST("npc rules: an NPC taken over in mid-landing gets free of it, by its graph's word or by ours, and can take off again")
{
	using Fly = NpcRules::Fly;
	using NpcRules::Landing;
	// The engine's AI takes off from standing, hovering or perching, never from a landing (+722E10).
	const auto canRise = [](Fly a_fly) { return a_fly == Fly::kNone || a_fly == Fly::kHovering || a_fly == Fly::kPerching; };
	for (const auto graphSays : { 2000ms, 60000ms }) {  // when its graph says it is down: in time, and never within the look
		auto                      fly = Fly::kLanding;
		bool                      ended = false;
		std::chrono::milliseconds freeAt{ -1 };
		for (auto t = 0ms; t < 20s; t += 16ms) {
			if (t >= graphSays) {
				fly = Fly::kNone;
			}
			if (canRise(fly)) {
				freeAt = t;
				break;
			}
			const auto what = NpcRules::AfterTakeOver(fly == Fly::kLanding, false, t, t);
			CHECK(what != Landing::kOver);
			if (what == Landing::kEnd) {
				ended = true;
				fly = Fly::kNone;
			}
		}
		CHECK(ended == (graphSays > NpcRules::LANDING_LASTS));
		CHECK(freeAt >= 0ms);
		CHECK(freeAt <= NpcRules::LANDING_LASTS + 32ms);
	}
}

TEST("npc rules: an NPC taken over as it landed has its time to get down, then its flight is ended")
{
	using NpcRules::AfterTakeOver;
	using NpcRules::Landing;
	CHECK(AfterTakeOver(true, false, 0s, 0s) == Landing::kWait);
	CHECK(AfterTakeOver(true, false, NpcRules::LANDING_LASTS - 1ms, 4s) == Landing::kWait);
	CHECK(AfterTakeOver(true, false, NpcRules::LANDING_LASTS, 4s) == Landing::kEnd);
	CHECK(AfterTakeOver(false, false, 1h, 1h) == Landing::kOver);
	CHECK(AfterTakeOver(true, true, 1h, 1h) == Landing::kOver);
	// Taken over high up: it still comes down, and would fall the rest.
	CHECK(AfterTakeOver(true, false, NpcRules::LANDING_LASTS, 16ms) == Landing::kWait);
	CHECK(AfterTakeOver(true, false, 12s, NpcRules::LANDING_STILL - 1ms) == Landing::kWait);
	CHECK(AfterTakeOver(true, false, 12s, NpcRules::LANDING_STILL) == Landing::kEnd);
	CHECK(AfterTakeOver(true, false, NpcRules::LANDING_MOST, 0s) == Landing::kEnd);  // one that never comes to rest
}

TEST("npc rules: in the game, a missed take-off is made up, a perched runner asks for nothing, and one let go of in the air keeps its flight")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::Read(*root / "src" / "game" / "NpcSync.cpp");
	CHECK(code.contains("flightMend.Next(stands, lands, fly, held, a_now)"));
	CHECK(SourceTree::Read(*root / "src" / "game" / "NpcSyncOurs.cpp").contains("graph.landing = !a_crash && state && state->GetFlyState() == RE::FLY_STATE::kLanding;"));
	CHECK(code.contains("const bool held = ElseMoves(actor.get()) || Furniture::RunnerSits(key);"));
	CHECK(code.contains("\t\tLandCopies(now);\n\t\tTendTakenLandings(now);"));
	const auto reset = code.find("void ResetLetGo(bool a_ending)");
	const auto flying = code.find("if (Flying(actor.get())) {", reset);
	CHECK(reset != std::string::npos && flying < code.find("IdleForceDefaultState", reset));
	// What the controller made of its last step is read before the placing sets it to none.
	const auto update = code.find("\tbool UpdateCopy(");
	REQUIRE(update != std::string::npos);
	const auto after = code.find("ActorEngine::NoteAfterStep(a_actor);", update);
	const auto put = code.find("PutCopy(a_actor", update);
	CHECK(after != std::string::npos && put != std::string::npos && after < put);
	const auto places = code.find("\t\tvoid PutCopy(");
	REQUIRE(places != std::string::npos);
	CHECK(code.substr(places, code.find("\n\t\t}", places) - places).contains("a_actor->SetPosition(Numbers::Point(RE::NiPoint3{ sample->state.x + place.off.x"));
}

TEST("npc rules: in the game, a copy's missed landing is made up, its flight ends before it is killed, and its glides are told where to")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::Read(*root / "src" / "game" / "NpcSync.cpp");
	CHECK(code.contains("\t\tTendTakenLandings(now);\n\t\tTendCopyHealth(a_send, now);"));
	CHECK(code.contains("glideTo(a_actor, &at, &turn);"));
	CHECK(code.contains("at = Numbers::Point(RE::NiPoint3{ sample->state.x, sample->state.y, sample->state.z }, a_actor->GetPosition(), \"where a copy's flight goes\");"));
	const auto health = SourceTree::Read(*root / "src" / "game" / "NpcSyncHealth.cpp");
	const auto kill = health.find("\t\tvoid KillCopy(");
	const auto ends = health.find("EndFlight(actor.get());", kill);
	const auto dies = health.find("KillAsSaid(actor.get(), by);", kill);
	CHECK(kill != std::string::npos && dies != std::string::npos && ends < dies);
}
