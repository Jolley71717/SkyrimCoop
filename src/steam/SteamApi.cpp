#include "steam/SteamApi.h"

#include "Config.h"

namespace SteamApi
{
	namespace
	{
		using SteamPath::Path;
		namespace Slot = SteamPath::Slot;

		Api                     api;
		std::atomic<const Api*> loaded{ nullptr };
		bool                    reportedMissing = false;

		// Where the last Get() stopped (see Unavailable).
		enum class Stop
		{
			kNotTried,
			kNoLibrary,    // steam_api64.dll is not in the game
			kMissing,      // it lacks a function we need, and the interface can't be asked of the Steam client either
			kNoInterface,  // an interface came back nullptr
		};
		Stop              stop = Stop::kNotTried;
		std::string       missingInterface;
		REX::W32::HMODULE library = nullptr;

		template <class T>
		bool Resolve(REX::W32::HMODULE a_module, const char* a_name, T& a_out, bool a_warn = true)
		{
			a_out = reinterpret_cast<T>(REX::W32::GetProcAddress(a_module, a_name));
			if (!a_out && a_warn && !reportedMissing) {
				logs::warn("Steam: steam_api64.dll has no {}", a_name);
			}
			return a_out != nullptr;
		}

		using SteamPath::Virtual;
		using SteamPath::VirtualId;

		// isteamnetworkingutils.h: inline void InitRelayNetworkAccess() { CheckPingDataUpToDate( 1e10f ); }
		void InitRelayThroughVtable(void* a_self)
		{
			Virtual<Slot::NETWORKING_UTILS_CHECK_PING_DATA_UP_TO_DATE, bool, float>(a_self, Slot::INIT_RELAY_MAX_AGE_SECONDS);
		}

		// steamnetworkingtypes.h: inline void SteamNetworkingMessage_t::Release() { (*m_pfnRelease)( this ); }. The Steam
		// client fills m_pfnRelease, so this needs nothing of the game's library.
		void ReleaseThroughMember(NetworkingMessage* a_message)
		{
			using Fn = void (*)(NetworkingMessage*);
			reinterpret_cast<Fn>(a_message->release)(a_message);
		}

		// How the vtable path asks the Steam client for interfaces (SteamPath::Lookup), found once per Get().
		struct Client
		{
			SteamPath::Lookup lookup = SteamPath::Lookup::kNone;
			void* (*findOrCreate)(std::int32_t, const char*) = nullptr;
			void* (*steamClient)() = nullptr;
			void* (*clientGeneric)(void*, std::int32_t, std::int32_t, const char*) = nullptr;
			std::int32_t (*getUser)() = nullptr;
			std::int32_t (*getPipe)() = nullptr;

			void Find(REX::W32::HMODULE a_module)
			{
				Resolve(a_module, "SteamInternal_FindOrCreateUserInterface", findOrCreate, false);
				Resolve(a_module, "SteamClient", steamClient, false);
				Resolve(a_module, "SteamAPI_ISteamClient_GetISteamGenericInterface", clientGeneric, false);
				Resolve(a_module, "SteamAPI_GetHSteamUser", getUser, false);
				Resolve(a_module, "SteamAPI_GetHSteamPipe", getPipe, false);
				lookup = SteamPath::ChooseLookup(findOrCreate, getUser && getPipe, steamClient, clientGeneric);
			}

			// nullptr until the game has started Steam (no user or pipe yet), or if the client doesn't know the version.
			void* Ask(const SteamPath::Spec& a_spec) const
			{
				const std::string version{ a_spec.version };
				const auto        user = getUser ? getUser() : 0;
				const auto        pipe = getPipe ? getPipe() : 0;
				if (!user || (lookup != SteamPath::Lookup::kFindOrCreate && !pipe)) {
					return nullptr;
				}
				const auto ask = [&](std::int32_t a_user) -> void* {
					switch (lookup) {
					case SteamPath::Lookup::kFindOrCreate:
						return findOrCreate(a_user, version.c_str());
					case SteamPath::Lookup::kClientFlat:
					case SteamPath::Lookup::kClientVtable:
						{
							const auto client = steamClient();
							if (!client) {
								return nullptr;
							}
							return lookup == SteamPath::Lookup::kClientFlat ? clientGeneric(client, a_user, pipe, version.c_str()) :
							                                                  Virtual<Slot::CLIENT_GET_GENERIC_INTERFACE, void*>(client, a_user, pipe, version.c_str());
						}
					default:
						return nullptr;
					}
				};
				if (a_spec.global) {
					if (const auto found = ask(0)) {
						return found;
					}
				}
				return ask(user);
			}
		};

