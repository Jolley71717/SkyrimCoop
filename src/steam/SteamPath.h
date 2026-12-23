#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

// How each Steam interface the mod uses is reached, free of Steam so it is unit tested (tests/SteamPathTests.cpp);
// src/steam/SteamApi.cpp does the reaching.
//
// The flat path: the game's steam_api64.dll exports a versioned accessor (SteamAPI_SteamUser_v021) and one C function per
// method (SteamAPI_ISteamUser_GetSteamID). Skyrim 1.7.104's library (file version 07.40.51.27) has them all.
//
// The vtable path: 1.5.97's library (02.89.45.04, Steamworks SDK 1.37) has none of the versioned accessors, nor
// SteamInternal_FindOrCreateUserInterface, nor any ISteamNetworkingMessages or ISteamNetworkingUtils function. The
// interfaces live in the running Steam client (steamclient64.dll), which serves every version, so the mod asks it for each
// by its version string through ISteamClient::GetISteamGenericInterface (SteamClient() and SteamAPI_GetHSteamUser /
// SteamAPI_GetHSteamPipe, all exported by the old library) and calls the interface through its C++ vtable. The old
// library's own flat functions (SteamAPI_ISteamUser_GetSteamID taking an instance pointer) are never mixed in: they were
// built against older interface versions, whose slots differ.
//
// One interface takes one path, whole: flat when its accessor and every method it needs are exported, else the vtable
// when the client can be asked for interfaces, else none.
namespace SteamPath
{
	enum class Path : std::uint8_t
	{
		kNone,
		kFlat,
		kVtable,
	};

	enum Interface : std::size_t
	{
		kUser,
		kFriends,
		kMatchmaking,
		kMessages,
		kNetworkingUtils,
		kUserStats,  // optional: achievements, for the log
		kUtils,      // optional: app id, overlay, Steam Deck, for the log
		kCount,
	};

	struct Spec
	{
		std::string_view title;         // the C++ class, for the log
		std::string_view version;       // the interface version string the Steam client knows it by
		std::string_view flatAccessor;  // the flat accessor export of the same version
		bool             required;      // Steam is unusable without it
		bool             global;        // asked for with no user first (the SDK's own accessor does so)
	};

	// The versions match the flat accessors 1.7.104's library exports, and the slots below. All seven coexist in Steamworks
	// SDK 1.55 (public/steam/*.h, as published in the SDK mirror rlabrecque/SteamworksSDK, tag v1.55), the headers every
	// slot below is read from.
	inline constexpr std::array<Spec, kCount> INTERFACES{ {
		{ "ISteamUser", "SteamUser021", "SteamAPI_SteamUser_v021", true, false },
		{ "ISteamFriends", "SteamFriends017", "SteamAPI_SteamFriends_v017", true, false },
		{ "ISteamMatchmaking", "SteamMatchMaking009", "SteamAPI_SteamMatchmaking_v009", true, false },
		{ "ISteamNetworkingMessages", "SteamNetworkingMessages002", "SteamAPI_SteamNetworkingMessages_SteamAPI_v002", true, false },
		// isteamnetworkingutils.h's SteamNetworkingUtils_SteamAPI asks with user 0: the interface belongs to no user.
		{ "ISteamNetworkingUtils", "SteamNetworkingUtils004", "SteamAPI_SteamNetworkingUtils_SteamAPI_v004", true, true },
		{ "ISteamUserStats", "STEAMUSERSTATS_INTERFACE_VERSION012", "SteamAPI_SteamUserStats_v012", false, false },
		{ "ISteamUtils", "SteamUtils010", "SteamAPI_SteamUtils_v010", false, false },
	} };

	[[nodiscard]] constexpr Path Choose(bool a_flatAccessor, bool a_flatMethods, bool a_canLookUp)
	{
		if (a_flatAccessor && a_flatMethods) {
			return Path::kFlat;
		}
		return a_canLookUp ? Path::kVtable : Path::kNone;
	}

	[[nodiscard]] constexpr std::string_view Name(Path a_path)
	{
		switch (a_path) {
		case Path::kFlat:
			return "flat";
		case Path::kVtable:
			return "vtable";
		default:
			return "none";
		}
	}

