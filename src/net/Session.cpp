#include "net/Session.h"
#include "net/VitalKinds.h"

#include "BanList.h"
#include "BugReport.h"
#include "Config.h"
#include "CrashWatch.h"
#include "FormIds.h"
#include "FormTranslate.h"
#include "JoinProof.h"
#include "KeyMaker.h"
#include "ModLooks.h"
#include "Name.h"
#include "Protocol.h"
#include "Redact.h"
#include "Server.h"
#include "SessionLevel.h"
#include "Text.h"
#include "game/Apocrypha.h"
#include "game/Awaited.h"
#include "game/Changes.h"
#include "game/Chat.h"
#include "TokenBucket.h"
#include "game/Conversations.h"
#include "game/Crossings.h"
#include "game/Crime.h"
#include "game/DropSync.h"
#include "game/Face.h"
#include "game/Beasts.h"
#include "game/Altars.h"
#include "game/Held.h"
#include "game/Bodies.h"
#include "game/LooseObjects.h"
#include "game/FaceRules.h"
#include "game/HeadShape.h"
#include "game/Furniture.h"
#include "ApartRules.h"
#include "game/NewGame.h"
#include "game/Fights.h"
#include "game/Bosses.h"
#include "game/HitWord.h"
#include "game/FriendMarkers.h"
#include "game/LoadOrder.h"
#include "game/LocalPlayer.h"
#include "game/LootSync.h"
#include "game/MapShare.h"
#include "game/Menu.h"
#include "game/NpcSync.h"
#include "game/PlayerActions.h"
#include "game/Pickups.h"
#include "game/RaceMenu.h"
#include "game/Traps.h"
#include "game/PuzzleStates.h"
#include "game/QuestGifts.h"
#include "game/QuestRewards.h"
#include "game/QuestSync.h"
#include "game/RemotePlayers.h"
#include "game/Riding.h"
#include "game/Downed.h"
#include "game/GameThread.h"
#include "game/HostRules.h"
#include "game/HouseChests.h"
#include "game/Houses.h"
#include "game/Duels.h"
#include "game/OpeningGhosts.h"
#include "game/OutOfSight.h"
#include "game/Pairs.h"
#include "game/Allies.h"
#include "game/Followers.h"
#include "game/Guards.h"
#include "game/Horses.h"
#include "game/Scenes.h"
#include "game/Damage.h"
#include "game/Effects.h"
#include "game/Reactions.h"
#include "game/Knocks.h"
#include "game/Dragons.h"
#include "game/Minds.h"
#include "game/Party.h"
#include "game/Pings.h"
#include "game/PlayerHits.h"
#include "game/SharedRolls.h"
#include "game/Shots.h"
#include "game/SkillXp.h"
#include "game/Sneaking.h"
#include "game/StandInPeace.h"
#include "game/Bring.h"
#include "game/GoTo.h"
#include "game/Rest.h"
#include "game/Trade.h"
#include "game/TravelTogether.h"
#include "game/Water.h"
#include "game/WorldClock.h"
#include "game/WorldObjects.h"
#include "game/WorldRecord.h"
#include "game/WornShapes.h"
#include "net/FormsCommand.h"
#include "net/Identity.h"
#include "net/LaunchArgs.h"
#include "net/NameChoice.h"
#include "net/NetClient.h"
#include "net/ReconnectRules.h"
#include "steam/Steam.h"
#include "steam/SteamTransport.h"

#include <array>
#include <memory>
#include <set>
#include <Windows.h>
#include <future>
#include <set>

namespace Session
{
	namespace
	{
		using Clock = std::chrono::steady_clock;

		constexpr auto STATE_EVERY = std::chrono::milliseconds{ 1000 / Protocol::STATES_PER_SECOND };  // 50 ms (StateBuffer's delay holds two of them)
		constexpr auto LOOKS_EVERY = 1s;    // looks are read this often and sent when they changed
		// What the hands hold is read this often alone, and the looks go at once when it changed: a sword taken out, a
		// spell readied or a bow put away is on the others' stand-in before the swing, cast or shot that follows it.
		constexpr auto HANDS_EVERY = 100ms;
		constexpr auto FACE_EVERY = 1s;  // our face is read this often, on its own timer (FaceRules::Settle counts on it)
		constexpr auto BEAT_EVERY = 2s;

		enum class Role
		{
			kNone,
			kHost,
			kFriend,
		};

		Role                              role = Role::kNone;
		std::unique_ptr<Server>           server;
		bool                              hostHere = false;  // HostHere
		std::unique_ptr<ClientConnection> client;
		bool                              welcomed = false;
		std::uint32_t                     playerId = 0;
		std::uint32_t                     hostId = 0;
		std::uint32_t                     sequence = 0;
		Clock::time_point                 nextState{};
		Clock::time_point                 nextLooks{};
		Clock::time_point                 nextHands{};
		Clock::time_point                 nextFace{};
		Clock::time_point                 nextBeat{};
		Clock::time_point                 joinedAt{};
		// The looks last sent on this connection. The contract with the server: a game sends its looks after every
		// welcome (a new connection starts with none on the server, so Reset and the welcome clear this), and again
		// whenever they change. What comes the other way is another player's game's word: RemotePlayers takes a race
		// only as the race of a load-order preset and a worn id only as a TESObjectARMO.
		std::optional<Protocol::PlayerLooks> sentLooks;
		std::optional<Protocol::BlowDamage>  sentBlows;
		// Our face, the same way: sent after every welcome and when it changed (FaceRules::Settle: once it holds still).
		std::optional<Protocol::PlayerFace> sentFace;
		FaceRules::Settle                   faceSettle;
		std::uint64_t                       facesSent = 0;
		// What looks mods add to our player (common/ModLooks.h), read and sent the same way, but in parts: 32 a second at
		// most, half of what the server takes, behind everything else this game says.
		std::array<ModLooks::Settle, Protocol::MOD_LOOK_KINDS> modLooksSettle;
		ModLooks::Outbox                                       modLooksOut;
		TokenBucket                                            modLooksPace{ 2.0, 32.0 };
		TokenBucket                                            modLooksThere{ ApartRules::OUR_MOD_LOOK_BURST, ApartRules::OUR_MOD_LOOK_PER_SECOND };  // in our own opening, besides
		std::uint64_t                                          modLooksSent = 0;
		std::size_t                                            modLooksLeft = 0;
		std::size_t                                            overlaysLeft = 0;
		std::size_t                                            headLeft = 0;
		std::size_t                                            bonesLeft = 0;
		std::size_t                                            skinsLeft = 0;
		std::size_t                                            dyesLeft = 0;
		std::unordered_map<std::uint32_t, Clock::time_point> beats;  // heartbeat token -> when it went
		std::uint32_t                     beatToken = 0;
		float                             rttMs = -1.0f;
		std::uint64_t                     statesSent = 0;
		std::uint64_t                     statesIn = 0;
		std::uint64_t                     looksSent = 0;
		std::uint64_t                     actionsSent = 0;  // our player's graph events sent (PlayerActions)
		std::string                       lastEnd = "none";
		std::string                       saidName;  // our name as last said (the hello's, or kName's)
		Clock::time_point                 nextName{};
		std::vector<std::uint8_t>         hostToken;               // hosting: tells our own server which game is its own (Server::Options); never logged
		Protocol::Hello                   saidHello;               // to this connection's server: said again with the password's answer (kChallenge)
		KeyMaker                          passwordKey;             // our password's key, for the host's challenge
		std::vector<std::uint8_t>         challenged;              // the challenge's nonce, still to be answered (empty: none)
		bool                              wrongPassword = false;  // the last host turned us away for the password; until one lets us in
		std::map<std::uint32_t, std::string> names;  // the other players, by number; on the screen only
		std::optional<Protocol::Rules>       saidRules;  // hosting: our settings as the server last heard them
		std::vector<Protocol::HostInfo::Ban> bans;  // hosting: the server's list (kHostInfo)
		std::optional<Protocol::HouseRule>   saidHouses;  // hosting: who may use the chests of an owner who set nothing, as the server last heard it
		std::optional<bool>                  saidAsk;   // hosting: whether we want to be asked, as the server last heard it
		std::optional<bool>                  askOverride;  // the developer channel's word in place of the setting, until this session ends
		std::vector<Request>                 requests;  // hosting: who waits for our answer (kJoinRequests)
		bool                                 waiting = false;  // joining: the host is asked (kJoinWait)
		// Our mods against each other player's (kPlayerMods), for the menu's Compare mods page.
		std::map<std::uint32_t, std::shared_ptr<const ModDiff::Difference>> mods;
		// Apart from the session's world while our player is in their own opening (common/ApartRules.h, NewGame::InOpening), and
		// the others who are.
		ApartRules::Door                  door;
		std::set<std::uint32_t>           othersApart;
		std::uint64_t                     sessionId = 0;
		std::uint64_t                     leftSession = 0;     // the one whose world we last left with its connection; 0: none we may go back to
		bool                              dropsKept = false;   // what our player drops and takes waits for the return to it
		Protocol::SessionRules            sessionRules;  // the host's, from the welcome: for catch-up XP
		Text::Note                        problem;
		bool                              turnedAway = false;  // the host said why, so the end of the connection says nothing more
		bool                              helloSaid = false;   // the connection opened and our hello went: no welcome after it is the host not answering
		// This game's edge to the session's form IDs (common/FormTranslate.h): our load order as the hello sent it, and
		// the session's plugin table once the server sends it (before the welcome, and again whenever it grows). Until
		// then the mapper is the identity, and nothing that carries a form is sent or read before the welcome.
		std::vector<std::string>          ourOrder;
		FormIds::Mapper                   forms;
		std::size_t                       tableSize = 0;
		FormTranslate::SkipLog            skippedPlugins;
		std::set<std::uint32_t>           toldMissing;  // friends whose mods this game lacks were named on screen
		std::uint64_t                     formsTranslated = 0;  // packets that went or came with other IDs
		std::uint64_t                     formsSkipped = 0;     // packets with a form left out, set to none or nowhere
		std::uint64_t                     formsPlaceless = 0;   // states of a friend somewhere this game lacks
		// Going back in after a lost connection (net/ReconnectRules.h): where to, and whether to.
		struct Target
		{
			SteamApi::SteamId host = 0;   // through Steam
			SteamApi::SteamId lobby = 0;  // ... the lobby of it we were in
			std::string       address;    // over UDP
		};
		Target                            target;
		ReconnectRules::Keeper            keeper;
		bool                              otherSession = false;  // let into another session than the one lost: out again
		bool                              launchChecked = false;
		bool                              autoHosted = false;

		// A new connection: the server knows nothing of ours yet.
		void ForgetModLooks()
		{
			for (auto& settle : modLooksSettle) {
				settle.Reset();
			}
			modLooksOut.Clear();
			WornShapes::Forget();
		}

		// Our player's looks from mods, as read now: a kind that changed and holds still goes into the outbox.
		void ReadModLooks(bool a_editing)
		{
			const auto put = [&](Protocol::ModLookKind a_kind, const ModLooks::Bytes& a_bytes) {
				if (auto bytes = modLooksSettle[static_cast<std::size_t>(a_kind)].Next(a_bytes, a_editing)) {
					logs::info("Session: sending our looks from mods, kind {}, {} bytes", static_cast<std::uint32_t>(a_kind), bytes->size());
					modLooksOut.Put(0, a_kind, std::make_shared<const ModLooks::Bytes>(std::move(*bytes)));
					++modLooksSent;
				}
			};
			if (auto read = RaceMenu::ReadSliders(RE::PlayerCharacter::GetSingleton())) {
				std::size_t left = 0;
				const auto  sliders = ModLooks::Sendable(std::move(*read), left);
				if (left != std::exchange(modLooksLeft, left) && left > 0) {
					logs::info("Session: {} of our body sliders can't be sent (a name or a value out of range)", left);
				}
				put(Protocol::ModLookKind::kSliders, ModLooks::EncodeSliders(sliders));
			}
			std::size_t left = 0;
			if (const auto read = RaceMenu::ReadOverlays(RE::PlayerCharacter::GetSingleton(), left)) {
				if (left != std::exchange(overlaysLeft, left) && left > 0) {
					logs::info("Session: {} pictures on our skin can't be sent (a texture's path no other game could use)", left);
				}
				put(Protocol::ModLookKind::kOverlays, ModLooks::EncodeOverlays(*read));
			}
			if (const auto read = HeadShape::Read(RE::PlayerCharacter::GetSingleton(), left)) {
				if (left != std::exchange(headLeft, left) && left > 0) {
					logs::info("Session: the shape of {} parts of our head can't be sent (too far from its mesh, or too large)", left);
				}
				put(Protocol::ModLookKind::kHead, ModLooks::EncodeHead(*read));
			}
			if (auto read = RaceMenu::ReadBones(RE::PlayerCharacter::GetSingleton())) {
				const auto bones = ModLooks::Sendable(std::move(*read), left);
				if (left != std::exchange(bonesLeft, left) && left > 0) {
					logs::info("Session: {} changes of our bones can't be sent (a name or a value out of range)", left);
				}
				put(Protocol::ModLookKind::kBones, ModLooks::EncodeBones(bones));
			}
			if (const auto read = RaceMenu::ReadSkins(RE::PlayerCharacter::GetSingleton(), left)) {
				if (left != std::exchange(skinsLeft, left) && left > 0) {
					logs::info("Session: what our skin is drawn with can't be sent for {} sets of slots", left);
				}
				put(Protocol::ModLookKind::kSkin, ModLooks::EncodeSkins(*read));
			}
			if (const auto read = RaceMenu::ReadDyes(RE::PlayerCharacter::GetSingleton(), left)) {
				if (left != std::exchange(dyesLeft, left) && left > 0) {
					logs::info("Session: {} layers of dye can't be sent (a texture's path no other game could use)", left);
				}
				put(Protocol::ModLookKind::kDyes, ModLooks::EncodeDyes(*read));
			}
			put(Protocol::ModLookKind::kShapes, BodyShapes::EncodePrints(WornShapes::Ours()));
		}

