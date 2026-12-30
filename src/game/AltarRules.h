#pragma once

#include "Protocol.h"
#include "game/EachRules.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <iterator>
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

		// The newest use of each altar by each user, with what it is still told is held: for a save made while its script runs. A
		// user is by number, so a stand-in's is the caller's to turn into none.
		struct Going
		{
			std::uint32_t     altar = 0;
			std::uint32_t     user = 0;
			std::vector<Held> held;

			bool operator==(const Going&) const = default;
		};
		[[nodiscard]] std::vector<Going> UnderWay() const
		{
			std::vector<Going> out;
			for (auto it = uses.rbegin(); it != uses.rend(); ++it) {
				if (std::ranges::none_of(out, [&](const Going& a_g) { return a_g.altar == it->altar && a_g.user == it->standIn; })) {
					out.push_back({ it->altar, it->standIn, it->held });
				}
			}
			return out;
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
		// A run that names the altar itself, or none, as its user is nobody's only this long: an altar's own script may use it so too.
		static constexpr auto        ALONE = std::chrono::seconds(60);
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
		[[nodiscard]] bool Friends(std::uint32_t a_altar, std::uint32_t a_via, Clock::time_point a_now) const
		{
			const bool alone = a_via == 0 || a_via == a_altar;
			return std::ranges::any_of(uses, [&](const One& a_u) { return a_u.altar == a_altar && a_u.via == a_via && (!alone || a_now - a_u.at < ALONE); });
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
	inline constexpr std::uint32_t MOST_HANDED = 1000;  // of one kind at once

	// How many of a thing the session hands our player are given: gear alone (a weapon, armor or ammunition of the load order), and
	// no more than an altar could hold. 0: none.
	inline std::uint32_t Given(std::uint32_t a_base, bool a_gear, std::uint32_t a_count)
	{
		return a_gear && a_base != 0 && a_base < 0xFF000000 ? (std::min)(a_count, MOST_HANDED) : 0;
	}

	// What lies on each altar as this game's own scripts have it, and as the session has it: the word is what lies there after
	// the use, not the use, so a friend who joins later, or was elsewhere, gets it too. Where the two differ, the altar's own
	// script is run once more here by nobody, told of what is missing (it takes it) or of nothing (it gives it back).
	//
	// Two players may each have a mask of the same kind on this altar, each in their own game, and the session counts one. So a
	// thing here is the group's only when a friend laid it, or when our player laid it and the session's word has named that very
	// one (by our player, and the number of the change that laid it). Any other is our player's own: what they laid while the session counted a friend's, what nobody
	// was told of, what lay there before anybody looked, and what the altar hands out of its own (Konahrik).
	//
	// Our player's changes are numbered, and a save holds the newest number (Known). After a load, or a join, nothing is told and
	// nothing is run here until the session has answered that (Answered): it takes off what the loaded world has in the bag again,
	// and hands our player what they had and the world has not.
	//
	// Nothing of our player's is lost by it. A friend's use here that takes a thing out of our altar owes it back to the altar, the
	// group's too until the session says it is gone; a run by nobody that gives our player's own back gives it to our player.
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

		// One thing of the session's word.
		struct Told
		{
			Held          thing;
			std::uint32_t by = 0;     // who laid it; 0: our player
			std::uint32_t stamp = 0;  // ... by which change of theirs

			bool operator==(const Told&) const = default;
		};

		// What our player's uses changed that the session does not know: what they laid, and what they took of the group's.
		struct Change
		{
			Things            laid;
			std::vector<Told> took;
			std::uint32_t     via = 0;
			std::uint32_t     cell = 0;
			std::uint32_t     stamp = 0;

			bool operator==(const Change&) const = default;
		};

		// The altar stands there (an interior cell, else its worldspace): for the word on it.
		void Placed(std::uint32_t a_altar, std::uint32_t a_cell)
		{
			if (const auto altar = a_cell != 0 ? At(a_altar) : nullptr) {
				altar->cell = a_cell;
			}
		}

		// This game's script took a_thing at an altar (by a_thing.via's use).
		void Took(std::uint32_t a_altar, Held a_thing, Who a_who)
		{
			const auto altar = a_thing.base != 0 && a_thing.count != 0 ? At(a_altar) : nullptr;
			if (!altar) {
				return;
			}
			if (a_who == Who::kNobody) {
				if (const auto it = std::ranges::find(altar->back, a_thing.base, Base); it != altar->back.end()) {
					const auto n = (std::min)(it->thing.count, a_thing.count);
					if (it->laid) {
						Lies again = *it;  // as it lay there
						again.thing.count = n;
						Lay(*altar, again);
					}
					it->thing.count -= n;
					if (it->thing.count == 0) {
						altar->back.erase(it);
					}
					a_thing.count -= n;
					if (a_thing.count == 0) {
						return;
					}
				}
			}
			altar->via = a_thing.via;
			if (a_who != Who::kOurs) {
				// Laid for the word: our player's when it says so. What a friend's use lays is theirs.
				const auto word = std::ranges::find(altar->word, a_thing.base, Base);
				const bool ours = a_who == Who::kNobody && word != altar->word.end() && word->by == 0;
				Lay(*altar, { a_thing, ours, ours, false, ours ? word->stamp : 0 });
				return;
			}
			if (const auto it = std::ranges::find(altar->took, a_thing.base, Base); it != altar->took.end()) {
				// the group's, taken and laid back before anybody was told
				Lay(*altar, { a_thing, it->by == 0, it->by == 0 && !it->sent, it->sent, it->stamp });
				altar->took.erase(it);
				return;
			}
			Lies lies{ a_thing, true };
			// The session counts one of a kind on an altar: with a friend's there already, or our player's before it, this is their own.
			if (!Counted(*altar, a_thing.base) && !Pending(*altar, a_thing.base) && altar->laid.size() < MAX_LAID) {
				lies.stamp = altar->stamp = Number();
				altar->laid.push_back({ a_thing, 0, lies.stamp });
			}
			Lay(*altar, lies);
		}

		struct Gives
		{
			Goes goes = Goes::kGame;
			bool laid = false;  // it was seen laid here: no gift of the altar's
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
			const auto it = std::ranges::find(altar->here, a_thing.base, Base);
			const bool lay = it != altar->here.end();
			Lies       lies = lay ? *it : Lies{ a_thing };  // it is laid again as it was laid
			lies.thing.count = a_thing.count;
			const bool shared = lay && Shared(lies);
			if (lay) {
				it->thing.count -= (std::min)(it->thing.count, a_thing.count);
				if (it->thing.count == 0) {
					altar->here.erase(it);
				}
				altar->via = a_thing.via;
			}
			if (a_who == Who::kOurs) {
				// Our player's own, never the session's, is no news to it. One it was told of and has not answered yet may be.
				if (!Drop(altar->laid, a_thing.base) && lay && altar->took.size() < MAX_LAID && CountOf(altar->took, a_thing.base) == 0) {
					const auto word = std::ranges::find(altar->word, a_thing.base, Base);
					if (shared && word != altar->word.end()) {
						altar->took.push_back({ { a_thing, word->by, word->stamp }, false });
						altar->stamp = Number();
					} else if (!shared && lies.sent) {
						altar->took.push_back({ { a_thing, 0, lies.stamp }, true });
						altar->stamp = Number();
					}
				}
				return { Goes::kGame, lay };
			}
			if (a_who == Who::kNobody) {
				if (!shared) {
					Drop(altar->laid, a_thing.base);
				}
				return { shared ? Goes::kNobody : Goes::kOurs, lay };
			}
			// A friend whose own altar has none on it lays one there, and ours gives in turn. So the group's is gone from here only
			// once the session says so: until then it is owed back.
			if (shared && ((!Counted(*altar, a_thing.base) && !awaiting) || altar->back.size() >= MAX_LAID)) {
				return { Goes::kNobody, lay };
			}
			if (altar->back.size() >= MAX_LAID) {
				Drop(altar->laid, a_thing.base);
				return { Goes::kOurs, lay };
			}
			altar->back.push_back({ lies, lay });
			return { Goes::kNobody, lay, true };
		}

		// What lies there, as our own scripts have it.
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
		// ... by which reference's use it came to be so, and where it stands (0: not known).
		[[nodiscard]] std::uint32_t Via(std::uint32_t a_altar) const
		{
			const auto it = altars.find(a_altar);
			return it != altars.end() ? it->second.via : 0;
		}
		[[nodiscard]] std::uint32_t Cell(std::uint32_t a_altar) const
		{
			const auto it = altars.find(a_altar);
			return it != altars.end() ? it->second.cell : 0;
		}

		// The altars our player changed since the session was told.
		[[nodiscard]] std::vector<std::uint32_t> Untold() const
		{
			std::vector<std::uint32_t> out;
			for (const auto& [ref, altar] : altars) {
				if (!altar.laid.empty() || !altar.took.empty()) {
					out.push_back(ref);
				}
			}
			std::ranges::sort(out);
			return out;
		}

		// The session is told now: what is to be said, none when a friend's word has come before ours and says it already, or while an
		// answer is awaited. What our player laid stays their own until the session names it.
		std::optional<Change> Tell(std::uint32_t a_altar)
		{
			const auto it = altars.find(a_altar);
			if (it == altars.end() || awaiting || !in) {
				return std::nullopt;
			}
			auto&  altar = it->second;
			const auto laid = std::exchange(altar.laid, {});
			Change     out{ {}, {}, altar.via, altar.cell, altar.stamp };
			for (const auto& one : laid) {
				out.laid.push_back(one.thing);
			}
			for (const auto& one : std::exchange(altar.took, {})) {
				out.took.push_back(one);
			}
			if (altar.cell == 0 || (out.laid.empty() && out.took.empty())) {
				return std::nullopt;
			}
			for (const auto& one : out.took) {
				if (const auto word = std::ranges::find(altar.word, one.thing.base, Base); word != altar.word.end() && word->by == one.by && word->stamp == one.stamp) {
					altar.word.erase(word);
				}
			}
			for (const auto& one : laid) {
				Ours(altar, one.thing.base, [&](Lies& a_l) {
					if (a_l.named || a_l.sent || a_l.stamp != one.stamp) {
						return false;
					}
					a_l.sent = true;
					a_l.stamp = altar.stamp;
					return true;
				});
			}
			altar.tries.clear();
			return out;
		}

		// The session's word on an altar, the newest. a_answer: one of all it has (Begin). While that is awaited any other is of
		// before the load, and is let go of.
		void Heard(std::uint32_t a_altar, std::uint32_t a_via, std::vector<Told> a_word, bool a_answer = false)
		{
			std::erase_if(a_word, [](const Told& a_t) { return a_t.thing.base == 0 || a_t.thing.count == 0; });
			if (a_word.size() > MAX_LAID) {
				a_word.resize(MAX_LAID);
			}
			const auto altar = awaiting && !a_answer ? nullptr : At(a_altar);
			if (!altar) {
				return;
			}
			altar->word = std::move(a_word);
			altar->wordVia = a_via;
			altar->heard = true;
			altar->tries.clear();
			// What it says already of our player's changes is not to be told any more: one lies there, or the one they took is gone.
			std::erase_if(altar->laid, [&](const Told& a_t) { return Counted(*altar, a_t.thing.base); });
			std::erase_if(altar->took, [&](const Taken& a_t) { return !a_t.sent && !Names(*altar, a_t.thing.base, a_t.by, a_t.stamp); });
			// What it named and names no more is gone: what lies here in its place is a friend's, or nobody's.
			for (auto& one : altar->here) {
				Gone(*altar, one);
			}
			for (auto& one : altar->back) {
				Gone(*altar, one);
			}
			for (const auto& one : altar->word) {
				if (one.by != 0) {
					continue;
				}
				const auto name = [&](Lies& a_l) {
					a_l.ours = a_l.named = true;
					a_l.sent = false;
					a_l.stamp = one.stamp;
					return true;
				};
				if (!Ours(*altar, one.thing.base, [&](Lies& a_l) { return a_l.stamp == one.stamp && name(a_l); })) {
					// it is ours, and what lies here is in its place
					if (const auto here = std::ranges::find(altar->here, one.thing.base, Base); here != altar->here.end() && !here->ours) {
						name(*here);
					}
				}
			}
			// The group's that a friend's use took out of ours is gone when the session has it no more, or lies here again.
			for (auto& one : altar->back) {
				if (one.laid && Shared(one)) {
					const auto there = CountOf(altar->word, one.thing.base);
					const auto here = CountOf(altar->here, one.thing.base);
					one.thing.count = (std::min)(one.thing.count, there > here ? there - here : 0);
				}
			}
			std::erase_if(altar->back, [](const Back& a_b) { return a_b.thing.count == 0; });
		}

		// What this game says to the session now: what it asks, or what our player changed, and once the session has said all it
		// has, what the host's world holds that it has no word on.
		struct Says
		{
			std::vector<Protocol::Altar>      news;
			std::vector<Protocol::Altar>      record;
			std::optional<Protocol::AltarAsk> ask;
		};
		[[nodiscard]] Says Say()
		{
			Says out;
			if (std::exchange(askDue, false)) {
				out.ask = Protocol::AltarAsk{ ++asks, known };
			}
			const auto named = [](const Held& a_h) { return Protocol::AltarThing{ a_h.base, a_h.count, a_h.via }; };
			for (const auto ref : Untold()) {
				if (const auto change = Tell(ref)) {
					Protocol::Altar one{ .ref = ref, .via = change->via, .cell = change->cell, .stamp = change->stamp };
					std::ranges::transform(change->laid, std::back_inserter(one.things), named);
					for (const auto& took : change->took) {
						one.took.push_back({ took.thing.base, took.thing.count, took.thing.via, took.by, took.stamp });
					}
					out.news.push_back(std::move(one));
				}
			}
			if (std::exchange(recordDue, false)) {
				for (const auto ref : Unsaid()) {
					Protocol::Altar one{ .ref = ref, .via = Via(ref), .cell = Cell(ref) };
					std::ranges::transform(Here(ref), std::back_inserter(one.things), named);
					out.record.push_back(std::move(one));
				}
			}
			return out;
		}

		// What the session says. False: it is let go of, as what it is about is of before a load or a join. That is any answer but the
		// last ask's, one that comes while the next is still to be asked, and any other word while an answer is awaited (it is in that).
		bool Hear(const Protocol::AltarBatch& a_batch, std::uint32_t a_ourId)
		{
			if (!in || (a_batch.all ? askDue || !awaiting || a_batch.ask != asks : awaiting)) {
				return false;
			}
			if (a_batch.all) {
				Begin(a_batch.session);
			}
			for (const auto& altar : a_batch.altars) {
				if (altar.each) {
					continue;  // no altar: one that every world has its own item for (HeldRules.h)
				}
				std::vector<Told> word;
				for (const auto& one : altar.things) {
					word.push_back({ { one.base, one.count, one.via }, one.playerId == a_ourId ? 0 : one.playerId, one.stamp });
				}
				Heard(altar.ref, altar.via, std::move(word), a_batch.all);
			}
			if (a_batch.last) {
				Answered(a_batch.stamp);
				recordDue = host;
			}
			return true;
		}

		// What to ask the session with: which changes of our player's this world holds.
		[[nodiscard]] std::vector<Protocol::AltarAsk::Known> Known() const { return known; }
		// Its answer begins. What another session named is our player's own.
		void Begin(std::uint64_t a_session)
		{
			if (!known.empty() && known.back().session == a_session) {
				return;
			}
			std::uint32_t holds = 0;  // the session was left and is come back to: a save before the answer is whole holds this still
			std::erase_if(known, [&](const auto& a_k) {
				if (a_k.session != a_session) {
					return false;
				}
				holds = a_k.stamp;
				return true;
			});
			if (known.size() >= Protocol::MAX_ALTAR_SESSIONS) {
				known.erase(known.begin());
			}
			known.push_back({ a_session, holds });
			for (auto& [ref, altar] : altars) {
				for (auto& one : altar.here) {
					one.named = false;
					one.stamp = 0;
				}
				for (auto& one : altar.back) {
					one.named = false;
					one.stamp = 0;
				}
			}
		}
		// ... and is whole: our player's next change is numbered above a_stamp. What they did meanwhile is numbered now.
		void Answered(std::uint32_t a_stamp)
		{
			if (known.empty()) {
				return;
			}
			awaiting = false;
			known.back().stamp = (std::max)(known.back().stamp, a_stamp);
			for (auto& [ref, altar] : altars) {
				if (!altar.laid.empty() || !altar.took.empty()) {
					altar.stamp = Number();
					for (auto& one : altar.laid) {
						Ours(altar, one.thing.base, [&](Lies& a_l) {
							if (a_l.named || a_l.stamp != one.stamp) {
								return false;
							}
							a_l.stamp = altar.stamp;
							return true;
						});
						one.stamp = altar.stamp;
					}
				}
				if (!altar.heard) {
					std::erase_if(altar.back, [](const Back& a_b) { return a_b.laid && !a_b.ours; });  // the session knows nothing of it
				}
			}
		}
		[[nodiscard]] bool Awaiting() const { return awaiting; }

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

		// What the altar would not take back after all its runs, out of the book: our player's own is theirs now, and at once when the
		// session has none there, or another lies there already. The group's is not: the session has it still, for whoever takes it.
		[[nodiscard]] Things GivenUp(std::uint32_t a_altar)
		{
			Things     out;
			const auto it = altars.find(a_altar);
			if (it != altars.end() && !awaiting) {
				auto& altar = it->second;
				std::erase_if(altar.back, [&](const Back& a_b) {
					const bool shared = a_b.laid && Shared(a_b);
					const bool none = altar.heard && !Pending(altar, a_b.thing.base) && !Counted(altar, a_b.thing.base);
					const bool off = a_b.laid && !shared && (none || CountOf(altar.here, a_b.thing.base) != 0);
					if (!off && a_b.tries < MOST_TRIES) {
						return false;
					}
					if (!shared || (a_b.ours && !altar.heard)) {  // out of a session what our player laid is theirs, named or not
						out.push_back(a_b.thing);
						Drop(altar.laid, a_b.thing.base);
					}
					return true;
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

		// Those the session has no word on and something lies on: the host's world's, for its record. What the session makes of it
		// comes back as its word (Heard).
		[[nodiscard]] std::vector<std::uint32_t> Unsaid() const
		{
			std::vector<std::uint32_t> out;
			for (const auto& [ref, altar] : altars) {
				const bool told = std::ranges::any_of(altar.here, [](const Lies& a_l) { return a_l.stamp != 0; });
				if (!altar.heard && !told && !altar.here.empty() && altar.cell != 0) {
					out.push_back(ref);
				}
			}
			std::ranges::sort(out);
			return out;
		}

		// The session's words go with it, and what our player did and nobody was told of; what lies here stays this world's.
		// a_in: in a session (joined, or one goes on after a load), and it is asked for them again.
		void LeaveSession(bool a_in)
		{
			in = awaiting = askDue = a_in;
			host = host && a_in;
			recordDue = false;
			std::erase_if(altars, [](auto& a_a) {
				auto& altar = a_a.second;
				altar.word.clear();
				altar.laid.clear();
				altar.took.clear();
				altar.heard = false;
				altar.tries.clear();
				for (auto& one : altar.here) {
					one.sent = false;
				}
				for (auto& one : altar.back) {
					one.sent = false;
				}
				return altar.here.empty() && altar.back.empty();
			});
		}

		// Let into a session, as the one whose world it is or not.
		void Join(bool a_host)
		{
			LeaveSession(true);
			host = a_host;
		}
		// A load that did not work: what lay there before it. What was asked stays asked.
		void Restore(const Laid& a_before)
		{
			altars = a_before.altars;
			known = a_before.known;
		}

		[[nodiscard]] std::size_t Size() const { return altars.size(); }
		// Whether a save has anything to keep.
		[[nodiscard]] bool Empty() const { return altars.empty() && known.empty(); }
		void               Clear()
		{
			altars.clear();
			known.clear();
			awaiting = askDue = in;
			recordDue = false;
		}

		// Runs for one word by one reference's use. Two may be needed where a mask lay there in this save before anybody looked: the
		// first run gives it back, the second lays it. One more for a word that both takes away and lays.
		static constexpr std::uint8_t MOST_TRIES = 3;

		// For the save: how many sessions, each: its two halves, our player's newest number there. Then a count, then each altar: ref,
		// via, cell, how many lie there and how many it is owed, each: base, count, via, number, flags (1: our player laid it; 2, of
		// what is owed: it was laid at all; 4: the newest session named it).
		static constexpr std::size_t MAX_BYTES = 8 + Protocol::MAX_ALTAR_SESSIONS * 12 + MAX_ALTARS * (20 + 2 * MAX_LAID * 20);
		[[nodiscard]] std::vector<std::uint8_t> Save() const
		{
			std::vector<std::uint8_t> out;
			const auto                put = [&](std::uint32_t a_n) {
                for (int i = 0; i < 4; ++i) {
                    out.push_back(static_cast<std::uint8_t>(a_n >> (8 * i)));
                }
			};
			const auto thing = [&](const Lies& a_l, std::uint32_t a_flags) {
				put(a_l.thing.base);
				put(a_l.thing.count);
				put(a_l.thing.via);
				put(a_l.stamp);
				put(a_flags | (a_l.ours ? 1 : 0) | (a_l.named ? 4 : 0));
			};
			put(static_cast<std::uint32_t>(known.size()));
			for (const auto& one : known) {
				put(static_cast<std::uint32_t>(one.session));
				put(static_cast<std::uint32_t>(one.session >> 32));
				put(one.stamp);
			}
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
				put(altar.cell);
				put(static_cast<std::uint32_t>(altar.here.size()));
				put(static_cast<std::uint32_t>(altar.back.size()));
				for (const auto& one : altar.here) {
					thing(one, 0);
				}
				for (const auto& one : altar.back) {
					thing(one, one.laid ? 2 : 0);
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
			const auto now = [&](std::uint32_t a_id) -> std::uint32_t { return a_id != 0 ? a_now(a_id) : 0; };
			std::vector<Protocol::AltarAsk::Known>   sessions;
			std::unordered_map<std::uint32_t, Altar> read;
			const auto                               many = get();
			good = good && many <= Protocol::MAX_ALTAR_SESSIONS;
			for (std::uint32_t i = 0; good && i < many; ++i) {
				const std::uint64_t low = get();
				const std::uint64_t high = get();
				sessions.push_back({ high << 32 | low, get() });
			}
			const auto count = get();
			good = good && count <= MAX_ALTARS;
			for (std::uint32_t i = 0; good && i < count; ++i) {
				const auto ref = get();
				const auto via = get();
				const auto cell = get();
				const auto here = get();
				const auto back = get();
				if (!good || here > MAX_LAID || back > MAX_LAID) {
					return false;
				}
				Altar altar{ .via = now(via), .cell = now(cell) };
				for (std::uint32_t k = 0; k < here + back; ++k) {
					Held       held{ get(), get(), get() };
					const auto stamp = get();
					const auto flags = get();
					held.base = now(held.base);
					held.via = now(held.via);
					if (!good || held.base == 0 || held.count == 0) {
						continue;
					}
					const Lies lies{ held, (flags & 1) != 0, (flags & 4) != 0, false, stamp };
					if (k < here) {
						Lay(altar, lies);
					} else {
						altar.back.push_back({ lies, (flags & 2) != 0 });
					}
				}
				if (const auto to = now(ref); to != 0) {
					read.emplace(to, std::move(altar));
				}
			}
			if (!good || at != a_bytes.size()) {
				return false;
			}
			altars = std::move(read);
			known = std::move(sessions);
			return true;
		}

	private:
		struct Lies
		{
			Held          thing;
			bool          ours = false;   // our player laid it
			bool          named = false;  // ... and it is the one the session counts, as its word said
			bool          sent = false;   // ... or told of, and not answered yet
			std::uint32_t stamp = 0;      // ... by which of their changes
		};
		struct Back : Lies
		{
			bool         laid = false;  // it was laid: it lies there again once the altar took it. Else the altar's own
			std::uint8_t tries = 0;
		};
		struct Taken : Told
		{
			bool sent = false;  // what our player laid, told of and not answered yet
		};
		struct Altar
		{
			std::vector<Lies>                     here;  // by form
			std::vector<Back>                     back;  // what a friend's use took out of ours: the altar's again
			std::uint32_t                         via = 0;
			std::uint32_t                         cell = 0;
			std::vector<Told>                     word;
			std::uint32_t                         wordVia = 0;
			bool                                  heard = false;
			std::vector<Told>                     laid;   // our player's changes, not told yet
			std::vector<Taken>                    took;
			std::uint32_t                         stamp = 0;  // ... by which number
			std::map<std::uint32_t, std::uint8_t> tries;  // of the word's runs, by whose use
		};
		struct Step
		{
			Run                        run;
			std::optional<std::size_t> back;  // it is for this one of the altar's owed things
		};

		static constexpr auto Base = [](const auto& a_t) { return a_t.thing.base; };
		template <class T>
		[[nodiscard]] static std::uint32_t CountOf(const std::vector<T>& a_in, std::uint32_t a_base)
		{
			const auto it = std::ranges::find(a_in, a_base, Base);
			return it != a_in.end() ? it->thing.count : 0;
		}
		[[nodiscard]] static bool Counted(const Altar& a_altar, std::uint32_t a_base) { return CountOf(a_altar.word, a_base) != 0; }
		[[nodiscard]] static bool Names(const Altar& a_altar, std::uint32_t a_base, std::uint32_t a_by, std::uint32_t a_stamp)
		{
			return std::ranges::any_of(a_altar.word, [&](const Told& a_t) { return a_t.thing.base == a_base && a_t.by == a_by && a_t.stamp == a_stamp; });
		}
		[[nodiscard]] static bool Pending(const Altar& a_altar, std::uint32_t a_base) { return CountOf(a_altar.laid, a_base) != 0; }
		[[nodiscard]] static bool Shared(const Lies& a_lies) { return !a_lies.ours || a_lies.named; }
		static bool               Drop(std::vector<Told>& a_in, std::uint32_t a_base) { return std::erase_if(a_in, [&](const Told& a_t) { return a_t.thing.base == a_base; }) != 0; }
		static void               Gone(const Altar& a_altar, Lies& a_lies)
		{
			if (a_lies.ours && a_lies.named && !Names(a_altar, a_lies.thing.base, 0, a_lies.stamp)) {
				a_lies.ours = a_lies.named = false;
				a_lies.stamp = 0;
			}
		}
		// The first of what our player laid of a form, here or owed back, that a_does says yes to.
		template <class Does>
		static bool Ours(Altar& a_altar, std::uint32_t a_base, Does&& a_does)
		{
			for (auto& one : a_altar.here) {
				if (one.ours && one.thing.base == a_base && a_does(one)) {
					return true;
				}
			}
			for (auto& one : a_altar.back) {
				if (one.ours && one.laid && one.thing.base == a_base && a_does(one)) {
					return true;
				}
			}
			return false;
		}
		// Our player's next change; none is numbered out of a session, or before it answered.
		std::uint32_t Number() { return !in || awaiting || known.empty() ? 0 : ++known.back().stamp; }
		[[nodiscard]] std::optional<Step> Next(std::uint32_t a_altar) const
		{
			const auto it = altars.find(a_altar);
			if (it == altars.end() || awaiting) {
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
			for (const auto& one : altar.word) {
				if (CountOf(altar.here, one.thing.base) >= one.thing.count || !may(one.thing.via)) {
					continue;
				}
				Step step{ { one.thing.via, {} } };
				for (const auto& with : altar.word) {
					if (const auto has = CountOf(altar.here, with.thing.base); with.thing.via == one.thing.via && has < with.thing.count) {
						step.run.held.push_back({ with.thing.base, with.thing.count - has, with.thing.via });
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
		// Onto one of its kind there: the two are the group's only if both are.
		static void Lay(Altar& a_altar, const Lies& a_lies)
		{
			auto&      here = a_altar.here;
			const auto it = std::ranges::lower_bound(here, a_lies.thing.base, {}, Base);
			if (it != here.end() && it->thing.base == a_lies.thing.base) {
				it->thing.count += (std::min)(a_lies.thing.count, (std::numeric_limits<std::uint32_t>::max)() - it->thing.count);
				it->thing.via = a_lies.thing.via;
				const bool shared = Shared(*it) && Shared(a_lies);
				it->ours = it->ours || a_lies.ours;
				it->named = it->ours && shared && it->named == a_lies.named && it->stamp == a_lies.stamp;
				it->stamp = a_lies.stamp;
			} else if (here.size() < MAX_LAID) {
				here.insert(it, a_lies);
			}
		}

		std::vector<Protocol::AltarAsk::Known>   known;             // our player's newest number in each session, the last one's last
		bool                                     in = false;        // in a session
		bool                                     awaiting = false;  // ... and its answer is not here
		bool                                     askDue = false;    // ... nor is it asked
		std::uint32_t                            asks = 0;          // only the last one's answer is waited for
		bool                                     host = false;      // the session's world is ours
		bool                                     recordDue = false;
		std::unordered_map<std::uint32_t, Altar> altars;
	};

	// A batch the session sent. What it hands back to our player goes to a_hand before the caller's own steps with the rest, which may
	// fail: the book has the batch as told from here on. False: not for this world, nothing is done.
	template <class Hand, class Failed>
	[[nodiscard]] bool HearWhole(Laid& a_laid, const Protocol::AltarBatch& a_batch, std::uint32_t a_ourId, Hand&& a_hand, Failed&& a_failed)
	{
		if (!a_laid.Hear(a_batch, a_ourId)) {
			return false;
		}
		EachRules::Each(a_batch.handed, a_hand, a_failed);
		return true;
	}

	// What becomes now of a thing an altar owes our player.
	enum class Handing : std::uint8_t
	{
		kHand,
		kWait,
		kDrop,  // there is no such thing
	};

	// a_here: its form is in memory. One that is not is a single thing in the world whose cell the engine has unloaded (LootRules::Absent):
	// theirs once it is back. a_runtime: made as a game ran, and gone with that world.
	[[nodiscard]] constexpr Handing HandingOf(bool a_here, bool a_runtime)
	{
		return a_here ? Handing::kHand : a_runtime ? Handing::kDrop : Handing::kWait;
	}

	// Gives our player each of a_hand (a_give: whether it was taken). What was not, or failed (a_failed), is still theirs.
	template <class Give, class Failed>
	[[nodiscard]] Laid::Things HandEach(const Laid::Things& a_hand, Give&& a_give, Failed&& a_failed)
	{
		Laid::Things left;
		EachRules::Each(a_hand, [&](const auto& a_one) {
			if (!a_give(a_one)) {
				left.push_back(a_one);
			}
		}, [&](const auto& a_one, const char* a_why) {
			left.push_back(a_one);
			a_failed(a_one, a_why);
		});
		return left;
	}
}
