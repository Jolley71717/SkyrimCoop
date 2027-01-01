#include "DevCommands.h"

#include "BanList.h"
#include "BugReport.h"
#include "Config.h"
#include "CrashWatch.h"
#include "game/Apocrypha.h"
#include "game/HostRules.h"
#include "game/Menu.h"
#include "game/TextShow.h"
#include "DevLine.h"
#include "MainThread.h"
#include "FirstTest.h"
#include "GroundRules.h"
#include "Log.h"
#include "Protocol.h"
#include "Redact.h"
#include "RuntimeFeatures.h"
#include "game/ActorEngine.h"
#include "game/Changes.h"
#include "game/Chat.h"
#include "game/Console.h"
#include "game/DropSync.h"
#include "game/EngineDelete.h"
#include "game/Face.h"
#include "game/FacePictureRead.h"
#include "game/FaceRules.h"
#include "game/FriendMarkers.h"
#include "game/Beasts.h"
#include "game/Guards.h"
#include "game/GuildEnd.h"
#include "game/Scenes.h"
#include "game/Altars.h"
#include "game/Held.h"
#include "game/Bodies.h"
#include "game/Furniture.h"
#include "game/LooksTry.h"
#include "game/NewGame.h"
#include "game/OpeningGhosts.h"
#include "game/LooseObjects.h"
#include "game/GameThread.h"
#include "game/HelpBoxes.h"
#include "game/HouseChests.h"
#include "game/Keeps.h"
#include "game/LocalPlayer.h"
#include "game/Conversations.h"
#include "game/CraftTables.h"
#include "game/Crossings.h"
#include "game/LootSync.h"
#include "game/MapShare.h"
#include "game/MemoryGuard.h"
#include "game/MetBody.h"
#include "game/Bring.h"
#include "game/GoTo.h"
#include "game/TextureRelease.h"
#include "game/Trade.h"
#include "game/TravelTogether.h"
#include "game/NpcSync.h"
#include "game/PlayerActions.h"
#include "game/Pickups.h"
#include "game/PuzzleStates.h"
#include "game/QuestGifts.h"
#include "game/QuestMends.h"
#include "game/QuestRewards.h"
#include "game/QuestSync.h"
#include "game/QuitSounds.h"
#include "game/Traps.h"
#include "game/HeadShape.h"
#include "game/PutBy.h"
#include "game/RaceMenu.h"
#include "game/RemotePlayers.h"
#include "game/Rest.h"
#include "game/Riding.h"
#include "game/Allies.h"
#include "game/Followers.h"
#include "game/Horses.h"
#include "game/PlayerHits.h"
#include "game/Damage.h"
#include "game/Effects.h"
#include "game/Awaited.h"
#include "game/ControlsBack.h"
#include "game/Crime.h"
#include "game/WayBack.h"
#include "game/Downed.h"
#include "game/Duels.h"
#include "game/Encounters.h"
#include "game/Pairs.h"
#include "game/Reactions.h"
#include "game/Knocks.h"
#include "game/Dragons.h"
#include "game/Fights.h"
#include "game/Bosses.h"
#include "game/Marks.h"
#include "game/HitWord.h"
#include "game/Minds.h"
#include "game/Party.h"
#include "game/Pings.h"
#include "game/SkillXp.h"
#include "game/Sneaking.h"
#include "game/SaveCheck.h"
#include "game/SharedRolls.h"
#include "game/Shots.h"
#include "game/ShutIn.h"
#include "game/StandInPeace.h"
#include "game/VirtualKeys.h"
#include "game/PathTo.h"
#include "game/VirtualPad.h"
#include "game/Water.h"
#include "game/WorldClock.h"
#include "game/WorldObjects.h"
#include "game/WorldRecord.h"
#include "game/WornShapes.h"
#include "net/Session.h"
#include "steam/Steam.h"
#include "steam/SteamProbe.h"

#include <limits>
#include <map>
#include <numbers>

namespace DevCommands
{
	namespace
	{
		using Clock = std::chrono::steady_clock;

		std::string game = "?";
		std::string addressLibrary = "?";
		FirstTest   firstTest;