		// The same for a figure of our player, while they play their own opening. What the shared world has of it is said afresh as
		// our game comes back into it (EnterWorld), so the two never mix.
		void SayModLooksThere(bool a_again, const std::function<void(std::vector<std::uint8_t>)>& a_say)
		{
			const auto now = Clock::now();
			if (a_again) {
				ForgetModLooks();
				nextFace = {};
			}
			if (now >= nextFace) {
				nextFace = now + FACE_EVERY;
				ReadModLooks(Face::Editing());
			}
			while (!modLooksOut.Empty() && modLooksPace.Take(now) && modLooksThere.Take(now)) {
				a_say(Protocol::Encode(*modLooksOut.Next()));
			}
		}

		void Reset()
		{
			GameThread::ForgetFailures();
			challenged.clear();
			welcomed = false;
			turnedAway = false;
			helloSaid = false;
			names.clear();
			mods.clear();
			bans.clear();
			requests.clear();
			waiting = false;
			saidRules.reset();
			saidAsk.reset();
			saidHouses.reset();
			Houses::Joined();
			HouseChests::Joined();
			othersApart.clear();
			door = {};
			playerId = 0;
			hostId = 0;
			sentLooks.reset();
			sentBlows.reset();
			sentFace.reset();
			faceSettle.Reset();
			ForgetModLooks();
			PlayerActions::Recording(false);
			beats.clear();
			rttMs = -1.0f;
			forms = {};
			tableSize = 0;
			skippedPlugins.Clear();
			toldMissing.clear();
			formsTranslated = formsSkipped = formsPlaceless = 0;
		}

		// What a translation did, counted; each plugin whose forms it skipped is named in the log once a session.
		void Note(const FormTranslate::Result& a_result, FormTranslate::Way a_way)
		{
			if (a_result.kind == FormTranslate::Result::Kind::kChanged) {
				++formsTranslated;
			}
			if (!a_result.Skipped()) {
				return;
			}
			++formsSkipped;
			formsPlaceless += a_result.placeless ? 1 : 0;
			const bool out = a_way == FormTranslate::Way::kToSession;
			if (skippedPlugins.FreshRuntime(a_result)) {
				logs::info("Session: forms made as a game ran (FF) are skipped {}: no other game has them (said once)", out ? "on the way out" : "on the way in");
			}
			for (const auto& plugin : skippedPlugins.Fresh(forms, a_way, a_result)) {
				logs::info("Session: forms of {} are skipped: {} (said once)", plugin.empty() ? "a plugin past the session's table" : FormsCommand::Shown(plugin),
					out ? "the others' games don't all have it" : "this game doesn't have it");
			}
		}

		// Every packet goes out in the session's numbering of forms.
		void Send(std::vector<std::uint8_t> a_data, bool a_reliable)
		{
			if (!client) {
				return;
			}
			if (const auto type = Protocol::PeekType(a_data); type && !door.Passes(*type)) {
				return;  // of our own opening
			}
			auto result = FormTranslate::Translate(forms, FormTranslate::Way::kToSession, a_data);
			Note(result, FormTranslate::Way::kToSession);
			if (result.kind == FormTranslate::Result::Kind::kDrop) {
				return;  // nothing in it the session can name (a quest batch of a mod's quests only)
			}
			client->Send(result.kind == FormTranslate::Result::Kind::kChanged ? std::move(result.packet) : std::move(a_data), a_reliable);
		}

		// The plugins that differ from the session's, named in this game's log (a few of each; the counts say the rest).
		void SayDifferences()
		{
			constexpr std::size_t SHOWN = 8;
			const auto            list = [&](const FormIds::Table& a_from, const FormIds::Table& a_in) {
				std::string out;
				std::size_t count = 0;
				for (const auto* kind : { &a_from.full, &a_from.light }) {
					for (const auto& name : *kind) {
						if (!a_in.Find(name) && count++ < SHOWN) {
							out += (out.empty() ? "" : ", ") + FormsCommand::Shown(name);
						}
					}
				}
				return count > SHOWN ? std::format("{} and {} more", out, count - SHOWN) : out;
			};
			if (forms.OursOnly() != 0) {
				logs::info("Session: plugins of ours the session's table lacks (their forms are not shared): {}", list(forms.Local(), forms.Session()));
			}
			if (forms.SessionsOnly() != 0) {
				logs::info("Session: plugins of the session's this game lacks (their forms are skipped here): {}", list(forms.Session(), forms.Local()));
			}
		}

		void OnPluginTable(const Protocol::PluginTable& a_table)
		{
			forms = FormIds::Mapper(ourOrder, a_table.plugins);
			tableSize = forms.Session().Size();
			logs::info("Session: the session's plugin table has {} plugins: {} ({} of ours it lacks, {} of its this game lacks)", tableSize,
				forms.Identity() ? "the same as ours, nothing to translate" : "form ids are translated by plugin name", forms.OursOnly(), forms.SessionsOnly());
			SayDifferences();
		}

		// Another player's plugins came: named in the log where they differ from ours, and said on the screen once.
		void OnMods(const Protocol::PlayerMods& a_msg)
		{
			const auto difference = std::make_shared<const ModDiff::Difference>(ModDiff::Compare(ourOrder, a_msg.plugins));
			mods[a_msg.playerId] = difference;
			for (const auto& line : ModDiff::LogLines(a_msg.playerId, *difference, [](const std::string& a_name) { return FormsCommand::Shown(a_name); })) {
				logs::info("Mods: {}", line);
			}
			if (difference->Count() != 0) {
				RE::SendHUDMessage::ShowHUDMessage(Text::Format("notice.mods", { { "player", names[a_msg.playerId] }, { "n", difference->Count() } }).c_str());
			}
		}

		void SayHello()
		{
			const auto plugins = LoadOrder::Read();
			auto       order = Protocol::ComparedLoadOrder(plugins.full, plugins.light);
			ourOrder = order;  // what the session's plugin table is matched against, whether or not the list fits a hello
			const auto steamName = Config::Get().steam && Steam::Available() ? Steam::PersonaName() : std::string{};
			Protocol::Hello hello{
				.contentHash = Protocol::LoadOrderHash(order),
				.name = NameChoice::Choose(Config::Get().playerName, LocalPlayer::CharacterName(), steamName),
				.identity = Identity::Get(),
			};
			BugReport::Note(hello.name, BugReport::Name::kOwn);  // the name the others see us by: taken out of a bug report as <you>
			saidName = hello.name;
			// The list only says which plugin differs (the host compares the hash); one that would go on the wire cut
			// (too many names, or more than MAX_PLUGIN_LIST_BYTES) is left off whole, so the host never names a
			// difference that is only where the list was cut.
			if (Protocol::PluginsFit(order)) {
				hello.plugins = std::move(order);
			} else {
				logs::warn("Session: the load order ({} names) is too long for a hello's plugin list; only its hash is sent, so this game can join only a session with exactly the same load order, and its forms are not translated",
					order.size());
			}
			if (role == Role::kHost) {
				hello.proof = hostToken;  // over this PC's own loopback, to our own server
			}
			Send(Protocol::Encode(hello), true);
			saidHello = hello;
			logs::info("Session: said hello ({} plugins, load order {:08X})", plugins.full.size() + plugins.light.size(), hello.contentHash);
		}

		// The host's challenge is answered once the password's key is made (KeyMaker).
		void AnswerChallenge()
		{
			if (challenged.empty() || !passwordKey.Ready()) {
				return;
			}
			const auto  nonce = std::exchange(challenged, {});
			const auto& key = passwordKey.Get();
			if (const auto answer = key ? JoinProof::Answer(*key, nonce) : std::nullopt) {
				auto hello = saidHello;
				hello.proof.assign(answer->begin(), answer->end());
				Send(Protocol::Encode(hello), true);
				logs::info("Session: the host asks for the password: answered");
			} else {
				logs::error("Session: the host asks for the password, and this PC could not work out the answer");
				passwordKey.Failed();
			}
		}

		// The lobby we are in is the one to go back to: kept while we have it, as our Steam loses it with its link.
		void KeepLobby()
		{
			if (const auto lobby = Steam::Lobby(); target.host && lobby) {
				target.lobby = lobby;
			}
		}

		// Reliable, in order.
		void SendSafe(std::vector<std::uint8_t> a_packet)
		{
			Send(std::move(a_packet), true);
		}

		// A connection to the target begins: a join of the player's, or a try to get back in.
		void Connect()
		{
			Reset();
			role = Role::kFriend;
			joinedAt = Clock::now();
			if (target.host) {
				client = std::make_unique<SteamClient>();
				client->Connect(SteamTransport::FormatAddress(target.host), Config::Get().port);
			} else {
				client = std::make_unique<NetClient>();
				client->Connect(target.address, Config::Get().port);
			}
		}

		void Join(SteamApi::SteamId a_host)
		{
			keeper.Join();
			target = { .host = a_host };
			problem = {};
			Connect();
			logs::info("Session: joining the host {} through Steam", Redact::Alias(a_host));
		}

		// What a friend is dressed in or holds is from a mod this game lacks: said on screen once for each friend, with the
		// first mod's name and how many more there are, so it stays on the HUD's one line. The log has every such mod (Note).
		void SayMissing(std::uint32_t a_player, const FormTranslate::Result& a_result)
		{
			std::vector<std::string> mods;
			for (const auto id : a_result.unmapped) {
				const auto plugin = FormIds::IsRuntime(id) ? std::string{} : forms.SessionPlugin(id);
				if (!plugin.empty() && std::ranges::find(mods, plugin) == mods.end()) {
					mods.push_back(plugin);
				}
			}
			if (mods.empty() || !toldMissing.insert(a_player).second) {
				return;
			}
			auto names = FormsCommand::Shown(mods.front());
			if (mods.size() > 1) {
				names += std::format(" +{}", mods.size() - 1);
			}
			RE::SendHUDMessage::ShowHUDMessage(Text::Format("looks.missing", { { "player", RemotePlayers::NameOf(a_player) }, { "mods", names } }).c_str());
		}

		bool Vital(std::span<const std::uint8_t> a_data)
		{
			const auto type = Protocol::PeekType(a_data);
			return type && VitalKinds::Vital(*type);
		}

