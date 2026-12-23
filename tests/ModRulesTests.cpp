#include "Test.h"

#include "FormTranslate.h"
#include "ServerFixture.h"
#include "game/ModRules.h"

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

// What a co-op rules file does here (docs/COOP-RULES.md; src/game/ModRules.h): which quest and stage a rule is for, which
// rule counts, the message that carries the host's set (common/Protocol.h), its form IDs on the wire and the server's part.
// Reading the files and the quests (src/game/QuestSync.cpp) is tested in a game only.

namespace
{
	using MT = Protocol::MessageType;
	using ModRules::Set;
	using ModRules::Treat;
	using Protocol::QuestRule;
	using Protocol::QuestRuleSet;

	constexpr std::uint8_t  Type(MT a_type) { return static_cast<std::uint8_t>(a_type); }
	constexpr std::uint32_t STORY = 0x05000800;
	constexpr std::uint32_t SIDE = 0x05000801;
	constexpr std::uint32_t BASE = 0x00021554;

	ModRules::Read Read(std::string_view a_lines)
	{
		const auto file = CoopRules::Parse(std::string{ "coop-rules 1\ngame skyrimse\nplugin Example.esp\n" } + std::string{ a_lines }, ModRules::GAME, "Example.esp", ModRules::SUPPORT);
		REQUIRE(!file.refused);
		return ModRules::Resolve(file, [](const CoopRules::Record& a_record, std::string& a_why) -> std::optional<ModRules::Named> {
			if (a_record.plugin == "Example.esp" && (a_record.editorId == "EX_Story" || a_record.local == 0x800u)) {
				return ModRules::Named{ STORY, false, { 10, 20, 30, 40, 50 } };
			}
			if (a_record.plugin == "Example.esp" && a_record.editorId == "EX_Side") {
				return ModRules::Named{ SIDE, false, { 5 } };
			}
			if (a_record.plugin == "Skyrim.esm" && a_record.editorId == "TG08B") {
				return ModRules::Named{ BASE, true, { 30, 35, 40 } };
			}
			a_why = "no quest of that name";
			return std::nullopt;
		});
	}

	Set Of(std::string_view a_lines)
	{
		Set set;
		set.Use(Read(a_lines).rules);
		return set;
	}
}

TEST("mod rules: a whole quest is shared or each player's own by its file; a rule for a stage says nothing of the quest")
{
	CHECK(Of("EX_Side * share\n").Shares(SIDE) == true);
	CHECK(Of("EX_Side * dont-share\n").Shares(SIDE) == false);
	CHECK(Of("EX_Side * own-choice\n").Shares(SIDE) == false);
	CHECK(Of("EX_Side * dont-share\nEX_Side * share\n").Shares(SIDE) == true);  // the later line
	CHECK(!Of("EX_Side 5 dont-share\n").Shares(SIDE));
	CHECK(!Of("EX_Side * everyone-moves\n").Shares(SIDE));
	CHECK(!Of("EX_Side * dont-share\n").Shares(STORY));
}

TEST("mod rules: each word does what it says to a stage a friend set")
{
	const auto set = Of("EX_Story 10 own-choice\nEX_Story 20 near-moves\nEX_Story 30 everyone-moves warn=5\nEX_Story 40 no-move\nEX_Story 50 only-doer\n");
	CHECK(set.Of(STORY, 10).treat == Treat::kOwn);
	CHECK(set.Of(STORY, 20).treat == Treat::kNear);
	CHECK((set.Of(STORY, 30) == (Set::Stage{ Treat::kEveryone, 5 })));
	CHECK(set.Of(STORY, 40).treat == Treat::kPlain);
	CHECK(set.Of(STORY, 50).treat == Treat::kOwn);
	CHECK(set.Of(STORY, 60).treat == Treat::kNone);
	CHECK(set.Of(SIDE, 10).treat == Treat::kNone);
	CHECK(Of("EX_Story 30 everyone-moves\n").Of(STORY, 30).warn == QuestRule::WARN);
}

TEST("mod rules: the closest rule of a group counts, of equals the later; sharing stands above moving")
{
	const auto set = Of("EX_Story 20 near-moves\nEX_Story 10-40 no-move\nEX_Story * only-doer\n");
	CHECK(set.Of(STORY, 20).treat == Treat::kNear);
	CHECK(set.Of(STORY, 30).treat == Treat::kPlain);
	CHECK(set.Of(STORY, 50).treat == Treat::kOwn);
	CHECK(Of("EX_Story 10-20 near-moves\nEX_Story 10-40 no-move\n").Of(STORY, 20).treat == Treat::kNear);
	CHECK(Of("EX_Story 20 near-moves\nEX_Story 20 no-move\n").Of(STORY, 20).treat == Treat::kPlain);
	CHECK(Of("EX_Story 20 dont-share\nEX_Story 20 no-move\n").Of(STORY, 20).treat == Treat::kOwn);
	CHECK(Of("EX_Story * dont-share\nEX_Story 20 share\nEX_Story 20 near-moves\n").Of(STORY, 20).treat == Treat::kNear);
}

