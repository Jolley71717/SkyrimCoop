#pragma once

#include "Protocol.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <map>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

// Altars that take armor or weapons (docs/DESIGN.md, "Altars that take armor or weapons"), the rules, free of the game:
// tests/AltarTests.cpp.
//
// A friend's use of an altar is made here by their stand-in, so the altar's own script runs here too, and it looks for the
// thing on this game's player. A gem or a key is lent for that while (UseRules::Loans). A mask or a sword never is: a script
// takes "one of this form", and could take the one our player wears or has tempered. So nothing is lent, and the run a friend's
// use began is answered instead: it is told what the friend held, and what it takes or gives back is the friend's, never ours.
namespace AltarRules
{
	using Protocol::LentItem;

	// What an altar has of one form in one use of it.
	struct Held
	{
		std::uint32_t base = 0;
		std::uint32_t count = 0;
		std::uint32_t via = 0;  // by which reference's use it was laid (Laid); 0: the altar's own

		bool operator==(const Held&) const = default;
	};

	// The most uses remembered, over all altars and friends (past it the oldest is forgotten), and runs of one.
	inline constexpr std::size_t MAX_USES = 64;
	inline constexpr std::size_t MAX_STACKS = 16;

	enum class Take : std::uint8_t
	{
		kGame,    // none of ours to judge: the game's own call
		kAnswer,  // left out, and answered as if it were done
	};

	struct Count
	{
		Take          take = Take::kGame;
		std::uint32_t count = 0;

		bool operator==(const Count&) const = default;
	};

	// The uses friends made of altars here, and the runs of the altars' scripts each began. A run is one stack of the script
	// engine, told by who used the altar as its first function says it (the friend's stand-in), so our own player's use at the
	// same moment is another one. Two scripts on one altar are two runs of one use: what one takes, the other finds gone.
	class Uses
	{
	public:
		// A friend's stand-in uses an altar now. a_named: the armor, weapons and ammunition the altar's scripts name here; a_held:
		// what the friend's game says they held of anything. What is named and not said, they had none of. a_nobody: a run of our own
		// that brings the altar to the session's word: nobody's, so all it asks for is answered, named or not.
		void Begin(std::uint32_t a_altar, std::uint32_t a_standIn, const std::vector<std::uint32_t>& a_named, const std::vector<LentItem>& a_held, bool a_nobody = false)
		{
			One use{ .altar = a_altar, .standIn = a_standIn, .nobody = a_nobody };
			for (const auto base : a_named) {
				if (base != 0 && std::ranges::find(use.held, base, &Held::base) == use.held.end()) {
					const auto it = std::ranges::find(a_held, base, &LentItem::base);
					use.held.push_back({ base, it != a_held.end() ? it->count : 0u });
				}
			}
			if (use.held.empty() && !a_nobody) {
				return;  // no altar of this kind: all of it is the game's
			}
			if (uses.size() >= MAX_USES) {
				uses.pop_front();
			}
			uses.push_back(std::move(use));
		}

		// A run asks for something the first time: its first function is a_altar's, used by a_user. True: it is a friend's, of their
		// newest use of that altar. One known already stays what it was: a script may write over who used it.
		bool Runs(std::uint32_t a_stack, std::uint32_t a_altar, std::uint32_t a_user)
		{
			if (Of(a_stack)) {
				return true;
			}
			const auto it = std::find_if(uses.rbegin(), uses.rend(), [&](const One& a_u) { return a_u.altar == a_altar && a_u.standIn == a_user; });
			if (it == uses.rend() || it->stacks.size() >= MAX_STACKS) {
				return false;
			}
			it->stacks.push_back(a_stack);
			return true;
		}

		// Whether a run is a friend's (kFriend) or nobody's; none for one that is neither.
		[[nodiscard]] std::optional<bool> Nobody(std::uint32_t a_stack)
		{
			const auto use = Of(a_stack);
			return use ? std::optional{ use->nobody } : std::nullopt;
		}

		// The run asks how many of a_base our player (or the stand-in) has.
		[[nodiscard]] Count Asked(std::uint32_t a_stack, std::uint32_t a_base)
		{
			const auto held = Find(a_stack, a_base);
			return held ? Count{ Take::kAnswer, held->count } : Other(a_stack);
		}

