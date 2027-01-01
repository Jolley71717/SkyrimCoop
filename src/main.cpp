#include "AddressLibraryFile.h"
#include "Background.h"
#include "BugReport.h"
#include "Config.h"
#include "CrashWatch.h"
#include "DevChannel.h"
#include "DevCommands.h"
#include "HangWatch.h"
#include "MainThread.h"
#include "Log.h"
#include "Platform.h"
#include "Protocol.h"
#include "RuntimeFeatures.h"
#include "RuntimeSupport.h"
#include "Text.h"
#include "TrampolineRoom.h"
#include "game/Apocrypha.h"
#include "game/ArrowLandings.h"
#include "game/SolverRoom.h"
#include "game/DropSync.h"
#include "game/Beasts.h"
#include "game/Guards.h"
#include "game/Scenes.h"
#include "game/Altars.h"
#include "game/Held.h"
#include "game/Bodies.h"
#include "game/Chat.h"
#include "game/Damage.h"
#include "game/FaceHook.h"
#include "game/Followers.h"
#include "game/Horses.h"
#include "game/Furniture.h"
#include "game/NewGame.h"
#include "game/HelpBoxes.h"
#include "game/HouseChests.h"
#include "game/Houses.h"
#include "game/Keeps.h"
#include "game/FriendMarkers.h"
#include "game/HostWorld.h"
#include "game/LoadCall.h"
#include "game/LoadRules.h"
#include "game/LooseObjects.h"
#include "game/GameThread.h"
#include "game/LoadOrder.h"
#include "game/LocalPlayer.h"
#include "game/LootSync.h"
#include "game/Menu.h"
#include "game/TextShow.h"
#include "game/MapShare.h"
#include "game/MemoryGuard.h"
#include "game/Bring.h"
#include "game/CartTie.h"
#include "game/TextureRelease.h"
#include "game/Trade.h"
#include "game/TravelTogether.h"
#include "game/NpcSync.h"
#include "game/OpeningGhosts.h"
#include "game/OutOfSight.h"
#include "game/PathGuard.h"
#include "game/PathTo.h"
#include "game/PlayerActions.h"
#include "game/PlayerHits.h"
#include "game/QuitCrosshair.h"
#include "game/QuitFaces.h"
#include "game/QuitPairs.h"
#include "game/QuitSearches.h"
#include "game/QuitSounds.h"
#include "game/QuestSync.h"
#include "game/PutBy.h"
#include "game/RaceMenu.h"
#include "game/RemotePlayers.h"
#include "game/Rest.h"
#include "game/Riding.h"
#include "game/Changes.h"
#include "game/Awaited.h"
#include "game/ControlsBack.h"
#include "game/WayBack.h"
#include "game/Downed.h"
#include "game/Duels.h"
#include "game/Pairs.h"
#include "game/Reactions.h"
#include "game/Knocks.h"
#include "game/Dragons.h"
#include "game/Effects.h"
#include "game/Fights.h"
#include "game/Bosses.h"
#include "game/HitWord.h"
#include "game/Minds.h"
#include "game/Party.h"
#include "game/PingWheelHud.h"
#include "game/Pings.h"
#include "game/SaveCall.h"
#include "game/SaveGuard.h"
#include "game/SharedRolls.h"
#include "game/Shots.h"
#include "game/ShutIn.h"
#include "game/SkillXp.h"
#include "game/Sneaking.h"
#include "game/StandInPeace.h"
#include "game/VirtualKeys.h"
#include "game/VirtualPad.h"
#include "game/WorldClock.h"
#include "game/Conversations.h"
#include "game/Crossings.h"
#include "game/Crime.h"
#include "game/Pickups.h"
#include "game/QuestGifts.h"
#include "game/GuildEnd.h"
#include "game/QuestMends.h"
#include "game/QuestRewards.h"
#include "game/Traps.h"
#include "game/WorldObjects.h"
#include "game/WorldRecord.h"
#include "net/Session.h"
#include "steam/Steam.h"
#include "steam/SteamProbe.h"

// The plugin's entry: SKSE loads the DLL and calls SKSEPlugin_Load once, on the game's main thread, before the game's
// data is read.
//
// What is here is the start-up (the log, the settings, the game version check), the SKSE messages and the co-save, and
// the tick that runs the rest: the session (net/Session.h), the stand-ins of the other players (game/RemotePlayers.h)
// and the developer channel.

namespace
{
	// The four bytes that mark our records in SKSE's co-save: "SKCO".
	constexpr std::uint32_t COSAVE_ID = 0x4F434B53;

	bool steamSaid = false;

	// The text an SKSE message carries: a save's name; empty with none.
	std::string_view MessageText(const SKSE::MessagingInterface::Message* a_msg)
	{
		constexpr std::uint32_t LONGEST = 4096;  // more is no name
		if (!a_msg->data || a_msg->dataLen == 0 || a_msg->dataLen > LONGEST) {
			return {};
		}
		return { static_cast<const char*>(a_msg->data), a_msg->dataLen };
	}

	// Whether Steam's lobbies, invites and relay can be used from inside this game: the first thing the project has
	// to find out about Skyrim (docs/GETTING-STARTED.md). Said once in the log; asked again at the next load while
	// the answer is no (Steam may only be late).
	void CheckSteam()
	{
		if (steamSaid || !Config::Get().steam) {
			return;
		}
		if (Steam::Available()) {
			steamSaid = true;
			logs::info("Steam: the game's own Steam library has everything the mod needs");
			return;
		}
		logs::warn("Steam: cannot be used yet: {}", Steam::Unavailable());
	}

	// bRunInBackground (Background.h): the game's bAlwaysActive on while in a session, and whenever the developer channel
	// is on (the rig: a script must not stall because someone clicked elsewhere), the player's value back after.
	Background::Switch background;

	RE::Setting* AlwaysActive()
	{
		static RE::Setting* const found = [] {
			const auto prefs = RE::INIPrefSettingCollection::GetSingleton();
			const auto inPrefs = prefs ? prefs->GetSetting("bAlwaysActive:General") : nullptr;
			const auto ini = RE::INISettingCollection::GetSingleton();
			const auto setting = inPrefs ? inPrefs : ini ? ini->GetSetting("bAlwaysActive:General") : nullptr;
			if (!setting || setting->GetType() != RE::Setting::Type::kBool) {
				logs::warn("Config: the game's bAlwaysActive setting was not found; the game pauses while it is not focused");
				return static_cast<RE::Setting*>(nullptr);
			}
			logs::info("Config: the game's bAlwaysActive is in its {} settings, {} now", inPrefs ? "Prefs ini" : "ini", setting->GetBool());
			return setting;
		}();
		return found;
	}

	void RunInBackground()
	{
		const auto setting = AlwaysActive();
		if (!setting) {
			return;
		}
		const auto& config = Config::Get();
		const bool  forced = config.devChannel || Session::Active();
		if (const auto value = background.Update(config.runInBackground || config.devChannel, forced, setting->GetBool())) {
			setting->SetBool(*value);
			logs::info("Config: {}", *value ? (config.devChannel ? "the game runs on while it is not focused (the developer channel is on)" :
			                                                       "in a session, the game runs on while it is not focused (bRunInBackground)") :
			                                  "out of the session, the game's bAlwaysActive is back as it was");
		}
	}

	// The rig only (developer channel on): the questions a new game asks once, before the player can move, are taken
	// as answered "no", so a game the rig starts with coc from the main menu never waits on a box nobody will click.
	// Each is a global its quest sets once it has asked; set here before the quest looks, every frame until it holds (a
	// new game may set it back). A box that is up anyway shows in `where` (menus=...), and the rig's start stops on it.
	//   Survival_PlayerHasBeenPrompted  "Enable Survival Mode? Yes / No" (the bundled Survival Mode, ccQDRSSE001)
	void NoFirstRunPrompts()
	{
		if (!Config::Get().devChannel) {
			return;
		}
		static constexpr std::array ASKED_ONCE{ "Survival_PlayerHasBeenPrompted" };
		static std::array<RE::TESGlobal*, ASKED_ONCE.size()> globals = [] {
			std::array<RE::TESGlobal*, ASKED_ONCE.size()> found{};
			for (std::size_t i = 0; i < ASKED_ONCE.size(); ++i) {
				found[i] = RE::TESForm::LookupByEditorID<RE::TESGlobal>(ASKED_ONCE[i]);
				logs::info("Rig: {} {}", ASKED_ONCE[i], found[i] ? "found: the game will not ask it" : "not in this load order");
			}
			return found;
		}();
		for (const auto global : globals) {
			if (global && global->value != 1.0f) {
				global->value = 1.0f;
			}
		}
	}

