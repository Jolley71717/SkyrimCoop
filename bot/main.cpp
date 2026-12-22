// Test client that pretends to be a player: connects to a server and, by default, walks in a circle. The fast lane's fake
// friend: it speaks the real protocol, and does what its flags or its script say at their times (bot/Script.h).
//
//   SkyrimCoopBot --server 127.0.0.1:7780 --name Bot --cell 0 --worldspace 0000003C
//                 --x 0 --y 0 --z 0 [--radius 300] [--speed 150] [--content-hash HEX] [--password X]
//                 [--identity HEX]  (sent in the hello; the server gives the same identity the same player id again. A bot
//                                    that leaves and rejoins makes one up when none is given)
//                 [--seconds N]     (leaves after N seconds; without it, runs until killed or a script's quit)
//
//   What it does (each flag is a line of a script at its time, bot/Script.h; times from its first welcome):
//                 [--script FILE]   (a timed action list: bot/Script.h says its verbs)
//                 [--at X,Y,Z] [--goto X,Y,Z] [--path X,Y,Z;X,Y,Z...] [--loop X,Y,Z;X,Y,Z...]  (stand, walk there, walk the
//                                    points once or round and round; at --speed, or --run 1)
//                 [--sneak 1] [--sprint 1] [--draw 1] [--jump-every SECONDS] [--jump-at SECONDS]
//                 [--face DEGREES|off]  (keeps facing there whichever way it goes: sideways is a strafe, back a backpedal)
//                 [--relative 1]    (the points above are offsets from --x --y --z)
//                 [--swim on|under] [--depth D]      (swimming, its head under; its z D below its path)
//                 [--mount HEX] [--dismount-at SECONDS]
//                 [--hit-npc HEX:POINTS[:power|sneak|bash|spell...]]   (hits that NPC: POINTS off its health in its runner's game)
//                 [--hit-player ID:ATTACKERHEX:ITEMHEX:MAGNITUDE[:INDEX]]  (an NPC the bot runs puts that effect on the player)
//                 [--claim HEX[:have|fight|follower]] [--release HEX:SECONDS]  (runs that NPC; hands it over at SECONDS)
//                 [--talk HEX] [--use HEX] [--leave-at SECONDS] [--rejoin-at SECONDS]
//                 [--sit HEX:BASE] [--getup-at SECONDS]  (sits in that furniture, where the bot is: --at)
//                 [--say HEX:SECONDS:TEXT]  (a line of the NPC it talks with)  [--fail-quest HEX:SECONDS]
//
//                 [--live 1]        (takes script lines from its standard input as they come, "<verb> [args...]"; its end is
//                                    the bot's quit)
//
//   Recorded movement (bot/Replay.h):
//                 [--replay FILE [--replay-loop 1] [--replay-offset 1]]  (sends a recording's states instead of its walk)
//                 [--record FILE [--record-player ID]]  (writes the states it hears of that player, or of the first one
//                                    heard, as a --replay file: a real game's movement, recorded through the server)
//
// It prints who joins and leaves, each action as it does it ("do <line>"), the answers it gets to them (owners of the
// NPCs it names, talk holders, hit verdicts, rides) and, at the end, how many states of other players it heard.
// Exit codes: 0 ok, 1 no network, 2 bad arguments, 3 rejected, 4 disconnected by the server, 5 never welcomed
// before --seconds ran out.

#include "Motion.h"
#include "Net.h"
#include "Protocol.h"
#include "Replay.h"
#include "Script.h"

#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <numbers>
#include <optional>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>

namespace
{
	template <class T>
	bool ParseNumber(std::string_view a_str, T& a_out, int a_base = 10)
	{
		if constexpr (std::is_floating_point_v<T>) {
			const auto [ptr, ec] = std::from_chars(a_str.data(), a_str.data() + a_str.size(), a_out);
			return ec == std::errc{} && ptr == a_str.data() + a_str.size();
		} else {
			if (a_base == 16 && (a_str.starts_with("0x") || a_str.starts_with("0X"))) {
				a_str.remove_prefix(2);
			}
			const auto [ptr, ec] = std::from_chars(a_str.data(), a_str.data() + a_str.size(), a_out, a_base);
			return ec == std::errc{} && ptr == a_str.data() + a_str.size();
		}
	}

	std::optional<std::string> ReadFile(std::string_view a_path)
	{
		std::ifstream file{ std::string(a_path), std::ios::binary };
		if (!file) {
			return std::nullopt;
		}
		std::stringstream text;
		text << file.rdbuf();
		return text.str();
	}

	const char* VerdictName(Protocol::HitVerdict a_verdict)
	{
		switch (a_verdict) {
		case Protocol::HitVerdict::kApplied:
			return "applied";
		case Protocol::HitVerdict::kNobody:
			return "nobody";
		case Protocol::HitVerdict::kYours:
			return "yours";
		case Protocol::HitVerdict::kDead:
			return "dead";
		case Protocol::HitVerdict::kNotHere:
			return "nothere";
		case Protocol::HitVerdict::kBusy:
			return "busy";
		}
		return "?";
	}