TEST("mod rules: a stage of a quest not started here is judged by the quest's start-up stage too, the stricter of the two")
{
	const auto set = Of("EX_Story 10 near-moves\nEX_Story 30 only-doer\n");
	CHECK(set.Of(STORY, 20, 10).treat == Treat::kNear);
	CHECK(set.Of(STORY, 30, 10).treat == Treat::kOwn);
	CHECK(set.Of(STORY, 20, std::nullopt).treat == Treat::kNone);
}

TEST("mod rules: what a file can't have is left out with its line said, and the rest counts")
{
	const auto read = Read("EX_Gone * share\nEX_Story 15 near-moves\nEX_Story scene:0x000123 everyone-moves\nSkyrim.esm:TG08B 35 no-move\nSkyrim.esm:TG08B 35 own-choice\n0x000800 10 near-moves\n");
	REQUIRE(read.rules.size() == 2);
	CHECK(read.rules[0].questId == BASE);
	CHECK(read.rules[1].questId == STORY);
	REQUIRE(read.said.size() == 4);
	CHECK(read.said[0] == "line 4: no quest of that name");
	CHECK(read.said[1].starts_with("line 5: "));
	CHECK(read.said[2].starts_with("line 6: "));
	CHECK(read.said[3].starts_with("line 7: "));
	// a word this mod does not act on is the reader's to say, and no rule
	const auto file = CoopRules::Parse("coop-rules 1\ngame skyrimse\nplugin Example.esp\nEX_Story 20 hostile\n", ModRules::GAME, "Example.esp", ModRules::SUPPORT);
	CHECK(file.rules.empty());
	CHECK(file.mistakeCount == 1);
}

TEST("mod rules: the message comes back as it went; an empty set is said too; a word unknown here, a stage range turned round or a warning too long is refused")
{
	static_assert(Type(MT::kQuestRules) == 131);
	const QuestRuleSet said{ true, { { STORY, 10, 20, static_cast<std::uint8_t>(CoopRules::Word::kNearMoves), 0, false }, { SIDE, 0, 0xFFFF, static_cast<std::uint8_t>(CoopRules::Word::kShare), 10, true } } };
	auto             packet = Protocol::Encode(said);
	CHECK(Protocol::DecodeQuestRules(packet) == said);
	CHECK((Protocol::DecodeQuestRules(Protocol::Encode(QuestRuleSet{ true, {} })) == QuestRuleSet{ true, {} }));
	CHECK(!Protocol::DecodeQuestRules(Protocol::Encode(QuestRuleSet{ false, {} })));
	packet.push_back(0);
	CHECK(!Protocol::DecodeQuestRules(packet));
	const auto one = [](QuestRule a_rule) { return Protocol::DecodeQuestRules(Protocol::Encode(QuestRuleSet{ true, { a_rule } })).has_value(); };
	CHECK(one({ STORY, 10, 20, 0, 0, false }));
	CHECK(!one({ STORY, 20, 10, 0, 0, false }));
	CHECK(!one({ STORY, 10, 20, QuestRule::WORDS, 0, false }));
	CHECK(!one({ STORY, 10, 20, 0, QuestRule::MAX_WARN + 1, false }));
	static_assert(QuestRule::WORDS == static_cast<std::uint8_t>(CoopRules::Word::kCount));
	static_assert(QuestRule::MAX_WARN == CoopRules::MAX_WARN);

	std::vector<QuestRule> many(Protocol::MAX_QUEST_RULES * 2 + 1, QuestRule{ STORY, 10, 10, 0, 0, false });
	const auto             batches = Protocol::RuleBatches(many);
	REQUIRE(batches.size() == 3);
	CHECK(Protocol::DecodeQuestRules(batches[0])->first);
	CHECK(!Protocol::DecodeQuestRules(batches[1])->first);
	CHECK(Protocol::RuleBatches({}).size() == 1);
}