		using Accessor = void* (*)();
		using SteamPath::INTERFACES;

		// The flat functions of each interface; true if all it needs are there. Optional ones may be left nullptr.
		bool FlatUser(REX::W32::HMODULE a_module)
		{
			bool ok = Resolve(a_module, "SteamAPI_ISteamUser_GetSteamID", api.GetSteamID);
			const bool voice = Resolve(a_module, "SteamAPI_ISteamUser_StartVoiceRecording", api.StartVoiceRecording) &&
			                   Resolve(a_module, "SteamAPI_ISteamUser_StopVoiceRecording", api.StopVoiceRecording) &&
			                   Resolve(a_module, "SteamAPI_ISteamUser_GetAvailableVoice", api.GetAvailableVoice) &&
			                   Resolve(a_module, "SteamAPI_ISteamUser_GetVoice", api.GetVoice) &&
			                   Resolve(a_module, "SteamAPI_ISteamUser_DecompressVoice", api.DecompressVoice);
			if (!voice) {
				api.StartVoiceRecording = nullptr;  // voice chat checks this one
			}
			Resolve(a_module, "SteamAPI_ISteamUser_BLoggedOn", api.BLoggedOn);
			return ok;
		}

		void VtableUser()
		{
			api.GetSteamID = &VirtualId<Slot::USER_GET_STEAM_ID>;
			api.StartVoiceRecording = &Virtual<Slot::USER_START_VOICE_RECORDING, void>;
			api.StopVoiceRecording = &Virtual<Slot::USER_STOP_VOICE_RECORDING, void>;
			api.GetAvailableVoice = &Virtual<Slot::USER_GET_AVAILABLE_VOICE, int, std::uint32_t*, std::uint32_t*, std::uint32_t>;
			api.GetVoice = &Virtual<Slot::USER_GET_VOICE, int, bool, void*, std::uint32_t, std::uint32_t*, bool, void*, std::uint32_t, std::uint32_t*, std::uint32_t>;
			api.DecompressVoice = &Virtual<Slot::USER_DECOMPRESS_VOICE, int, const void*, std::uint32_t, void*, std::uint32_t, std::uint32_t*, std::uint32_t>;
			api.BLoggedOn = &Virtual<Slot::USER_BLOGGEDON, bool>;
		}

