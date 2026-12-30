#include "Test.h"

#include "game/FarRules.h"
#include "game/PluginRecords.h"

#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

// Which references a plugin file has (src/game/PluginRecords.h), by small files made here.

using namespace PluginRecords;

namespace
{
	void Add32(std::string& a_to, std::uint32_t a_value)
	{
		a_to.append(reinterpret_cast<const char*>(&a_value), sizeof(a_value));
	}

	std::string Record(const char* a_type, std::uint32_t a_flags, std::uint32_t a_id, const std::string& a_data = "data")
	{
		std::string out{ a_type, 4 };
		Add32(out, static_cast<std::uint32_t>(a_data.size()));
		Add32(out, a_flags);
		Add32(out, a_id);
		out.append(8, '\0');
		return out + a_data;
	}

	std::string Group(const std::string& a_label, std::uint32_t a_kind, const std::string& a_inside)
	{
		std::string out = "GRUP";
		Add32(out, static_cast<std::uint32_t>(a_inside.size() + 24));
		out += a_label;
		Add32(out, a_kind);
		out.append(8, '\0');
		return out + a_inside;
	}

	std::string Header(const std::vector<std::string>& a_masters)
	{
		std::string fields;
		for (const auto& master : a_masters) {
			const auto size = static_cast<std::uint16_t>(master.size() + 1);
			fields += "MAST";
			fields.append(reinterpret_cast<const char*>(&size), sizeof(size));
			fields += master;
			fields += '\0';
		}
		return Record("TES4", 0, 0, fields);
	}

	bool LookIn(const std::string& a_file, const std::string& a_name, Wanted& a_wanted)
	{
		return Look(a_name, a_file.size(), [&](std::uint64_t a_at, void* a_to, std::size_t a_count) {
			if (a_at > a_file.size() || a_count > a_file.size() - a_at) {
				return false;
			}
			std::memcpy(a_to, a_file.data() + a_at, a_count);
			return true;
		}, a_wanted);
	}

	std::string Field(const std::string& a_type, const std::string& a_data)
	{
		const auto size = static_cast<std::uint16_t>(a_data.size() > 0xFFFF ? 0 : a_data.size());
		return a_type + std::string{ reinterpret_cast<const char*>(&size), sizeof(size) } + a_data;
	}

	const std::string FOUR(4, '\0');
}

TEST("plugin records: a reference is found in the cells' and worlds' groups, by its plugin's own number; the last file has the say")
{
	const auto base = Header({}) + Group("CONT", 0, Record("CONT", 0, 0x000005)) +
	                  Group("CELL", 0, Group(FOUR, 2, Record("CELL", 0, 0x10) + Group(FOUR, 6, Group(FOUR, 9, Record("REFR", 0, 0x11) + Record("REFR", 0x20, 0x12) + Record("REFR", 0, 0x13))))) +
	                  Group("WRLD", 0, Record("WRLD", 0, 0x20) + Group(FOUR, 1, Record("ACHR", 0, 0x21)));
	Wanted wanted{ { { "base.esm", 0x05 }, Said::kNothing }, { { "base.esm", 0x11 }, Said::kNothing }, { { "base.esm", 0x12 }, Said::kNothing }, { { "base.esm", 0x13 }, Said::kNothing },
		{ { "base.esm", 0x21 }, Said::kNothing }, { { "base.esm", 0x99 }, Said::kNothing }, { { "mod.esp", 0x801 }, Said::kNothing }, { { "other.esp", 0x11 }, Said::kNothing } };
	REQUIRE(LookIn(base, "Base.esm", wanted));
	CHECK((wanted.at({ "base.esm", 0x05 }) == Said::kNothing));  // no reference
	CHECK((wanted.at({ "base.esm", 0x11 }) == Said::kThere));
	CHECK((wanted.at({ "base.esm", 0x12 }) == Said::kDeleted));
	CHECK((wanted.at({ "base.esm", 0x21 }) == Said::kThere));
	CHECK((wanted.at({ "base.esm", 0x99 }) == Said::kNothing));
	CHECK((wanted.at({ "other.esp", 0x11 }) == Said::kNothing));

	// A patch with its masters in another order: 01 is Base.esm there, 02 its own.
	const auto mod = Header({ "Other.esp", "BASE.ESM" }) + Group("CELL", 0, Record("REFR", 0x20, 0x01000013) + Record("REFR", 0, 0x01000012) + Record("REFR", 0, 0x02000801));
	REQUIRE(LookIn(mod, "Mod.esp", wanted));
	CHECK((wanted.at({ "base.esm", 0x13 }) == Said::kDeleted));
	CHECK((wanted.at({ "base.esm", 0x12 }) == Said::kThere));  // brought back
	CHECK((wanted.at({ "base.esm", 0x11 }) == Said::kThere));  // not touched
	CHECK((wanted.at({ "mod.esp", 0x801 }) == Said::kThere));
	CHECK((wanted.at({ "other.esp", 0x11 }) == Said::kNothing));
}