	LoadRules::Watch load;  // main thread: SKSE's messages, the game's load and the frame

	// The world our player is in goes, for a save that is loading: called as the game empties it (LoadCall), so never for a load it
	// refuses. Whatever a module must put back or let go of before a load goes here, not under kPreLoadGame.
	// Here and in the lists below each module has a guard of its own, as in the frame: one that fails (throws) keeps none after it from
	// its turn (tests/TickTests.cpp).
	void LeaveWorld()
	{
		if (!load.Died()) {
			GameThread::Part("Session::WorldGone", [&] { Session::WorldGone("another save is loaded"); });
		}
		GameThread::Part("Pings::CallOff", [&] { Pings::CallOff(); });  // the look goes back to our player: no load gives it back
		GameThread::Part("NewGame::Loading", [&] { NewGame::Loading(); });  // whether it is in the opening is read once it is up
		GameThread::Part("HostWorld::Loading", [&] { HostWorld::Loading(load.Name()); });  // whose save it is
		GameThread::Part("PathTo::ForgetWorld", [&] { PathTo::ForgetWorld("a load"); });  // the player let go: never AI-driven into the loaded world
		GameThread::Part("Riding::ForgetWorld", [&] { Riding::ForgetWorld(); });
		GameThread::Part("Furniture::ForgetWorld", [&] { Furniture::ForgetWorld(); });
		GameThread::Part("Pairs::ForgetWorld", [&] { Pairs::ForgetWorld(); });
		GameThread::Part("Downed::ForgetWorld", [&] { Downed::ForgetWorld(); });
		GameThread::Part("Duels::ForgetWorld", [&] { Duels::ForgetWorld(false); });
		GameThread::Part("ControlsBack::ForgetWorld", [&] { ControlsBack::ForgetWorld(); });
		GameThread::Part("Awaited::ForgetWorld", [&] { Awaited::ForgetWorld(); });
		GameThread::Part("PutBy::ForgetWorld", [&] { PutBy::ForgetWorld(); });
		GameThread::Part("ShutIn::ForgetWorld", [&] { ShutIn::ForgetWorld(); });
		GameThread::Part("QuestMends::ForgetWorld", [&] { QuestMends::ForgetWorld(); });
		GameThread::Part("GuildEnd::ForgetWorld", [&] { GuildEnd::ForgetWorld(); });
		GameThread::Part("WayBack::ForgetWorld", [&] { WayBack::ForgetWorld(); });
		GameThread::Part("Knocks::ForgetWorld", [&] { Knocks::ForgetWorld(); });
		GameThread::Part("Minds::ForgetWorld", [&] { Minds::ForgetWorld(); });
		GameThread::Part("Fights::ForgetWorld", [&] { Fights::ForgetWorld(); });
		GameThread::Part("HitWord::ForgetWorld", [&] { HitWord::ForgetWorld(); });
		GameThread::Part("Bosses::ForgetWorld", [&] { Bosses::ForgetWorld(); });
		GameThread::Part("Dragons::ForgetWorld", [&] { Dragons::ForgetWorld(); });
		GameThread::Part("Changes::ForgetWorld", [&] { Changes::ForgetWorld(); });
		GameThread::Part("LooseObjects::ForgetWorld", [&] { LooseObjects::ForgetWorld(); });
		GameThread::Part("Bodies::ForgetWorld", [&] { Bodies::ForgetWorld(); });
		GameThread::Part("Shots::ForgetWorld", [&] { Shots::ForgetWorld(); });
		GameThread::Part("Party::ForgetWorld", [&] { Party::ForgetWorld(); });
		GameThread::Part("SkillXp::ForgetWorld", [&] { SkillXp::ForgetWorld(); });
		GameThread::Part("PlayerHits::ForgetWorld", [&] { PlayerHits::ForgetWorld(); });
		GameThread::Part("Effects::ForgetWorld", [&] { Effects::ForgetWorld(); });
		GameThread::Part("Beasts::ForgetWorld", [&] { Beasts::ForgetWorld(); });  // an NPC changed for a friend's game: its record is its own again before the load
		GameThread::Part("Scenes::ForgetWorld", [&] { Scenes::ForgetWorld(); });
		GameThread::Part("Guards::ForgetWorld", [&] { Guards::ForgetWorld(); });
		GameThread::Part("Apocrypha::ForgetWorld", [&] { Apocrypha::ForgetWorld(); });
		GameThread::Part("Followers::BeforeLoad", [&] { Followers::BeforeLoad(); });  // undone in this world first
		GameThread::Part("Followers::ForgetWorld", [&] { Followers::ForgetWorld(); });
		GameThread::Part("Houses::ForgetWorld", [&] { Houses::ForgetWorld(); });
		GameThread::Part("Horses::ForgetWorld", [&] { Horses::ForgetWorld(); });
		GameThread::Part("NpcSync::ForgetWorld", [&] { NpcSync::ForgetWorld(); });
		GameThread::Part("Crime::ForgetWorld", [&] { Crime::ForgetWorld(); });
		GameThread::Part("OpeningGhosts::ForgetWorld", [&] { OpeningGhosts::ForgetWorld(); });
		GameThread::Part("RemotePlayers::ForgetStandIns", [&] { RemotePlayers::ForgetStandIns(); });  // the load takes the world they stand in; their players stay
		GameThread::Part("MapShare::AfterLoad", [&] { MapShare::AfterLoad(); });  // no read of our map across the load is news
		GameThread::Part("WorldRecord::BeforeLoad", [&] { WorldRecord::BeforeLoad(); });  // a load that fails even so leaves this world's record standing
		GameThread::Part("Altars::BeforeLoad", [&] { Altars::BeforeLoad(); });  // ... and what lies on its altars
		GameThread::Part("Held::BeforeLoad", [&] { Held::BeforeLoad(); });  // ... and in what holds an item
		GameThread::Part("SharedRolls::BeforeLoad", [&] { SharedRolls::BeforeLoad(); });  // the levelled NPCs a load rolls are the game's
		GameThread::Part("LootSync::BeforeLoad", [&] { LootSync::BeforeLoad(load.Name()); });  // which of our moves were on their way as it was made is known by its name
		GameThread::Part("QuestSync::BeforeLoad", [&] { QuestSync::BeforeLoad(); });  // no quest alias record is left rewritten for a run into the load
		GameThread::Part("Conversations::BeforeLoad", [&] { Conversations::BeforeLoad(); });  // friends' lines' sounds and subtitles go with the world
		GameThread::Part("CartTie::BeforeLoad", [&] { CartTie::BeforeLoad(); });  // our player off the cart that goes, in a session or not
	}

	// Our player is in the save's world. a_worked false: the load failed with the old world given up (no such load is known), or
	// the game's word of that is not heard: those that keep something of the old world are told.
	void LoadedWorld(bool a_worked)
	{
		GameThread::Part("SharedRolls::AfterLoad", [&] { SharedRolls::AfterLoad(); });
		GameThread::Part("RemotePlayers::AfterLoad", [&] { RemotePlayers::AfterLoad(); });  // any stand-in the save brought back goes
		GameThread::Part("Horses::Loaded", [&] { Horses::Loaded(); });  // our player saved on a friend's horse is got up, should they sit on nothing
		bool character = true;  // the save is another character's. Not known: taken for one, whose world is another too
		GameThread::Part("HostWorld::Loaded", [&] { character = HostWorld::Loaded(a_worked); });
		bool other = a_worked && WorldRecord::Hosts();  // we host and this is another world: the session's doors and traps are not its. Not known: taken so where we host; a friend's game asks for them as ever
		GameThread::Part("WorldRecord::AfterLoad", [&] { other = WorldRecord::AfterLoad(a_worked, character, Session::Active()); });
		GameThread::Part("NewGame::Loaded", [&] { NewGame::Loaded(a_worked); });  // which world the save says it is: another one, or none said, is not the new game begun together
		GameThread::Part("WorldObjects::AfterLoad", [&] { WorldObjects::AfterLoad(other); });  // the loaded world's doors are the save's: the session's words are asked for again
		GameThread::Part("Keeps::AfterLoad", [&] { Keeps::AfterLoad(); });  // the script engine's functions that take from our player are asked about again
		GameThread::Part("QuestSync::AfterLoad", [&] { QuestSync::AfterLoad(a_worked); });  // ... and its quests: the host says them again, a friend asks for the session's
		GameThread::Part("QuestRewards::AfterLoad", [&] { QuestRewards::AfterLoad(a_worked); });  // ... and its quest rewards: what our player got before is of another world
		GameThread::Part("WorldClock::AfterLoad", [&] { WorldClock::AfterLoad(); });  // ... and its clock: the save's day count and timescale, lined up with the owner's again
		GameThread::Part("Rest::AfterLoad", [&] { Rest::AfterLoad(); });
		GameThread::Part("Conversations::AfterLoad", [&] { Conversations::AfterLoad(); });  // ... and our conversation, read afresh
		GameThread::Part("LootSync::AfterLoad", [&] { LootSync::AfterLoad(a_worked); });  // ... and its loot: the save's ledger, the session's moves it lacks asked for
		GameThread::Part("Trade::AfterLoad", [&] { Trade::AfterLoad(a_worked); });
		GameThread::Part("DropSync::AfterLoad", [&] { DropSync::AfterLoad(a_worked); });  // ... and its dropped items: the save's record, told to the session
		GameThread::Part("MapShare::AfterLoad", [&] { MapShare::AfterLoad(); });  // what the session found goes on the loaded save's map
		GameThread::Part("Pickups::AfterLoad", [&] { Pickups::AfterLoad(); });  // ... and what players took from the world: the session's asked for again
		GameThread::Part("Traps::AfterLoad", [&] { Traps::AfterLoad(other); });  // ... and its traps: the session's words asked for again
		GameThread::Part("Altars::AfterLoad", [&] { Altars::AfterLoad(a_worked); });  // ... and its altars
		GameThread::Part("Crossings::AfterLoad", [&] { Crossings::AfterLoad(); });
		GameThread::Part("Held::AfterLoad", [&] { Held::AfterLoad(a_worked); });  // ... and what holds an item
	}