		bool FlatFriends(REX::W32::HMODULE a_module)
		{
			bool ok = true;
			ok &= Resolve(a_module, "SteamAPI_ISteamFriends_GetPersonaName", api.GetPersonaName);
			ok &= Resolve(a_module, "SteamAPI_ISteamFriends_GetFriendPersonaName", api.GetFriendPersonaName);
			ok &= Resolve(a_module, "SteamAPI_ISteamFriends_GetFriendRelationship", api.GetFriendRelationship);
			ok &= Resolve(a_module, "SteamAPI_ISteamFriends_SetRichPresence", api.SetRichPresence);
			ok &= Resolve(a_module, "SteamAPI_ISteamFriends_ClearRichPresence", api.ClearRichPresence);
			ok &= Resolve(a_module, "SteamAPI_ISteamFriends_ActivateGameOverlayInviteDialog", api.ActivateGameOverlayInviteDialog);
			if (!Resolve(a_module, "SteamAPI_ISteamFriends_SetInGameVoiceSpeaking", api.SetInGameVoiceSpeaking)) {
				api.StartVoiceRecording = nullptr;  // voice chat needs it too
			}
			Resolve(a_module, "SteamAPI_ISteamFriends_RequestUserInformation", api.RequestUserInformation);
			const bool friendList = Resolve(a_module, "SteamAPI_ISteamFriends_GetFriendCount", api.GetFriendCount) &&
			                        Resolve(a_module, "SteamAPI_ISteamFriends_GetFriendByIndex", api.GetFriendByIndex) &&
			                        Resolve(a_module, "SteamAPI_ISteamFriends_GetFriendPersonaState", api.GetFriendPersonaState) &&
			                        Resolve(a_module, "SteamAPI_ISteamFriends_GetFriendRichPresence", api.GetFriendRichPresence) &&
			                        Resolve(a_module, "SteamAPI_ISteamFriends_RequestFriendRichPresence", api.RequestFriendRichPresence) &&
			                        Resolve(a_module, "SteamAPI_ISteamFriends_GetFriendGamePlayed", api.GetFriendGamePlayed);
			if (!friendList) {
				api.GetFriendCount = nullptr;  // the friends scan checks this one
			}
			return ok;
		}

		void VtableFriends()
		{
			api.GetPersonaName = &Virtual<Slot::FRIENDS_GET_PERSONA_NAME, const char*>;
			api.GetFriendPersonaName = &Virtual<Slot::FRIENDS_GET_FRIEND_PERSONA_NAME, const char*, SteamId>;
			api.GetFriendRelationship = &Virtual<Slot::FRIENDS_GET_FRIEND_RELATIONSHIP, int, SteamId>;
			api.SetRichPresence = &Virtual<Slot::FRIENDS_SET_RICH_PRESENCE, bool, const char*, const char*>;
			api.ClearRichPresence = &Virtual<Slot::FRIENDS_CLEAR_RICH_PRESENCE, void>;
			api.ActivateGameOverlayInviteDialog = &Virtual<Slot::FRIENDS_ACTIVATE_GAME_OVERLAY_INVITE_DIALOG, void, SteamId>;
			api.SetInGameVoiceSpeaking = &Virtual<Slot::FRIENDS_SET_IN_GAME_VOICE_SPEAKING, void, SteamId, bool>;
			api.RequestUserInformation = &Virtual<Slot::FRIENDS_REQUEST_USER_INFORMATION, bool, SteamId, bool>;
			api.GetFriendCount = &Virtual<Slot::FRIENDS_GET_FRIEND_COUNT, int, int>;
			api.GetFriendByIndex = &VirtualId<Slot::FRIENDS_GET_FRIEND_BY_INDEX, int, int>;
			api.GetFriendPersonaState = &Virtual<Slot::FRIENDS_GET_FRIEND_PERSONA_STATE, int, SteamId>;
			api.GetFriendRichPresence = &Virtual<Slot::FRIENDS_GET_FRIEND_RICH_PRESENCE, const char*, SteamId, const char*>;
			api.RequestFriendRichPresence = &Virtual<Slot::FRIENDS_REQUEST_FRIEND_RICH_PRESENCE, void, SteamId>;
			api.GetFriendGamePlayed = &Virtual<Slot::FRIENDS_GET_FRIEND_GAME_PLAYED, bool, SteamId, FriendGameInfo*>;
		}

		bool FlatMatchmaking(REX::W32::HMODULE a_module)
		{
			bool ok = true;
			ok &= Resolve(a_module, "SteamAPI_ISteamMatchmaking_CreateLobby", api.CreateLobby);
			ok &= Resolve(a_module, "SteamAPI_ISteamMatchmaking_JoinLobby", api.JoinLobby);
			ok &= Resolve(a_module, "SteamAPI_ISteamMatchmaking_LeaveLobby", api.LeaveLobby);
			ok &= Resolve(a_module, "SteamAPI_ISteamMatchmaking_SetLobbyData", api.SetLobbyData);
			ok &= Resolve(a_module, "SteamAPI_ISteamMatchmaking_GetLobbyData", api.GetLobbyData);
			ok &= Resolve(a_module, "SteamAPI_ISteamMatchmaking_GetLobbyOwner", api.GetLobbyOwner);
			ok &= Resolve(a_module, "SteamAPI_ISteamMatchmaking_GetNumLobbyMembers", api.GetNumLobbyMembers);
			ok &= Resolve(a_module, "SteamAPI_ISteamMatchmaking_GetLobbyMemberByIndex", api.GetLobbyMemberByIndex);
			return ok;
		}

