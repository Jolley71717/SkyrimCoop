#include "Test.h"

#include "PasswordStore.h"
#include "Redact.h"
#include "Settings.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

// How the session's password is kept in SkyrimCoop.ini (src/PasswordStore.h), with a stand-in for the Windows call.
namespace
{
	using PasswordStore::Vault;

	// Turned around behind a mark of the user's: not the password as typed, and opened only by the same user.
	Vault UserOf(char a_mark)
	{
		return {
			.protect = [a_mark](std::string_view a_bytes) -> std::optional<std::string> { return a_mark + std::string{ a_bytes.rbegin(), a_bytes.rend() }; },
			.open = [a_mark](std::string_view a_bytes) -> std::optional<std::string> {
				if (!a_bytes.starts_with(a_mark)) {
					return std::nullopt;
				}
				a_bytes.remove_prefix(1);
				return std::string{ a_bytes.rbegin(), a_bytes.rend() };
			},
		};
	}

	const Vault US = UserOf('\x01');
	const Vault NONE{
		.protect = [](std::string_view) -> std::optional<std::string> { return std::nullopt; },
		.open = [](std::string_view) -> std::optional<std::string> { return std::nullopt; },
	};
	const std::string BEFORE = "# mine\r\niPort = 7780\r\nsPassword =\r\nsLanguage =\r\n";

	std::string PasswordIn(const std::string& a_text, const Vault& a_vault) { return Settings::Parse(a_text, nullptr, &a_vault).password; }
}

TEST("password store: what the menu writes is not the password as typed, and reads back as it, whatever is in it")
{
	for (const std::string password : { "sweetroll", " spaces ", "a = b # c", "p\xC3\xA4ss", "protected:00" }) {
		const auto change = PasswordStore::Set(BEFORE, "sPassword", password, US);
		CHECK(!change.forNow);
		CHECK(change.text.find(password) == std::string::npos);
		CHECK(PasswordIn(change.text, US) == password);
		CHECK(IniFile::SetValue(change.text, "sPassword", "") == BEFORE);  // no other line is touched
	}
	CHECK(PasswordStore::Set(PasswordStore::Set(BEFORE, "sPassword", "sweetroll", US).text, "sPassword", "", US).text == BEFORE);  // none again
}

TEST("password store: one typed into the file by hand works, and is protected with the menu's next save of any setting")
{
	const std::string typed = "sPassword = sweetroll\niPort = 7780\n";
	CHECK(PasswordIn(typed, US) == "sweetroll");
	const auto change = PasswordStore::Set(typed, "iPort", "7781", US);
	CHECK(!change.forNow);
	CHECK(change.text.find("sweetroll") == std::string::npos);
	CHECK(change.text.ends_with("\niPort = 7781\n"));
	CHECK(PasswordIn(change.text, US) == "sweetroll");
	CHECK(PasswordStore::Set(change.text, "iPort", "7780", US).text == IniFile::SetValue(change.text, "iPort", "7780"));  // not protected twice
	// One that only begins like a protected one is a password.
	CHECK(PasswordIn("sPassword = protected:sweet\n", US) == "protected:sweet");
	CHECK(PasswordIn("sPassword = protected:\n", US) == "protected:");
}

TEST("password store: one that can't be protected is for now alone and never written")
{
	const auto change = PasswordStore::Set(BEFORE, "sPassword", "sweetroll", NONE);
	CHECK(change.forNow == "sweetroll");
	CHECK(change.text == BEFORE);
	// Another setting is saved all the same; the line the player typed stays theirs.
	const auto other = PasswordStore::Set("sPassword = mine\niPort = 7780\n", "iPort", "7781", NONE);
	CHECK(!other.forNow);
	CHECK(other.text == "sPassword = mine\niPort = 7781\n");
}

TEST("password store: a file from another PC or user has a password that is lost, not none, and the log's note has nothing of it")
{
	const auto               text = PasswordStore::Set(BEFORE, "sPassword", "sweetroll", US).text;
	std::vector<std::string> notes;
	const auto               other = UserOf('\x02');
	const auto               values = Settings::Parse(text, &notes, &other);
	CHECK(values.password.empty());
	CHECK(values.passwordLost);
	REQUIRE(notes.size() == 1);
	CHECK(notes[0].find("protected:") == std::string::npos);
	CHECK(Settings::Parse(text).passwordLost);  // with nothing to open it at all
	CHECK(!Settings::Parse(BEFORE, nullptr, &other).passwordLost);
	CHECK(!Settings::Parse(text, nullptr, &US).passwordLost);
	// Entered again, it is ours.
	CHECK(PasswordIn(PasswordStore::Set(text, "sPassword", "mead", other).text, other) == "mead");
}

TEST("password store: the ini's password line never gets into the log that goes with a bug report, typed or protected")
{
	const auto stored = *IniFile::GetValue(PasswordStore::Set(BEFORE, "sPassword", "sweetroll", US).text, "sPassword");
	for (const auto& line : std::vector<std::string>{ "sPassword = sweetroll", "sPassword=sweetroll", "sPassword\t = sweet roll # 1", "sPassword = " + stored }) {
		CHECK(Redact::Scrub(line) == "sPassword = (left out)");
		CHECK(Redact::Scrub("Config: at 203.0.113.7: " + line) == "Config: at 203.0.113.x: sPassword = (left out)");
	}
	CHECK(Redact::Scrub("Config: sPassword changed in the menu") == "Config: sPassword changed in the menu");
}