	// A world started anew with no save loaded: SKSE's kNewGame, or a coc from the main menu after our player was in a world
	// (a new game is started by the main menu's own StartNewGame callback, +958690, which only its button reaches; a coc
	// from the main menu goes round it, and the rig, which reaches a host's new world so, heard no new world after one:
	// no kNewGame came). Everything of the old world goes; the host's
	// game says its world's quests again, and its friends stop the jobs they ran for its old runs.
	void NewWorld(std::string_view a_how)
	{
		logs::info("Load: a new game started ({})", a_how);
		GameThread::Part("Session::WorldGone", [&] { Session::WorldGone("a new game"); });
		GameThread::Part("Keeps::AfterLoad", [&] { Keeps::AfterLoad(); });
		GameThread::Part("PathTo::ForgetWorld", [&] { PathTo::ForgetWorld("a new game"); });  // the player let go before the old world goes
		GameThread::Part("Riding::ForgetWorld", [&] { Riding::ForgetWorld(); });
		GameThread::Part("Furniture::ForgetWorld", [&] { Furniture::ForgetWorld(); });
		GameThread::Part("Pairs::ForgetWorld", [&] { Pairs::ForgetWorld(); });
		GameThread::Part("Downed::ForgetWorld", [&] { Downed::ForgetWorld(); });
		GameThread::Part("Duels::ForgetWorld", [&] { Duels::ForgetWorld(); });
		GameThread::Part("ControlsBack::ForgetWorld", [&] { ControlsBack::ForgetWorld(); });
		GameThread::Part("Awaited::ForgetWorld", [&] { Awaited::ForgetWorld(); });
		GameThread::Part("PutBy::ForgetWorld", [&] { PutBy::ForgetWorld(); });
		GameThread::Part("ShutIn::ForgetWorld", [&] { ShutIn::ForgetWorld(); });
		GameThread::Part("QuestMends::ForgetWorld", [&] { QuestMends::ForgetWorld(); });
		GameThread::Part("GuildEnd::ForgetWorld", [&] { GuildEnd::ForgetWorld(); });
		GameThread::Part("WayBack::ForgetWorld", [&] { WayBack::ForgetWorld(); });
		GameThread::Part("Knocks::ForgetWorld", [&] { Knocks::ForgetWorld(); });
		GameThread::Part("Minds::ForgetWorld", [&] { Minds::ForgetWorld(); });
		GameThread::Part("Fights::ForgetWorld", [&] { Fights::ForgetWorld(); });
		GameThread::Part("HitWord::ForgetWorld", [&] { HitWord::ForgetWorld(); });
		GameThread::Part("Bosses::ForgetWorld", [&] { Bosses::ForgetWorld(); });
		GameThread::Part("Dragons::ForgetWorld", [&] { Dragons::ForgetWorld(true); });
		GameThread::Part("Changes::ForgetWorld", [&] { Changes::ForgetWorld(); });
		GameThread::Part("LooseObjects::ForgetWorld", [&] { LooseObjects::ForgetWorld(); });
		GameThread::Part("Bodies::ForgetWorld", [&] { Bodies::ForgetWorld(); });
		GameThread::Part("Shots::ForgetWorld", [&] { Shots::ForgetWorld(); });
		GameThread::Part("Party::ForgetWorld", [&] { Party::ForgetWorld(); });
		GameThread::Part("SkillXp::ForgetWorld", [&] { SkillXp::ForgetWorld(); });
		GameThread::Part("PlayerHits::ForgetWorld", [&] { PlayerHits::ForgetWorld(); });
		GameThread::Part("Effects::ForgetWorld", [&] { Effects::ForgetWorld(); });
		GameThread::Part("Beasts::ForgetWorld", [&] { Beasts::ForgetWorld(); });
		GameThread::Part("Scenes::ForgetWorld", [&] { Scenes::ForgetWorld(); });
		GameThread::Part("Guards::ForgetWorld", [&] { Guards::ForgetWorld(); });
		GameThread::Part("Apocrypha::ForgetWorld", [&] { Apocrypha::ForgetWorld(); });
		GameThread::Part("Followers::ForgetWorld", [&] { Followers::ForgetWorld(); });
		GameThread::Part("Houses::ForgetWorld", [&] { Houses::ForgetWorld(); });
		GameThread::Part("Horses::ForgetWorld", [&] { Horses::ForgetWorld(); });
		GameThread::Part("NpcSync::ForgetWorld", [&] { NpcSync::ForgetWorld(); });
		GameThread::Part("Crime::ForgetWorld", [&] { Crime::ForgetWorld(); });
		GameThread::Part("OpeningGhosts::ForgetWorld", [&] { OpeningGhosts::ForgetWorld(); });
		GameThread::Part("RemotePlayers::ForgetStandIns", [&] { RemotePlayers::ForgetStandIns(); });
		GameThread::Part("SharedRolls::AfterLoad", [&] { SharedRolls::AfterLoad(); });
		GameThread::Part("Conversations::BeforeLoad", [&] { Conversations::BeforeLoad(); });
		GameThread::Part("HostWorld::New", [&] { HostWorld::New(); });
		bool other = WorldRecord::Hosts();  // as in LoadedWorld
		GameThread::Part("WorldRecord::NewGame", [&] { other = WorldRecord::NewGame(); });
		GameThread::Part("WorldObjects::AfterLoad", [&] { WorldObjects::AfterLoad(other); });
		GameThread::Part("QuestSync::AfterLoad", [&] { QuestSync::AfterLoad(true); });
		GameThread::Part("QuestRewards::AfterLoad", [&] { QuestRewards::AfterLoad(true); });
		GameThread::Part("WorldClock::AfterLoad", [&] { WorldClock::AfterLoad(); });
		GameThread::Part("Rest::AfterLoad", [&] { Rest::AfterLoad(); });
		GameThread::Part("Conversations::AfterLoad", [&] { Conversations::AfterLoad(); });
		GameThread::Part("LootSync::AfterLoad", [&] { LootSync::AfterLoad(true); });
		GameThread::Part("Trade::AfterLoad", [&] { Trade::AfterLoad(true); });
		GameThread::Part("DropSync::NewGame", [&] { DropSync::NewGame(); });
		GameThread::Part("MapShare::AfterLoad", [&] { MapShare::AfterLoad(); });
		GameThread::Part("Pickups::NewGame", [&] { Pickups::NewGame(); });
		GameThread::Part("Traps::AfterLoad", [&] { Traps::AfterLoad(other); });
		GameThread::Part("Crossings::RevertCoSave", [&] { Crossings::RevertCoSave(); });
		GameThread::Part("Altars::RevertCoSave", [&] { Altars::RevertCoSave(); });  // nothing lies on a new world's altars
		GameThread::Part("Altars::AfterLoad", [&] { Altars::AfterLoad(true); });
		GameThread::Part("Held::RevertCoSave", [&] { Held::RevertCoSave(); });
		GameThread::Part("Held::AfterLoad", [&] { Held::AfterLoad(true); });
		CheckSteam();
	}

