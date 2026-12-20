#include "DevCommands.h"

#include "BugReport.h"
#include "Config.h"
#include "CrashWatch.h"
#include "game/Menu.h"
#include "DevLine.h"
#include "FirstTest.h"
#include "Protocol.h"
#include "Redact.h"
#include "game/ActorEngine.h"
#include "game/Console.h"
#include "game/DropSync.h"
#include "game/Face.h"
#include "game/FriendMarkers.h"
#include "game/Bodies.h"
#include "game/Furniture.h"
#include "game/LooseObjects.h"
#include "game/GameThread.h"
#include "game/HelpBoxes.h"
#include "game/LocalPlayer.h"
#include "game/Conversations.h"
#include "game/LootSync.h"
#include "game/MapShare.h"
#include "game/TravelTogether.h"
#include "game/NpcSync.h"
#include "game/PlayerActions.h"
#include "game/Pickups.h"
#include "game/QuestRewards.h"
#include "game/QuestSync.h"
#include "game/Traps.h"
#include "game/RemotePlayers.h"
#include "game/Riding.h"
#include "game/Allies.h"
#include "game/PlayerHits.h"
#include "game/Damage.h"
#include "game/Effects.h"
#include "game/Downed.h"
#include "game/Pairs.h"
#include "game/Reactions.h"
#include "game/Knocks.h"
#include "game/Party.h"
#include "game/Shots.h"
#include "game/StandInPeace.h"
#include "game/VirtualKeys.h"
#include "game/PathTo.h"
#include "game/VirtualPad.h"
#include "game/Water.h"
#include "game/WorldClock.h"
#include "game/WorldObjects.h"
#include "net/Session.h"
#include "steam/Steam.h"
#include "steam/SteamProbe.h"

namespace DevCommands
{
	namespace
	{
		using Clock = std::chrono::steady_clock;

		std::string game = "?";
		std::string addressLibrary = "?";
		FirstTest   firstTest;

		// status: one line of key=value, never a name or a Steam id (the rig's logs keep it). callbacks= tells a game that
		// never runs Steam's callbacks (stays 0) from Steam not answering (it counts up, the lobby still doesn't come).
		std::string Status(std::string_view)
		{
			const auto steam = Steam::Available();
			return std::format("skyrimcoop protocol={} game={} addrlib={} ticks={} steam={} loggedon={} app={} relay={} hosting={} lobby={} members={} callbacks={}",
				Protocol::VERSION, game, addressLibrary, GameThread::Ticks(), steam ? "ready" : "unavailable", Steam::LoggedOn(), Steam::AppId(),
				Steam::RelayStatus(), Steam::Hosting() ? 1 : 0, Steam::Lobby(), Steam::LobbyMembers(), Steam::CallbacksSeen());
		}

		// steam [host | stophost | join <lobby id> | expectjoin | leave | joinurl | why]
		std::string SteamCommand(std::string_view a_args)
		{
			const auto words = DevLine::Words(a_args);
			const auto what = words.empty() ? std::string_view{} : words[0];
			if (what == "why") {
				const auto why = Steam::Unavailable();
				return why.empty() ? "available" : why;
			}
			if (!Steam::Available()) {
				return "error: Steam is not available: " + Steam::Unavailable();
			}
			if (what == "host") {
				firstTest.AskedToHost(Clock::now());
				Steam::StartHosting(Config::Get().maxPlayers);
				logs::info("First test: asked Steam for a friends-only lobby");
				return "hosting";
			}
			if (what == "stophost") {
				Steam::StopHosting();
				return "stopped hosting";
			}
			if (what == "join" && words.size() == 2) {
				const auto id = DevLine::Number(words[1]);
				if (!id) {
					return "error: usage: steam join <lobby id>";
				}
				firstTest.AskedToJoin(Clock::now());
				logs::info("First test: asked to join lobby {}", *id);
				Steam::Join(*id);
				return "joining";
			}
			// A join that Steam itself starts (steam://joinlobby, an invite) is timed from here.
			if (what == "expectjoin") {
				firstTest.AskedToJoin(Clock::now());
				logs::info("First test: a join through Steam is expected");
				return "expecting";
			}
			if (what == "leave") {
				Steam::Leave();
				return "left";
			}
			if (what == "joinurl") {
				// Names our Steam id: an answer for the rig's script only, never logged.
				const auto url = Steam::JoinUrl();
				return url.empty() ? "error: no lobby of ours" : url;
			}
			return "error: usage: steam [host | stophost | join <lobby id> | expectjoin | leave | joinurl | why]";
		}