TEST("mod rules: a rule for a quest the other side lacks is left out, and the set is begun again all the same")
{
	CHECK(FormTranslate::CarriesForms(MT::kQuestRules));
	const FormIds::Mapper mapper{ { "Skyrim.esm", "Mod.esp", "Only.esp" }, { "Skyrim.esm", "Else.esp", "Mod.esp" } };
	const auto            out = FormTranslate::Translate(mapper, FormTranslate::Way::kToSession, Protocol::Encode(QuestRuleSet{ true, { { 0x01000800, 10, 10, 0, 0, false }, { 0x02000800, 10, 10, 0, 0, false } } }));
	REQUIRE(out.kind == FormTranslate::Result::Kind::kChanged);
	CHECK((Protocol::DecodeQuestRules(out.packet) == QuestRuleSet{ true, { { 0x02000800, 10, 10, 0, 0, false } } }));
	const auto none = FormTranslate::Translate(mapper, FormTranslate::Way::kToSession, Protocol::Encode(QuestRuleSet{ true, { { 0x02000800, 10, 10, 0, 0, false } } }));
	REQUIRE(none.kind == FormTranslate::Result::Kind::kChanged);
	CHECK((Protocol::DecodeQuestRules(none.packet) == QuestRuleSet{ true, {} }));
	CHECK(FormTranslate::Translate(mapper, FormTranslate::Way::kToSession, Protocol::Encode(QuestRuleSet{ false, { { 0x02000800, 10, 10, 0, 0, false } } })).kind ==
		  FormTranslate::Result::Kind::kDrop);
}

TEST("mod rules: over the server the host's set counts for everyone, a joiner hears it ahead of the quests, and nobody else's is passed on")
{
	Server::Options options;
	options.hostIdentity = 77;
	Fixture f{ options };
	f.fake->SetLocal(1);
	REQUIRE(f.Join(1, Fixture::MakeHello("ada", 77)));
	REQUIRE(f.Join(2, Fixture::MakeHello("ben", 78)));
	const QuestRule first{ STORY, 10, 10, 1, 0, false };
	const QuestRule second{ SIDE, 5, 5, 1, 0, false };
	f.fake->Deliver(1, Protocol::Encode(QuestRuleSet{ true, { first } }));
	f.fake->Deliver(1, Protocol::Encode(QuestRuleSet{ false, { second } }));
	auto heard = f.fake->WaitFor(2, Type(MT::kQuestRules));
	REQUIRE(heard);
	CHECK((Protocol::DecodeQuestRules(*heard) == QuestRuleSet{ true, { first } }));
	heard = f.fake->WaitFor(2, Type(MT::kQuestRules));
	REQUIRE(heard);
	CHECK((Protocol::DecodeQuestRules(*heard) == QuestRuleSet{ false, { second } }));

	f.fake->Deliver(2, Protocol::Encode(QuestRuleSet{ true, {} }));  // a friend's own are not the session's
	REQUIRE(f.LoggedSoon("its co-op rules are not the session's"));
	f.fake->Deliver(1, Protocol::Encode(Protocol::QuestBatch{ 0, { { STORY, Protocol::QuestEntry::kStage, 10, 0 } } }));
	REQUIRE(f.fake->Settle());

	REQUIRE(f.Join(3, Fixture::MakeHello("cat", 79)));
	const auto               toCat = f.fake->TakeThrough(3, Type(MT::kRemoteQuests));
	std::vector<QuestRule>   ahead;
	for (const auto& packet : toCat) {
		if (const auto rules = Protocol::DecodeQuestRules(packet)) {
			ahead.insert(ahead.end(), rules->rules.begin(), rules->rules.end());
		}
	}
	CHECK((ahead == std::vector<QuestRule>{ first, second }));

	(void)f.fake->Take(2);
	f.fake->Deliver(1, Protocol::Encode(QuestRuleSet{ true, { second } }));  // a set begun again takes the place of the old
	REQUIRE(f.fake->WaitFor(2, Type(MT::kQuestRules)));
	REQUIRE(f.Join(4, Fixture::MakeHello("dan", 80)));
	heard = f.fake->WaitFor(4, Type(MT::kQuestRules));
	REQUIRE(heard);
	CHECK((Protocol::DecodeQuestRules(*heard) == QuestRuleSet{ true, { second } }));
}

TEST("mod rules: a file's word with this mod's own row: the row that keeps a stage stays, the others give way")
{
	using V = QuestRules::StageVerdict;
	CHECK(ModRules::VerdictHere(Treat::kNone, std::nullopt) == std::nullopt);
	CHECK(ModRules::VerdictHere(Treat::kNone, V::kMoves) == V::kMoves);
	CHECK(ModRules::VerdictHere(Treat::kNear, std::nullopt) == V::kMoves);
	CHECK(ModRules::VerdictHere(Treat::kNear, V::kOwn) == V::kOwn);
	CHECK(ModRules::VerdictHere(Treat::kEveryone, V::kOwn) == V::kOwn);
	CHECK(ModRules::VerdictHere(Treat::kEveryone, V::kMoves) == std::nullopt);
	CHECK(ModRules::VerdictHere(Treat::kOwn, V::kMoves) == V::kOwn);
	CHECK(ModRules::TakesAlong(Treat::kEveryone, false));
	CHECK(ModRules::TakesAlong(Treat::kPlain, false));
	CHECK(!ModRules::TakesAlong(Treat::kEveryone, true));  // a joiner is not carried through the story's past
	CHECK(!ModRules::TakesAlong(Treat::kNear, false));
	CHECK(!ModRules::TakesAlong(Treat::kNone, false));
}