	// The main menu came up after our player had been in a world, and no load or new game has been said since: the next
	// world our player is in is a new one (main thread: the frame and SKSE's messages).
	bool everInWorld = false;
	bool mainMenuSince = false;
	bool saving = false;       // from kSaveGame to the next frame: the hang watch's save (SKSE sends nothing after a save)

	void WatchNewWorld()
	{
		const bool inWorld = LocalPlayer::InWorld();
		if (!inWorld) {
			const auto ui = RE::UI::GetSingleton();
			if (everInWorld && !load.Loading() && ui && ui->IsMenuOpen(RE::MainMenu::MENU_NAME)) {
				if (!std::exchange(mainMenuSince, true)) {
					GameThread::Part("Session::WorldGone", [&] { Session::WorldGone("back at the main menu"); });
					GameThread::Part("NpcSync::RevertCoSave", [&] { NpcSync::RevertCoSave(); });
					GameThread::Part("SharedRolls::RevertCoSave", [&] { SharedRolls::RevertCoSave(); });  // that world is gone, and no co-save is read for one a coc starts
				}
			}
			return;
		}
		everInWorld = true;
		if (mainMenuSince) {
			mainMenuSince = false;
			NewWorld("in a world from the main menu with no save loaded: a coc");
		}
		if (!load.Loading()) {
			GameThread::Part("HostWorld::Playing", [&] { HostWorld::Playing(); });
		}
	}

	// The game ends (GameThread, before its shutdown). Without this the connection ended only as Windows took the plugin out of
	// a process whose threads and Steam were gone: the friends heard no goodbye and waited for the connection to time out.
	void OnQuit()
	{
		MemoryGuard::AtQuit();
		Session::Quit();
		RunInBackground();  // out of the session: the player's own setting back (with the developer channel on it stays on)
		Log::Flush();  // info and up are written at once; a debug line would wait for the end, where nothing of ours runs (PluginEntry.cpp)
		QuitPairs::End();  // before the crosshair: what lets go of an actor last must find no running pair
		try {
			RemotePlayers::ReplacedLooksGo();  // one standing on for its friend's next is none of StandIns any more
			RaceMenu::AtQuit(RemotePlayers::StandIns());
		} catch (const std::exception& e) {
			logs::error("Quit: the stand-ins' looks were not taken back: {}", e.what());
		}
		QuitCrosshair::LetGo();  // while the game still has its data. SKSE tells every plugin that nobody is there
		QuitFaces::LetGo();  // after the stand-ins and whom the crosshair held: the last to hold a face may be the game's list of them
		QuitSounds::Stop();  // before the shutdown takes the sound outputs away
		QuitSearches::Hold();  // last: from here to the game's shutdown nothing of ours asks for a path
	}

	void TellSaveTrouble()
	{
		logs::warn("Save: something of ours failed while it was made: our player is told to keep the older one");
		RE::SendHUDMessage::ShowHUDMessage(Text::Get("notice.save_trouble").c_str());
	}

