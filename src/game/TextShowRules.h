#pragma once

#include "Text.h"
#include "game/MenuModel.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

// Texts put on the screen for a picture, without what they tell having happened (TextShow.h, the developer channel's `texts`
// and `menu page`): the values their placeholders get, the letters a language needs beyond plain ones, what comes when, and
// the pages' made-up session. No game here, so the tests run all of it. Every name in it is one of the game's own people.
namespace TextShowRules
{
	using Clock = std::chrono::steady_clock;

	inline constexpr auto        PAUSE = std::chrono::seconds{ 6 };
	inline constexpr int         LONGEST_PAUSE = 60;
	inline constexpr std::size_t LETTERS_A_LINE = 40;

	[[nodiscard]] inline std::string Sample(std::string_view a_name)
	{
		static constexpr std::pair<std::string_view, std::string_view> VALUES[] = { { "player", "Lydia" }, { "name", "Lydia" }, { "host", "Lydia" }, { "speaker", "Lydia" }, { "other", "Serana" },
			{ "players", "Lydia, Serana" }, { "names", "Lydia, Serana" }, { "place", "Whiterun" }, { "item", "Iron Sword" }, { "key", "F6" }, { "file", "SkyrimCoop-report-20270101-120000.zip" },
			{ "version", "0.4.1" }, { "mods", "Example.esp" }, { "plugin", "Example.esp" }, { "line", "Example." } };
		const auto it = std::ranges::find(VALUES, a_name, &std::pair<std::string_view, std::string_view>::first);
		return std::string{ it != std::end(VALUES) ? it->second : a_name == "join" ? std::string_view{} : std::string_view{ "12" } };
	}

	// A text in the current language, with values in its placeholders.
	[[nodiscard]] inline std::string Line(std::string_view a_key)
	{
		const auto             text = Text::Get(a_key);
		std::vector<Text::Arg> args;
		for (const auto& name : Text::Placeholders(text)) {
			args.emplace_back(name, name == "join" ? Text::Get("menu.join") : Sample(name));
		}
		return Text::Expand(text, args);
	}

	[[nodiscard]] inline bool Known(std::string_view a_key)
	{
		return std::ranges::any_of(Text::English(), [&](const Text::Entry& a_entry) { return a_entry.key == a_key; });
	}

	// Every letter and mark in the current language's texts that plain English has not, each once, in lines short enough for the
	// HUD. Without the thousands of Chinese and Japanese signs, of which the texts themselves show enough.
	[[nodiscard]] inline std::vector<std::string> Letters()
	{
		std::set<std::uint32_t> found;
		for (const auto& entry : Text::English()) {
			const auto text = Text::Get(entry.key);
			for (std::size_t i = 0; i < text.size();) {
				const auto    lead = static_cast<unsigned char>(text[i]);
				const auto    size = lead < 0x80 ? 1u : lead < 0xE0 ? 2u : lead < 0xF0 ? 3u : 4u;
				std::uint32_t letter = lead < 0x80 ? lead : lead & (0xFFu >> (size + 1));
				for (std::size_t n = 1; n < size && i + n < text.size(); ++n) {
					letter = letter << 6 | (static_cast<unsigned char>(text[i + n]) & 0x3Fu);
				}
				i += size;
				const bool sign = (letter >= 0x3040 && letter < 0xFF00) || letter >= 0x10000;
				if (letter >= 0x80 && !sign) {
					found.insert(letter);
				}
			}
		}
		std::vector<std::string> lines;
		std::size_t              count = 0;
		for (const auto letter : found) {
			if (count++ % LETTERS_A_LINE == 0) {
				lines.emplace_back();
			}
			auto& line = lines.back();
			if (letter < 0x800) {
				line += static_cast<char>(0xC0 | letter >> 6);
			} else {
				line += static_cast<char>(0xE0 | letter >> 12);
				line += static_cast<char>(0x80 | (letter >> 6 & 0x3F));
			}
			line += static_cast<char>(0x80 | (letter & 0x3F));
			line += ' ';
		}
		return lines;
	}

	// What `texts` was asked to show, a word each: a text's key, all that start alike ("notice.*"), "letters", or a language to
	// go on in ("lang:de").
	struct Step
	{
		enum class Kind : std::uint8_t
		{
			kText,
			kLetters,
			kLanguage,
		};
		Kind        kind = Kind::kText;
		std::string word;  // the key, or the language's code

		friend bool operator==(const Step&, const Step&) = default;
	};