TEST("mod rules: a stage everyone goes along with waits out its warning, shown once; the next time it warns again")
{
	using namespace std::chrono_literals;
	ModRules::Warnings warnings;
	const auto         t = ModRules::Warnings::Clock::time_point{} + 100s;
	bool               fresh = false;
	CHECK(warnings.Holds(STORY, 20, 10, t, fresh));
	CHECK(fresh);
	CHECK(warnings.Holds(STORY, 20, 10, t + 9s, fresh));
	CHECK(!fresh);
	CHECK(!warnings.Holds(STORY, 20, 10, t + 10s, fresh));
	CHECK(!fresh);
	CHECK(warnings.Holds(STORY, 30, 10, t + 10s, fresh));  // each stage its own
	CHECK(fresh);
	warnings.Made(STORY, 20);
	CHECK(warnings.Holds(STORY, 20, 10, t + 11s, fresh));
	CHECK(fresh);
	CHECK(!warnings.Holds(SIDE, 5, 0, t, fresh));  // no seconds, no warning
	CHECK(!fresh);
}

TEST("mod rules: a file shares a quest or keeps it, another version of the mod keeps it whatever the file says, a job stays the host's run")
{
	using C = QuestRules::Class;
	CHECK(ModRules::ClassHere(C::kUntyped, true, false) == C::kShared);
	CHECK(ModRules::ClassHere(C::kUntyped, std::nullopt, false) == C::kUntyped);
	CHECK(ModRules::ClassHere(C::kShared, false, false) == C::kOwn);
	CHECK(ModRules::ClassHere(C::kShared, true, true) == C::kOwn);
	CHECK(ModRules::ClassHere(C::kRadiant, true, false) == C::kRadiant);
	CHECK(ModRules::ClassHere(C::kRadiant, false, false) == C::kOwn);
	CHECK(ModRules::ClassHere(C::kNoName, true, false) == C::kNoName);
}

TEST("mod rules: an option near-moves does not use is said, and the rule counts")
{
	const auto read = Read("EX_Story 20 near-moves far=mark\n");
	CHECK(read.rules.size() == 1);
	REQUIRE(read.said.size() == 1);
	CHECK(read.said[0].starts_with("line 4: near-moves counts"));
	CHECK(Read("EX_Story 20 near-moves\n").said.empty());
}

TEST("mod rules: without the guard on a far friend's stage, what mods add is each player's own, whatever a file says; the base game's quests go on")
{
	using C = QuestRules::Class;
	constexpr std::uint32_t BASE = 0x0001F251, ADD_ON = 0x04017F8E, MOD = 0x05000800, LIGHT = 0xFE001800;
	for (const auto quest : { BASE, ADD_ON, MOD, LIGHT }) {
		CHECK(!ModRules::ApartHere(quest, false, true));
		CHECK(ModRules::ApartHere(quest, true, true));  // another version
	}
	CHECK(!ModRules::ApartHere(BASE, false, false));
	CHECK(!ModRules::ApartHere(ADD_ON, false, false));
	CHECK(ModRules::ApartHere(MOD, false, false));
	CHECK(ModRules::ApartHere(LIGHT, false, false));
	CHECK(ModRules::ClassHere(C::kShared, true, ModRules::ApartHere(MOD, false, false)) == C::kOwn);
	CHECK(ModRules::ClassHere(C::kRadiant, std::nullopt, ModRules::ApartHere(MOD, false, false)) == C::kOwn);
	CHECK(ModRules::ClassHere(C::kShared, std::nullopt, ModRules::ApartHere(BASE, false, false)) == C::kShared);
}

TEST("mod rules: a guard that is not whole stops no stage and no start of the base game's, and every one of what mods add")
{
	for (const auto& audited : QuestRules::QUEST_AUDIT) {
		CHECK(ModRules::MayTouch(audited.formId, false));
	}
	for (const std::uint32_t quest : { 0x05000800u, 0x2A000D62u, 0xFD000800u, 0xFE001800u }) {
		CHECK(!ModRules::MayTouch(quest, false));
		CHECK(ModRules::MayTouch(quest, true));
	}
}