		void VtableMatchmaking()
		{
			api.CreateLobby = &Virtual<Slot::MATCHMAKING_CREATE_LOBBY, std::uint64_t, int, int>;
			api.JoinLobby = &Virtual<Slot::MATCHMAKING_JOIN_LOBBY, std::uint64_t, SteamId>;
			api.LeaveLobby = &Virtual<Slot::MATCHMAKING_LEAVE_LOBBY, void, SteamId>;
			api.SetLobbyData = &Virtual<Slot::MATCHMAKING_SET_LOBBY_DATA, bool, SteamId, const char*, const char*>;
			api.GetLobbyData = &Virtual<Slot::MATCHMAKING_GET_LOBBY_DATA, const char*, SteamId, const char*>;
			api.GetLobbyOwner = &VirtualId<Slot::MATCHMAKING_GET_LOBBY_OWNER, SteamId>;
			api.GetNumLobbyMembers = &Virtual<Slot::MATCHMAKING_GET_NUM_LOBBY_MEMBERS, int, SteamId>;
			api.GetLobbyMemberByIndex = &VirtualId<Slot::MATCHMAKING_GET_LOBBY_MEMBER_BY_INDEX, SteamId, int>;
		}

		bool FlatMessages(REX::W32::HMODULE a_module)
		{
			bool ok = true;
			ok &= Resolve(a_module, "SteamAPI_ISteamNetworkingMessages_SendMessageToUser", api.SendMessageToUser);
			ok &= Resolve(a_module, "SteamAPI_ISteamNetworkingMessages_ReceiveMessagesOnChannel", api.ReceiveMessagesOnChannel);
			ok &= Resolve(a_module, "SteamAPI_ISteamNetworkingMessages_AcceptSessionWithUser", api.AcceptSessionWithUser);
			ok &= Resolve(a_module, "SteamAPI_ISteamNetworkingMessages_CloseSessionWithUser", api.CloseSessionWithUser);
			ok &= Resolve(a_module, "SteamAPI_SteamNetworkingMessage_t_Release", api.ReleaseMessage);
			return ok;
		}

		void VtableMessages()
		{
			api.SendMessageToUser = &Virtual<Slot::MESSAGES_SEND_MESSAGE_TO_USER, int, const NetworkingIdentity*, const void*, std::uint32_t, int, int>;
			api.ReceiveMessagesOnChannel = &Virtual<Slot::MESSAGES_RECEIVE_MESSAGES_ON_CHANNEL, int, int, NetworkingMessage**, int>;
			api.AcceptSessionWithUser = &Virtual<Slot::MESSAGES_ACCEPT_SESSION_WITH_USER, bool, const NetworkingIdentity*>;
			api.CloseSessionWithUser = &Virtual<Slot::MESSAGES_CLOSE_SESSION_WITH_USER, bool, const NetworkingIdentity*>;
			api.ReleaseMessage = &ReleaseThroughMember;
		}

		bool FlatNetworkingUtils(REX::W32::HMODULE a_module)
		{
			bool ok = true;
			ok &= Resolve(a_module, "SteamAPI_ISteamNetworkingUtils_InitRelayNetworkAccess", api.InitRelayNetworkAccess);
			ok &= Resolve(a_module, "SteamAPI_ISteamNetworkingUtils_GetRelayNetworkStatus", api.GetRelayNetworkStatus);
			return ok;
		}