		// probe [send [count] | report | log | reset]
		std::string Probe(std::string_view a_args)
		{
			const auto words = DevLine::Words(a_args);
			if (!words.empty() && words[0] == "send") {
				const auto count = words.size() > 1 ? DevLine::Number(words[1]) : std::optional<std::uint64_t>{ 5 };
				if (!count || *count == 0 || *count > 1000) {
					return "error: usage: probe send [1-1000]";
				}
				return SteamProbe::Send(static_cast<std::uint32_t>(*count));
			}
			if (!words.empty() && words[0] == "reset") {
				SteamProbe::Reset();
				return "reset";
			}
			if (words.empty() || words[0] == "report") {
				return SteamProbe::Report(false);
			}
			if (words[0] == "log") {
				return SteamProbe::Report(true);  // the same, written in the log as well
			}
			return "error: usage: probe [send [count] | report | log | reset]";
		}

		// session [host | leave]: this game's part in the session (net/Session.h), one line, no names or Steam ids.
		std::string SessionCommand(std::string_view a_args)
		{
			const auto words = DevLine::Words(a_args);
			const auto what = words.empty() ? std::string_view{} : words[0];
			if (what == "host") {
				std::string why;
				return Session::Host(why) ? "hosting " + Session::Describe() : "error: " + why;
			}
			if (what == "leave") {
				Session::Leave("asked on the developer channel");
				return "left " + Session::Describe();
			}
			if (what.empty() || what == "status") {
				return Session::Describe();
			}
			return "error: usage: session [host | leave | status]";
		}

		// where: the player's place and movement as they are sent (LocalPlayer::Describe).
		std::string Where(std::string_view)
		{
			return LocalPlayer::Describe();
		}

		// forms [id <hex> | find <plugin> <hex> | place <plugin> | armor <plugin>]: the session's form IDs (net/FormsCommand.h).
		std::string MenuCommand(std::string_view a_args)
		{
			return Menu::Command(a_args);
		}

		// boxes [close]: the menus up that hold input, and close: a tutorial box closed the way the game closes it
		// (HelpBoxes.h). The rig's state guard asks it before it gives up on a box left open.
		std::string BoxesCommand(std::string_view a_args)
		{
			return HelpBoxes::Command(a_args);
		}

		std::string Forms(std::string_view a_args)
		{
			return Session::Forms(a_args);
		}

		// standins move on|off: the stand-ins are moved by the engine's own movement step, or placed each frame (ActorEngine.h).
		std::string StandIns(std::string_view a_args)
		{
			if (const auto words = DevLine::Words(a_args); !words.empty()) {
				if (words.size() != 2 || words[0] != "move" || (words[1] != "on" && words[1] != "off")) {
					return "error: usage: standins [move on|off]";
				}
				if (!ActorEngine::SetOn(words[1] == "on")) {
					return "error: the movement step is not hooked";
				}
				return ActorEngine::Describe();
			}
			return RemotePlayers::Describe();
		}

		// actions [equip <right|left|ammo|voice> <hex form id>]: what our player's graph did and was sent (PlayerActions),
		// and what each friend's stand-in played of theirs, holds, and did here (RemotePlayers::Actions); equip: the rig's
		// set-up of our player's hands.
		std::string ActionsCommand(std::string_view a_args)
		{
			const auto words = DevLine::Words(a_args);
			if (!words.empty() && words[0] == "equip") {
				return PlayerActions::Equip(a_args.substr(a_args.find("equip") + 5));
			}
			if (!words.empty()) {
				return "error: usage: actions [equip <right|left|ammo|voice> <hex form id>]";
			}
			return PlayerActions::Describe() + " | " + RemotePlayers::Actions();
		}

		// faces [nudge [undo]]: our player's face as it is read and was sent (Face), and each friend's on their stand-in
		// (RemotePlayers::Faces); nudge: the rig changes our face (a slider and the hair colour), undo puts it back.
		std::string FacesCommand(std::string_view a_args)
		{
			const auto words = DevLine::Words(a_args);
			if (!words.empty() && words[0] == "nudge") {
				return Face::Nudge(words.size() > 1 ? words[1] : std::string_view{});
			}
			if (!words.empty()) {
				return "error: usage: faces [nudge [undo]]";
			}
			return Face::Describe(Session::SessionFaceHash) + " | " + RemotePlayers::Faces(Session::SessionFaceHash);
		}

