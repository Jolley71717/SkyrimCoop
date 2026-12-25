#include "game/TextShow.h"

#include "DevLine.h"
#include "Text.h"
#include "game/TextShowRules.h"

#include <charconv>
#include <format>

namespace TextShow
{
	namespace
	{
		using TextShowRules::Clock;
		using TextShowRules::Step;

		TextShowRules::Show show;

		void Put(const std::string& a_text) { RE::SendHUDMessage::ShowHUDMessage(a_text.c_str()); }

		void Do(const Step& a_step)
		{
			switch (a_step.kind) {
			case Step::Kind::kText:
				Put(TextShowRules::Line(a_step.word));
				break;
			case Step::Kind::kLetters:
				for (const auto& line : TextShowRules::Letters()) {
					Put(line);
				}
				break;
			case Step::Kind::kLanguage:
				Text::Load(a_step.word);
				break;
			}
		}

		// draws=0: the game's font lacks this language's letters, so boxes are no fault of the text's.
		std::string State() { return std::format("left={} lang={} draws={}", show.Left(), Text::Language(), Text::GameDraws(Text::Language()) ? 1 : 0); }
	}

	void Frame()
	{
		const auto now = Clock::now();
		while (const auto step = show.Next(now)) {
			Do(*step);
		}
		if (show.Done(now)) {
			Text::Load();
		}
	}

	std::string Command(std::string_view a_args)
	{
		constexpr auto USAGE = "error: usage: texts [say <what> [...] | run <seconds> <what> [...] | stop], what: a key, notice.*, letters, lang:<code>";
		auto           words = DevLine::Words(a_args);
		if (words.empty()) {
			return State();
		}
		if (words[0] == "stop" && words.size() == 1) {
			show.Stop();
			return "stopping";
		}
		std::size_t from = 1;
		auto        pause = TextShowRules::PAUSE;
		if (words[0] == "run" && words.size() > 2) {
			int        seconds = 0;
			const auto [end, error] = std::from_chars(words[1].data(), words[1].data() + words[1].size(), seconds);
			if (error != std::errc{} || end != words[1].data() + words[1].size() || seconds < 1 || seconds > TextShowRules::LONGEST_PAUSE) {
				return USAGE;
			}
			pause = std::chrono::seconds{ seconds };
			from = 2;
		} else if (words[0] != "say" || words.size() < 2) {
			return USAGE;
		}
		std::string wrong;
		auto        steps = TextShowRules::Steps({ words.begin() + static_cast<std::ptrdiff_t>(from), words.end() }, wrong);
		if (!steps) {
			return std::format("error: no such text or language: {}", wrong);
		}
		show.Start(std::move(*steps), pause);
		return State();
	}
}