		void VtableNetworkingUtils()
		{
			api.InitRelayNetworkAccess = &InitRelayThroughVtable;
			api.GetRelayNetworkStatus = &Virtual<Slot::NETWORKING_UTILS_GET_RELAY_NETWORK_STATUS, int, void*>;
		}

		bool FlatUserStats(REX::W32::HMODULE a_module)
		{
			return Resolve(a_module, "SteamAPI_ISteamUserStats_GetAchievementAndUnlockTime", api.GetAchievementAndUnlockTime);
		}

		void VtableUserStats()
		{
			api.GetAchievementAndUnlockTime = &Virtual<Slot::USER_STATS_GET_ACHIEVEMENT_AND_UNLOCK_TIME, bool, const char*, bool*, std::uint32_t*>;
		}

		bool FlatUtils(REX::W32::HMODULE a_module)
		{
			const bool ok = Resolve(a_module, "SteamAPI_ISteamUtils_GetAppID", api.GetAppID) && Resolve(a_module, "SteamAPI_ISteamUtils_IsOverlayEnabled", api.IsOverlayEnabled);
			Resolve(a_module, "SteamAPI_ISteamUtils_IsSteamRunningOnSteamDeck", api.IsSteamRunningOnSteamDeck);
			return ok;
		}

		void VtableUtils()
		{
			api.GetAppID = &Virtual<Slot::UTILS_GET_APP_ID, std::uint32_t>;
			api.IsOverlayEnabled = &Virtual<Slot::UTILS_IS_OVERLAY_ENABLED, bool>;
			api.IsSteamRunningOnSteamDeck = &Virtual<Slot::UTILS_IS_STEAM_RUNNING_ON_STEAM_DECK, bool>;
		}

		struct Ways
		{
			bool (*flat)(REX::W32::HMODULE);
			void (*vtable)();
			void** slot;  // where the interface pointer goes in api
		};

		std::array<Ways, SteamPath::kCount> WaysOf()
		{
			return { {
				{ &FlatUser, &VtableUser, &api.user },
				{ &FlatFriends, &VtableFriends, &api.friends },
				{ &FlatMatchmaking, &VtableMatchmaking, &api.matchmaking },
				{ &FlatMessages, &VtableMessages, &api.messages },
				{ &FlatNetworkingUtils, &VtableNetworkingUtils, &api.utils },
				{ &FlatUserStats, &VtableUserStats, &api.userStats },
				{ &FlatUtils, &VtableUtils, &api.steamUtils },
			} };
		}

		bool loggedLookup = false;
		std::array<bool, SteamPath::kCount> loggedNull{};
	}

