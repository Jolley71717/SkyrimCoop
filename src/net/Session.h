#pragma once

#include "Protocol.h"
#include "Text.h"
#include "net/ModDiff.h"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The session as this game takes part in it (docs/DESIGN.md, "The session").
//
// Hosting: the session server (common/Server) runs on its own thread in this game, reached by friends through Steam
// (SteamServerTransport) and by this game's own connection over UDP on this machine only. Joining: a connection to the
// host's Steam id (SteamClient). A friend joins from Steam itself: an invite or "Join Game" (Steam's join callbacks),
// a steam://joinlobby address, or the lobby on the command line Steam starts the game with (LaunchArgs); Steam puts
// them in the host's lobby and this connects to its owner.
//
// While our player is in the game's own opening, our game is in the session but apart from its world: nothing of either
// reaches the other (common/ApartRules.h).
//
// Once let in, the game sends where its player is 20 times a second and what they look like when it changes, and
// hands what the others send to RemotePlayers. Every packet goes through FormTranslate on its way out and in, so the
// forms it names are the session's on the wire (by plugin file name) and this game's everywhere else. Main thread only.
namespace Session
{
	// Once a tick.
	void Frame();

	// Starts hosting; false (and a_why) when it can't.
	bool Host(std::string& a_why);

	// On: what this game hosts from now on, by the menu or the developer channel, is for this PC alone: direct UDP on
	// 127.0.0.1, no Steam lobby and nothing for a Steam friend to see, whatever the settings say, and its bans in a list of
	// their own. The fast lanes' (docs/FASTLANE.md). False while hosting. Off as the game starts.
	bool HostHere(bool a_on);

	// Joins the server at an address ("host" or "host:port") over UDP, for a game Steam can't reach. False when already in
	// a session.
	bool JoinAddress(const std::string& a_address);

	// Another player, for the screen, never for the log. mods: our mods against theirs (none: their list is not known).
	struct Other
	{
		std::uint32_t                              id = 0;
		std::string                                name;
		std::shared_ptr<const ModDiff::Difference> mods;
	};

	// For the menu (game/Menu.h).
	struct Ban
	{
		std::uint64_t id = 0;
		std::string   name;   // or its code, once the name is forgotten (common/BanList.h)
		std::string   since;  // the day, YYYY-MM-DD
	};

	// Hosting: one who waits for our word (Protocol::JoinRequests).
	using Request = Protocol::JoinRequests::Request;

	struct Status
	{
		bool                     host = false;
		bool                     joining = false;   // or joined to someone's
		bool                     welcomed = false;  // let in
		bool                     trying = false;    // the connection was lost, and it goes back in by itself (or tries)
		std::vector<Other>       others;
		std::vector<Ban>         bans;  // hosting: the newest first
		bool                     waiting = false;  // joining: the host is asked to let us in
		std::vector<Request>     requests;         // hosting: who waits for our answer, the first to ask first
		int                      pingMs = -1;
		bool                     apart = false;     // our player is in their own opening, apart from the others' world
		std::string              opening;           // the others who are in theirs, by name
	};
	[[nodiscard]] Status Now();

	// Hosting: removes or bans a player by number, or lifts a ban by its id. The server answers with the ban list (Status), and what
	// went wrong is told (Tell). False when we do not host.
	bool Command(Protocol::HostAction a_action, std::uint32_t a_player, std::uint64_t a_ban = 0);

	// Hosting: the answer to one who wants to join. False when we do not host.
	bool Answer(std::uint32_t a_request, Protocol::JoinVerdict a_verdict);

	// The developer channel: be asked, or not, whatever the setting says, until this session ends. Nothing is written to the
	// ini, so a test that stops halfway leaves the setting as it was. False when we do not host.
	bool AskBeforeJoin(bool a_ask);

	// The last thing that went wrong, in the language the player reads now ("" for nothing): turned away and why, not reached, the
	// connection lost, hosting failed. It stays until the next try.
	[[nodiscard]] std::string Problem();
	// The last host we asked turned us away for the password, and none has let us in since.
	[[nodiscard]] bool WrongPassword();
	// Something went wrong: kept as the Problem, and shown as a notice on the screen.
	void Tell(Text::Note a_note);

	// Hosting, joining or joined to someone's, or trying to get back into it.
	[[nodiscard]] bool Active();

	// The password setting was changed: a session we host asks for it from now on (those in stay in).
	void PasswordChanged();

	// Ends this game's part: the connection, the server when hosting, the lobby, every stand-in, and the tries to get back in.
	void Leave(std::string_view a_why);
	// A part of the session's goes on failing (GameThread::Broken), or a message it can't go on without failed: it ends, and the player is told.
	void BrokeDown();

	// Our player's world goes: a save the player loads, a new game, the main menu. A lost session is not gone back into from
	// another one (net/ReconnectRules.h); one we are in goes on.
	void WorldGone(std::string_view a_why);

	// The game quits, before its shutdown: the others are told, and the connection, the server and the Steam room end while
	// everything they need is still there; the tries to get back in end too. The world is left as it is: it goes with the
	// game, and nothing is saved after.
	void Quit();

	// For the developer channel's `session`: one line, key=value, never a name or a Steam id.
	[[nodiscard]] std::string Describe();

	// A face's fingerprint (FaceRules::Hash) with its forms in the session's numbering, as it goes out: the same face is
	// the same number in every game of the session whatever its load order (the developer channel's `faces`, the rig's).
	[[nodiscard]] std::uint32_t SessionFaceHash(const Protocol::PlayerFace& a_face);

	// For the developer channel's `forms` (net/FormsCommand.h): this game's edge to the session's form IDs, and one form
	// looked up by ID, or by its plugin's file name and its number within the plugin.
	[[nodiscard]] std::string Forms(std::string_view a_args);
}
