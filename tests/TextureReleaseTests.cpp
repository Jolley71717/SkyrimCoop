#include "Test.h"

#include "game/TextureReleaseRules.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

// The fix for the game's texture leak (src/game/TextureRelease.h): what it may touch, and which releases it leaves out.

namespace
{
	using TextureReleaseRules::Hash;
	using TextureReleaseRules::Judge;
	using TextureReleaseRules::ReleaseEach;
	using TextureReleaseRules::Verdict;

	// A Direct3D object: a release after its last is the fault, seen here instead of a crash.
	struct Object
	{
		std::uint32_t references = 1;
		int           releases = 0;
		int           afterTheLast = 0;

		std::uint32_t Release()
		{
			++releases;
			if (references == 0) {
				++afterTheLast;
				return 0;
			}
			return --references;
		}
	};

	std::vector<std::uint8_t> Code()
	{
		std::vector<std::uint8_t> code(TextureReleaseRules::CODE_SIZE);
		for (std::size_t i = 0; i < code.size(); ++i) {
			code[i] = static_cast<std::uint8_t>(i * 37 + 11);
		}
		return code;
	}
	Verdict Of(const std::vector<std::uint8_t>& a_code, std::uint64_t a_hash)
	{
		return Judge(true, true, false, [&] { return std::span<const std::uint8_t>{ a_code }; }, a_hash);
	}
}

TEST("texture leak: the hash is FNV-1a, so the function's own hash can be made again with any tool")
{
	CHECK(Hash({}) == 0xCBF29CE484222325);
	constexpr std::array<std::uint8_t, 6> FOOBAR{ 'f', 'o', 'o', 'b', 'a', 'r' };
	CHECK(Hash(FOOBAR) == 0x85944171F73967E8);  // the algorithm's published test value
}

TEST("texture leak: fixed only while every byte of the function is the game's")
{
	const auto code = Code();
	const auto hash = Hash(code);
	CHECK(Of(code, hash) == Verdict::kFix);
	int missed = 0;
	for (std::size_t i = 0; i < code.size(); ++i) {  // another mod's change anywhere: a jump at the start, a byte at the end
		for (const std::uint8_t change : { 0x01, 0x80, 0xFF }) {
			auto other = code;
			other[i] ^= change;
			missed += Of(other, hash) == Verdict::kOtherCode ? 0 : 1;
		}
	}
	CHECK(missed == 0);
	CHECK(Of({ code.begin(), code.end() - 1 }, hash) == Verdict::kOtherCode);
	CHECK(Of({}, Hash({})) == Verdict::kOtherCode);  // nothing read is never a match
	CHECK(Of(code, TextureReleaseRules::CODE_HASH) == Verdict::kOtherCode);
}

TEST("texture leak: turned off or in another version, the code is not even looked at")
{
	int        looked = 0;
	const auto code = Code();
	const auto read = [&] {
		++looked;
		return std::span<const std::uint8_t>{ code };
	};
	CHECK(Judge(false, true, false, read, Hash(code)) == Verdict::kOff);
	CHECK(Judge(true, false, false, read, Hash(code)) == Verdict::kOtherGame);
	CHECK(Judge(false, true, true, read, Hash(code)) == Verdict::kOff);
	CHECK(Judge(true, false, true, read, Hash(code)) == Verdict::kOtherGame);
	CHECK(looked == 0);
	CHECK(Judge(true, true, false, read, Hash(code)) == Verdict::kFix);
	CHECK(looked == 1);
}

TEST("texture leak: beside the other fix ours stays off, and a plugin of that name that changed nothing is not called a fix")
{
	const auto code = Code();
	auto       theirs = code;
	theirs[0] = 0xE9;  // its jump
	const auto of = [&](const std::vector<std::uint8_t>& a_code) {
		return Judge(true, true, true, [&] { return std::span<const std::uint8_t>{ a_code }; }, Hash(code));
	};
	CHECK(of(theirs) == Verdict::kTheirs);
	CHECK(of(code) == Verdict::kTheirsIdle);
}

// What 1.7.104 does itself (+100F190): view, texture, second slot, then texture, second slot, view again.
namespace
{
	void AsTheGame(Object* a_texture, Object* a_second, Object* a_view)
	{
		for (auto* const object : { a_view, a_texture, a_second, a_texture, a_second, a_view }) {
			if (object) {
				object->Release();
			}
		}
	}
}

TEST("texture leak: the game's own way releases after the last, and these objects show it")
{
	Object texture, view;
	AsTheGame(&texture, nullptr, &view);
	CHECK(texture.afterTheLast == 1);
	CHECK(view.afterTheLast == 1);
}

TEST("texture leak: every set of slots, each object once and none after its last")
{
	for (int slots = 0; slots < 8; ++slots) {
		Object     texture, second, view;
		const bool has[]{ (slots & 1) != 0, (slots & 2) != 0, (slots & 4) != 0 };
		CHECK(ReleaseEach<Object>(has[0] ? &texture : nullptr, has[1] ? &second : nullptr, has[2] ? &view : nullptr) == 0);
		CHECK(texture.releases == (has[0] ? 1 : 0) && texture.afterTheLast == 0);
		CHECK(second.releases == (has[1] ? 1 : 0) && second.afterTheLast == 0);
		CHECK(view.releases == (has[2] ? 1 : 0) && view.afterTheLast == 0);
	}
}

TEST("texture leak: a reference somebody else holds is left to them")
{
	Object texture{ .references = 2 }, view;
	CHECK(ReleaseEach<Object>(&texture, nullptr, &view) == 1);
	CHECK(texture.references == 1);
	texture.Release();  // the holder lets go: its own release is the last, not one too many
	CHECK(texture.references == 0 && texture.afterTheLast == 0);
	CHECK(view.references == 0 && view.afterTheLast == 0);
}

TEST("texture leak: one object in two slots holds a reference for each")
{
	Object both{ .references = 2 }, view;
	ReleaseEach<Object>(&both, &both, &view);
	CHECK(both.references == 0 && both.afterTheLast == 0);
}

TEST("texture leak: only the last user of a texture frees it")
{
	std::uint32_t users = 3;
	int           frees = 0;
	for (int i = 0; i < 3; ++i) {
		frees += TextureReleaseRules::WasLast(users--) ? 1 : 0;
	}
	CHECK(frees == 1);
	CHECK(!TextureReleaseRules::WasLast(0));  // a count that is spent already frees nothing again
}

TEST("texture leak: every state has a word of its own for the test tools")
{
	std::vector<std::string_view> words;
	for (const auto state : { Verdict::kWaiting, Verdict::kFix, Verdict::kOff, Verdict::kOtherGame, Verdict::kTheirs, Verdict::kTheirsIdle, Verdict::kOtherCode, Verdict::kTakenOver }) {
		const auto word = TextureReleaseRules::Word(state);
		CHECK(word != "unknown" && std::ranges::find(words, word) == words.end());
		words.push_back(word);
	}
	CHECK(TextureReleaseRules::Word(Verdict::kFix) == "on");
}