	// The only door to Steam's library: shut here, it is shut for every caller, one that forgot to ask included.
	const Api* Get()
	{
		if (!Config::Get().steam) {
			return nullptr;
		}
		if (const auto table = loaded.load()) {
			return table;
		}

		const auto module = REX::W32::GetModuleHandleW(L"steam_api64.dll");
		library = module;
		if (!module) {
			stop = Stop::kNoLibrary;
			return nullptr;
		}

		Client client;
		client.Find(module);
		if (!loggedLookup) {
			loggedLookup = true;
			logs::info("Steam: an interface the library has no flat functions for is asked of the Steam client through {}", SteamPath::Name(client.lookup));
		}

		// Each interface's path, decided again on each try until one succeeds; then fixed.
		const auto                                        ways = WaysOf();
		std::array<Accessor, SteamPath::kCount>           accessors{};
		bool                                              ok = true;
		for (std::size_t i = 0; i < SteamPath::kCount; ++i) {
			const auto& spec = INTERFACES[i];
			const bool  accessor = Resolve(module, std::string{ spec.flatAccessor }.c_str(), accessors[i], false);
			// The flat functions are only looked for (and warned of) when the accessor is there: the old library's
			// unversioned flat functions are for other interface versions and must not be mixed with ours.
			const bool flatMethods = accessor && ways[i].flat(module);
			api.paths[i] = SteamPath::Choose(accessor, flatMethods, client.lookup != SteamPath::Lookup::kNone);
			if (api.paths[i] == Path::kVtable) {
				ways[i].vtable();
			} else if (api.paths[i] == Path::kNone) {
				if (!reportedMissing) {
					logs::warn("Steam: no way to {}: steam_api64.dll has no {} (or not every function of it), and no way to ask the Steam client", spec.title, spec.flatAccessor);
				}
				ok &= !spec.required;
			}
		}

		const bool callbacks = Resolve(module, "SteamAPI_RegisterCallback", api.RegisterCallback) & Resolve(module, "SteamAPI_UnregisterCallback", api.UnregisterCallback);
		ok &= callbacks;

		reportedMissing = true;
		if (!ok) {
			stop = Stop::kMissing;
			return nullptr;
		}

		// These come back nullptr until the game has started Steam.
		for (std::size_t i = 0; i < SteamPath::kCount; ++i) {
			const auto& spec = INTERFACES[i];
			void*       found = nullptr;
			switch (api.paths[i]) {
			case Path::kFlat:
				found = accessors[i]();
				break;
			case Path::kVtable:
				found = client.Ask(spec);
				// The game has started Steam (a user is there) and the client still gives none: say so once.
				if (!found && client.getUser && client.getUser() != 0 && !loggedNull[i]) {
					loggedNull[i] = true;
					logs::warn("Steam: the Steam client gives no {} ({}) when asked through {}{}", spec.title, spec.version, SteamPath::Name(client.lookup),
						spec.required ? "" : "; going on without it");
				}
				break;
			default:
				break;
			}
			*ways[i].slot = found;
			if (!found && spec.required) {
				stop = Stop::kNoInterface;
				missingInterface = spec.version;
				return nullptr;
			}
		}
		if (!api.userStats) {
			api.GetAchievementAndUnlockTime = nullptr;
		}
		if (!api.steamUtils) {
			api.GetAppID = nullptr;
			api.IsOverlayEnabled = nullptr;
			api.IsSteamRunningOnSteamDeck = nullptr;
		}

		for (std::size_t i = 0; i < SteamPath::kCount; ++i) {
			logs::info("Steam: {} ({}) through the {} path{}", INTERFACES[i].title, INTERFACES[i].version, SteamPath::Name(api.paths[i]),
				*ways[i].slot ? "" : ", not given: going on without it");
		}
		loaded = &api;
		return &api;
	}

	const Api* Loaded()
	{
		return loaded.load();
	}

	std::string_view PathSummary()
	{
		if (!loaded.load()) {
			return "none";
		}
		return SteamPath::Summary(api.paths);
	}

	std::string Unavailable()
	{
		if (!Config::Get().steam) {
			return "turned off in this mod's settings (bSteam = false)";
		}
		if (loaded.load()) {
			return {};
		}
		switch (stop) {
		case Stop::kNotTried:
			return "not looked for yet";
		case Stop::kNoLibrary:
			return "the game has no steam_api64.dll loaded (not the Steam version of Skyrim Special Edition?)";
		case Stop::kMissing:
			return "the game's steam_api64.dll lacks functions the mod needs, and offers no way to ask the Steam client for them (the log names "
			       "them above; another game version?)";
		default:
			break;
		}
		// The game's own SteamAPI_Init failed (or hasn't run yet): no Steam client it could reach, or no app id.
		using Running = bool (*)();
		using User = std::int32_t (*)();
		const auto running = reinterpret_cast<Running>(REX::W32::GetProcAddress(library, "SteamAPI_IsSteamRunning"));
		const auto user = reinterpret_cast<User>(REX::W32::GetProcAddress(library, "SteamAPI_GetHSteamUser"));
		if (running && !running()) {
			return "Steam is not running, as far as the game's Steam library can see (start Steam, then the game through it)";
		}
		if (user && user() == 0) {
			return "the game did not start Steam (its SteamAPI_Init failed: the game was not started through Steam and got no app id, or "
			       "Steam was not running yet)";
		}
		return std::format("Steam is up but gives the game no {} (a Steam client, or on Linux a Proton, too old for it)", missingInterface);
	}
}