		// Into the session's world: after the welcome, or once our own opening is over; what the server keeps of it follows.
		// a_joins: the host's game comes into the world of the new game it started together with the others, who may be ahead:
		// its quests are added to the session's, not put in their place (QuestSync::Welcomed).
		// a_back: into the session whose connection was lost.
		void EnterWorld(bool a_joins, bool a_back = false)
		{
			Bring::Clear();  // a press of the key while apart is no ask now
			GoTo::Clear();
			sentLooks.reset();
			sentBlows.reset();
			sentFace.reset();
			faceSettle.Reset();
			ForgetModLooks();
			nextState = nextLooks = nextHands = nextFace = nextBeat = Clock::now();
			PlayerActions::Recording(true);
			SharedRolls::Started(playerId, hostId, sessionId);  // the session's enemies: its level, zones and rolls follow
			NpcSync::Started(playerId, hostId);
			Riding::Started(playerId);
			Furniture::Started(playerId);
			LooseObjects::Started(playerId);
			Bodies::Started(playerId);
			Shots::Started(playerId);
			WorldRecord::Welcomed(playerId == hostId);  // the host's world's doors and traps from before are told
			WorldObjects::Welcomed(playerId);  // the session's doors follow the welcome
			QuestSync::Welcomed(playerId, playerId == hostId, a_joins, a_back);  // ... and its quests (the host's game says its own)
			QuestRewards::Welcomed(playerId);  // ... and its quest rewards: none from before is said or given
			WorldClock::Welcomed(playerId);  // ... and its clock: lined up afresh with the owner's
			Conversations::Welcomed(playerId);  // ... and its conversations: a talk under way is said again
			Houses::Joined();  // ... and whose the houses are: said again, back from our own opening too (the server forgot it), even when it is the same
			HouseChests::Joined();
			LootSync::Welcomed(playerId);    // ... and its loot: the moves this world lacks asked for
			DropSync::Welcomed(playerId, a_back);    // ... and its dropped items: this world's record told once their book has a name
			Pairs::Started(playerId);
			Effects::Started(playerId);
			Minds::Started(playerId);
			Fights::Started(playerId);
			HitWord::Started();
			Bosses::Started();
			Changes::Started(playerId);
			Dragons::Started(playerId, playerId == hostId);
			Allies::Started(playerId);
			Followers::Started(playerId);
			Horses::Started(playerId);
			Beasts::Started(playerId);
			Scenes::Started(playerId);
			Guards::Started(playerId);
			PlayerHits::Started(playerId);
			Downed::Started(playerId);
			Rest::Started(playerId);
			Reactions::Started(playerId);
			Sneaking::Started(playerId);
			Knocks::Started(playerId);
			Party::Started();
			SkillXp::Started(playerId, sessionRules);  // the host's rules for catch-up XP
			MapShare::Started();
			Pings::Started(playerId);
			Pickups::Welcomed(playerId, a_back);  // ... and what players took from the world: the server sends what it holds
			Traps::Welcomed(playerId);    // ... and its traps: the server sends what it holds
			Altars::Welcomed(playerId, playerId == hostId);  // ... and what lies on its altars
			Held::Welcomed(playerId, playerId == hostId);    // ... and in what holds an item
			if (playerId == hostId) {
				// The server has not heard which world this is yet: what it sends now may be of another, so it is asked for again
				// once it has (WorldRecord::OldWorld).
				WorldObjects::AfterLoad(false);
				Traps::AfterLoad(false);
			}
			for (const auto& [id, name] : names) {
				if (!othersApart.contains(id)) {
					RemotePlayers::Joined(id, name);
					QuestSync::PlayerJoined(id);
					Dragons::Joined();
				}
			}
		}

		// Out of the session's world: the session ended, or our own opening began.
		// a_lost: with the session, which we may go back to by ourselves (Frame forgets what waits for that once we do not).
		void LeaveWorld(bool a_lost = false)
		{
			if (!a_lost) {
				leftSession = 0;
				dropsKept = false;
			} else if (welcomed) {  // else a try that failed: what waits, waits on
				leftSession = sessionId;
				dropsKept = true;
			}
			// Each under its own guard: one that fails leaves nothing of the others' standing in our world.
			GameThread::Part("PlayerActions::Recording", [] { PlayerActions::Recording(false); });
			GameThread::Part("Knocks::Clear", [] { Knocks::Clear(); });  // actors held by a knock let go (their Paralysis values taken back)
			GameThread::Part("Pairs::Clear", [] { Pairs::Clear(); });  // actors held by a pair let go first
			GameThread::Part("Effects::Clear", [] { Effects::Clear(); });
			GameThread::Part("Minds::Clear", [] { Minds::Clear(); });
			GameThread::Part("Fights::Clear", [] { Fights::Clear(); });
			GameThread::Part("HitWord::Clear", [] { HitWord::Clear(); });
			GameThread::Part("Bosses::Clear", [] { Bosses::Clear(); });
			GameThread::Part("Changes::Clear", [] { Changes::Clear(); });
			GameThread::Part("Dragons::Clear", [] { Dragons::Clear(); });
			GameThread::Part("Allies::Clear", [] { Allies::Clear(); });
			GameThread::Part("Followers::Clear", [] { Followers::Clear(); });  // ours that waited follow again
			GameThread::Part("Horses::Clear", [] { Horses::Clear(); });
			GameThread::Part("Beasts::Clear", [] { Beasts::Clear(); });
			GameThread::Part("Scenes::Clear", [] { Scenes::Clear(); });
			GameThread::Part("Guards::Clear", [] { Guards::Clear(); });
			GameThread::Part("Apocrypha::Clear", [] { Apocrypha::Clear(); });
			GameThread::Part("PlayerHits::Clear", [] { PlayerHits::Clear(); });
			GameThread::Part("Damage::Clear", [] { Damage::Clear(); });
			GameThread::Part("Duels::Clear", [] { Duels::Clear(); });
			GameThread::Part("Downed::Clear", [] { Downed::Clear(); });  // friends' downs forgotten; ours goes on (its clock ends it)
			GameThread::Part("Crime::Clear", [] { Crime::Clear(); });
			GameThread::Part("Reactions::Clear", [] { Reactions::Clear(); });
			GameThread::Part("Sneaking::Clear", [] { Sneaking::Clear(); });
			GameThread::Part("Shots::Clear", [] { Shots::Clear(); });  // our launches ended while the stand-ins and copies that shot them are still there
			GameThread::Part("Riding::Clear", [] { Riding::Clear(); });  // riders off their mounts before the stand-ins and copies go
			GameThread::Part("Furniture::Clear", [] { Furniture::Clear(); });  // and sitters out of their furniture
			GameThread::Part("LooseObjects::Clear", [] { LooseObjects::Clear(); });  // what friends held falls
			GameThread::Part("Bodies::Clear", [] { Bodies::Clear(); });
			GameThread::Part("SharedRolls::Clear", [] { SharedRolls::Clear(); });
			GameThread::Part("LootSync::BodiesGo", [] { LootSync::BodiesGo(); });  // our player's own things out of the bodies NpcSync takes away
			GameThread::Part("NpcSync::Clear", [] { NpcSync::Clear(); });
			GameThread::Part("RemotePlayers::Clear", [] { RemotePlayers::Clear(); });
			GameThread::Part("WorldRecord::Clear", [] { WorldRecord::Clear(); });
			GameThread::Part("WorldObjects::Clear", [] { WorldObjects::Clear(); });
			GameThread::Part("QuestSync::Clear", [] { QuestSync::Clear(); });
			GameThread::Part("Awaited::Clear", [] { Awaited::Clear(); });
			GameThread::Part("QuestRewards::Clear", [] { QuestRewards::Clear(); });
			GameThread::Part("Rest::Clear", [] { Rest::Clear(); });
			GameThread::Part("QuestGifts::Clear", [] { QuestGifts::Clear(); });
			GameThread::Part("WorldClock::Clear", [] { WorldClock::Clear(); });
			GameThread::Part("Conversations::Clear", [] { Conversations::Clear(); });
			GameThread::Part("LootSync::Clear", [] { LootSync::Clear(); });
			if (a_lost) {  // our items lying there go back to our world
				GameThread::Part("DropSync::LinkLost", [] { DropSync::LinkLost(); });
			} else {
				GameThread::Part("DropSync::Clear", [] { DropSync::Clear(); });
			}
			GameThread::Part("StandInPeace::Clear", [] { StandInPeace::Clear(); });
			GameThread::Part("Party::Clear", [] { Party::Clear(); });
			GameThread::Part("SkillXp::Clear", [] { SkillXp::Clear(); });  // our skills earn what the game gives again
			GameThread::Part("FriendMarkers::Clear", [] { FriendMarkers::Clear(); });
			GameThread::Part("MapShare::Clear", [] { MapShare::Clear(); });
			GameThread::Part("TravelTogether::Clear", [] { TravelTogether::Clear(); });
			GameThread::Part("Pings::Clear", [] { Pings::Clear(); });
			GameThread::Part("Bring::Clear", [] { Bring::Clear(); });
			GameThread::Part("GoTo::Clear", [] { GoTo::Clear(); });
			if (a_lost) {  // what was taken out of this world stays out: this world's now
				GameThread::Part("Pickups::LinkLost", [] { Pickups::LinkLost(); });
			} else {
				GameThread::Part("Pickups::Clear", [] { Pickups::Clear(); });
			}
			GameThread::Part("Traps::Clear", [] { Traps::Clear(); });  // what was made here stays made: this world's now
			GameThread::Part("Altars::Clear", [] { Altars::Clear(); });
			GameThread::Part("Held::Clear", [] { Held::Clear(); });
		}

		// Another player is out of the world we share: they left, or their own opening began.
		void OtherGone(std::uint32_t a_id)
		{
			GameThread::Part("RemotePlayers::Left", [&] { RemotePlayers::Left(a_id); });
			GameThread::Part("WorldClock::Left", [&] { WorldClock::Left(a_id); });
			GameThread::Part("Riding::Left", [&] { Riding::Left(a_id); });
			GameThread::Part("Furniture::Left", [&] { Furniture::Left(a_id); });
			GameThread::Part("Pairs::Left", [&] { Pairs::Left(a_id); });
			GameThread::Part("Downed::Left", [&] { Downed::Left(a_id); });
			GameThread::Part("Beasts::Left", [&] { Beasts::Left(a_id); });
			GameThread::Part("PlayerHits::Left", [&] { PlayerHits::Left(a_id); });
			GameThread::Part("Knocks::Left", [&] { Knocks::Left(a_id); });
			GameThread::Part("Party::Left", [&] { Party::Left(a_id); });
			GameThread::Part("Pings::Left", [&] { Pings::Left(a_id); });
			GameThread::Part("LooseObjects::Left", [&] { LooseObjects::Left(a_id); });
			GameThread::Part("Conversations::Left", [&] { Conversations::Left(a_id); });
			GameThread::Part("QuestSync::PlayerLeft", [&] { QuestSync::PlayerLeft(a_id); });
			GameThread::Part("Dragons::Left", [&] { Dragons::Left(a_id); });
			GameThread::Part("Minds::Left", [&] { Minds::Left(a_id); });
		}

		std::string NamesApart()
		{
			std::string out;
			for (const auto& [id, name] : names) {
				if (othersApart.contains(id)) {
					out += (out.empty() ? "" : ", ") + name;
				}
			}
			return out;
		}

		void Notice(const std::string& a_text)
		{
			RE::SendHUDMessage::ShowHUDMessage(a_text.c_str());
		}

		// A game is apart, or back in the world (kApart): ours (the server's answer to our word), or another player's.
		void HeardApart(const Protocol::Apart& a_word)
		{
			if (a_word.playerId == playerId) {
				if (door.Answered(a_word)) {
					OpeningGhosts::Over();  // the friends still in theirs are shown no more
					const bool joins = NewGame::PlayedTogether();
					logs::info("Session: our own opening is over: in the session's world{} ({} other player(s) still in theirs)", joins ? ", which began with ours" : "", othersApart.size());
					EnterWorld(joins);
					if (const auto still = NamesApart(); !still.empty()) {
						Notice(Text::Format("apart.still", { { "names", still } }));
					}
				}
				return;
			}
			const auto name = names.find(a_word.playerId);
			if (name == names.end() || a_word.on == othersApart.contains(a_word.playerId)) {
				return;
			}
			logs::info("Session: player {} is {}", a_word.playerId, a_word.on ? "in their own opening, apart from the world" : "out of their own opening");
			if (a_word.on) {
				othersApart.insert(a_word.playerId);
				if (!door.Shut()) {
					OtherGone(a_word.playerId);
				}
				return;
			}
			othersApart.erase(a_word.playerId);
			OpeningGhosts::Left(a_word.playerId);
			if (!door.Shut()) {
				RemotePlayers::Joined(a_word.playerId, name->second);
				QuestSync::PlayerJoined(a_word.playerId);
				Dragons::Joined();
			}
			Notice(Text::Format("apart.out", { { "name", name->second } }));
		}

		// The character made since we joined, or another one's save loaded: our name with it. Not while the race menu is up:
		// the name is typed there last.
		void SayName(Clock::time_point a_now)
		{
			const auto ui = RE::UI::GetSingleton();
			if (a_now < nextName || !LocalPlayer::InWorld() || !ui || ui->IsMenuOpen(RE::RaceSexMenu::MENU_NAME)) {
				return;
			}
			nextName = a_now + std::chrono::seconds{ 5 };
			if (auto name = NameChoice::Renamed(saidName, Config::Get().playerName, LocalPlayer::CharacterName())) {
				Send(Protocol::EncodeName({ 0, *name }), true);
				saidName = std::move(*name);
				logs::info("Session: our character has another name than the one we joined with: said to the others");
			}
		}

		// Our own opening began or ended since the last frame.
		void WatchOpening(bool a_opening)
		{
			switch (door.Step(a_opening)) {
			case ApartRules::Door::Do::kNothing:
				return;
			case ApartRules::Door::Do::kLeave:
				logs::info("Session: our player is in their own opening: apart from the session's world until it is over");
				LeaveWorld();
				break;
			case ApartRules::Door::Do::kAsk:
				break;
			}
			Send(Protocol::Encode(door.Word()), true);
		}