		// status: one line of key=value, never a name or a Steam id (the rig's logs keep it). callbacks= tells a game that
		// never runs Steam's callbacks (stays 0) from Steam not answering (it counts up, the lobby still doesn't come). runtime= is
		// the game line the plugin runs on (SE 1.5.97, AE 1.6 and later) and seoff= how many features it turned off for SE
		// (src/RuntimeFeatures.h; 0 on AE).
		std::string Status(std::string_view)
		{
			const auto steam = Steam::Available();
			const bool se = REL::Module::IsSE();
			return std::format("skyrimcoop protocol={} game={} addrlib={} runtime={} seoff={} ticks={} frameHook={} offThread={} postedMost={} steam={} steamPath={} loggedon={} app={} relay={} hosting={} lobby={} members={} callbacks={}",
				Protocol::VERSION, game, addressLibrary, se ? "SE" : "AE", se ? RuntimeFeatures::OFF_ON_SE.size() : 0, GameThread::Ticks(), GameThread::HookState(), MainThread::OffThread(), MainThread::PostedMost(), steam ? "ready" : "unavailable", Steam::ApiPath(), Steam::LoggedOn(), Steam::AppId(),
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
				Steam::StartHosting(Protocol::Seats(Config::Get().maxPlayers));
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

		// session [host | leave]: this game's part in the session (net/Session.h), one line, no names or Steam ids; status ends
		// with steamPath=, how the mod reaches Steam (Steam::ApiPath).
		std::string SessionCommand(std::string_view a_args)
		{
			const auto words = DevLine::Words(a_args);
			const auto what = words.empty() ? std::string_view{} : words[0];
			if (what == "host") {
				std::string why;
				return Session::Host(why) ? "hosting " + Session::Describe() : "error: " + why;
			}
			// here on, here off: what this game hosts from now on is for this PC alone, no Steam (Session::HostHere)
			if (what == "here" && words.size() == 2 && (words[1] == "on" || words[1] == "off")) {
				return Session::HostHere(words[1] == "on") ? "here " + std::string{ words[1] } : "error: hosting already: session leave first";
			}
			if (what == "leave") {
				Session::Leave("asked on the developer channel");
				return "left " + Session::Describe();
			}
			// join <host[:port]>: a server by its address over UDP, as the menu's server address does (the fast lane's own
			// server on 127.0.0.1, docs/FASTLANE.md); status says when it is let in (welcomed=1)
			if (what == "join") {
				if (words.size() != 2) {
					return "error: usage: session join <host[:port]>";
				}
				return Session::JoinAddress(std::string{ words[1] }) ? "joining " + Session::Describe() : "error: in a session already: session leave first";
			}
			// kick <player>, ban <player>, unban <code>: the host's, as the menu's Players page; bans: the list, by code and day
			if ((what == "kick" || what == "ban") && words.size() == 2) {
				std::uint32_t player = 0;
				if (const auto [end, error] = std::from_chars(words[1].data(), words[1].data() + words[1].size(), player); error != std::errc{} || end != words[1].data() + words[1].size()) {
					return "error: a player is a number";
				}
				return Session::Command(what == "kick" ? Protocol::HostAction::kKick : Protocol::HostAction::kBan, player) ? "asked" : "error: not hosting";
			}
			if (what == "bans" || (what == "unban" && words.size() == 2)) {
				std::string out;
				for (const auto& ban : Session::Now().bans) {
					const auto code = BanList::AliasOf(ban.id);
					if (what == "unban" && code == words[1]) {
						return Session::Command(Protocol::HostAction::kUnban, 0, ban.id) ? "asked" : "error: not hosting";
					}
					out += " " + code + "/" + ban.since;
				}
				return what == "unban" ? "error: no such ban" : "bans" + (out.empty() ? " none" : out);
			}
			// requests: who waits for our word to join, by number and how they came (/away: their connection dropped); letin, turnaway, banasker <number>: the answer
			if (what == "requests") {
				std::string out;
				for (const auto& request : Session::Now().requests) {
					out += std::format(" {}/{}{}", request.number, request.steam ? request.account.empty() ? "steam-unnamed" : request.steamFriend.value_or(false) ? "steam-friend" : "steam" : "address", request.away ? "/away" : "");
				}
				return "requests" + (out.empty() ? " none" : out);
			}
			// ask on, ask off: whether we are asked, for this session alone (the setting stays)
			if (what == "ask" && words.size() == 2 && (words[1] == "on" || words[1] == "off")) {
				return Session::AskBeforeJoin(words[1] == "on") ? "asked" : "error: not hosting";
			}
			if ((what == "letin" || what == "turnaway" || what == "banasker") && words.size() == 2) {
				const auto number = DevLine::Number(words[1]);
				if (!number || *number > 0xFFFFFFFF) {
					return "error: a request is a number";
				}
				const auto verdict = what == "letin" ? Protocol::JoinVerdict::kLetIn : what == "turnaway" ? Protocol::JoinVerdict::kTurnAway : Protocol::JoinVerdict::kBan;
				return Session::Answer(static_cast<std::uint32_t>(*number), verdict) ? "asked" : "error: not hosting";
			}
			if (what.empty() || what == "status") {
				return Session::Describe() + " steamPath=" + std::string{ Steam::ApiPath() };
			}
			// character: the id the game gives a character and writes in its saves' names, 0 for none (HostWorld.h)
			if (what == "character" && words.size() == 1) {
				const auto manager = RE::BGSSaveLoadManager::GetSingleton();
				return std::format("character={:08X}", manager ? manager->currentCharacterID : 0u);
			}
			return "error: usage: session [host | here on|off | join <host[:port]> | leave | status | character | kick <player> | ban <player> | unban <code> | bans | requests | ask on|off | letin <number> | turnaway <number> | banasker <number>]";
		}

		// log [path | flush]: where this game's log is, and its lines written out now (the fast lane reads it as they come)
		std::string LogCommand(std::string_view a_args)
		{
			const auto words = DevLine::Words(a_args);
			if (words.size() == 1 && words[0] == "path") {
				return Log::Path().string();
			}
			if (words.size() == 1 && words[0] == "flush") {
				Log::Flush();
				return "flushed";
			}
			return "error: usage: log [path | flush]";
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

		// chat [open | say <characters> | mute <player id> <on|off>]: the text chat (Chat.h), counts only: no text, no name.
		// say sends a line of that many letters of its own.
		std::string ChatCommand(std::string_view a_args)
		{
			return Chat::Command(a_args);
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
		std::string Distinct(std::string_view a_args);

		std::string FaceMenu(const std::vector<std::string_view>& a_words);

		std::string FacesCommand(std::string_view a_args)
		{
			const auto words = DevLine::Words(a_args);
			if (!words.empty() && words[0] == "nudge") {
				return Face::Nudge(words.size() > 1 ? words[1] : std::string_view{});
			}
			if (!words.empty() && words[0] == "distinct") {
				return Distinct(words.size() > 1 ? words[1] : std::string_view{});
			}
			if (words.size() == 1 && words[0] == "picture") {
				// the one friend's here: what their face is drawn with against what ours is (game/FacePicture.h)
				const auto all = RemotePlayers::StandIns();
				return all.size() == 1 ? FacePicture::Command(all.front().second.get()) : std::format("error: {} friends' stand-ins here, it wants one", all.size());
			}
			if (words.size() == 2 && words[0] == "keep") {
				return FacePicture::Keep(words[1]);
			}
			if (words.size() == 1 && words[0] == "whose") {
				return FacePicture::Whose(RemotePlayers::StandIns());
			}
			if (!words.empty() && words[0] == "menu") {
				return FaceMenu(words);
			}
			if (!words.empty() && words[0] == "rebuild" && (words.size() == 1 || words[1] == "first")) {
				return RemotePlayers::RebuildFace(words.size() > 1);
			}
			if (!words.empty()) {
				return "error: usage: faces [nudge [undo] | distinct [1 | 2 | 3 | 4 | undo] | picture | keep <name> | whose | menu [<paint> <colour> | done] | rebuild [first]]";
			}
			return Face::Describe(Session::SessionFaceHash) + " | " + RemotePlayers::Faces(Session::SessionFaceHash);
		}

		// modlooks: what looks mods keep of our player and of each stand-in here (RaceMenu::Describe); with words, LooksTry's.
		std::string ModLooksCommand(std::string_view a_args)
		{
			if (const auto words = DevLine::Words(a_args); !words.empty()) {
				return LooksTry::Command(words);
			}
			return RaceMenu::Describe() + " | " + HeadShape::Describe() + RemotePlayers::DescribeHeads() + " | " + WornShapes::Describe();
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

		// ground DX,DY [DX,DY...]: a walk over the land through those offsets from our player, one point each GROUND_STEP
		// units (the land's own height, TES::GetLandHeight), as the fast lane's bot takes it (--path): a friend who walked
		// at one height through a hill would have its stand-in dropped or put back all the way. steepest: the most the land
		// climbs or drops over a point's length, in degrees; water=1 when a point is under water.
		//
		// ground clear DX,DY DX,DY...: whether that walk is clear of solid things for a body's width (GroundRules::RaysOf),
		// for the fast lane's `need clear`: clear=1, or clear=0 with the first thing met and how far along (actor=1: someone
		// who may move on; an animal stood on a way in a game). The rays are the
		// engine's own (bhkWorld::PickObject, slot 0x33, +104BE80), on the character controllers' layer, so they meet what
		// stops an actor. The engine turns a pick away once a frame's picks took too long (its pickFailed): an error then,
		// never "clear".
		std::string GroundClear(RE::TESObjectCELL* a_cell, const std::vector<GroundRules::Point>& a_points)
		{
			const auto world = a_cell ? a_cell->GetbhkWorld() : nullptr;
			if (!world) {
				return "error: no physics world here";
			}
			const float scale = RE::bhkWorld::GetWorldScale();
			const auto  rays = GroundRules::RaysOf(a_points);
			for (const auto& ray : rays) {
				RE::bhkPickData pick;
				pick.rayInput.from = RE::hkVector4{ ray.from.x * scale, ray.from.y * scale, ray.from.z * scale, 0.0f };
				pick.rayInput.to = RE::hkVector4{ ray.to.x * scale, ray.to.y * scale, ray.to.z * scale, 0.0f };
				pick.rayInput.filterInfo.SetCollisionLayer(RE::COL_LAYER::kCharController);
				MetBody::Owner owner;
				{
					RE::BSReadLockGuard guard{ world->worldLock };  // a pick within it gets in (SafeSpots' Ray)
					world->PickObject(pick);
					if (pick.pickFailed) {
						return "error: the engine turned a pick away (too many this frame)";
					}
					if (!pick.rayOutput.HasHit()) {
						continue;
					}
					owner = MetBody::OwnerOf(*pick.rayOutput.rootCollidable);
				}
				float along = 0.0f;
				for (std::size_t i = 1; i <= ray.leg; ++i) {
					along += std::hypot(a_points[i].x - a_points[i - 1].x, a_points[i].y - a_points[i - 1].y);
				}
				const float share = pick.rayOutput.hitFraction;
				const auto  at = RE::NiPoint3{ ray.from.x + (ray.to.x - ray.from.x) * share, ray.from.y + (ray.to.y - ray.from.y) * share,
                    ray.from.z + (ray.to.z - ray.from.z) * share };
				const auto  ref = MetBody::RefOf(owner);
				const auto  base = ref ? ref->GetBaseObject() : nullptr;
				return std::format("clear=0 along={:.0f} at={:.0f},{:.0f},{:.0f} over={:.0f} actor={} ref={} base={}", along, at.x, at.y, at.z, at.z - a_points[ray.leg].z,
					ref && ref->As<RE::Actor>() ? 1 : 0, ref ? std::format("{:08X}", ref->GetFormID()) : "none", base ? std::format("{:08X}", base->GetFormID()) : "none");
			}
			return std::format("clear=1 points={} rays={}", a_points.size(), rays.size());
		}

		// ground around X,Y,Z: what stands about a spot, for naming what held a stand-in there (GroundRules::RaysAround):
		// around=<things> rays=<n>, then for each thing the nearest place a ray met it (way: degrees, 0 north, 90 east;
		// ref=none is the land or what belongs to no reference).
		std::string GroundAround(RE::TESObjectCELL* a_cell, std::string_view a_at)
		{
			const auto world = a_cell ? a_cell->GetbhkWorld() : nullptr;
			if (!world) {
				return "error: no physics world here";
			}
			float at[3]{};
			for (std::size_t i = 0; i < 3; ++i) {
				const auto [end, error] = std::from_chars(a_at.data(), a_at.data() + a_at.size(), at[i]);
				a_at.remove_prefix(static_cast<std::size_t>(end - a_at.data()));
				if (error != std::errc{} || !std::isfinite(at[i]) || (i < 2 ? !a_at.starts_with(',') : !a_at.empty())) {
					return "error: usage: ground around X,Y,Z (a place in the world)";
				}
				if (i < 2) {
					a_at.remove_prefix(1);
				}
			}
			struct Met
			{
				float       away = 0.0f, up = 0.0f;
				std::size_t way = 0;
				bool        actor = false;
				RE::FormID  base = 0;
			};
			const float               scale = RE::bhkWorld::GetWorldScale();
			std::map<RE::FormID, Met> met;
			const auto                rays = GroundRules::RaysAround({ at[0], at[1], at[2] });
			for (const auto& ray : rays) {
				RE::bhkPickData pick;
				pick.rayInput.from = RE::hkVector4{ ray.from.x * scale, ray.from.y * scale, ray.from.z * scale, 0.0f };
				pick.rayInput.to = RE::hkVector4{ ray.to.x * scale, ray.to.y * scale, ray.to.z * scale, 0.0f };
				pick.rayInput.filterInfo.SetCollisionLayer(RE::COL_LAYER::kCharController);
				MetBody::Owner owner;
				{
					RE::BSReadLockGuard guard{ world->worldLock };  // a pick within it gets in (SafeSpots' Ray)
					world->PickObject(pick);
					if (pick.pickFailed) {
						return "error: the engine turned a pick away (too many this frame)";
					}
					if (!pick.rayOutput.HasHit()) {
						continue;
					}
					owner = MetBody::OwnerOf(*pick.rayOutput.rootCollidable);
				}
				const auto  ref = MetBody::RefOf(owner);
				const auto  base = ref ? ref->GetBaseObject() : nullptr;
				const Met   one{ pick.rayOutput.hitFraction * GroundRules::AROUND, ray.from.z - at[2], ray.leg, ref && ref->As<RE::Actor>(), base ? base->GetFormID() : 0 };
				const auto [it, fresh] = met.try_emplace(ref ? ref->GetFormID() : 0, one);
				if (!fresh && one.away < it->second.away) {
					it->second = one;
				}
			}
			std::string out = std::format("around={} rays={}", met.size(), rays.size());
			for (const auto& [ref, one] : met) {
				out += std::format(" | ref={} base={:08X} actor={} away={:.0f} up={:.0f} way={:.0f}", ref ? std::format("{:08X}", ref) : "none", one.base, one.actor ? 1 : 0, one.away, one.up,
					static_cast<float>(one.way) * 360.0f / static_cast<float>(GroundRules::AROUND_WAYS));
			}
			return out;
		}

		std::string GroundCommand(std::string_view a_args)
		{
			constexpr float       GROUND_STEP = 64.0f;
			constexpr std::size_t GROUND_POINTS = 128;
			auto       words = DevLine::Words(a_args);
			const bool clear = !words.empty() && words[0] == "clear";
			if (clear) {
				words.erase(words.begin());
			}
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto tes = RE::TES::GetSingleton();
			const auto cell = player ? player->GetParentCell() : nullptr;
			if (words.size() == 2 && words[0] == "around") {
				return GroundAround(cell, words[1]);
			}
			if (words.empty()) {
				return "error: usage: ground [clear] DX,DY [DX,DY...] (offsets from our player) | ground around X,Y,Z";
			}
			if (!tes || !cell || cell->IsInteriorCell()) {
				return "error: our player is not outside in the world";
			}
			const auto from = player->GetPosition();
			std::vector<RE::NiPoint3> corners;
			for (const auto word : words) {
				const auto comma = word.find(',');
				float      dx = 0.0f, dy = 0.0f;
				const auto read = [](std::string_view a_text, float& a_out) {
					const auto [end, error] = std::from_chars(a_text.data(), a_text.data() + a_text.size(), a_out);
					return error == std::errc{} && end == a_text.data() + a_text.size() && std::isfinite(a_out);
				};
				if (comma == std::string_view::npos || !read(word.substr(0, comma), dx) || !read(word.substr(comma + 1), dy)) {
					return std::format("error: '{}' is no DX,DY", word);
				}
				corners.push_back({ from.x + dx, from.y + dy, from.z });
			}
			std::string path;
			std::vector<GroundRules::Point> points;
			std::size_t count = 0;
			float       steepest = 0.0f, last = 0.0f;
			bool        water = false;
			const auto  add = [&](RE::NiPoint3 a_at) {
				float land = 0.0f;
				if (!tes->GetLandHeight(a_at, land) || !std::isfinite(land)) {
					return false;
				}
				if (count != 0) {
					steepest = std::max(steepest, std::atan2(std::abs(land - last), GROUND_STEP) * 180.0f / std::numbers::pi_v<float>);
				}
				a_at.z = land + 1.0f;
				const auto surface = Water::HeightAt(a_at, tes->GetCell(a_at));
				water = water || (surface && *surface > land);
				path += std::format("{}{:.0f},{:.0f},{:.0f}", count == 0 ? "" : ";", a_at.x, a_at.y, land);
				points.push_back({ a_at.x, a_at.y, land });
				last = land;
				++count;
				return true;
			};
			for (std::size_t i = 0; i < corners.size(); ++i) {
				const auto a = i == 0 ? corners[0] : corners[i - 1];
				const auto b = corners[i];
				const auto steps = i == 0 ? std::size_t{ 1 } : std::max<std::size_t>(1, static_cast<std::size_t>(std::ceil(std::hypot(b.x - a.x, b.y - a.y) / GROUND_STEP)));
				for (std::size_t step = 1; step <= steps; ++step) {
					const float t = static_cast<float>(step) / static_cast<float>(steps);
					const auto  at = i == 0 ? b : RE::NiPoint3{ a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, from.z };
					if (count >= GROUND_POINTS) {
						return std::format("error: more than {} points: a shorter walk", GROUND_POINTS);
					}
					if (!add(at)) {
						return std::format("error: no land loaded at ({:.0f},{:.0f})", at.x, at.y);
					}
				}
			}
			if (clear) {
				return GroundClear(cell, points);
			}
			return std::format("path={} points={} steepest={:.0f} water={}", path, count, steepest, water ? 1 : 0);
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

		// markers: what the compass, the names and the maps drew last (FriendMarkers::Command).
		std::string MarkersCommand(std::string_view)
		{
			return FriendMarkers::Command();
		}

		// mapshare [ref <hex> | near [radius] [lacking] | add <hex>]: the map markers shared: ours read, sent, heard, put on our map, the notices; one
		// marker as our map has it; the markers near our player; one put on our map (MapShare::Command).
		std::string MapShareCommand(std::string_view a_args)
		{
			return MapShare::Command(a_args);
		}

		// pings [press | mark <x> <y> <z> | unmark]: the pings and waypoints sent, heard and up, and our own map marker as the
		// game has it; `press` is the ping key, `mark` puts our own marker there (or moves it) by the game's own function and
		// `unmark` takes it off (Pings::Command).
		std::string PingsCommand(std::string_view a_args)
		{
			return Pings::Command(a_args);
		}

		// travel [follow | go <marker hex> | topics]: trips said and heard, the offer standing, follows and refusals; `follow`
		// presses the follow key, `go` fast travels our player by the game's own call, `topics` lists an open talk's topics
		// (TravelTogether::Command).
		std::string TravelCommand(std::string_view a_args)
		{
			return TravelTogether::Command(a_args);
		}

		// newgame [together | ready [off] | start | begin | racemenu close]: the waiting room, our own new game and the opening
		// (NewGame::Command). newgame friends: the figures of friends in our opening (OpeningGhosts::Describe).
		std::string NewGameCommand(std::string_view a_args)
		{
			if (a_args == "friends") {
				return OpeningGhosts::Describe();
			}
			return NewGame::Command(a_args);
		}
		// bring [status]: `bring` asks every other player to come to ours, as the bring key does; `bring status` says asks
		// sent, friends' answers (came, refused by reason), asks heard and what we answered (Bring::Command).
		std::string BringCommand(std::string_view a_args)
		{
			return Bring::Command(a_args);
		}
		// goto <player> | status: `goto 2` goes to player 2 as the menu's row does (with no question first); `goto status`
		// the counts and, for each friend, whether they can be gone to and whether there is a way out there (GoTo::Command).
		std::string GoToCommand(std::string_view a_args)
		{
			return GoTo::Command(a_args);
		}
		// rest [ask <hours> | yes | too | no | key]: sleep and wait together: the ask that stands and what our game does about
		// it; `ask` to `no` answer as the menu does, `key` presses the rest key (Rest::Command).
		std::string RestCommand(std::string_view a_args)
		{
			return Rest::Command(a_args);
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
		// downed mark: our player marked as another co-op mod leaves them in a save (Downed::MarkAsLeft).
		std::string DownedCommand(std::string_view a_args)
		{
			if (const auto words = DevLine::Words(a_args); !words.empty() && words[0] == "mark") {
				return Downed::MarkAsLeft();
			}
			return Downed::Describe() + " | quests: " + ControlsBack::Describe() + " | putby: " + PutBy::Describe() + " | shutin: " + ShutIn::Describe() + " | wayback: " + WayBack::Describe() + " | awaited: " + Awaited::Describe() + " | mends: " + QuestMends::Describe() + " | guild: " + GuildEnd::Describe();
		}

		// reactions: copies' hit reactions our player caused, sent to their runners, and a friend's played on the NPCs we run
		// (Reactions::Describe). reactions play <id> <event> [<magnitude> [<direction>]]: one shown on that actor.
		std::string ReactionsCommand(std::string_view a_args)
		{
			const auto words = DevLine::Words(a_args);
			return !words.empty() && words[0] == "play" ? Reactions::PlayCommand(words) : Reactions::Describe();
		}

		// sneak [look <id>]: what NPCs notice of our player and the friends (Sneaking::Command).
		std::string SneakCommand(std::string_view a_args)
		{
			return Sneaking::Command(a_args);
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

		// fights [<form id>]: what scripts heard of NPCs' fights, and who waits for its runner (Fights::Command).
		std::string FightsCommand(std::string_view a_args)
		{
			return Fights::Command(a_args);
		}

		// minds [<form id>]: what calms, frightens, enrages or paralyses NPCs, held in every game (Minds::Command).
		std::string MindsCommand(std::string_view a_args)
		{
			return Minds::Command(a_args);
		}

		// dragons [next <days> | hold <id> | home <mound> | fly <id> 0|1 | pretend <quest> <id>]: dragon attacks that are the group's (Dragons::Command).
		std::string DragonsCommand(std::string_view a_args)
		{
			return Dragons::Command(a_args);
		}

		// changes [<form id>]: NPCs turned into something else, by a script here or in a friend's game, and that one (Changes::Describe).
		std::string ChangesCommand(std::string_view a_args)
		{
			std::uint32_t npc = 0;
			(void)std::from_chars(a_args.data(), a_args.data() + a_args.size(), npc, 16);
			return Changes::Describe(npc);
		}

		// damage [reset | on <form id> | ours]: every loss of health dealt here, who to whom and how, and what is counted of it
		// (Damage::Command).
		std::string DamageCommand(std::string_view a_args)
		{
			return Damage::Command(a_args);
		}

		// followers: whose each follower is in the session, and what this game does about it (Followers::Command).
		std::string FollowersCommand(std::string_view a_args)
		{
			return Followers::Command(a_args);
		}

		// horses: which are our player's and by which mark, and whose each is in the session (Horses::Command).
		std::string HorsesCommand(std::string_view a_args)
		{
			return Horses::Command(a_args);
		}

		// allies: the NPCs that follow our player and friends', spared by friendly fire (Allies::Command).
		std::string AlliesCommand(std::string_view a_args)
		{
			return Allies::Command(a_args);
		}

		// beasts: who hovers as a vampire lord does, and the NPCs changed as in a friend's game (Beasts::Describe).
		std::string BeastsCommand(std::string_view)
		{
			return Beasts::Describe();
		}

		// scenes: the scenes a quest waits for that play here, and who leads each (Scenes::Describe).
		std::string ScenesCommand(std::string_view)
		{
			return Scenes::Describe();
		}

		// guards [form id]: what scripts did of NPCs' protection, or what one NPC has here (Guards::Command).
		std::string GuardsCommand(std::string_view a_args)
		{
			return Guards::Command(a_args);
		}

		// apocrypha: where a Black Book's way home leads our player, and how Miraak's fight stands here (Apocrypha::Command).
		std::string ApocryphaCommand(std::string_view a_args)
		{
			return Apocrypha::Command(a_args);
		}

		// playerhits [last | find | skill <spell hex>]: what NPCs did to players by the one pipe (PlayerHits::Command).
		std::string PlayerHitsCommand(std::string_view a_args)
		{
			return PlayerHits::Command(a_args);
		}

		// rolls [list | ref <id>]: levelled NPCs rolled for the session and put back after it; those of our cell; what one is here (SharedRolls::Command).
		std::string RollsCommand(std::string_view a_args)
		{
			return SharedRolls::Command(a_args);
		}

		// xp [mark <skill> | gained [xp]]: catch-up XP and shared combat skill XP (SkillXp::Command).
		std::string XpCommand(std::string_view a_args)
		{
			return SkillXp::Command(a_args);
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

		std::string Collected(std::string_view)
		{
			return EngineDelete::Describe();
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
			// Not while a disable is queued (Retire::DisableQueued): a coc or a far move would unload its cell before it ran.
			if (RemotePlayers::DisableQueued()) {
				return std::string{ DevCommands::LATER };
			}
			logs::info("Console: running a command from the developer channel: {}", Redact::OneLine(a_args));
			const std::string error = Console::Run(a_args, true);
			return error.empty() ? "ran" : "error: " + error;
		}

		// godmode [on|off]: whether our player is in god mode, or into it or out of it whatever it was before. The console's tgm only
		// toggles (+36E2F0): a test that says it twice, or loads in between, no longer knows which it is. The flag is the byte that
		// command reads and writes (+74A4D0, +74A4C0); what sets it here is the command itself, and the flag is read again after it.
		std::string GodMode(std::string_view a_args)
		{
			if (!a_args.empty() && a_args != "on" && a_args != "off") {
				return "error: usage: godmode [on|off]";
			}
			const bool was = RE::PlayerCharacter::IsGodMode();
			if (!a_args.empty() && was != (a_args == "on")) {
				if (const auto ran = ConsoleCommand("tgm"); ran != "ran") {
					return ran;
				}
				if (RE::PlayerCharacter::IsGodMode() == was) {
					return "error: the game's own toggle changed nothing";
				}
			}
			return std::format("godmode={} was={}", RE::PlayerCharacter::IsGodMode() ? 1 : 0, was ? 1 : 0);
		}

		// cansave: whether the engine saves now, and why not (SaveCheck): its console save refused only shows a message and
		// still ran.
		std::string CanSave(std::string_view a_args)
		{
			return a_args.empty() ? SaveCheck::Command() : "error: usage: cansave";
		}

		// savenow <auto | quick | menu | script | on | off>: asks the game for a save of its own making. auto and quick go by the queue the game
		// asks itself (+625850, ID 35769; SE +5897A0, 34859): an autosave (0xF0000040, as after a door) or a quicksave (0xF0000200, as
		// F5), taken on its main update (+625B90), which may still refuse. menu is what the pause menu's New Save does (+991430: type 2,
		// no name). script calls the scripts' own Game.RequestSave through the script machine, as the opening's quest does: the queue's
		// 0xF0000080, which 1.5.97 writes from a call of its own (SaveCall.h). on lets the game make its own autosaves as our player travels (bDisableAutoSave off, bSaveOnTravel on: a test's ini has them
		// the other way), and marks our player for one at the end of the next trip, as a door does by itself (+284040). A fast travel is not
		// marked so: off the map (`travel map`) it saves before it leaves (+744600), the script's (`travel go`) never saves by itself. auto lets one
		// through too; off puts all of it back. It writes over the oldest of the player's own auto or quick saves: a test's own Saves folder
		// only (the lanes see to that).
		std::string SaveNow(std::string_view a_args)
		{
			const auto manager = RE::BGSSaveLoadManager::GetSingleton();
			const auto ini = RE::INISettingCollection::GetSingleton();
			const auto prefs = RE::INIPrefSettingCollection::GetSingleton();
			const auto disable = ini ? ini->GetSetting("bDisableAutoSave:SaveGame") : nullptr;
			const auto travel = prefs ? prefs->GetSetting("bSaveOnTravel") : nullptr;  // registered with no section in its name (+20BC7B8, INIPrefSettingCollection), though the file has it under [MAIN]
			if (!manager || !disable || !travel) {
				return std::format("error: not there: {}{}{}", manager ? "" : "the save manager ", disable ? "" : "bDisableAutoSave ", travel ? "" : "bSaveOnTravel");
			}
			static std::optional<std::pair<bool, bool>> were;  // the two as they were before the first auto or on
			const auto mark = [] {  // the setting's value into our player's mark, which the end of a trip looks at (+743090) and clears
				using MarkFn = void (*)(RE::PlayerCharacter*);
				reinterpret_cast<MarkFn>(REL::RelocationID(39467, 40544).address())(RE::PlayerCharacter::GetSingleton());  // +7513A0; SE +6A9E90
			};
			if (a_args == "off") {
				if (were) {
					if (LocalPlayer::InWorld()) {
						travel->data.b = false;  // first, or a setting that was on would mark our player instead
						mark();
					}
					disable->data.b = were->first;
					travel->data.b = were->second;
					were.reset();
				}
				return std::format("autosaves as they were: disabled={} travel={}", disable->data.b ? 1 : 0, travel->data.b ? 1 : 0);
			}
			if (a_args != "auto" && a_args != "quick" && a_args != "menu" && a_args != "script" && a_args != "on") {
				return "error: usage: savenow <auto | quick | menu | script | on | off>";
			}
			if (!LocalPlayer::InWorld()) {
				return "error: not in the world";
			}
			if (a_args == "auto" || a_args == "on") {
				if (!were) {
					were.emplace(disable->data.b, travel->data.b);
				}
				disable->data.b = false;
				if (a_args == "on") {
					travel->data.b = true;
					mark();
					return "autosaves on";
				}
			}
			logs::info("Dev: a save of the game's own making asked for ({})", a_args);
			if (a_args == "menu") {
				using SaveFn = bool (*)(RE::BGSSaveLoadManager*, std::int32_t, std::uint32_t, const char*);
				return reinterpret_cast<SaveFn>(REL::RelocationID(34818, 35727).address())(manager, 2, 0, nullptr) ? "saved" : "error: the game refused the save";  // +6227F0; SE +586DE0
			}
			if (a_args == "script") {
				const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
				RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> none;
				return vm && vm->DispatchStaticCall("Game", "RequestSave", RE::MakeFunctionArguments(), none) ? "asked" : "error: the script machine did not take the call";
			}
			using QueueFn = void (*)(RE::BGSSaveLoadManager*, std::uint32_t, void*, void*);
			reinterpret_cast<QueueFn>(REL::RelocationID(34859, 35769).address())(manager, a_args == "auto" ? 0xF0000040 : 0xF0000200, nullptr, nullptr);  // +625850; SE +5897A0
			return "asked";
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

		// quests [pick [n] | sides [on | off | setting] | runpick <radiant|shared> [n] [plain|loc|event] | run <id> | start <id> [here | at <location>]] | quest <editor id or hex>: shared quests (QuestSync)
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

		// gifts [list]: what quests' objects gave our player, and what waits (QuestGifts)
		std::string GiftsCommand(std::string_view a_args)
		{
			return QuestGifts::Command(a_args);
		}

		// keeps [strip <container>]: what a friend's stages would have taken from our player, and did not (Keeps)
		std::string KeepsCommand(std::string_view a_args)
		{
			return Keeps::Command(a_args);
		}

		// clock [status] | clock pick <clear|cloudy|rain|snow> [n] | clock weather <hex> | clock release: the session's time and weather (WorldClock)
		std::string ClockCommand(std::string_view a_args)
		{
			return WorldClock::Command(a_args);
		}

		// crime [hex id of an NPC]: our player's bounties and crimes, the NPCs that concern them, the news (Crime)
		std::string CrimeCommand(std::string_view a_args)
		{
			return Crime::Command(a_args);
		}

		// loot [near [radius] | inv <hex> | take|put <holder> <item> <n> | find <kind>]: shared containers and loot (LootSync)
		std::string LootCommand(std::string_view a_args)
		{
			return LootSync::Command(a_args);
		}

		// house: whose houses are whose, and what of our player's is remembered in the chests of others' (HouseChests)
		std::string HouseCommand(std::string_view)
		{
			return HouseChests::Describe();
		}

		// drops [list | drop <item> <n> | take <drop id> | count <item> | ref <ref> | made [<item>] | menu [open | close | <item>]]: items given by dropping them (DropSync)
		std::string DropsCommand(std::string_view a_args)
		{
			return DropSync::Command(a_args);
		}

		// table: what the open menu of a grindstone, a workbench or an arcane enchanter shows (CraftTables)
		std::string TableCommand(std::string_view)
		{
			return CraftTables::Describe();
		}

		// trade [open <player id> | hold <seconds> | close]: giving a friend something by hand (Trade)
		std::string TradeCommand(std::string_view a_args)
		{
			return Trade::Command(a_args);
		}

		// pickups [near [radius] | pick <item|book|key|flora> [radius] | ref <ref> | take <ref>]: what players take from the world (Pickups)
		std::string PickupsCommand(std::string_view a_args)
		{
			return Pickups::Command(a_args);
		}

		// record | record ref <ref>: what this world remembers of its doors and traps (WorldRecord)
		std::string RecordCommand(std::string_view a_args)
		{
			return WorldRecord::Command(a_args);
		}

		// puzzle | puzzle write <on | off> | puzzle ref <ref> | puzzle type <script>: how puzzles stand (PuzzleStates)
		std::string PuzzleCommand(std::string_view a_args)
		{
			return PuzzleStates::Command(a_args);
		}

		// traps [near [radius] | pick <kind> [armed|spent] [radius] | ref <ref> | use <ref>]: world traps (Traps)
		std::string TrapsCommand(std::string_view a_args)
		{
			return Traps::Command(a_args);
		}

		// altars [<ref> | of <ref>]: what lies on the altars that take armor or weapons (Altars)
		std::string AltarsCommand(std::string_view a_args)
		{
			return Altars::Command(a_args);
		}

		// crossings [status | cross]: the quests that take their player where no road leads, and the menu's row (Crossings)
		std::string CrossingsCommand(std::string_view a_args)
		{
			return Crossings::Command(a_args);
		}

		// held [<ref> | all]: things that hold an item for whoever uses them; all: each one the rule takes in, in the log (Held)
		std::string HeldCommand(std::string_view a_args)
		{
			return Held::Command(a_args);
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

		// encounters: the game's random encounters, their switch and those that run now (Encounters)
		std::string EncountersCommand(std::string_view a_args)
		{
			return Encounters::Command(a_args);
		}

		// ---- describe: one actor as the loaded game has it (the rig's mirror check, tools/rig/steps/mirror.sh) ----------
		//
		// Everything here is read from the engine's own state of the actor, never from this plugin's books of it, so two
		// games' answers about one person (a player and its stand-in in the other game, an NPC and its copy) can be set
		// side by side: what one game shows and the other does not is a bug the plugin's own reports cannot see.

		// A form as the same text in every game (DevLine::FormToken).
		std::string Token(const RE::TESForm* a_form)
		{
			if (!a_form) {
				return "none";
			}
			const auto id = a_form->GetFormID();
			const auto file = (id >> 24) == 0xFF ? nullptr : a_form->GetFile(0);
			return DevLine::FormToken(file ? file->GetFilename() : std::string_view{}, id, file && file->IsLight());
		}

		// A person as the describing game knows them: "player" (ours), "standin:<player id>" (a friend's), else the
		// reference's token. The rig turns the first two into the same player's name in both games.
		std::string Person(RE::Actor* a_actor)
		{
			if (!a_actor) {
				return "none";
			}
			if (a_actor->IsPlayerRef()) {
				return "player";
			}
			if (const auto id = RemotePlayers::PlayerOf(a_actor); id != 0) {
				return std::format("standin:{}", id);
			}
			return Token(a_actor);
		}

		bool Loaded(const RE::NiPointer<RE::NiSourceTexture>& a_texture)
		{
			return a_texture && a_texture->rendererTexture;
		}

		// The face and the skin as the loaded 3D draws them. The head: each geometry under the face node
		// (BSFaceGenNiNodeSkinned) whose BSLightingShaderProperty (BSGeometry's shader property, +0x128 in SE) has a
		// FaceGen material (feature 4). Its tint texture is the face's own colouring: the engine puts it there
		// (material +0xA0, BSLightingShaderMaterialFacegen::tintTexture) from the NPC's FaceGenData\FaceTint\<plugin>\
		// <id>.dds when it builds the head (SE 1.7.104 +3C34C0: the face head part's geometry, its lighting property's
		// material, feature 4, its +0xA0 set; the path made at +3BFC70), and from slot 6 of the texture set when one is
		// given (+1526B00, BSLightingShaderMaterialFacegen::OnLoadTextureSet: slot 2 to +0xB0, 3 to +0xA8, 6 to +0xA0). A
		// head with no tint texture, or no diffuse, is drawn dark: the "dark face" (missing face texture) a player sees.
		// The skin: each geometry skinned by a BSDismemberSkinInstance (body, hands, feet: the parts dismemberment
		// splits) whose lighting material is FaceGenRGBTint (feature 5: skin tinted with the NPC's skin tone), its
		// diffuse there or not, and its tint colour.
		struct Skin3D
		{
			bool        loaded = false;
			bool        face = false;
			int         faceGeom = 0;
			int         faceDiffuse = 0;
			int         faceTint = 0;
			std::string faceTintTex;
			int         skinGeom = 0;
			int         skinDiffuse = 0;
			std::string skinTint;
		};

		Skin3D ReadSkin(RE::Actor* a_actor)
		{
			Skin3D     out;
			const auto root = a_actor->Get3D(false);
			if (!root) {
				return out;
			}
			out.loaded = true;
			using Control = RE::BSVisit::BSVisitControl;
			using Feature = RE::BSShaderMaterial::Feature;
			const auto materialOf = [](RE::BSGeometry* a_geometry) -> RE::BSLightingShaderMaterialBase* {
				const auto property = a_geometry->GetGeometryRuntimeData().shaderProperty.get();
				const auto lighting = property ? ::netimmerse_cast<RE::BSLightingShaderProperty*>(property) : nullptr;
				return lighting && lighting->material ? static_cast<RE::BSLightingShaderMaterialBase*>(lighting->material) : nullptr;
			};
			static const RE::BSFixedString faceNode{ "BSFaceGenNiNodeSkinned" };
			if (const auto face = root->GetObjectByName(faceNode)) {
				out.face = true;
				RE::BSVisit::TraverseScenegraphGeometries(face, [&](RE::BSGeometry* a_geometry) -> Control {
					const auto material = materialOf(a_geometry);
					if (!material || material->GetFeature() != Feature::kFaceGen) {
						return Control::kContinue;
					}
					const auto facegen = static_cast<RE::BSLightingShaderMaterialFacegen*>(material);
					++out.faceGeom;
					out.faceDiffuse += Loaded(facegen->diffuseTexture) ? 1 : 0;
					if (Loaded(facegen->tintTexture)) {
						++out.faceTint;
						if (out.faceTintTex.empty()) {
							out.faceTintTex = facegen->tintTexture->name.c_str();
						}
					}
					return Control::kContinue;
				});
			}
			RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* a_geometry) -> Control {
				const auto skin = a_geometry->GetGeometryRuntimeData().skinInstance.get();
				if (!skin || !::netimmerse_cast<RE::BSDismemberSkinInstance*>(skin)) {
					return Control::kContinue;
				}
				const auto material = materialOf(a_geometry);
				if (!material || material->GetFeature() != Feature::kFaceGenRGBTint) {
					return Control::kContinue;
				}
				++out.skinGeom;
				out.skinDiffuse += Loaded(material->diffuseTexture) ? 1 : 0;
				if (out.skinTint.empty()) {
					const auto& c = static_cast<RE::BSLightingShaderMaterialFacegenTint*>(material)->tintColor;
					const auto  byte = [](float a_v) { return static_cast<int>(std::lround(std::clamp(std::isfinite(a_v) ? a_v : 0.0f, 0.0f, 1.0f) * 255.0f)); };
					out.skinTint = std::format("{:02X}{:02X}{:02X}", byte(c.red), byte(c.green), byte(c.blue));
				}
				return Control::kContinue;
			});
			return out;
		}

		// ---- a face's fingerprint (DevLine::FaceFingerprint) ----
		//
		// Read where the engine keeps each part of a face, the player's and an NPC's alike save for the tints, in the parts
		// the engine itself lists when it writes a face out (SE 1.7.104 +3C6BD0): race (TESNPC +0x158), sex, FaceData's
		// sliders and preset parts (TESNPC +0x258), the hair colour (HeadRelatedData's, else the race's default for the
		// sex, as the hair colour getter +3BF670 falls back), the weight (+0x1FC), the head parts that are no extra part
		// (an NPC's overlays when it has any, +3C8C00, else its own list at +0x238/+0x240), and the tints: the player's
		// are its own masks (PlayerCharacter's tint list, its overlay masks when set: +73F650), each a race mask's texture
		// with a colour and an alpha; an NPC's are its layers (TESNPC +0x260), a race mask's index with a colour and a
		// value. Both named by the race's mask index; one drawn at nothing (alpha or value 0) is left out.

		std::uint32_t Rgb(const RE::Color& a_color)
		{
			return (static_cast<std::uint32_t>(a_color.red) << 16) | (static_cast<std::uint32_t>(a_color.green) << 8) | a_color.blue;
		}

		bool SamePath(std::string_view a_a, std::string_view a_b)
		{
			const auto norm = [](char c) { return c == '/' ? '\\' : static_cast<char>(std::tolower(static_cast<unsigned char>(c))); };
			return a_a.size() == a_b.size() && std::ranges::equal(a_a, a_b, {}, norm, norm);
		}

		DevLine::FaceParts FaceOf(RE::TESNPC* a_npc, RE::PlayerCharacter* a_player)
		{
			DevLine::FaceParts face;
			const bool female = a_npc->GetSex() == RE::SEX::kFemale;
			const auto race = a_npc->race;
			const auto raceData = race ? race->faceRelatedData[female ? RE::SEXES::kFemale : RE::SEXES::kMale] : nullptr;
			face.race = Token(race);
			face.sex = female ? "f" : "m";
			const auto addPart = [&](const RE::BGSHeadPart* a_part) {
				if (a_part && !a_part->flags.any(RE::BGSHeadPart::Flag::kIsExtraPart)) {
					face.headParts.push_back(Token(a_part));
				}
			};
			if (a_npc->HasOverlays()) {
				const auto overlays = a_npc->GetBaseOverlays();
				for (std::uint32_t i = 0, n = a_npc->GetNumBaseOverlays(); overlays && i < n; ++i) {
					addPart(overlays[i]);
				}
			} else {
				for (std::int8_t i = 0; a_npc->headParts && i < a_npc->numHeadParts; ++i) {
					addPart(a_npc->headParts[i]);
				}
			}
			const auto head = a_npc->headRelatedData;
			if (const auto hair = head && head->hairColor ? head->hairColor : raceData ? raceData->defaultHairColor : nullptr) {
				face.hairRgb = Rgb(hair->color);
			}
			if (a_npc->faceData) {
				face.morphs.assign(std::begin(a_npc->faceData->morphs), std::end(a_npc->faceData->morphs));
				face.presets.assign(std::begin(a_npc->faceData->parts), std::end(a_npc->faceData->parts));
			}
			face.weight = a_npc->weight;
			if (a_player) {
				// Not GetTintList(): its fixed offsets (0xB28/0xB30) are wrong on 1.7.x, where the player data shifts
				// (kAE1799ShiftBytes); the runtime data accessor accounts for the shift. Same choice as +73F650 makes:
				// the overlay masks when set, else the player's own.
				auto&      runtime = a_player->GetPlayerRuntimeData();
				const auto masks   = FaceRules::DrawnTints(&runtime.tintMasks, runtime.overlayTintMasks);
				for (std::uint32_t i = 0; masks && i < masks->size(); ++i) {
					const auto mask = (*masks)[i];
					if (!mask || !mask->texture || !std::isfinite(mask->alpha) || std::lround(mask->alpha * 100.0f) <= 0) {
						continue;
					}
					std::uint16_t index = 0xFFFF;  // a mask its race does not list (a face editor's own)
					const auto assets = raceData ? raceData->tintMasks : nullptr;
					for (std::uint32_t k = 0; assets && k < assets->size(); ++k) {
						const auto asset = (*assets)[k];
						if (asset && SamePath(asset->texture.file.textureName.c_str(), mask->texture->textureName.c_str())) {
							index = asset->texture.index;
							break;
						}
					}
					face.tints.emplace_back(index, Rgb(mask->color));
				}
			} else if (a_npc->tintLayers) {
				for (const auto layer : *a_npc->tintLayers) {
					if (layer && layer->interpolationValue > 0) {
						face.tints.emplace_back(layer->tintIndex, Rgb(layer->tintColor));
					}
				}
			}
			return face;
		}

		// The face's fields: face= (the hash of all of it) and its parts, so a difference shows which.
		void AddFace(std::vector<std::pair<std::string, std::string>>& a_fields, const DevLine::FaceParts& a_face)
		{
			const auto print = DevLine::FaceFingerprint(a_face);
			a_fields.emplace_back("face", print.face);
			a_fields.emplace_back("headParts", print.headParts);
			a_fields.emplace_back("hairColor", print.hairColor);
			a_fields.emplace_back("tintColors", print.tintColors);
			a_fields.emplace_back("morphs", print.morphs);
			a_fields.emplace_back("weight", print.weight);
		}

		// ---- faces menu: our player's war paint chosen in the race menu itself ----
		//
		// The menu open (console showracemenu), what its war paint sliders do is asked of it as its own movie asks: the
		// callbacks ChangeMask and ChangeMaskColor (registered in +968C50; +96A320 and +96A390 take the value and the slider's
		// place), which change our player's layer and draw the face again (+96BE70). done: the name entered at its end
		// (ChangeName, +969430), the one our player has.
		std::string FaceMenu(const std::vector<std::string_view>& a_words)
		{
			const auto ui = RE::UI::GetSingleton();
			const auto menu = ui ? ui->GetMenu<RE::RaceSexMenu>() : nullptr;
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto base = player ? player->GetActorBase() : nullptr;
			if (!menu || !menu->uiMovie || !menu->fxDelegate || !base) {
				return "open=0";
			}
			const auto call = [&](const char* a_name, std::initializer_list<RE::GFxValue> a_values) {
				std::vector<RE::GFxValue> args{ RE::GFxValue{ 0.0 } };  // the answer's number first; the callback gets the rest
				args.insert(args.end(), a_values);
				menu->fxDelegate->Callback(menu->uiMovie.get(), a_name, args.data(), static_cast<std::uint32_t>(args.size()));
			};
			if (a_words.size() == 2 && a_words[1] == "done") {
				const std::string name = base->GetFullName();
				call("ChangeName", { RE::GFxValue{ name.c_str() } });
				return "open=1 done=asked";
			}
			auto&      data = menu->GetRuntimeData();
			const auto sex = std::to_underlying(data.sex.get());
			if (sex > 1 || data.raceIndex >= data.sliderData[sex].size()) {
				return "error: the race menu has no sliders yet";
			}
			auto&                        sliders = data.sliderData[sex][data.raceIndex].sliders;
			std::optional<std::uint32_t> paint, color;
			for (std::uint32_t i = 0; i < sliders.size(); ++i) {
				if (sliders[i].type == RE::RaceMenuSlider::kTypeMask && sliders[i].index == std::to_underlying(RE::TintMask::Type::kWarPaint) && !paint) {
					paint = i;
				}
			}
			for (std::uint32_t i = 0; paint && i < sliders.size(); ++i) {
				if (sliders[i].type == RE::RaceMenuSlider::kTypeMaskColor && sliders[i].unk12C == *paint && !color) {
					color = i;
				}
			}
			if (!paint || !color) {
				return std::format("error: no war paint among the race menu's {} sliders", sliders.size());
			}
			int paintAt = 0, colorAt = 0;
			if (a_words.size() == 3) {
				const auto number = [](std::string_view a_text, int& a_out) {
					return std::from_chars(a_text.data(), a_text.data() + a_text.size(), a_out).ec == std::errc{} && a_out >= 0;
				};
				if (!number(a_words[1], paintAt) || !number(a_words[2], colorAt)) {
					return "error: usage: faces menu [<paint> <colour> | done]";
				}
				call("ChangeMask", { RE::GFxValue{ static_cast<double>(paintAt) }, RE::GFxValue{ static_cast<double>(*paint) } });
				call("ChangeMaskColor", { RE::GFxValue{ static_cast<double>(colorAt) }, RE::GFxValue{ static_cast<double>(*color) } });
			}
			std::string worn;
			const auto& runtime = player->GetPlayerRuntimeData();
			for (const auto mask : runtime.overlayTintMasks ? *runtime.overlayTintMasks : runtime.tintMasks) {
				if (mask && mask->type == RE::TintMask::Type::kWarPaint && mask->alpha > 0.0f) {
					worn += std::format("{}{:06X}@{:.2f}", worn.empty() ? "" : ",", Rgb(mask->color), mask->alpha);
				}
			}
			return std::format("open=1 paintSlider={} colourSlider={} paints={} colours={} worn={}", *paint, *color, sliders[*paint].max, sliders[*color].max, worn.empty() ? "none" : worn);
		}

		// ---- faces distinct [1 | 2 | 3 | 4 | undo]: the rig's two characters given faces of their own (tools/rig/steps/mirror.sh) ----
		//
		// A run starts both games from the main menu with coc: both players are the game's default new character, one face,
		// and a stand-in that shows "its friend's face" proves nothing. In memory only (never saved: the host never saves,
		// the VM's save steps back its save slots up and restore them), and put back at the run's end. Each set (1 or 2)
		// changes, on our player's base and tint list, what the engine builds a head from:
		//   - the hair head part: another hair the game offers this race and sex (a playable, non-extra BGSHeadPart of the
		//     hair type whose valid races list it), swapped in with TESNPC::ChangeHeadPart (+3C5BD0: it builds the base's
		//     head part list at +0x238 again with the new part in place of the one of the same type, +0x6C);
		//   - the hair colour: another of the race's (TESRace face data +0xB0), set as `faces nudge` sets it;
		//   - a tint: one of the race's tint masks other than the skin tone, given a colour and an alpha on the player's own
		//     tint list (the masks character creation makes, which the engine lists as the face, +3C6BD0);
		//   - two face sliders, on a FaceData of its own (a copy of the one it had, else unset as a copy of a default face
		//     gets: Face::Apply);
		//   - the weight (+0x1FC).
		// Then the 3D is built again the way the engine resets an actor (Actor::DoReset3D, +739A40, the weight too) with the
		// hair colour laid on, so the head shows it; the face goes to the friend by the normal path (it holds still: sent),
		// which the mirror check then verifies on the stand-in. undo puts each part back.
		struct DistinctWas
		{
			RE::BGSHeadPart*          oldHair = nullptr;
			RE::BGSHeadPart*          newHair = nullptr;
			RE::BGSColorForm*         hairColor = nullptr;
			bool                      madeHead = false;
			RE::TESNPC::FaceData*     oldFace = nullptr;
			RE::TESNPC::FaceData*     newFace = nullptr;
			float                     weight = 0.0f;
			RE::TESTexture*           maskTexture = nullptr;
			std::uint32_t             maskRgb = 0;
			std::uint32_t             maskAt = 0;      // its place on the tint list: its race asset's own (FaceRules::PlaceTint)
			std::uint32_t             masksWere = 0;   // the list's length before (none replaced: those from it on are ours)
			bool                      maskReplaced = false;
			RE::TESTexture*           oldTexture = nullptr;  // the mask it replaced, as it was
			decltype(RE::TintMask::type) oldType{};
			RE::Color                 oldColor{};
			float                     oldAlpha = 0.0f;
			RE::TintMask*             skin = nullptr;  // the skin tone changed (a load frees it: put back only where it still is)
			RE::Color                 skinColor{};
			float                     skinAlpha = 0.0f;
			int                       set = 0;
		};
		std::optional<DistinctWas> distinct;

		std::string Distinct(std::string_view a_args)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto base = player ? player->GetActorBase() : nullptr;
			const auto race = base ? base->race : nullptr;
			if (!base || !race) {
				return "error: our player has no face to change (no base or race)";
			}
			const bool female = base->GetSex() == RE::SEX::kFemale;
			const auto data = race->faceRelatedData[female ? RE::SEXES::kFemale : RE::SEXES::kMale];
			auto&      masks = player->GetPlayerRuntimeData().tintMasks;
			const auto done = [&](std::string_view a_what) {
				player->UpdateHairColor();
				player->DoReset3D(true);
				const auto print = DevLine::FaceFingerprint(FaceOf(base, player));
				logs::info("Face: our face {} for the rig (dev faces distinct)", a_what);
				return std::format("{} set={} face={} headParts={} hairColor={} tintColors={} morphs={} weight={}", a_what, distinct ? distinct->set : 0, print.face,
					print.headParts, print.hairColor, print.tintColors, print.morphs, print.weight);
			};
			if (a_args == "undo") {
				if (!distinct) {
					return "error: nothing made distinct";
				}
				const auto was = *distinct;
				// ours at its place, or the one a load of a save made since read back there (the VM's save steps; the loader
				// puts each where its race asset is, as it was written): the mask it replaced given its own again, or the masks
				// added for it taken off the list and freed (the game's heap, as the engine's own are, 0x18 bytes: +73EAD0)
				if (const auto at = was.maskAt; was.maskTexture && at < masks.size() && masks[at] && masks[at]->texture == was.maskTexture &&
												Rgb(masks[at]->color) == was.maskRgb) {
					if (was.maskReplaced) {
						masks[at]->texture = was.oldTexture;
						masks[at]->type = was.oldType;
						masks[at]->color = was.oldColor;
						masks[at]->alpha = was.oldAlpha;
					} else {
						for (std::uint32_t i = at + 1; i-- > was.masksWere;) {
							const auto mask = masks[i];
							masks.erase(masks.begin() + i);
							RE::free(mask);
						}
					}
				}
				if (was.skin && std::ranges::find(masks, was.skin) != masks.end()) {
					was.skin->color = was.skinColor;
					was.skin->alpha = was.skinAlpha;
				}
				if (was.newFace && base->faceData == was.newFace) {
					base->faceData = was.oldFace;
					RE::free(was.newFace);
				}
				base->weight = was.weight;
				if (was.madeHead) {
					base->headRelatedData = nullptr;  // as it was: the race's defaults again (its 16 bytes never freed)
				} else if (base->headRelatedData) {
					base->headRelatedData->hairColor = was.hairColor;
				}
				if (was.oldHair && was.newHair) {
					base->ChangeHeadPart(was.oldHair);
				}
				distinct.reset();
				return done("put back");
			}
			const int set = a_args.empty() ? 1 : a_args == "1" ? 1 : a_args == "2" ? 2 : a_args == "3" ? 3 : a_args == "4" ? 4 : 0;
			if (set == 0) {
				return "error: usage: faces distinct [1 | 2 | 3 | 4 | undo]";
			}
			if (distinct) {
				return "error: already distinct (faces distinct undo first)";
			}
			DistinctWas was{ .set = set };
			// the hair: the set-th other hair this race and sex may wear, by form id
			RE::BGSHeadPart* hair = nullptr;
			for (std::int8_t i = 0; base->headParts && i < base->numHeadParts; ++i) {
				if (const auto part = base->headParts[i]; part && part->type == RE::BGSHeadPart::HeadPartType::kHair) {
					hair = part;
				}
			}
			std::vector<RE::BGSHeadPart*> hairs;
			if (const auto handler = RE::TESDataHandler::GetSingleton()) {
				for (const auto part : handler->GetFormArray<RE::BGSHeadPart>()) {
					if (part && part != hair && part->type == RE::BGSHeadPart::HeadPartType::kHair && part->flags.all(RE::BGSHeadPart::Flag::kPlayable) &&
						!part->flags.any(RE::BGSHeadPart::Flag::kIsExtraPart) && part->flags.any(female ? RE::BGSHeadPart::Flag::kFemale : RE::BGSHeadPart::Flag::kMale) &&
						part->validRaces && part->validRaces->HasForm(race)) {
						hairs.push_back(part);
					}
				}
			}
			std::ranges::sort(hairs, {}, [](const RE::BGSHeadPart* a_part) { return a_part->GetFormID(); });
			if (hair && hairs.size() >= static_cast<std::size_t>(set)) {
				was.oldHair = hair;
				was.newHair = hairs[set - 1];
				base->ChangeHeadPart(was.newHair);
			}
			// the hair colour: the set-th of the race's that is not the one worn
			const auto own = base->headRelatedData ? base->headRelatedData->hairColor : nullptr;
			const auto worn = own ? own : data ? data->defaultHairColor : nullptr;
			std::vector<RE::BGSColorForm*> colors;
			for (std::uint32_t i = 0; data && data->availableHairColors && i < data->availableHairColors->size(); ++i) {
				const auto color = (*data->availableHairColors)[i];
				if (color && color != worn && (!worn || Rgb(color->color) != Rgb(worn->color))) {
					colors.push_back(color);
				}
			}
			was.hairColor = own;
			was.madeHead = base->headRelatedData == nullptr;
			if (colors.size() >= static_cast<std::size_t>(set)) {
				base->SetHairColor(colors[set - 1]);
			}
			// a tint: the set-th of the race's masks that is not the skin tone, drawn plainly, at its race asset's own place
			// on the list (FaceRules::PlaceTint: the save writer +73E7B0 and the loader +73EAD0 keep the list by place)
			std::vector<std::uint32_t> assets;  // places in the race's list
			for (std::uint32_t i = 0; data && data->tintMasks && i < data->tintMasks->size(); ++i) {
				const auto asset = (*data->tintMasks)[i];
				if (asset && asset->texture.skinTone != RE::TESRace::FaceRelatedData::TintAsset::TintLayer::SkinTone::kSkinTone) {
					assets.push_back(i);
				}
			}
			const auto typeOf = [](const RE::TESRace::FaceRelatedData::TintAsset* a_asset) {
				return static_cast<RE::TintMask::Type>(std::to_underlying(a_asset->texture.skinTone.get()));
			};
			if (assets.size() >= static_cast<std::size_t>(set)) {
				const auto at = assets[set - 1];
				const auto asset = (*data->tintMasks)[at];
				const auto size = static_cast<std::uint32_t>(masks.size());
				const auto place = FaceRules::PlaceTint(size, at, at < size && masks[at] != nullptr);
				constexpr std::array COLORS{ RE::Color{ 150, 30, 30, 255 }, RE::Color{ 30, 60, 150, 255 }, RE::Color{ 30, 130, 40, 255 }, RE::Color{ 180, 150, 20, 255 } };
				const auto color = COLORS[set - 1];
				if (place.put && place.replace) {
					const auto mask = masks[at];
					was.maskReplaced = true;
					was.oldTexture = mask->texture;
					was.oldType = mask->type;
					was.oldColor = mask->color;
					was.oldAlpha = mask->alpha;
					mask->texture = &asset->texture.file;
					mask->type = typeOf(asset);
					mask->color = color;
					mask->alpha = 0.8f;
				} else if (place.put) {
					// each place before it: a mask of that place's asset that draws nothing (alpha 0), then ours
					bool made = true;
					for (std::uint32_t i = size; made && i <= at; ++i) {
						const auto mask = RE::calloc<RE::TintMask>(1);
						const auto own = (*data->tintMasks)[i];
						if (!mask || !own) {
							RE::free(mask);
							made = false;
							break;
						}
						mask->texture = &own->texture.file;
						mask->type = typeOf(own);
						mask->color = i == at ? color : RE::Color{ 0, 0, 0, 255 };
						mask->alpha = i == at ? 0.8f : 0.0f;
						masks.push_back(mask);
					}
					if (!made) {
						for (std::uint32_t i = masks.size(); i-- > size;) {
							const auto mask = masks[i];
							masks.erase(masks.begin() + i);
							RE::free(mask);
						}
					}
				}
				if (at < masks.size() && masks[at] && masks[at]->texture == &asset->texture.file) {
					was.maskTexture = masks[at]->texture;
					was.maskRgb = Rgb(masks[at]->color);
					was.maskAt = at;
					was.masksWere = size;
				}
			}
			// the fourth also has a skin tone of its own; the others share the player's
			if (set == 4) {
				for (const auto mask : masks) {
					if (mask && mask->type == RE::TintMask::Type::kSkinTone) {
						was.skin = mask;
						was.skinColor = mask->color;
						was.skinAlpha = mask->alpha;
						mask->color = RE::Color{ 110, 80, 60, 255 };
						mask->alpha = 1.0f;
						break;
					}
				}
			}
			// two sliders on a FaceData of its own
			if (const auto face = RE::calloc<RE::TESNPC::FaceData>(1)) {
				if (base->faceData) {
					*face = *base->faceData;
				} else {
					std::ranges::fill(face->morphs, std::bit_cast<float>(Protocol::FACE_UNSET));
					std::ranges::fill(face->parts, static_cast<std::int32_t>(Protocol::FACE_UNSET));
				}
				face->morphs[0] = set == 1 ? 0.6f : -0.6f;
				face->morphs[5] = set == 1 ? -0.4f : 0.4f;
				was.oldFace = base->faceData;
				was.newFace = face;
				base->faceData = face;
			}
			// the weight, far from the one it had
			was.weight = base->weight;
			base->weight = set == 1 ? (base->weight < 50.0f ? 90.0f : 10.0f) : (base->weight < 50.0f ? 70.0f : 30.0f);
			distinct = was;
			return done("distinct");
		}

		// How an actor moves, as its engine has it (describe's words after where it is; the fast lane's `expect engine` reads
		// them, so a check judges the engine's state of a copy, not the plugin's books of it). Every value read where the
		// engine keeps it, through CommonLibSSE-NG's layout, which is the same in both game lines for what is read here:
		//
		//   heading         its angle z, in degrees
		//   charState       the character controller's state (bhkCharacterController's hkpCharacterContext at +0x1E0, its
		//                   current state +0x20, so +0x200, which +B97880 returns; SE the same layout): 0 on the ground,
		//                   1 jumping, 2 in the air, 3 climbing, 4 flying, 5 swimming; none without a controller
		//   wantState       the controller's +0x21C, the state the actor's update asks of it next: Actor::Update (+67A7E0;
		//                   SE +5D6FB0) sets 5 as a swim starts or goes on, 0 or 2 as it ends, 2 for one off a ledge
		//   ccSupport       its flags +0x218 bit 0x100 (standing on something: Actor::Update ends a swim on it)
		//   ccJumping       bit 0x2000 of the same flags
		//   shouldersUnder  bit 0x800000 of the same flags, which Actor::Update sets and clears each frame from the water
		//   fallTime        the controller's +0x244 (Actor::Update reads it to tell a fall into water)
		//   airborne        charState 1 or 2 (Actor::IsInMidair, +6747F0, ID 37243; SE +5D1620, ID 36259, judges a rider by
		//                   its mount's state 2 the same way)
		//   inJumpState     the graph's bInJumpState (none when its graph has no such variable), which Actor::Dismount
		//                   (+6AC260; SE +605F70) reads and refuses on
		//   swimming        the swim bit of its own ActorState (bit 0x400 of ActorState +0x8): SetSwimming (+6AE890, ID 37946;
		//                   SE +6083F0, ID 36921) reads it and sets it, and performs the swim action only when it changed.
		//                   Actor::Update calls SetSwimming from the water each frame for an actor it updates; a stand-in
		//                   or a copy, which that update skips, has it called by Water::SwimPlaced each frame instead
		//   inWater         the water holds it (Water::HeldByWater: TESObjectREFR::IsInWater, +2F5930, ID 19842; SE +29B260,
		//                   ID 19414)
		//   submerged       the share of its height under water (Actor::GetSubmergedLevel, +685C30, ID 37448; SE +5E1510,
		//                   ID 36452: the water's height less its z, over its height, at most 1)
		//   waterZ, depth   the water's height where it stands (Water::HeightAt) and how far below it its z is; none where
		//                   there is no water
		//   sit             ActorState's sitSleepState (bits 14-17 of ActorState +0x8, as +45F920 reads them; SE the same
		//                   bits): 0 normal, 1 wanting to sit, 2 waiting to sit, 3 sitting (and riding), 4 wanting to stand,
		//                   5-8 the same for a bed
		//   mount           what it rides (Actor::GetMount, +6D32C0, ID 38702; SE +62EBC0, ID 37757: the other side of its
		//                   ExtraInteraction), "none"; mounted: 1 when it rides one
		//   rider           who rides it (Actor::GetMountedBy, +6D33D0, ID 38703; SE +62ECD0, ID 37758), as Person names one
		//   driver          who moved it last frame: "engine" (the movement step, ModifyMovementData: ActorEngine::DrivenOf),
		//                   "placed" (a placement of ours: SetPosition by NpcSync, RemotePlayers, Riding, Bodies or
		//                   ActorEngine's snap), "none" (neither; also the player, whose step is not hooked: DevLine::DriverOf)
		//   placedThisFrame 1 when we placed it last frame; stepBy: "ours" when the step carried our path (ActorEngine::Move),
		//                   "ai" when the engine's own; stepAge, placedAge: ticks since each, none when never
		//   pathOff, pathUp how far across the ground it was from where its path had it, and how far under that (up: positive),
		//                   as the last step that carried our path found it (ActorEngine::Move, before any snap): one that
		//                   keeps up has a few units, one held by a thing or too slow has more each frame until it is put
		//                   back at 128 (EngineDrive::Tuning). none when no such step in the last ticks
		//   swimTaken       a stand-in's swim starts and stops asked of the engine (Water::SwimPlaced), swimRefused those the
		//                   engine did not perform: SetSwimming's answer is its action's (TESActionData::Process, +6DFBC0, ID
		//                   38949), false with no graph to tell. The bit is changed all the same, and an action is only asked
		//                   on a change, so SwimPlaced asks one refused again itself (WaterRules::SwimTold). none for an actor
		//                   that is no stand-in
		//   zSteps          a stand-in's height through its last update: as that found it / as our part left it (placed, or left
		//                   to the engine's step) / after the engine's own update (ActorEngine::NoteHeight), "none" for any other;
		//                   ccZ, ccVelZ: where its controller's body has it (GetPositionImpl, less its centre's offset) and how fast
		//                   that goes up, units. So a frame that takes it off its height says which part did
		//   bodyRise        how far its body rises from pelvis to head as drawn, in degrees (Water::BodyRise): about 85 upright,
		//                   far less swimming on; none with no 3D or no such bones, unseen while it is
		//                   out of view: the engine poses no bones of a body (no flyer's) that is culled and was not drawn in the last
		//                   frames (+6B6300 sets the update's flag, +BCC2C0 picks the bone count by it), so look at it
		void AddMotion(std::vector<std::pair<std::string, std::string>>& a_fields, RE::Actor* a_actor)
		{
			const auto add = [&](std::string a_key, std::string a_value) { a_fields.emplace_back(std::move(a_key), std::move(a_value)); };
			const auto flag = [](bool a_on) { return std::string{ a_on ? "1" : "0" }; };
			constexpr float DEGREES = 180.0f / std::numbers::pi_v<float>;
			add("heading", std::format("{:.0f}", a_actor->GetAngleZ() * DEGREES));
			int charState = -1;
			if (const auto controller = a_actor->GetCharController()) {
				charState = static_cast<int>(std::to_underlying(controller->context.currentState));
				add("charState", std::to_string(charState));
				add("wantState", std::to_string(static_cast<int>(std::to_underlying(controller->wantState))));
				add("ccSupport", flag(controller->flags.all(RE::CHARACTER_FLAGS::kSupport)));
				add("ccJumping", flag(controller->flags.all(RE::CHARACTER_FLAGS::kJumping)));
				add("shouldersUnder", flag(controller->flags.all(RE::CHARACTER_FLAGS::kShouldersUnderWater)));
				add("fallTime", std::format("{:.2f}", std::isfinite(controller->fallTime) ? controller->fallTime : -1.0f));
			} else {
				for (const auto* key : { "charState", "wantState", "ccSupport", "ccJumping", "shouldersUnder", "fallTime" }) {
					add(key, "none");
				}
			}
			// How fast the engine has it go, units a second (ActorEngine::TakeSpeeds): its controller's speed now and the highest
			// since it was last asked, and the highest of the engine's own steps. "bad": no number.
			const auto speeds = ActorEngine::TakeSpeeds(a_actor);
			const auto speed = [](float a_speed) { return std::isfinite(a_speed) ? std::format("{:.0f}", a_speed) : std::string{ "bad" }; };
			add("ccSpeed", speeds.now ? speed(*speeds.now) : "none");
			add("ccSpeedMax", speeds.now ? speed(speeds.most) : "none");
			add("stepSpeedMax", speeds.now ? speed(speeds.step) : "none");
			// of one we place: its path's speed as its last step was given it, and its controller's after that step
			add("pathSpeed", speeds.now ? speed(speeds.path) : "none");
			add("ccSpeedAfter", speeds.now ? speed(speeds.after) : "none");
			add("airborne", flag(charState == 1 || charState == 2));
			bool inJump = false;
			add("inJumpState", a_actor->GetGraphVariableBool("bInJumpState", inJump) ? flag(inJump) : "none");
			const auto state = a_actor->AsActorState();
			add("swimming", state ? flag(state->IsSwimming()) : "none");
			// sneaking, sprinting: the engine's own answers (ActorState's bits 9 and 8: IsSneaking, IsSprinting); isInSneak: its
			// graph's iIsInSneak, which only the engine's SetSneaking sets (+6AEE40, ID 37951; SE +6089E0, ID 36926) with the bit
			add("sneaking", state ? flag(state->IsSneaking()) : "none");
			add("sprinting", state ? flag(state->IsSprinting()) : "none");
			std::int32_t inSneak = 0;
			add("isInSneak", a_actor->GetGraphVariableInt("iIsInSneak", inSneak) ? std::to_string(inSneak) : "none");
			bool graphSneaks = false;
			add("graphSneaks", a_actor->GetGraphVariableBool("IsSneaking", graphSneaks) ? flag(graphSneaks) : "none");
			bool graphSprints = false;
			add("graphSprints", a_actor->GetGraphVariableBool("IsSprinting", graphSprints) ? flag(graphSprints) : "none");
			// when it may cry out again: only the engine's cry of pain writes it (+69BC90 through +702580), 0 before the first
			static_assert(offsetof(RE::HighProcessData, voiceTimer) == 0x328);
			const auto process = a_actor->GetActorRuntimeData().currentProcess;
			add("criedAt", process && process->high ? std::format("{:.1f}", process->high->voiceTimer) : "none");
			const bool loaded = a_actor->Is3DLoaded();
			add("inWater", flag(loaded && Water::HeldByWater(a_actor)));
			const auto at = a_actor->GetPosition();
			const auto cell = a_actor->GetParentCell();
			const float submerged = cell ? a_actor->GetSubmergedLevel(at.z, cell) : std::numeric_limits<float>::quiet_NaN();
			add("submerged", std::isfinite(submerged) ? std::format("{:.2f}", submerged) : "none");
			const auto water = cell ? Water::HeightAt(at, cell) : std::nullopt;
			add("waterZ", water ? std::format("{:.0f}", *water) : "none");
			add("depth", water ? std::format("{:.0f}", *water - at.z) : "none");
			add("sit", state ? std::to_string(std::to_underlying(state->GetSitSleepState())) : "none");
			RE::NiPointer<RE::Actor> mount;
			const bool               rides = a_actor->GetMount(mount) && mount;
			add("mounted", flag(rides));
			add("mount", rides ? Token(mount.get()) : "none");
			RE::NiPointer<RE::Actor> rider;
			add("rider", a_actor->GetMountedBy(rider) && rider ? Person(rider.get()) : "none");
			// who moved it: ages in game ticks (GameThread::Ticks); the player's step is not hooked, so its step is never seen
			const auto driven = ActorEngine::DrivenOf(a_actor);
			const auto ticks = GameThread::Ticks();
			const auto age = [&](std::uint64_t a_tick) -> std::optional<std::uint64_t> {
				return a_tick == 0 || a_tick > ticks ? std::nullopt : std::optional{ ticks - a_tick };
			};
			const auto stepAge = age(driven.stepTick);
			const auto placedAge = age(driven.placedTick);
			const auto driver = DevLine::DriverOf(stepAge, placedAge);
			add("driver", std::string{ driver.driver });
			add("placedThisFrame", flag(driver.placedThisFrame));
			add("stepBy", driver.steppedThisFrame ? (driven.stepOurs ? "ours" : "ai") : "-");
			add("stepAge", DevLine::Age(stepAge));
			add("placedAge", DevLine::Age(placedAge));
			const auto pathAge = age(driven.pathTick);
			const bool onPath = pathAge && *pathAge <= 2;
			add("pathOff", onPath ? std::format("{:.1f}", driven.pathOff) : "none");
			add("pathUp", onPath ? std::format("{:.1f}", driven.pathUp) : "none");
			const auto swims = RemotePlayers::SwimAnswersOf(a_actor);
			add("swimTaken", swims ? std::to_string(swims->taken) : "none");
			add("swimRefused", swims ? std::to_string(swims->refused) : "none");
			add("swimNone", swims ? std::to_string(swims->none) : "none");
			const auto heightAge = age(driven.heightTick);
			add("zSteps", heightAge && *heightAge <= 2 ? std::format("{:.1f}/{:.1f}/{:.1f}", driven.heights[0], driven.heights[1], driven.heights[2]) : "none");
			if (const auto controller = loaded ? a_actor->GetCharController() : nullptr) {
				const float   units = RE::bhkWorld::GetWorldScaleInverse();
				RE::hkVector4 place;
				RE::hkVector4 speed;
				controller->GetPositionImpl(place, true);
				controller->GetLinearVelocityImpl(speed);
				// The third float, z: not quad.m128_f32[2], which only MSVC has (clang-cl builds this too, docs/MAC.md).
				add("ccZ", std::format("{:.1f}", _mm_cvtss_f32(_mm_movehl_ps(place.quad, place.quad)) * units));
				add("ccVelZ", std::format("{:.0f}", _mm_cvtss_f32(_mm_movehl_ps(speed.quad, speed.quad)) * units));
			} else {
				add("ccZ", "none");
				add("ccVelZ", "none");
			}
			add("bodyRise", loaded ? Water::BodyRiseText(a_actor) : "none");
		}

		// How an actor stands up to a blow, as its engine has it (describe's words after how it moves; the stagger, knock and
		// downed lanes read them):
		//
		//   life            ActorState's life state (0 alive, 1 dying, 2 dead, 3 unconscious, 6 restrained, 7 essential down,
		//                   8 bleeding out)
		//   staggered       the staggered bit of the same (bit 0x2000 of ActorState2), which the engine's stagger sets
		//                   (+69FC00; SE +5FA1B0) and its timer or the graph's stagger end clears
		//   staggerMag, staggerDir   the graph's staggerMagnitude and staggerDirection, none when it has no such variable
		//   knock           ActorState's knock state (0 none, 6 getting up)
		//   ragdoll         in the engine's ragdoll now
		//   paralysis       its Paralysis value; paralyzed: the actor's own bit for it (bit 31 of boolBits), which the
		//                   engine's paralysis knock asks for (+723620; SE +67D230)
		//   day             whether the engine goes on with it while it is not loaded (boolBits kProcessMe, bit 1: +679D50)
		//   essential       the actor's essential bit (bit 18 of boolFlags), as the engine worked it out last (+673F30; SE
		//                   +5D0E30)
		//   headUp          how far its head is above its place, in units: about 120 standing, half that on one knee, near 0
		//                   lying; none without a head
		//   scripts         how many scripts the script machine has bound to it
		std::string ScriptsOn(RE::Actor* a_actor)
		{
			const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			const auto policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			if (!policy) {
				return "none";
			}
			const auto          handle = policy->GetHandleForObject(a_actor->GetFormType(), a_actor);
			RE::BSSpinLockGuard guard{ vm->attachedScriptsLock };
			const auto          it = vm->attachedScripts.find(handle);
			int                 count = 0;
			if (it != vm->attachedScripts.end()) {
				for (const auto& script : it->second) {
					const auto object = script.get();
					const auto type = object ? object->GetTypeInfo() : nullptr;
					const std::string_view name = type ? type->GetName() : "";
					// A script that only names the actor has the game make one of its own type for it: no script of the actor's.
					count += !name.empty() && _stricmp(name.data(), "Actor") != 0 && _stricmp(name.data(), "ObjectReference") != 0 ? 1 : 0;
				}
			}
			return std::to_string(count);
		}

		void AddBlow(std::vector<std::pair<std::string, std::string>>& a_fields, RE::Actor* a_actor)
		{
			const auto add = [&](std::string a_key, std::string a_value) { a_fields.emplace_back(std::move(a_key), std::move(a_value)); };
			const auto flag = [](bool a_on) { return std::string{ a_on ? "1" : "0" }; };
			const auto graph = [&](const char* a_name) {
				float value = 0.0f;
				return a_actor->GetGraphVariableFloat(a_name, value) ? std::format("{:.2f}", value) : std::string{ "none" };
			};
			const auto state = a_actor->AsActorState();
			add("life", state ? std::to_string(std::to_underlying(state->GetLifeState())) : "none");
			add("staggered", state ? flag(state->IsStaggered()) : "none");
			add("staggerMag", graph("staggerMagnitude"));
			add("staggerDir", graph("staggerDirection"));
			add("knock", state ? std::to_string(std::to_underlying(state->GetKnockState())) : "none");
			add("killMove", flag(a_actor->IsInKillMove()));
			add("ragdoll", flag(a_actor->IsInRagdollState()));
			const auto values = a_actor->AsActorValueOwner();
			add("paralysis", std::format("{:.0f}", values ? values->GetActorValue(RE::ActorValue::kParalysis) : 0.0f));
			const auto& runtime = a_actor->GetActorRuntimeData();
			add("paralyzed", flag(runtime.boolBits.all(RE::Actor::BOOL_BITS::kParalyzed)));
			add("day", flag(runtime.boolBits.all(RE::Actor::BOOL_BITS::kProcessMe)));
			add("essential", flag(runtime.boolFlags.all(RE::Actor::BOOL_FLAGS::kEssential)));
			const auto root = a_actor->Get3D(false);
			const auto head = root ? root->GetObjectByName("NPC Head [Head]") : nullptr;
			add("headUp", head ? std::format("{:.0f}", head->world.translate.z - a_actor->GetPositionZ()) : "none");
			add("scripts", ScriptsOn(a_actor));
		}

		// The nearest loaded actor (our player, or one in high or middle-high process) whose name, in lower case, holds a_name:
		// the fast lane's `name:<text>` target (docs/FASTLANE.md). References keep no editor id at run time, so a name is how
		// a lane names an NPC it did not make.
		RE::NiPointer<RE::Actor> NamedActor(const std::string& a_name)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto lists = RE::ProcessLists::GetSingleton();
			if (!player || !lists) {
				return {};
			}
			const auto               me = player->GetPosition();
			RE::NiPointer<RE::Actor> best;
			float                    bestDistance = 0.0f;
			const auto               consider = [&](RE::NiPointer<RE::Actor> a_actor) {
				const char* name = a_actor ? a_actor->GetDisplayFullName() : nullptr;
				if (!name) {
					return;
				}
				std::string lower{ name };
				std::ranges::transform(lower, lower.begin(), [](char a_c) { return static_cast<char>(a_c >= 'A' && a_c <= 'Z' ? a_c - 'A' + 'a' : a_c); });
				if (lower.find(a_name) == std::string::npos) {
					return;
				}
				const float distance = a_actor->GetPosition().GetDistance(me);
				if (!best || distance < bestDistance) {
					best = std::move(a_actor);
					bestDistance = distance;
				}
			};
			consider(RE::NiPointer<RE::Actor>{ player });
			for (const auto* handles : { &lists->highActorHandles, &lists->middleHighActorHandles }) {
				for (const auto& handle : *handles) {
					consider(handle.get());
				}
			}
			return best;
		}

		// describe <player | standin [N] | hex form id | name:<text>>: one actor as this game has it loaded, one key=value word
		// each (DevLine::Fields; the rig splits them a line each to diff two games' answers). Forms are named the same in
		// every game (DevLine::FormToken), persons as Person says.
		std::string Describe(std::string_view a_args)
		{
			const auto target = DevLine::DescribeArgs(a_args);
			if (!target) {
				return "error: usage: describe <player | standin [player id] | hex form id | name:<text>>";
			}
			RE::NiPointer<RE::Actor> held;
			RE::Actor*               actor = nullptr;
			std::string              what;
			switch (target->kind) {
			case DevLine::DescribeTarget::Kind::kPlayer:
				actor = RE::PlayerCharacter::GetSingleton();
				what = "player";
				break;
			case DevLine::DescribeTarget::Kind::kStandIn:
				{
					const auto                       all = RemotePlayers::StandIns();
					std::vector<DevLine::StandInNow> now;
					for (const auto& [id, standIn] : all) {
						now.push_back({ .player = id, .deleted = standIn->IsDeleted() });
					}
					const auto pick = DevLine::PickStandIn(now, target->value);
					if (!pick.why.empty()) {
						return pick.why;
					}
					if (pick.index) {
						held = all[*pick.index].second;
					}
				}
				actor = held.get();
				what = std::format("standin:{}", actor ? RemotePlayers::PlayerOf(actor) : target->value);
				break;
			case DevLine::DescribeTarget::Kind::kForm:
				actor = RE::TESForm::LookupByID<RE::Actor>(target->value);
				what = "ref";
				// a base NPC (a stand-in's preset): only its face, as its base holds it
				if (const auto npc = actor ? nullptr : RE::TESForm::LookupByID<RE::TESNPC>(target->value)) {
					std::vector<std::pair<std::string, std::string>> f{ { "what", "base" }, { "found", "1" }, { "id", std::format("{:08X}", npc->GetFormID()) } };
					AddFace(f, FaceOf(npc, nullptr));
					return DevLine::Fields(f);
				}
				break;
			case DevLine::DescribeTarget::Kind::kName:
				held = NamedActor(target->name);
				actor = held.get();
				what = "name";
				break;
			}
			if (!actor) {
				return std::format("what={} found=0", what);
			}
			std::vector<std::pair<std::string, std::string>> f;
			const auto add = [&](std::string a_key, std::string a_value) { f.emplace_back(std::move(a_key), std::move(a_value)); };
			const auto flag = [](bool a_on) { return std::string{ a_on ? "1" : "0" }; };
			add("what", what);
			add("found", "1");
			add("id", std::format("{:08X}", actor->GetFormID()));
			// the reference's handle, which no other reference has while it lasts: an id made as the game ran (FF) is given out
			// again after a load, and the fast lane tells by this that its $COPY is another thing now
			add("handle", actor->IsHandleValid() ? std::format("{:08X}", actor->GetHandle().native_handle()) : std::string{ "none" });
			// race and sex: the actor's own race (a werewolf's form is its race now), its base's sex
			const auto base = actor->GetActorBase();
			add("race", Token(actor->GetRace()));
			add("sex", base ? (base->GetSex() == RE::SEX::kFemale ? "f" : "m") : "none");
			// head parts and face tints: what the engine builds the head from (the player's tints are its own masks; a vampire's
			// head parts are the second list its race laid over its own)
			add("headparts", std::to_string(!base ? 0u : base->HasOverlays() ? base->GetNumBaseOverlays() : static_cast<std::uint32_t>(std::max<int>(base->numHeadParts, 0))));
			std::size_t tints = 0;
			if (actor->IsPlayerRef()) {
				tints = static_cast<RE::PlayerCharacter*>(actor)->GetPlayerRuntimeData().tintMasks.size();
			} else if (base && base->tintLayers) {
				tints = base->tintLayers->size();
			}
			add("tints", std::to_string(tints));
			// the face's fingerprint, and for a stand-in the preset its base is a copy of (describe <preset> reads that
			// one's face: a stand-in showing it shows the preset, not its friend)
			if (base) {
				AddFace(f, FaceOf(base, actor->IsPlayerRef() ? static_cast<RE::PlayerCharacter*>(actor) : nullptr));
			}
			if (RemotePlayers::PlayerOf(actor) != 0) {
				const auto preset = Face::PresetOf(actor->GetActorBase());
				add("preset", preset ? std::format("{:08X}", preset->GetFormID()) : "none");
			}
			const auto skin = ReadSkin(actor);
			add("3d", flag(skin.loaded));
			add("face3d", flag(skin.face));
			add("faceGeom", std::to_string(skin.faceGeom));
			add("faceDiffuse", std::to_string(skin.faceDiffuse));
			add("faceTint", std::to_string(skin.faceTint));
			add("faceTintTex", skin.faceTintTex);
			add("skinGeom", std::to_string(skin.skinGeom));
			add("skinDiffuse", std::to_string(skin.skinDiffuse));
			add("skinTint", skin.skinTint);
			// worn: the armor its inventory has worn, slot by slot; biped: what its third-person biped has built (3D there)
			std::vector<std::string> worn;
			for (std::uint32_t bit = 0; bit < 32; ++bit) {
				worn.push_back(Token(actor->GetWornArmor(static_cast<RE::BGSBipedObjectForm::BipedObjectSlot>(1u << bit), true)));
			}
			add("worn", DevLine::TokenList(std::move(worn)));
			std::vector<std::string> biped;
			if (const auto& anim = actor->GetBiped(false)) {
				for (const auto& object : anim->objects) {
					if (object.item && object.partClone) {
						biped.push_back(Token(object.item));
					}
				}
			}
			add("biped", DevLine::TokenList(std::move(biped)));
			add("right", Token(actor->GetEquippedObject(false)));
			add("left", Token(actor->GetEquippedObject(true)));
			// where, and how it is
			const auto p = actor->GetPosition();
			add("pos", std::format("({:.0f},{:.0f},{:.0f})", p.x, p.y, p.z));
			// the fast lane's words for the same (docs/FASTLANE.md, named as F4Multiplayer's describe names them): its place,
			// its angle z in degrees, and where its 3D is drawn (the reference's place alone doesn't move its 3D)
			add("x", std::format("{:.1f}", p.x));
			add("y", std::format("{:.1f}", p.y));
			add("z", std::format("{:.1f}", p.z));
			add("rz", std::format("{:.1f}", actor->GetAngleZ() * 180.0f / std::numbers::pi_v<float>));
			if (const auto node = actor->Get3D()) {
				add("3dx", std::format("{:.1f}", node->world.translate.x));
				add("3dy", std::format("{:.1f}", node->world.translate.y));
				add("3dz", std::format("{:.1f}", node->world.translate.z));
			}
			add("cell", Token(actor->GetParentCell()));
			add("world", Token(actor->GetWorldspace()));
			AddMotion(f, actor);
			AddBlow(f, actor);
			const auto values = actor->AsActorValueOwner();
			const float health = values ? values->GetActorValue(RE::ActorValue::kHealth) : 0.0f;
			const float most = actor->GetActorValueMax(RE::ActorValue::kHealth);
			add("health", std::format("{:.0f}", health));
			add("healthMax", std::format("{:.0f}", most));
			add("healthShare", std::format("{:.3f}", most > 0.0f ? std::clamp(health / most, 0.0f, 1.0f) : 0.0f));
			add("magicka", std::format("{:.0f}", values ? values->GetActorValue(RE::ActorValue::kMagicka) : 0.0f));
			add("dead", flag(actor->IsDead()));
			add("combat", flag(actor->IsInCombat()));
			// What it is about: its package, and whether it follows a path. The engine's own IsPathing (+6A6980, ID 37828; SE
			// 36812) asks the actor's mover, a rider's its mount's (+6A5540), with no look whether there is one (+791C00).
			add("package", Token(actor->GetCurrentPackage()));
			add("pathing", actor->Is3DLoaded() && actor->GetActorRuntimeData().actorMover && !actor->IsOnMount() ? flag(actor->IsPathing()) : "none");
			// how ready it is to fight and whether it flees, as the engine reckons them now, and the timed effects on its mind
			const auto mind = [&](RE::ActorValue a_value) { return values ? std::format("{:.0f}", values->GetActorValue(a_value)) : std::string{ "none" }; };
			add("aggression", mind(RE::ActorValue::kAggression));
			add("confidence", mind(RE::ActorValue::kConfidence));
			const auto onMind = Minds::HeldBy(actor);
			add("minds", std::to_string(onMind.count));
			add("mindLeft", std::format("{:.0f}", onMind.left));
			// what a quest can hold it by (a dragon in its mound): the engine's own answer to whether blows pass through it, its
			// life state restrained, and whether it may fly
			add("ghost", flag(actor->IsGhost()));
			// whether blows and spells take nothing from it, by the engine's own answer (Alduin, until Dragonrend is on him)
			add("invulnerable", flag(actor->AsMagicTarget()->IsInvulnerable()));
			add("dragonrend", mind(RE::ActorValue::kDragonRend));
			if (const auto state = actor->AsActorState()) {
				add("restrained", flag(state->GetLifeState() == RE::ACTOR_LIFE_STATE::kRestrained));
				add("mayFly", flag(state->actorState2.allowFlying != 0));
			}
			const auto foe = actor->GetActorRuntimeData().currentCombatTarget.get();
			add("target", Person(foe.get()));
			// what the game's own answer to an activation goes by, beside the fight and the life state (TESNPC::Activate,
			// AE +3C05C0): the scene it is in, who commands it, its fade (HighProcessData::FADE_STATE; none: no high
			// process), and whether it talks with our player now
			const auto scene = actor->GetCurrentScene();
			add("scene", scene ? std::format("{:08X}", scene->GetFormID()) : "none");
			const auto process = actor->GetActorRuntimeData().currentProcess;
			const auto commander = process && process->middleHigh ? process->middleHigh->commandingActor.get() : nullptr;
			add("commandedBy", Person(commander.get()));
			add("fade", process && process->high ? std::to_string(std::to_underlying(process->high->fadeState.get())) : "none");
			add("talking", process && process->high ? flag(process->high->talkingToPC) : "none");
			// whether a save would keep it: made as the game ran (FF), taken out of the save's change records (the
			// temporary flag 0x4000, which SE 1.7.104 +1E6260 sets as it drops the form's change flags), deleted, disabled
			const auto formFlags = actor->GetFormFlags();
			add("created", flag((actor->GetFormID() >> 24) == 0xFF));
			add("temp", flag((formFlags & RE::TESForm::RecordFlags::kTemporary) != 0));
			add("deleted", flag(actor->IsDeleted()));
			add("disabled", flag(actor->IsDisabled()));
			// culled at the root of its 3D; the engine's own word on whether anything hits it (none: all does; saved: by its own
			// flag, which a save keeps; told: with no such flag, its base's or ours, OutOfSight.h); whether other characters walk
			// through it
			const auto root = actor->Get3D();
			add("culled", root ? flag(root->GetAppCulled()) : "none");
			add("ghostBy", !actor->IsGhost() ? "none" : actor->extraList.HasType(RE::ExtraDataType::kGhost) ? "saved" : "told");
			const auto controller = actor->GetCharController();
			add("walkThrough", controller ? flag(controller->flags.all(RE::CHARACTER_FLAGS::kNoCharacterCollisions)) : "none");
			// marked for the engine to end the form as its cell lets go of it (EngineDelete)
			add("wantsDelete", flag(actor->inGameFormFlags.all(RE::TESForm::InGameFormFlag::kWantsDelete)));
			// markers: a map marker of its own (ExtraMapMarker), and, for a friend's stand-in, our compass layer of
			// friends drawn (read on the UI thread; its age in ms)
			add("mapMarker", flag(actor->extraList.HasType(RE::ExtraDataType::kMapMarker)));
			// our player's sky, the engine's own (Sky): the weather on, the one held over the climate, the climate's, and the one a
			// change under way is leaving
			if (const auto sky = actor->IsPlayerRef() ? RE::Sky::GetSingleton() : nullptr) {
				const auto id = [](const RE::TESWeather* a_weather) { return std::format("{:08X}", a_weather ? a_weather->GetFormID() : 0); };
				add("skyWeather", id(sky->currentWeather));
				add("skyOverride", id(sky->overrideWeather));
				add("skyDefault", id(sky->defaultWeather));
				add("skyLeaving", id(sky->lastWeather));
			}
			if (RemotePlayers::PlayerOf(actor) != 0) {
				// The friend is on the compass when the game's own compass shows it (its stand-in loaded here: the
				// Compass update hook adds it, +9385B0 through the store's add +93C540) or our layer drew it, to be seen.
				const auto drawn = FriendMarkers::OursShows(RemotePlayers::PlayerOf(actor));
				const bool engine = FriendMarkers::EngineShows(RemotePlayers::PlayerOf(actor));
				add("compass", engine ? "1" : !drawn ? "none" : *drawn ? "1" : "0");
				add("compassBy", engine ? "engine" : drawn.value_or(false) ? "ours" : "-");
				add("compassAge", engine || drawn ? "0" : "none");
			}
			return DevLine::Fields(f);
		}

		// hudtext: the lines in the corner of the HUD, as its movie shows them (HUDMovieBaseInstance's MessagesBlock: those
		// drawn, then those that wait). Read on the UI's own turn, so an answer is the last read's and asks for the next:
		// `n=` counts the reads. For a lane that checks a notice the player is to see; never logged, as it may name players.
		std::mutex    hudTextLock;
		std::string   hudText;
		std::uint64_t hudTextReads = 0;

		std::string HudTextCommand(std::string_view)
		{
			if (const auto tasks = SKSE::GetTaskInterface()) {
				tasks->AddUITask([] {
					const auto   ui = RE::UI::GetSingleton();
					const auto   hud = ui ? ui->GetMenu<RE::HUDMenu>() : RE::GPtr<RE::HUDMenu>{};
					std::string  out;
					const auto   list = [&](const char* a_path, std::string_view a_state, auto a_text) {
						RE::GFxValue lines;
						if (!hud || !hud->uiMovie || !hud->uiMovie->GetVariable(&lines, a_path) || !lines.IsArray()) {
							out += std::format(" {}=unread", a_state);
							return;
						}
						for (std::uint32_t i = 0; i < lines.GetArraySize(); ++i) {
							RE::GFxValue line;
							if (lines.GetElement(i, &line)) {
								out += std::format(" {}=\"{}\"", a_state, a_text(line));
							}
						}
					};
					const auto text = [](const RE::GFxValue& a_value) { return a_value.IsString() ? std::string{ a_value.GetString() } : std::string{ "?" }; };
					list("_root.HUDMovieBaseInstance.MessagesBlock.ShownMessageArray", "shown", [&](RE::GFxValue& a_line) {
						RE::GFxValue clip;
						RE::GFxValue field;
						RE::GFxValue value;
						return a_line.GetMember("TextFieldClip", &clip) && clip.GetMember("tf1", &field) && field.GetMember("text", &value) ? text(value) : std::string{ "?" };
					});
					list("_root.HUDMovieBaseInstance.MessagesBlock.MessageArray", "waiting", [&](RE::GFxValue& a_line) { return text(a_line); });
					std::scoped_lock l{ hudTextLock };
					hudText = std::move(out);
					++hudTextReads;
				});
			}
			std::scoped_lock l{ hudTextLock };
			return std::format("n={}{}", hudTextReads, hudText);
		}

		// report [crash]: writes the bug report now, as the menu's About page does (BugReport.h), and says where (the user's folder
		// as %USERPROFILE%). For the rig: the report's file can then be read back and checked for what it must not hold.
		// `crash`: as at the start after a crash, with what the HUD says then.
		std::string BugReportCommand(std::string_view a_args)
		{
			const auto result = BugReport::Write(a_args == "crash" ? BugReport::Why::kAfterCrash : BugReport::Why::kDev);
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

		// memguard [plant twice | wrong | write | release | heap | ended | listed] [mark] [dump]: the memory guard's state and cost (game/MemoryGuard.h), or a fault
		// planted to see it found: the log is red after it, and with sMemoryGuard = page the planted write crashes the game.
		std::string MemoryGuardCommand(std::string_view a_args)
		{
			return MemoryGuard::Command(a_args);
		}

		// textures: whether the game's texture leak is fixed here, what the fix has done, and the graphics memory used, since the last `textures mark` too (game/TextureRelease.h)
		std::string TexturesCommand(std::string_view a_args)
		{
			return TextureRelease::Command(a_args);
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
			{ "log", LogCommand },
			{ "forms", Forms },
			{ "savenow", SaveNow },
			{ "where", Where },
			{ "textures", TexturesCommand },
			{ "memguard", MemoryGuardCommand },
			{ "menu", MenuCommand },
			{ "texts", TextShow::Command },
			{ "chat", ChatCommand },
			{ "boxes", BoxesCommand },
			{ "standins", StandIns },
			{ "actions", ActionsCommand },
			{ "faces", FacesCommand },
			{ "modlooks", ModLooksCommand },
			{ "swim", SwimCommand },
			{ "ground", GroundCommand },
			{ "ride", RideCommand },
			{ "sit", SitCommand },
			{ "party", PartyCommand },
			{ "markers", MarkersCommand },
			{ "mapshare", MapShareCommand },
			{ "pings", PingsCommand },
			{ "travel", TravelCommand },
			{ "newgame", NewGameCommand },
			{ "bring", BringCommand },
			{ "goto", GoToCommand },
			{ "rest", RestCommand },
			{ "godmode", GodMode },
			{ "peace", PeaceCommand },
			{ "objects", ObjectsCommand },
			{ "bodies", BodiesCommand },
			{ "shots", ShotsCommand },
			{ "pairs", PairsCommand },
			{ "effects", EffectsCommand },
			{ "minds", MindsCommand },
			{ "fights", FightsCommand },
			{ "hitwords", [](std::string_view) { return HitWord::Command(); } },
			{ "bosses", [](std::string_view a_args) { return Bosses::Command(a_args); } },
			{ "marks", [](std::string_view a_args) { return Marks::Command(a_args); } },
			{ "dragons", DragonsCommand },
			{ "changes", ChangesCommand },
			{ "damage", DamageCommand },
			{ "allies", AlliesCommand },
			{ "rules", [](std::string_view) { return HostRules::Describe(); } },
			{ "duel", Duels::Command },
			{ "beasts", BeastsCommand },
			{ "scenes", ScenesCommand },
			{ "guards", GuardsCommand },
			{ "apocrypha", ApocryphaCommand },
			{ "followers", FollowersCommand },
			{ "horses", HorsesCommand },
			{ "playerhits", PlayerHitsCommand },
			{ "xp", XpCommand },
			{ "downed", DownedCommand },
			{ "reactions", ReactionsCommand },
			{ "sneak", SneakCommand },
			{ "knocks", KnocksCommand },
			{ "rolls", RollsCommand },
			{ "strays", Strays },
			{ "collect", Collected },
			{ "npcs", Npcs },
			{ "graph", Graph },
			{ "pad", Pad },
			{ "walkto", WalkTo },
			{ "pathto", PathTo },
			{ "lookat", LookAt },
			{ "pickinfo", PickInfo },
			{ "keys", Keys },
			{ "console", ConsoleCommand },
			{ "cansave", CanSave },
			{ "newsounds", QuitSounds::Command },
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
			{ "gifts", GiftsCommand },
			{ "keeps", KeepsCommand },
			{ "clock", ClockCommand },
			{ "crime", CrimeCommand },
			{ "loot", LootCommand },
			{ "house", HouseCommand },
			{ "drops", DropsCommand },
			{ "table", TableCommand },
			{ "trade", TradeCommand },
			{ "pickups", PickupsCommand },
			{ "traps", TrapsCommand },
			{ "altars", AltarsCommand },
			{ "crossings", CrossingsCommand },
			{ "held", HeldCommand },
			{ "record", RecordCommand },
			{ "puzzle", PuzzleCommand },
			{ "talk", TalkCommand },
			{ "lines", LinesCommand },
			{ "encounters", EncountersCommand },
			{ "describe", Describe },
			{ "report", BugReportCommand },
			{ "hudtext", HudTextCommand },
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
		return "ping | help | status | steam [host | stophost | join <lobby id> | expectjoin | leave | joinurl | why] | probe [send [count] | report | log | reset] | session [host | leave | status] | forms [id <hex> | find <plugin> <hex> | place <plugin> | armor <plugin>] | where | menu [open | close | press <key> [...]] | boxes [close] | standins [move on|off] | party | markers | mapshare [ref <hex> | near [radius] [lacking] | add <hex>] | pings [press | mark <x> <y> <z> | unmark] | travel [follow | go <marker hex> | topics] | actions [equip <hand> <id>] | faces [nudge [undo] | distinct [1 | 2 | undo] | picture | rebuild [first]] | swim [find [radius]] | ground [clear] <DX,DY> [DX,DY...] | ride [find [radius] | base] | shots [find <kind> | last] | effects [last | poison <poison hex> | poison made <magic effect hex> <magnitude> <seconds>] | damage [reset | on <form id> | ours] | allies | xp [mark <skill> | gained [xp]] | downed | reactions [play <hex> <event> [<magnitude> [<direction>]]] | pairs [last | list | holds | find <kill|feed|any> | play <idle> <victim> [attacker]] | knocks [last | list | holds | state <id> | push <id> <magnitude> [from] | paralyze <id> <on|off>] | rolls [list | ref <hex>] | peace [targeting | find <base> [radius] | line <stand-in> [beyond] [width]] | objects [probe <id> | near [radius] | grab | held] | bodies [probe <id>] | npcs [list | <form id>] | strays | graph <player> [...] | pad ... | walkto ... | lookat ... | pickinfo <hex> | keys ... | console <command> | cansave | mainmenu | refs [near [radius [kind]] | refuse <on|off>] | ref <hex> | use <hex> | script <hex> | anims <hex> | enables <hex> [radius] | quests [pick [n] | sides [on | off | setting] | runpick <radiant|shared> [n] [plain|loc|event] | run <id> | start <id> [here | at <location>]] | quest <editor id or hex> | clock [pick <clear|cloudy|rain|snow> [n] | weather <hex> | release] | crime [hex id of an NPC | assault <hex id> [<attacker>]] | loot [near [radius] | inv <hex> | take <holder> <item> <n> | put <holder> <item> <n> | find <book|key|weapon|misc>] | drops [list | drop <item hex> <n> | take <drop id> | count <item hex> | ref <ref hex> | menu [open | close | <item hex>]] | trade [open <player id> | hold <seconds> | close] | pickups [near [radius] | pick <item|book|key|flora> [radius] | ref <ref hex> | take <ref hex>] | traps [near [radius] | pick <tripwire|hinge|rockfall|breakaway|bear|soulgem|oneshot|any> [armed|spent] [radius] | ref <ref hex> | use <ref hex>] | altars [<ref hex> | of <ref hex>] | chat [open | say <characters> | mute <player id> <on|off>] | talk [pick [n] | subs] | keeps [strip <container hex>] | describe <player | standin [player id] | hex form id> | hudtext | report | memguard [plant <twice | wrong | write | release | heap | ended | listed> | mark | dump] | newgame [together | ready [off] | start | begin | racemenu close] | bring";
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
