#include "Test.h"

#include "SourceTree.h"

#include <map>
#include <regex>
#include <set>
#include <string>

// What the developer channel says of an actor (src/DevCommands.cpp). A lane's line takes the first field of a name, so a second one
// of the same name is never read: a check on it can only fail, or pass on the wrong value.
TEST("describe: every field of an answer has a name of its own")
{
	const auto root = SourceTree::Root();
	REQUIRE(root);
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src" / "DevCommands.cpp"));
	const std::regex           field{ R"re(\badd\("([A-Za-z0-9_]+)")re" };
	std::map<std::string, int> names;
	for (std::sregex_iterator it{ code.begin(), code.end(), field }, end; it != end; ++it) {
		++names[(*it)[1].str()];
	}
	CHECK(names.size() > 60);  // the scan finds them
	const std::set<std::string> eitherOr{ "ccZ", "ccVelZ" };  // the two halves of one if
	for (const auto& [name, count] : names) {
		if (count != 1 && !eitherOr.contains(name)) {
			Test::Fail("src/DevCommands.cpp", 0, "two fields are called " + name);
		}
	}
}
