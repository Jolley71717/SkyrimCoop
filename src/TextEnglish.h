#pragma once

#include <string_view>

// The mod's player-facing texts in English (American): the fallback for every language and the source of
// dist/lang/en.txt (a test keeps the two the same). A text holds {named} placeholders; a line break is "\n".
// Add a key here and to every dist/lang file (the test says which file lacks it); the tests check each file's
// placeholders against these. Keep the English plain: short words, no idioms, so it translates well.
//
// What is not here is not read by players: the log, the dedicated server's console and the dev channel's replies
// are English whatever the language.
namespace Text
{
	struct Entry
	{
		std::string_view key;
		std::string_view text;
	};

	inline constexpr Entry ENGLISH_TABLE[] = {
		// --- What the server says when it refuses a player (common/Server.cpp sends the English, filled in; the
		// joining game shows it in its own language with Text::Reject) ---
		{ "reject.unreadable", "The join request could not be read." },
		{ "reject.not_this_mod", "This is not a SkyrimCoop game." },
		{ "reject.version", "This game runs another version of the mod (protocol {you}, the host has {host}). Both players need the same version." },
		{ "reject.password", "Wrong password." },
		{ "reject.full", "The game is full ({n} players)." },
		{ "reject.mods", "Your mods differ from the host's." },
		{ "reject.elsewhere", "You joined this game from another running Skyrim." },

		// --- Steam: the status line friends see beside our name in their friends list (src/steam/Steam.cpp), in the
		// language of the player who sets it ---
		{ "steam.status_hosting", "Hosting Skyrim co-op" },
		{ "steam.status_playing", "Playing Skyrim co-op" },

		// --- The menu (F1; src/game/MenuModel.h) ---
		{ "menu.host", "Host a game" },
		{ "menu.host.what", "Friends join your world. Your save is the one everyone plays in." },
		{ "menu.join", "Join a friend" },
		{ "menu.join.what", "See which of your Steam friends are hosting now." },
		{ "menu.no_steam", "Steam can't be used right now. Start the game through Steam, or use a direct connection." },
		{ "menu.address", "Join by address" },
		{ "menu.address.what", "For a direct connection: type the host's address, or address:port. Ctrl+V pastes." },
		{ "menu.wrong", "That can't be used here. Check what you typed." },
		{ "menu.invite", "Invite friends" },
		{ "menu.invite.what", "Opens Steam's list of friends to invite." },
		{ "menu.bring", "Bring friends to me" },
		{ "menu.bring.what", "Asks every other player to come to you. Each one's game brings them unless they are busy." },
		{ "menu.stop", "Stop hosting" },
		{ "menu.stop.what", "The session ends for everyone in it." },
		{ "menu.leave", "Leave the session" },
		{ "menu.leave.what", "You keep playing on your own." },
		{ "menu.settings", "Settings" },
		{ "menu.settings.what", "Your name, hosting, language, the menu key and more." },
		{ "menu.close", "Close" },
		{ "menu.friend.what", "Join this friend's game." },
		{ "menu.again", "Look again" },
		{ "menu.back", "Back" },
		{ "menu.next_session", "Counts from the next session on." },
		{ "menu.next_start", "Counts after the game is restarted." },
		{ "menu.type_name", "Type a name" },
		{ "menu.no_friends", "None of your Steam friends are hosting right now." },
		{ "menu.looking", "Looking for friends who are hosting..." },
		{ "menu.alone", "You are playing alone." },
		{ "menu.no_save", "You are playing alone. Load a save to host a game." },
		{ "menu.starting", "Starting the session..." },
		{ "menu.joining", "Joining..." },
		{ "menu.trying", "The connection was lost. Trying to get back in..." },
		{ "menu.stop_trying", "Stop trying" },
		{ "menu.hosting", "You are hosting." },
		{ "menu.joined", "You are in a friend's game." },
		{ "menu.ping", "Ping: {ms} ms." },
		{ "menu.nobody", "Nobody else is here yet." },
		{ "menu.with", "Playing with: {players}" },
		{ "menu.keys", "Arrows: move    Enter: select    Esc: back" },
		{ "menu.keys_pad", "D-pad: move    A: select    B: back" },
		{ "menu.keys_typing", "Type    Enter: done    Esc: cancel" },
		{ "menu.keys_press", "Press the new key    Esc: cancel" },

		// --- A new game together: the waiting room (the menu) and a gathering point's wait (src/game/NewGame.cpp) ---
		{ "menu.together", "Start new with friends" },
		{ "menu.together.what", "Host a new game from the very start. Friends join you here, and every game begins the opening together." },
		{ "menu.room", "Waiting room" },
		{ "menu.room.what", "Who is in the new game together, and who is ready." },
		{ "menu.room.in_world", "A new game is waiting for you. Go back to the main menu to join it." },
		{ "menu.room.body", "Everyone who joins you here starts a new game with you. The host starts it once everyone is ready." },
		{ "menu.room.started", "The new game has started. Each of you plays your own opening, and you meet once you are out of Helgen." },
		{ "menu.room.member", "A player in the waiting room." },
		{ "menu.ready", "I'm ready" },
		{ "menu.ready.what", "Say you are ready to start. Select it again to take it back." },
		{ "menu.start", "Start the new game" },
		{ "menu.start.what", "Every game in the room starts the opening at once." },
		{ "menu.start.wait", "Everyone must be ready before the new game can start." },
		{ "menu.begin", "Start my new game" },
		{ "menu.begin.what", "The others have begun. Your own opening starts now, and you meet once you are out of Helgen." },
		{ "menu.apart", "You are in the game's opening, on your own. You meet the others once you are out of Helgen." },
		{ "apart.still", "Still in the opening: {names}" },
		{ "apart.out", "{name} is in the shared world now." },
		{ "room.not_at_menu", "The new game started, but your game was not at its main menu. Go there and choose \"Start my new game\"." },
		{ "value.ready", "Ready" },
		{ "value.waiting", "Not ready" },
		{ "value.host", "Host" },

		// --- The menu's settings: what they can be set to, then each one's name and what it does ---
		{ "value.on", "On" },
		{ "value.off", "Off" },
		{ "value.character", "Your character's name" },
		{ "value.steam_name", "Your Steam name" },
		{ "value.automatic", "Automatic" },
		{ "value.direct", "Direct (UDP)" },
		{ "value.normal", "Short" },
		{ "value.detailed", "Detailed" },
		{ "value.game_language", "The game's language" },
		{ "value.none", "None" },
		{ "value.set", "Set" },
		{ "value.chosen", "In use" },
		{ "set.name", "Your name" },
		{ "set.name.what", "How other players see you." },
		{ "set.players", "Most players" },
		{ "set.players.what", "How many can be in a session you host, you included." },
		{ "set.password", "Password" },
		{ "set.password.what", "Optional. Everyone in the session needs the same one. It is sent just as you type it, so pick one you use nowhere else." },
		{ "set.autohost", "Host when the game starts" },
		{ "set.autohost.what", "Starts hosting by itself once you load a save." },
		{ "set.transport", "Connection" },
		{ "set.transport.what", "Automatic uses Steam when it can. Direct needs an open UDP port on the host's side." },
		{ "set.port", "UDP port" },
		{ "set.port.what", "For direct connections. The host and the friends need the same one." },
		{ "set.background", "Keep running in the background" },
		{ "set.background.what", "In a session, the game goes on when you switch to another window. You can be hurt meanwhile." },
		{ "set.sharemap", "Share map discoveries" },
		{ "set.sharemap.what", "Places friends discover show up on your map, ready for fast travel, and yours on theirs." },
		{ "set.language", "Language" },
		{ "set.language.what", "The language of the mod's texts." },
		{ "set.key", "Menu key" },
		{ "set.key.what", "The key that opens this menu." },
		{ "set.followkey", "Follow key" },
		{ "set.followkey.what", "The key that follows a friend who fast travels or takes a carriage near you." },
		{ "set.bringkey", "Bring key" },
		{ "set.bringkey.what", "The key that asks every other player to come to you." },
		{ "set.steam", "Use Steam" },
		{ "set.steam.what", "Off: no invites and no joining through Steam. Only for finding out whether a problem comes from Steam." },
		{ "set.log", "Log" },
		{ "set.log.what", "Choose Detailed only for a bug report that asks for it." },

		// --- What went wrong: shown on the screen and in the menu ---
		{ "notice.lost", "The connection to the session was lost." },
		{ "notice.lost_opening", "The host's game has ended, but yours goes on. Keep playing. When the host is back, open the SkyrimCoop menu and choose \"{join}\"." },
		{ "notice.lost_room", "The host has closed the waiting room. When they open it again, choose \"{join}\"." },
		{ "notice.not_in", "The host could not be reached." },
		{ "notice.lost_trying", "The connection to the session was lost. Trying to get back in. You can stop this in the SkyrimCoop menu." },
		{ "notice.not_in_trying", "The host did not answer. Trying again. You can stop this in the SkyrimCoop menu." },
		{ "notice.steam_down", "Your Steam has lost its connection to Steam's servers. You go back in once Steam is connected again." },
		{ "notice.steam_back", "Steam is connected again. Trying to get back in." },
		{ "notice.gave_up", "The session could not be reached again. Join your friend from the SkyrimCoop menu to try once more." },
		{ "notice.host_closed", "The host has ended the session." },
		{ "notice.world_gone", "You are in another world now, so the lost session is not joined again. Join your friend from the SkyrimCoop menu if you want to." },
		{ "notice.other_session", "Your friend has started a new session. Join it from the SkyrimCoop menu if you want to." },
		{ "notice.back", "You are back in the session." },
		{ "notice.no_welcome", "The host took the connection but never answered. Ask the host to run Skyrim only once, then join again." },
		{ "notice.second_game", "Skyrim runs twice on this PC: only the first one can use Steam. Close the other." },
		{ "notice.port", "Hosting failed: is UDP port {port} in use by another program?" },
		{ "notice.not_saved", "The setting could not be saved. Is SkyrimCoop.ini write-protected?" },
		{ "notice.password_for_now", "Your new password works until you close the game. It could not be saved safely." },
		{ "notice.password_lost", "Your saved password can't be read on this PC. Enter it again in the settings." },
		{ "notice.no_answer", "Steam did not let you into your friend's game. Ask for an invite, or try again." },
		{ "notice.no_menu", "The SkyrimCoop menu could not be loaded. Install the mod again." },

		// --- A player brought down and helped up (src/game/Downed.cpp), on the screen's top left ---
		{ "down.you", "You are down. A friend who stays by your side can help you up. You have {n} seconds." },
		{ "down.left", "{n} seconds left for a friend to help you up." },
		{ "down.friend", "{player} is down. Stay by their side to help them up." },
		{ "down.helping", "Helping {player} up..." },
		{ "down.helped_them", "You helped {player} up." },
		{ "down.helped_you", "{player} helped you up." },

		// --- A friend's name as their stand-in shows it, over its head and where the crosshair names it, with their
		// health when hurt (src/game/Party.cpp, Tag) ---
		{ "party.tag_hurt", "{name} ({health}%)" },

		// --- A friend discovered a place: it is now on our map too, ready for fast travel (src/game/MapShare.cpp) ---
		{ "map.found", "{player} discovered {place}" },

		// --- Fast travel together: a friend near us fast travelled or took a carriage, and we may follow; why following was
		// refused (src/game/TravelTogether.cpp) ---
		{ "travel.offer", "{player} is traveling to {place}. Press {key} to follow." },
		{ "travel.offer_somewhere", "{player} is traveling. Press {key} to follow." },
		{ "travel.refused_combat", "You can't follow while in combat." },
		{ "travel.refused_weight", "You are carrying too much to follow." },
		{ "travel.refused_now", "You can't follow right now." },
		{ "travel.refused_place", "You can't fast travel from here." },
		{ "bring.asking", "Bringing {count} friends to you." },
		{ "bring.asking_one", "Bringing 1 friend to you." },
		{ "bring.none", "No friends in the game to bring." },
		{ "bring.wait", "You can bring your friends again in {seconds} s." },
		{ "bring.coming", "{player} is coming to you." },
		{ "bring.going", "Going to {player}." },
		{ "bring.cant_them", "{player} can't come ({why})." },
		{ "bring.cant_you", "{player} asked you to come, but you can't ({why})." },
		{ "bring.why.loading", "loading" },
		{ "bring.why.dead", "dead" },
		{ "bring.why.down", "down or bleeding out" },
		{ "bring.why.combat", "in combat" },
		{ "bring.why.mounted", "on a horse, get off first" },
		{ "bring.why.busy", "in a menu or a conversation" },
		{ "bring.why.controls", "a scene has the controls" },
		{ "bring.why.place", "a place from a mod one of you lacks" },

		// --- Conversations (src/game/Conversations.cpp): a friend's conversation line as a notice (the speaker's name,
		// then the line), and our own talk with an NPC ended because another player talks with it (the NPC's name, then
		// that player's, or talk.another when this game has no name for them) ---
		{ "talk.line", "{speaker}: {line}" },
		{ "talk.busy", "{name} is talking with {player}." },
		{ "talk.another", "another player" },
	};
}