	// About once a frame on the main thread (GameThread). Steam first, so a friend's first message is let in
	// (SessionRequested) before the probe reads its channel.
	void OnFrame()
	{
		// What the hang watch counts the main thread busy with: a loading screen while one is up, and a save until the
		// first frame after it (the save is written on this thread before that frame).
		if (const auto ui = RE::UI::GetSingleton()) {
			HangWatch::SetLoading(ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME));
		}
		if (saving) {
			saving = false;
			HangWatch::SetSaveOrLoad(HangWatch::Phase::kPlay);
			if (GameThread::SaveOver()) {
				GameThread::Part("TellSaveTrouble", [&] { TellSaveTrouble(); });
			}
		}
		GameThread::Part("BugReport::Frame", [&] { BugReport::Frame(); });
		// Work other threads handed to the main thread (the developer channel's commands, Papyrus callbacks), first.
		GameThread::Part("MainThread::Drain", [&] { MainThread::Drain(); });
		GameThread::Part("WatchNewWorld", [&] { WatchNewWorld(); });
		if (Config::Get().steam) {
			GameThread::Part("Steam::Frame", [&] { Steam::Frame(); });
			GameThread::Part("SteamProbe::Frame", [&] { SteamProbe::Frame(); });
			GameThread::Part("DevCommands::Frame", [&] { DevCommands::Frame(); });
		}
		GameThread::Part("NoFirstRunPrompts", [&] { NoFirstRunPrompts(); });
		GameThread::Part("HelpBoxes::Frame", [&] { HelpBoxes::Frame(); });  // the rig only: no tutorial box
		GameThread::Part("Menu::Frame", [&] { Menu::Frame(); });  // before the session: what the player chose is done in this tick
		GameThread::Part("TextShow::Frame", [&] { TextShow::Frame(); });
		GameThread::Part("RemotePlayers::SendOutReturned", [&] { RemotePlayers::SendOutReturned(); });  // before the session's frame: its scan never sees one
		GameThread::Part("Session::Frame", [&] { Session::Frame(); });
		GameThread::Part("ControlsBack::Frame", [&] { ControlsBack::Frame(); });  // in a session or not
		GameThread::Part("Awaited::Frame", [&] { Awaited::Frame(); });  // so too
		GameThread::Part("Fights::Alone", [&] { Fights::Alone(); });  // with no session only
		GameThread::Part("PutBy::Frame", [&] { PutBy::Frame(); });  // so too
		GameThread::Part("ShutIn::Frame", [&] { ShutIn::Frame(); });  // so too
		GameThread::Part("QuestMends::Frame", [&] { QuestMends::Frame(); });  // so too
		GameThread::Part("GuildEnd::Frame", [&] { GuildEnd::Frame(); });  // so too
		GameThread::Part("Keeps::BalconyFrame", [&] { Keeps::BalconyFrame(); });
		GameThread::Part("Bosses::Tend", [&] { Bosses::Tend(); });  // in a session or not
		GameThread::Part("NpcSync::TendHomes", [&] { NpcSync::TendHomes(); });  // while no session goes on
		GameThread::Part("WayBack::Frame", [&] { WayBack::Frame(); });
		GameThread::Part("Session::BrokeDown", [&] {
			if (GameThread::Broken()) {
				Session::BrokeDown();
			}
		});
		GameThread::Part("RemotePlayers::TendGraveyard", [&] { RemotePlayers::TendGraveyard(); });  // after the session's frame: a stand-in it took away is disabled in this tick
		GameThread::Part("RunInBackground", [&] { RunInBackground(); });
		GameThread::Part("VirtualPad::Frame", [&] { VirtualPad::Frame(); });
		GameThread::Part("PathTo::Frame", [&] { PathTo::Frame(); });  // the developer channel's pathto: after walkto's pad
	}

	// Whether the Address Library has the file for this game version, and an address is found through it: the first
	// thing the first test reads. CommonLib's own answer to a missing file is a message box and the end of the game,
	// so the file is looked for first and the plugin stays out without it. The id asked for is the game's main object
	// (RE::Main), which CommonLib itself looks up the same way; nothing at that address is read.
	bool CheckAddressLibrary(const REL::Version& a_runtime)
	{
		const auto relative = AddressLibraryFile::Path(a_runtime.major(), a_runtime.minor(), a_runtime.patch(), a_runtime.build());
		std::error_code error;
		const auto      size = std::filesystem::file_size(Platform::GamePath(relative), error);
		if (error) {
			logs::error("Address Library: {} is not there. Install \"Address Library for SKSE Plugins\" for game {} (docs/GETTING-STARTED.md). Not loaded.",
				relative, a_runtime.string("."));
			DevCommands::NoteStart(a_runtime.string("."), "missing");
			return false;
		}
		const auto offset = REL::RelocationID(516943, 403449).offset();  // +3230530; SE +2F26BF8
		logs::info("Address Library: {} ({} bytes) resolved an address (the game's main object at offset {:#x})", AddressLibraryFile::Name(a_runtime.major(),
			a_runtime.minor(), a_runtime.patch(), a_runtime.build()), size, offset);
		DevCommands::NoteStart(a_runtime.string("."), "ok");
		return true;
	}

	// Every hook in code is in by now: what they took of the room, and an error while there is still some when it gets short.
	void CheckHookRoom()
	{
		const auto& room = SKSE::GetTrampoline();
		logs::info("Hooks: {} of {} bytes used, {} left", room.allocated_size(), room.capacity(), room.free_size());
		if (!TrampolineRoom::Enough(room.free_size())) {
			logs::error("Hooks: only {} bytes are left for hooks, and {} are to be kept free: one that finds no room ends the game at its start", room.free_size(),
				TrampolineRoom::RESERVE);
		}
	}

	void OnDataLoaded()
	{
		Text::Load();  // the game's own sLanguage is known by now
		CrashWatch::OnDataReady();  // every plugin is in: a crash logger is known, and ours goes back in front of the game's filter
		HangWatch::Start();
		BugReport::OnDataReady();
		MemoryGuard::OnDataReady();
		const auto plugins = LoadOrder::Read();
		logs::info("Game data loaded ({} plugins read)", plugins.full.size() + plugins.light.size());
		if (Config::Get().steam) {
			CheckSteam();
		} else {
			logs::info("Steam: left alone (bSteam = false)");
		}
		if (!QuestSync::Install()) {
			logs::warn("Quests: quests are not shared in this game; a session still runs");
		}
		if (!Keeps::Install()) {
			logs::warn("Keeps: what a friend's stage takes from its player is taken from ours too; a session still runs");
		}
		WorldRecord::Install();
		if (!WorldObjects::Install()) {
			logs::warn("World: doors, locks and mechanisms are not shared in this game; a session still runs");
		}
		QuestMends::Install();
		ShutIn::Install();
		GuildEnd::Install();
		if (!QuestRewards::Install()) {
			logs::warn("Rewards: quest rewards are each player's own in this game; a session still runs");
		}
		if (!LootSync::Install()) {
			logs::warn("Loot: containers and loot are not shared in this game; a session still runs");
		}
		HouseChests::Install();
		if (!DropSync::Install()) {
			logs::warn("Drops: dropped items are not given in this game; a session still runs");
		}
		if (!Trade::Install()) {
			logs::warn("Trade: nothing can be given to a friend by hand in this game; a session still runs");
		}
		if (!WorldClock::Install()) {
			logs::warn("Clock: a friend's weather magic stays in their own game; a session still runs");
		}
		if (!Pickups::Install()) {
			logs::warn("Pickups: what players take from the world is not shared in this game; a session still runs");
		}
		if (!Traps::Install()) {
			logs::warn("Traps: world traps are not shared in this game; a session still runs");
		}
		if (!Conversations::Install()) {
			logs::warn("Talk: conversations are not shared in this game; a session still runs");
		}
		Crime::Install();  // a stray blow on a friend's companion books no assault (says why if not)
		Damage::Install();  // every loss of health, who dealt it and how (says why if not); before the others' hooks of the same call
		FaceHook::Install();  // a friend's face drawn by the game itself (says why if not); before any copy is made
		if (!RemotePlayers::Install()) {
			logs::warn("Players: no stand-ins in this game (the Character update is not hooked); a session still runs");
		} else {
			StandInPeace::Install();  // the world's AI leaves the stand-ins alone (says why if not)
		}
		Menu::Install();
		if (!NpcSync::Install()) {
			logs::warn("NPCs: copies of the NPCs this game runs show no actions in the others' games (the graph notify is not hooked)");
		}
		SharedRolls::Install();  // levelled NPCs rolled alike in every game of a session (says why if not)
		Horses::Install();  // a press on a friend's horse asks to borrow it (says why if not)
		Followers::Install();  // ours of a friend's follower out of sight while a copy shows them (says why if not)
		Sneaking::Install();  // friends noticed by their own sneaking, and sneak attacks on copies (each part says why if not)
		Reactions::Install();  // our player's hits, for the copies' hit reactions they cause
		PlayerHits::Install();  // a copy's melee blow lands only on a player it fights here (says why if not)
		Effects::Install();  // the scripts' word of an effect told already (says why if not)
		Fights::Install();  // what scripts hear of a fight, and whose script leads a boss (says why if not)
		HitWord::Install();  // the blows the engine reports itself
		Minds::Install();  // the check of a magic effect that holds in another game already (says why if not)
		PathGuard::Install();  // the game's own fault with a rider who has no path (says why if not)
		LooseObjects::Install();  // what explosions, hits and pickups do to loose objects (says why if not)
		Scenes::Install();  // whether a scene ran to its end or was cut off (says why if not)
		Guards::Install();  // a script that makes an NPC a ghost, or takes it off, told to the others (says why if not)
		Shots::Install();  // every projectile an actor launches, said and shown (says why if not)
		ArrowLandings::Install();  // the game's own fault with many arrows landing at once (says why if not)
		SolverRoom::Install();  // the game's own standstill with too many bodies in one heap (says why if not)
		Pairs::Install();  // the load order's paired idles, by their events (kill moves said and played)
		PlayerActions::Install();  // our player's attacks, casts and shouts, for the others' stand-in of us (says why if not)
		SkillXp::Install();  // our player's use of skills, for catch-up XP and shared combat XP (says why if not)
		// Friends on the compass and the maps, their names over their heads, and the chat's lines on the HUD, by one hook of it
		// (each says why if not).
		const bool hudHooked = FriendMarkers::Install();
		Chat::Install(hudHooked);
		PingWheelHud::Install(hudHooked);
		Pings::Install();  // the key that points something out (says why if not)
		TravelTogether::Install();  // the key that follows a friend's fast travel (says why if not)
		Bring::Install();  // the key that asks every friend to come to us (says why if not)
		Rest::Install();  // the key that agrees to a friend's sleep or wait (says why if not)
		SaveGuard::Install();  // a death loads only a save of the character playing (says why if not)
		LoadCall::Install([] {
			if (load.Leaves()) {
				LeaveWorld();
			}
		});  // a load the game refuses undoes nothing of ours (says why if not)
		SaveCall::Install([] {
			GameThread::Part("RemotePlayers::AfterSave", [] { RemotePlayers::AfterSave(); });  // what stayed through the save, before anything can unload it
			DropSync::AfterSave();
		});  // our items lying in a session are in our saves (says why if not)
		NpcSync::LetRest(SaveCall::InstallOther(NpcSync::WakeForSave));  // no save may hold an NPC whose day we stopped (says why if not)
		LocalPlayer::NoteDefaultName();
		NoFirstRunPrompts();
		HelpBoxes::Frame();  // the rig only: no tutorial box
		RunInBackground();  // before the first tick: the main menu must not stall either
		// Whether the game's sound is on: the rig reads this line at the start of a round (tools/rig, preflight).
		const auto ini = RE::INISettingCollection::GetSingleton();
		const auto audio = ini ? ini->GetSetting("bEnableAudio:Audio") : nullptr;
		logs::info("Config: the game's sound is {} ([Audio] bEnableAudio)", !audio ? "unknown" : audio->GetBool() ? "on" : "off");
		VirtualKeys::Install();  // developer channel only; the game has made its input devices by now
		QuitSounds::Install();
		GameThread::Install(OnFrame, OnQuit);
		CheckHookRoom();
	}

	void OnSKSEMessage(SKSE::MessagingInterface::Message* a_msg)
	{
		if (!a_msg) {
			return;
		}
		switch (a_msg->type) {
		case SKSE::MessagingInterface::kPostLoad:
			logs::debug("SKSE: every plugin is loaded");
			// Here, not as we load: a plugin loaded after us may have the same fix, and the game has no renderer yet.
			TextureRelease::Install(Config::Get().fixTextureLeak, REL::Module::get().version() == SKSE::RUNTIME_SSE_1_7_104);
			break;
		case SKSE::MessagingInterface::kPostPostLoad:
			logs::debug("SKSE: every plugin has seen the others");
			RaceMenu::Connect();  // it listens from kPostLoad on
			break;
		case SKSE::MessagingInterface::kInputLoaded:
			logs::debug("SKSE: the game's input is ready");
			break;
		case SKSE::MessagingInterface::kDataLoaded:
			TextureRelease::LookAgain();
			OnDataLoaded();
			break;
		case SKSE::MessagingInterface::kPreLoadGame:
			HangWatch::SetSaveOrLoad(HangWatch::Phase::kLoad);
			mainMenuSince = false;  // a load: its world is said by kPostLoadGame
			// Which save is loaded: the line a report of "an old save" is read by.
			// A dead player's game loads its last save by itself: the line says so.
			{
				const auto player = RE::PlayerCharacter::GetSingleton();
				const bool died = player && player->Is3DLoaded() && player->IsDead();
				logs::info("Load: about to load \"{}\"{}", MessageText(a_msg), died ? " (our player is dead)" : "");
				// Not here is anything let go: the game may refuse the save yet (LoadCall.h). Only when its own word is not heard.
				if (load.Asked(MessageText(a_msg), died, LoadCall::Installed())) {
					LeaveWorld();
				}
			}
			break;
		case SKSE::MessagingInterface::kPostLoadGame:
			HangWatch::SetSaveOrLoad(HangWatch::Phase::kPlay);
			mainMenuSince = false;
			// data is not a pointer here: it is whether the load worked.
			logs::info("Load: {}", a_msg->data ? "done" : "failed");
			switch (load.End(a_msg->data != nullptr)) {
			case LoadRules::Ended::kLoaded:
				if (!load.Left()) {
					logs::warn("Load: it worked, but the game was not seen to empty the world for it: what we keep of the old one was let go by SKSE's revert alone");
				}
				LoadedWorld(true);
				break;
			case LoadRules::Ended::kBroken:
				LoadedWorld(false);
				break;
			case LoadRules::Ended::kKept:
				logs::info("Load: refused before it took our player's world: all we know of that world stays");
				break;
			}
			CheckSteam();
			break;
		case SKSE::MessagingInterface::kNewGame:
			mainMenuSince = false;
			GameThread::Part("NewGame::Began", [&] { NewGame::Began(); });  // in the opening from its first frame
			NewWorld("SKSE's new game");
			break;
		case SKSE::MessagingInterface::kSaveGame:
			saving = true;
			GameThread::SaveBegun();
			HangWatch::SetSaveOrLoad(HangWatch::Phase::kSave);
			// Sent before the game writes the save: no stand-in is in it (kept out by the engine's temporary flag, or taken out of the world).
			// The opening saves by itself (its own RequestSave and RequestAutoSave): said apart from a player's.
			logs::info("Save: {} \"{}\"", NewGame::InOpening() ? "saving in the opening" : "saving", MessageText(a_msg));
			GameThread::Part("PathTo::BeforeSave", [&] { PathTo::BeforeSave(); });  // the player let go: no save holds it AI-driven (driven again after)
			GameThread::Part("Knocks::BeforeSave", [&] { Knocks::BeforeSave(); });  // Paralysis values raised to keep actors down taken back: none is in the save
			GameThread::Part("Pairs::BeforeSave", [&] { Pairs::BeforeSave(); });  // actors held by a pair let go: placed by their states again
			GameThread::Part("Downed::BeforeSave", [&] { Downed::BeforeSave(); });  // our flags never in a save (back next frame while down)
			GameThread::Part("Shots::BeforeSave", [&] { Shots::BeforeSave(); });  // our launches ended first: none is in the save
			GameThread::Part("LooseObjects::BeforeSave", [&] { LooseObjects::BeforeSave(); });  // what a friend holds falls: no copy is saved keyframed
			GameThread::Part("Beasts::BeforeSave", [&] { Beasts::BeforeSave(); });  // the records of NPCs changed for a friend's game are their own in every save
			GameThread::Part("Changes::BeforeSave", [&] { Changes::BeforeSave(); });  // nothing of ours on NPCs kept unseen for a friend's game
			GameThread::Part("Bosses::BeforeSave", [&] { Bosses::BeforeSave(); });  // nor what a script of a boss waited for here
			GameThread::Part("OutOfSight::BeforeSave", [&] { OutOfSight::BeforeSave(); });  // nor on our own followers kept out of sight
			GameThread::Part("Trade::BeforeSave", [&] { Trade::BeforeSave(); });  // what our player was about to give is in their pack again
			GameThread::Part("LootSync::BeforeSave", [&] { LootSync::BeforeSave(MessageText(a_msg)); });  // our takes since the frame read while the spawns' bodies they came from are here
			GameThread::Part("Horses::BeforeSave", [&] { Horses::BeforeSave(); });  // the last ridden horse in it is our player's own, not a friend's they borrowed
			GameThread::Part("Followers::BeforeSave", [&] { Followers::BeforeSave(); });  // none told to wait or counted as hired for a friend is saved so
			GameThread::Part("NpcSync::BeforeSave", [&] { NpcSync::BeforeSave(); });  // copies of spawns first: the stand-ins' save guard names them
			GameThread::Part("WorldObjects::BeforeSave", [&] { WorldObjects::BeforeSave(); });  // what was lent to a stand-in for a friend's use is taken back first
			GameThread::Part("Duels::BeforeSave", [&] { Duels::BeforeSave(); });  // what a duel's foe left burning on our player ends: none is in the save
			GameThread::Part("RemotePlayers::BeforeSave", [&] { RemotePlayers::BeforeSave(); });
			GameThread::Part("WorldClock::BeforeSave", [&] { WorldClock::BeforeSave(); });  // ... and our own timescale goes into it, not the session's
			GameThread::Part("DropSync::BeforeSave", [&] { DropSync::BeforeSave(MessageText(a_msg)); });  // ... and no copy of a dropped item is in it, but our own items lying in the session are
			break;
		case SKSE::MessagingInterface::kDeleteGame:
			logs::debug("Save: \"{}\" was deleted", MessageText(a_msg));
			break;
		default:
			break;
		}
	}

	// The co-save: the list of stand-ins taken out of the world for the save (RemotePlayers), so a load can remove any
	// that the save brought back, and the loot ledger (LootSync): which of the session's moves of loot this world holds,
	// and the ones still waiting for their holder; and the dropped items' record (DropSync): which of the session's drops
	// left this world and which it took in, and the copies taken out for the save; and the radiant jobs that ran for the
	// session's runs (QuestSync), so a load stops one no run claims; the levelled NPCs a session rolled
	// above our player's level (SharedRolls), so they are put back after it, and those our player gave to or took from, so
	// none is rolled again with a gift on it; what each quest gave our player (Keeps), which is all a friend's stage may
	// take back; and what the quests' objects gave them (QuestGifts), so nothing is given twice or lost; what our
	// player has in the chests of others' houses that no other game has there (HouseChests), and the containers they claim
	// (Houses); and what lies on the altars that take armor or weapons, and whose it is (Altars), and in what holds an item (Held); where our own NPCs stood that a session
	// moved (NpcSync); which quest holds our player's controls (ControlsBack); which boss is still to be told of his fight
	// (Fights); and that the chest at Delphine's is our player's own again (PutBy). Nothing else of a
	// session is kept.
	void OnSave(SKSE::SerializationInterface* a_intf)
	{
		GameThread::Part("RemotePlayers::WriteCoSave", [&] { RemotePlayers::WriteCoSave(a_intf); });
		GameThread::Part("LootSync::WriteCoSave", [&] { LootSync::WriteCoSave(a_intf); });
		GameThread::Part("DropSync::WriteCoSave", [&] { DropSync::WriteCoSave(a_intf); });
		GameThread::Part("QuestSync::WriteCoSave", [&] { QuestSync::WriteCoSave(a_intf); });
		GameThread::Part("SharedRolls::WriteCoSave", [&] { SharedRolls::WriteCoSave(a_intf); });
		GameThread::Part("QuestSync::WriteCaughtUp", [&] { QuestSync::WriteCaughtUp(a_intf); });
		GameThread::Part("Keeps::WriteCoSave", [&] { Keeps::WriteCoSave(a_intf); });
		GameThread::Part("LootSync::WriteKept", [&] { LootSync::WriteKept(a_intf); });
		GameThread::Part("HouseChests::WriteCoSave", [&] { HouseChests::WriteCoSave(a_intf); });
		GameThread::Part("Houses::WriteCoSave", [&] { Houses::WriteCoSave(a_intf); });
		GameThread::Part("Altars::WriteCoSave", [&] { Altars::WriteCoSave(a_intf); });
		GameThread::Part("Crossings::WriteCoSave", [&] { Crossings::WriteCoSave(a_intf); });
		GameThread::Part("Held::WriteCoSave", [&] { Held::WriteCoSave(a_intf); });
		GameThread::Part("ControlsBack::WriteCoSave", [&] { ControlsBack::WriteCoSave(a_intf); });
		GameThread::Part("Fights::WriteCoSave", [&] { Fights::WriteCoSave(a_intf); });
		GameThread::Part("QuestGifts::WriteCoSave", [&] { QuestGifts::WriteCoSave(a_intf); });
		GameThread::Part("WorldRecord::WriteCoSave", [&] { WorldRecord::WriteCoSave(a_intf); });
		GameThread::Part("NpcSync::WriteCoSave", [&] { NpcSync::WriteCoSave(a_intf); });
		GameThread::Part("PutBy::WriteCoSave", [&] { PutBy::WriteCoSave(a_intf); });
	}

	// One record of the co-save, read under a guard of its own: should it fail, SKSE passes over what is left of it, and the next is
	// read whole. Each reader takes first what is safe should it not come to its end.
	template <class F>
	void ReadRecord(std::uint32_t a_type, F&& a_read)
	{
		try {
			a_read();
		} catch (const std::exception& e) {
			logs::error("Co-save: the record {:08X} failed as it was read: {}", a_type, e.what());
		} catch (...) {
			logs::error("Co-save: the record {:08X} failed as it was read", a_type);
		}
	}

	void OnLoad(SKSE::SerializationInterface* a_intf)
	{
		std::uint32_t type = 0;
		std::uint32_t version = 0;
		std::uint32_t length = 0;
		while (a_intf->GetNextRecordInfo(type, version, length)) {
			ReadRecord(type, [&] {
				if (type == RemotePlayers::COSAVE_STANDINS) {
					RemotePlayers::ReadCoSave(a_intf, version, length);
				} else if (type == LootSync::COSAVE_LOOT) {
					ControlsBack::WasShared();  // written only for a world that was in a session, by older versions too
					LootSync::ReadCoSave(a_intf, version, length);
				} else if (type == LootSync::COSAVE_HOUSES) {
					LootSync::ReadCoSaveHouses(a_intf, version, length);
				} else if (type == LootSync::COSAVE_LIVES) {
					LootSync::ReadCoSaveLives(a_intf, version, length);
				} else if (type == LootSync::COSAVE_OUT) {
					LootSync::ReadCoSaveOut(a_intf, version, length);
				} else if (type == LootSync::COSAVE_MARKED) {
					LootSync::ReadCoSaveMarked(a_intf, version, length);
				} else if (type == LootSync::COSAVE_OUT_MARKED) {
					LootSync::ReadCoSaveOutMarked(a_intf, version, length);
				} else if (type == DropSync::COSAVE_DROPS) {
					DropSync::ReadCoSave(a_intf, version, length);
				} else if (type == DropSync::COSAVE_OWED) {
					DropSync::ReadOwed(a_intf, version, length);
				} else if (type == DropSync::COSAVE_NAMES) {
					DropSync::ReadNames(a_intf, version, length);
				} else if (type == DropSync::COSAVE_MADE) {
					DropSync::ReadMade(a_intf, version, length);
				} else if (type == QuestSync::COSAVE_RUNS) {
					QuestSync::ReadCoSave(a_intf, version, length);
				} else if (type == SharedRolls::COSAVE_HARDER) {
					SharedRolls::ReadCoSave(a_intf, version, length);
				} else if (type == SharedRolls::COSAVE_GIFTS) {
					SharedRolls::ReadGiftsCoSave(a_intf, version, length);
				} else if (type == QuestSync::COSAVE_CAUGHT_UP) {
					QuestSync::ReadCaughtUp(a_intf, version, length);
				} else if (type == Keeps::COSAVE_KEEPS) {
					Keeps::ReadCoSave(a_intf, version, length);
				} else if (type == LootSync::COSAVE_KEPT) {
					LootSync::ReadKept(a_intf, version, length);
				} else if (type == HouseChests::COSAVE_CHESTS) {
					HouseChests::ReadCoSave(a_intf, version, length);
				} else if (type == HouseChests::COSAVE_LENT) {
					HouseChests::ReadLent(a_intf, version, length);
				} else if (type == HouseChests::COSAVE_OWED) {
					HouseChests::ReadOwed(a_intf, version, length);
				} else if (type == Houses::COSAVE_CLAIMS) {
					Houses::ReadCoSave(a_intf, version, length);
				} else if (type == Altars::COSAVE_ALTARS) {
					Altars::ReadCoSave(a_intf, version, length);
				} else if (type == Crossings::COSAVE_CROSSINGS) {
					Crossings::ReadCoSave(a_intf, version, length);
				} else if (type == Held::COSAVE_HELD) {
					Held::ReadCoSave(a_intf, version, length);
				} else if (type == ControlsBack::COSAVE_CONTROLS) {
					ControlsBack::ReadCoSave(a_intf, version, length);
				} else if (type == ControlsBack::COSAVE_SHARED) {
					ControlsBack::ReadShared(a_intf, version, length);
				} else if (type == Fights::COSAVE_FIGHTS) {
					Fights::ReadCoSave(a_intf, version, length);
				} else if (type == QuestGifts::COSAVE_GIFTS) {
					QuestGifts::ReadCoSave(a_intf, version, length);
				} else if (type == WorldRecord::COSAVE_WORLD) {
					WorldRecord::ReadCoSave(a_intf, version, length);
				} else if (type == NpcSync::COSAVE_HOMES) {
					NpcSync::ReadCoSave(a_intf, version, length);
				} else if (type == NpcSync::COSAVE_STOPS) {
					NpcSync::ReadStops(a_intf, version, length);
				} else if (type == PutBy::COSAVE_PUT_BY) {
					PutBy::ReadCoSave(a_intf, version, length);
				} else {
					logs::warn("Co-save: a record of a type this version does not know ({:08X}); skipped", type);
				}
			});
		}
	}

	void OnRevert(SKSE::SerializationInterface*)
	{
		GameThread::Part("PathTo::ForgetWorld", [&] { PathTo::ForgetWorld("the game is reset"); });
		GameThread::Part("Riding::ForgetWorld", [&] { Riding::ForgetWorld(); });
		GameThread::Part("Furniture::ForgetWorld", [&] { Furniture::ForgetWorld(); });
		GameThread::Part("Pairs::ForgetWorld", [&] { Pairs::ForgetWorld(); });
		GameThread::Part("Downed::ForgetWorld", [&] { Downed::ForgetWorld(); });
		GameThread::Part("Duels::ForgetWorld", [&] { Duels::ForgetWorld(); });
		GameThread::Part("ControlsBack::ForgetWorld", [&] { ControlsBack::ForgetWorld(); });
		GameThread::Part("Awaited::ForgetWorld", [&] { Awaited::ForgetWorld(); });
		GameThread::Part("PutBy::ForgetWorld", [&] { PutBy::ForgetWorld(); });
		GameThread::Part("ShutIn::ForgetWorld", [&] { ShutIn::ForgetWorld(); });
		GameThread::Part("QuestMends::ForgetWorld", [&] { QuestMends::ForgetWorld(); });
		GameThread::Part("GuildEnd::ForgetWorld", [&] { GuildEnd::ForgetWorld(); });
		GameThread::Part("WayBack::ForgetWorld", [&] { WayBack::ForgetWorld(); });
		GameThread::Part("Knocks::ForgetWorld", [&] { Knocks::ForgetWorld(); });
		GameThread::Part("Minds::ForgetWorld", [&] { Minds::ForgetWorld(); });
		GameThread::Part("Fights::ForgetWorld", [&] { Fights::ForgetWorld(); });
		GameThread::Part("HitWord::ForgetWorld", [&] { HitWord::ForgetWorld(); });
		GameThread::Part("Bosses::ForgetWorld", [&] { Bosses::ForgetWorld(); });
		GameThread::Part("Dragons::ForgetWorld", [&] { Dragons::ForgetWorld(); });
		GameThread::Part("Changes::ForgetWorld", [&] { Changes::ForgetWorld(); });
		GameThread::Part("LooseObjects::ForgetWorld", [&] { LooseObjects::ForgetWorld(); });
		GameThread::Part("Bodies::ForgetWorld", [&] { Bodies::ForgetWorld(); });
		GameThread::Part("Shots::ForgetWorld", [&] { Shots::ForgetWorld(); });
		GameThread::Part("Party::ForgetWorld", [&] { Party::ForgetWorld(); });
		GameThread::Part("SkillXp::ForgetWorld", [&] { SkillXp::ForgetWorld(); });
		GameThread::Part("PlayerHits::ForgetWorld", [&] { PlayerHits::ForgetWorld(); });
		GameThread::Part("Effects::ForgetWorld", [&] { Effects::ForgetWorld(); });
		GameThread::Part("Beasts::ForgetWorld", [&] { Beasts::ForgetWorld(); });
		GameThread::Part("Scenes::ForgetWorld", [&] { Scenes::ForgetWorld(); });
		GameThread::Part("Guards::ForgetWorld", [&] { Guards::ForgetWorld(); });
		GameThread::Part("Apocrypha::ForgetWorld", [&] { Apocrypha::ForgetWorld(); });
		GameThread::Part("Followers::ForgetWorld", [&] { Followers::ForgetWorld(); });
		GameThread::Part("Horses::ForgetWorld", [&] { Horses::ForgetWorld(); });
		GameThread::Part("NpcSync::ForgetWorld", [&] { NpcSync::ForgetWorld(); });
		GameThread::Part("Crime::ForgetWorld", [&] { Crime::ForgetWorld(); });
		GameThread::Part("OpeningGhosts::ForgetWorld", [&] { OpeningGhosts::ForgetWorld(); });
		GameThread::Part("RemotePlayers::ForgetStandIns", [&] { RemotePlayers::ForgetStandIns(); });
		GameThread::Part("LootSync::RevertCoSave", [&] { LootSync::RevertCoSave(); });
		GameThread::Part("HouseChests::RevertCoSave", [&] { HouseChests::RevertCoSave(); });
		GameThread::Part("Houses::RevertCoSave", [&] { Houses::RevertCoSave(); });
		GameThread::Part("Crossings::RevertCoSave", [&] { Crossings::RevertCoSave(); });
		GameThread::Part("Altars::RevertCoSave", [&] { Altars::RevertCoSave(); });
		GameThread::Part("Held::RevertCoSave", [&] { Held::RevertCoSave(); });
		GameThread::Part("Houses::ForgetWorld", [&] { Houses::ForgetWorld(); });
		GameThread::Part("PutBy::RevertCoSave", [&] { PutBy::RevertCoSave(); });
		GameThread::Part("DropSync::RevertCoSave", [&] { DropSync::RevertCoSave(); });
		GameThread::Part("QuestSync::RevertCoSave", [&] { QuestSync::RevertCoSave(); });
		GameThread::Part("SharedRolls::RevertCoSave", [&] { SharedRolls::RevertCoSave(); });
		GameThread::Part("Keeps::RevertCoSave", [&] { Keeps::RevertCoSave(); });
		GameThread::Part("QuestGifts::RevertCoSave", [&] { QuestGifts::RevertCoSave(); });
		GameThread::Part("WorldRecord::RevertCoSave", [&] { WorldRecord::RevertCoSave(); });
		GameThread::Part("NpcSync::RevertCoSave", [&] { NpcSync::RevertCoSave(); });
	}

	// Which runtime CommonLib picked (its addresses are that line's), and every feature turned off on it.
	void LogRuntime()
	{
		const bool se = REL::Module::IsSE();
		logs::info("Runtime: {} ({} Address Library ids)", se ? "SE (Special Edition line, 1.5.97)" : "AE (Anniversary Edition line)", se ? "SE" : "AE");
		if (!se) {
			logs::info("Runtime: no feature is off on this runtime");
			return;
		}
		if (RuntimeFeatures::OFF_ON_SE.empty()) {
			logs::info("Runtime: no feature is off on this runtime");
		}
		for (const auto& feature : RuntimeFeatures::OFF_ON_SE) {
			logs::warn("Runtime: off on this runtime: {} ({}): its 1.5.97 engine code is not matched yet", feature.what, feature.key);
		}
	}

	// False when the plugin must not load into this game.
	bool CheckRuntime(const REL::Version& a_runtime)
	{
		const auto shown = a_runtime.string(".");
		switch (RuntimeSupport::Judge(a_runtime.major(), a_runtime.minor(), a_runtime.patch())) {
		case RuntimeSupport::Verdict::kRefused:
			logs::error("This is game version {}: SkyrimCoop needs Skyrim Special Edition {}.{}.{}, or {}.{}.{} or later (Skyrim VR and the 2011 game are not supported). Not loaded.",
				shown, RuntimeSupport::SPECIAL_EDITION[0], RuntimeSupport::SPECIAL_EDITION[1], RuntimeSupport::SPECIAL_EDITION[2], RuntimeSupport::OLDEST[0],
				RuntimeSupport::OLDEST[1], RuntimeSupport::OLDEST[2]);
			return false;
		case RuntimeSupport::Verdict::kSpecialEdition:
			logs::warn("Game version {}: experimental. The mod is made and tested on {}.{}.{}; it loads here, but the whole mod has not been tested on this version.", shown,
				RuntimeSupport::TESTED[0], RuntimeSupport::TESTED[1], RuntimeSupport::TESTED[2]);
			return true;
		case RuntimeSupport::Verdict::kOlder:
			logs::warn("Game version {}: experimental. The mod is made and tested on {}.{}.{}; it loads here, but the whole mod has not been tested on this version.", shown,
				RuntimeSupport::TESTED[0], RuntimeSupport::TESTED[1], RuntimeSupport::TESTED[2]);
			return true;
		case RuntimeSupport::Verdict::kNewer:
			logs::warn("Game version {}: newer than {}.{}.{}, the version the mod is tested on. It may work; nothing is promised.", shown,
				RuntimeSupport::TESTED[0], RuntimeSupport::TESTED[1], RuntimeSupport::TESTED[2]);
			return true;
		case RuntimeSupport::Verdict::kSupported:
			break;
		}
		logs::info("Game version {} (the tested one)", shown);
		return true;
	}
}