		std::string Npcs(std::string_view a_args)
		{
			return NpcSync::Describe(a_args);
		}

		// swim [find [radius]]: our player in water, each stand-in's and the copies' (Water::Command).
		std::string SwimCommand(std::string_view a_args)
		{
			return Water::Command(a_args);
		}

		// ride [find [radius] | base]: who rides what, ours and each rider another game says rides (Riding::Command).
		std::string RideCommand(std::string_view a_args)
		{
			return Riding::Command(a_args);
		}

		// party: our status (health, travelling, inside, the way in on the map, sent) and each friend's as it came
		// (Party::Command).
		std::string PartyCommand(std::string_view a_args)
		{
			return Party::Command(a_args);
		}

		// markers [span <degrees>]: what the compass, the names and the maps drew last (FriendMarkers::Command).
		std::string MarkersCommand(std::string_view a_args)
		{
			return FriendMarkers::Command(a_args);
		}

		// mapshare [ref <hex> | near [radius] [lacking] | add <hex>]: the map markers shared: ours read, sent, heard, put on our map, the notices; one
		// marker as our map has it; the markers near our player; one put on our map (MapShare::Command).
		std::string MapShareCommand(std::string_view a_args)
		{
			return MapShare::Command(a_args);
		}

		// travel [follow | go <marker hex> | topics]: trips said and heard, the offer standing, follows and refusals; `follow`
		// presses the follow key, `go` fast travels our player by the game's own call, `topics` lists an open talk's topics
		// (TravelTogether::Command).
		std::string TravelCommand(std::string_view a_args)
		{
			return TravelTogether::Command(a_args);
		}

		// sit [find <kind> [radius] | off <id>]: who sits in what, ours and each actor another game says is in furniture
		// (Furniture::Command).
		std::string SitCommand(std::string_view a_args)
		{
			return Furniture::Command(a_args);
		}

		// bodies [probe <id>]: the dead's falls and rests, ours and the runners' (Bodies::Command).
		std::string BodiesCommand(std::string_view a_args)
		{
			return Bodies::Command(a_args);
		}

		// objects [probe <id> | near [radius] | grab | held]: loose objects' holds, let-gos and rests, ours and the friends'
		// (LooseObjects::Command).
		std::string ObjectsCommand(std::string_view a_args)
		{
			return LooseObjects::Command(a_args);
		}

		// shots [find <kind> | last]: projectiles said and launched, natives ended (Shots::Command).
		std::string ShotsCommand(std::string_view a_args)
		{
			return Shots::Command(a_args);
		}

		// downed: our player's down (phase, essential flag, seconds left, counts) and each friend's (Downed::Describe).
		std::string DownedCommand(std::string_view)
		{
			return Downed::Describe();
		}

		// reactions: copies' hit reactions our player caused, sent to their runners, and a friend's played on the NPCs we run
		// (Reactions::Describe).
		std::string ReactionsCommand(std::string_view)
		{
			return Reactions::Describe();
		}

		// pairs [last | list | holds | find <kill|feed|any> | play <idle> <victim> [attacker]]: kill moves and other paired animations
		// said and played, actors held by them (Pairs::Command).
		std::string PairsCommand(std::string_view a_args)
		{
			return Pairs::Command(a_args);
		}

		// effects [last]: our player's magic on NPCs other games run, held back and sent; friends' put on the NPCs we run;
		// Slow Times shared (Effects::Command).
		std::string EffectsCommand(std::string_view a_args)
		{
			return Effects::Command(a_args);
		}

		// damage [reset | on <form id> | ours]: every loss of health dealt here, who to whom and how, and what is counted of it
		// (Damage::Command).
		std::string DamageCommand(std::string_view a_args)
		{
			return Damage::Command(a_args);
		}

		// allies: the NPCs that follow our player and friends', spared by friendly fire (Allies::Command).
		std::string AlliesCommand(std::string_view a_args)
		{
			return Allies::Command(a_args);
		}

		// playerhits [last | find]: what NPCs did to players by the one pipe (PlayerHits::Command).
		std::string PlayerHitsCommand(std::string_view a_args)
		{
			return PlayerHits::Command(a_args);
		}

		// knocks [last | list | holds | state <id> | push <id> <magnitude> [from] | paralyze <id> <on|off>]: knockdowns said and
		// played, actors held by them, asks (Knocks::Command).
		std::string KnocksCommand(std::string_view a_args)
		{
			return Knocks::Command(a_args);
		}