	// Whether an action needs the bot to be in the session (it sends something); the others change how it moves, and run
	// whether or not it is in.
	bool NeedsSession(BotScript::Verb a_verb)
	{
		using V = BotScript::Verb;
		switch (a_verb) {
		case V::kMount:
		case V::kDismount:
		case V::kHit:
		case V::kHitPlayer:
		case V::kClaim:
		case V::kRelease:
		case V::kTalk:
		case V::kUntalk:
		case V::kUse:
		case V::kSpawn:
		case V::kDespawn:
		case V::kDrop:
		case V::kDown:
		case V::kUp:
		case V::kDoor:
		case V::kWeather:
		case V::kShoot:
		case V::kSwing:
		case V::kSit:
		case V::kGetUp:
		case V::kSay:
		case V::kFailQuest:
		case V::kLeave:
			return true;
		default:
			return false;
		}
	}
}

int main(int argc, char* argv[])
{
	std::string   server = "127.0.0.1";
	std::string   name = "Bot";
	std::string   password;
	std::uint32_t cell = 0;
	std::uint32_t worldspace = 0x3C;  // Tamriel
	std::uint32_t contentHash = 0;
	std::uint64_t identity = 0;
	float         cx = 0, cy = 0, cz = 0, radius = 300, walkSpeed = 150;
	int           seconds = 0;  // 0 = run until killed

	std::vector<BotScript::Action> actions;
	std::vector<Replay::Sample>    replay;
	bool                           replayLoop = false;
	bool                           replayOffset = false;
	std::string                    recordPath;
	std::uint32_t                  recordPlayer = 0;  // 0: the first other player heard
	bool                           relative = false;  // --relative 1: the actions' points are offsets from --x --y --z
	bool                           live = false;      // --live 1: script lines from standard input too

	if (argc % 2 == 0) {
		std::cerr << "missing value for " << argv[argc - 1] << '\n';
		return 2;
	}
	for (int i = 1; i + 1 < argc; i += 2) {
		const std::string_view key = argv[i];
		const std::string_view value = argv[i + 1];
		bool                   ok = true;
		if (key == "--server") {
			server = value;
		} else if (key == "--name") {
			name = value;
		} else if (key == "--password") {
			password = value;
		} else if (key == "--cell") {
			ok = ParseNumber(value, cell, 16);
		} else if (key == "--worldspace") {
			ok = ParseNumber(value, worldspace, 16);
		} else if (key == "--content-hash") {
			ok = ParseNumber(value, contentHash, 16);
		} else if (key == "--identity") {
			ok = ParseNumber(value, identity, 16);
		} else if (key == "--x") {
			ok = ParseNumber(value, cx);
		} else if (key == "--y") {
			ok = ParseNumber(value, cy);
		} else if (key == "--z") {
			ok = ParseNumber(value, cz);
		} else if (key == "--radius") {
			ok = ParseNumber(value, radius) && radius >= 0.0f;
		} else if (key == "--speed") {
			ok = ParseNumber(value, walkSpeed) && walkSpeed >= 0.0f;
		} else if (key == "--seconds") {
			ok = ParseNumber(value, seconds) && seconds >= 0;
		} else if (key == "--script") {
			const auto text = ReadFile(value);
			auto       parsed = text ? BotScript::Parse(*text) : BotScript::Parsed{ {}, "can't be read" };
			if (!parsed.error.empty()) {
				std::cerr << "script " << value << ": " << parsed.error << '\n';
				return 2;
			}
			actions.insert(actions.end(), parsed.actions.begin(), parsed.actions.end());
		} else if (key == "--replay") {
			const auto text = ReadFile(value);
			auto       parsed = text ? Replay::Parse(*text) : Replay::Parsed{ {}, "can't be read" };
			if (!parsed.error.empty()) {
				std::cerr << "replay " << value << ": " << parsed.error << '\n';
				return 2;
			}
			replay = std::move(parsed.samples);
		} else if (key == "--replay-loop") {
			replayLoop = value == "1";
		} else if (key == "--replay-offset") {
			replayOffset = value == "1";
		} else if (key == "--record") {
			recordPath = value;
		} else if (key == "--relative") {
			ok = value == "0" || value == "1";
			relative = value == "1";
		} else if (key == "--live") {
			ok = value == "0" || value == "1";
			live = value == "1";
		} else if (key == "--record-player") {
			ok = ParseNumber(value, recordPlayer) && recordPlayer != 0;
		} else {
			ok = BotScript::FromFlag(key, value, actions) == BotScript::FlagResult::kAdded;
		}
		if (!ok) {
			std::cerr << "bad argument: " << key << ' ' << value << '\n';
			return 2;
		}
	}
	BotScript::Sort(actions);
	if (relative) {
		BotScript::Offset(actions, { cx, cy, cz });
	}
	// A bot that comes back is the same player again only with an identity.
	const bool rejoins = live || std::ranges::any_of(actions, [](const BotScript::Action& a_action) { return a_action.verb == BotScript::Verb::kRejoin; });
	if (rejoins && identity == 0) {
		identity = std::random_device{}() | (std::uint64_t{ std::random_device{}() } << 32) | 1;
		std::cout << "identity " << std::hex << identity << std::dec << " (made up: it rejoins)" << std::endl;
	}

	std::ofstream record;
	if (!recordPath.empty()) {
		record.open(recordPath, std::ios::trunc);
		if (!record) {
			std::cerr << "record " << recordPath << ": can't be written\n";
			return 2;
		}
		record << "# SkyrimCoopBot --record: <ms> <x> <y> <z> <heading> <speed> <flags hex> <direction> <pitch> (bot/Replay.h)\n";
	}

	if (!Net::Initialize()) {
		std::cerr << "ENet initialization failed\n";
		return 1;
	}
	ENetAddress address{};
	if (!Net::ResolveAddress(server, Protocol::DEFAULT_PORT, address)) {
		std::cerr << "cannot resolve the server's address\n";
		Net::Shutdown();
		return 1;
	}
	const auto host = enet_host_create(nullptr, 1, Protocol::CHANNEL_COUNT, 0, 0);
	auto       peer = host ? enet_host_connect(host, &address, Protocol::CHANNEL_COUNT, 0) : nullptr;
	if (!peer) {
		std::cerr << "could not create the connection\n";
		if (host) {
			enet_host_destroy(host);
		}
		Net::Shutdown();
		return 1;
	}

	using Clock = std::chrono::steady_clock;
	const auto    started = Clock::now();
	auto          nextState = started;
	auto          nextBeat = started;
	auto          nextTalk = started;
	auto          lastStep = started;
	bool          welcomed = false;
	bool          everWelcomed = false;
	bool          leaving = false;  // a leave asked: its disconnect is ours, not the server's
	bool          left = false;     // out of the session until a rejoin
	std::uint32_t playerId = 0;
	int           result = 0;
	bool          done = false;
	std::uint32_t sequence = 0;
	std::uint32_t beats = 0;
	std::uint32_t acks = 0;
	std::uint32_t statesHeard = 0;

	// What the script set going
	BotMotion::Walker walker;
	walker.speed = walkSpeed;
	walker.Circle({ cx, cy, cz }, radius);
	std::optional<Clock::time_point> scriptFrom;  // the first welcome
	std::size_t                      nextAction = 0;
	bool                             sneaking = false, sprinting = false, drawn = false, swimming = false, under = false;
	std::optional<float>             facing;  // face: the heading it keeps (radians); none: the way it goes
	float                            depth = 0;
	std::uint32_t                    mount = 0;
	std::uint32_t                    mountOwner = 0;  // whose game made it (0: a placed one)
	Protocol::Sit                    sat;          // the furniture it sits in (sat.on)
	std::uint32_t                    lineSeq = 0;  // Line::seq
	std::set<std::uint32_t>          talking;
	std::set<std::uint32_t>          watched;  // NPCs it named: their owners are printed
	std::uint32_t                    hitSeq = 0, playerHitSeq = 0, useSeq = 0;
	const std::uint32_t              run = std::random_device{}() | 1;  // PlayerHits::run: this run's own number
	bool                             replayToldDone = false;
	// spawn: the NPCs its game made, each an id of its own (FF as a game's are, never used twice) and its base
	std::map<std::uint32_t, std::uint32_t> spawns;
	std::uint32_t                          nextSpawn = 0xFF000800;
	std::uint32_t                          spawnSequence = 0;
	// drop: the drops offered and not yet said to lie there, by nonce; takedrops, help
	std::set<std::uint64_t> offeredDrops;
	std::uint64_t           nextNonce = (std::uint64_t{ run } << 32) | 1;
	bool                    takesDrops = false;
	bool                    helps = false;
	bool                    isDown = false;
	auto                    nextDown = started;
	// --live: lines read on a thread of their own, run in the loop
	std::mutex              liveLock;
	std::deque<std::string> liveLines;
	bool                    liveEnded = false;
	if (live) {
		std::thread([&] {
			for (std::string line; std::getline(std::cin, line);) {
				std::scoped_lock lock{ liveLock };
				liveLines.push_back(std::move(line));
			}
			std::scoped_lock lock{ liveLock };
			liveEnded = true;
		}).detach();
	}
	// --record
	std::optional<std::uint32_t> recordFirstMs;
	std::uint32_t                recordLastSeq = 0;
	std::uint32_t                recordSpace = 0xFFFFFFFF;
	std::uint32_t                recorded = 0;

	const auto sinceScript = [&](Clock::time_point a_now) {
		return scriptFrom ? std::chrono::duration<double>(a_now - *scriptFrom).count() : 0.0;
	};
	const auto key = [](std::uint32_t a_ref) { return Protocol::NpcKey{ a_ref, 0 }; };

	// One action, now. False: not yet (it needs the session, and the bot is not in it).
	const auto perform = [&](const BotScript::Action& a_action, Clock::time_point a_now) -> bool {
		using V = BotScript::Verb;
		if (NeedsSession(a_action.verb) && !welcomed) {
			return false;
		}
		if (a_action.verb == V::kRejoin && !left) {
			return leaving || !welcomed ? false : true;  // in already: nothing to do
		}
		std::cout << std::format("t={:.2f} do {}", sinceScript(a_now), a_action.text) << std::endl;
		switch (a_action.verb) {
		case V::kAt:
			walker.Put(a_action.points.front(), a_action.value);
			break;
		case V::kPath:
			if (a_action.ms == 0) {
				walker.Put(a_action.points.front(), 0);  // from the start: it begins there, not on the way there from its circle
			}
			[[fallthrough]];
		case V::kGoto:
			walker.Walk(a_action.points, false);
			break;
		case V::kLoop:
			walker.Walk(a_action.points, true);
			break;
		case V::kCircle:
			walker.CircleHere(a_action.value);
			break;
		case V::kStand:
			walker.mode = BotMotion::Mode::kStand;
			break;
		case V::kSpeed:
			walker.speed = a_action.value;
			break;
		case V::kFace:
			facing = a_action.on ? std::optional{ a_action.value * std::numbers::pi_v<float> / 180.0f } : std::nullopt;
			break;
		case V::kSneak:
			sneaking = a_action.on;
			break;
		case V::kSprint:
			sprinting = a_action.on;
			break;
		case V::kDraw:
			drawn = a_action.on;
			break;
		case V::kJump:
			walker.Jump(a_action.value);
			break;
		case V::kJumpEvery:
			walker.jumpEvery = a_action.value;
			walker.sinceJump = 0;
			break;
		case V::kSwim:
			swimming = a_action.on;
			under = a_action.under;
			break;
		case V::kDepth:
			depth = a_action.value;
			break;
		case V::kMount:
		case V::kDismount:
			{
				const auto what = a_action.verb == V::kMount ? a_action.ref : mount;
				mountOwner = a_action.verb == V::kMount ? a_action.item : mountOwner;
				if (what == 0) {
					std::cout << "dismount: not mounted" << std::endl;
					break;
				}
				Protocol::Rides rides;
				rides.rides.push_back({ .player = playerId, .rider = {}, .mount = { what, mountOwner }, .on = a_action.verb == V::kMount });
				Net::Send(peer, Protocol::Encode(rides), true);
				mount = a_action.verb == V::kMount ? what : 0;
				watched.insert(what);
			}
			break;
		case V::kHit:
			{
				Protocol::NpcHits hits;
				hits.hits.push_back({ .key = key(a_action.ref), .seq = ++hitSeq, .share = 0.0f, .flags = a_action.flags, .points = a_action.value });
				Net::Send(peer, Protocol::Encode(hits), true);
				watched.insert(a_action.ref);
			}
			break;
		case V::kHitPlayer:
			{
				Protocol::PlayerHits hits{ .victim = a_action.player, .run = run };
				hits.hits.push_back({ .seq = ++playerHitSeq, .attacker = key(a_action.ref), .item = a_action.item, .index = a_action.index, .magnitude = a_action.value });
				Net::Send(peer, Protocol::Encode(hits), true);
				watched.insert(a_action.ref);
			}
			break;
		case V::kClaim:
		case V::kRelease:
			{
				Protocol::NpcClaims claims;
				claims.claims.push_back({ key(a_action.ref), a_action.verb == V::kRelease ? Protocol::ClaimWhy::kRelease : static_cast<Protocol::ClaimWhy>(a_action.flags) });
				Net::Send(peer, Protocol::Encode(claims), true);
				watched.insert(a_action.ref);
			}
			break;
		case V::kTalk:
			talking.insert(a_action.ref);
			watched.insert(a_action.ref);
			Net::Send(peer, Protocol::Encode(Protocol::Talk{ a_action.ref, true }), true);
			break;
		case V::kUntalk:
			talking.erase(a_action.ref);
			Net::Send(peer, Protocol::Encode(Protocol::Talk{ a_action.ref, false }), true);
			break;
		case V::kUse:
			Net::Send(peer, Protocol::Encode(Protocol::Activation{ .refId = a_action.ref, .seq = ++useSeq }), true);
			break;
		case V::kPlace:
			cell = a_action.ref;
			worldspace = a_action.item;
			walker.Put(a_action.points.front(), 0);
			break;
		case V::kSpawn:
			{
				const auto id = nextSpawn++;
				spawns[id] = a_action.ref;
				Protocol::NpcClaims claims;
				claims.claims.push_back({ { id, playerId }, Protocol::ClaimWhy::kHave });
				Net::Send(peer, Protocol::Encode(claims), true);
				std::cout << std::format("spawned {:08X} of {:08X}", id, a_action.ref) << std::endl;
			}
			break;
		case V::kDespawn:
			{
				Protocol::NpcClaims claims;
				for (const auto& [id, base] : spawns) {
					claims.claims.push_back({ { id, playerId }, Protocol::ClaimWhy::kGone });
				}
				if (!claims.claims.empty()) {
					Net::Send(peer, Protocol::Encode(claims), true);
				}
				spawns.clear();
			}
			break;
		case V::kDrop:
			{
				Protocol::DroppedItem drop;
				drop.nonce = nextNonce++;
				drop.base = a_action.ref;
				drop.count = a_action.count;
				drop.cell = cell;
				drop.worldspace = cell ? 0 : worldspace;
				drop.x = walker.at.x;
				drop.y = walker.at.y;
				drop.z = walker.at.z;
				offeredDrops.insert(drop.nonce);
				Net::Send(peer, Protocol::Encode(drop, Protocol::MessageType::kReportDrop), true);
			}
			break;
		case V::kTakeDrops:
			takesDrops = a_action.on;
			break;
		case V::kHelp:
			helps = a_action.on;
			break;
		case V::kDown:
		case V::kUp:
			isDown = a_action.verb == V::kDown;
			nextDown = a_now + std::chrono::seconds(5);
			Net::Send(peer, Protocol::Encode(Protocol::Downed{ .state = static_cast<std::uint8_t>(isDown ? 1 : 0), .secondsLeft = static_cast<std::uint16_t>(isDown ? 45 : 0) }), true);
			break;
		case V::kDoor:
			Net::Send(peer, Protocol::Encode(Protocol::RefState{ .refId = a_action.ref, .open = a_action.on ? Protocol::RefState::kYes : Protocol::RefState::kNo }), true);
			break;
		case V::kWeather:
			Net::Send(peer, Protocol::Encode(Protocol::WeatherAsk{ .worldspace = worldspace, .weather = a_action.ref, .release = a_action.ref == 0 }), true);
			break;
		case V::kShoot:
			{
				Protocol::Shots shots;
				for (std::uint32_t i = 0; i < a_action.count; ++i) {
					// from its shoulder, a little ahead of it and a little up, a degree apart
					const float way = (facing ? *facing : walker.heading) + static_cast<float>(i) * 0.02f;
					shots.shots.push_back({ .player = playerId,
						.sentMs = Protocol::SentMs(a_now),
						.projectile = a_action.ref,
						.weapon = a_action.item,
						.ammo = a_action.ammo,
						.kind = Protocol::ShotKind::kArrow,
						.x = walker.at.x + 40.0f * std::sin(way),
						.y = walker.at.y + 40.0f * std::cos(way),
						.z = walker.at.z + 110.0f,
						.pitch = -0.15f,
						.heading = way });
				}
				Net::Send(peer, Protocol::Encode(shots), true);
			}
			break;
		case V::kSwing:
			{
				Protocol::PlayerActions swing;
				swing.actions.push_back({ .sentMs = Protocol::SentMs(a_now), .event = "attackStart" });
				Net::Send(peer, Protocol::Encode(swing), true);
			}
			break;
		case V::kSit:
		case V::kGetUp:
			{
				if (a_action.verb == V::kSit) {
					sat = { .player = playerId, .rider = {}, .furniture = a_action.ref, .base = a_action.item, .x = walker.at.x, .y = walker.at.y, .z = walker.at.z, .on = true };
				} else if (!sat.on) {
					std::cout << "getup: not sitting" << std::endl;
					break;
				} else {
					// An end names its player only.
					sat = { .player = playerId, .on = false };
				}
				Protocol::Sits sits;
				sits.sits.push_back(sat);
				Net::Send(peer, Protocol::Encode(sits), true);
			}
			break;
		case V::kSay:
			{
				Protocol::Line line;
				line.speaker = a_action.ref;
				line.seq = ++lineSeq;
				line.text = a_action.said;
				Net::Send(peer, Protocol::Encode(line), true);
			}
			break;
		case V::kFailQuest:
			for (const auto& packet : Protocol::Batches({ { a_action.ref, Protocol::QuestEntry::kFailed, 0, 0 } }, Protocol::MessageType::kQuests)) {
				Net::Send(peer, packet, true);
			}
			break;
		case V::kLeave:
			leaving = true;
			enet_peer_disconnect(peer, 0);
			break;
		case V::kRejoin:
			left = false;
			peer = enet_host_connect(host, &address, Protocol::CHANNEL_COUNT, 0);
			if (!peer) {
				std::cerr << "could not create the connection again\n";
				result = 1;
				done = true;
			}
			break;
		case V::kQuit:
			done = true;
			break;
		}
		return true;
	};

	while (!done) {
		const auto now = Clock::now();
		if (seconds > 0 && now - started >= std::chrono::seconds(seconds)) {
			break;
		}

		ENetEvent event;
		while (!done && enet_host_service(host, &event, 5) > 0) {
			switch (event.type) {
			case ENET_EVENT_TYPE_CONNECT:
				Net::Send(peer, Protocol::Encode(Protocol::Hello{ .contentHash = contentHash, .name = name, .password = password, .identity = identity }), true);
				break;
			case ENET_EVENT_TYPE_RECEIVE:
				{
					const std::span<const std::uint8_t> data{ event.packet->data, event.packet->dataLength };
					switch (Protocol::PeekType(data).value_or(Protocol::MessageType{})) {
					case Protocol::MessageType::kWelcome:
						if (const auto msg = Protocol::DecodeWelcome(data)) {
							welcomed = true;
							everWelcomed = true;
							playerId = msg->playerId;
							if (!scriptFrom) {
								scriptFrom = Clock::now();
							}
							std::cout << "welcomed as player " << msg->playerId << (msg->hostId ? " (a host is in the session)" : "") << std::endl;
							// A stand-in is only placed once its player's looks are known (SpaceRules::Judge), so the bot says some as
							// a game does: a Nord man in iron with an iron sword, all of Skyrim.esm (index 00 in any load order).
							Protocol::PlayerLooks looks;
							looks.race = 0x00013746;
							looks.weight = 50.0f;
							looks.worn = { 0x00012E46, 0x00012E49, 0x00012E4B };
							looks.right = 0x00012EB7;
							Net::Send(peer, Protocol::Encode(looks), true);
						}
						break;
					case Protocol::MessageType::kReject:
						if (const auto msg = Protocol::DecodeReject(data)) {
							std::cout << "rejected: " << msg->reason << std::endl;
						}
						result = 3;
						done = true;
						break;
					case Protocol::MessageType::kPlayerJoined:
						if (const auto msg = Protocol::DecodePlayerJoined(data)) {
							std::cout << "player " << msg->playerId << " is here" << std::endl;
						}
						break;
					case Protocol::MessageType::kPlayerLeft:
						if (const auto msg = Protocol::DecodePlayerLeft(data)) {
							std::cout << "player " << msg->playerId << " left" << std::endl;
						}
						break;
					case Protocol::MessageType::kRemoteState:
						if (const auto msg = Protocol::DecodeRemoteState(data)) {
							++statesHeard;
							if (record.is_open() && (recordPlayer == 0 || recordPlayer == msg->playerId) && msg->state.sequence > recordLastSeq) {
								if (recordPlayer == 0) {
									recordPlayer = msg->playerId;
									std::cout << "recording player " << recordPlayer << " to " << recordPath << std::endl;
								}
								const auto& s = msg->state;
								recordLastSeq = s.sequence;
								const auto sent = s.sentMs ? s.sentMs : Protocol::SentMs(Clock::now());
								if (!recordFirstMs) {
									recordFirstMs = sent;
								}
								if (const auto space = s.cell ? s.cell : s.worldspace; space != recordSpace) {
									recordSpace = space;
									record << std::format("# player {} cell {:08X} worldspace {:08X}\n", msg->playerId, s.cell, s.worldspace);
								}
								record << Replay::Format({ .ms = Replay::Since(*recordFirstMs, sent),
												  .x = s.x,
												  .y = s.y,
												  .z = s.z,
												  .headingDeg = s.heading * 180.0f / std::numbers::pi_v<float>,
												  .speed = s.speed,
												  .flags = s.flags,
												  .direction = s.direction,
												  .pitchDeg = static_cast<float>(s.pitch) })
									   << '\n';
								record.flush();  // a bot stopped by the runner keeps what it heard
								++recorded;
							}
						}
						break;
					case Protocol::MessageType::kHeartbeatAck:
						acks += Protocol::DecodeHeartbeat(data).has_value();
						break;
					case Protocol::MessageType::kNpcOwners:
						if (const auto msg = Protocol::DecodeNpcOwners(data)) {
							for (const auto& owner : msg->owners) {
								if (watched.contains(owner.key.id) && owner.key.spawner == 0) {
									std::cout << std::format("owner {:08X} player {}{}", owner.key.id, owner.owner, owner.owner == playerId ? " (ours)" : "") << std::endl;
								}
							}
						}
						break;
					case Protocol::MessageType::kTalkAnswer:
						if (const auto msg = Protocol::DecodeTalkAnswer(data)) {
							std::cout << std::format("talk {:08X} holder {} ({})", msg->ref, msg->holderId, msg->holderId == playerId ? "ours" : "busy") << std::endl;
						}
						break;
					case Protocol::MessageType::kNpcHitAnswers:
						if (const auto msg = Protocol::DecodeNpcHitAnswers(data)) {
							for (const auto& answer : msg->answers) {
								std::cout << std::format("hit {:08X} seq {} {} share {:.3f}", answer.key.id, answer.seq, VerdictName(answer.verdict), answer.share) << std::endl;
							}
						}
						break;
					case Protocol::MessageType::kRides:
						if (const auto msg = Protocol::DecodeRides(data)) {
							for (const auto& ride : msg->rides) {
								if (ride.player != 0 && ride.player != playerId) {
									std::cout << std::format("ride player {} {} {:08X}", ride.player, ride.on ? "on" : "off", ride.mount.id) << std::endl;
								}
							}
						}
						break;
					case Protocol::MessageType::kDropPlaced:
						if (const auto msg = Protocol::DecodeDroppedItem(data)) {
							if (msg->ownerId != playerId) {
								if (takesDrops && msg->dropId != 0) {
									Net::Send(peer, Protocol::Encode(Protocol::ClaimDrop{ .dropId = msg->dropId, .op = Protocol::DropClaim::kTake, .nonce = 1 }), true);
								}
							} else if (offeredDrops.erase(msg->nonce) != 0) {
								if (msg->dropId != 0) {  // the offer: the item is out of its world, so it lies there for the others
									Net::Send(peer, Protocol::Encode(Protocol::ClaimDrop{ .dropId = msg->dropId, .op = Protocol::DropClaim::kPlaced }), true);
								}
								std::cout << (msg->dropId != 0 ? std::format("drop {} of {:08X} lies", msg->dropId, msg->base) : std::string{ "drop refused" }) << std::endl;
							}
						}
						break;
					case Protocol::MessageType::kDropGone:
						if (const auto msg = Protocol::DecodeDropGone(data)) {
							std::cout << std::format("drop {} gone to player {}{}", msg->dropId, msg->takerId, msg->takerId == playerId ? " (ours)" : "") << std::endl;
						}
						break;
					case Protocol::MessageType::kDowned:
						if (const auto msg = Protocol::DecodeDowned(data)) {
							std::cout << std::format("player {} is {}", msg->player, msg->state == 0 ? "up" : msg->state == 1 ? "down" : "getting up") << std::endl;
							if (helps && msg->state == 1 && msg->player != playerId) {
								Net::Send(peer, Protocol::Encode(Protocol::HelpUp{ msg->player }), true);
							}
						}
						break;
					case Protocol::MessageType::kRemoteRefState:
						if (const auto msg = Protocol::DecodeRefState(data)) {
							std::cout << std::format("door {:08X} open {} by player {}", msg->refId, msg->open, msg->playerId) << std::endl;
						}
						break;
					case Protocol::MessageType::kPlayerHits:
						if (const auto msg = Protocol::DecodePlayerHits(data)) {
							for (const auto& hit : msg->hits) {
								std::cout << std::format("hit by player {} npc {:08X} item {:08X} magnitude {:.1f}", msg->sender, hit.attacker.id, hit.item, hit.magnitude) << std::endl;
							}
						}
						break;
					default:
						break;
					}
					enet_packet_destroy(event.packet);
				}
				break;
			case ENET_EVENT_TYPE_DISCONNECT:
				welcomed = false;
				if (leaving) {
					std::cout << "left the session" << std::endl;
					leaving = false;
					left = true;
					peer = nullptr;
					talking.clear();
					mount = 0;
					spawns.clear();
					offeredDrops.clear();
					isDown = false;
				} else {
					if (result == 0) {
						std::cout << "disconnected by the server" << std::endl;
						result = 4;
					}
					done = true;
				}
				break;
			default:
				break;
			}
		}
		if (done) {
			continue;
		}

		// The script's actions whose time has come, in order: one that waits for the session holds the rest back.
		if (scriptFrom) {
			const auto ms = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(now - *scriptFrom).count());
			while (!done && nextAction < actions.size() && actions[nextAction].ms <= ms && perform(actions[nextAction], now)) {
				++nextAction;
			}
		}

		// The live lines, in order: one that waits for the session (after a rejoin) holds the rest back.
		if (live) {
			while (!done) {
				std::string line;
				{
					std::scoped_lock lock{ liveLock };
					if (liveLines.empty()) {
						done = liveEnded;
						break;
					}
					line = liveLines.front();
				}
				std::string why;
				const auto  words = Replay::detail::Words(line);
				const auto  action = words.empty() ? std::nullopt : BotScript::ParseAction(words, why);
				if (!action && !words.empty()) {
					std::cout << "refused '" << line << "': " << why << std::endl;
				}
				if (action && !perform(*action, now)) {
					break;
				}
				std::scoped_lock lock{ liveLock };
				liveLines.pop_front();
			}
			if (done) {
				continue;
			}
		}

		const float dt = std::chrono::duration<float>(now - lastStep).count();
		lastStep = now;
		walker.Step(dt);

		if (!welcomed) {
			continue;
		}

		// Twenty states a second: where the walker is (or the recording's sample), and how it moves.
		if (now >= nextState) {
			nextState = now + std::chrono::milliseconds(50);
			Protocol::PlayerState state;
			state.sequence = ++sequence;
			state.cell = cell;
			state.worldspace = cell ? 0 : worldspace;
			state.sentMs = Protocol::SentMs(now);
			if (!replay.empty()) {
				const auto playedMs = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(now - *scriptFrom).count());
				const auto s = *Replay::At(replay, playedMs, replayLoop);
				const auto& first = replay.front();
				state.x = replayOffset ? cx + (s.x - first.x) : s.x;
				state.y = replayOffset ? cy + (s.y - first.y) : s.y;
				state.z = replayOffset ? cz + (s.z - first.z) : s.z;
				state.heading = s.headingDeg * std::numbers::pi_v<float> / 180.0f;
				state.speed = s.speed;
				state.flags = s.flags;
				state.direction = s.direction;
				state.pitch = Protocol::PackPitch(s.pitchDeg);
				if (!replayToldDone && Replay::Done(replay, playedMs, replayLoop)) {
					replayToldDone = true;
					std::cout << "replay done: " << replay.size() << " samples over " << replay.back().ms << " ms" << std::endl;
				}
			} else {
				state.x = walker.at.x;
				state.y = walker.at.y;
				state.z = walker.at.z + walker.Rise() - (swimming ? depth : 0.0f);
				state.heading = facing ? *facing : walker.heading;
				state.speed = walker.moved;
				// The way it goes against the way it faces: 0 ahead, 64 right, 128 back, 192 left (a strafe, a backpedal).
				state.direction = facing && walker.moved > 0.0f ? Protocol::PackDirection((walker.heading - *facing) / (2.0f * std::numbers::pi_v<float>)) : std::uint8_t{ 0 };
				std::uint8_t flags = Protocol::kNone;
				flags |= sneaking ? Protocol::kSneaking : 0;
				flags |= sprinting ? Protocol::kSprinting : 0;
				flags |= drawn ? Protocol::kWeaponDrawn : 0;
				flags |= walker.InAir() ? Protocol::kJumping : 0;
				flags |= swimming ? Protocol::kSwimming : 0;
				flags |= swimming && under ? Protocol::kUnderwater : 0;
				flags |= mount ? Protocol::kMounted : 0;
				state.flags = flags;
			}
			Net::Send(peer, Protocol::Encode(state), false);
			// Its spawns stand beside it, on foot, in a row.
			if (!spawns.empty()) {
				Protocol::NpcStates states;
				++spawnSequence;
				float beside = 0.0f;
				for (const auto& [id, base] : spawns) {
					auto at = state;
					at.sequence = spawnSequence;
					at.flags = Protocol::kNone;
					beside += 90.0f;
					at.x += beside;
					states.npcs.push_back({ .key = { id, playerId }, .base = base, .state = at });
				}
				Net::Send(peer, Protocol::Encode(states), false);
			}
		}
		// A down goes on: said again every 5 s while it waits, as a game does.
		if (isDown && now >= nextDown) {
			nextDown = now + std::chrono::seconds(5);
			Net::Send(peer, Protocol::Encode(Protocol::Downed{ .state = 1, .secondsLeft = 30 }), true);
		}
		// Talk goes on: said again every 2 s, as a game does while the conversation lasts.
		if (now >= nextTalk) {
			nextTalk = now + std::chrono::seconds(2);
			for (const auto ref : talking) {
				Net::Send(peer, Protocol::Encode(Protocol::Talk{ ref, true }), true);
			}
		}
		if (now >= nextBeat) {
			nextBeat = now + std::chrono::seconds(1);
			Net::Send(peer, Protocol::Encode(Protocol::Heartbeat{ ++beats }, Protocol::MessageType::kHeartbeat), false);
		}
	}

	if (peer && result == 0) {
		enet_peer_disconnect(peer, 0);
		enet_host_flush(host);
	}
	enet_host_destroy(host);
	Net::Shutdown();

	if (record.is_open()) {
		std::cout << "recorded " << recorded << " states" << (recordPlayer ? std::format(" of player {}", recordPlayer) : std::string{}) << std::endl;
	}
	if (!actions.empty()) {
		std::cout << "script: did " << nextAction << " of " << actions.size() << " actions" << std::endl;
	}
	std::cout << "heard " << statesHeard << " states of other players; " << acks << " of " << beats << " heartbeats answered" << std::endl;
	if (result == 0 && !everWelcomed) {
		std::cout << "never welcomed" << std::endl;
		result = 5;
	}
	if (live) {
		std::_Exit(result);  // the reading thread may still hold standard input, which a normal exit would wait for
	}
	return result;
}
