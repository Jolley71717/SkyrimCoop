#include "Test.h"

#include "SourceTree.h"

#include <regex>

// The one place that finds a script bound to a form and reads or writes its properties (src/game/Scripts.h), and the one way to ask
// for a quest's stage (QuestSync::Done). Both run only in the game, so what is looked at here is that nobody has a way of their own.

namespace
{
	template <class Look>
	void EachSource(Look a_look)
	{
		const auto root = SourceTree::Root();
		REQUIRE(root);
		std::size_t seen = 0;
		for (const auto& entry : std::filesystem::directory_iterator(*root / "src/game")) {
			if (entry.path().extension() == ".cpp") {
				++seen;
				a_look(entry.path().stem().string(), SourceTree::WithoutComments(SourceTree::Read(entry.path())));
			}
		}
		CHECK(seen > 50);
	}
}

TEST("scripts: a bound script is found, and its properties read and written, in one place")
{
	EachSource([](const std::string& a_module, const std::string& a_code) {
		if (a_module == "Scripts") {
			return;
		}
		for (const char* own : { "->SetPropertyValue(", "\"::{}_var\"" }) {
			if (a_code.contains(own)) {
				Test::Fail(__FILE__, __LINE__, a_module + " has " + own + " of its own: Scripts.h does that");
			}
		}
		if (a_code.contains("->FindBoundObject(") && a_module != "Bosses") {  // which makes the object where there is none
			Test::Fail(__FILE__, __LINE__, a_module + " looks for a bound script itself: Scripts::Of does that");
		}
	});
}

TEST("scripts: a property written into its variable at once says why")
{
	std::size_t writes = 0;
	EachSource([&](const std::string& a_module, const std::string& a_code) {
		static const std::regex call{ R"re(Scripts::SetAtOnce\(([^"\n]*)("[^"]{20,}")?)re" };
		for (auto it = std::sregex_iterator(a_code.begin(), a_code.end(), call); it != std::sregex_iterator(); ++it) {
			++writes;
			if (!(*it)[2].matched) {
				Test::Fail(__FILE__, __LINE__, a_module + ": " + it->str() + "... gives no reason");
			}
		}
	});
	CHECK(writes == 1);  // the armour of the Nightingales
}

TEST("stages: whether a quest's stage is done is asked in one way")
{
	EachSource([](const std::string& a_module, const std::string& a_code) {
		static const std::regex own{ R"(\bbool (Done|AnyDone|DidStage)\((std::string_view|const char\*|const RE::TESQuest\*) )" };
		if (a_module != "QuestSync" && std::regex_search(a_code, own)) {
			Test::Fail(__FILE__, __LINE__, a_module + " asks for a stage in a way of its own: QuestSync::Done, AnyDone and AtOrPast do that");
		}
		if (a_code.contains("DidStage")) {
			Test::Fail(__FILE__, __LINE__, a_module + " reads the bit alone");
		}
	});
	// Off the main thread nothing of the main thread's is read, and a bit judged wrong is not believed.
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/game/QuestSync.cpp"));
	CHECK(code.contains("(MainThread::IsMain() && StageDone(a_quest, a_stage))"));
	CHECK(code.contains("return !bitLies && std::ranges::any_of(Stages(a_quest)"));
	CHECK(code.contains("bitLies = !bit->trusted;"));
}