		// peace [targeting | find <base> [radius] | line <stand-in> [beyond] [width]]: the world leaving the stand-ins alone, what was turned away and told to stop, each stand-in's
		// ghost flag and what landed on it, our player's bounty (StandInPeace::Command).
		std::string PeaceCommand(std::string_view a_args)
		{
			return StandInPeace::Command(a_args);
		}

		std::string Strays(std::string_view)
		{
			return RemotePlayers::Strays();
		}

		std::string Graph(std::string_view a_args)
		{
			return RemotePlayers::Graph(a_args);
		}

		std::string Pad(std::string_view a_args)
		{
			return VirtualPad::Command(a_args);
		}

		std::string Keys(std::string_view a_args)
		{
			return VirtualKeys::Command(a_args);
		}

		std::string WalkTo(std::string_view a_args)
		{
			return VirtualPad::WalkTo(a_args);
		}

		// pathto ...: our player to a reference or a point on the navmesh, moved by the engine (PathTo.h).
		std::string PathTo(std::string_view a_args)
		{
			return PathTo::Command(a_args);
		}

		std::string LookAt(std::string_view a_args)
		{
			return VirtualPad::LookAt(a_args);
		}

		// pickinfo <refHex>: what the crosshair pick reads of a reference, and its own words (VirtualPad.h).
		std::string PickInfo(std::string_view a_args)
		{
			return VirtualPad::PickInfo(a_args);
		}

		// console [<ref id>.]<command>: runs a console command in this game, on that reference when one is named (the rig
		// places players with coc, saves with save, and locks, kills and starts fights with "<ref id>.lock" and the like).
		std::string ConsoleCommand(std::string_view a_args)
		{
			if (a_args.empty()) {
				return "error: usage: console <command>";
			}
			logs::info("Console: running a command from the developer channel: {}", Redact::OneLine(a_args));
			const std::string error = Console::Run(a_args, true);
			return error.empty() ? "ran" : "error: " + error;
		}

		// mainmenu: back to the main menu, as the pause menu's Quit to Main Menu (the engine's reset flag, RE::Main::resetGame,
		// which SKSE's Game.QuitToMainMenu sets): the world goes; nothing here leaves the session. The rig's way to a host
		// world that is new without loading a save on the host (a coc from the main menu after it). Not tried in a game yet:
		// the rig reads `where` for the main menu, and the session, after it.
		std::string MainMenu(std::string_view a_args)
		{
			if (!a_args.empty()) {
				return "error: usage: mainmenu";
			}
			const auto main = RE::Main::GetSingleton();
			if (!main) {
				return "error: the game's main object is not there";
			}
			if (!LocalPlayer::InWorld()) {
				return "error: not in the world";
			}
			logs::info("Dev: back to the main menu (the developer channel's mainmenu)");
			main->resetGame = true;
			return "ok";
		}

		// refs [near [radius [kind]] | refuse <on|off>] | ref <hex> | use <hex> | script <hex>: doors, locks and mechanisms (WorldObjects).
		std::string Refs(std::string_view a_args)
		{
			return WorldObjects::Command(a_args);
		}

		std::string Ref(std::string_view a_args)
		{
			return WorldObjects::One(a_args);
		}

		std::string UseCommand(std::string_view a_args)
		{
			return WorldObjects::Use(a_args);
		}

		std::string Script(std::string_view a_args)
		{
			return WorldObjects::Scripts(a_args);
		}

		// anims <hex> | enables <hex> [radius]: what a mechanism's use did near it (WorldObjects, UseRules)
		std::string AnimsCommand(std::string_view a_args)
		{
			return WorldObjects::Anims(a_args);
		}

		std::string EnablesCommand(std::string_view a_args)
		{
			return WorldObjects::Enables(a_args);
		}

		// quests [pick [n] | runpick <radiant|shared> [n] [plain|loc|event] | run <id> | start <id> [here | at <location>]] | quest <editor id or hex>: shared quests (QuestSync)
		std::string Quests(std::string_view a_args)
		{
			return QuestSync::Command(a_args);
		}

		std::string Quest(std::string_view a_args)
		{
			return QuestSync::One(a_args);
		}

		// rewards [list]: quest rewards for everyone (QuestRewards)
		std::string RewardsCommand(std::string_view a_args)
		{
			return QuestRewards::Command(a_args);
		}

