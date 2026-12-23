#pragma once

#include "Protocol.h"

#include <cstdint>
#include <string>
#include <string_view>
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

	// Joins the server at an address ("host" or "host:port") over UDP, for a game Steam can't reach. False when already in
	// a session.
	bool JoinAddress(const std::string& a_address);

	// For the menu (game/Menu.h).
	struct Status
	{
		bool                     host = false;
		bool                     joining = false;   // or joined to someone's
		bool                     welcomed = false;  // let in
		bool                     trying = false;    // the connection was lost, and it goes back in by itself (or tries)
		std::vector<std::string> others;            // the other players' names: for the screen, never for the log
		int                      pingMs = -1;
		bool                     apart = false;     // our player is in their own opening, apart from the others' world
		std::string              opening;           // the others who are in theirs, by name
	};
	[[nodiscard]] Status Now();

	// The last thing that went wrong, in the player's language ("" for nothing): turned away and why, not reached, the
	// connection lost, hosting failed. It stays until the next try.
	[[nodiscard]] const std::string& Problem();
	// The last host we asked turned us away for the password, and none has let us in since.
	[[nodiscard]] bool WrongPassword();
	// Something went wrong: kept as the Problem, and shown as a notice on the screen.
	void Tell(std::string a_text);

	// Hosting, joining or joined to someone's, or trying to get back into it.
	[[nodiscard]] bool Active();

	// The password setting was changed: a session we host asks for it from now on (those in stay in).
	void PasswordChanged();

	// Ends this game's part: the connection, the server when hosting, the lobby, every stand-in, and the tries to get back in.
	void Leave(std::string_view a_why);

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