		// The run takes a_count of a_base from them: how many the friend gave.
		Count Taken(std::uint32_t a_stack, std::uint32_t a_base, std::uint32_t a_count)
		{
			const auto held = Find(a_stack, a_base);
			if (!held) {
				return Other(a_stack);
			}
			const auto n = (std::min)(held->count, a_count);
			held->count -= n;
			return { Take::kAnswer, n };
		}

		// The run hands a_count of a_base over: the friend has them back in their own game, and our player gets none.
		Count Given(std::uint32_t a_stack, std::uint32_t a_base, std::uint32_t a_count)
		{
			const auto held = Find(a_stack, a_base);
			if (!held) {
				return Other(a_stack);
			}
			const auto n = (std::min)(a_count, (std::numeric_limits<std::uint32_t>::max)() - held->count);
			held->count += n;
			return { Take::kAnswer, n };
		}

		[[nodiscard]] std::size_t Size() const { return uses.size(); }
		// A load, or the session's end: a stack's number says nothing after it.
		void Clear() { uses.clear(); }

	private:
		struct One
		{
			std::uint32_t              altar = 0;
			std::uint32_t              standIn = 0;
			bool                       nobody = false;
			std::vector<Held>          held;
			std::vector<std::uint32_t> stacks;
		};

		// Of a form the altar does not name: the game's, but nothing in a run that is nobody's.
		Count Other(std::uint32_t a_stack)
		{
			const auto use = Of(a_stack);
			return use && use->nobody ? Count{ Take::kAnswer, 0 } : Count{};
		}
		One* Of(std::uint32_t a_stack)
		{
			const auto it = std::ranges::find_if(uses, [&](const One& a_u) { return std::ranges::find(a_u.stacks, a_stack) != a_u.stacks.end(); });
			return it != uses.end() ? &*it : nullptr;
		}
		Held* Find(std::uint32_t a_stack, std::uint32_t a_base)
		{
			const auto use = Of(a_stack);
			if (!use) {
				return nullptr;
			}
			const auto it = std::ranges::find(use->held, a_base, &Held::base);
			return it != use->held.end() ? &*it : nullptr;
		}

		std::deque<One> uses;
	};

	// A pedestal's script uses the altar in turn, so the altar's own run names the pedestal as its user, whoever pressed there.
	// Whose run that is, by the uses noted here: a friend's (or nobody's) at such a pedestal, and our own player's.
	class Passed
	{
	public:
		using Clock = std::chrono::steady_clock;
		// A run may begin this long after its use, so our own use right after a friend's may meet theirs: it is taken for the
		// friend's, and takes nothing of ours.
		static constexpr auto        SURE = std::chrono::seconds(3);
		static constexpr std::size_t MOST = 128;

		void Begin(std::uint32_t a_altar, std::uint32_t a_via, Clock::time_point a_now)
		{
			std::erase_if(uses, [&](const One& a_u) { return a_u.altar == a_altar && a_u.via == a_via; });
			if (uses.size() >= MOST) {
				uses.pop_front();
			}
			uses.push_back({ a_altar, a_via, a_now });
		}
		void Ours(std::uint32_t a_altar, std::uint32_t a_via, Clock::time_point a_now)
		{
			std::erase_if(uses, [&](const One& a_u) { return a_u.altar == a_altar && a_u.via == a_via && a_now - a_u.at >= SURE; });
		}
		// Whether a run of a_altar's script that names a_via as its user is not our player's.
		[[nodiscard]] bool Friends(std::uint32_t a_altar, std::uint32_t a_via) const
		{
			return std::ranges::any_of(uses, [&](const One& a_u) { return a_u.altar == a_altar && a_u.via == a_via; });
		}
		void Clear() { uses.clear(); }

	private:
		struct One
		{
			std::uint32_t     altar = 0;
			std::uint32_t     via = 0;
			Clock::time_point at{};
		};
		std::deque<One> uses;
	};

	// The most forms one altar's word names, and altars kept.
	inline constexpr std::size_t MAX_LAID = Protocol::MAX_ALTAR_THINGS;
	inline constexpr std::size_t MAX_ALTARS = Protocol::MAX_ALTARS;