		// clock [status] | clock pick <clear|cloudy|rain|snow> [n] | clock weather <hex> | clock release: the session's time and weather (WorldClock)
		std::string ClockCommand(std::string_view a_args)
		{
			return WorldClock::Command(a_args);
		}

		// loot [near [radius] | inv <hex> | take|put <holder> <item> <n> | find <kind>]: shared containers and loot (LootSync)
		std::string LootCommand(std::string_view a_args)
		{
			return LootSync::Command(a_args);
		}

		// drops [list | drop <item> <n> | take <drop id> | count <item> | ref <ref> | menu [open | close | <item>]]: items given by dropping them (DropSync)
		std::string DropsCommand(std::string_view a_args)
		{
			return DropSync::Command(a_args);
		}

		// pickups [near [radius] | pick <item|book|key|flora> [radius] | ref <ref> | take <ref>]: what players take from the world (Pickups)
		std::string PickupsCommand(std::string_view a_args)
		{
			return Pickups::Command(a_args);
		}

		// traps [near [radius] | pick <kind> [armed|spent] [radius] | ref <ref> | use <ref>]: world traps (Traps)
		std::string TrapsCommand(std::string_view a_args)
		{
			return Traps::Command(a_args);
		}

		// talk [status] | talk pick [n] | talk subs | talk topics (the open menu's rows and the topic picked): conversations, one player's seen and heard by the others (Conversations)
		std::string TalkCommand(std::string_view a_args)
		{
			return Conversations::Command(a_args);
		}

		// lines [status]: the lines said near a player (an NPC our game runs, out of a talk), ours and friends' (Conversations)
		std::string LinesCommand(std::string_view a_args)
		{
			return Conversations::Lines(a_args);
		}

		// report: writes the bug report now, as the menu's About page does (BugReport.h), and says where (the user's folder
		// as %USERPROFILE%). For the rig: the report's file can then be read back and checked for what it must not hold.
		std::string BugReportCommand(std::string_view)
		{
			const auto result = BugReport::Write(BugReport::Why::kDev);
			return result.written ? "report=" + result.shown : "error: " + result.error;
		}

		// crashtest <read|write|cpp|stack|abort|terminate> [thread]: crashes the game on purpose, for the crash report's rig
		// test (CrashReport.h). On the main thread (this handler runs there; the channel then times out waiting for it), or
		// with `thread` on a plain thread made for it. cpp always takes a thread of its own: the channel's guards would catch
		// a throw here. Dev channel only, as every command here.
		std::string CrashTest(std::string_view a_args)
		{
			constexpr std::pair<std::string_view, CrashWatch::Kind> KINDS[] = {
				{ "read", CrashWatch::Kind::kRead },
				{ "write", CrashWatch::Kind::kWrite },
				{ "cpp", CrashWatch::Kind::kCpp },
				{ "stack", CrashWatch::Kind::kStack },
				{ "abort", CrashWatch::Kind::kAbort },
				{ "terminate", CrashWatch::Kind::kTerminate },
			};
			const auto space = a_args.find(' ');
			const auto name = a_args.substr(0, space);
			const bool ownThread = space != std::string_view::npos && a_args.substr(space + 1) == "thread";
			for (const auto& [text, kind] : KINDS) {
				if (text != name) {
					continue;
				}
				if (kind == CrashWatch::Kind::kCpp || ownThread) {
					CrashWatch::CrashOnNewThread(kind);
					return "ok: crashing on a thread of its own";
				}
				CrashWatch::CrashNow(kind);
			}
			return "error: crashtest <read|write|cpp|stack|abort|terminate> [thread]";
		}