	// Nothing, and the word that is wrong in a_wrong, when one is.
	[[nodiscard]] inline std::optional<std::vector<Step>> Steps(const std::vector<std::string_view>& a_words, std::string& a_wrong)
	{
		std::vector<Step> steps;
		for (const auto word : a_words) {
			const auto before = steps.size();
			if (word == "letters") {
				steps.push_back({ Step::Kind::kLetters, {} });
			} else if (word.starts_with("lang:")) {
				if (const auto code = Text::CodeFor(word.substr(5)); Text::IsFileCode(code)) {
					steps.push_back({ Step::Kind::kLanguage, code });
				}
			} else if (word.ends_with(".*")) {
				for (const auto& entry : Text::English()) {
					if (entry.key.starts_with(word.substr(0, word.size() - 1))) {
						steps.push_back({ Step::Kind::kText, std::string{ entry.key } });
					}
				}
			} else if (Known(word)) {
				steps.push_back({ Step::Kind::kText, std::string{ word } });
			}
			if (steps.size() == before) {
				a_wrong = word;
				return std::nullopt;
			}
		}
		return steps;
	}

	// What comes when: a step, then the pause. A language takes no time of its own.
	class Show
	{
	public:
		void Start(std::vector<Step> a_steps, std::chrono::seconds a_pause)
		{
			steps.assign(std::make_move_iterator(a_steps.begin()), std::make_move_iterator(a_steps.end()));
			pause = a_pause;
			next = {};
			running = true;
		}

		// The next step, once it is due.
		[[nodiscard]] std::optional<Step> Next(Clock::time_point a_now)
		{
			if (steps.empty() || a_now < next) {
				return std::nullopt;
			}
			auto step = std::move(steps.front());
			steps.pop_front();
			if (step.kind != Step::Kind::kLanguage) {
				next = a_now + pause;
			}
			return step;
		}

		// True once, when the last text has had its pause: the player's own language comes back.
		[[nodiscard]] bool Done(Clock::time_point a_now)
		{
			return running && steps.empty() && a_now >= next && std::exchange(running, false);
		}

		void Stop()
		{
			steps.clear();
			next = {};
		}

		[[nodiscard]] std::size_t Left() const { return steps.size(); }

	private:
		std::deque<Step>     steps;
		std::chrono::seconds pause{};
		Clock::time_point    next{};
		bool                 running = false;
	};

	// A page of the menu with a session that isn't there: the two whose text has more than three lines.
	struct Page
	{
		std::string name;    // "lost": a player whose connection was lost while they wait for the host; "opening": the first page there
		std::string notice;  // a text's key, "" for none
	};

	[[nodiscard]] inline bool IsPage(std::string_view a_name) { return a_name == "lost" || a_name == "opening"; }

	// The rows to choose, from the first page.
	[[nodiscard]] inline std::vector<std::string_view> Path(const Page& a_page)
	{
		return a_page.name == "lost" ? std::vector<std::string_view>{ "requests", "request:1" } : std::vector<std::string_view>{};
	}

	[[nodiscard]] inline MenuModel::World World(const Page& a_page)
	{
		MenuModel::World world;
		world.role = MenuModel::Role::kHost;
		world.welcomed = true;
		world.inWorld = true;
		world.steam = true;
		world.lobby = true;
		world.others = { { .id = 2, .name = "Lydia" }, { .id = 3, .name = "Serana" } };
		if (a_page.name == "lost") {
			world.requests = { { .number = 1, .name = "Aela", .account = "aela", .steam = true, .steamFriend = true, .away = true } };
		} else {
			world.apart = true;
			world.opening = "Serana";
		}
		if (!a_page.notice.empty()) {
			world.notice = Line(a_page.notice);
		}
		return world;
	}

	// From the first page to a_page, as the keys go. What a row would ask the game for is dropped. False when a row isn't there.
	inline bool Walk(MenuModel::Model& a_model, const Page& a_page)
	{
		const auto world = World(a_page);
		a_model.Open();
		for (const auto id : Path(a_page)) {
			const auto on = [&] {
				const auto view = a_model.Show(world);
				return !view.rows.empty() && view.rows[view.focus].id == id;
			};
			for (auto left = a_model.Show(world).rows.size(); left != 0 && !on(); --left) {
				(void)a_model.Press(MenuModel::Key::kDown, world);
			}
			if (!on()) {
				return false;
			}
			(void)a_model.Press(MenuModel::Key::kSelect, world);
		}
		return true;
	}
}
