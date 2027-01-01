// Test client that pretends to be a player: connects to a server and, by default, walks in a circle. The fast lane's fake
// friend: it speaks the real protocol, and does what its flags or its script say at their times (bot/Script.h).
//
//   SkyrimCoopBot --server 127.0.0.1:7780 --name Bot --cell 0 --worldspace 0000003C
//                 --x 0 --y 0 --z 0 [--radius 300] [--speed 150] [--content-hash HEX] [--password X]
//                 [--identity HEX]  (sent in the hello; the server gives the same identity the same player id again. A bot
//                                    that leaves and rejoins makes one up when none is given)
//                 [--plugins A.esm,B.esp]  (its load order in the hello, for Compare mods)
//                 [--race HEX]      (joins as one of that race, with a plain face for it: a vampire, say; else a Nord)
//                 [--mirror 1]      (the first other player's body and face sent back as its own, whenever they change: their
//                                    game then shows them themselves. It joins with no looks, so no stand-in, till it has them)
//                 [--mirror once]   (their body and face as they are when it first hears them, kept; the verb mirror takes them anew)
//                                    What looks mods add to them (ModLooks.h) is sent back with it. A shape another game asks
//                                    the bot for is asked of the player it mirrors and passed on: the bot has no meshes.
//                                    --mirror-mods 0: not sent back till the verb mirror
//                                    --picture 1: with one picture on its skin, whatever theirs are
//                 [--mirror-player ID]  (that player, not the first other one heard: with several friends in the session)
//                 [--seconds N]     (leaves after N seconds; without it, runs until killed or a script's quit)
//
//   What it does (each flag is a line of a script at its time, bot/Script.h; times from its first welcome):
//                 [--script FILE]   (a timed action list: bot/Script.h says its verbs)
//                 [--at X,Y,Z] [--goto X,Y,Z] [--path X,Y,Z;X,Y,Z...] [--loop X,Y,Z;X,Y,Z...]  (stand, walk there, walk the
//                                    points once or round and round; at --speed, or --run 1)
//                 [--sneak 1] [--sneak-until SECONDS] [--sprint 1] [--draw 1] [--jump-every SECONDS] [--jump-at SECONDS] [--fall HEIGHT]
//                 [--face DEGREES|off]  (keeps facing there whichever way it goes: sideways is a strafe, back a backpedal)
//                 [--relative 1]    (the points above, and those of live lines, are offsets from --x --y --z)
//                 [--swim on|under] [--depth D]      (swimming, its head under; its z D below its path)
//                 [--mount HEX] [--dismount-at SECONDS]
//                 [--hit-npc HEX:POINTS[:power|sneak|bash|spell...]]   (hits that NPC: POINTS off its health in its runner's game)
//                 [--hit-player ID:ATTACKERHEX:ITEMHEX:MAGNITUDE[:INDEX]]  (an NPC the bot runs puts that effect on the player)
//                 [--heal-player SECONDS:ID:ITEMHEX:MAGNITUDE[:INDEX]]  (its own spell helps that player; ID 0: the first other)
//                 [--clock WORLDHEX:WEATHERHEX[:HOUR]]  (the session's clock and sky are its own, a friend's weather magic taken)
//                 [--ask-weather SECONDS:WORLDHEX:WEATHERHEX[:held|once]] [--end-weather-at SECONDS]  (its own weather magic)
//                 [--claim HEX[:have|fight|follower]] [--release HEX:SECONDS]  (runs that NPC; hands it over at SECONDS)
//                 [--watch HEX]     (says when that NPC, run by another game, walks, stands with its states still coming, is
//                                    heard of no more or jumps, and who runs it: bot/NpcWatch.h)
//                 [--take-npcs 1]   (asks for a watched NPC once nobody runs it, as a friend's game near it does, and has it
//                                    walk on the way it faced from where it was last heard of, until --release)
//                 [--menu FROM:TO]  (a menu that pauses its game is up between those seconds: kStatusInMenu)
//                 [--ready 1] [--opening SECONDS]    (ready in the waiting room of a new game together, and how long it
//                                    plays its own opening once that starts)
//                 [--talk HEX] [--use HEX] [--leave-at SECONDS] [--rejoin-at SECONDS]
//                 [--sit HEX:BASE] [--getup-at SECONDS]  (sits in that furniture, where the bot is: --at)
//                 [--say HEX:SECONDS:TEXT]  (a line of the NPC it talks with)  [--fail-quest HEX:SECONDS]  [--quest-stage HEX:STAGE:SECONDS]
//                 [--level N]       (its character's level, for catch-up XP)
//                 [--take-starts HEX]  (as the host: it starts what a friend's game started, and says it as its run; HEX: the
//                 quest that is a job, begun afresh each time, 0 for none)
//                 [--chat SECONDS:TEXT]  (types that line in the text chat)
//                 [--do SECONDS:VERB[:WORD...][;SECONDS:VERB...]]  (any lines of a script: a stagger, a knock, a down...)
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
// before --seconds ran out, 6 an action of the script was refused (a getup with nothing to get up from).