		struct Entry
		{
			std::string_view name;
			Handler          handler;
		};
		constexpr Entry COMMANDS[] = {
			{ "status", Status },
			{ "steam", SteamCommand },
			{ "probe", Probe },
			{ "session", SessionCommand },
			{ "forms", Forms },
			{ "where", Where },
			{ "menu", MenuCommand },
			{ "boxes", BoxesCommand },
			{ "standins", StandIns },
			{ "actions", ActionsCommand },
			{ "faces", FacesCommand },
			{ "swim", SwimCommand },
			{ "ride", RideCommand },
			{ "sit", SitCommand },
			{ "party", PartyCommand },
			{ "markers", MarkersCommand },
			{ "mapshare", MapShareCommand },
			{ "travel", TravelCommand },
			{ "peace", PeaceCommand },
			{ "objects", ObjectsCommand },
			{ "bodies", BodiesCommand },
			{ "shots", ShotsCommand },
			{ "pairs", PairsCommand },
			{ "effects", EffectsCommand },
			{ "damage", DamageCommand },
			{ "allies", AlliesCommand },
			{ "playerhits", PlayerHitsCommand },
			{ "downed", DownedCommand },
			{ "reactions", ReactionsCommand },
			{ "knocks", KnocksCommand },
			{ "strays", Strays },
			{ "npcs", Npcs },
			{ "graph", Graph },
			{ "pad", Pad },
			{ "walkto", WalkTo },
			{ "pathto", PathTo },
			{ "lookat", LookAt },
			{ "pickinfo", PickInfo },
			{ "keys", Keys },
			{ "console", ConsoleCommand },
			{ "mainmenu", MainMenu },
			{ "refs", Refs },
			{ "ref", Ref },
			{ "use", UseCommand },
			{ "script", Script },
			{ "anims", AnimsCommand },
			{ "enables", EnablesCommand },
			{ "quests", Quests },
			{ "quest", Quest },
			{ "rewards", RewardsCommand },
			{ "clock", ClockCommand },
			{ "loot", LootCommand },
			{ "drops", DropsCommand },
			{ "pickups", PickupsCommand },
			{ "traps", TrapsCommand },
			{ "talk", TalkCommand },
			{ "lines", LinesCommand },
			{ "report", BugReportCommand },
			{ "crashtest", CrashTest },
		};
	}

	Handler Find(std::string_view a_name)
	{
		for (const auto& entry : COMMANDS) {
			if (entry.name == a_name) {
				return entry.handler;
			}
		}
		return nullptr;
	}

	std::string Help()
	{
		return "ping | help | status | steam [host | stophost | join <lobby id> | expectjoin | leave | joinurl | why] | probe [send [count] | report | log | reset] | session [host | leave | status] | forms [id <hex> | find <plugin> <hex> | place <plugin> | armor <plugin>] | where | menu [open | close | press <key> [...]] | boxes [close] | standins [move on|off] | party | markers [span <deg>] | mapshare [ref <hex> | near [radius] [lacking] | add <hex>] | travel [follow | go <marker hex> | topics] | actions [equip <hand> <id>] | faces [nudge [undo]] | swim [find [radius]] | ride [find [radius] | base] | shots [find <kind> | last] | effects [last | poison <poison hex> | poison made <magic effect hex> <magnitude> <seconds>] | damage [reset | on <form id> | ours] | allies | downed | reactions | pairs [last | list | holds | find <kill|feed|any> | play <idle> <victim> [attacker]] | knocks [last | list | holds | state <id> | push <id> <magnitude> [from] | paralyze <id> <on|off>] | peace [targeting | find <base> [radius] | line <stand-in> [beyond] [width]] | objects [probe <id> | near [radius] | grab | held] | bodies [probe <id>] | npcs [list | <form id>] | strays | graph <player> [...] | pad ... | walkto ... | lookat ... | pickinfo <hex> | keys ... | console <command> | mainmenu | refs [near [radius [kind]] | refuse <on|off>] | ref <hex> | use <hex> | script <hex> | anims <hex> | enables <hex> [radius] | quests [pick [n] | runpick <radiant|shared> [n] [plain|loc|event] | run <id> | start <id> [here | at <location>]] | quest <editor id or hex> | clock [pick <clear|cloudy|rain|snow> [n] | weather <hex> | release] | loot [near [radius] | inv <hex> | take <holder> <item> <n> | put <holder> <item> <n> | find <book|key|weapon|misc>] | drops [list | drop <item hex> <n> | take <drop id> | count <item hex> | ref <ref hex> | menu [open | close | <item hex>]] | pickups [near [radius] | pick <item|book|key|flora> [radius] | ref <ref hex> | take <ref hex>] | traps [near [radius] | pick <tripwire|hinge|rockfall|breakaway|bear|soulgem|oneshot|any> [armed|spent] [radius] | ref <ref hex> | use <ref hex>] | talk [pick [n] | subs]";
	}

	void NoteStart(std::string a_game, std::string a_addressLibrary)
	{
		game = std::move(a_game);
		addressLibrary = std::move(a_addressLibrary);
	}

	void Frame()
	{
		if (!Steam::Available()) {
			return;
		}
		for (const auto& line : firstTest.Look({ .hosting = Steam::Hosting(), .lobby = Steam::Lobby(), .members = Steam::LobbyMembers() }, Clock::now())) {
			logs::info("{}", line);
		}
	}
}
