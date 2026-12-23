#pragma once

#include "CoopRules.h"
#include "Protocol.h"
#include "game/QuestRules.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

// What a co-op rules file (docs/COOP-RULES.md, common/CoopRules.h) says of a quest and its stages here, free of the game:
// tests/ModRulesTests.cpp. The host's game reads the files and its set counts for everyone in the session (kQuestRules).
namespace ModRules
{
	using CoopRules::Word;
	using Protocol::QuestRule;

	inline constexpr std::string_view GAME = "skyrimse";

	// The words this mod acts on; the others are read, said in the log and left alone.
	inline constexpr CoopRules::Support SUPPORT{ Word::kShare, Word::kDontShare, Word::kOwnChoice, Word::kEveryoneMoves, Word::kNearMoves, Word::kOnlyDoer, Word::kNoMove };

	// What becomes of a stage a friend set.
	enum class Treat : std::uint8_t
	{
		kNone,      // no rule: judged as any other
		kPlain,     // not one that moves the player, whatever our own rows say
		kEveryone,  // made after a warning, and moves our player wherever they are
		kNear,      // made only with the friend near
		kOwn,       // never made here
	};

	// Whether a rule may count for a quest of the base game: this mod's own rows there are read from the game itself, so a
	// file may keep a stage from the others, not loosen one.
	[[nodiscard]] constexpr bool Stricter(Word a_word)
	{
		return a_word == Word::kDontShare || a_word == Word::kOwnChoice || a_word == Word::kNearMoves || a_word == Word::kOnlyDoer;
	}

	// A quest a file names, as this game has it.
	struct Named
	{
		std::uint32_t              id = 0;
		bool                       baseGame = false;
		std::vector<std::uint16_t> stages;  // ascending
	};

	// a_find: the quest a record names (its plugin set: the file's own when it names none), or why there is none.
	using Find = std::function<std::optional<Named>(const CoopRules::Record&, std::string& a_why)>;

	struct Read
	{
		std::vector<QuestRule>   rules;
		std::vector<std::string> said;  // for the log: a rule left out, and why
	};

	// A file's rules as this session can use them.
	[[nodiscard]] inline Read Resolve(const CoopRules::File& a_file, const Find& a_find)
	{
		Read       out;
		const auto skip = [&](const CoopRules::Rule& a_rule, std::string_view a_why) {
			out.said.push_back(std::string{ "line " } + std::to_string(a_rule.line) + ": " + std::string{ a_why });
		};
		for (const auto& rule : a_file.rules) {
			if (rule.part.kind == CoopRules::PartKind::kScene || rule.part.kind == CoopRules::PartKind::kLine) {
				skip(rule, "a rule for a scene or a line is not supported yet");
				continue;
			}
			auto record = rule.quest;
			if (record.plugin.empty()) {
				record.plugin = a_file.plugin;
			}
			std::string why = "there is no such quest";
			const auto  quest = a_find(record, why);
			if (!quest) {
				skip(rule, why);
				continue;
			}
			if (quest->baseGame && !Stricter(rule.word)) {
				skip(rule, "a stage of the base game's own quests can be kept from the others, not opened to them");
				continue;
			}
			const bool all = rule.part.kind == CoopRules::PartKind::kAll;
			if (!all && std::ranges::none_of(quest->stages, [&](std::uint16_t s) { return CoopRules::OnStage(rule.part, s); })) {
				skip(rule, "the quest has no such stage");
				continue;
			}
			if (rule.word == Word::kNearMoves && (rule.within || rule.farMark || rule.warn)) {
				skip(rule, "near-moves counts, its options don't yet: near is 4096 units, and a far friend's stage is held");
			}
			QuestRule one;
			one.questId = quest->id;
			one.all = all;
			one.first = all ? std::uint16_t{ 0 } : rule.part.first;
			one.last = all ? std::uint16_t{ 0xFFFF } : rule.part.last;
			one.word = static_cast<std::uint8_t>(rule.word);
			one.warn = static_cast<std::uint8_t>(rule.warn.value_or(QuestRule::WARN));
			out.rules.push_back(one);
		}
		return out;
	}

	// How a quest counts here: its record's class, what the files say of the whole quest, and whether it is another in the
	// session (PlanRules.h). A radiant job a file shares stays the host's run, which is shared already.
	[[nodiscard]] constexpr QuestRules::Class ClassHere(QuestRules::Class a_record, std::optional<bool> a_shares, bool a_apart)
	{
		using C = QuestRules::Class;
		if (a_record == C::kNoName) {
			return a_record;  // nothing to name it by when a stage is made
		}
		if (a_apart || a_shares == false) {
			return C::kOwn;
		}
		return a_shares == true && a_record != C::kRadiant ? C::kShared : a_record;
	}

	// Whether a stage of a quest may be set, or the quest started, for the session in a game that keeps a far friend's stage
	// off our player (a_guarded) or not: the base game's and its add-ons' always, as their rows say.
	[[nodiscard]] constexpr bool MayTouch(std::uint32_t a_quest, bool a_guarded) { return a_guarded || QuestRules::OfAuditedMaster(a_quest); }

	// Whether a quest is each player's own here whatever its record and the files say: another version of the mod in the
	// session, or a quest another plugin adds in a game that cannot keep a far friend's stage off our player
	// (a_guarded: Keeps.h, whole). The base game's have rows for the stages that move someone; a mod's have none.
	[[nodiscard]] constexpr bool ApartHere(std::uint32_t a_quest, bool a_version, bool a_guarded)
	{
		return a_version || !MayTouch(a_quest, a_guarded);
	}