TEST("plugin records: a file cut short, or that is none, says nothing may be concluded")
{
	const auto whole = Header({ "Base.esm" }) + Group("CELL", 0, Record("REFR", 0, 0x01000011) + Record("REFR", 0, 0x01000012));
	for (std::size_t n = 0; n < whole.size(); ++n) {
		Wanted wanted{ { { "mod.esp", 0x12 }, Said::kNothing } };
		const bool read = LookIn(whole.substr(0, n), "Mod.esp", wanted);
		CHECK((!read || n == Header({ "Base.esm" }).size()));  // a header alone is a whole plugin
	}
	Wanted wanted{ { { "mod.esp", 0x12 }, Said::kNothing } };
	CHECK(LookIn(whole, "Mod.esp", wanted));
	CHECK((wanted.at({ "mod.esp", 0x12 }) == Said::kThere));
	CHECK(!LookIn("not a plugin, though it is longer than a header", "Mod.esp", wanted));
}

TEST("plugin records: a header field over 65,535 bytes says its size in one before it, and the masters after it are read")
{
	const std::string big(70000, 'x');
	std::string       size;
	Add32(size, static_cast<std::uint32_t>(big.size()));
	const auto fields = Field("XXXX", size) + Field("ONAM", big) + Field("MAST", std::string{ "Base.esm" } + '\0');
	const auto file = Record("TES4", 0, 0, fields) + Group("CELL", 0, Record("REFR", 0, 0x00000011) + Record("REFR", 0, 0x01000012));
	Wanted     wanted{ { { "base.esm", 0x11 }, Said::kNothing }, { { "mod.esp", 0x12 }, Said::kNothing } };
	REQUIRE(LookIn(file, "Mod.esp", wanted));
	CHECK((wanted.at({ "base.esm", 0x11 }) == Said::kThere));
	CHECK((wanted.at({ "mod.esp", 0x12 }) == Said::kThere));

	CHECK(!LookIn(Record("TES4", 0, 0, Field("XXXX", size)), "Mod.esp", wanted));  // nothing after it
	CHECK(!LookIn(Record("TES4", 0, 0, Field("XXXX", "12") + Field("ONAM", big)), "Mod.esp", wanted));
}

TEST("far holders: the files are asked once some are away long, or many wait; after a reading without an answer not for a while")
{
	using namespace std::chrono_literals;
	using FarRules::Asker;
	const FarRules::Clock::time_point T0{ 1h };

	Asker few;
	CHECK(few.Look(T0, { 1, 2 }, false).ask.empty());
	CHECK(few.Look(T0 + Asker::FIRST_LOOK - 1s, { 1, 2 }, false).ask.empty());
	CHECK(few.Look(T0 + Asker::FIRST_LOOK, { 1, 2 }, true).ask.empty());  // the files are being read
	CHECK((few.Look(T0 + Asker::FIRST_LOOK, { 1, 2 }, false).ask == std::vector<std::uint32_t>{ 1, 2 }));
	few.Answer({ { 1, true }, { 2, false } });
	const auto known = few.Look(T0 + Asker::FIRST_LOOK + 10s, { 1, 2 }, false);
	CHECK((known.never == std::vector<std::uint32_t>{ 1 }));
	CHECK(known.ask.empty());

	std::vector<std::uint32_t> all;
	for (std::uint32_t i = 0; i < Asker::MANY; ++i) {
		all.push_back(i + 1);
	}
	Asker many;
	CHECK(many.Look(T0, all, false).ask.size() == Asker::MANY);
	// One damaged plugin: no answer comes.
	int asked = 0;
	for (auto t = T0 + 10s; t < T0 + Asker::AGAIN; t += 10s) {
		asked += many.Look(t, all, false).ask.empty() ? 0 : 1;
	}
	CHECK(asked == 0);
	CHECK(many.Look(T0 + Asker::AGAIN, all, false).ask.size() == Asker::MANY);
	// An answer lifts that: others may be asked about at once.
	std::unordered_map<std::uint32_t, bool> answer;
	for (auto& id : all) {
		answer[id] = false;
		id += Asker::MANY;
	}
	many.Answer(answer);
	CHECK(many.Look(T0 + Asker::AGAIN + 10s, all, false).ask.size() == Asker::MANY);
}
