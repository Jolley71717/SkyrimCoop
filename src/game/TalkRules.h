#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "game/SubtitleTime.h"

// The rules of conversations (docs/DESIGN.md, "Conversations"), free of the game so tests/TalkTests.cpp can run them:
// which of the speaker's subtitles are new lines (LineWatch), the talk with an NPC as the session hears of it (Claimer),
// which heard lines are shown and how (Hearing, HowToShow), a line's end heard from the talker (CutOnEnd) and a
// recording's path (VoiceBase). src/game/Conversations.cpp reads and writes the game with them.
namespace TalkRules
{
	using Clock = std::chrono::steady_clock;
	using namespace std::chrono_literals;

	// How close a speaker must be to be heard: the game's own range for subtitles (fMaxSubtitleDistance, 1500 units)
	// less a little, so a line we show is one the game would show too. About 20 m.
	inline constexpr float HEAR_RANGE = 1400.0f;

	// ---- a recording's path ------------------------------------------------------------------------------------------

	// The longest path kept (Windows' 260 characters, as Protocol::MAX_VOICE_PATH).
	inline constexpr std::size_t MAX_VOICE_PATH = 260;

	namespace detail
	{
		inline char Lower(char a_c) { return a_c >= 'A' && a_c <= 'Z' ? static_cast<char>(a_c - 'A' + 'a') : a_c; }
	}