	// What lies on each altar as this game's own scripts have it, and as the session has it: the word is what lies there after
	// the use, not the use, so a friend who joins later, or was elsewhere, gets it too. Where the two differ, the altar's own
	// script is run once more here by nobody, told of what is missing (it takes it) or of nothing (it gives it back).
	//
	// Nothing of our player's is lost by it. What lies here is the group's once the session was told of it, or once a friend laid
	// it. What our player laid and nobody was told of, what lay there before anybody looked, and what the altar hands out of its
	// own (Konahrik) are ours: a friend's use here that takes such a thing out of our altar owes it back to the altar, and a run
	// by nobody that gives it back gives it to our player.
	class Laid
	{
	public:
		using Things = std::vector<Held>;  // by form, none with a count of 0

		// Whose use began the run.
		enum class Who : std::uint8_t
		{
			kOurs,
			kFriend,
			kNobody,
		};

		// Whose the thing is that an altar gives.
		enum class Goes : std::uint8_t
		{
			kGame,    // our own use: the game's own call
			kNobody,  // the friend has it in their own game, or it stays the altar's
			kOurs,    // our player's: to be handed to them
		};

		struct Run
		{
			std::uint32_t via = 0;  // the reference whose use is the script's to hear of; 0: the altar's own
			Things        held;     // what it is told is held

			bool operator==(const Run&) const = default;
		};

		// This game's script took a_thing at an altar (by a_thing.via's use). True: the session is to hear of it.
		bool Took(std::uint32_t a_altar, Held a_thing, Who a_who)
		{
			const auto altar = a_thing.base != 0 && a_thing.count != 0 ? At(a_altar) : nullptr;
			if (!altar) {
				return false;
			}
			if (a_who == Who::kNobody) {
				if (const auto it = std::ranges::find(altar->back, a_thing.base, [](const Back& a_b) { return a_b.thing.base; }); it != altar->back.end()) {
					const auto n = (std::min)(it->thing.count, a_thing.count);
					if (it->laid) {
						Lay(*altar, { a_thing.base, n, it->thing.via }, true);  // as it lay there
					}
					it->thing.count -= n;
					if (it->thing.count == 0) {
						altar->back.erase(it);
					}
					a_thing.count -= n;
					if (a_thing.count == 0) {
						return false;
					}
				}
			}
			Lay(*altar, a_thing, a_who == Who::kOurs);
			altar->via = a_thing.via;
			return a_who == Who::kOurs;
		}

		struct Gives
		{
			Goes goes = Goes::kGame;
			bool say = false;   // the session is to hear of it
			bool owed = false;  // it is owed back to the altar (Owes)

			bool operator==(const Gives&) const = default;
		};

		// ... or gave it. One that gives what nobody saw laid has no less now: it was its own, or lay there unknown.
		Gives Gave(std::uint32_t a_altar, Held a_thing, Who a_who)
		{
			const auto altar = a_thing.base != 0 && a_thing.count != 0 ? At(a_altar) : nullptr;
			if (!altar) {
				return { a_who == Who::kOurs ? Goes::kGame : Goes::kOurs };  // not known whose: never lost
			}
			const auto it = std::ranges::find(altar->here, a_thing.base, [](const Lies& a_l) { return a_l.thing.base; });
			const bool lay = it != altar->here.end();
			const bool shared = lay && it->shared;
			const auto by = lay ? it->thing.via : a_thing.via;  // it is laid again as it was laid
			if (lay) {
				it->thing.count -= (std::min)(it->thing.count, a_thing.count);
				if (it->thing.count == 0) {
					altar->here.erase(it);
				}
				altar->via = a_thing.via;
			}
			if (a_who == Who::kOurs) {
				return { Goes::kGame, lay };
			}
			if (shared) {
				return { Goes::kNobody };
			}
			if (a_who == Who::kNobody || altar->back.size() >= MAX_LAID) {
				return { Goes::kOurs };
			}
			altar->back.push_back({ { a_thing.base, a_thing.count, by }, lay });
			return { Goes::kNobody, false, true };
		}