#include "JoinProof.h"
#include "ModLooks.h"
#include "Motion.h"
#include "Name.h"
#include "Net.h"
#include "NpcWatch.h"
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
#include <unordered_map>
#include <type_traits>
#include <utility>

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
		case V::kLevel:
		case V::kEarnXp:
		case V::kRace:
		case V::kMirror:
		case V::kWear:
		case V::kHold:
		case V::kMount:
		case V::kDismount:
		case V::kHorse:
		case V::kHit:
		case V::kHitPlayer:
		case V::kHealPlayer:
		case V::kCast:
		case V::kMind:
		case V::kAskWeather:
		case V::kEndWeather:
		case V::kClaim:
		case V::kRelease:
		case V::kDied:
		case V::kLayAs:
		case V::kKeep:
		case V::kFollower:
		case V::kDismiss:
		case V::kTalk:
		case V::kUntalk:
		case V::kUse:
		case V::kSpawn:
		case V::kDespawn:
		case V::kAlly:
		case V::kCrime:
		case V::kRespawn:
		case V::kGive:
		case V::kDrop:
		case V::kPickUp:
		case V::kHelpAll:
		case V::kHealsBack:
		case V::kDoor:
		case V::kShoot:
		case V::kCastAt:
		case V::kSwing:
		case V::kTrap:
		case V::kAltar:
		case V::kAskAltars:
		case V::kRollLevel:
		case V::kRolled:
		case V::kTrigger:
		case V::kPiece:
		case V::kTake:
		case V::kPut:
		case V::kSit:
		case V::kSay:
		case V::kChat:
		case V::kPing:
		case V::kPingWord:
		case V::kHouse:
		case V::kWaypoint:
		case V::kNoWaypoint:
		case V::kFailQuest:
		case V::kEndQuest:
		case V::kQuestStage:
		case V::kQuestGift:
		case V::kQuestStart:
		case V::kQuestRun:
		case V::kQuestLooks:
		case V::kSide:
		case V::kSideRows:
		case V::kSideAsk:
		case V::kAct:
		case V::kReact:
		case V::kHover:
		case V::kNpcRace:
		case V::kRaise:
		case V::kFell:
		case V::kChanged:
		case V::kScene:
		case V::kSceneOver:
		case V::kSceneSilent:
		case V::kGuard:
		case V::kMark:
		case V::kKillMove:
		case V::kFinish:
		case V::kKnock:
		case V::kGetUp:
		case V::kDown:
		case V::kHelp:
		case V::kBring:
		case V::kRules:
		case V::kDuel:
		case V::kBlows:
		case V::kSneakSelf:
		case V::kSeen:
		case V::kAllies:
		case V::kLeave:
		case V::kLose:
		case V::kReady:
		case V::kApart:
		case V::kCart:
		case V::kRoom:
		case V::kStart:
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
	std::uint32_t race = 0x00013746;  // a Nord
	bool          faceSaid = false;   // it says a face for its race too: only one given a race does
	bool          mirror = false;     // it looks as another player does (--mirror 1, once)
	bool          mirrorMods = true;  // --mirror-mods 0: what looks mods add is heard and not sent back
	bool          picture = false;    // --picture 1: a picture of its own on its skin, in place of the mirrored one's
	bool          mirrorOnce = false; // as they were when first heard, till the verb mirror
	std::uint32_t mirrored = 0;       // that player's id (0: the first other one heard)
	std::optional<Protocol::PlayerLooks> heardLooks;  // theirs now
	std::optional<Protocol::PlayerFace>  heardFace;
	std::optional<std::pair<std::uint32_t, std::uint32_t>> hands;  // hold: its right and left hand, instead of the sword
	std::optional<std::vector<Protocol::Worn>> worn;   // wear: what it has on instead of what it came in
	bool                                      wearsTheirs = false;  // wear theirs: what the player it mirrors wears
	std::map<ModLooks::Kind, ModLooks::Shared>     heardMods;       // what looks mods add to them, by its kind, whole
	std::map<std::pair<std::uint32_t, ModLooks::Kind>, ModLooks::Assembler> modsIn;  // as it comes, by whom from
	ModLooks::Outbox                          modsOut;
	std::map<std::uint64_t, std::set<std::uint32_t>> shapeAsked;  // a shape's fingerprint: who asked the bot for it
	std::optional<Protocol::PlayerLooks> mirrorLooks;
	std::optional<Protocol::PlayerFace>  mirrorFace;
	std::uint32_t cell = 0;
	std::uint32_t worldspace = 0x3C;  // Tamriel
	std::uint32_t altarStamp = 0, altarAsks = 0;  // its player's changes to altars, and its asks for all of them
	std::uint64_t altarSession = 0;
	std::unordered_map<std::uint32_t, std::vector<Protocol::AltarThing>> altarWords;  // what lies on each, as last heard
	std::uint32_t contentHash = 0;
	std::uint64_t identity = 0;
	std::vector<std::string> plugins;
	std::optional<std::uint32_t> takeStarts;  // the job
	std::uint32_t runNumber = 0;
	float         cx = 0, cy = 0, cz = 0, radius = 300, walkSpeed = 150;
	int           seconds = 0;  // 0 = run until killed

	std::vector<BotScript::Action> actions;
	std::vector<Replay::Sample>    replay;
	bool                           replayLoop = false;
	bool                           replayOffset = false;
	std::string                    recordPath;
	std::uint32_t                  recordPlayer = 0;  // 0: the first other player heard
	bool                           relative = false;  // --relative 1: the actions' points are offsets from --x --y --z
	bool                           takeNpcs = false;  // --take-npcs 1
	double                         menuFrom = 0;      // --menu: seconds from its first welcome
	double                         menuTo = 0;
	std::map<std::uint32_t, NpcWatch::Watch> watches;  // --watch: the NPCs it says the movement of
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
		} else if (key == "--race") {
			ok = ParseNumber(value, race, 16) && race != 0;
			faceSaid = true;
		} else if (key == "--mirror") {
			mirror = value == "1" || value == "once";
			mirrorOnce = value == "once";
			ok = mirror || value == "0";
		} else if (key == "--mirror-mods") {
			ok = value == "0" || value == "1";
			mirrorMods = value == "1";
		} else if (key == "--picture") {
			ok = value == "0" || value == "1";
			picture = value == "1";
		} else if (key == "--mirror-player") {
			ok = ParseNumber(value, mirrored) && mirrored != 0;
		} else if (key == "--cell") {
			ok = ParseNumber(value, cell, 16);
		} else if (key == "--worldspace") {
			ok = ParseNumber(value, worldspace, 16);
		} else if (key == "--content-hash") {
			ok = ParseNumber(value, contentHash, 16);
		} else if (key == "--plugins") {
			// its load order, "A.esm,B.esp": a list of its own is let in beside any content hash
			for (std::string_view rest = value; !rest.empty();) {
				const auto comma = rest.find(',');
				plugins.emplace_back(rest.substr(0, comma));
				rest = comma == std::string_view::npos ? std::string_view{} : rest.substr(comma + 1);
			}
		} else if (key == "--identity") {
			ok = ParseNumber(value, identity, 16);
		} else if (key == "--take-starts") {
			ok = ParseNumber(value, takeStarts.emplace(), 16);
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
		} else if (key == "--watch") {
			std::uint32_t id = 0;
			ok = BotScript::detail::Hex(value, id) && id != 0;
			watches.try_emplace(id);
		} else if (key == "--menu") {
			const std::string_view text = value;
			const auto             colon = text.find(':');
			ok = colon != std::string_view::npos && ParseNumber(text.substr(0, colon), menuFrom) && ParseNumber(text.substr(colon + 1), menuTo) && menuFrom >= 0 && menuTo > menuFrom;
		} else if (key == "--take-npcs") {
			ok = value == "0" || value == "1";
			takeNpcs = value == "1";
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
	auto          nextMod = started;
	auto          nextTalk = started;
	auto          nextScenes = started;
	auto          nextAllies = started;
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
	std::map<std::uint32_t, std::uint32_t> lives;       // which life each levelled NPC is in, by the session's rolls (kSessionRolls)
	std::map<std::uint32_t, std::string> heardLines;    // each NPC's lines heard, their texts' hashes
	std::map<std::uint32_t, int>         chatsHeard;    // each player's chat lines so far
	std::uint32_t                    heardWeather = 0;  // the session's weather last heard
	float                            depth = 0;
	std::uint32_t                    mount = 0;
	std::uint32_t                    mountOwner = 0;  // whose game made it (0: a placed one)
	BotScript::Held                  held;         // the furniture it sits in, the knock it lies in
	Protocol::KnockKind              knockKind = Protocol::KnockKind::kPush;
	bool                             refused = false;  // an action was: exit code 6
	std::uint32_t                    lineSeq = 0;  // Line::seq
	std::uint32_t                    chatNumber = 0;  // ChatSay::number
	std::set<std::uint32_t>          talking;
	std::set<std::uint32_t>          others;   // the other players here
	std::map<std::uint32_t, std::uint16_t> levels;  // ... and their characters' levels, as they said them last
	// clock: what it says as the session's clock owner; its own weather, and a friend's held weather magic over it
	std::optional<Protocol::ClockState> clock;
	std::uint32_t                       ownWeather = 0;
	std::uint32_t                       weatherAskedBy = 0;
	float                               clockFrom = 0;  // the hour it began at
	Clock::time_point                   clockAt{};
	auto                                nextClock = started;
	bool                                        inMenu = false;  // --menu: said last
	Protocol::PlayerStatus                      itsStatus;       // as last said (level, --menu)
	std::map<std::uint32_t, Protocol::NpcState> lastHeard;  // the watched NPCs' last states
	std::map<std::uint32_t, std::uint8_t>       markHeard;  // of the watched NPCs that have one
	const auto sayWatched = [&](NpcWatch::Watch& a_watch, const Protocol::NpcState& a_npc, std::uint32_t a_runner, Clock::time_point a_now) {
		const auto& s = a_npc.state;
		if (const auto mark = a_npc.graph.mark) {
			const auto [it, first] = markHeard.try_emplace(a_npc.key.id, *mark);
			if (first || std::exchange(it->second, *mark) != *mark) {
				std::cout << std::format("npc {:08X} mark {} (player {})", a_npc.key.id, *mark, a_runner) << std::endl;
			}
		}
		for (const auto& what : a_watch.Heard(a_runner, { s.x, s.y, s.z }, a_now)) {
			std::cout << std::format("npc {:08X} {} at {:.0f},{:.0f},{:.0f}", a_npc.key.id, what, s.x, s.y, s.z) << std::endl;
		}
	};
	std::set<std::uint32_t>          runs;     // --take-npcs: those it was given
	std::set<std::uint32_t>          taken;    // ... and those it asked for
	// sleep and wait together: the ask last heard (its number), and what keeps its player
	std::uint32_t       restAsk = 0;
	bool                restStands = false;  // ... and nobody's hours have passed or been refused: restSelf is said every 2 s
	Clock::time_point   nextRestSelf{};
	Protocol::RestBlock restSelf = Protocol::RestBlock::kFree;
	Protocol::RestWord  restAll = Protocol::RestWord::kNone;  // answers each ask so (none: by the script only)
	std::set<std::uint32_t>          watched;  // NPCs it named: their owners are printed
	std::uint32_t                    hitSeq = 0, playerHitSeq = 0, useSeq = 0, lootTag = 0;
	Protocol::HouseClaim             houseClaim;      // whose the houses are, as its game says it (house own|rule|needs)
	std::uint32_t                    houseAt = 0;     // house at: the house its moves of loot are in
	bool                             housesSaid = false;  // since it came into the world: the session sends no loot before
	const std::uint32_t              run = std::random_device{}() | 1;  // PlayerHits::run: this run's own number
	bool                             replayToldDone = false;
	std::map<std::uint32_t, Protocol::Body> heardRests;  // the last rest heard of each body (layas)
	// A new game together (common/RoomBook.h) and its own opening (common/ApartRules.h)
	Protocol::Room                   room;
	bool                             wantReady = false, wantStart = false;
	std::optional<bool>              saidReady;
	std::optional<float>             openingFor;
	std::optional<Clock::time_point> openingEnds;
	bool                             apart = false;
	std::uint8_t                     openingPlace = Protocol::OpeningPart::kOnFoot;  // where in its opening
	auto                             nextOpening = started;
	auto                             nextOpeningLooks = started;
	std::map<std::uint32_t, std::uint8_t> openingPlaces;  // what others in their openings said last
	const auto openingPart = [&](std::vector<std::uint8_t> a_said) {
		return Protocol::Encode(Protocol::OpeningPart{ 0, openingPlace, std::move(a_said) });
	};
	std::uint32_t                    apartTurn = 0;
	// spawn: the NPCs its game made, each an id of its own (FF as a game's are, used again by respawn alone) and its base
	std::map<std::uint32_t, std::uint32_t> spawns;
	std::set<std::uint32_t>                lentOut;  // horse mine: those of its spawns that others ride, no states of them
	std::vector<Protocol::HorseOwner>      horseBook;
	std::set<std::uint32_t>                spawnBodies;  // died spawn: its spawns that lie dead in its game, no states of them, until despawn
	std::map<std::uint32_t, std::uint8_t>  marks;  // mark: the values some of them are hidden by
	std::map<std::uint32_t, std::uint32_t> kept;  // keep: the placed NPCs it runs as a game does, and their bases
	std::map<std::uint32_t, Protocol::Scene> scenes;  // scene: those that play in its game, as last said
	std::set<std::uint32_t>                allies;  // ally: the NPCs that go with its player
	std::map<std::uint32_t, std::uint32_t> makers;  // the others' spawns heard of, and whose game made each
	std::set<std::uint32_t>                followers;  // follower: its player's
	std::uint32_t                          nextSpawn = 0xFF000800;
	std::uint32_t                          spawnSequence = 0;
	// drop: the drops offered and not yet said to lie there, by nonce; takedrops, help
	std::set<std::uint64_t> offeredDrops;
	std::set<std::uint32_t> othersDrops;  // heard lying here since it joined, not gone yet
	std::uint64_t           nextNonce = (std::uint64_t{ run } << 32) | 1;
	bool                    takesDrops = false;
	bool                    helps = false;
	std::map<std::pair<std::uint32_t, std::uint32_t>, std::int8_t> itsSights;  // seen: by player and NPC
	auto                    nextSights = started;
	bool                    itsAllies = false;  // allies: its spawns follow it, besides those of ally
	float                   healsBack = 0.0f;  // the share it says each heal on it restored; 0: it says nothing
	bool                    isDown = false;
	std::uint32_t           downs = 0;  // the number of its down (GroupDown::down)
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
	// An NPC by its id: a placed one, or a spawn of another player's (an id of a game's own making, heard of in the owners).
	const auto key = [&](std::uint32_t a_ref) {
		const auto it = makers.find(a_ref);
		return Protocol::NpcKey{ a_ref, it != makers.end() ? it->second : 0u };
	};
	const auto sendAllies = [&] {
		Protocol::Allies msg;
		for (const auto ref : allies) {
			msg.npcs.push_back(key(ref));
		}
		if (itsAllies) {
			for (const auto& [id, base] : spawns) {
				if (!allies.contains(id)) {
					msg.npcs.push_back({ id, playerId });
				}
			}
		}
		Net::Send(peer, Protocol::Encode(msg), true);
	};

	const auto sendFollowers = [&] {
		Net::Send(peer, Protocol::Encode(Protocol::Followers{ .ids = { followers.begin(), followers.end() } }), true);
	};

	// A stand-in is only placed once its player's looks are known (SpaceRules::Judge), so the bot says some as
	// a game does: a Nord man in iron with an iron sword, all of Skyrim.esm (index 00 in any load order).
	// The waiting room, as it is and as the bot was told to act in it.
	const auto minds = [&] {
		if (!room.open) {
			saidReady.reset();
			return;
		}
		const auto us = std::ranges::find(room.members, playerId, &Protocol::RoomMember::playerId);
		if (us != room.members.end() && us->ready != wantReady && saidReady != wantReady && !us->host) {
			saidReady = wantReady;
			Net::Send(peer, Protocol::Encode(Protocol::RoomWord{ false, wantReady }), true);
		}
		if (wantStart && us != room.members.end() && us->host && room.members.size() > 1 &&
			std::ranges::all_of(room.members, [](const Protocol::RoomMember& a_member) { return a_member.host || a_member.ready; })) {
			wantStart = false;
			Net::Send(peer, Protocol::Encode(Protocol::RoomStart{ 0 }), true);
		}
	};
	const auto sendKnock = [&](Protocol::KnockPhase a_phase, Protocol::KnockKind a_kind, Clock::time_point a_now) {
		Protocol::Knocks knocks;
		knocks.knocks.push_back({ .actor = { .player = playerId }, .sentMs = Protocol::SentMs(a_now), .phase = a_phase, .kind = a_kind, .x = walker.at.x, .y = walker.at.y, .z = walker.at.z });
		Net::Send(peer, Protocol::Encode(knocks), true);
	};

	// Its looks, as a game says them (a stand-in is only placed once its player's looks are known: SpaceRules::Judge): a man
	// in iron with an iron sword, all of Skyrim.esm (index 00 in any load order), of his race; and a face for it when he was given one:
	// the preset's own head parts, no tints, a body of A7867A.
	// What it says of itself: in its own opening to those in theirs alone.
	const auto sayOurs = [&](std::vector<std::uint8_t> a_said) { Net::Send(peer, apart ? openingPart(std::move(a_said)) : std::move(a_said), true); };
	const auto sendLooks = [&] {
		if (mirror && (!mirrorLooks || !mirrorFace)) {
			return;  // whom it looks like has not been heard yet
		}
		Protocol::PlayerLooks looks;
		looks.race = race;
		looks.weight = 50.0f;
		looks.worn = { 0x00012E46, 0x00012E49, 0x00012E4B };
		looks.right = 0x00012EB7;
		if (mirror) {
			looks.race = mirrorLooks->race;
			looks.female = mirrorLooks->female;
			looks.weight = mirrorLooks->weight;
			looks.worn = { 0x00012E49, 0x00012E4B };  // no helmet: the face is what is looked at
		}
		if (wearsTheirs && heardLooks) {
			looks.worn = heardLooks->worn;
		} else if (worn) {
			looks.worn = *worn;
		}
		if (hands) {
			looks.right = hands->first;
			looks.left = hands->second;
		}
		sayOurs(Protocol::Encode(looks));
		if (mirror) {
			sayOurs(Protocol::Encode(*mirrorFace));
			std::cout << "mirrors player " << mirrored << ": race " << std::format("{:08X}", mirrorFace->race) << ", " << mirrorFace->tints.size() << " tints" << std::endl;
			return;
		}
		if (faceSaid) {
			Protocol::PlayerFace face;
			face.race = race;
			face.morphs.fill(std::bit_cast<float>(Protocol::FACE_UNSET));
			face.presets.fill(Protocol::FACE_UNSET);
			face.bodyTint = Protocol::PackColor(0xA7, 0x86, 0x7A, 0xFF);
			sayOurs(Protocol::Encode(face));
		}
	};
	const auto goApart = [&](bool a_on) {
		apart = a_on;
		housesSaid = false;  // the server forgets it as we go
		Net::Send(peer, Protocol::Encode(Protocol::Apart{ 0, a_on, ++apartTurn }), true);
		std::cout << (a_on ? "apart: in its own opening" : "back in the world") << std::endl;
		if (!a_on) {
			sendLooks();  // the server forgot them as we went
		}
	};

	// The player it mirrors was heard: as they are now, at once, or only the first time (--mirror once).
	const auto heardMirrored = [&] {
		if (!heardLooks || !heardFace || (mirrorOnce && mirrorLooks && mirrorFace)) {
			return;
		}
		mirrorLooks = heardLooks;
		mirrorFace = heardFace;
		sendLooks();
	};

	// A whole run of what looks mods add, from another player's game: the mirrored one's is the bot's own from now on; what
	// is about shapes goes between who asks and who has them.
	const auto heardMod = [&](std::uint32_t a_from, ModLooks::Kind a_kind, ModLooks::Bytes&& a_bytes) {
		auto bytes = std::make_shared<const ModLooks::Bytes>(std::move(a_bytes));
		if (a_kind == ModLooks::Kind::kShapeWanted) {
			if (const auto wanted = BodyShapes::DecodeWanted(*bytes); wanted && mirrored != 0) {
				shapeAsked[wanted->shape].insert(a_from);
				modsOut.Put(mirrored, a_kind, bytes);
			}
			return;
		}
		if (a_kind == ModLooks::Kind::kShapePlaces) {
			if (const auto places = BodyShapes::DecodePlaces(*bytes)) {
				for (const auto to : std::exchange(shapeAsked[places->shape], {})) {
					modsOut.Put(to, a_kind, bytes);
				}
				std::cout << "passes on the places of " << places->points.size() << " points" << std::endl;
			}
			return;
		}
		if (a_from != mirrored) {
			return;
		}
		if (picture && a_kind == ModLooks::Kind::kOverlays) {
			ModLooks::Overlay one;  // on the body, in its first slot
			one.textures.push_back({ 0, "landscape\\dirt01.dds" });
			bytes = std::make_shared<const ModLooks::Bytes>(ModLooks::EncodeOverlays({ one }));
		}
		const bool first = heardMods.insert_or_assign(a_kind, bytes).second;
		if (mirrorMods && (first || !mirrorOnce)) {
			modsOut.Put(0, a_kind, bytes);
			std::cout << "mirrors mod looks " << static_cast<int>(a_kind) << ": " << bytes->size() << " bytes" << std::endl;
		}
	};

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
		case V::kRace:
			race = a_action.ref;
			faceSaid = true;
			sendLooks();
			break;
		case V::kMirror:
			if (!mirror || !heardLooks || !heardFace) {
				std::cout << "refused: nobody to mirror" << std::endl;
				refused = true;
				break;
			}
			mirrorLooks = heardLooks;
			mirrorFace = heardFace;
			sendLooks();
			for (const auto& [kind, bytes] : heardMods) {
				mirrorMods = true;
				modsOut.Put(0, kind, bytes);
			}
			break;
		case V::kHold:
			hands = { a_action.ref, a_action.item };
			sendLooks();
			break;
		case V::kWear:
			wearsTheirs = a_action.on;
			worn.emplace();
			for (const auto& item : a_action.lent) {
				worn->push_back(item.base);
			}
			for (std::uint32_t bit = 0; bit < 32; ++bit) {
				if (a_action.lacks & (1u << bit)) {
					worn->push_back({ 0, 1u << bit });  // as a game reads a piece it lacks (FormTranslate.h)
				}
			}
			sendLooks();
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
		case V::kFall:
			walker.Fall(a_action.value);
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
				const bool own = a_action.verb == V::kMount && a_action.ref == 0;
				const auto what = own ? (spawns.empty() ? 0 : spawns.rbegin()->first) : a_action.verb == V::kMount ? a_action.ref : mount;
				mountOwner = own ? playerId : a_action.verb == V::kMount ? a_action.item : mountOwner;
				if (what == 0) {
					std::cout << (own ? "error: mount spawn: it made none" : "dismount: not mounted") << std::endl;
					break;
				}
				Protocol::Rides rides;
				rides.rides.push_back({ .player = playerId, .rider = {}, .mount = { what, mountOwner }, .on = a_action.verb == V::kMount });
				Net::Send(peer, Protocol::Encode(rides), true);
				mount = a_action.verb == V::kMount ? what : 0;
				watched.insert(what);
			}
			break;
		case V::kHorse:
			if (a_action.event == "ask") {
				Net::Send(peer, Protocol::Encode(Protocol::HorseAsk{ a_action.player, a_action.ref }), true);
			} else if (a_action.event == "back") {
				Net::Send(peer, Protocol::Encode(Protocol::HorseAsk{}), true);
			} else if (a_action.event == "call") {
				for (const auto id : lentOut) {
					Net::Send(peer, Protocol::Encode(Protocol::HorseAsk{ playerId, id }), true);
				}
			} else {
				Protocol::Horses said{ .anew = a_action.on };
				if (a_action.event == "mine") {
					for (const auto& [id, base] : spawns) {
						said.ids.push_back(id);
					}
				}
				Net::Send(peer, Protocol::Encode(said), true);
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
		case V::kHealPlayer:
			{
				const auto who = a_action.player != 0 ? a_action.player : others.empty() ? 0u : *others.begin();
				if (who == 0) {
					std::cout << "healplayer: no other player here" << std::endl;
					break;
				}
				Protocol::PlayerHits hits{ .victim = who, .run = run };
				hits.hits.push_back({ .seq = ++playerHitSeq, .item = a_action.item, .index = a_action.index, .magnitude = a_action.value });
				Net::Send(peer, Protocol::Encode(hits), true);
			}
			break;
		case V::kCast:
			{
				Protocol::NpcEffects cast;
				cast.effects.push_back({ .key = key(a_action.ref),
					.item = a_action.item,
					.index = a_action.index,
					.magnitude = a_action.value,
					.castingSource = 1,
					.flags = static_cast<std::uint8_t>(a_action.on ? Protocol::kEffectMet : 0) });
				Net::Send(peer, Protocol::Encode(cast), true);
				watched.insert(a_action.ref);
			}
			break;
		case V::kMind:
			{
				if (a_action.ref == 0 && spawns.empty()) {
					std::cout << "refused: mind of a spawn, and it has none" << std::endl;
					refused = true;
					break;
				}
				Protocol::NpcMind mind{ .key = a_action.ref != 0 ? key(a_action.ref) : Protocol::NpcKey{ spawns.rbegin()->first, playerId } };
				if (a_action.on) {
					mind.effects.push_back({ .item = a_action.item,
						.index = a_action.index,
						.base = a_action.ammo,
						.magnitude = a_action.value,
						.casting = 1,
						.castingSource = 1,
						.seconds = static_cast<float>(a_action.count),
						.left = a_action.way,
						.caster = playerId });
				}
				for (const auto& packet : Protocol::MindMessages({ mind })) {
					Net::Send(peer, packet, true);
				}
			}
			break;
		case V::kDragonAttack:
			{
				if (a_action.ref == 0 && spawns.empty()) {
					std::cout << "refused: dragonattack of a spawn, and it has none" << std::endl;
					break;
				}
				Protocol::DragonAttacks said;
				said.attacks.push_back({ .quest = a_action.item, .key = a_action.ref != 0 ? key(a_action.ref) : Protocol::NpcKey{ spawns.rbegin()->first, playerId }, .world = a_action.ammo, .x = a_action.value, .y = a_action.way, .over = !a_action.on });
				Net::Send(peer, Protocol::Encode(said), true);
			}
			break;
		case V::kDragonWait:
			Net::Send(peer, Protocol::Encode(Protocol::DragonWait{ .days = a_action.value }), true);
			break;
		case V::kDragonUp:
			Net::Send(peer, Protocol::Encode(Protocol::DragonsUp{ .dragons = { { key(a_action.ref), a_action.on, a_action.index == 1, a_action.index == 2 } } }), true);
			break;
		case V::kClock:
			ownWeather = a_action.item;
			weatherAskedBy = 0;
			clock = Protocol::ClockState{ .gameHour = a_action.value, .daysPassed = 1.0f + a_action.value / 24.0f, .timeScale = 20.0f, .worldspace = a_action.ref, .weather = ownWeather };
			clockFrom = a_action.value;
			clockAt = nextClock = a_now;
			break;
		case V::kAskWeather:
			Net::Send(peer, Protocol::Encode(Protocol::WeatherAsk{ .worldspace = a_action.ref, .weather = a_action.item, .held = a_action.on }), true);
			break;
		case V::kEndWeather:
			Net::Send(peer, Protocol::Encode(Protocol::WeatherAsk{ .release = true }), true);
			break;
		case V::kClaim:
		case V::kRelease:
			{
				Protocol::NpcClaims claims;
				claims.claims.push_back({ key(a_action.ref), a_action.verb == V::kRelease ? Protocol::ClaimWhy::kRelease : static_cast<Protocol::ClaimWhy>(a_action.flags) });
				Net::Send(peer, Protocol::Encode(claims), true);
				watched.insert(a_action.ref);
				if (a_action.verb == V::kRelease) {
					kept.erase(a_action.ref);
					if (allies.erase(a_action.ref) != 0) {
						sendAllies();
					}
				}
			}
			break;
		case V::kFollower:
		case V::kDismiss:
			if (a_action.verb == V::kFollower) {
				followers.insert(a_action.ref);
			} else {
				followers.erase(a_action.ref);
			}
			sendFollowers();
			break;
		case V::kDied:
			{
				auto who = key(a_action.ref);
				if (a_action.ref == 0) {
					if (spawns.empty()) {
						std::cout << "error: died spawn: it made none" << std::endl;
						break;
					}
					who = { spawns.rbegin()->first, playerId };
					spawns.erase(who.id);  // a body: no more states of it
					spawnBodies.insert(who.id);
				}
				kept.erase(a_action.ref);
				Net::Send(peer, Protocol::Encode(Protocol::NpcDeaths{ .deaths = { { who, a_action.on ? a_action.item : playerId, 0, who.IsSpawn() ? 0 : lives[who.id] } } }), true);
			}
			break;
		case V::kLayAs:
			if (const auto it = heardRests.find(a_action.item); it != heardRests.end()) {
				auto        body = it->second;
				const auto& by = a_action.points.front();
				body.key = key(a_action.ref);
				body.x += by.x;
				body.y += by.y;
				body.z += by.z;
				for (auto& bone : body.bones) {
					bone.x += by.x;
					bone.y += by.y;
					bone.z += by.z;
				}
				Net::Send(peer, Protocol::Encode(Protocol::Bodies{ .bodies = { body } }), true);
			} else {
				std::cout << std::format("no rest of {:08X} heard to lay {:08X} by", a_action.item, a_action.ref) << std::endl;
				refused = true;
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
			Net::Send(peer, Protocol::Encode(Protocol::Activation{ .refId = a_action.ref, .seq = ++useSeq, .lent = a_action.lent }), true);
			break;
		case V::kPiece:
			{
				Protocol::UseEffect effect{ .ref = a_action.ref, .cell = a_action.item, .quest = a_action.on };
				if (a_action.said == "on" || a_action.said == "off") {
					effect.what = a_action.said == "on" ? Protocol::UseEffect::kEnable : Protocol::UseEffect::kDisable;
				} else {
					effect.event = a_action.said;
				}
				if (a_action.flags != 0) {
					Net::Send(peer, Protocol::Encode(Protocol::UseEffects{ .effects = { effect } }, Protocol::MessageType::kPieceChanges), true);
				} else {
					Net::Send(peer, Protocol::Encode(Protocol::UseEffects{ .seq = ++useSeq, .mechanism = a_action.player != 0 ? a_action.player : a_action.ref, .effects = { effect } }), true);
				}
			}
			break;
		case V::kTrigger:
			Net::Send(peer, Protocol::Encode(Protocol::Activation{ .refId = a_action.ref, .seq = ++useSeq, .kind = Protocol::Activation::kTrigger }), true);
			break;
		case V::kTrap:
			{
				Protocol::TrapBatch batch;
				batch.entries.push_back({ .ref = a_action.ref, .base = a_action.item, .kind = static_cast<Protocol::TrapKind>(a_action.index), .phase = a_action.flags });
				Net::Send(peer, Protocol::Encode(batch), true);
			}
			break;
		case V::kAltar:
			{
				Protocol::Altar altar{ .ref = a_action.ref, .cell = cell ? cell : worldspace, .stamp = a_action.on ? 0 : ++altarStamp, .each = a_action.on };
				for (const auto& item : a_action.lent) {
					altar.things.push_back({ .base = item.base, .count = item.count });
				}
				altar.took = a_action.took;
				for (auto& took : altar.took) {
					for (const auto& there : altarWords[altar.ref]) {
						if (took.stamp == 0 && there.base == took.base) {
							took.playerId = there.playerId;
							took.stamp = there.stamp;
						}
					}
				}
				for (const auto& packet : Protocol::AltarBatches({ altar }, Protocol::MessageType::kAltars)) {
					Net::Send(peer, packet, true);
				}
			}
			break;
		case V::kAskAltars:
			Net::Send(peer, Protocol::Encode(Protocol::AltarAsk{ .ask = ++altarAsks, .known = { { altarSession, altarStamp - (std::min)(altarStamp, a_action.on ? a_action.count : 0) } } }), true);
			break;
		case V::kRollLevel:
			Net::Send(peer, Protocol::Encode(Protocol::MyLevel{ static_cast<std::uint16_t>(a_action.count), a_action.on }), true);
			break;
		case V::kRolled:
			Net::Send(peer, Protocol::Encode(Protocol::Rolls{ { { .ref = a_action.ref, .original = a_action.item, .pick = a_action.ammo, .life = a_action.count, .flags = Protocol::kRollOurWay } } },
								Protocol::MessageType::kRolls), true);
			break;
		case V::kTake:
		case V::kPut:
			{
				Protocol::LootEntry move;
				move.tag = ++lootTag;
				move.kind = a_action.verb == V::kTake ? Protocol::LootEntry::kTake : Protocol::LootEntry::kPut;
				move.holderId = a_action.ref;
				move.spawner = a_action.player;
				move.itemId = a_action.item;
				move.count = a_action.count;
				move.stolenFrom = a_action.ammo;
				move.house = houseAt;
				move.marks = a_action.itemMarks;
				for (const auto& packet : Protocol::LootBatches({ move }, Protocol::MessageType::kLoot)) {
					Net::Send(peer, packet, true);
				}
			}
			break;
		case V::kReady:
			wantReady = a_action.on;
			minds();
			break;
		case V::kOpening:
			openingFor = a_action.value;
			break;
		case V::kApart:
			openingEnds.reset();
			goApart(a_action.on);
			break;
		case V::kCart:
			openingPlace = a_action.on ? Protocol::OpeningPart::kRiding : static_cast<std::uint8_t>(a_action.value);
			nextOpening = Clock::now();
			break;
		case V::kRoom:
			Net::Send(peer, Protocol::Encode(Protocol::RoomWord{ true, false }), true);
			break;
		case V::kStart:
			wantStart = true;
			minds();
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
		case V::kKeep:
			kept[a_action.ref] = a_action.item;
			Net::Send(peer, Protocol::Encode(Protocol::NpcHealths{ .npcs = { { key(a_action.ref), 1.0f } } }), true);
			break;
		case V::kAlly:
			allies.insert(a_action.ref);
			sendAllies();
			break;
		case V::kCrime:
			Net::Send(peer, Protocol::Encode(Protocol::CrimeNews{ .kind = a_action.flags, .hold = a_action.ref, .gold = a_action.count }), true);
			break;
		case V::kDespawn:
			{
				Protocol::NpcClaims claims;
				for (const auto& [id, base] : spawns) {
					claims.claims.push_back({ { id, playerId }, Protocol::ClaimWhy::kGone });
				}
				for (const auto id : spawnBodies) {
					claims.claims.push_back({ { id, playerId }, Protocol::ClaimWhy::kGone });
				}
				for (const auto& claim : claims.claims) {
					std::cout << std::format("gone {:08X}", claim.key.id) << std::endl;
				}
				if (!claims.claims.empty()) {
					Net::Send(peer, Protocol::Encode(claims), true);
				}
				spawns.clear();
				lentOut.clear();
				spawnBodies.clear();
			}
			break;
		case V::kRespawn:
			if (spawns.empty()) {
				std::cout << "respawn: no spawn stands" << std::endl;
				break;
			}
			{
				auto& [id, base] = *spawns.rbegin();
				base = a_action.ref;
				if (a_action.on) {
					for (const auto why : { Protocol::ClaimWhy::kGone, Protocol::ClaimWhy::kHave }) {  // two messages, as a game says them
						Protocol::NpcClaims claims;
						claims.claims.push_back({ { id, playerId }, why });
						Net::Send(peer, Protocol::Encode(claims), true);
					}
				}
				std::cout << std::format("spawned {:08X} of {:08X} again{}", id, base, a_action.on ? "" : ", its old one's end not said") << std::endl;
			}
			break;
		case V::kPickUp:
			Net::Send(peer, Protocol::Encode(Protocol::PickupBatch{ .entries = { { .ref = a_action.ref, .base = a_action.item } } }), true);
			break;
		case V::kGive:
		case V::kDrop:
			{
				Protocol::DroppedItem drop;
				drop.receiverId = a_action.verb == V::kGive ? a_action.item : 0;
				drop.nonce = nextNonce++;
				drop.base = a_action.ref;
				drop.count = a_action.count;
				drop.made = a_action.made;
				if (!a_action.said.empty()) {
					drop.health = a_action.value;
					drop.enchantment = a_action.item;
					drop.enchantmentMax = static_cast<std::uint16_t>(a_action.ammo);
					drop.charge = static_cast<float>(a_action.ammo) * 0.75f;  // part of it used, so a full one is told from it
					drop.name = a_action.said;
				}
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
			for (const auto id : takesDrops ? othersDrops : std::set<std::uint32_t>{}) {
				Net::Send(peer, Protocol::Encode(Protocol::ClaimDrop{ .dropId = id, .op = Protocol::DropClaim::kTake, .nonce = 1 }), true);
			}
			break;
		case V::kHelpAll:
			helps = a_action.on;
			break;
		case V::kHealsBack:
			healsBack = a_action.value;
			break;
		case V::kDoor:
			{
				Protocol::RefState door{ .refId = a_action.ref, .cell = a_action.item };
				(a_action.index != 0 ? door.locked : door.open) = a_action.on ? Protocol::RefState::kYes : Protocol::RefState::kNo;
				if (a_action.index == 2) {
					door.lockLevel = Protocol::RefState::LEVEL_MAX;
				}
				Net::Send(peer, Protocol::Encode(door), true);
			}
			break;
		case V::kCastAt:
			{
				const float way = facing ? *facing : walker.heading;
				Protocol::Shots shots;
				shots.shots.push_back({ .player = playerId,
					.sentMs = Protocol::SentMs(a_now),
					.projectile = a_action.ref,
					.spell = a_action.item,
					.kind = Protocol::ShotKind::kMissile,
					.source = 1,
					.x = walker.at.x + 40.0f * std::sin(way),
					.y = walker.at.y + 40.0f * std::cos(way),
					.z = walker.at.z + 110.0f,
					.pitch = -a_action.value * std::numbers::pi_v<float> / 180.0f,
					.heading = way });
				Net::Send(peer, Protocol::Encode(shots), true);
			}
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
						.pitch = -a_action.value * std::numbers::pi_v<float> / 180.0f,
						.heading = way });
				}
				Net::Send(peer, Protocol::Encode(shots), true);
			}
			break;
		case V::kSwing:
			{
				Protocol::PlayerActions swing;
				swing.actions.push_back({ .sentMs = Protocol::SentMs(a_now), .event = "attackStart" });
				sayOurs(Protocol::Encode(swing));
			}
			break;
		case V::kSit:
			{
				Protocol::Sits sits;
				sits.sits.push_back({ .player = playerId, .rider = {}, .furniture = a_action.ref, .base = a_action.item, .x = walker.at.x, .y = walker.at.y, .z = walker.at.z, .on = true });
				Net::Send(peer, Protocol::Encode(sits), true);
				held.Sat();
			}
			break;
		case V::kGetUp:
			{
				const auto up = held.GetUp();
				if (up.Refused()) {
					std::cout << "error: getup refused: it neither sits nor lies knocked down" << std::endl;
					refused = true;
				}
				if (up.seat) {
					// An end names its player only.
					Protocol::Sits sits;
					sits.sits.push_back({ .player = playerId, .on = false });
					Net::Send(peer, Protocol::Encode(sits), true);
				}
				if (up.knock) {
					sendKnock(Protocol::KnockPhase::kUp, knockKind, a_now);
				}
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
		case V::kChat:
			Net::Send(peer, Protocol::Encode(Protocol::ChatSay{ ++chatNumber, a_action.said }), true);
			break;
		case V::kPing:
			{
				Protocol::Ping ping{ .cell = cell, .worldspace = cell ? 0 : worldspace, .x = walker.at.x, .y = walker.at.y, .z = walker.at.z };
				ping.target = a_action.player != 0 ? a_action.player : a_action.ref;
				ping.kind = a_action.player != 0 ? Protocol::PingKind::kPlayer : a_action.ref != 0 ? Protocol::PingKind::kThing : Protocol::PingKind::kSpot;
				Net::Send(peer, Protocol::Encode(ping), true);
			}
			break;
		case V::kPingWord:
			Net::Send(peer, Protocol::Encode(Protocol::PingWord{ .word = static_cast<std::uint8_t>(a_action.ref), .about = a_action.player }), true);
			break;
		case V::kHouse:
			if (a_action.event == "at") {
				houseAt = a_action.ref;
			} else if (a_action.event == "chests") {
				Net::Send(peer, Protocol::Encode(Protocol::HouseChestList{ a_action.ref, a_action.ids }), true);
			} else {
				if (a_action.event == "own") {
					houseClaim.houses = a_action.ids;
				} else if (a_action.event == "needs") {
					houseClaim.held = a_action.ids;
				} else if (a_action.event == "claim") {
					std::erase_if(houseClaim.claims, [&](const Protocol::ChestClaim& a_one) { return a_action.ref == 0 || a_one.chest == a_action.ref; });
					const auto rule = static_cast<Protocol::HouseRule>(a_action.index);
					if (a_action.ref != 0 && (rule != Protocol::HouseRule::kEveryone || !a_action.ids.empty())) {
						houseClaim.claims.push_back({ .chest = a_action.ref, .house = a_action.ids.empty() ? 0 : a_action.ids.front(), .rule = rule, .fresh = true });
					}
				} else {
					houseClaim.rule = static_cast<Protocol::HouseRule>(a_action.index);
					houseClaim.chosen = a_action.ids;
				}
				Net::Send(peer, Protocol::Encode(houseClaim), true);
			}
			break;
		case V::kWaypoint:
			{
				const auto at = a_action.points.empty() ? BotScript::Point{ walker.at.x, walker.at.y, walker.at.z } : a_action.points.front();
				Net::Send(peer, Protocol::Encode(Protocol::Waypoint{ .worldspace = worldspace, .x = at.x, .y = at.y, .z = at.z }), true);
			}
			break;
		case V::kNoWaypoint:
			Net::Send(peer, Protocol::Encode(Protocol::Waypoint{}), true);
			break;
		case V::kFailQuest:
		case V::kEndQuest:
			for (const auto& packet : Protocol::Batches({ { a_action.ref, a_action.verb == V::kEndQuest ? Protocol::QuestEntry::kCompleted : Protocol::QuestEntry::kFailed, 0, 0 } }, Protocol::MessageType::kQuests)) {
				Net::Send(peer, packet, true);
			}
			break;
		case V::kQuestStage:
			for (const auto& packet : Protocol::Batches({ { a_action.ref, Protocol::QuestEntry::kStage, static_cast<std::uint16_t>(a_action.count), 0 } }, Protocol::MessageType::kQuests)) {
				Net::Send(peer, packet, true);
			}
			break;
		case V::kQuestGift:
			for (const auto& packet : Protocol::GiftBatches({ { .questId = a_action.ref, .stage = static_cast<std::uint16_t>(a_action.count), .itemId = a_action.item, .giver = a_action.player, .placed = a_action.ammo, .flags = a_action.flags } },
					 Protocol::MessageType::kQuestGifts, 0, false)) {
				Net::Send(peer, packet, true);
			}
			break;
		case V::kQuestLooks:
			Net::Send(peer, Protocol::Encode(Protocol::QuestPlan{ { { a_action.ref, a_action.print } } }), true);
			break;
		case V::kSide:
			{
				static std::map<std::uint8_t, std::uint8_t> own;  // every story's, said whole each time
				static std::uint32_t                        turn = 0;
				own[static_cast<std::uint8_t>(a_action.count)] = a_action.flags;
				Protocol::OwnSides said{ .turn = ++turn, .base = a_action.on };
				for (const auto& [story, side] : own) {
					if (side != Protocol::kNoSide) {
						said.sides.push_back({ story, side });
					}
				}
				Net::Send(peer, Protocol::Encode(said), true);
			}
			break;
		case V::kSideRows:
			for (const auto& packet : Protocol::SideRowBatches(a_action.marks)) {
				Net::Send(peer, packet, true);
			}
			break;
		case V::kSideAsk:
			Net::Send(peer, Protocol::Encode(Protocol::SideAsk{ 0, static_cast<std::uint8_t>(a_action.count), a_action.on }), true);
			break;
		case V::kQuestRun:
			{
				Protocol::QuestRun run;
				run.questId = a_action.ref;
				run.run = ++runNumber;
				run.flags = Protocol::QuestRun::kFilled;
				run.fills = a_action.fills;
				Net::Send(peer, Protocol::Encode(run, Protocol::MessageType::kQuestRun), true);
			}
			break;
		case V::kQuestStart:
			{
				Protocol::QuestRun run;
				run.questId = a_action.ref;
				run.run = ++runNumber;
				run.flags = Protocol::QuestRun::kFilled;
				run.fills = a_action.fills;
				Net::Send(peer, Protocol::Encode(run, Protocol::MessageType::kFriendRun), true);
			}
			break;
		case V::kAct:
		case V::kReact:
			{
				// A stagger's size and way, packed as a game packs them (ReactionRules::Pack).
				std::optional<Protocol::Stagger> stagger;
				if (a_action.on) {
					stagger = Protocol::Stagger{ static_cast<std::uint8_t>(std::lround(a_action.value / Protocol::STAGGER_MOST * 255.0f)),
						static_cast<std::uint8_t>(std::lround(a_action.way * 256.0f) % 256) };
				}
				if (a_action.verb == V::kAct) {
					Protocol::PlayerActions acts;
					acts.actions.push_back({ .sentMs = Protocol::SentMs(a_now), .event = a_action.event, .stagger = stagger });
					sayOurs(Protocol::Encode(acts));
				} else {
					Protocol::NpcReactions reactions;
					reactions.reactions.push_back({ .key = key(a_action.ref), .event = a_action.event, .stagger = stagger });
					Net::Send(peer, Protocol::Encode(reactions), true);
					watched.insert(a_action.ref);
				}
			}
			break;
		case V::kHover:
			Net::Send(peer, Protocol::Encode(Protocol::Hover{ .hovers = a_action.on }), true);
			break;
		case V::kRaise:
			Net::Send(peer, Protocol::Encode(Protocol::NpcUp{ .key = key(a_action.ref), .what = Protocol::UpWhat::kUp, .share = a_action.value, .life = key(a_action.ref).IsSpawn() ? 0 : lives[key(a_action.ref).id] }), true);
			break;
		case V::kFell:
			kept.erase(a_action.ref);
			Net::Send(peer, Protocol::Encode(Protocol::NpcUp{ .key = key(a_action.ref), .what = Protocol::UpWhat::kDown }), true);
			break;
		case V::kNpcRace:
			Net::Send(peer, Protocol::Encode(Protocol::NpcRace{ .key = key(a_action.ref), .race = a_action.item }), true);
			break;
		case V::kChanged:
			Net::Send(peer, Protocol::Encode(Protocol::NpcChanged{ .key = key(a_action.ref), .changed = a_action.on }), true);
			break;
		case V::kScene:
			{
				Protocol::Scene said{ .scene = a_action.ref, .quest = a_action.item, .what = Protocol::SceneWhat::kPlays, .round = static_cast<std::uint16_t>(a_action.count),
					.phase = static_cast<std::uint16_t>(a_action.ammo) };
				for (const auto npc : a_action.ids) {
					said.cast.push_back(key(npc));
				}
				scenes[a_action.ref] = said;
				Net::Send(peer, Protocol::Encode(said), true);
			}
			break;
		case V::kSceneOver:
			scenes.erase(a_action.ref);
			Net::Send(peer, Protocol::Encode(Protocol::Scene{ .scene = a_action.ref, .what = Protocol::SceneWhat::kOver }), true);
			break;
		case V::kSceneSilent:
			scenes.erase(a_action.ref);
			break;
		case V::kMark:
			if (a_action.on) {
				marks[a_action.ref] = static_cast<std::uint8_t>(a_action.count);
			} else {
				marks.erase(a_action.ref);
			}
			break;
		case V::kGuard:
			Net::Send(peer, Protocol::Encode(Protocol::NpcGuard{ .key = key(a_action.ref), .guard = static_cast<Protocol::Guard>(a_action.index), .on = a_action.on }), true);
			break;
		case V::kKillMove:
			{
				Protocol::Pair pair;
				if (a_action.player != 0) {
					pair.attacker.npc = key(a_action.player);
				} else {
					pair.attacker.player = playerId;
				}
				pair.victim.npc = key(a_action.ref);
				pair.sentMs = Protocol::SentMs(a_now);
				pair.idle = a_action.item;
				pair.event = a_action.event;
				pair.flags = Protocol::kPairKill;
				pair.x = walker.at.x;
				pair.y = walker.at.y;
				pair.z = walker.at.z;
				pair.heading = facing ? *facing : walker.heading;
				Net::Send(peer, Protocol::Encode(Protocol::Pairs{ .pairs = { pair } }), true);
				watched.insert(a_action.ref);
			}
			break;
		case V::kFinish:
			{
				Protocol::NpcHits hits;
				hits.hits.push_back({ .key = key(a_action.ref), .seq = ++hitSeq, .share = 1.0f, .flags = Protocol::kHitKilling | Protocol::kHitKillMove, .points = 1.0f });
				Net::Send(peer, Protocol::Encode(hits), true);
			}
			break;
		case V::kKnock:
			knockKind = a_action.on ? Protocol::KnockKind::kParalysis : Protocol::KnockKind::kPush;
			sendKnock(Protocol::KnockPhase::kDown, knockKind, a_now);
			held.Knocked();
			break;
		case V::kDown:
			isDown = a_action.flags == 1;  // said again as it goes on, below
			nextDown = a_now + std::chrono::seconds(5);
			Net::Send(peer, Protocol::Encode(Protocol::Downed{ .state = a_action.flags, .secondsLeft = static_cast<std::uint16_t>(a_action.flags == 1 ? 45 : 0), .sentMs = Protocol::SentMs(Clock::now()) }), true);
			if (isDown) {
				// where it lies, and the safe spot its line names; none: a new start with everybody down is at a friend's, or here
				Protocol::GroupDown lies{ .cell = cell, .world = cell ? 0 : worldspace, .lies = { walker.at.x, walker.at.y, walker.at.z }, .shut = a_action.on, .down = ++downs };
				if (!a_action.points.empty()) {
					lies.spot = true;
					lies.at = { a_action.points.front().x, a_action.points.front().y, a_action.points.front().z };
				}
				Net::Send(peer, Protocol::Encode(lies), true);
			}
			break;
		case V::kHelp:
			Net::Send(peer, Protocol::Encode(Protocol::HelpUp{ a_action.player }), true);
			break;
		case V::kBring:
			Net::Send(peer, Protocol::Encode(Protocol::Bring{ .kind = Protocol::Bring::kAsk, .cell = cell, .world = cell ? 0 : worldspace, .x = walker.at.x, .y = walker.at.y, .z = walker.at.z }), true);
			break;
		case V::kRules:
			Net::Send(peer, Protocol::Encode(Protocol::Rules{ .friendlyFire = a_action.on, .duels = a_action.flags == 1, .downSeconds = static_cast<std::uint16_t>(a_action.count), .groupUp = a_action.flags != 2, .difficulty = a_action.index }), true);
			break;
		case V::kDuel:
			Net::Send(peer, Protocol::Encode(Protocol::DuelSay{ static_cast<Protocol::DuelWord>(a_action.index), a_action.player }), true);
			break;
		case V::kBlows:
			Net::Send(peer, Protocol::Encode(Protocol::BlowDamage{ .right = a_action.value, .left = a_action.way }), true);
			break;
		case V::kSneakSelf:
			Net::Send(peer, Protocol::Encode(Protocol::SneakSelf{ .skill = a_action.value, .noise = a_action.points[0].x, .weight = a_action.points[0].y, .light = a_action.points[0].z,
										  .flags = a_action.flags }), true);
			break;
		case V::kSeen:
			if (a_action.on) {
				itsSights[{ a_action.player, a_action.ref }] = static_cast<std::int8_t>(a_action.value);
			} else {
				itsSights.erase({ a_action.player, a_action.ref });
			}
			nextSights = a_now;
			break;
		case V::kAllies:
			itsAllies = a_action.on;
			nextAllies = a_now;
			if (!itsAllies) {
				sendAllies();
			}
			break;
		case V::kLevel:
			itsStatus.flags = static_cast<std::uint8_t>((itsStatus.flags & ~Protocol::kStatusOpening) | (a_action.on ? Protocol::kStatusOpening : 0));
			itsStatus.level = static_cast<std::uint16_t>(a_action.count);
			Net::Send(peer, Protocol::Encode(itsStatus), true);
			break;
		case V::kEarnXp:
			Net::Send(peer, Protocol::Encode(Protocol::SkillShare{ 0, a_action.value }), true);
			break;
		case V::kRest:
			Net::Send(peer, Protocol::Encode(Protocol::RestAsk{ static_cast<std::uint8_t>(a_action.value) }), true);
			break;
		case V::kRestAnswer:
			Net::Send(peer, Protocol::Encode(Protocol::RestAnswer{ restAsk, static_cast<Protocol::RestWord>(a_action.flags) }), true);
			break;
		case V::kRestAll:
			restAll = static_cast<Protocol::RestWord>(a_action.flags);
			break;
		case V::kRestSelf:
			restSelf = static_cast<Protocol::RestBlock>(a_action.flags);
			Net::Send(peer, Protocol::Encode(Protocol::RestSelf{ restSelf }), true);
			break;
		case V::kRestBegin:
			Net::Send(peer, Protocol::Encode(Protocol::RestDo{ .ask = restAsk, .what = Protocol::RestDo::kBegun }), true);
			break;
		case V::kRestDone:
			Net::Send(peer, Protocol::Encode(Protocol::RestDo{ .ask = restAsk, .what = Protocol::RestDo::kDone, .hours = a_action.value }), true);
			break;
		case V::kLeave:
		case V::kLose:
			leaving = true;
			enet_peer_disconnect(peer, a_action.verb == V::kLeave ? Net::GOODBYE : 0);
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

	const Protocol::Hello hello{ .contentHash = contentHash, .name = name, .identity = identity, .plugins = plugins };
	while (!done) {
		const auto now = Clock::now();
		if (seconds > 0 && now - started >= std::chrono::seconds(seconds)) {
			break;
		}

		ENetEvent event;
		while (!done && enet_host_service(host, &event, 5) > 0) {
			switch (event.type) {
			case ENET_EVENT_TYPE_CONNECT:
				Net::Send(peer, Protocol::Encode(hello), true);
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
							std::cout << std::format("rules: catch-up XP {} % a level, combat XP shared {} %", msg->rules.catchUpXp, msg->rules.shareCombatXp) << std::endl;
							housesSaid = false;
							apart = false;  // a new connection is in the world until it says otherwise
							room = {};
							saidReady.reset();
							sendLooks();
							Net::Send(peer, Protocol::Encode(Protocol::NpcUp{}), true);  // reads raised dead, as a game does
							modsOut.Clear();
							for (const auto& [kind, bytes] : heardMods) {
								if (mirrorMods) {
									modsOut.Put(0, kind, bytes);  // back in: the server keeps nothing of who left
								}
							}
						}
						break;
					case Protocol::MessageType::kChallenge:
						if (const auto msg = Protocol::DecodeChallenge(data); msg && JoinProof::RoundsOk(msg->rounds)) {
							const auto key = JoinProof::DeriveKey(password, msg->salt, msg->rounds);
							if (const auto answer = key ? JoinProof::Answer(*key, msg->nonce) : std::nullopt) {
								auto again = hello;
								again.proof.assign(answer->begin(), answer->end());
								Net::Send(peer, Protocol::Encode(again), true);
							}
						}
						break;
					case Protocol::MessageType::kReject:
						if (const auto msg = Protocol::DecodeReject(data)) {
							std::cout << "rejected: " << msg->reason << std::endl;
						}
						result = 3;
						done = true;
						break;
					case Protocol::MessageType::kJoinWait:
						std::cout << "waiting for the host's answer" << std::endl;
						break;
					case Protocol::MessageType::kRemoved:
						if (const auto msg = Protocol::DecodeRemoved(data)) {
							std::cout << (msg->banned ? "banned by the host" : "removed by the host") << std::endl;
						}
						result = 3;
						done = true;
						break;
					case Protocol::MessageType::kPlayerJoined:
						if (const auto msg = Protocol::DecodePlayerJoined(data)) {
							others.insert(msg->playerId);
							std::cout << "player " << msg->playerId << " is here" << std::endl;
						}
						break;
					case Protocol::MessageType::kName:
						if (const auto msg = Protocol::DecodePlayerJoined(data)) {
							std::cout << "player " << msg->playerId << " has another name" << std::endl;
						}
						break;
					case Protocol::MessageType::kPlayerLeft:
						if (const auto msg = Protocol::DecodePlayerLeft(data)) {
							others.erase(msg->playerId);
							std::cout << "player " << msg->playerId << " left" << std::endl;
						}
						break;
					case Protocol::MessageType::kHover:
						if (const auto msg = Protocol::DecodeHover(data)) {
							std::cout << std::format("hover by {} {:08X}: {}", msg->player != 0 ? "player" : "npc", msg->player != 0 ? msg->player : msg->key.id, msg->hovers ? "up" : "down") << std::endl;
						}
						break;
					case Protocol::MessageType::kNpcUp:
						if (const auto msg = Protocol::DecodeNpcUp(data); msg && msg->what != Protocol::UpWhat::kReads) {
							using What = Protocol::UpWhat;
							std::cout << (msg->what == What::kUp   ? std::format("body {:08X} is up by player {}, share {:.2f}", msg->key.id, msg->player, msg->share) :
										  msg->what == What::kDown ? std::format("body {:08X} of player {} is down", msg->key.id, msg->player) :
																	 std::format("body {:08X} is not ours: player {} has it {}", msg->key.id, msg->player, msg->what == What::kTaken ? "up" : "alive"))
									  << std::endl;
						}
						break;
					case Protocol::MessageType::kNpcRace:
						if (const auto msg = Protocol::DecodeNpcRace(data)) {
							std::cout << std::format("npc {:08X} is of race {:08X} in player {}'s game", msg->key.id, msg->race, msg->player) << std::endl;
						}
						break;
					case Protocol::MessageType::kNpcChanged:
						if (const auto msg = Protocol::DecodeNpcChanged(data)) {
							std::cout << std::format("npc {:08X} is {} (player {})", msg->key.id, msg->changed ? "changed" : "itself again", msg->runner) << std::endl;
						}
						break;
					case Protocol::MessageType::kScene:
						if (const auto msg = Protocol::DecodeScene(data)) {
							constexpr std::string_view words[]{ "plays", "is over", "is ours to lead", "is led by them", "is led by them, on another way", "is not ours to lead", "has lost its leader" };
							std::cout << std::format("scene {:08X} {} (player {}, round {}, phase {}, cast {})", msg->scene, words[static_cast<std::size_t>(msg->what)], msg->player, msg->round, msg->phase, msg->cast.size())
									  << std::endl;
						}
						break;
					case Protocol::MessageType::kNpcGuard:
						if (const auto msg = Protocol::DecodeNpcGuard(data)) {
							constexpr std::string_view words[]{ "ghost", "invulnerable", "essential" };
							std::cout << std::format("guard {:08X} {} {} (player {})", msg->key.id, words[static_cast<std::size_t>(msg->guard)], msg->on ? "on" : "off", msg->player) << std::endl;
						}
						break;
					case Protocol::MessageType::kRemoteLooks:
						if (const auto msg = Protocol::DecodeRemoteLooks(data)) {
							std::cout << std::format("looks of player {}: race {:08X}, {} worn", msg->playerId, msg->looks.race, msg->looks.worn.size()) << std::endl;
						}
						if (const auto msg = mirror ? Protocol::DecodeRemoteLooks(data) : std::nullopt; msg && (mirrored == 0 || mirrored == msg->playerId)) {
							mirrored = msg->playerId;
							heardLooks = msg->looks;
							heardMirrored();
						}
						break;
					case Protocol::MessageType::kRemoteFace:
						if (const auto msg = mirror ? Protocol::DecodeRemoteFace(data) : std::nullopt; msg && (mirrored == 0 || mirrored == msg->playerId)) {
							mirrored = msg->playerId;
							heardFace = msg->face;
							heardMirrored();
						}
						break;
					case Protocol::MessageType::kModLook:
						if (const auto part = mirror ? Protocol::DecodeModLookPart(data) : std::nullopt) {
							if (auto whole = modsIn[{ part->player, part->kind }].Add(*part)) {
								heardMod(part->player, part->kind, std::move(*whole));
							}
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
					case Protocol::MessageType::kRoom:
						if (const auto msg = Protocol::DecodeRoom(data)) {
							room = *msg;
							const auto ready = std::ranges::count_if(room.members, [](const Protocol::RoomMember& a_member) { return a_member.ready; });
							std::cout << std::format("room {}: {} in it, {} ready", room.open ? "open" : room.started ? "started" : "closed", room.members.size(), ready) << std::endl;
							minds();
						}
						break;
					case Protocol::MessageType::kRoomStart:
						if (const auto msg = Protocol::DecodeRoomStart(data)) {
							std::cout << "new game " << msg->run << " starts" << std::endl;
							if (openingFor) {
								goApart(true);
								openingEnds = Clock::now() + std::chrono::milliseconds(static_cast<std::int64_t>(*openingFor * 1000.0f));
							}
						}
						break;
					case Protocol::MessageType::kApart:
						if (const auto msg = Protocol::DecodeApart(data); msg && msg->playerId != playerId) {
							std::cout << std::format("player {} is {}", msg->playerId, msg->on ? "in their own opening" : "out of their own opening") << std::endl;
						}
						break;
					case Protocol::MessageType::kOpening:
						if (const auto msg = Protocol::DecodeOpeningPart(data)) {
							const auto known = openingPlaces.find(msg->playerId);
							if (known == openingPlaces.end() || known->second != msg->place) {
								openingPlaces[msg->playerId] = msg->place;
								std::cout << std::format("player {} in their opening: {}", msg->playerId, msg->place == Protocol::OpeningPart::kRiding ? "rides" : msg->place == Protocol::OpeningPart::kMaking ? "makes the character" : msg->place == Protocol::OpeningPart::kKeep ? "in the keep" : msg->place == Protocol::OpeningPart::kCave ? "in the cave" : msg->place == Protocol::OpeningPart::kOutside ? "outside again" : "on foot") << std::endl;
							}
						}
						break;
					case Protocol::MessageType::kHeartbeatAck:
						acks += Protocol::DecodeHeartbeat(data).has_value();
						break;
					case Protocol::MessageType::kNpcOwners:
						if (const auto msg = Protocol::DecodeNpcOwners(data)) {
							for (const auto& owner : msg->owners) {
								if (owner.key.spawner == 0 && owner.owner != 0 && owner.owner != playerId) {
									kept.erase(owner.key.id);  // another game runs it now
								}
								if (owner.key.spawner != 0 && owner.key.spawner != playerId) {
									makers[owner.key.id] = owner.key.spawner;
								}
								if ((watched.contains(owner.key.id) || watches.contains(owner.key.id)) && owner.key.spawner == 0) {
									std::cout << std::format("owner {:08X} player {}{}", owner.key.id, owner.owner, owner.owner == playerId ? " (ours)" : "") << std::endl;
								}
								if (takeNpcs && watches.contains(owner.key.id) && owner.key.spawner == 0) {
									if (owner.owner == playerId) {
										runs.insert(owner.key.id);
									} else {
										runs.erase(owner.key.id);
									}
									// Let go of by its runner: asked for once, and never one it let go of itself.
									if (owner.owner == 0 && lastHeard.contains(owner.key.id) && taken.insert(owner.key.id).second) {
										Protocol::NpcClaims claims;
										claims.claims.push_back({ owner.key, Protocol::ClaimWhy::kHave });
										Net::Send(peer, Protocol::Encode(claims), true);
									}
								}
							}
						}
						break;
					case Protocol::MessageType::kNpcStates:
						if (!watches.empty()) {
							if (const auto msg = Protocol::DecodeNpcStates(data)) {
								for (const auto& npc : msg->npcs) {
									if (const auto it = watches.find(npc.key.id); it != watches.end() && npc.key.spawner == 0) {
										lastHeard[npc.key.id] = npc;
										sayWatched(it->second, npc, msg->runner, now);
									}
								}
							}
						}
						break;
					case Protocol::MessageType::kNpcMinds:
						if (const auto msg = Protocol::DecodeNpcMinds(data)) {
							for (const auto& npc : msg->npcs) {
								std::string on;
								for (const auto& effect : npc.effects) {
									on += std::format(" {:08X}#{} of player {} left {:.0f}/{:.0f}", effect.item != 0 ? effect.item : effect.base, effect.index, effect.caster, effect.left, effect.seconds);
								}
								std::cout << std::format("mind {:08X} by player {}{}:{}", npc.key.id, msg->runner, msg->last ? " (last)" : "", on.empty() ? " none" : on) << std::endl;
							}
						}
						break;
					case Protocol::MessageType::kDragonAttacks:
						if (const auto msg = Protocol::DecodeDragonAttacks(data)) {
							for (const auto& attack : msg->attacks) {
								std::cout << std::format("dragon attack of player {}: {:08X} by quest {:08X}{}", attack.player, attack.key.id, attack.quest, attack.over ? " over" : "") << std::endl;
							}
						}
						break;
					case Protocol::MessageType::kDragonStandDown:
						if (const auto msg = Protocol::DecodeDragonStandDown(data)) {
							std::cout << std::format("dragon stand down: ours {:08X} by quest {:08X}, for player {}'s", msg->key.id, msg->quest, msg->by) << std::endl;
						}
						break;
					case Protocol::MessageType::kDragonWait:
						if (const auto msg = Protocol::DecodeDragonWait(data)) {
							std::cout << std::format("dragon wait by player {}: {:.2f} days", msg->player, msg->days) << std::endl;
						}
						break;
					case Protocol::MessageType::kDragonsUp:
						if (const auto msg = Protocol::DecodeDragonsUp(data)) {
							for (const auto& up : msg->dragons) {
								std::cout << std::format("dragon up {:08X} by player {} {}", up.key.id, msg->runner, up.held ? "held" : up.raised ? "raised" : up.mayFly ? "fly" : "ground") << std::endl;
							}
						}
						break;
					case Protocol::MessageType::kNpcEffects:
						if (const auto msg = Protocol::DecodeNpcEffects(data)) {
							for (const auto& effect : msg->effects) {
								std::cout << std::format("effect on {:08X} by player {} item {:08X} index {}{}", effect.key.id, msg->caster, effect.item, effect.index,
									(effect.flags & Protocol::kEffectMet) != 0 ? " met" : "") << std::endl;
							}
						}
						break;
					case Protocol::MessageType::kFollowerOwners:
						if (const auto msg = Protocol::DecodeFollowerOwners(data)) {
							for (const auto& owner : msg->owners) {
								std::cout << std::format("follower {:08X} player {}{}", owner.id, owner.player, owner.player == playerId ? " (ours)" : "") << std::endl;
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
					case Protocol::MessageType::kBodies:
						if (const auto msg = Protocol::DecodeBodies(data)) {
							for (const auto& body : msg->bodies) {
								if (body.kind == Protocol::BodyKind::kRest) {
									heardRests[body.key.id] = body;
									std::cout << std::format("body {:08X} at rest, {} bones", body.key.id, body.bones.size()) << std::endl;
								}
							}
						}
						break;
					case Protocol::MessageType::kNpcHits:
						if (const auto msg = Protocol::DecodeNpcHits(data)) {
							for (const auto& hit : msg->hits) {
								std::cout << std::format("player {} hits {:08X} flags {:02X}", msg->hitter, hit.key.id, hit.flags) << std::endl;
								std::cout << std::format("npc {:08X} hit by player {} points {:.1f}", hit.key.id, msg->hitter, hit.points) << std::endl;  // the same, with how hard
							}
						}
						break;
					case Protocol::MessageType::kNpcDeaths:
						if (const auto msg = Protocol::DecodeNpcDeaths(data)) {
							for (const auto& death : msg->deaths) {
								std::cout << std::format("npc {:08X} died killer {}{}", death.key.id, death.killer, death.life != 0 ? std::format(" life {}", death.life) : "") << std::endl;
							}
						}
						break;
					case Protocol::MessageType::kPairs:
						if (const auto msg = Protocol::DecodePairs(data)) {
							const auto side = [](const Protocol::PairSide& a_side) {
								return a_side.player != 0 ? std::format("player:{}", a_side.player) : std::format("npc:{:08X}", a_side.npc.id);
							};
							for (const auto& pair : msg->pairs) {
								std::cout << std::format("pair from player {} attacker {} victim {} event {} kill {}", msg->sender, side(pair.attacker), side(pair.victim), pair.event,
											 (pair.flags & Protocol::kPairKill) != 0 ? 1 : 0)
										  << std::endl;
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
					case Protocol::MessageType::kHorseOwners:
						if (const auto msg = Protocol::DecodeHorseOwners(data)) {
							for (const auto& one : msg->horses) {
								if (std::ranges::find(horseBook, one) == horseBook.end()) {
									std::cout << std::format("horse {:08X} of player {} is with player {}", one.id, one.player, one.by != 0 ? one.by : one.player) << std::endl;
								}
							}
							for (const auto& one : horseBook) {
								if (std::ranges::none_of(msg->horses, [&](const Protocol::HorseOwner& a_now) { return a_now.player == one.player && a_now.id == one.id; })) {
									std::cout << std::format("horse {:08X} of player {} is no more", one.id, one.player) << std::endl;
								}
							}
							horseBook = msg->horses;
							// Its own that others ride are let go of, and run again once they are back, as a game does.
							const auto was = std::exchange(lentOut, {});
							for (const auto& one : horseBook) {
								if (one.player == playerId && one.by != 0 && spawns.contains(one.id)) {
									lentOut.insert(one.id);
								}
							}
							Protocol::NpcClaims claims;
							for (const auto& [id, base] : spawns) {
								if (was.contains(id) != lentOut.contains(id)) {
									claims.claims.push_back({ { id, playerId }, lentOut.contains(id) ? Protocol::ClaimWhy::kRelease : Protocol::ClaimWhy::kHave });
								}
							}
							if (!claims.claims.empty()) {
								Net::Send(peer, Protocol::Encode(claims), true);
							}
						}
						break;
					case Protocol::MessageType::kHorseAnswer:
						if (const auto msg = Protocol::DecodeHorseAnswer(data)) {
							constexpr std::array<std::string_view, Protocol::HORSE_WORD_COUNT> WORDS{ "lent", "unknown", "own", "ridden", "taken", "ended" };
							std::cout << std::format("horse answer {}: {:08X} of player {}", WORDS[static_cast<std::size_t>(msg->word)], msg->id, msg->owner) << std::endl;
						}
						break;
					case Protocol::MessageType::kDropPlaced:
						if (const auto msg = Protocol::DecodeDroppedItem(data)) {
							if (msg->ownerId != playerId) {
								if (msg->dropId != 0) {
									othersDrops.insert(msg->dropId);
									if (!msg->made.empty()) {
										std::cout << std::format("drop {} of {:08X} by player {} has its own enchantment: {}", msg->dropId, msg->base, msg->ownerId, MadeWords::Text(msg->made)) << std::endl;
									}
								}
								const bool forUs = msg->dropId != 0 && msg->receiverId == playerId;
								if (forUs) {
									std::cout << std::format("player {} gives us drop {}: {} x {:08X}{}", msg->ownerId, msg->dropId, msg->count, msg->base, msg->health > 1.0f ? std::format(" health={:.2f}", msg->health) : std::string{}) << (Protocol::StolenFrom(*msg) != 0 ? std::format(" from {:08X}", Protocol::StolenFrom(*msg)) : std::string{}) << std::endl;
								}
								if ((takesDrops || forUs) && msg->dropId != 0) {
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
					case Protocol::MessageType::kRemotePickups:
						if (const auto msg = Protocol::DecodePickupBatch(data)) {
							for (const auto& entry : msg->entries) {
								std::cout << std::format("player {} {} {:08X}", entry.playerId, entry.kind == Protocol::Pickup::kHarvested ? "harvested" : "took", entry.ref) << std::endl;
							}
						}
						break;
					case Protocol::MessageType::kDropGone:
						if (const auto msg = Protocol::DecodeDropGone(data)) {
							othersDrops.erase(msg->dropId);
							std::cout << std::format("drop {} gone to player {}{}", msg->dropId, msg->takerId, msg->takerId == playerId ? " (ours)" : "") << std::endl;
						}
						break;
					case Protocol::MessageType::kDowned:
						if (const auto msg = Protocol::DecodeDowned(data)) {
							std::cout << std::format("player {} is {}", msg->player, msg->state == 0 ? std::string{ "up" } : msg->state == 1 ? std::format("down, {} s left", msg->secondsLeft) : std::string{ "getting up" }) << std::endl;
							if (helps && msg->state == 1 && msg->player != playerId) {
								Net::Send(peer, Protocol::Encode(Protocol::HelpUp{ msg->player }), true);
							}
						}
						break;
					case Protocol::MessageType::kGroupDown:
						if (const auto msg = Protocol::DecodeGroupDown(data); msg && msg->kind == Protocol::GroupDown::kStart && isDown && msg->down == downs) {
							std::cout << (msg->spot ? std::format("everybody is down: starts again at {:.0f} {:.0f} {:.0f}", msg->at.x, msg->at.y, msg->at.z) : std::string{ "everybody is down: gets up where it lies" }) << std::endl;
							if (msg->spot) {
								walker.Put({ msg->at.x, msg->at.y, msg->at.z }, 0);
							}
							isDown = false;
							Net::Send(peer, Protocol::Encode(Protocol::Downed{ .state = 0, .sentMs = Protocol::SentMs(now) }), true);
						}
						break;
					case Protocol::MessageType::kRestState:
						if (const auto msg = Protocol::DecodeRestState(data)) {
							std::cout << std::format("rest ask {} by player {} hours {} phase {} end {} passed {:.2f} by {}", msg->ask, msg->asker, msg->hours, msg->phase, msg->end, msg->passed, msg->by);
							for (const auto& entry : msg->players) {
								std::cout << std::format(" {}:{}/{}", entry.player, static_cast<int>(entry.word), static_cast<int>(entry.block));
							}
							std::cout << std::endl;
							restStands = msg->ask != 0 ? msg->phase <= Protocol::RestState::kResting : restStands;
							if (msg->ask != 0 && std::exchange(restAsk, msg->ask) != msg->ask) {
								nextRestSelf = now + std::chrono::seconds(2);
								Net::Send(peer, Protocol::Encode(Protocol::RestSelf{ restSelf }), true);
								if (restAll != Protocol::RestWord::kNone && msg->asker != playerId) {
									Net::Send(peer, Protocol::Encode(Protocol::RestAnswer{ msg->ask, restAll }), true);
								}
							}
							if (msg->phase == Protocol::RestState::kPassed && msg->by == playerId) {
								if (clock) {
									clockFrom += msg->passed;
									nextClock = now;
								}
								Net::Send(peer, Protocol::Encode(Protocol::RestDo{ .ask = msg->ask, .what = Protocol::RestDo::kPassed }), true);
							}
						}
						break;
					case Protocol::MessageType::kRemoteRefState:
						if (const auto msg = Protocol::DecodeRefState(data)) {
							std::cout << std::format("door {:08X} open {} by player {} locked {}", msg->refId, msg->open, msg->playerId, msg->locked) << std::endl;
						}
						break;
					case Protocol::MessageType::kPlayerHits:
						if (const auto msg = Protocol::DecodePlayerHits(data)) {
							Protocol::HealsRestored back{ .healer = msg->sender, .run = msg->run };
							for (const auto& hit : msg->hits) {
								if (Protocol::FromSender(hit)) {
									back.heals.push_back({ hit.seq, healsBack });
									std::cout << std::format("helped by player {} item {:08X} index {} magnitude {:.1f} power {:.2f}", msg->sender, hit.item, hit.index, hit.magnitude, hit.power) << std::endl;
								} else {
									std::cout << std::format("hit by player {} npc {:08X} item {:08X} magnitude {:.1f}", msg->sender, hit.attacker.id, hit.item, hit.magnitude) << std::endl;
								}
							}
							if (healsBack > 0.0f && !back.heals.empty()) {
								Net::Send(peer, Protocol::Encode(back), true);
							}
						}
						break;
					case Protocol::MessageType::kHealsRestored:
						if (const auto msg = Protocol::DecodeHealsRestored(data)) {
							for (const auto& heal : msg->heals) {
								std::cout << std::format("heal {} restored {:.2f} of itself on player {}", heal.seq, heal.share, msg->sender) << std::endl;
							}
						}
						break;
					case Protocol::MessageType::kRules:
						if (const auto msg = Protocol::DecodeRules(data)) {
							std::cout << std::format("rules friendly fire {} down {} s difficulty {}", msg->friendlyFire ? "on" : "off", msg->downSeconds,
											 msg->difficulty == Protocol::Rules::OWN_DIFFICULTY ? std::string{ "own" } : std::to_string(msg->difficulty))
									  << (msg->duels ? " duels" : "") << (msg->groupUp ? "" : " no new start") << std::endl;
						}
						break;
					case Protocol::MessageType::kBring:
						if (const auto msg = Protocol::DecodeBring(data); msg && msg->kind == Protocol::Bring::kAnswer) {
							std::cout << std::format("player {} answers bring {}", msg->from, msg->answer) << std::endl;
						}
						break;
					case Protocol::MessageType::kDuelNews:
						if (const auto msg = Protocol::DecodeDuelNews(data)) {
							std::cout << std::format("duel {} {} {}", Protocol::Name(msg->what), msg->first, msg->second) << std::endl;
						}
						break;
					case Protocol::MessageType::kSneakSelf:
						if (const auto msg = Protocol::DecodeSneakSelf(data)) {
							std::cout << std::format("player {} sneaks skill {:.1f} noise {:.2f} weight {:.1f} light {:.0f} flags {:02X}", msg->player, msg->skill, msg->noise, msg->weight,
											 msg->light, msg->flags)
									  << std::endl;
						}
						break;
					case Protocol::MessageType::kSneakSeen:
						if (const auto msg = Protocol::DecodeSneakSeen(data)) {
							for (const auto& npc : msg->npcs) {
								std::cout << std::format("npc {:08X} of player {} noticed us {} ({})", npc.key.id, msg->player, npc.level > 0 ? "yes" : "no", npc.level) << std::endl;
							}
						}
						break;
					case Protocol::MessageType::kBlowDamage:
						if (const auto msg = Protocol::DecodeBlowDamage(data)) {
							std::cout << std::format("blows of player {} right {:.1f} left {:.1f}", msg->player, msg->right, msg->left) << std::endl;
						}
						break;
					case Protocol::MessageType::kRemoteActions:
						if (const auto msg = Protocol::DecodeRemoteActions(data)) {
							for (const auto& action : msg->actions) {
								if (action.event.contains("ttack")) {  // attackStart, attackPowerStart...: its swings and shots
									std::cout << std::format("player {} does {}", msg->playerId, action.event) << std::endl;
								}
							}
						}
						break;
					case Protocol::MessageType::kShots:
						if (const auto msg = Protocol::DecodeShots(data)) {
							for (const auto& shot : msg->shots) {
								if (shot.player != 0) {
									std::cout << std::format("shot of player {} projectile {:08X}", shot.player, shot.projectile) << std::endl;
								}
							}
						}
						break;
					case Protocol::MessageType::kRemoteStatus:
						if (const auto msg = Protocol::DecodeRemoteStatus(data); msg && std::exchange(levels[msg->playerId], msg->status.level) != msg->status.level) {
							std::cout << std::format("player {} is level {}", msg->playerId, msg->status.level) << std::endl;
						}
						break;
					case Protocol::MessageType::kSkillShare:
						if (const auto msg = Protocol::DecodeSkillShare(data)) {
							std::cout << std::format("player {} earned {:.2f} XP of combat skills", msg->player, msg->xp) << std::endl;
						}
						break;
					case Protocol::MessageType::kQuestRules:
						if (const auto msg = Protocol::DecodeQuestRules(data)) {
							std::cout << std::format("heard {} rule(s) of the host's files", msg->rules.size()) << std::endl;
						}
						break;
					case Protocol::MessageType::kQuestAnswer:
						if (const auto msg = Protocol::DecodeQuestBatch(data)) {
							for (const auto& e : msg->entries) {
								if (e.value == Protocol::QuestEntry::kRefused) {
									std::cout << std::format("our word on quest {:08X} stage {} is refused", e.questId, e.index) << std::endl;
								}
							}
						}
						break;
					case Protocol::MessageType::kSideRows:
						if (const auto msg = Protocol::DecodeSideRows(data)) {
							std::cout << std::format("heard {} mark(s) of stories with two sides{}", msg->marks.size(), msg->first ? ", a set begun" : "") << std::endl;
						}
						break;
					case Protocol::MessageType::kSides:
						if (const auto msg = Protocol::DecodeSides(data)) {
							std::cout << std::format("heard sides, {} of them, answer to word {}", msg->sides.size(), msg->turn) << std::endl;
							for (const auto& one : msg->sides) {
								std::cout << std::format("heard story {} side {} {} by player {}{}", one.story, one.side == Protocol::kSideA ? "a" : one.side == Protocol::kSideB ? "b" : one.side == Protocol::kBothSides ? "both" : "none",
												 one.apart ? "apart" : "with", one.by, one.split ? ", somebody apart" : "")
										  << std::endl;
							}
						}
						break;
					case Protocol::MessageType::kSideAsk:
						if (const auto msg = Protocol::DecodeSideAsk(data)) {
							std::cout << std::format("heard player {} is about to choose in story {}{}", msg->playerId, msg->story, msg->crown ? ", with the crown" : "") << std::endl;
						}
						break;
					case Protocol::MessageType::kQuestPlan:
						if (const auto msg = Protocol::DecodeQuestPlan(data)) {
							for (const auto& one : msg->entries) {
								std::cout << std::format("heard quest {:08X} looks like {:016X}", one.questId, one.print) << std::endl;
							}
						}
						break;
					case Protocol::MessageType::kRemoteQuestGifts:
						if (const auto msg = Protocol::DecodeQuestGifts(data)) {
							for (const auto& g : msg->gifts) {
								std::cout << std::format("heard gift of {:08X} stage {} item {:08X} x{} from {:08X} by player {}", g.questId, g.stage, g.itemId, g.count, g.giver, msg->playerId) << std::endl;
							}
						}
						break;
					case Protocol::MessageType::kFriendRunAnswer:
						if (const auto msg = Protocol::DecodeFriendRunAnswer(data)) {
							std::cout << std::format("heard answer {} on {:08X}", msg->answer, msg->questId) << std::endl;
						}
						break;
					case Protocol::MessageType::kRemoteQuestRun:
					case Protocol::MessageType::kFriendRun:
						if (auto msg = Protocol::DecodeQuestRun(data)) {
							const bool  asked = Protocol::PeekType(data) == Protocol::MessageType::kFriendRun;
							std::string fills;
							for (const auto& f : msg->fills) {
								fills += std::format(" {}={:08X}", f.aliasId, f.refId);
							}
							std::cout << std::format("heard {} of {:08X} flags {}{}", asked ? "start" : "run", msg->questId, msg->flags, fills) << std::endl;
							if (asked && takeStarts && (msg->flags & Protocol::QuestRun::kFilled) != 0) {
								Net::Send(peer, Protocol::Encode(Protocol::FriendRunAnswer{ msg->playerId, msg->questId, msg->run, Protocol::FriendRunAnswer::kTaken }), true);
								msg->run = ++runNumber;
								msg->flags = static_cast<std::uint8_t>(Protocol::QuestRun::kFilled | (msg->questId == *takeStarts ? Protocol::QuestRun::kFresh : 0));
								Net::Send(peer, Protocol::Encode(*msg, Protocol::MessageType::kQuestRun), true);
							}
						}
						break;
					case Protocol::MessageType::kRemoteQuests:
						if (const auto msg = Protocol::DecodeQuestBatch(data)) {
							for (const auto& e : msg->entries) {
								if (e.kind == Protocol::QuestEntry::kStage) {
									std::cout << std::format("heard quest {:08X} stage {}", e.questId, e.index) << std::endl;
								}
							}
						}
						break;
					case Protocol::MessageType::kRemoteClock:
						if (const auto msg = Protocol::DecodeClockState(data); msg && msg->weather != heardWeather) {
							heardWeather = msg->weather;
							std::cout << std::format("sky of player {} world {:08X} weather {:08X}", msg->playerId, msg->worldspace, msg->weather) << std::endl;
						}
						break;
					case Protocol::MessageType::kRemoteWeatherAsk:
						if (const auto msg = Protocol::DecodeWeatherAsk(data)) {
							if (msg->release) {
								std::cout << std::format("weather let go by player {}", msg->playerId) << std::endl;
							} else {
								std::cout << std::format("weather asked by player {} {:08X} {} world {:08X}", msg->playerId, msg->weather, msg->held ? "held" : "once", msg->worldspace) << std::endl;
							}
							// The sky the owner's game would have: a held one until its asker lets it go, one not held for good.
							if (clock && msg->release && msg->playerId == weatherAskedBy) {
								weatherAskedBy = 0;
								clock->weather = ownWeather;
								nextClock = now;
							} else if (clock && !msg->release && msg->worldspace == clock->worldspace) {
								weatherAskedBy = msg->held ? msg->playerId : 0;
								ownWeather = msg->held ? ownWeather : msg->weather;
								clock->weather = msg->weather;
								nextClock = now;
							}
						}
						break;
					case Protocol::MessageType::kRemoteLine:
						// The lines of an NPC another player talks with, by their texts' hashes (as the game's dev command `talk` says
						// them), all of them so far in the order they came: a line missed, said twice or out of turn shows.
						if (const auto msg = Protocol::DecodeLine(data); msg && msg->kind == Protocol::Line::kSay && msg->speakerKind != Protocol::Line::kNear) {
							std::uint32_t hash = 2166136261u;
							for (const unsigned char c : msg->text) {
								hash = (hash ^ c) * 16777619u;
							}
							if (msg->speakerKind == Protocol::Line::kTalker) {
								std::cout << std::format("heard player {} pick {:08X}", msg->playerId, hash) << std::endl;
								break;
							}
							auto& lines = heardLines[msg->speaker];
							lines += std::format(" {:08X}", hash);
							std::cout << std::format("heard {:08X} say {}:{}", msg->speaker, lines.size() / 9, lines) << std::endl;
						}
						break;
					case Protocol::MessageType::kSessionLevel:
						if (const auto msg = Protocol::DecodeSessionLevel(data)) {
							std::cout << std::format("sessionlevel {} rule {}", msg->level, static_cast<int>(msg->rule)) << std::endl;
						}
						break;
					case Protocol::MessageType::kZoneLevels:
						if (const auto msg = Protocol::DecodeZoneLevels(data)) {
							for (const auto& zone : msg->zones) {
								std::cout << std::format("zone {:08X} level {}", zone.zone, zone.level) << std::endl;
							}
						}
						break;
					case Protocol::MessageType::kSessionRolls:
						if (const auto msg = Protocol::DecodeRolls(data)) {
							for (const auto& roll : msg->rolls) {
								lives[roll.ref] = roll.life;
								std::cout << std::format("roll {:08X} base {:08X} pick {:08X} life {}{}", roll.ref, roll.original, roll.pick, roll.life,
											 (roll.flags & Protocol::kRollDead) != 0 ? " dead" : "")
										  << std::endl;
							}
						}
						break;
					case Protocol::MessageType::kRemoteChat:
						// Counts only, as for an NPC's lines: a real player may be in the session. The bot's own come back too.
						if (const auto msg = Protocol::DecodeChatLine(data)) {
							std::cout << std::format("chat {} player {}: line {}, {} characters", msg->playerId == playerId ? "own" : "from", msg->playerId, ++chatsHeard[msg->playerId],
											 Name::Characters(msg->text))
									  << std::endl;
						}
						break;
					case Protocol::MessageType::kChatRefused:
						if (const auto msg = Protocol::DecodeChatRefusal(data)) {
							std::cout << std::format("chat refused line {}: {}", msg->number, msg->reason == Protocol::ChatRefusal::kTooFast ? "too fast" : "not allowed") << std::endl;
						}
						break;
					case Protocol::MessageType::kTriggersDone:
						if (const auto msg = Protocol::DecodeTriggersDone(data)) {
							for (const auto ref : msg->refs) {
								std::cout << std::format("trigger {:08X} set off (kept)", ref) << std::endl;
							}
						}
						break;
					case Protocol::MessageType::kPing:
						if (const auto msg = Protocol::DecodePing(data)) {
							std::cout << std::format("ping from player {}: {} {:X} cell {:08X} world {:08X} at {:.0f},{:.0f},{:.0f}", msg->playerId,
											 msg->kind == Protocol::PingKind::kSpot ? "spot" : msg->kind == Protocol::PingKind::kPlayer ? "player" : "thing", msg->target, msg->cell,
											 msg->worldspace, msg->x, msg->y, msg->z)
									  << std::endl;
						}
						break;
					case Protocol::MessageType::kPingWord:
						if (const auto msg = Protocol::DecodePingWord(data)) {
							using Word = Protocol::PingWord;
							std::cout << (msg->word == Word::kPassedOn ? std::string{ "ping words: passed on here" } :
										  msg->about != 0 ? std::format("player {} is on their way to the ping of player {}", msg->playerId, msg->about) :
																		 std::format("ping word from player {}: {}", msg->playerId,
																			 msg->word == 1 ? "enemy" : msg->word == 2 ? "going" : msg->word == Word::kGone ? "gone" : std::to_string(msg->word)))
									  << std::endl;
						}
						break;
					case Protocol::MessageType::kWaypoint:
						if (const auto msg = Protocol::DecodeWaypoint(data)) {
							std::cout << (msg->worldspace == 0 ? std::format("waypoint of player {}: none", msg->playerId) :
																 std::format("waypoint of player {}: world {:08X} at {:.0f},{:.0f},{:.0f}", msg->playerId, msg->worldspace, msg->x, msg->y, msg->z))
									  << std::endl;
						}
						break;
					case Protocol::MessageType::kRemoteTraps:
						if (const auto msg = Protocol::DecodeTrapBatch(data)) {
							for (const auto& e : msg->entries) {
								std::cout << std::format("trap {:08X} base {:08X} kind {} phase {} player {}{}", e.ref, e.base, static_cast<int>(e.kind), e.phase, e.playerId,
											 msg->catchUp ? " (kept)" : "")
										  << std::endl;
							}
						}
						break;
					case Protocol::MessageType::kRemoteAltars:
						if (const auto msg = Protocol::DecodeAltarBatch(data)) {
							if (msg->all) {
								altarSession = msg->session;
							}
							if (msg->last) {
								altarStamp = (std::max)(altarStamp, msg->stamp);
								std::string handed;
								for (const auto& one : msg->handed) {
									handed += std::format(" {:08X}:{}", one.base, one.count);
								}
								std::cout << std::format("altars asked: number {}, handed{}", msg->stamp, handed.empty() ? " nothing" : handed) << std::endl;
							}
							for (const auto& altar : msg->altars) {
								altarWords[altar.ref] = altar.things;
								std::string things;
								for (const auto& one : altar.things) {
									things += std::format(" {:08X}:{}", one.base, one.count);
								}
								std::cout << std::format("altar {:08X} player {} has{}{}", altar.ref, altar.playerId, things.empty() ? " nothing" : things, msg->last ? " (kept)" : "") << std::endl;
							}
						}
						break;
					case Protocol::MessageType::kUseMarks:
					case Protocol::MessageType::kPieceMarks:
						if (const auto msg = Protocol::DecodeUseMarks(data)) {
							for (const auto& mark : msg->marks) {
								std::cout << std::format("piece {:08X} {} event {} cell {:08X}", mark.ref,
											 mark.on == Protocol::UseMark::kEnabled ? "on" : mark.on == Protocol::UseMark::kDisabled ? "off" : "-",
											 mark.event.empty() ? "-" : mark.event, mark.cell)
										  << std::endl;
							}
						}
						break;
					case Protocol::MessageType::kPuzzleWords:
						if (const auto msg = Protocol::DecodePuzzles(data)) {
							std::string line = std::format("puzzle {} thing(s){}", msg->group.parts.size(), msg->moved ? " moved on" : "");
							for (const auto& part : msg->group.parts) {
								line += std::format(" {:08X}", part.ref);
								for (const auto& script : part.scripts) {
									line += std::format(" {}:{}", script.type, script.state.empty() ? "-" : script.state);
								}
							}
							std::cout << line << std::endl;
						}
						break;
					case Protocol::MessageType::kRemoteLoot:
						if (const auto msg = Protocol::DecodeLootBatch(data)) {
							for (const auto& e : msg->entries) {
								std::cout << std::format("loot {:08X} {} {:08X} x{} player {}{}", e.holderId, e.Puts() ? "put" : e.kind == Protocol::LootEntry::kEmptied ? "emptied" : "take",
											 e.itemId, e.count, e.playerId, e.stolenFrom != 0 ? std::format(" from {:08X}", e.stolenFrom) : std::string{})
										  << (e.marks.Plain() ? std::string{} : " marked: " + MadeWords::MarksText(e.marks))
										  << std::endl;
							}
						}
						break;
					case Protocol::MessageType::kLootAnswer:
						if (const auto msg = Protocol::DecodeLootBatch(data)) {
							constexpr std::array<std::string_view, 4> WHY{ "busy", "full", "refused", "closed" };
							for (const auto& e : msg->entries) {
								std::cout << std::format("loot not taken, {}: {:08X} {} {:08X} x{}", WHY[e.answer], e.holderId, e.Puts() ? "put" : "take", e.itemId, e.count) << std::endl;
							}
						}
						break;
					case Protocol::MessageType::kHouseRights:
						if (const auto msg = Protocol::DecodeHouseRights(data)) {
							std::string closed, held;
							for (const auto& one : msg->closed) {
								closed += std::format("{}{:08X}", closed.empty() ? "" : ",", one.house);
							}
							for (const auto id : msg->held) {
								held += std::format("{}{:08X}", held.empty() ? "" : ",", id);
							}
							std::cout << std::format("houses closed={} held={}", closed.empty() ? "none" : closed, held.empty() ? "none" : held) << std::endl;
							std::string claimed, refused;
							for (const auto& one : msg->claimed) {
								claimed += std::format("{}{:08X}:{}{}", claimed.empty() ? "" : ",", one.chest, one.closed ? "closed" : "open", one.ours ? ":ours" : "");
							}
							for (const auto& one : msg->refused) {
								refused += std::format("{}{:08X}:{}", refused.empty() ? "" : ",", one.chest, static_cast<unsigned>(one.why));
							}
							std::cout << std::format("chests claimed={} refused={}", claimed.empty() ? "none" : claimed, refused.empty() ? "none" : refused) << std::endl;
							if (!std::exchange(housesSaid, true)) {
								Net::Send(peer, Protocol::Encode(houseClaim), true);  // as each game does, before it hears of any loot
							}
						}
						break;
					case Protocol::MessageType::kRemoteCrimeNews:
						if (const auto msg = Protocol::DecodeCrimeNews(data)) {
							std::cout << std::format("crime player {} {} {:08X} gold {}", msg->player,
											 msg->kind == Protocol::CrimeNews::kBounty ? "bounty" : msg->kind == Protocol::CrimeNews::kCleared ? "cleared" : "jailed", msg->hold, msg->gold)
									  << std::endl;
						}
						break;
					case Protocol::MessageType::kRemoteActivate:
						if (const auto msg = Protocol::DecodeActivation(data)) {
							std::cout << std::format("use {:08X} player {} lent {}{}", msg->refId, msg->playerId, msg->lent.size(),
											 msg->kind == Protocol::Activation::kTrigger ? " trigger" : "") << std::endl;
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
					kept.clear();
					scenes.clear();
					allies.clear();
					makers.clear();
					mount = 0;
					spawns.clear();
					lentOut.clear();
					horseBook.clear();
					spawnBodies.clear();
					itsAllies = false;
					itsSights.clear();
					offeredDrops.clear();
					othersDrops.clear();
					isDown = false;
					held.Left();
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
			const auto ms = BotScript::MsSince(*scriptFrom, now);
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
				auto        action = words.empty() ? std::nullopt : BotScript::ParseAction(words, why);
				if (!action && !words.empty()) {
					std::cout << "refused '" << line << "': " << why << std::endl;
				}
				if (action && relative) {
					BotScript::Offset(*action, { cx, cy, cz });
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
		if (openingEnds && now >= *openingEnds) {
			openingEnds.reset();
			goApart(false);
		}

		// Where its walker is and how it goes.
		const auto walks = [&](Protocol::PlayerState& state) {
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
		};

		// In its own opening: where it is, for others in theirs, as a game says it (OpeningGhosts.cpp): as often as in the world
		// from the keep on, once a second before.
		if (apart && now >= nextOpening) {
			nextOpening = now + (openingPlace >= Protocol::OpeningPart::kKeep ? std::chrono::milliseconds(50) : std::chrono::milliseconds(1000));
			Protocol::PlayerState state;
			state.sequence = ++sequence;
			state.cell = cell;
			state.worldspace = cell ? 0 : worldspace;
			state.sentMs = Protocol::SentMs(now);
			walks(state);
			Net::Send(peer, openingPart(Protocol::Encode(state)), false);
			if (now >= nextOpeningLooks) {
				nextOpeningLooks = now + std::chrono::seconds(5);
				sendLooks();
			}
		}

		// Twenty states a second (none while in its own opening): where the walker is (or the recording's sample), and how it moves.
		if (now >= nextState && !apart) {
			nextState = now + std::chrono::milliseconds(50);
			Protocol::PlayerState state;
			state.sequence = ++sequence;
			state.cell = cell;
			state.worldspace = cell ? 0 : worldspace;
			state.sentMs = Protocol::SentMs(now);
			if (!replay.empty()) {
				const auto playedMs = BotScript::MsSince(*scriptFrom, now);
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
				walks(state);
			}
			Net::Send(peer, Protocol::Encode(state), false);
			// The NPCs it took over walk on the way they faced, at a walk's pace.
			if (!runs.empty()) {
				Protocol::NpcStates states;
				for (const auto id : runs) {
					auto& npc = lastHeard[id];
					constexpr float WALK = 80.0f;
					const auto      step = WALK * 0.05f;
					npc.state.x += std::sin(npc.state.heading) * step;
					npc.state.y += std::cos(npc.state.heading) * step;
					npc.state.speed = WALK;
					npc.state.direction = 0;
					++npc.state.sequence;
					npc.state.sentMs = Protocol::SentMs(now);
					states.npcs.push_back(npc);
					sayWatched(watches[id], npc, playerId, now);
				}
				Net::Send(peer, Protocol::Encode(states), false);
			}
			// Its spawns and the NPCs it keeps stand beside it, on foot, in a row; while it swims they do. The one it rides is under it.
			if (!spawns.empty() || !kept.empty()) {
				Protocol::NpcStates states;
				++spawnSequence;
				float beside = 0.0f;
				const auto stand = [&](const Protocol::NpcKey& a_key, std::uint32_t a_base) {
					auto at = state;
					at.sequence = spawnSequence;
					if (mount != 0 && mountOwner == playerId && a_key == Protocol::NpcKey{ mount, playerId }) {
						at.flags = 0;
						states.npcs.push_back({ .key = a_key, .base = a_base, .state = at });
						return;
					}
					at.flags = state.flags & (Protocol::kSwimming | Protocol::kWeaponDrawn);  // draw on: theirs are out too
					beside += 90.0f;
					at.x += beside;
					states.npcs.push_back({ .key = a_key, .base = a_base, .state = at });
				};
				for (const auto& [id, base] : spawns) {
					if (!lentOut.contains(id)) {
						stand({ id, playerId }, base);
					}
				}
				for (const auto& [id, base] : kept) {
					stand({ id, 0 }, base);
					if (const auto mark = marks.find(id); mark != marks.end()) {
						states.npcs.back().graph.mark = mark->second;
					}
				}
				Net::Send(peer, Protocol::Encode(states), false);
			}
		}
		// A down goes on: said again every 5 s while it waits, as a game does.
		if (isDown && now >= nextDown) {
			nextDown = now + std::chrono::seconds(5);
			Net::Send(peer, Protocol::Encode(Protocol::Downed{ .state = 1, .secondsLeft = 30, .sentMs = Protocol::SentMs(now) }), true);
		}
		// Who goes with its player (ally, allies on): said again every 5 s, as a game does.
		if ((!allies.empty() || itsAllies) && now >= nextAllies) {
			nextAllies = now + std::chrono::seconds(5);
			sendAllies();
		}
		// What its NPCs have noticed (seen): said again every 2 s, as a game does.
		if (!itsSights.empty() && now >= nextSights) {
			nextSights = now + std::chrono::seconds(2);
			for (const auto& [who, level] : itsSights) {
				Net::Send(peer, Protocol::Encode(Protocol::SneakSeen{ who.first, { { key(who.second), level } } }), true);
			}
		}
		// Talk goes on: said again every 2 s, as a game does while the conversation lasts.
		if (now >= nextScenes && !apart) {
			nextScenes = now + std::chrono::seconds(2);
			for (const auto& [id, said] : scenes) {
				Net::Send(peer, Protocol::Encode(said), true);
			}
		}
		if (now >= nextTalk && !apart) {
			nextTalk = now + std::chrono::seconds(2);
			for (const auto ref : talking) {
				Net::Send(peer, Protocol::Encode(Protocol::Talk{ ref, true }), true);
			}
		}
		if (restStands && now >= nextRestSelf) {
			nextRestSelf = now + std::chrono::seconds(2);
			Net::Send(peer, Protocol::Encode(Protocol::RestSelf{ restSelf }), true);
		}
		// The session's clock, as its owner's game says it: every 5 s, and at once when its weather changes.
		if (clock && now >= nextClock) {
			nextClock = now + std::chrono::seconds(5);
			const auto hours = std::chrono::duration<float>(now - clockAt).count() * clock->timeScale / 3600.0f;
			const auto total = clockFrom + hours;
			clock->gameHour = std::fmod(total, 24.0f);
			clock->daysPassed = 1.0f + total / 24.0f;
			Net::Send(peer, Protocol::Encode(*clock), true);
		}
		if (scriptFrom && welcomed) {
			const auto at = std::chrono::duration<double>(now - *scriptFrom).count();
			if (const bool menu = at >= menuFrom && at < menuTo; menu != inMenu) {
				inMenu = menu;
				itsStatus.flags ^= Protocol::kStatusInMenu;
				Net::Send(peer, Protocol::Encode(itsStatus), true);
				std::cout << (menu ? "in a menu" : "out of the menu") << std::endl;
			}
		}
		for (auto& [id, watch] : watches) {
			if (const auto what = watch.Tick(now)) {
				std::cout << std::format("npc {:08X} {}", id, *what) << std::endl;
			}
		}
		// as a game does: 32 parts a second (Session.cpp), here one each 30 ms
		if (now >= nextMod && welcomed) {
			if (const auto part = modsOut.Next()) {
				nextMod = now + std::chrono::milliseconds(30);
				Net::Send(peer, Protocol::Encode(*part), true);
			}
		}
		if (now >= nextBeat) {
			nextBeat = now + std::chrono::seconds(1);
			Net::Send(peer, Protocol::Encode(Protocol::Heartbeat{ ++beats }, Protocol::MessageType::kHeartbeat), false);
		}
	}

	if (peer && result == 0) {
		// Said again until the server answers, as the game does (NetClient): one lost on the way would read as a lost connection.
		enet_peer_disconnect(peer, Net::GOODBYE);
		ENetEvent  event;
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
		while (std::chrono::steady_clock::now() < deadline && enet_host_service(host, &event, 50) >= 0) {
			if (event.type == ENET_EVENT_TYPE_RECEIVE) {
				enet_packet_destroy(event.packet);
			} else if (event.type == ENET_EVENT_TYPE_DISCONNECT) {
				break;
			}
		}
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
	return result == 0 && refused ? 6 : result;
}