	// One word for the status lines: "flat" or "vtable" when every interface reached took that path, "mixed" when they
	// differ, "none" when a required one has no path (or none was chosen yet). Optional interfaces with no path don't count.
	[[nodiscard]] constexpr std::string_view Summary(std::span<const Path> a_paths)
	{
		bool flat = false;
		bool vtable = false;
		for (std::size_t i = 0; i < a_paths.size(); ++i) {
			const auto path = a_paths[i];
			if (path == Path::kNone) {
				if (i >= INTERFACES.size() || INTERFACES[i].required) {
					return "none";
				}
				continue;
			}
			(path == Path::kFlat ? flat : vtable) = true;
		}
		return flat && vtable ? "mixed" : flat ? "flat" : vtable ? "vtable" : "none";
	}

	// How the vtable path asks the Steam client for an interface, best first.
	enum class Lookup : std::uint8_t
	{
		kNone,
		kFindOrCreate,  // SteamInternal_FindOrCreateUserInterface(user, version): SDK 1.4x and later libraries
		kClientFlat,    // SteamAPI_ISteamClient_GetISteamGenericInterface(SteamClient(), user, pipe, version)
		kClientVtable,  // SteamClient()'s vtable, GetISteamGenericInterface's slot
	};

	[[nodiscard]] constexpr Lookup ChooseLookup(bool a_findOrCreate, bool a_userAndPipe, bool a_steamClient, bool a_clientFlat)
	{
		if (a_findOrCreate && a_userAndPipe) {
			return Lookup::kFindOrCreate;
		}
		if (a_steamClient && a_userAndPipe) {
			return a_clientFlat ? Lookup::kClientFlat : Lookup::kClientVtable;
		}
		return Lookup::kNone;
	}

	[[nodiscard]] constexpr std::string_view Name(Lookup a_lookup)
	{
		switch (a_lookup) {
		case Lookup::kFindOrCreate:
			return "SteamInternal_FindOrCreateUserInterface";
		case Lookup::kClientFlat:
			return "SteamAPI_ISteamClient_GetISteamGenericInterface";
		case Lookup::kClientVtable:
			return "ISteamClient vtable";
		default:
			return "none";
		}
	}

	// A call through an interface's vtable. On x64 Windows a member function takes `this` first, like a free function, so a
	// slot is called as a free function with the object first.
	template <std::size_t SLOT, class R, class... A>
	R Virtual(void* a_self, A... a_args)
	{
		using Fn = R (*)(void*, A...);
		return (*static_cast<Fn**>(a_self))[SLOT](a_self, a_args...);
	}

	// A virtual returning CSteamID. MSVC returns a class from a member function through a hidden pointer that comes right
	// after `this` (even an 8-byte one), and hands it back; the flat API's SteamAPI_ISteamUser_GetSteamID unwraps it the
	// same way, to a uint64. tests/SteamPathTests.cpp checks this against a real C++ class compiled by the same compiler.
	template <std::size_t SLOT, class... A>
	std::uint64_t VirtualId(void* a_self, A... a_args)
	{
		std::uint64_t out = 0;
		using Fn = std::uint64_t* (*)(void*, std::uint64_t*, A...);
		(*static_cast<Fn**>(a_self))[SLOT](a_self, &out, a_args...);
		return out;
	}

	// Vtable slots, 0-based in declaration order of the pure virtuals (MSVC groups overloads of one name together; none of
	// the interfaces below overloads a name before a slot we use, see ISteamUserStats). Each Steam interface version only
	// ever grew at its end (SDK 1.51 to 1.60 compared), so a newer Steam client's table of the same version has these too.
	namespace Slot
	{
		// isteamclient.h, ISteamClient: the same first 13 slots in SteamClient017 (SDK 1.40, what 1.5.97's library hands
		// out) and SteamClient020/023.
		inline constexpr std::size_t CLIENT_GET_GENERIC_INTERFACE = 12;  // GetISteamGenericInterface(hUser, hPipe, version)

		// isteamuser.h, ISteamUser (SteamUser021)
		inline constexpr std::size_t USER_BLOGGEDON = 1;
		inline constexpr std::size_t USER_GET_STEAM_ID = 2;  // returns CSteamID
		inline constexpr std::size_t USER_START_VOICE_RECORDING = 7;
		inline constexpr std::size_t USER_STOP_VOICE_RECORDING = 8;
		inline constexpr std::size_t USER_GET_AVAILABLE_VOICE = 9;
		inline constexpr std::size_t USER_GET_VOICE = 10;
		inline constexpr std::size_t USER_DECOMPRESS_VOICE = 11;