		// What lies there: said to the session after our own player's use that took or gave something, nothing left included.
		[[nodiscard]] Things Here(std::uint32_t a_altar) const
		{
			Things     out;
			const auto it = altars.find(a_altar);
			if (it != altars.end()) {
				for (const auto& one : it->second.here) {
					out.push_back(one.thing);
				}
			}
			return out;
		}
		// ... by which reference's use it came to be so.
		[[nodiscard]] std::uint32_t Via(std::uint32_t a_altar) const
		{
			const auto it = altars.find(a_altar);
			return it != altars.end() ? it->second.via : 0;
		}

		// The session is told what lies there: it is the word, and the group's now.
		void Said(std::uint32_t a_altar)
		{
			if (const auto altar = At(a_altar)) {
				altar->word = Here(a_altar);
				altar->wordVia = altar->via;
				altar->heard = true;
				altar->tries.clear();
				for (auto& one : altar->here) {
					one.shared = true;
				}
			}
		}

		// The session's word on an altar, the newest. a_ours: our own player's, come back after a load or a welcome. True: it is ours
		// and not what lies here, so our load undid it: the session is to hear what lies here now, and nothing is made of the word.
		bool Heard(std::uint32_t a_altar, std::uint32_t a_via, Things a_laid, bool a_ours)
		{
			std::erase_if(a_laid, [](const Held& a_h) { return a_h.base == 0 || a_h.count == 0; });
			if (a_laid.size() > MAX_LAID) {
				a_laid.resize(MAX_LAID);
			}
			std::ranges::sort(a_laid, {}, &Held::base);
			const auto altar = At(a_altar);
			if (!altar) {
				return false;
			}
			if (a_ours) {
				if (!Same(a_laid, Here(a_altar))) {
					return true;
				}
				for (auto& one : altar->here) {
					one.shared = true;
				}
			}
			altar->word = std::move(a_laid);
			altar->wordVia = a_via;
			altar->heard = true;
			altar->tries.clear();
			return false;
		}

		// The run that brings this game nearer to what it is to be. None: all agrees, there is no word, or it was tried as often as
		// it may be. First what a friend's use took out of our altar, then what is too much (told of nothing), then what is missing.
		[[nodiscard]] std::optional<Run> Owes(std::uint32_t a_altar) const
		{
			const auto next = Next(a_altar);
			return next ? std::optional{ next->run } : std::nullopt;
		}
		// That run is begun.
		void Tried(std::uint32_t a_altar)
		{
			const auto next = Next(a_altar);
			if (!next) {
				return;
			}
			auto& altar = altars.find(a_altar)->second;
			if (next->back) {
				++altar.back[*next->back].tries;
			} else {
				++altar.tries[next->run.via];
			}
		}

		// What the altar would not take back after all its runs: our player's now. Out of the book.
		[[nodiscard]] Things GivenUp(std::uint32_t a_altar)
		{
			Things     out;
			const auto it = altars.find(a_altar);
			if (it != altars.end()) {
				std::erase_if(it->second.back, [&](const Back& a_b) {
					if (a_b.tries >= MOST_TRIES) {
						out.push_back(a_b.thing);
					}
					return a_b.tries >= MOST_TRIES;
				});
			}
			return out;
		}

		// The altars that may owe something (Owes, GivenUp).
		[[nodiscard]] std::vector<std::uint32_t> Open() const
		{
			std::vector<std::uint32_t> out;
			for (const auto& [ref, altar] : altars) {
				if (!altar.back.empty() || Next(ref)) {
					out.push_back(ref);
				}
			}
			std::ranges::sort(out);
			return out;
		}

		// Those the session has no word on and something lies on: the host's world's, for its record.
		[[nodiscard]] std::vector<std::uint32_t> Unsaid() const
		{
			std::vector<std::uint32_t> out;
			for (const auto& [ref, altar] : altars) {
				if (!altar.heard && !altar.here.empty()) {
					out.push_back(ref);
				}
			}
			std::ranges::sort(out);
			return out;
		}