	// A recording's path as a game reads it, from what the engine holds for a response (DialogueResponse::voice) or what
	// a friend's game sent: under Data, in lower case, with back slashes, "sound\voice\<plugin>\<voice type>\<file>"
	// without its extension (the game keeps a line's recording as a .fuz, or a loose .xwm or .wav: VoiceFiles). A path
	// that is not one (anything outside Sound\Voice, a step up "..", a drive or a stream ":", an empty part, a control
	// character, an extension that is no recording's, or too long) is none: a friend's game can name no other file.
	[[nodiscard]] inline std::optional<std::string> VoiceBase(std::string_view a_raw)
	{
		if (a_raw.empty() || a_raw.size() > MAX_VOICE_PATH) {
			return std::nullopt;
		}
		std::string path;
		path.reserve(a_raw.size() + 6);
		for (const char c : a_raw) {
			if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F || c == ':') {
				return std::nullopt;
			}
			path += c == '/' ? '\\' : detail::Lower(c);
		}
		if (path.starts_with("data\\")) {
			path.erase(0, 5);
		}
		if (path.starts_with("voice\\")) {
			path.insert(0, "sound\\");
		}
		constexpr std::string_view ROOT = "sound\\voice\\";
		if (!path.starts_with(ROOT) || path.find("..") != std::string::npos || path.find("\\\\") != std::string::npos || path.ends_with('\\')) {
			return std::nullopt;
		}
		// The plugin, the voice type and the file: at least three parts under the root (a mod may keep its files deeper).
		if (std::ranges::count(std::string_view{ path }.substr(ROOT.size()), '\\') < 2) {
			return std::nullopt;
		}
		const auto file = path.rfind('\\') + 1;
		if (path[file] == '.') {
			return std::nullopt;  // no name: the extension alone, or a hidden file
		}
		if (const auto dot = path.rfind('.'); dot != std::string::npos && dot > file) {
			const auto ext = std::string_view{ path }.substr(dot);
			if (ext != ".fuz" && ext != ".xwm" && ext != ".wav") {
				return std::nullopt;
			}
			path.erase(dot);
		}
		if (path.size() <= file || path.size() + 4 > MAX_VOICE_PATH) {
			return std::nullopt;
		}
		return path;
	}

	// The files a recording may be, in the order a game looks for them: the game's own .fuz, then a mod's loose .xwm or
	// .wav.
	[[nodiscard]] inline std::array<std::string, 3> VoiceFiles(const std::string& a_base)
	{
		return { a_base + ".fuz", a_base + ".xwm", a_base + ".wav" };
	}

	// ---- the talker's side: which subtitles are lines ------------------------------------------------------------------

	// The subtitle of the NPC our player talks with, read each tick (the engine's HighProcessData::voiceSubtitle, which it
	// keeps after the line ends): a line to send each time it changes to something to read, or each time the speaker
	// begins to talk again (a_talking: its voice is being said; the sister project's line watch, which goes by the actor's
	// talking edge, never by an event). A line said again with the same text (a greeting said twice) is the same subtitle:
	// it is a new line when the speaker begins talking again, or, after the engine says a new line begins (Begin, from its
	// topic event), when the same text is read SAME_AGAIN later; read sooner, it is the old one still up.
	class LineWatch
	{
	public:
		static constexpr auto SAME_AGAIN = 300ms;

		// The engine began a line of this speaker.
		void Begin(Clock::time_point a_now)
		{
			armed = true;
			armedAt = a_now;
		}

		// The subtitle read now, and whether its speaker talks now: true when it is a new line to send.
		bool Read(std::string_view a_text, Clock::time_point a_now, bool a_talking = false)
		{
			const bool began = a_talking && !wasTalking;
			wasTalking = a_talking;
			if (SubtitleTime::Blank(a_text)) {
				return false;
			}
			if (a_text != last) {
				last = std::string{ a_text };
				armed = false;
				return true;
			}
			if (began || (armed && a_now - armedAt >= SAME_AGAIN)) {
				armed = false;
				return true;
			}
			return false;
		}

		// Another speaker, or none: the next subtitle read is a new line whatever it says.
		void Clear()
		{
			last.clear();
			armed = false;
			wasTalking = false;
		}

		// A talk in the Dialogue Menu is under way, whose lines are the menu's own (MenuWatch): the subtitle is none of them,
		// and what it says as the talk ends (the speaker perhaps still at its goodbye) is no new line.
		void Hold(std::string_view a_text, bool a_talking)
		{
			last = SubtitleTime::Blank(a_text) ? std::string{} : std::string{ a_text };
			armed = false;
			wasTalking = a_talking;
		}

		// The watch turns to a speaker (a talk begins, or the session is new): what its subtitle says now is not sent, since
		// the engine keeps a speaker's last subtitle after the line ends (its goodbye, or an ambient line, from before this
		// talk), unless the speaker is saying it now (its greeting, begun on our player's activation before the watch
		// turned: the next Read that finds it talking sends it). A line it began at a_begunAt (its topic event, heard
		// before the watch turned to it) arms the watch as Begin does.
		void Prime(std::string_view a_text, std::optional<Clock::time_point> a_begunAt)
		{
			last = SubtitleTime::Blank(a_text) ? std::string{} : std::string{ a_text };
			armed = a_begunAt.has_value();
			armedAt = a_begunAt.value_or(Clock::time_point{});
			wasTalking = false;
		}

	private:
		std::string       last;
		bool              armed = false;
		bool              wasTalking = false;
		Clock::time_point armedAt{};
	};

	// The NPC's lines in a talk held in the Dialogue Menu. There the engine never sets the speaker's voiceSubtitle: the
	// words it puts up are the current response's of the menu's own dialogue (UpdateSoundCallBack +68E150 asks +5EDF10:
	// MenuTopicManager +0x38, its node at +0x40), and voiceSubtitle keeps an older line. Read each tick: which response is
	// current (item and node, compared only), and whether the speaker talks.
	class MenuWatch
	{
	public:
		struct At
		{
			const void*   item = nullptr;  // the menu's dialogue
			const void*   node = nullptr;  // its current response
			std::uint32_t info = 0;
			bool          first = false;   // the dialogue's first response

			bool operator==(const At&) const = default;
		};

		// True when a_at is a line that starts now: once for each response, as the speaker is heard to say it. a_talking must
		// be read after a_at: the engine ends a line (its voice done) before it moves on to the next response (+5EFDF0). A
		// dialogue's first response found with its speaker talking already may be up while words from before the talk are
		// still said: it waits while the info the speaker began last (a_begunInfo, 0: not known) is another one. The begin
		// event names the dialogue's own info (+5EFB90), as At does, also for an info that has another's responses (its
		// dataInfo, followed for the responses alone: +3F3300), so the line's own begin never holds it back.
		bool Read(const std::optional<At>& a_at, bool a_talking, std::uint32_t a_begunInfo)
		{
			if (current && current != a_at) {
				Leave();
			}
			if (unread && !a_talking) {
				++missed;  // it started and ended while the menu could not be read
			}
			unread = false;
			quiet = !a_talking;
			if (!a_at) {
				skip = false;
				return false;  // no line under way: the same dialogue made again in the same place is a new one
			}
			if (!current) {
				current = a_at;
			}
			if (said) {
				return false;
			}
			if (!a_talking) {
				silent = true;
				skip = false;
				return false;
			}
			if (a_at->first && !silent && a_begunInfo != 0 && a_begunInfo != a_at->info) {
				held = true;
				return false;
			}
			said = true;
			return !std::exchange(skip, false);
		}

		// The menu could not be read this tick (its lock is held elsewhere).
		void Unread(bool a_talking)
		{
			unread = unread || (quiet && a_talking);
			quiet = !a_talking;
		}

		// Lines of the talk that were never sent: one held back to its end, or one that started and ended unread. None should be.
		[[nodiscard]] std::uint64_t Missed() const { return missed; }

		// Another speaker, or none.
		void Clear()
		{
			Leave();
			unread = false;
			quiet = false;
		}

		// The session is new in the middle of a talk: a line being said now was said to the one before (kept over Clear, until
		// the watch reads the talk again).
		void SkipSaid()
		{
			skip = true;
		}

	private:
		void Leave()
		{
			missed += held && !said ? 1 : 0;
			current.reset();
			said = false;
			silent = false;
			held = false;
		}

		std::optional<At> current;
		std::uint64_t     missed = 0;
		bool              said = false;    // the current response was heard to start
		bool              silent = false;  // its speaker was silent since it became the current one
		bool              held = false;    // the current response waited for its speaker's earlier words
		bool              quiet = false;   // the speaker was silent at the last tick
		bool              unread = false;  // a line started in a tick the menu could not be read
		bool              skip = false;
	};

	// The lines the engine began (its topic events, TESTopicInfoEvent's begin), each speaker's last: when it began and
	// which topic info it is. A watch that turns to a speaker is armed by a line begun just before (BEGUN_RECENT: the
	// NPC's greeting may begin a frame or two before the menu is open), and a line whose response was not found is
	// matched to its end by the info its speaker last began.
	class Begins
	{
	public:
		static constexpr auto        BEGUN_RECENT = 1s;
		static constexpr std::size_t MAX = 32;

		struct Begun
		{
			Clock::time_point at{};
			std::uint32_t     info = 0;
		};

		void Note(std::uint32_t a_speaker, std::uint32_t a_info, Clock::time_point a_now)
		{
			if (a_speaker == 0) {
				return;
			}
			std::erase_if(last, [&](const Entry& a_e) { return a_e.speaker == a_speaker; });
			if (last.size() >= MAX) {
				last.erase(last.begin());  // the oldest
			}
			last.push_back({ a_speaker, { a_now, a_info } });
		}

		// The line a_speaker began last, at most a_within before a_now.
		[[nodiscard]] std::optional<Begun> Of(std::uint32_t a_speaker, Clock::time_point a_now, Clock::duration a_within) const
		{
			for (const auto& entry : last) {
				if (entry.speaker == a_speaker && a_now - entry.begun.at <= a_within) {
					return entry.begun;
				}
			}
			return std::nullopt;
		}

		void Clear() { last.clear(); }

	private:
		struct Entry
		{
			std::uint32_t speaker = 0;
			Begun         begun;
		};
		std::vector<Entry> last;
	};

	// Whether the engine's end of a line (its topic event's end, of info a_ended) ends the line we sent last of that
	// speaker (of info a_open): the same topic info, or one of them not known. The end of the info before (a greeting the
	// player cut short by picking a topic, its end fired once the answer's subtitle is up) is not the answer's end.
	[[nodiscard]] constexpr bool EndsLine(std::uint32_t a_open, std::uint32_t a_ended)
	{
		return a_open == 0 || a_ended == 0 || a_open == a_ended;
	}

	// ---- the topic our player picks -----------------------------------------------------------------------------------

	// Whether a topic of that DIALOGUE_TYPE (TESTopic::data.type; -1 for none) is one a player picks from the dialogue
	// menu: the menu lists branched topics only, player and command dialogue (kPlayerDialogue 0, kCommandDialogue 1, below
	// kBranchedTotal 2). A greeting (miscellaneous, 7), whose copy the engine stores at a talk's start (+5EF4C0), is not.
	[[nodiscard]] constexpr bool PickableType(int a_type)
	{
		return a_type >= 0 && a_type < 2;
	}

	// Our player's picks: the menu's rows it clicked, each said once with the row's own words. Never the topic the menu holds
	// as the one being answered (MenuTopicManager::lastSelectedDialogue): the engine puts topics there that nobody picked, a
	// talk's opening one (+5EF4C0; a forced greeting's may be a topic the player can pick) and the next one after an info that
	// goes on by itself (its invisible continue bit: +5EFE90), whose text is a label of the game's data.
	class Clicks
	{
	public:
		static constexpr std::size_t MAX = 8;

		void Click(std::string_view a_text)
		{
			if (!SubtitleTime::Blank(a_text) && clicked.size() < MAX) {
				clicked.emplace_back(a_text);
			}
		}

		// The clicks to say now, in order. a_open: the menu is open (still held then while the talk is not ours yet);
		// a_talking: the talk is ours, or was until this tick (a row whose click ends the talk may shut the menu before the
		// next tick). A click left when the talk is over is dropped, never said in the next one.
		std::vector<std::string> Take(bool a_open, bool a_talking)
		{
			if (a_talking) {
				return std::exchange(clicked, {});
			}
			if (!a_open) {
				clicked.clear();
			}
			return {};
		}

		void Clear() { clicked.clear(); }

	private:
		std::vector<std::string> clicked;
	};

	// ---- the talker's side: the talk as the session hears of it ------------------------------------------------------

	// Our player's talk with an NPC (its reference; 0: none), told to the session (Protocol::Talk): "on" when it starts
	// and again every REFRESH while it lasts, "off" LINGER after it ends (the NPC's goodbye is still said, and its lines
	// still pass), at once when another starts. The server's answer names who talks with it: another player's is busy,
	// once a talk (Heard: kBusy), and our game ends its own talk; nothing of it is said again, and its lines are not sent.
	class Claimer
	{
	public:
		static constexpr auto REFRESH = 5s;
		static constexpr auto LINGER = 2s;

		struct Say
		{
			std::uint32_t ref = 0;
			bool          on = true;
			bool operator==(const Say&) const = default;
		};

		enum class Heard
		{
			kIgnored,  // not about our talk now, or busy said already
			kGranted,  // ours
			kBusy,     // another player talks with it: end ours (once a talk)
		};

		// Once a tick, with the NPC our player talks with now: what to tell the session.
		std::vector<Say> Frame(std::uint32_t a_partner, Clock::time_point a_now)
		{
			std::vector<Say> out;
			if (a_partner != current) {
				if (current != 0 && !busy) {  // a busy talk was never ours: nothing of it lingers, no off is said
					if (lingering != 0 && lingering != current) {
						out.push_back({ lingering, false });  // the one before that: no linger left for it
					}
					lingering = current;
					lingerUntil = a_now + LINGER;
				}
				current = a_partner;
				busy = false;
				granted = false;
				if (current != 0) {
					if (lingering == current) {
						lingering = 0;  // back to the same NPC before its "off": still ours
					}
					out.push_back({ current, true });
					saidAt = a_now;
				}
			} else if (current != 0 && !busy && a_now - saidAt >= REFRESH) {
				out.push_back({ current, true });
				saidAt = a_now;
			}
			if (lingering != 0 && (a_now >= lingerUntil || lingering == current)) {
				if (lingering != current) {
					out.push_back({ lingering, false });
				}
				lingering = 0;
			}
			return out;
		}

		// The session's answer: who talks with a_ref (a_holder), we being a_us.
		Heard Answer(std::uint32_t a_ref, std::uint32_t a_holder, std::uint32_t a_us)
		{
			if (a_ref == 0 || a_ref != current || busy) {
				return Heard::kIgnored;
			}
			if (a_holder == a_us) {
				granted = true;
				return Heard::kGranted;
			}
			busy = true;
			holder = a_holder;
			return Heard::kBusy;
		}

		// Whether a line of a_speaker is ours to send: the NPC we talk with (not refused as busy) or the one whose goodbye
		// is still said.
		[[nodiscard]] bool Shares(std::uint32_t a_speaker) const
		{
			return a_speaker != 0 && ((a_speaker == current && !busy) || a_speaker == lingering);
		}

		// Whether our own lines (the topics our player picks) are sent: while we talk with an NPC that is not busy.
		[[nodiscard]] bool Talking() const { return current != 0 && !busy; }

		[[nodiscard]] std::uint32_t Current() const { return current; }
		[[nodiscard]] std::uint32_t Lingering() const { return lingering; }
		[[nodiscard]] bool          Busy() const { return busy; }
		[[nodiscard]] bool          Granted() const { return granted; }
		[[nodiscard]] std::uint32_t Holder() const { return busy ? holder : 0; }

		// The session ended (or a load took the world): nothing is ours, nothing is said.
		void Clear()
		{
			current = lingering = holder = 0;
			busy = granted = false;
		}

	private:
		std::uint32_t     current = 0;
		std::uint32_t     lingering = 0;
		std::uint32_t     holder = 0;
		bool              busy = false;
		bool              granted = false;
		Clock::time_point saidAt{};
		Clock::time_point lingerUntil{};
	};

	// ---- the NPC our player is about to talk with, and a menu with no speaker ------------------------------------------

	// Our player's activation of an actor starts its greeting at once (TESNPC::Activate, +3C05C0), before the Dialogue
	// Menu is open with it: the NPC our player talks with is the menu's speaker (MenuTopicManager::speaker) while it has
	// one, else the actor our player activated within ACTIVATED_FOR. A copy another game runs is left to its own AI from
	// that activation (NpcRules::CopyMode, kTalking), so its own update (Actor::Update, +67A7E0, which tends its voice's
	// sound) runs while its greeting is said, and not one tick after the menu opened.
	inline constexpr auto ACTIVATED_FOR = 2s;

	[[nodiscard]] inline std::uint32_t TalkTarget(std::uint32_t a_speaker, std::uint32_t a_activated, Clock::duration a_sinceActivated)
	{
		if (a_speaker != 0) {
			return a_speaker;
		}
		return a_activated != 0 && a_sinceActivated >= Clock::duration::zero() && a_sinceActivated <= ACTIVATED_FOR ? a_activated : 0;
	}

	// A Dialogue Menu open with no speaker: the engine ended the talk (MenuTopicManager's end, +5F0AD0, writes no
	// speaker, +5EE910) before the menu was there to close (it closes it, +98E450, only once the menu exists), so the
	// menu opens empty and stays: nothing in it can be said or picked. It is shut as the engine shuts it, at once, and
	// again every SHUT_AGAIN for as long as it is open: our player has no controls in it. Its NPC (the menu's last speaker,
	// or the actor our player activated) is still claimed for CLAIM_FOR: the session's answer that another player talks with
	// it is heard (busyClosed, and its notice) as for any talk of ours it ends.
	//
	// One such menu is no fault: our player talks again to the NPC spoken to last, whose voice is not done or whose talk a
	// fight just ended. The activation (+3C05C0) then opens the menu first and marks the NPC as one whose talk is still to
	// start (HighProcessData, +464); the NPC's own update (+704C70) starts it once the voice is done and a timer of up to
	// five seconds has run out, and takes the mark away. So a menu whose NPC has the mark is given WAIT_FOR, the timer and
	// a bit. It is still shut when that is over (an NPC that gets no update never starts), when the mark goes and no speaker
	// came, and when our player loses health: better no talk than being hit in a menu that shows nothing.
	class Speakerless
	{
	public:
		static constexpr auto        SHUT_AGAIN = 1s;
		static constexpr auto        WAIT_FOR = 7s;
		static constexpr auto        CLAIM_FOR = 2s;

		// Once a tick: whether to shut the menu now. a_npc: the NPC it was for (0: none known); a_coming: the game still has
		// that NPC's talk to start, read before a_hasSpeaker (the start sets the speaker first, then takes the mark away);
		// a_health: our player's.
		bool Frame(bool a_open, bool a_hasSpeaker, std::uint32_t a_npc, bool a_coming, float a_health, Clock::time_point a_now)
		{
			if (!a_open || a_hasSpeaker) {
				empty = false;
				shut = false;
				return false;
			}
			if (!std::exchange(empty, true)) {
				emptyAt = a_now;
				health = a_health;
			}
			const bool hurt = a_health < health;
			health = a_health;
			if (a_npc != 0) {
				claimed = a_npc;
				claimUntil = a_now + CLAIM_FOR;
			}
			if (shut ? a_now - shutAt < SHUT_AGAIN : a_coming && !hurt && a_now - emptyAt < WAIT_FOR) {
				return false;
			}
			shut = true;
			shutAt = a_now;
			return true;
		}

		// The NPC still claimed for a menu that had no speaker (0: none, or its time is over).
		[[nodiscard]] std::uint32_t Claimed(Clock::time_point a_now) const { return a_now < claimUntil ? claimed : 0; }

		void Clear()
		{
			empty = false;
			shut = false;
			claimed = 0;
			claimUntil = {};
		}

	private:
		bool              empty = false;  // open with no speaker, since emptyAt
		Clock::time_point emptyAt{};
		float             health = 0.0f;  // our player's, the tick before
		bool              shut = false;   // asked to go, last at shutAt
		Clock::time_point shutAt{};
		std::uint32_t     claimed = 0;
		Clock::time_point claimUntil{};
	};

	// ---- the hearer's side ---------------------------------------------------------------------------------------------

	// Which heard lines are shown: the same speaker saying the same thing again within REPEAT_WINDOW is skipped, and at
	// most MAX_SHOWN lines of one key in SHOW_WINDOW (a talker skipping through an NPC's lines says them faster than
	// anyone reads). The key names the talker and the speaker (KeyOf): two conversations near us, or an NPC and its
	// talker's own topics, each have a window of their own. At most MAX_KEPT lines are kept (the oldest go first).
	class Hearing
	{
	public:
		static constexpr auto        REPEAT_WINDOW = 5s;
		static constexpr auto        SHOW_WINDOW = 3s;
		static constexpr std::size_t MAX_SHOWN = 3;
		static constexpr std::size_t MAX_KEPT = 256;

		enum class Verdict
		{
			kShow,
			kRepeat,   // said just now by the same speaker
			kTooMany,  // MAX_SHOWN of this key in SHOW_WINDOW already
		};

		Verdict Judge(std::uint64_t a_key, std::string_view a_text, Clock::time_point a_now)
		{
			while (!shown.empty() && a_now - shown.front().at >= REPEAT_WINDOW) {
				shown.pop_front();
			}
			if (std::ranges::any_of(shown, [&](const Shown& a_s) { return a_s.key == a_key && a_s.text == a_text; })) {
				return Verdict::kRepeat;
			}
			const auto recent = std::ranges::count_if(shown, [&](const Shown& a_s) { return a_s.key == a_key && a_now - a_s.at < SHOW_WINDOW; });
			if (static_cast<std::size_t>(recent) >= MAX_SHOWN) {
				return Verdict::kTooMany;
			}
			if (shown.size() >= MAX_KEPT) {
				shown.pop_front();
			}
			shown.push_back({ a_key, std::string{ a_text }, a_now });
			return Verdict::kShow;
		}

		void Clear() { shown.clear(); }

	private:
		struct Shown
		{
			std::uint64_t     key = 0;
			std::string       text;
			Clock::time_point at{};
		};
		std::deque<Shown> shown;
	};

	// A line's key: the talker and the speaker (0 for the talker themselves).
	[[nodiscard]] constexpr std::uint64_t KeyOf(std::uint32_t a_player, std::uint32_t a_speaker)
	{
		return (std::uint64_t{ a_player } << 32) | a_speaker;
	}

	// Where a heard line's speaker is from our player: the speaker itself in our world (the NPC, or the talker's
	// stand-in for their own line), and the talker's stand-in. A distance is of the same space (cell or worldspace) only.
	struct Where
	{
		std::optional<float> speaker;  // none: not in our world, not loaded, or in another space
		std::optional<float> talker;
	};

	enum class Show
	{
		kSubtitle,  // in the game's subtitle area, over the speaker, as the game shows a nearby NPC's line
		kNotice,    // as a notice in the corner, "Name: line"
		kFar,       // nowhere: neither the speaker nor the talker is near our player
	};

	// How a heard line is shown. Near (HEAR_RANGE) is the speaker's distance when it is in our world, else the talker's
	// (a line of an NPC our game lacks is told by its name). The subtitle area shows it only over a speaker in our world,
	// and only as the game's own settings allow a nearby NPC's line: General Subtitles on, and our player in no
	// conversation of their own (the game then shows that conversation's lines alone); a notice otherwise.
	[[nodiscard]] inline Show HowToShow(const Where& a_where, bool a_generalSubtitles, bool a_inConversation)
	{
		const auto inRange = [](const std::optional<float>& a_d) { return a_d && std::isfinite(*a_d) && *a_d <= HEAR_RANGE; };
		if (a_where.speaker ? !inRange(a_where.speaker) : !inRange(a_where.talker)) {
			return Show::kFar;
		}
		if (!a_where.speaker || !a_generalSubtitles || a_inConversation) {
			return Show::kNotice;
		}
		return Show::kSubtitle;
	}

	// Whether a friend's line is taken down by the engine's own RemoveSubtitle, which takes every line of its speaker and
	// what is on screen of them. Not when the engine took it already, nor when the speaker is gone (the engine takes such
	// lines itself), nor over a line the speaker says of its own here: the engine takes both as that one ends, and taking
	// them now would cut it short. At the session's end or before a load (a_always) it goes whatever the speaker says.
	[[nodiscard]] constexpr bool TakesDown(bool a_speakerHere, bool a_listed, bool a_ownLine, bool a_always)
	{
		return a_speakerHere && a_listed && (!a_ownLine || a_always);
	}

	// A line's end heard from its talker (Protocol::Line::kEnd): its sound here is ended only when it has more than
	// END_KEEP still to play (the talker skipped it, or left the conversation), or its length is not known; one about
	// to end on its own plays out, since the end comes as late as the line did.
	inline constexpr auto END_KEEP = 750ms;
	[[nodiscard]] inline bool CutOnEnd(Clock::time_point a_started, std::optional<double> a_seconds, Clock::time_point a_now)
	{
		if (!a_seconds || !std::isfinite(*a_seconds) || *a_seconds <= 0.0) {
			return true;
		}
		const auto length = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(std::min(*a_seconds, 600.0)));
		return a_now + END_KEEP < a_started + length;
	}

	// ---- lines said near a player (protocol 40: Protocol::Line::kNear) ---------------------------------------------------

	// How near our player a line must be said to be sent (an NPC our game runs), and to be played here (our copy of the
	// speaker): about 43 m, as far as a voice carries through the game's dialogue output model before it fades out.
	inline constexpr float LINE_RANGE = 3000.0f;

	// An actor in the game's high process list, as the near watch sees it when it begins a line.
	struct NearActor
	{
		bool                 player = false;      // our own player (its lines are the topics it picks: the talk sends them)
		bool                 ourTalk = false;     // the NPC our player talks with, or whose goodbye lingers: the talk sends it
		bool                 othersCopy = false;  // a copy of an NPC another game runs: that game sends its lines
		bool                 runs = false;        // an NPC our game runs (NpcSync's book)
		bool                 shareable = false;   // one the session can name (a load-order reference, not a spawn or a runtime one)
		bool                 creature = false;    // a race our player can't talk with
		bool                 recorded = false;    // its line names a recording (a voice file, not a sound descriptor)
		std::optional<float> distance;            // from our player, in the same space; none: another space, or not loaded
	};

	enum class NearWhy
	{
		kSend,
		kPlayer,    // our player's: the talk's
		kOurTalk,   // our talk's NPC: the talk's watch sends it, with its end
		kCopy,      // another game runs it and sends it
		kNotRun,    // nobody runs it yet, or another game does: not ours to send
		kUnshared,  // a spawn or a runtime NPC: no other game can name it
		kFar,       // past LINE_RANGE, or in another space
		kCreature,  // a creature's growl: a sound descriptor, no recording and nothing to read (the sister project's rule)
	};

	// Whether a line an actor near us begins is ours to send: an NPC our game runs, out of our own talk, near our player,
	// one the others can name, and no creature's growl.
	[[nodiscard]] inline NearWhy JudgeNear(const NearActor& a_actor)
	{
		if (a_actor.player) {
			return NearWhy::kPlayer;
		}
		if (a_actor.ourTalk) {
			return NearWhy::kOurTalk;
		}
		if (a_actor.othersCopy) {
			return NearWhy::kCopy;
		}
		if (!a_actor.runs) {
			return NearWhy::kNotRun;
		}
		if (!a_actor.shareable) {
			return NearWhy::kUnshared;
		}
		if (!a_actor.distance || !std::isfinite(*a_actor.distance) || *a_actor.distance > LINE_RANGE) {
			return NearWhy::kFar;
		}
		if (a_actor.creature && !a_actor.recorded) {
			return NearWhy::kCreature;
		}
		return NearWhy::kSend;
	}

	// The lines every actor near us begins, read each tick from the engine's own state (the sister project's watch): a line
	// begins when the actor's voice goes from done to not done (its talking edge), or when its subtitle changes while it
	// talks (the next response of the same info); the subtitle the game keeps after a line ends is never one. The same
	// actor saying the same words again within REPEAT is not sent again (a hello said twice as a player walks by). Each
	// actor's watch is kept while it is seen; Forget drops one not seen for a while (it left the high process).
	class NearWatch
	{
	public:
		static constexpr auto        REPEAT = 5s;
		static constexpr std::size_t MAX_ACTORS = 256;

		enum class Read
		{
			kNone,    // no line begins
			kNew,     // a line to judge and send
			kRepeat,  // the same words again within REPEAT
		};

		Read See(std::uint32_t a_actor, std::string_view a_text, bool a_talking, Clock::time_point a_now)
		{
			auto it = std::ranges::find(actors, a_actor, &Entry::id);
			const bool fresh = it == actors.end();
			if (fresh) {
				if (actors.size() >= MAX_ACTORS) {
					actors.erase(std::ranges::min_element(actors, {}, &Entry::seen));
				}
				actors.push_back({ a_actor });
				it = std::prev(actors.end());
			}
			auto&      entry = *it;
			const bool began = a_talking && (fresh || !entry.talking);
			const bool changed = a_text != entry.text;
			entry.talking = a_talking;
			entry.seen = a_now;
			if (changed) {
				entry.text = std::string{ a_text };
			}
			if (!a_talking || SubtitleTime::Blank(a_text) || !(began || changed)) {
				return Read::kNone;
			}
			if (entry.sent == a_text && a_now - entry.sentAt < REPEAT) {
				return Read::kRepeat;
			}
			entry.sent = std::string{ a_text };
			entry.sentAt = a_now;
			return Read::kNew;
		}

		void Forget(Clock::time_point a_now, Clock::duration a_unseenFor)
		{
			std::erase_if(actors, [&](const Entry& a_e) { return a_now - a_e.seen >= a_unseenFor; });
		}

		void               Clear() { actors.clear(); }
		[[nodiscard]] auto Size() const { return actors.size(); }

	private:
		struct Entry
		{
			std::uint32_t     id = 0;
			std::string       text;
			bool              talking = false;
			Clock::time_point seen{};
			std::string       sent;
			Clock::time_point sentAt{};
		};
		std::vector<Entry> actors;
	};

	// A friend's line said near them (kNear), as this game hears it: from our copy of the speaker only (a line of an NPC
	// this game has no copy of here is never a notice: chatter is no news), never when our copy says a line of its own
	// (it runs its own AI a moment: the engine's voice is the one heard) or when it is the NPC our player talks with (our
	// talk says its lines), and only within LINE_RANGE. Its text goes in the subtitle area as the game shows a nearby
	// NPC's line (General Subtitles on, within HEAR_RANGE, our player in no conversation); otherwise only its voice.
	struct NearHeard
	{
		std::optional<float> distance;  // our copy of the speaker, from our player; none: not here
		bool                 saysItself = false;
		bool                 ourTalk = false;
	};

	enum class NearHear
	{
		kVoice,          // played; its text not shown (the game would not show a nearby line now)
		kVoiceSubtitle,  // played, and its text in the subtitle area over our copy
		kNoSpeaker,
		kFar,
		kSaysItself,
		kOurTalk,
	};

	[[nodiscard]] inline NearHear HearNear(const NearHeard& a_heard, bool a_generalSubtitles, bool a_inConversation)
	{
		if (!a_heard.distance || !std::isfinite(*a_heard.distance)) {
			return NearHear::kNoSpeaker;
		}
		if (*a_heard.distance > LINE_RANGE) {
			return NearHear::kFar;
		}
		if (a_heard.ourTalk) {
			return NearHear::kOurTalk;
		}
		if (a_heard.saysItself) {
			return NearHear::kSaysItself;
		}
		return *a_heard.distance <= HEAR_RANGE && a_generalSubtitles && !a_inConversation ? NearHear::kVoiceSubtitle : NearHear::kVoice;
	}

	// A friend's line of their talk with an NPC (kRef) is not shown when our copy of that NPC says the same line itself
	// now (its own AI ran a moment: the engine's voice is heard, the friend's would say the same over it). A line of its
	// own that is another one is no reason: the rig saw a talk's greeting heard and never shown as the talker's game took
	// the NPC over, our copy still saying a line of its own from when this game ran it. Compared in any case, less the
	// blanks at either end.
	[[nodiscard]] inline bool SelfSaysSame(std::string_view a_ownSubtitle, std::string_view a_friendLine)
	{
		const auto trim = [](std::string_view a_text) {
			const auto blank = [](char a_c) { return a_c == ' ' || a_c == '\t' || a_c == '\r' || a_c == '\n'; };
			while (!a_text.empty() && blank(a_text.front())) {
				a_text.remove_prefix(1);
			}
			while (!a_text.empty() && blank(a_text.back())) {
				a_text.remove_suffix(1);
			}
			return a_text;
		};
		const auto own = trim(a_ownSubtitle);
		const auto theirs = trim(a_friendLine);
		return !own.empty() && std::ranges::equal(own, theirs, [](char a, char b) {
			return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
		});
	}
}