		void Handle(std::span<const std::uint8_t> a_data)
		{
			// Every packet is read in this game's numbering of forms.
			auto translated = FormTranslate::Translate(forms, FormTranslate::Way::kToLocal, a_data);
			Note(translated, FormTranslate::Way::kToLocal);
			if (translated.kind == FormTranslate::Result::Kind::kDrop) {
				return;  // nothing in it this game has
			}
			if (translated.kind == FormTranslate::Result::Kind::kChanged) {
				a_data = translated.packet;
			}
			const auto type = Protocol::PeekType(a_data);
			if (!type || !door.Passes(*type)) {
				return;  // (the world's, while our own opening runs)
			}
			switch (*type) {
			case Protocol::MessageType::kPluginTable:
				if (const auto msg = Protocol::DecodePluginTable(a_data)) {
					OnPluginTable(*msg);
				}
				break;
			case Protocol::MessageType::kWelcome:
				if (const auto msg = Protocol::DecodeWelcome(a_data)) {
					const bool back = keeper.Trying();
					if (role == Role::kFriend && !keeper.Welcomed(msg->sessionId, Clock::now())) {
						otherSession = true;  // Frame leaves, before anything of it is heard here
						break;
					}
					if (back) {
						problem = {};
						RE::SendHUDMessage::ShowHUDMessage(Text::Get("notice.back").c_str());
						logs::info("Session: back in");
					}
					KeepLobby();
					welcomed = true;
					waiting = false;
					playerId = msg->playerId;
					hostId = msg->hostId;
					sessionId = msg->sessionId;
					sessionRules = msg->rules;
					NewGame::Welcomed(playerId);  // the waiting room the server sends next
					Chat::Welcomed(playerId, msg->sessionId);  // the session's, as the room: also with one in their own opening
					nextBeat = Clock::now();
					if (door.Welcomed(NewGame::InOpening())) {
						EnterWorld(false, leftSession != 0 && leftSession == sessionId);
					} else {
						logs::info("Session: our player is in their own opening: apart from the session's world until it is over");
						Send(Protocol::Encode(door.Word()), true);
					}
					wrongPassword = false;
					logs::info("Session: in the session as player {} (the host is player {}){}", playerId, hostId,
						role == Role::kFriend ? std::format(", {} ms after asking", std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - joinedAt).count()) : "");
				}
				break;
			case Protocol::MessageType::kChallenge:
				// The password itself is never sent (common/JoinProof.h), and nothing of this is logged.
				if (const auto msg = Protocol::DecodeChallenge(a_data); msg && playerId == 0) {
					if (!JoinProof::RoundsOk(msg->rounds)) {
						logs::error("Session: the host asks for the password in a way this game does not answer ({} rounds)", msg->rounds);
						break;
					}
					challenged = msg->nonce;
					passwordKey.Want(Config::Get().password, msg->salt, msg->rounds);  // a part of a second, beside this thread: AnswerChallenge
				}
				break;
			case Protocol::MessageType::kReject:
				if (const auto msg = Protocol::DecodeReject(a_data)) {
					logs::warn("Session: the host turned us away: {}", Redact::OneLine(msg->reason));
					turnedAway = true;
					wrongPassword = Text::IsWrongPassword(msg->reason);
					Tell(Text::Note::Refusal(msg->reason));
				}
				break;
			case Protocol::MessageType::kPlayerJoined:
				if (const auto msg = Protocol::DecodePlayerJoined(a_data); msg && msg->playerId != playerId) {
					// Cleaned here too (common/Name.h): it goes to text that reads markup, and the server may be anyone's.
					const auto name = Name::Shown(msg->name, msg->playerId);
					names[msg->playerId] = name;
					BugReport::Note(name, BugReport::Name::kPlayer);  // the HUD names them: a bug report never does
					othersApart.erase(msg->playerId);  // said next when they are
					if (!door.Shut()) {
						RemotePlayers::Joined(msg->playerId, name);
						QuestSync::PlayerJoined(msg->playerId);
						Dragons::Joined();
					}
				}
				break;
			case Protocol::MessageType::kName:
				if (const auto msg = Protocol::DecodePlayerJoined(a_data); msg && names.contains(msg->playerId)) {
					const auto name = Name::Shown(msg->name, msg->playerId);  // as at kPlayerJoined
					BugReport::Note(name, BugReport::Name::kPlayer);
					names[msg->playerId] = name;
					RemotePlayers::Named(msg->playerId, name);
					logs::info("Session: player {} has another name now", msg->playerId);
				}
				break;
			case Protocol::MessageType::kRemoved:
				if (const auto msg = Protocol::DecodeRemoved(a_data)) {
					logs::warn("Session: the host {} us", msg->banned ? "banned" : "removed");
					turnedAway = true;
					Tell(Text::Note{ msg->banned ? "notice.banned" : "notice.kicked" });
				}
				break;
			case Protocol::MessageType::kRules:
				if (const auto msg = Protocol::DecodeRules(a_data)) {
					HostRules::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kHouseRights:
				if (const auto msg = Protocol::DecodeHouseRights(a_data)) {
					for (const auto& one : Houses::Heard(*msg)) {
						Tell(HouseChests::NotClaimed(one));
					}
				}
				break;
			case Protocol::MessageType::kDuelNews:
				if (const auto msg = Protocol::DecodeDuelNews(a_data)) {
					Duels::Heard(*msg, playerId);
				}
				break;
			case Protocol::MessageType::kBlowDamage:
				if (const auto msg = Protocol::DecodeBlowDamage(a_data); msg && msg->player != playerId) {
					PlayerHits::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kHostInfo:
				if (auto msg = Protocol::DecodeHostInfo(a_data); msg && role == Role::kHost) {
					bans = std::move(msg->bans);
					if (msg->result == Protocol::HostResult::kNotSaved || msg->result == Protocol::HostResult::kNotBanned) {
						Tell(Text::Note{ msg->result == Protocol::HostResult::kNotSaved ? "notice.ban_unsaved" : "notice.not_banned" });
					}
				}
				break;
			case Protocol::MessageType::kJoinWait:
				if (role == Role::kFriend && !welcomed && !waiting) {
					waiting = true;
					logs::info("Session: the host is asked to let us in");
					RE::SendHUDMessage::ShowHUDMessage(Text::Get("notice.waiting").c_str());
				}
				break;
			case Protocol::MessageType::kJoinRequests:
				if (auto msg = Protocol::DecodeJoinRequests(a_data); msg && role == Role::kHost) {
					for (auto& request : msg->requests) {
						request.name = Name::Shown(request.name, request.number);  // as at kPlayerJoined
						BugReport::Note(request.name, BugReport::Name::kPlayer);
						BugReport::Note(request.account, BugReport::Name::kPlayer);
						if (std::ranges::find(requests, request.number, &Request::number) == requests.end()) {
							RE::SendHUDMessage::ShowHUDMessage(Text::Format("notice.wants_in", { { "player", request.name } }).c_str());
						}
					}
					requests = std::move(msg->requests);
					logs::info("Session: {} wait for our word to join", requests.size());
				}
				break;
			case Protocol::MessageType::kPlayerMods:
				if (const auto msg = Protocol::DecodePlayerMods(a_data); msg && msg->playerId != playerId && names.contains(msg->playerId)) {
					OnMods(*msg);
				}
				break;
			case Protocol::MessageType::kPlayerLeft:
				if (const auto msg = Protocol::DecodePlayerLeft(a_data)) {
					names.erase(msg->playerId);
					mods.erase(msg->playerId);
					OpeningGhosts::Left(msg->playerId);
					if (othersApart.erase(msg->playerId) == 0 && !door.Shut()) {
						OtherGone(msg->playerId);
					}
				}
				break;
			case Protocol::MessageType::kRemoteState:
				if (const auto msg = Protocol::DecodeRemoteState(a_data); msg && msg->playerId != playerId && msg->state.IsFinite()) {
					++statesIn;
					RemotePlayers::Moved(msg->playerId, msg->state);
				}
				break;
			case Protocol::MessageType::kRemoteLooks:
				if (const auto msg = Protocol::DecodeRemoteLooks(a_data); msg && msg->playerId != playerId) {
					RemotePlayers::Looked(msg->playerId, msg->looks);
					SayMissing(msg->playerId, translated);
				}
				break;
			case Protocol::MessageType::kRemoteRefState:
				if (const auto msg = Protocol::DecodeRefState(a_data); msg && welcomed) {
					WorldObjects::Heard(*msg);  // held back there while it is of the world before (WorldRecord::OldWorld)
				}
				break;
			case Protocol::MessageType::kHostWorld:
				if (const auto msg = Protocol::DecodeHostWorld(a_data); msg && welcomed && WorldRecord::Heard(*msg)) {
					logs::info("Session: the host is in another world: its doors, traps and trigger areas are asked for afresh");
					WorldObjects::HostWorldNew();
					Traps::HostWorldNew();
					Altars::HostWorldNew();
					Held::HostWorldNew();
				}
				break;
			case Protocol::MessageType::kRefRefused:
				if (const auto msg = Protocol::DecodeRefRefusal(a_data); msg && welcomed) {
					WorldObjects::Refused(*msg);
				}
				break;
			case Protocol::MessageType::kRemoteActivate:
				if (const auto msg = Protocol::DecodeActivation(a_data); msg && welcomed && msg->playerId != playerId) {
					WorldObjects::Used(*msg);
				}
				break;
			case Protocol::MessageType::kTriggersDone:
				if (const auto msg = Protocol::DecodeTriggersDone(a_data); msg && welcomed) {
					WorldObjects::HeardTriggers(*msg);
				}
				break;
			case Protocol::MessageType::kRemoteUseEffects:
				if (const auto msg = Protocol::DecodeUseEffects(a_data); msg && welcomed && msg->playerId != playerId && !WorldRecord::OldWorld()) {
					WorldObjects::HeardEffects(*msg);
				}
				break;
			case Protocol::MessageType::kUseMarks:
				if (const auto msg = Protocol::DecodeUseMarks(a_data); msg && welcomed && !WorldRecord::OldWorld()) {
					WorldObjects::HeardMarks(*msg);
				}
				break;
			case Protocol::MessageType::kPuzzleWords:
				if (const auto msg = Protocol::DecodePuzzles(a_data); msg && welcomed && !WorldRecord::OldWorld()) {
					PuzzleStates::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kPieceMarks:
				if (const auto msg = Protocol::DecodeUseMarks(a_data); msg && welcomed && !WorldRecord::OldWorld()) {
					WorldObjects::HeardMarks(*msg, true);
				}
				break;
			case Protocol::MessageType::kRemoteQuests:
				if (const auto msg = Protocol::DecodeQuestBatch(a_data); msg && welcomed) {
					QuestSync::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kQuestPlan:
				if (const auto msg = Protocol::DecodeQuestPlan(a_data); msg && welcomed) {
					QuestSync::HeardPlan(*msg);
				}
				break;
			case Protocol::MessageType::kQuestRules:
				if (const auto msg = Protocol::DecodeQuestRules(a_data); msg && welcomed) {
					QuestSync::HeardRules(*msg);
				}
				break;
			case Protocol::MessageType::kSideRows:
				if (const auto msg = Protocol::DecodeSideRows(a_data); msg && welcomed) {
					QuestSync::HeardSideRows(*msg);
				}
				break;
			case Protocol::MessageType::kSides:
				if (const auto msg = Protocol::DecodeSides(a_data); msg && welcomed) {
					QuestSync::HeardSides(*msg);
				}
				break;
			case Protocol::MessageType::kSideAsk:
				if (const auto msg = Protocol::DecodeSideAsk(a_data); msg && welcomed) {
					QuestSync::HeardSideAsk(*msg);
				}
				break;
			case Protocol::MessageType::kFriendRun:
				if (const auto msg = Protocol::DecodeQuestRun(a_data); msg && welcomed) {
					QuestSync::HeardFriendRun(*msg);
				}
				break;
			case Protocol::MessageType::kFriendRunAnswer:
				if (const auto msg = Protocol::DecodeFriendRunAnswer(a_data); msg && welcomed) {
					QuestSync::HeardFriendRunAnswer(*msg);
				}
				break;
			case Protocol::MessageType::kQuestAnswer:
				if (const auto msg = Protocol::DecodeQuestBatch(a_data); msg && welcomed) {
					QuestSync::Answered(*msg);
				}
				break;
			case Protocol::MessageType::kRemoteQuestRun:
				if (const auto msg = Protocol::DecodeQuestRun(a_data); msg && welcomed) {
					QuestSync::HeardRun(*msg);
				}
				break;
			case Protocol::MessageType::kQuestReset:
				if (const auto msg = Protocol::DecodeQuestReset(a_data, true); msg && welcomed) {
					if (msg->playerId != playerId) {
						QuestSync::HostReset(msg->playerId);
						Guards::HostReset();
						QuestRewards::HostReset(msg->playerId);  // ... and the rewards heard from its world before are dropped
					} else {
						WorldObjects::HostReset();
						QuestSync::ResetEchoed();  // our own reset, back from the server after every word it passed on before it
					}
				}
				break;
			case Protocol::MessageType::kRemoteQuestReward:
				if (const auto msg = Protocol::DecodeQuestReward(a_data); msg && welcomed && msg->playerId != playerId) {
					QuestRewards::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kRemoteQuestGifts:
				if (const auto msg = Protocol::DecodeQuestGifts(a_data); msg && welcomed && msg->playerId != playerId) {
					QuestGifts::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kRemoteClock:
				if (const auto msg = Protocol::DecodeClockState(a_data); msg && welcomed) {
					WorldClock::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kRestState:
				if (const auto msg = Protocol::DecodeRestState(a_data); msg && welcomed) {
					Rest::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kRemoteLine:
				if (const auto msg = Protocol::DecodeLine(a_data); msg && welcomed && msg->playerId != playerId) {
					Conversations::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kRemoteChat:
				if (const auto msg = Protocol::DecodeChatLine(a_data); msg && welcomed) {
					const auto name = names.find(msg->playerId);
					Chat::Heard(*msg, name == names.end() ? std::string{} : name->second);
				}
				break;
			case Protocol::MessageType::kChatRefused:
				if (const auto msg = Protocol::DecodeChatRefusal(a_data); msg && welcomed) {
					Chat::Refused(*msg);
				}
				break;
			case Protocol::MessageType::kTalkAnswer:
				if (const auto msg = Protocol::DecodeTalkAnswer(a_data); msg && welcomed) {
					Conversations::Answered(*msg);
				}
				break;
			case Protocol::MessageType::kRemoteLoot:
				if (const auto msg = Protocol::DecodeLootBatch(a_data); msg && welcomed) {
					LootSync::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kLootCaughtUp:
				if (const auto msg = Protocol::DecodeLootCaughtUp(a_data); msg && welcomed) {
					LootSync::CaughtUp(*msg);
				}
				break;
			case Protocol::MessageType::kLootAnswer:
				if (const auto msg = Protocol::DecodeLootBatch(a_data); msg && welcomed) {
					LootSync::Answered(*msg);
				}
				break;
			case Protocol::MessageType::kDropPlaced:
				if (const auto msg = Protocol::DecodeDroppedItem(a_data); msg && welcomed) {
					DropSync::Placed(*msg);
				}
				break;
			case Protocol::MessageType::kDropGone:
				if (const auto msg = Protocol::DecodeDropGone(a_data); msg && welcomed) {
					DropSync::Gone(*msg);
				}
				break;
			case Protocol::MessageType::kDropList:
				if (const auto msg = Protocol::DecodeDropList(a_data); msg && welcomed) {
					DropSync::Listed(*msg);
				}
				break;
			case Protocol::MessageType::kDropBook:
				if (const auto msg = Protocol::DecodeDropBook(a_data); msg && welcomed) {
					DropSync::Book(msg->id);
					Pickups::Book(msg->id);
				}
				break;
			case Protocol::MessageType::kDropsSaved:
				if (const auto msg = Protocol::DecodeDropsSaved(a_data); msg && welcomed) {
					DropSync::Saved(*msg);
				}
				break;
			case Protocol::MessageType::kDropsLent:
				if (const auto msg = Protocol::DecodeDropList(a_data); msg && welcomed) {
					DropSync::Lent(*msg);
				}
				break;
			case Protocol::MessageType::kDropYours:
				if (const auto msg = Protocol::DecodeDroppedItem(a_data); msg && welcomed) {
					DropSync::Yours(*msg);
				}
				break;
			case Protocol::MessageType::kRemoteFace:
				if (const auto msg = Protocol::DecodeRemoteFace(a_data); msg && msg->playerId != playerId) {
					RemotePlayers::Faced(msg->playerId, msg->face);
				}
				break;
			case Protocol::MessageType::kModLook:
				if (const auto msg = Protocol::DecodeModLookPart(a_data); msg && msg->player != playerId) {
					RemotePlayers::ModLooked(*msg);
				}
				break;
			case Protocol::MessageType::kRemoteStatus:
				if (const auto msg = Protocol::DecodeRemoteStatus(a_data); msg && msg->playerId != playerId) {
					Party::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kMapMarkers:
				if (const auto msg = Protocol::DecodeMapMarkers(a_data); msg && msg->finder != playerId) {
					MapShare::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kTrip:
				if (const auto msg = Protocol::DecodeTrip(a_data); msg && msg->traveller != playerId) {
					TravelTogether::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kBring:
				if (const auto msg = Protocol::DecodeBring(a_data); msg && msg->from != playerId) {
					Bring::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kPing:
				if (const auto msg = Protocol::DecodePing(a_data); msg && names.contains(msg->playerId)) {
					Pings::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kPingWord:
				if (const auto msg = Protocol::DecodePingWord(a_data); msg) {
					// An answer to a ping comes to who gave it too, and may be to ours.
					const auto here = [&](std::uint32_t a_id) { return a_id == playerId || names.contains(a_id); };
					if (msg->word == Protocol::PingWord::kPassedOn ? msg->playerId == 0 : msg->about != 0 ? here(msg->playerId) && here(msg->about) : names.contains(msg->playerId)) {
						Pings::Heard(*msg);
					}
				}
				break;
			case Protocol::MessageType::kWaypoint:
				if (const auto msg = Protocol::DecodeWaypoint(a_data); msg && names.contains(msg->playerId)) {
					Pings::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kRemoteActions:
				if (const auto msg = Protocol::DecodeRemoteActions(a_data); msg && msg->playerId != playerId) {
					RemotePlayers::Acted(msg->playerId, msg->actions);
				}
				break;
			case Protocol::MessageType::kNpcOwners:
				if (const auto msg = Protocol::DecodeNpcOwners(a_data)) {
					NpcSync::Owners(*msg);
				}
				break;
			case Protocol::MessageType::kNpcMades:
				if (const auto msg = Protocol::DecodeNpcMades(a_data); msg && msg->sender != playerId) {
					NpcSync::Mades(*msg);
				}
				break;
			case Protocol::MessageType::kNpcMadeAnswers:
				if (const auto msg = Protocol::DecodeNpcMadeAnswers(a_data)) {
					NpcSync::MadeAnswers(*msg);
				}
				break;
			case Protocol::MessageType::kNpcStates:
				if (const auto msg = Protocol::DecodeNpcStates(a_data); msg && msg->runner != playerId) {
					NpcSync::States(*msg);
				}
				break;
			case Protocol::MessageType::kNpcActions:
				if (const auto msg = Protocol::DecodeNpcActions(a_data); msg && msg->runner != playerId) {
					NpcSync::Actions(*msg);
				}
				break;
			case Protocol::MessageType::kNpcGear:
				if (const auto msg = Protocol::DecodeNpcGear(a_data); msg && msg->runner != playerId) {
					NpcSync::Gear(*msg);
				}
				break;
			case Protocol::MessageType::kNpcHits:
				if (const auto msg = Protocol::DecodeNpcHits(a_data); msg && msg->hitter != playerId) {
					NpcSync::Hits(*msg);
				}
				break;
			case Protocol::MessageType::kNpcHitAnswers:
				if (const auto msg = Protocol::DecodeNpcHitAnswers(a_data)) {
					NpcSync::HitAnswers(*msg);
				}
				break;
			case Protocol::MessageType::kNpcHealths:
				if (const auto msg = Protocol::DecodeNpcHealths(a_data); msg && msg->runner != playerId) {
					NpcSync::Healths(*msg);
				}
				break;
			case Protocol::MessageType::kNpcDeaths:
				if (const auto msg = Protocol::DecodeNpcDeaths(a_data); msg && msg->runner != playerId) {
					NpcSync::Deaths(*msg);
				}
				break;
			case Protocol::MessageType::kRides:
				if (const auto msg = Protocol::DecodeRides(a_data); msg && msg->sender != playerId) {
					Riding::Rides(*msg);
				}
				break;
			case Protocol::MessageType::kSits:
				if (const auto msg = Protocol::DecodeSits(a_data); msg && msg->sender != playerId) {
					Furniture::Sits(*msg);
				}
				break;
			case Protocol::MessageType::kObjectHolds:
				if (const auto msg = Protocol::DecodeObjectHolds(a_data); msg && msg->sender != playerId) {
					LooseObjects::Holds(*msg);
				}
				break;
			case Protocol::MessageType::kObjectRests:
				if (const auto msg = Protocol::DecodeObjectRests(a_data); msg && (msg->sender == 0 || msg->sender != playerId)) {
					LooseObjects::Rests(*msg);
				}
				break;
			case Protocol::MessageType::kBodies:
				if (const auto msg = Protocol::DecodeBodies(a_data); msg && (msg->sender == 0 || msg->sender != playerId)) {
					Bodies::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kShots:
				if (const auto msg = Protocol::DecodeShots(a_data); msg && msg->sender != playerId) {
					Shots::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kPairs:
				if (const auto msg = Protocol::DecodePairs(a_data); msg && msg->sender != playerId) {
					Pairs::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kNpcEffects:
				if (const auto msg = Protocol::DecodeNpcEffects(a_data)) {
					Effects::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kMadeEffects:
				if (const auto msg = Protocol::DecodeMadeEffects(a_data)) {
					Effects::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kNpcUp:
				if (const auto msg = Protocol::DecodeNpcUp(a_data)) {
					NpcSync::Raised(*msg);
				}
				break;
			case Protocol::MessageType::kNpcChanged:
				if (const auto msg = Protocol::DecodeNpcChanged(a_data)) {
					Changes::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kNpcMinds:
				if (const auto msg = Protocol::DecodeNpcMinds(a_data)) {
					Minds::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kDragonAttacks:
				if (const auto msg = Protocol::DecodeDragonAttacks(a_data)) {
					Dragons::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kDragonStandDown:
				if (const auto msg = Protocol::DecodeDragonStandDown(a_data)) {
					Dragons::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kDragonWait:
				if (const auto msg = Protocol::DecodeDragonWait(a_data)) {
					Dragons::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kDragonsUp:
				if (const auto msg = Protocol::DecodeDragonsUp(a_data)) {
					Dragons::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kLooks:
				if (const auto msg = Protocol::DecodeLooks(a_data); msg && msg->sender != playerId) {
					Effects::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kRoom:
				if (auto msg = Protocol::DecodeRoom(a_data)) {
					for (auto& member : msg->members) {
						member.name = Name::Shown(member.name, member.playerId);  // as at kPlayerJoined
					}
					NewGame::HeardRoom(*msg);
				}
				break;
			case Protocol::MessageType::kRoomStart:
				if (const auto msg = Protocol::DecodeRoomStart(a_data)) {
					NewGame::HeardStart(*msg);
				}
				break;
			case Protocol::MessageType::kApart:
				if (const auto msg = Protocol::DecodeApart(a_data)) {
					HeardApart(*msg);
				}
				break;
			case Protocol::MessageType::kOpening:
				if (const auto msg = Protocol::DecodeOpeningPart(a_data); msg && msg->playerId != playerId && door.Shut() && names.contains(msg->playerId)) {
					if (const auto news = OpeningGhosts::Heard(*msg); !news.empty()) {
						Notice(Text::Format(news, { { "name", names[msg->playerId] } }));
					}
				}
				break;
			case Protocol::MessageType::kPlayerHits:
				if (const auto msg = Protocol::DecodePlayerHits(a_data); msg && msg->sender != playerId) {
					PlayerHits::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kSkillShare:
				if (const auto msg = Protocol::DecodeSkillShare(a_data); msg && msg->player != playerId) {
					SkillXp::Heard(*msg);
				}
				break;

			case Protocol::MessageType::kHealsRestored:
				if (const auto msg = Protocol::DecodeHealsRestored(a_data); msg && msg->sender != playerId) {
					PlayerHits::Heard(*msg);
				}
				break;

			case Protocol::MessageType::kHover:
				if (const auto msg = Protocol::DecodeHover(a_data)) {
					Beasts::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kNpcRace:
				if (const auto msg = Protocol::DecodeNpcRace(a_data); msg && msg->player != playerId) {
					Beasts::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kScene:
				if (const auto msg = Protocol::DecodeScene(a_data)) {
					Scenes::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kNpcGuard:
				if (const auto msg = Protocol::DecodeNpcGuard(a_data)) {
					Guards::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kFollowerOwners:
				if (const auto msg = Protocol::DecodeFollowerOwners(a_data); msg && welcomed) {
					Followers::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kHorseOwners:
				if (const auto msg = Protocol::DecodeHorseOwners(a_data); msg && welcomed) {
					Horses::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kHorseAnswer:
				if (const auto msg = Protocol::DecodeHorseAnswer(a_data); msg && welcomed) {
					Horses::Answered(*msg);
				}
				break;
			case Protocol::MessageType::kAllies:
				if (const auto msg = Protocol::DecodeAllies(a_data); msg && msg->player != playerId) {
					Allies::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kSlowTimes:
				if (const auto msg = Protocol::DecodeSlowTime(a_data); msg && msg->player != playerId) {
					Effects::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kSessionLevel:
				if (const auto msg = Protocol::DecodeSessionLevel(a_data); msg && welcomed) {
					SharedRolls::Level(*msg);
				}
				break;
			case Protocol::MessageType::kZoneLevels:
				if (const auto msg = Protocol::DecodeZoneLevels(a_data); msg && welcomed) {
					SharedRolls::Zones(*msg);
				}
				break;
			case Protocol::MessageType::kSessionRolls:
				if (const auto msg = Protocol::DecodeRolls(a_data); msg && welcomed) {
					SharedRolls::Rolls(*msg);
					NpcSync::NextLives();  // before any word that follows is read as the old one's
				}
				break;
			case Protocol::MessageType::kDowned:
				if (const auto msg = Protocol::DecodeDowned(a_data); msg && msg->player != playerId) {
					Downed::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kGroupDown:
				if (const auto msg = Protocol::DecodeGroupDown(a_data); msg && msg->kind == Protocol::GroupDown::kStart) {
					Downed::StartAgain(*msg);
				}
				break;
			case Protocol::MessageType::kRemoteCrimeNews:
				if (const auto msg = Protocol::DecodeCrimeNews(a_data); msg && msg->player != playerId) {
					Crime::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kHelpUp:
				if (const auto msg = Protocol::DecodeHelpUp(a_data); msg && msg->player != playerId) {
					Downed::HelpedBy(msg->player);
				}
				break;
			case Protocol::MessageType::kNpcReactions:
				if (const auto msg = Protocol::DecodeNpcReactions(a_data); msg && msg->player != playerId) {
					Reactions::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kSneakSelf:
				if (const auto msg = Protocol::DecodeSneakSelf(a_data)) {
					Sneaking::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kSneakSeen:
				if (const auto msg = Protocol::DecodeSneakSeen(a_data)) {
					Sneaking::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kKnocks:
				if (const auto msg = Protocol::DecodeKnocks(a_data); msg && msg->sender != playerId) {
					Knocks::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kRemoteWeatherAsk:
				if (const auto msg = Protocol::DecodeWeatherAsk(a_data); msg && welcomed) {
					WorldClock::HeardAsk(*msg);
				}
				break;
			case Protocol::MessageType::kRemotePickups:
				if (const auto msg = Protocol::DecodePickupBatch(a_data); msg && welcomed) {
					Pickups::Heard(*msg);
				}
				break;
			case Protocol::MessageType::kRemoteTraps:
				if (const auto msg = Protocol::DecodeTrapBatch(a_data); msg && welcomed) {
					Traps::Heard(*msg);  // held back there too
				}
				break;
			case Protocol::MessageType::kRemoteAltars:
				if (const auto msg = Protocol::DecodeAltarBatch(a_data); msg && welcomed) {
					Altars::Heard(*msg);  // ... and there
				}
				break;
			case Protocol::MessageType::kHeartbeatAck:
				if (const auto msg = Protocol::DecodeHeartbeat(a_data)) {
					if (const auto it = beats.find(msg->token); it != beats.end()) {
						rttMs = std::chrono::duration<float, std::milli>(Clock::now() - it->second).count();
						beats.erase(it);
					}
				}
				break;
			default:
				break;
			}
		}

		// Whether or not we are apart: they are the session's, and who joins the waiting room is asked about too.
		void SayRules()
		{
			// Hosting: the rules, at the welcome and as the host changes them in the menu.
			if (role == Role::kHost) {
				if (const auto rules = Settings::RulesOf(Config::Get()); rules != saidRules) {
					saidRules = rules;
					Send(Protocol::Encode(rules), true);
				}
				if (const auto rule = Config::Get().houseDefault; rule != saidHouses) {
					saidHouses = rule;
					Send(Protocol::Encode(Protocol::HouseDefault{ rule }), true);
				}
				if (const auto ask = askOverride.value_or(Config::Get().askBeforeJoin); ask != saidAsk) {
					saidAsk = ask;
					Send(Protocol::Encode(Protocol::JoinRule{ ask }), true);
				}
			}
		}

		void SendOurs(Clock::time_point a_now)
		{
			if (const auto claim = Houses::News(Config::Get().houses)) {
				Send(Protocol::Encode(*claim), true);
			}
			if (const auto chests = HouseChests::News()) {
				Send(Protocol::Encode(*chests), true);
			}
			if (a_now >= nextState) {
				// From the time the last was due, not when the tick came (about every 16 ms): 20 a second, not 15. One
				// that fell far behind (a stall) starts over from now rather than sending a burst.
				nextState = a_now - nextState < STATE_EVERY ? nextState + STATE_EVERY : a_now + STATE_EVERY;
				if (auto state = LocalPlayer::Read()) {
					state->sequence = ++sequence;
					state->sentMs = Protocol::SentMs(a_now);
					Send(Protocol::Encode(*state), false);
					++statesSent;
				}
			}
			if (a_now >= nextHands) {
				nextHands = a_now + HANDS_EVERY;
				if (const auto hands = LocalPlayer::Hands(); hands && sentLooks &&
					*hands != Gear::Hands{ sentLooks->right, sentLooks->left, sentLooks->ammo, sentLooks->voice, sentLooks->unnamed }) {
					nextLooks = a_now;
				}
				// With friendly fire on or in a duel, what our blows do goes with them: a friend's game reckons one on its player by it.
				if (const auto blows = Duels::Any() ? PlayerHits::OurBlows() : std::nullopt; blows && blows != sentBlows) {
					Send(Protocol::Encode(*blows), true);
					sentBlows = blows;
				}
			}
			if (a_now >= nextLooks) {
				nextLooks = a_now + LOOKS_EVERY;
				if (const auto looks = LocalPlayer::Looks(); looks && looks != sentLooks) {
					Send(Protocol::Encode(*looks), true);
					// Said when the body or the armor changed; a hand's change (many a fight) is counted only.
					const bool body = !sentLooks || sentLooks->race != looks->race || sentLooks->female != looks->female || sentLooks->worn != looks->worn;
					sentLooks = looks;
					++looksSent;
					if (body) {
						logs::info("Session: sent our looks (race {:08X}, {}, {} worn items)", looks->race, looks->female ? "female" : "male", looks->worn.size());
					}
				}
			}
			// Our face, on its own timer (a change of hands starts the looks early, never this): the first of the session at
			// once, a change once two reads a second apart agree, and nothing while a face editor is open, then the face as
			// it was left once it closes (FaceRules::Settle).
			if (a_now >= nextFace) {
				nextFace = a_now + FACE_EVERY;
				// A beast has none (its race draws no head of face parts): the others keep the one we have as a person.
				if (const auto read = LocalPlayer::HasFace() ? Face::Read() : std::nullopt) {
					const bool editing = Face::Editing();
					if (editing && !faceSettle.Editing()) {
						logs::info("Session: {}: our face is sent when it closes", Face::FaceEditorOpen() ? std::string{ "a face editor is open" } : "a menu that pauses the game is open (" + LocalPlayer::OpenMenus() + ")");
					}
					ReadModLooks(editing);
					if (const auto face = faceSettle.Next(*read, sentFace, editing)) {
						Send(Protocol::Encode(*face), true);
						sentFace = face;
						++facesSent;
						Face::Sent(*face);  // which says it in the log
					}
				}
			}
			for (auto& out : WornShapes::TakeOut()) {
				modLooksOut.Put(out.player, out.kind, std::move(out.bytes));
			}
			while (!modLooksOut.Empty() && modLooksPace.Take(a_now)) {
				Send(Protocol::Encode(*modLooksOut.Next()), true);
			}
			// What our player did since the last tick: reliable, in order, so a swing is never played without its end.
			for (auto actions = PlayerActions::Take(); !actions.empty(); actions = PlayerActions::Take()) {
				actionsSent += actions.size();
				Send(Protocol::Encode(Protocol::PlayerActions{ std::move(actions) }), true);
			}
		}

		void Beat(Clock::time_point a_now)
		{
			if (a_now >= nextBeat) {
				nextBeat = a_now + BEAT_EVERY;
				const auto token = ++beatToken;
				beats[token] = a_now;
				if (beats.size() > 16) {
					beats.erase(beats.begin());
				}
				Send(Protocol::Encode(Protocol::Heartbeat{ token }, Protocol::MessageType::kHeartbeat), false);
			}
		}

		void EndNow(std::string_view a_why, bool a_intoLobby = false);

		// The join Steam asked for: an invite or Join Game while running, a steam://joinlobby address, or the lobby on the
		// command line this game was started with.
		void LookForJoin()
		{
			if (!Config::Get().steam || !Steam::Available()) {
				return;
			}
			if (!std::exchange(launchChecked, true)) {
				if (const auto lobby = LaunchArgs::Lobby(::GetCommandLineA())) {
					logs::info("Session: the game was started from a friend's invite: joining their lobby");
					Steam::Join(*lobby);
				}
			}
			if (Steam::TakeAskedAgain()) {
				Tell(Text::Note{ "notice.steam_back" });
			}
			if (const auto refusal = Steam::TakeLobbyRefusal()) {
				Menu::SteamAnswered();
				Tell(Text::Note{ *refusal == Steam::LobbyRefusal::kFull ? "notice.lobby_full" : "notice.no_answer" });
			}
			const auto asked = Steam::TakeJoinTarget();
			if (!asked) {
				return;
			}
			if (role == Role::kHost) {
				logs::info("Session: a join was asked for while we host; ignored");
				return;
			}
			if (role == Role::kFriend) {
				keeper.Stop();
				EndNow("joining another host", true);
			}
			Join(*asked);
		}

		// Out of the session, or of a connection that never got in one. Whether it is tried again is the caller's word (keeper).
		// a_intoLobby: for a friend's lobby just entered, which is not left with it.
		void EndNow(std::string_view a_why, bool a_intoLobby)
		{
			if (role == Role::kNone) {
				return;
			}
			const auto was = role;
			client.reset();  // its destructor says goodbye and ends its thread
			if (server) {
				server->Stop();
				server.reset();
			}
			if (Config::Get().steam && Steam::Available()) {
				if (was == Role::kHost) {
					Steam::StopHosting();
				} else if (!a_intoLobby) {
					Steam::Leave();
				}
			}
			GameThread::Part("OpeningGhosts::Clear", [] { OpeningGhosts::Clear(); });
			if (!door.Shut()) {
				LeaveWorld(true);
			}
			GameThread::Part("NewGame::Clear", [] { NewGame::Clear(); });  // the waiting room forgotten; an opening goes on
			GameThread::Part("Chat::Clear", [] { Chat::Clear(); });  // its lines and who is muted are kept for the same session
			GameThread::Part("HostRules::Clear", [] { HostRules::Clear(); });
			GameThread::Part("Houses::Clear", [] { Houses::Clear(); });
			GameThread::Part("SharedRolls::Busy", [] { SharedRolls::Busy(false); });
			Reset();
			askOverride.reset();
			role = Role::kNone;
			lastEnd = std::string{ a_why };
			logs::info("Session: left ({})", a_why);
		}

		// The connection to the host ended, or none came: whether it is tried again, and what the player is told.
		void Ended(bool a_hostClosed)
		{
			using ReconnectRules::End;
			const bool hosted = role == Role::kHost;
			const bool told = turnedAway;
			const bool wasIn = welcomed;
			const bool asked = waiting;
			const bool trying = keeper.Trying();
			// Connected and said hello, and no word back (no welcome, no refusal): the host took the connection and never
			// answered, which is not "could not be reached".
			const bool silent = helloSaid && !wasIn && !told;
			const auto ownGame = wasIn ? NewGame::LostNote() : Text::Note{};  // before EndNow forgets the room
			const bool broke = server && server->Broke();  // told apart before it goes: it says so before it closes our connection
			if (silent) {
				logs::warn("Session: the host took our connection and our hello, and never answered (no welcome, no refusal)");
			}
			KeepLobby();
			EndNow(told ? "turned away" : wasIn ? "the connection ended" : "could not get in");
			const auto end = ReconnectRules::HowEnded(hosted, told, a_hostClosed, wasIn, asked);
			if (keeper.Ended(end, LocalPlayer::InWorld(), Clock::now())) {
				if (!trying) {
					logs::info("Session: trying to get back in every {} s, for {} min", ReconnectRules::DELAY.count(), ReconnectRules::WITHIN.count());
					Tell(Text::Note{ wasIn ? "notice.lost_trying" : "notice.not_in_trying" });
				}
			} else if (!told) {
				Tell(broke ? Text::Note{ "notice.server_broke" } :
				     !ownGame.Empty() ? ownGame :
				                        Text::Note{ end == End::kHostClosed ? "notice.host_closed" : wasIn ? "notice.lost" : silent ? "notice.no_welcome" : "notice.not_in" });
			}
		}

		// One message under its guard. False: the session can't go on without it and is ended, the rest that came with it unread.
		template <class F>
		bool Heard(F&& a_read, std::uint32_t a_kind, bool a_vital)
		{
			switch (GameThread::Message(a_kind, a_vital, std::forward<F>(a_read))) {
			case GameThread::Heard::kEnds:
				Session::BrokeDown();
				return false;
			case GameThread::Heard::kFirstSkipped:
				Tell(Text::Note{ "notice.skipped" });
				return true;
			default:
				return true;
			}
		}

		// What came since the last frame, each message under its own guard: a frame's messages are handed over once, so one that
		// fails must not take the others with it, the word that the connection ended among them. False: the session is over, and
		// nothing more of this frame is its.
		bool Read()
		{
			for (auto& event : client->Poll()) {
				switch (event.type) {
				case ClientConnection::Event::Type::kConnected:
					if (Heard([&] { SayHello(); helloSaid = true; }, 0, true)) {  // no kind of message: the connection itself
						break;
					}
					return false;
				case ClientConnection::Event::Type::kPacket:
					if (!Heard([&] { Handle(event.data); }, event.data.empty() ? 0u : event.data.front(), Vital(event.data))) {
						return false;
					}
					if (std::exchange(otherSession, false)) {
						EndNow("another session than the one that was lost");
						Tell(Text::Note{ "notice.other_session" });
						return false;
					}
					break;
				case ClientConnection::Event::Type::kDisconnected:
					logs::info("Session: the connection to the {} ended", role == Role::kHost ? "session server" : "host");
					Ended(event.hostClosed);
					return false;
				}
			}
			return true;
		}

		// Our world by itself: no session, not let in yet, or our own opening.
		void AloneInOurWorld()
		{
			GameThread::Part("PuzzleStates::Alone", [&] { PuzzleStates::Alone(); });
			GameThread::Part("WorldObjects::Alone", [&] { WorldObjects::Alone(); });
			GameThread::Part("Traps::Alone", [&] { Traps::Alone(); });
			GameThread::Part("Altars::Alone", [&] { Altars::Alone(); });
			GameThread::Part("Held::Alone", [&] { Held::Alone(); });
			GameThread::Part("QuestSync::Alone", [&] { QuestSync::Alone(); });
		}

		void TryAgain()
		{
			using ReconnectRules::Do;
			switch (keeper.Step(Clock::now(), LocalPlayer::InWorld(), client != nullptr, target.host && Steam::LinkDown())) {
			case Do::kTry:
				logs::info("Session: another try to get back in");
				Connect();
				if (target.host) {
					Steam::Rejoin(target.host, target.lobby);
				}
				break;
			case Do::kSaySteam:
				logs::info("Session: our Steam has no connection to its servers: waiting for it before the next try");
				Tell(Text::Note{ "notice.steam_down" });
				break;
			case Do::kSaySteamBack:
				logs::info("Session: our Steam is connected again: going on trying");
				Tell(Text::Note{ "notice.steam_back" });
				break;
			case Do::kGiveUp:
				logs::info("Session: not back in after {} min: no more tries", ReconnectRules::WITHIN.count());
				Tell(Text::Note{ "notice.gave_up" });
				break;
			case Do::kNothing:
				break;
			}
		}
	}

	bool HostHere(bool a_on)
	{
		if (role == Role::kHost) {
			return false;
		}
		hostHere = a_on;
		return true;
	}

	bool Host(std::string& a_why)
	{
		if (keeper.Trying()) {
			Leave("hosting instead");
		}
		if (role != Role::kNone) {
			a_why = "already in a session";
			return false;
		}
		const auto& config = Config::Get();
		const bool  steam = config.steam && config.transport != "enet" && !hostHere;
		if (steam && !Steam::Available()) {
			a_why = "Steam is not available: " + Steam::Unavailable();
			Tell(Text::Note{ Steam::SecondGame() ? "notice.second_game" : "menu.no_steam" });
			return false;
		}
		if (config.passwordLost) {  // never open to everyone in its place
			a_why = "the saved password can't be read on this PC";
			Tell(Text::Note{ "notice.password_lost" });
			return false;
		}
		// New for each time we host, and kept while we do.
		hostToken.assign(Protocol::CHALLENGE_PROOF_SIZE, 0);
		if (!JoinProof::Random(hostToken)) {
			a_why = "Windows gave no random numbers";
			return false;
		}
		Server::Options options{
			.port = config.port,
			.maxPlayers = config.maxPlayers,
			.password = config.password,
			.rules = { config.catchUpXp, config.shareCombatXp },
			.houses = config.houseDefault,
			.udpLoopbackOnly = steam || hostHere,  // friends come through Steam; the port takes only this game's own connection
			.hostIdentity = Identity::Get(),
			.hostToken = hostToken,
			.askToJoin = config.askBeforeJoin,  // from the start: a friend can be here before our own game is in
			.npcLevel = SessionLevel::Parse(config.npcLevel).value_or(Protocol::NpcLevelRule::kAverage),
		};
		if (const auto folder = Identity::DataFolder()) {
			options.banFile = *folder / (hostHere ? "SkyrimCoop_bans_here.txt" : "SkyrimCoop_bans.txt");
		}
		std::vector<std::unique_ptr<ServerTransport>> extra;
		if (steam) {
			extra.push_back(std::make_unique<SteamServerTransport>(Protocol::Seats(config.maxPlayers)));
		}
		server = std::make_unique<Server>([](std::string_view a_line) { logs::info("Server: {}", a_line); });
		if (!server->Start(options, std::move(extra))) {
			server.reset();
			a_why = std::format("the session server could not start (UDP port {} in use?)", config.port);
			Tell(Text::Note{ "notice.port", { { "port", config.port } } });
			return false;
		}
		if (steam) {
			Steam::StartHosting(Protocol::Seats(config.maxPlayers));
		}
		Reset();
		problem = {};
		role = Role::kHost;
		client = std::make_unique<NetClient>();
		client->Connect("127.0.0.1", config.port);
		joinedAt = Clock::now();
		logs::info("Session: hosting ({}, up to {} players)", steam ? "friends join through Steam" : hostHere ? "this PC alone" : "direct UDP", config.maxPlayers);
		return true;
	}

	bool JoinAddress(const std::string& a_address)
	{
		if (keeper.Trying()) {
			Leave("joining an address instead");
		}
		if (role != Role::kNone) {
			return false;
		}
		keeper.Join();
		target = { .address = a_address };
		problem = {};
		Connect();
		logs::info("Session: joining an address over UDP");
		return true;
	}

	void PasswordChanged()
	{
		if (server) {
			server->SetPassword(Config::Saved().password);
		}
	}

	void Leave(std::string_view a_why)
	{
		if (keeper.Trying()) {
			logs::info("Session: no more tries to get back in ({})", a_why);
			problem = {};
		}
		keeper.Stop();
		EndNow(a_why);
	}

	void BrokeDown()
	{
		if (!Active()) {
			return;  // no session to end: it was said, and the rest goes on
		}
		logs::error("Session: ended, as it can't go on with what failed (said above)");
		Leave("a part of it failed");
		Tell(Text::Note{ "notice.broke" });
	}

	void Quit()
	{
		keeper.Stop();  // or Active() stays true, and the player's own settings are not put back
		if (Config::Get().steam && Steam::Available()) {  // also a room entered with no session yet
			if (role == Role::kHost) {
				Steam::StopHosting();
			} else {
				Steam::Leave();
			}
		}
		if (role == Role::kNone) {
			return;
		}
		// The goodbyes wait for threads (a name being looked up, a transport that does not answer), so they are said on a
		// thread of their own, and the game is held up for no longer than this: what is not done by then ends with the
		// process.
		constexpr auto GOODBYE = 1s;  // NetClient gives its own 300 ms
		std::promise<void> said;
		const auto         done = said.get_future();
		std::thread([ours = std::move(client), theirs = std::move(server), said = std::move(said)]() mutable {
			ours.reset();  // its destructor says goodbye and ends its thread
			if (theirs) {
				theirs->Stop();
				theirs.reset();
			}
			said.set_value();
		}).detach();
		const bool ended = done.wait_for(GOODBYE) == std::future_status::ready;
		role = Role::kNone;
		logs::info("Session: ended, the game quits{}", ended ? "" : " (its goodbyes took too long: not waited for)");
	}

	void WorldGone(std::string_view a_why)
	{
		if (keeper.WorldGone()) {
			logs::info("Session: no more tries to get back in ({})", a_why);
			EndNow(a_why);  // a try under way, if there is one
			Tell(Text::Note{ "notice.world_gone" });
		}
	}

	void Frame()
	{
		CrashWatch::SetSession(role == Role::kHost ? CrashReport::Session::kHosting : role == Role::kFriend ? CrashReport::Session::kJoined : CrashReport::Session::kNone,
			welcomed ? static_cast<std::uint32_t>(names.size() + 1) : 0);
		GameThread::Part("Session::LookForJoin", [&] { LookForJoin(); });
		GameThread::Part("SharedRolls::Busy", [&] { SharedRolls::Busy(role != Role::kNone); });
		GameThread::Part("SharedRolls::Tend", [&] { SharedRolls::Tend(); });  // in a session or not: what one left harder is put back after it
		GameThread::Part("Houses::Look", [&] { Houses::Look(); });  // before anything is said or asked of this world
		GameThread::Part("LootSync::Alone", [&] { LootSync::Alone(); });
		GameThread::Part("HouseChests::Frame", [&] { HouseChests::Frame(); });
		GameThread::Part("Trade::Frame", [&] { Trade::Frame(welcomed && !door.Shut()); });  // in a session or not: what is in its window comes back
		GameThread::Part("DropSync::Idle", [&] { DropSync::Idle(); });  // in a session or not: copies on their way out, our items back after one
		GameThread::Part("WorldRecord::Tick", [&] { WorldRecord::Tick(); });
		GameThread::Part("Apocrypha::Frame", [&] { Apocrypha::Frame(welcomed && !door.Shut()); });
		GameThread::Part("OutOfSight::Frame", [&] { OutOfSight::Frame(); });  // 3D made anew since the last frame
		GameThread::Part("Crossings::Frame", [&] { Crossings::Frame(); });  // the way home is there alone too
		GameThread::Part("Horses::Tick", [&] { Horses::Tick(); });
		GameThread::Part("Session::TryAgain", [&] { TryAgain(); });
		if (dropsKept && !client && !keeper.Trying()) {
			dropsKept = false;
			leftSession = 0;
			GameThread::Part("DropSync::Forget", [&] { DropSync::Forget(); });
			GameThread::Part("Pickups::Forget", [&] { Pickups::Forget(); });
		}
		GameThread::Part("Pickups::Idle", [&] { Pickups::Idle(); });
		if (Config::Get().host && !autoHosted && role == Role::kNone && !keeper.Trying() && LocalPlayer::InWorld()) {
			autoHosted = true;
			GameThread::Part("Session::Host", [&] {
				std::string why;
				if (!Host(why)) {
					logs::warn("Session: bHost is set but hosting failed: {}", why);
				}
			});
		}
		bool opening = false;
		GameThread::Part("NewGame::Look", [&] { opening = NewGame::Look(); });  // in a session or not
		if (!client) {
			AloneInOurWorld();  // the world's record is kept outside a session too
			GameThread::Part("Downed::Frame", [&] { Downed::Frame(0, {}); });  // no friends: our flag off, or a down that began in a session goes on its clock
			return;
		}
		if (server && server->Broke()) {
			GameThread::SessionPart("Session::Ended", [&] { Ended(true); });  // why is in the log, from the server
			return;
		}
		if (welcomed) {
			GameThread::SessionPart("Session::WatchOpening", [&] { WatchOpening(opening); });  // before anything of this frame is said or heard
		}
		bool over = true;  // also when the end of the connection fails half way
		GameThread::SessionPart("Session::Poll", [&] { over = !Read(); });
		if (over) {
			return;
		}
		GameThread::SessionPart("Session::AnswerChallenge", [&] { AnswerChallenge(); });
		if (!welcomed || door.Shut()) {
			AloneInOurWorld();  // not let in yet, or in our own opening
		}
		if (welcomed) {
			GameThread::SessionPart("Session::Beat", [&] { Beat(Clock::now()); });
			GameThread::SessionPart("Session::SayRules", [&] { SayRules(); });
			GameThread::SessionPart("Chat::Frame", [&] { Chat::Frame(Send); });
			GameThread::SessionPart("Session::SayName", [&] { SayName(Clock::now()); });
			GameThread::SessionPart("NewGame::Frame", [&] { NewGame::Frame(Send); });
		}
		if (welcomed && door.Shut()) {
			GameThread::SessionPart("OpeningGhosts::Frame", [&] { OpeningGhosts::Frame(Send, SayModLooksThere); });
		}
		if (welcomed && !door.Shut()) {
			GameThread::SessionPart("PlayerActions::Sample", [&] { PlayerActions::Sample(); });  // what the game shows our player doing, for the rig (dev `actions` seen=)
			GameThread::SessionPart("Water::Sample", [&] { Water::Sample(); });  // our player in and out of the water, for the rig (dev `swim`)
			GameThread::SessionPart("Session::SendOurs", [&] { SendOurs(Clock::now()); });
			GameThread::SessionPart("WorldRecord::Frame", [&] { WorldRecord::Frame(SendSafe); });
			GameThread::SessionPart("WorldObjects::Frame", [&] { WorldObjects::Frame(SendSafe); });
			GameThread::SessionPart("PuzzleStates::Frame", [&] { PuzzleStates::Frame(SendSafe); });
			GameThread::SessionPart("QuestSync::Frame", [&] { QuestSync::Frame(SendSafe); });
			GameThread::SessionPart("QuestGifts::Frame", [&] { QuestGifts::Frame(SendSafe); });  // after the quests: a stage made comes first
			GameThread::SessionPart("QuestRewards::Frame", [&] { QuestRewards::Frame(SendSafe); });  // after the quests: a reward goes after its stage
			GameThread::SessionPart("Rest::Frame", [&] { Rest::Frame(RemotePlayers::Count(), SendSafe); });  // before the clock, which does as it found
			GameThread::SessionPart("WorldClock::Frame", [&] { WorldClock::Frame(SendSafe); });
			GameThread::SessionPart("Conversations::Frame", [&] { Conversations::Frame(SendSafe); });
			GameThread::SessionPart("LootSync::Frame", [&] { LootSync::Frame(SendSafe); });
			GameThread::SessionPart("DropSync::Frame", [&] { DropSync::Frame(SendSafe); });
			GameThread::SessionPart("SharedRolls::Frame", [&] { SharedRolls::Frame(SendSafe); });
			GameThread::SessionPart("Changes::Frame", [&] { Changes::Frame(Send); });
			GameThread::SessionPart("Followers::Frame", [&] { Followers::Frame(Send); });  // before the claims: whose each is
			GameThread::SessionPart("Horses::Frame", [&] { Horses::Frame(Send); });
			GameThread::SessionPart("NpcSync::Frame", [&] { NpcSync::Frame(Send); });
			GameThread::SessionPart("Fights::Frame", [&] { Fights::Frame(); });  // after the NPCs that changed hands
			GameThread::SessionPart("HitWord::Frame", [&] { HitWord::Frame(); });
			GameThread::SessionPart("Bosses::Frame", [&] { Bosses::Frame(); });
			GameThread::SessionPart("Crime::Frame", [&] { Crime::Frame(Send); });
			GameThread::SessionPart("Riding::Frame", [&] { Riding::Frame(Send); });
			GameThread::SessionPart("Furniture::Frame", [&] { Furniture::Frame(Send); });
			GameThread::SessionPart("Shots::Frame", [&] { Shots::Frame(Send); });
			GameThread::SessionPart("Pairs::Frame", [&] { Pairs::Frame(Send); });
			GameThread::SessionPart("Effects::Frame", [&] { Effects::Frame(Send); });
			GameThread::SessionPart("Allies::Frame", [&] { Allies::Frame(Send); });
			GameThread::SessionPart("Beasts::Frame", [&] { Beasts::Frame(Send); });
			GameThread::SessionPart("Scenes::Frame", [&] { Scenes::Frame(Send); });  // after the NPCs that changed hands
			GameThread::SessionPart("Guards::Frame", [&] { Guards::Frame(Send); });
			GameThread::SessionPart("PlayerHits::Frame", [&] { PlayerHits::Frame(Send); });
			GameThread::SessionPart("Reactions::Frame", [&] { Reactions::Frame(Send); });
			GameThread::SessionPart("Sneaking::Frame", [&] { Sneaking::Frame(Send); });  // after the NPCs that changed hands
			GameThread::SessionPart("HostRules::Frame", [&] { HostRules::Frame(); });
			GameThread::SessionPart("Downed::Frame", [&] { Downed::Frame(RemotePlayers::Count(), Send); });
			GameThread::SessionPart("Duels::Frame", [&] { Duels::Frame(Send); });
			GameThread::SessionPart("Knocks::Frame", [&] { Knocks::Frame(Send); });
			GameThread::SessionPart("Minds::Frame", [&] { Minds::Frame(Send); });  // after the NPCs that changed hands and the knocks let go of them
			GameThread::SessionPart("Dragons::Frame", [&] { Dragons::Frame(Send); });
			GameThread::SessionPart("Party::Frame", [&] { Party::Frame(Send); });
			GameThread::SessionPart("SkillXp::Frame", [&] { SkillXp::Frame(Send); });
			GameThread::SessionPart("MapShare::Frame", [&] { MapShare::Frame(Send); });
			GameThread::SessionPart("TravelTogether::Frame", [&] { TravelTogether::Frame(Send); });
			GameThread::SessionPart("Bring::Frame", [&] { Bring::Frame(Send); });
			GameThread::SessionPart("GoTo::Frame", [&] { GoTo::Frame(); });
			GameThread::SessionPart("Pings::Frame", [&] { Pings::Frame(Send); });
			GameThread::SessionPart("LooseObjects::Frame", [&] { LooseObjects::Frame(Send); });
			GameThread::SessionPart("Bodies::Frame", [&] { Bodies::Frame(Send); });
			GameThread::SessionPart("Pickups::Frame", [&] { Pickups::Frame(SendSafe); });
			GameThread::SessionPart("Traps::Frame", [&] { Traps::Frame(SendSafe); });
			GameThread::SessionPart("Altars::Frame", [&] { Altars::Frame(SendSafe); });  // after the uses: what one left lying is said after it
			GameThread::SessionPart("Held::Frame", [&] { Held::Frame(SendSafe); });
		} else {
			GameThread::Part("Downed::Frame", [&] { Downed::Frame(0, {}); });  // as with no session
		}
		GameThread::SessionPart("RemotePlayers::Frame", [&] { RemotePlayers::Frame(); });
		if (!door.Shut()) {
			GameThread::SessionPart("OpeningGhosts::After", [&] { OpeningGhosts::After(); });  // a figure left of our opening goes in the frame its friend is seen in
		}
		GameThread::SessionPart("StandInPeace::Frame", [&] { StandInPeace::Frame(); });  // after the stand-ins are placed: actors fighting one told to stop
		if (welcomed && !door.Shut()) {
			GameThread::SessionPart("FriendMarkers::Frame", [&] { FriendMarkers::Frame(); });  // after the stand-ins are placed: the compass, the maps and the names drawn from them
		}
	}

	Status Now()
	{
		Status status{ .host = role == Role::kHost, .joining = role == Role::kFriend, .welcomed = welcomed, .trying = keeper.Trying(), .apart = door.Shut(), .opening = NamesApart() };
		status.waiting = waiting;
		status.requests = requests;
		for (const auto& [id, name] : names) {
			const auto known = mods.find(id);
			status.others.push_back({ id, name, known != mods.end() ? known->second : nullptr });
		}
		for (const auto& ban : bans) {
			const std::chrono::sys_seconds at{ std::chrono::seconds{ ban.bannedAt } };
			status.bans.push_back({ ban.id, ban.name.empty() ? BanList::AliasOf(ban.id) : ban.name, std::format("{:%Y-%m-%d}", std::chrono::floor<std::chrono::days>(at)) });
		}
		if (rttMs >= 0) {
			status.pingMs = static_cast<int>(std::lround(rttMs));
		}
		return status;
	}

	bool Command(Protocol::HostAction a_action, std::uint32_t a_player, std::uint64_t a_ban)
	{
		if (role != Role::kHost || !welcomed) {
			return false;
		}
		Send(Protocol::Encode(Protocol::HostCommand{ a_action, a_player, a_ban }), true);
		return true;
	}

	bool Answer(std::uint32_t a_request, Protocol::JoinVerdict a_verdict)
	{
		if (role != Role::kHost || !welcomed) {
			return false;
		}
		Send(Protocol::Encode(Protocol::JoinAnswer{ a_request, a_verdict }), true);
		return true;
	}

	bool AskBeforeJoin(bool a_ask)
	{
		if (role != Role::kHost) {
			return false;
		}
		askOverride = a_ask;
		return true;
	}

	bool WrongPassword()
	{
		return wrongPassword;
	}

	std::string Problem()
	{
		return problem.Now();
	}

	// Never in the log: the text may hold what another player's game sent (a changed server's refusal).
	void Tell(Text::Note a_note)
	{
		problem = std::move(a_note);
		RE::SendHUDMessage::ShowHUDMessage(problem.Now().c_str());
	}

	bool Active()
	{
		return role != Role::kNone || keeper.Trying();
	}

	// What a form id is in this game, for the rig to check the ids it uses: its type, its name, and for a spell (or any
	// magic item) each effect's base, archetype (EffectArchetypes: 21 paralysis) and actor value (number), "paralysis=1"
	// when one is the engine's paralysis.
	std::string FormHere(std::uint32_t a_id)
	{
		const auto form = RE::TESForm::LookupByID(a_id);
		if (!form) {
			return " here=none";
		}
		const char* name = form->GetName();
		std::string out = std::format(" here={} name=\"{}\"", RE::FormTypeToString(form->GetFormType()), name ? name : "");
		if (const auto magic = form->As<RE::MagicItem>()) {
			bool        paralysis = false;
			std::string effects;
			for (const auto effect : magic->effects) {
				const auto base = effect ? effect->baseEffect : nullptr;
				if (!base) {
					continue;
				}
				const auto archetype = base->GetArchetype();
				paralysis = paralysis || archetype == RE::EffectSetting::Archetype::kParalysis;
				effects += std::format("{}{:08X}:{}:{}", effects.empty() ? "" : ",", base->GetFormID(), std::to_underlying(archetype), std::to_underlying(base->data.primaryAV));
			}
			out += std::format(" effects={} paralysis={}", effects.empty() ? "none" : effects, paralysis ? 1 : 0);
		}
		return out;
	}

	std::string Forms(std::string_view a_args)
	{
		const auto query = FormsCommand::Parse(a_args);
		const auto ours = [] {
			const auto plugins = LoadOrder::Read();
			return FormIds::Table::Of(Protocol::ComparedLoadOrder(plugins.full, plugins.light));
		};
		switch (query.kind) {
		case FormsCommand::Kind::kStatus:
			return std::format("identity={} table={} ours={} oursOnly={} theirsOnly={} translated={} skipped={} placeless={} plugins={}", forms.Identity() ? 1 : 0,
				tableSize, ourOrder.empty() ? 0 : FormIds::Table::Of(ourOrder).Size(), forms.OursOnly(), forms.SessionsOnly(), formsTranslated, formsSkipped,
				formsPlaceless, skippedPlugins.Count());
		case FormsCommand::Kind::kId:
			return FormsCommand::DescribeId(forms, ours(), query.number) + FormHere(query.number);
		case FormsCommand::Kind::kFind:
			return FormsCommand::DescribeFind(ours(), query.plugin, query.number);
		case FormsCommand::Kind::kPlace:
			return FormsCommand::DescribePlace(ours(), query.plugin);
		case FormsCommand::Kind::kArmor:
			if (const auto id = LoadOrder::FirstPlayableArmor(query.plugin)) {
				return std::format("{} armor=1", FormsCommand::DescribeId(forms, ours(), *id));
			}
			return std::format("armor=0 plugin={}", FormsCommand::Shown(query.plugin));
		case FormsCommand::Kind::kBad:
			break;
		}
		return std::string{ FormsCommand::USAGE };
	}

	std::uint32_t SessionFaceHash(const Protocol::PlayerFace& a_face)
	{
		const auto bytes = Protocol::Encode(a_face);
		const auto result = FormTranslate::Translate(forms, FormTranslate::Way::kToSession, bytes);
		const auto face = Protocol::DecodePlayerFace(result.kind == FormTranslate::Result::Kind::kChanged ? std::span<const std::uint8_t>{ result.packet } : std::span<const std::uint8_t>{ bytes });
		return face ? FaceRules::Hash(*face) : 0;
	}

	std::string Describe()
	{
		const auto  status = client ? client->GetStatus() : ClientConnection::Status::kDisconnected;
		std::size_t differ = 0;  // plugins, over all the other players
		for (const auto& [id, difference] : mods) {
			differ += difference->Count();
		}
		return std::format("role={} connection={} welcomed={} player={} host={} players={} sent={} received={} looksSent={} facesSent={} actionsSent={} rtt={} serverPlayers={} modsKnown={} modsDiffer={} trying={} apart={} othersApart={} waiting={} requests={} lastEnd={}",
			role == Role::kHost ? "host" : role == Role::kFriend ? "friend" : "none",
			status == ClientConnection::Status::kConnected ? "up" : status == ClientConnection::Status::kConnecting ? "connecting" : "down",
			welcomed ? 1 : 0, playerId, hostId, RemotePlayers::Count(), statesSent, statesIn, looksSent, facesSent, actionsSent, rttMs < 0 ? std::string{ "?" } : std::format("{:.0f}", rttMs),
			server ? std::to_string(server->Players()) : std::string{ "-" }, mods.size(), differ, keeper.Trying() ? 1 : 0, door.Shut() ? 1 : 0, othersApart.size(), waiting ? 1 : 0, requests.size(), lastEnd);
	}
}