		// The session's words go with it, and what our player laid is theirs again; what lies here stays this world's.
		void LeaveSession()
		{
			std::erase_if(altars, [](auto& a_a) {
				auto& altar = a_a.second;
				altar.word.clear();
				altar.heard = false;
				altar.tries.clear();
				for (auto& one : altar.here) {
					one.shared = !one.ours;
				}
				return altar.here.empty() && altar.back.empty();
			});
		}

		[[nodiscard]] std::size_t Size() const { return altars.size(); }
		void                      Clear() { altars.clear(); }

		// Runs for one word by one reference's use. Two may be needed where a mask lay there in this save before anybody looked: the
		// first run gives it back, the second lays it. One more for a word that both takes away and lays.
		static constexpr std::uint8_t MOST_TRIES = 3;

		// For the save: a count, then each altar: ref, via, how many lie there and how many it is owed, each: base, count, via, flags.
		static constexpr std::size_t MAX_BYTES = 4 + MAX_ALTARS * (16 + 2 * MAX_LAID * 16);
		[[nodiscard]] std::vector<std::uint8_t> Save() const
		{
			std::vector<std::uint8_t> out;
			const auto                put = [&](std::uint32_t a_n) {
                for (int i = 0; i < 4; ++i) {
                    out.push_back(static_cast<std::uint8_t>(a_n >> (8 * i)));
                }
			};
			const auto thing = [&](const Held& a_h, bool a_flag) {
				put(a_h.base);
				put(a_h.count);
				put(a_h.via);
				put(a_flag ? 1 : 0);
			};
			std::vector<std::uint32_t> kept;
			for (const auto& [ref, altar] : altars) {
				if (!altar.here.empty() || !altar.back.empty()) {
					kept.push_back(ref);
				}
			}
			std::ranges::sort(kept);
			put(static_cast<std::uint32_t>(kept.size()));
			for (const auto ref : kept) {
				const auto& altar = altars.at(ref);
				put(ref);
				put(altar.via);
				put(static_cast<std::uint32_t>(altar.here.size()));
				put(static_cast<std::uint32_t>(altar.back.size()));
				for (const auto& one : altar.here) {
					thing(one.thing, one.ours);
				}
				for (const auto& one : altar.back) {
					thing(one.thing, one.laid);
				}
			}
			return out;
		}

		// a_now: a saved form's number in this load order, 0 for one it lacks (an altar or a thing of a plugin taken out is let go of).
		// False: these bytes are no record, and nothing is changed.
		template <class Now>
		bool Load(const std::vector<std::uint8_t>& a_bytes, Now&& a_now)
		{
			std::size_t at = 0;
			bool        good = a_bytes.size() % 4 == 0 && a_bytes.size() <= MAX_BYTES;
			const auto  get = [&]() -> std::uint32_t {
                if (!good || a_bytes.size() - at < 4) {
                    good = false;
                    return 0;
                }
                std::uint32_t n = 0;
                for (int i = 0; i < 4; ++i) {
                    n |= static_cast<std::uint32_t>(a_bytes[at++]) << (8 * i);
                }
                return n;
			};
			std::unordered_map<std::uint32_t, Altar> read;
			const auto                               count = get();
			good = good && count <= MAX_ALTARS;
			for (std::uint32_t i = 0; good && i < count; ++i) {
				const auto ref = get();
				const auto via = get();
				const auto here = get();
				const auto back = get();
				if (!good || here > MAX_LAID || back > MAX_LAID) {
					return false;
				}
				Altar altar{ .via = via != 0 ? a_now(via) : 0 };
				for (std::uint32_t k = 0; k < here + back; ++k) {
					Held       held{ get(), get(), get() };
					const bool flag = get() != 0;
					held.base = held.base != 0 ? a_now(held.base) : 0;
					held.via = held.via != 0 ? a_now(held.via) : 0;
					if (!good || held.base == 0 || held.count == 0) {
						continue;
					}
					if (k < here) {
						Lay(altar, held, flag);
					} else {
						altar.back.push_back({ held, flag });
					}
				}
				if (const auto now = ref != 0 ? a_now(ref) : 0; now != 0) {
					read.emplace(now, std::move(altar));
				}
			}
			if (!good || at != a_bytes.size()) {
				return false;
			}
			altars = std::move(read);
			return true;
		}