	// How a stage a friend set is judged here, with this mod's own row on it (QuestRules::STAGE_RULES), if any: none is a stage
	// like any other. A row that keeps a stage from the others stays, whatever a file says.
	[[nodiscard]] constexpr std::optional<QuestRules::StageVerdict> VerdictHere(Treat a_treat, std::optional<QuestRules::StageVerdict> a_row)
	{
		using V = QuestRules::StageVerdict;
		if (a_row == V::kOwn || a_treat == Treat::kOwn) {
			return V::kOwn;
		}
		switch (a_treat) {
		case Treat::kNear:
			return V::kMoves;
		case Treat::kPlain:
		case Treat::kEveryone:
			return std::nullopt;
		default:
			return a_row;
		}
	}

	// Whether the stage's fragment may move our player though the friend who set it is far (Keeps::BeforeStage). Never for the
	// session's past: a joiner is not carried through every place the story has been.
	[[nodiscard]] constexpr bool TakesAlong(Treat a_treat, bool a_past) { return !a_past && (a_treat == Treat::kEveryone || a_treat == Treat::kPlain); }

	// The stages everyone goes along with, each held here until its warning has been up for its seconds.
	class Warnings
	{
	public:
		using Clock = std::chrono::steady_clock;

		// Whether the stage still waits. a_new: its warning is to be shown now.
		[[nodiscard]] bool Holds(std::uint32_t a_quest, std::uint16_t a_stage, std::uint8_t a_seconds, Clock::time_point a_now, bool& a_new)
		{
			const auto [it, fresh] = since.try_emplace({ a_quest, a_stage }, a_now);
			a_new = fresh && a_seconds != 0;
			return a_now - it->second < std::chrono::seconds{ a_seconds };
		}

		void Made(std::uint32_t a_quest, std::uint16_t a_stage) { since.erase({ a_quest, a_stage }); }
		void Clear() { since.clear(); }

	private:
		std::map<std::pair<std::uint32_t, std::uint16_t>, Clock::time_point> since;
	};

	// Every rule that counts, in the order the files were read (the load order's, each file's lines).
	class Set
	{
	public:
		void Use(std::vector<QuestRule> a_rules)
		{
			rules = std::move(a_rules);
			byQuest.clear();
			for (std::size_t k = 0; k < rules.size(); ++k) {
				byQuest[rules[k].questId].push_back(k);
			}
		}

		// The whole quest: true shared, false each player's own, none no word on it. A rule for some of its stages says
		// nothing of the rest.
		[[nodiscard]] std::optional<bool> Shares(std::uint32_t a_quest) const
		{
			std::optional<bool> out;
			Each(a_quest, [&](const QuestRule& r) {
				if (r.all && CoopRules::InfoOf(static_cast<Word>(r.word)).group == CoopRules::Group::kSharing) {
					out = static_cast<Word>(r.word) == Word::kShare;
				}
			});
			return out;
		}

		struct Stage
		{
			Treat         treat = Treat::kNone;
			std::uint8_t  warn = 0;  // kEveryone: seconds
			bool          operator==(const Stage&) const = default;
		};

		// One stage: of the rules that name it, the closest of each group (a stage before a range, a shorter range before a
		// longer, a range before the whole quest; of equals the later).
		[[nodiscard]] Stage Of(std::uint32_t a_quest, std::uint16_t a_stage) const
		{
			const QuestRule* sharing = nullptr;
			const QuestRule* moving = nullptr;
			Each(a_quest, [&](const QuestRule& r) {
				if (a_stage < r.first || a_stage > r.last) {
					return;
				}
				auto& slot = CoopRules::InfoOf(static_cast<Word>(r.word)).group == CoopRules::Group::kSharing ? sharing : moving;
				if (!slot || Closeness(r) >= Closeness(*slot)) {
					slot = &r;
				}
			});
			if (sharing && static_cast<Word>(sharing->word) != Word::kShare) {
				return { Treat::kOwn };
			}
			switch (moving ? static_cast<Word>(moving->word) : Word::kCount) {
			case Word::kOnlyDoer:
				return { Treat::kOwn };
			case Word::kNearMoves:
				return { Treat::kNear };
			case Word::kEveryoneMoves:
				return { Treat::kEveryone, moving->warn };
			case Word::kNoMove:
				return { Treat::kPlain };
			default:
				return {};
			}
		}

		// A stage set while its quest is not started here runs the quest's start-up stage first: the stricter of the two.
		[[nodiscard]] Stage Of(std::uint32_t a_quest, std::uint16_t a_stage, std::optional<std::uint16_t> a_startUp) const
		{
			const auto stage = Of(a_quest, a_stage);
			if (!a_startUp) {
				return stage;
			}
			const auto start = Of(a_quest, *a_startUp);
			return start.treat > stage.treat ? start : stage;
		}

		[[nodiscard]] const std::vector<QuestRule>& All() const { return rules; }
		[[nodiscard]] bool                          Has(std::uint32_t a_quest) const { return byQuest.contains(a_quest); }

	private:
		template <class F>
		void Each(std::uint32_t a_quest, F&& a_each) const
		{
			if (const auto it = byQuest.find(a_quest); it != byQuest.end()) {
				for (const auto k : it->second) {
					a_each(rules[k]);
				}
			}
		}
		[[nodiscard]] static int Closeness(const QuestRule& a_rule) { return a_rule.all ? 0 : 1'000'000 - (a_rule.last - a_rule.first); }

		std::vector<QuestRule>                                      rules;
		std::unordered_map<std::uint32_t, std::vector<std::size_t>> byQuest;
	};
}