SKSE_PLUGIN_LOAD(const SKSE::LoadInterface* a_skse)
{
	// Before SKSE::Init opens (and empties) the log: the last launches' logs are kept.
	const auto notKept = Log::RotateBeforeInit();

	SKSE::Init(a_skse, SKSE::InitInfo{ .logLevel = spdlog::level::info, .logName = Log::NAME });
	// The room for every hook put in code (src/game/EntryHook.h says what each takes), added up by part in
	// docs/PROTOCOL-049.md, "The trampoline"; the hooks of tables need none. Here and once only: CommonLib heeds the first
	// call alone (InitTrampoline is under std::call_once), so a second one adds nothing and a hook that finds no room ends
	// the game at its start.
	SKSE::AllocTrampoline(TrampolineRoom::SIZE);
	Log::InstallScrubber();
	MainThread::NoteMain();

	if (notKept) {
		logs::warn("Log: could not keep the previous log ({}); it was overwritten", notKept.message());
	}
	// The first line of the log names the build: what a bug report is read by.
	if (const auto plugin = SKSE::PluginDeclaration::GetSingleton()) {
		const auto version = plugin->GetVersion();
		logs::info("SkyrimCoop {}.{}.{} (protocol {})", version.major(), version.minor(), version.patch(), Protocol::VERSION);
	} else {
		logs::info("SkyrimCoop (protocol {})", Protocol::VERSION);
	}
	if constexpr (sizeof(SKYRIMCOOP_BUILD_LABEL) > 1) {
		logs::info("SkyrimCoop build {}", SKYRIMCOOP_BUILD_LABEL);
	}
#ifdef SKYRIMCOOP_COMPARE_RULES
	logs::warn("SkyrimCoop: this build compares rules (xmake.lua, compare_rules): for testing, never for players");
#endif
	if (a_skse->IsEditor()) {
		logs::info("This is the Creation Kit, not the game. Not loaded.");
		return false;
	}
	if (!CheckRuntime(a_skse->RuntimeVersion())) {
		return false;
	}
	if (!CheckAddressLibrary(a_skse->RuntimeVersion())) {
		return false;
	}
	LogRuntime();

	Platform::LogStartup();
	Config::Load();

	const auto messaging = SKSE::GetMessagingInterface();
	if (!messaging || !messaging->RegisterListener(OnSKSEMessage)) {
		logs::error("SKSE: could not register for its messages. Not loaded.");
		return false;
	}

	if (const auto serialization = SKSE::GetSerializationInterface()) {
		serialization->SetUniqueID(COSAVE_ID);
		serialization->SetSaveCallback(OnSave);
		serialization->SetLoadCallback(OnLoad);
		serialization->SetRevertCallback(OnRevert);
	} else {
		logs::warn("SKSE: no co-save interface; nothing of the mod will be kept in saves");
	}

	CrashWatch::Install();  // after the ini (bCrashReport) and the log
	MemoryGuard::Install(Config::Get().devChannel, Config::Get().memoryGuard, Config::Get().memoryGuardSize, REL::Module::get().version() == SKSE::RUNTIME_SSE_1_7_104);
	{
		const auto skse = a_skse->SKSEVersion();  // packed as SKSE packs it: major, minor, build in its top 8, 8 and 12 bits
		BugReport::Install(std::format("{}, SKSE {}.{}.{}", a_skse->RuntimeVersion().string("."), skse >> 24, (skse >> 16) & 0xFF, (skse >> 4) & 0xFFF));
	}
	// Last, once nothing can fail the load: a plugin that is not loaded leaves no listener thread and no patched import.
	DevChannel::Start();
	VirtualPad::Install();  // developer channel only; before the game makes its gamepad
	// On the main thread before the game's loop runs, so the main update is never patched under its feet; the tick it
	// calls is set at kDataLoaded (GameThread::Install). Not written: no tick, multiplayer is off this run (said in the log).
	GameThread::HookFrame();
	GameThread::HookQuit();

	return true;
}
