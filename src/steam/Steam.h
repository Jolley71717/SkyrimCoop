#pragma once

#include "steam/AccountNames.h"
#include "steam/SteamApi.h"

// Steam lobbies, invites and "Join Game", on top of the game's own Steam connection.
// Main thread only, except where noted.
namespace Steam
{
	// Every frame: finishes setting up once the game has started Steam, then handles lobby events.
	void Frame();

	// Steam is running in this game and has everything we need.
	[[nodiscard]] bool Available();

	// Why not, for the log ("" when it is).
	[[nodiscard]] std::string Unavailable();

	// Another game of this PC (this Steam account) runs the mod and uses Steam: this one never does (Steam.cpp).
	[[nodiscard]] bool SecondGame();

	// A friend's invite or Join Game came while we host, and was turned down (we can't be in two sessions). Once.
	[[nodiscard]] bool TakeRefusedJoin();

	[[nodiscard]] SteamApi::SteamId LocalId();
	[[nodiscard]] std::string       PersonaName();
	// A friend's Steam name ("" when Steam doesn't know them).
	[[nodiscard]] std::string NameOf(SteamApi::SteamId a_id);

	// What Steam says of an account so far. Any thread: Frame reads it, and asks Steam for a name it does not know.
	[[nodiscard]] AccountNames::Account AccountOf(SteamApi::SteamId a_id);

	// Hosting keeps a friends-only lobby open, so friends can join from the Steam overlay or friends
	// list, and accepts connections from its members and from Steam friends.
	// a_seats: how many the lobby holds, us and those who wait for our answer among them (Protocol::Seats).
	void StartHosting(std::size_t a_seats);
	void StopHosting();

	// The host the player chose to join (accepted an invite or clicked "Join Game"). Returned once.
	[[nodiscard]] std::optional<SteamApi::SteamId> TakeJoinTarget();

	// Opens the Steam overlay's invite dialog for the current lobby.
	bool OpenInviteDialog();

	// Joins a host's lobby by lobby ID, or a host directly by their Steam ID.
	void Join(SteamApi::SteamId a_id);

	// Leaves the lobby we joined (not our own: StopHosting does that), when the player leaves a
	// friend's session from the menu.
	void Leave();

	// Back to a host whose connection was lost, by its Steam id (Session): into its lobby again, for a host that lets in only
	// its Steam friends and its lobby's members. The lobby it advertises now, when it is a friend of ours: its Steam may have
	// lost the old one and made a new one. Else a_lobby, the one we were in. TakeJoinTarget says nothing of it.
	void Rejoin(SteamApi::SteamId a_host, SteamApi::SteamId a_lobby);

	// A lobby the player asked for was asked for again, as our Steam's connection to its servers came back. Says it once.
	bool TakeAskedAgain();

	// A lobby the player asked for did not let us in. Says it once.
	enum class LobbyRefusal : std::uint8_t
	{
		kFull,
		kOther,
	};
	[[nodiscard]] std::optional<LobbyRefusal> TakeLobbyRefusal();

	// Our Steam has no connection to Steam's servers now.
	[[nodiscard]] bool LinkDown();

	// We are hosting and our friends-only lobby is open (so "Join Game" and invites work).
	[[nodiscard]] bool LobbyOpen();

	// Steam friends who are hosting a Skyrim co-op game right now: the lobby their rich presence
	// advertises (or the lobby Steam says they're in). For the menu's "join a friend" page.
	struct JoinableFriend
	{
		SteamApi::SteamId id = 0;
		SteamApi::SteamId lobby = 0;
		std::string       name;
	};
	struct FriendScan
	{
		std::size_t                 friends = 0;  // Steam friends
		std::size_t                 online = 0;
		std::size_t                 inGame = 0;   // in Skyrim, as far as Steam tells us
		std::vector<JoinableFriend> hosting;
	};
	[[nodiscard]] FriendScan                  ScanFriends();
	[[nodiscard]] std::vector<JoinableFriend> JoinableFriends();  // ScanFriends().hosting

	// Steam hands out a friend's rich presence only once it's been asked for: this asks for every
	// online friend's and returns how many were asked. The answers come in over the next moment, each
	// counted in PresenceUpdates(), after which ScanFriends sees a host's lobby.
	std::size_t                 RefreshFriends();
	[[nodiscard]] std::uint32_t PresenceUpdates();

	// For testing: one line per Steam friend (state, game, lobby, "connect" presence).
	[[nodiscard]] std::string DescribeFriends();

	[[nodiscard]] std::string Describe();

	// For the first test in a game (FirstTest.h, the developer channel). Not in F4Multiplayer's Steam.h.
	[[nodiscard]] bool              Hosting();
	[[nodiscard]] SteamApi::SteamId Lobby();         // the lobby we're in (ours when hosting); 0 with none
	[[nodiscard]] int               LobbyMembers();  // in it, this game included; 0 with no lobby
	// The other player of a two-player test: the lobby's owner when we joined, the first other member when we host.
	// 0 with none.
	[[nodiscard]] SteamApi::SteamId OtherPlayer();
	// Whether this account is logged on to Steam's servers: "yes", "no", or "unknown" (Steam not set up yet, or the
	// library lacks the call).
	[[nodiscard]] std::string_view LoggedOn();
	[[nodiscard]] std::uint32_t    AppId();        // the app id Steam runs the game as; 0 when not known
	[[nodiscard]] int              RelayStatus();  // ESteamNetworkingAvailability: 100 = the relay network is usable
	// How the mod reaches Steam's interfaces: "flat" (the game's steam_api64.dll exports them, 1.7.104), "vtable" (asked of the
	// Steam client by version string, 1.5.97's old library), "mixed", or "none" before Steam is set up. src/steam/SteamPath.h.
	[[nodiscard]] std::string_view ApiPath();
	// Steam callbacks that reached us so far. The plugin never runs Steam's callbacks itself (the game does), so 0 while
	// a lobby is asked for means the game isn't running them, not that Steam didn't answer. Any thread.
	[[nodiscard]] int CallbacksSeen();
	// The steam:// address that makes a friend's Steam client join our lobby, as the rig's second machine does. It names
	// our Steam id: for the developer channel's answer only, never for the log. "" when we host no lobby.
	[[nodiscard]] std::string JoinUrl();

	// Developer test: sends a message to our own Steam ID, or reports what arrived.
	std::string SelfTest(bool a_send);
}
