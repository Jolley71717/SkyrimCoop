#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// When a save of ours is really on the disk. The game writes the world into memory first (SKSE's kSaveGame, then its
// co-save), and the .ess after it: a manual save's before the game's Save returns, a quick or an autosave's on another
// thread, later. It writes <name>.ess.tmp, closes it, and only after a good write renames it to <name>.ess (+626380, ID
// 35773; SE +589F40, 34863), so that name with a new write time is the whole file; after an error an older file of that
// name stays as it was. The co-save proves nothing: it comes first.
//
// So: Begin at kSaveGame, with the file's write time then (a name can be used again); Written with what the co-save said;
// Check a few times a second, which gives back what is on the disk by now. One not there in LIMIT counts as not made.
// Kept free of the game and of the disk so it can be tested (tests/DropTests.cpp).
template <class T>
class SaveWatch
{
public:
	using Clock = std::chrono::steady_clock;
	using Stamp = std::optional<std::int64_t>;  // a file's write time; none: no such file
	static constexpr auto        LIMIT = std::chrono::seconds(30);
	static constexpr std::size_t MOST = 16;

	void Begin(std::string a_file, Stamp a_before)
	{
		begun = Save{ .file = std::move(a_file), .before = a_before };
	}

	// The co-save of the save begun last is written, and holds a_what.
	void Written(T a_what, Clock::time_point a_now)
	{
		if (!begun) {
			return;
		}
		begun->what = std::move(a_what);
		begun->at = a_now;
		if (saves.size() >= MOST) {
			saves.erase(saves.begin());
		}
		saves.push_back(std::move(*begun));
		begun.reset();
	}

	// What the saves hold that are on the disk since the last look, the oldest first. a_stamp(file): its write time now.
	template <class Fn>
	[[nodiscard]] std::vector<T> Check(Clock::time_point a_now, Fn&& a_stamp)
	{
		std::vector<T> made;
		for (std::size_t i = 0; i < saves.size();) {
			// Two under one name: the first new file is the first one's.
			bool first = true;
			for (std::size_t j = 0; j < i; ++j) {
				first = first && saves[j].file != saves[i].file;
			}
			const Stamp now = first ? a_stamp(saves[i].file) : Stamp{};
			if (first && now && now != saves[i].before) {
				for (std::size_t j = i + 1; j < saves.size(); ++j) {
					if (saves[j].file == saves[i].file) {
						saves[j].before = now;
					}
				}
				made.push_back(std::move(saves[i].what));
			} else if (a_now - saves[i].at < LIMIT) {
				++i;
				continue;
			} else {
				++failed;
			}
			saves.erase(saves.begin() + static_cast<std::ptrdiff_t>(i));
		}
		return made;
	}

	[[nodiscard]] std::size_t   Waiting() const { return saves.size(); }
	[[nodiscard]] std::uint64_t Failed() const { return failed; }  // never seen on the disk
	void                        Clear()
	{
		begun.reset();
		saves.clear();
	}

private:
	struct Save
	{
		std::string       file;
		Stamp             before;
		T                 what{};
		Clock::time_point at{};
	};
	std::optional<Save> begun;
	std::vector<Save>   saves;
	std::uint64_t       failed = 0;
};