	private:
		struct Lies
		{
			Held thing;
			bool ours = false;    // our player laid it
			bool shared = false;  // the group's: a friend laid it, or the session was told of it
		};
		struct Back
		{
			Held         thing;
			bool         laid = false;  // our player had laid it: it lies there again once the altar took it
			std::uint8_t tries = 0;
		};
		struct Altar
		{
			std::vector<Lies>                     here;  // by form
			std::vector<Back>                     back;  // what a friend's use took out of ours: the altar's again
			std::uint32_t                         via = 0;
			Things                                word;
			std::uint32_t                         wordVia = 0;
			bool                                  heard = false;
			std::map<std::uint32_t, std::uint8_t> tries;  // of the word's runs, by whose use
		};
		struct Step
		{
			Run                        run;
			std::optional<std::size_t> back;  // it is for this one of the altar's owed things
		};

		[[nodiscard]] static std::uint32_t CountOf(const Things& a_in, std::uint32_t a_base)
		{
			const auto it = std::ranges::find(a_in, a_base, &Held::base);
			return it != a_in.end() ? it->count : 0;
		}
		// By form and count: by whose use is no difference.
		[[nodiscard]] static bool Same(const Things& a_a, const Things& a_b)
		{
			return a_a.size() == a_b.size() && std::ranges::all_of(a_a, [&](const Held& a_h) { return CountOf(a_b, a_h.base) == a_h.count; });
		}
		[[nodiscard]] std::optional<Step> Next(std::uint32_t a_altar) const
		{
			const auto it = altars.find(a_altar);
			if (it == altars.end()) {
				return std::nullopt;
			}
			const auto& altar = it->second;
			for (std::size_t i = 0; i < altar.back.size(); ++i) {
				if (altar.back[i].tries < MOST_TRIES) {
					return Step{ { altar.back[i].thing.via, { altar.back[i].thing } }, i };
				}
			}
			if (!altar.heard) {
				return std::nullopt;
			}
			const auto may = [&](std::uint32_t a_via) {
				const auto tried = altar.tries.find(a_via);
				return tried == altar.tries.end() || tried->second < MOST_TRIES;
			};
			for (const auto& one : altar.here) {
				if (one.thing.count > CountOf(altar.word, one.thing.base)) {
					// given back by the use the word tells of: a pedestal's sword is taken at another reference than it is laid at
					const auto via = altar.wordVia != 0 ? altar.wordVia : one.thing.via;
					return may(via) ? std::optional{ Step{ { via, {} } } } : std::nullopt;  // nothing is laid over it
				}
			}
			const auto here = Here(a_altar);
			for (const auto& one : altar.word) {
				if (CountOf(here, one.base) >= one.count || !may(one.via)) {
					continue;
				}
				Step step{ { one.via, {} } };
				for (const auto& with : altar.word) {
					if (const auto has = CountOf(here, with.base); with.via == one.via && has < with.count) {
						step.run.held.push_back({ with.base, with.count - has, with.via });
					}
				}
				return step;
			}
			return std::nullopt;
		}
		Altar* At(std::uint32_t a_altar)
		{
			const auto it = altars.find(a_altar);
			if (it != altars.end()) {
				return &it->second;
			}
			return a_altar != 0 && altars.size() < MAX_ALTARS ? &altars[a_altar] : nullptr;
		}
		static void Lay(Altar& a_altar, const Held& a_thing, bool a_ours)
		{
			auto&      here = a_altar.here;
			const auto it = std::ranges::lower_bound(here, a_thing.base, {}, [](const Lies& a_l) { return a_l.thing.base; });
			if (it != here.end() && it->thing.base == a_thing.base) {
				it->thing.count += (std::min)(a_thing.count, (std::numeric_limits<std::uint32_t>::max)() - it->thing.count);
				it->thing.via = a_thing.via;
				it->ours = it->ours || a_ours;
				it->shared = it->shared && !a_ours;
			} else if (here.size() < MAX_LAID) {
				here.insert(it, { a_thing, a_ours, !a_ours });
			}
		}

		std::unordered_map<std::uint32_t, Altar> altars;
	};
}