		// isteamfriends.h, ISteamFriends (SteamFriends017)
		inline constexpr std::size_t FRIENDS_GET_PERSONA_NAME = 0;
		inline constexpr std::size_t FRIENDS_GET_FRIEND_COUNT = 3;
		inline constexpr std::size_t FRIENDS_GET_FRIEND_BY_INDEX = 4;  // returns CSteamID
		inline constexpr std::size_t FRIENDS_GET_FRIEND_RELATIONSHIP = 5;
		inline constexpr std::size_t FRIENDS_GET_FRIEND_PERSONA_STATE = 6;
		inline constexpr std::size_t FRIENDS_GET_FRIEND_PERSONA_NAME = 7;
		inline constexpr std::size_t FRIENDS_GET_FRIEND_GAME_PLAYED = 8;
		inline constexpr std::size_t FRIENDS_SET_IN_GAME_VOICE_SPEAKING = 27;
		inline constexpr std::size_t FRIENDS_ACTIVATE_GAME_OVERLAY_INVITE_DIALOG = 33;
		inline constexpr std::size_t FRIENDS_REQUEST_USER_INFORMATION = 37;
		inline constexpr std::size_t FRIENDS_SET_RICH_PRESENCE = 43;
		inline constexpr std::size_t FRIENDS_CLEAR_RICH_PRESENCE = 44;
		inline constexpr std::size_t FRIENDS_GET_FRIEND_RICH_PRESENCE = 45;
		inline constexpr std::size_t FRIENDS_REQUEST_FRIEND_RICH_PRESENCE = 48;

		// isteammatchmaking.h, ISteamMatchmaking (SteamMatchMaking009)
		inline constexpr std::size_t MATCHMAKING_CREATE_LOBBY = 13;
		inline constexpr std::size_t MATCHMAKING_JOIN_LOBBY = 14;
		inline constexpr std::size_t MATCHMAKING_LEAVE_LOBBY = 15;
		inline constexpr std::size_t MATCHMAKING_GET_NUM_LOBBY_MEMBERS = 17;
		inline constexpr std::size_t MATCHMAKING_GET_LOBBY_MEMBER_BY_INDEX = 18;  // returns CSteamID
		inline constexpr std::size_t MATCHMAKING_GET_LOBBY_DATA = 19;
		inline constexpr std::size_t MATCHMAKING_SET_LOBBY_DATA = 20;
		inline constexpr std::size_t MATCHMAKING_GET_LOBBY_OWNER = 35;  // returns CSteamID

		// isteamnetworkingmessages.h, ISteamNetworkingMessages (SteamNetworkingMessages002)
		inline constexpr std::size_t MESSAGES_SEND_MESSAGE_TO_USER = 0;
		inline constexpr std::size_t MESSAGES_RECEIVE_MESSAGES_ON_CHANNEL = 1;
		inline constexpr std::size_t MESSAGES_ACCEPT_SESSION_WITH_USER = 2;
		inline constexpr std::size_t MESSAGES_CLOSE_SESSION_WITH_USER = 3;

		// isteamnetworkingutils.h, ISteamNetworkingUtils (SteamNetworkingUtils004). InitRelayNetworkAccess is no virtual:
		// the header defines it inline as CheckPingDataUpToDate(1e10f).
		inline constexpr std::size_t NETWORKING_UTILS_GET_RELAY_NETWORK_STATUS = 1;
		inline constexpr std::size_t NETWORKING_UTILS_CHECK_PING_DATA_UP_TO_DATE = 7;
		inline constexpr float       INIT_RELAY_MAX_AGE_SECONDS = 1e10f;

		// isteamuserstats.h, ISteamUserStats (STEAMUSERSTATS_INTERFACE_VERSION012). Slots 1-4 are two overloaded pairs
		// (GetStat, SetStat), each pair adjacent, so MSVC's grouping leaves slot 9 where declaration order puts it.
		inline constexpr std::size_t USER_STATS_GET_ACHIEVEMENT_AND_UNLOCK_TIME = 9;

		// isteamutils.h, ISteamUtils (SteamUtils010). IsSteamRunningOnSteamDeck was appended to 010 in a later SDK.
		inline constexpr std::size_t UTILS_GET_APP_ID = 9;
		inline constexpr std::size_t UTILS_IS_OVERLAY_ENABLED = 17;
		inline constexpr std::size_t UTILS_IS_STEAM_RUNNING_ON_STEAM_DECK = 34;
	}
}
