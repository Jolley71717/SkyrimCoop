#pragma once

#include <algorithm>
#include <cmath>
#include <format>
#include <charconv>
#include <utility>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The developer channel's text protocol (DevChannel.cpp), without the sockets: lines in, a command and its
// arguments out, the token compared. No game and no Windows here, so it is unit-tested.
//
// Carried from F4Multiplayer's src/DevChannel.cpp (commit 1d29178b1), where these pieces sit inside the socket loop.
namespace DevLine
{
	inline constexpr std::size_t MAX_LINE = 4096;

	// Bytes as they arrive (a recv's worth at a time) in, whole lines out: without the "\n", a "\r" before it
	// dropped, empty lines skipped. A line longer than MAX_LINE with no end in sight makes the buffer give up
	// (Overflowed), and the channel then closes that client.
	class LineBuffer
	{
	public:
		void Append(std::string_view a_bytes) { buffer.append(a_bytes); }

		// The next whole line, if one is there.
		std::optional<std::string> Next()
		{
			for (;;) {
				const auto newline = buffer.find('\n');
				if (newline == std::string::npos) {
					return std::nullopt;
				}
				auto line = buffer.substr(0, newline);
				buffer.erase(0, newline + 1);
				if (!line.empty() && line.back() == '\r') {
					line.pop_back();
				}
				if (!line.empty()) {
					return line;
				}
			}
		}

		[[nodiscard]] bool Overflowed() const { return buffer.size() > MAX_LINE && buffer.find('\n') == std::string::npos; }

	private:
		std::string buffer;
	};

	struct Command
	{
		std::string_view name;
		std::string_view args;  // everything after the first space ("" with none)
	};

	[[nodiscard]] inline Command Split(std::string_view a_line)
	{
		const auto space = a_line.find(' ');
		if (space == std::string_view::npos) {
			return { a_line, {} };
		}
		return { a_line.substr(0, space), a_line.substr(space + 1) };
	}

	// The arguments, split on spaces (runs of spaces count as one).
	[[nodiscard]] inline std::vector<std::string_view> Words(std::string_view a_args)
	{
		std::vector<std::string_view> words;
		std::size_t                   at = 0;
		while (at < a_args.size()) {
			const auto start = a_args.find_first_not_of(' ', at);
			if (start == std::string_view::npos) {
				break;
			}
			const auto end = a_args.find(' ', start);
			words.push_back(a_args.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start));
			at = end == std::string_view::npos ? a_args.size() : end;
		}
		return words;
	}

	// "auth <token>" with the right token. The comparison takes as long whatever the candidate holds, so the time
	// a reply takes says nothing about how much of a guess was right.
	[[nodiscard]] inline bool Authorises(std::string_view a_line, std::string_view a_token)
	{
		constexpr std::string_view PREFIX = "auth ";
		if (a_token.empty() || !a_line.starts_with(PREFIX)) {
			return false;
		}
		const auto candidate = a_line.substr(PREFIX.size());
		if (candidate.size() != a_token.size()) {
			return false;
		}
		unsigned char diff = 0;
		for (std::size_t i = 0; i < a_token.size(); ++i) {
			diff |= static_cast<unsigned char>(a_token[i] ^ candidate[i]);
		}
		return diff == 0;
	}

	// A whole decimal number (a lobby id, a count), or nothing.
	[[nodiscard]] inline std::optional<std::uint64_t> Number(std::string_view a_text)
	{
		std::uint64_t value = 0;
		const auto [end, error] = std::from_chars(a_text.data(), a_text.data() + a_text.size(), value);
		if (a_text.empty() || error != std::errc{} || end != a_text.data() + a_text.size()) {
			return std::nullopt;
		}
		return value;
	}

	// A form id in hex, "0x" before it or not (1 to 8 digits), or nothing.
	[[nodiscard]] inline std::optional<std::uint32_t> Hex(std::string_view a_text)
	{
		if (a_text.starts_with("0x") || a_text.starts_with("0X")) {
			a_text.remove_prefix(2);
		}
		std::uint32_t value = 0;
		const auto [end, error] = std::from_chars(a_text.data(), a_text.data() + a_text.size(), value, 16);
		if (a_text.empty() || a_text.size() > 8 || error != std::errc{} || end != a_text.data() + a_text.size()) {
			return std::nullopt;
		}
		return value;
	}

	// ---- describe (src/DevCommands.cpp): one actor as the loaded game has it, for the rig's mirror check ------------

	// What `describe` is asked about: our player, a friend's stand-in (by their player id; 0: the only one there is), any
	// reference by its form id, or the nearest loaded actor whose name holds a text (the fast lane's `name:<text>` target,
	// docs/FASTLANE.md; lower case, its blanks kept).
	struct DescribeTarget
	{
		enum class Kind
		{
			kPlayer,
			kStandIn,
			kForm,
			kName,
		};
		Kind          kind = Kind::kPlayer;
		std::uint32_t value = 0;
		std::string   name;
		bool operator==(const DescribeTarget&) const = default;
	};

	// "player" | "standin [N]" | "<hex form id>" | "name:<text>"; nothing for anything else.
	[[nodiscard]] inline std::optional<DescribeTarget> DescribeArgs(std::string_view a_args)
	{
		const auto trim = [](std::string_view a_text) {
			while (!a_text.empty() && (a_text.front() == ' ' || a_text.front() == '\t')) {
				a_text.remove_prefix(1);
			}
			while (!a_text.empty() && (a_text.back() == ' ' || a_text.back() == '\t' || a_text.back() == '\r')) {
				a_text.remove_suffix(1);
			}
			return a_text;
		};
		if (const auto trimmed = trim(a_args); trimmed.starts_with("name:")) {
			auto name = std::string{ trim(trimmed.substr(5)) };
			if (name.empty()) {
				return std::nullopt;
			}
			std::ranges::transform(name, name.begin(), [](char a_c) { return static_cast<char>(a_c >= 'A' && a_c <= 'Z' ? a_c - 'A' + 'a' : a_c); });
			return DescribeTarget{ DescribeTarget::Kind::kName, 0, std::move(name) };
		}
		const auto words = Words(a_args);
		if (words.size() == 1 && words[0] == "player") {
			return DescribeTarget{ DescribeTarget::Kind::kPlayer, 0 };
		}
		if (!words.empty() && words.size() <= 2 && words[0] == "standin") {
			if (words.size() == 1) {
				return DescribeTarget{ DescribeTarget::Kind::kStandIn, 0 };
			}
			const auto id = Number(words[1]);
			if (!id || *id == 0 || *id > 0xFFFFFFFFull) {
				return std::nullopt;
			}
			return DescribeTarget{ DescribeTarget::Kind::kStandIn, static_cast<std::uint32_t>(*id) };
		}
		if (words.size() == 1) {
			if (const auto id = Hex(words[0]); id && *id != 0) {
				return DescribeTarget{ DescribeTarget::Kind::kForm, *id };
			}
		}
		return std::nullopt;
	}

	// A friend's stand-in as `describe standin` may name it: placed for that player now, and not on its way out.
	struct StandInNow
	{
		std::uint32_t player = 0;
		bool          deleted = false;
	};

	// Which of a_standIns `describe standin [player]` means (its index), or none and why: a_player's (0: the only one there
	// is), never a deleted one, and never one picked out of several.
	struct StandInPick
	{
		std::optional<std::size_t> index;
		std::string                why;  // an error to answer with; empty with no index: there is none
	};

	[[nodiscard]] inline StandInPick PickStandIn(const std::vector<StandInNow>& a_standIns, std::uint32_t a_player)
	{
		StandInPick              out;
		std::vector<std::uint32_t> live;
		for (std::size_t i = 0; i < a_standIns.size(); ++i) {
			const auto& one = a_standIns[i];
			if (!one.deleted && (a_player == 0 || one.player == a_player)) {
				out.index = i;
				live.push_back(one.player);
			}
		}
		if (live.size() > 1) {
			std::ranges::sort(live);
			std::string ids;
			for (const auto id : live) {
				ids += (ids.empty() ? "" : ", ") + std::to_string(id);
			}
			out.index.reset();
			out.why = "error: " + std::to_string(live.size()) + " stand-ins here, of players " + ids + ": describe standin <player id>";
		}
		return out;
	}

	// One value of a key=value field: one word (a space is '_'), "none" for nothing.
	[[nodiscard]] inline std::string Value(std::string_view a_text)
	{
		if (a_text.empty()) {
			return "none";
		}
		std::string out{ a_text };
		for (auto& c : out) {
			if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
				c = '_';
			}
		}
		return out;
	}

	// A form as the same text in every game whatever its load order: its plugin's file name and its id in that file
	// ("Skyrim.esm:012E49"; a light plugin's id is its last three digits), "FF:<id>" for one made as the game ran
	// (its id is that game's own), "none" for no form. a_light: its plugin is a light one (ids FE xxx yyy).
	[[nodiscard]] inline std::string FormToken(std::string_view a_file, std::uint32_t a_formId, bool a_light)
	{
		constexpr char DIGITS[] = "0123456789ABCDEF";
		const auto     hex = [&](std::uint32_t a_value, int a_digits) {
			std::string out(static_cast<std::size_t>(a_digits), '0');
			for (int i = a_digits - 1; i >= 0; --i, a_value >>= 4) {
				out[static_cast<std::size_t>(i)] = DIGITS[a_value & 0xF];
			}
			return out;
		};
		if (a_formId == 0) {
			return "none";
		}
		if ((a_formId >> 24) == 0xFF) {
			return "FF:" + hex(a_formId, 8);
		}
		if (a_file.empty()) {
			return "?:" + hex(a_formId, 8);  // no file known: the id as this game has it
		}
		return Value(a_file) + ":" + (a_light ? hex(a_formId & 0xFFF, 3) : hex(a_formId & 0xFFFFFF, 6));
	}

	// Form tokens as one value: sorted, each once, joined by ',' ("none" for none), so two games' lists compare as text.
	[[nodiscard]] inline std::string TokenList(std::vector<std::string> a_tokens)
	{
		std::erase(a_tokens, std::string{ "none" });
		std::ranges::sort(a_tokens);
		const auto [first, last] = std::ranges::unique(a_tokens);
		a_tokens.erase(first, last);
		std::string out;
		for (const auto& token : a_tokens) {
			out += (out.empty() ? "" : ",") + token;
		}
		return out.empty() ? "none" : out;
	}

	// Fields as the developer channel's one line: "key=value key=value" (each value one word, Value). The rig splits it
	// into one key=value line each to diff two games' (tools/rig/steps/mirror.sh).
	[[nodiscard]] inline std::string Fields(const std::vector<std::pair<std::string, std::string>>& a_fields)
	{
		std::string out;
		for (const auto& [key, value] : a_fields) {
			out += (out.empty() ? "" : " ") + key + "=" + Value(value);
		}
		return out;
	}

	// ---- who moved an actor last (describe's driver; ActorEngine::DrivenOf) ------------------------------------------
	//
	// From the game's ticks since the engine's movement step last moved it (a_stepAge) and since a placement of ours last
	// put it somewhere (a_placedAge), each none when never seen. The tick runs at a frame's end, after the frame's actor
	// updates, so what happened in the frame the tick closes is 1 tick ago (the tick counts itself at its start).
	// "placed" when we put it there in that frame, even if the step moved it too (the placement is where it stands);
	// "engine" when only the step did; "none" when neither did (it stood, or it is not updated).
	struct Driver
	{
		std::string_view driver = "none";
		bool             placedThisFrame = false;
		bool             steppedThisFrame = false;
		bool operator==(const Driver&) const = default;
	};

	inline constexpr std::uint64_t THIS_FRAME = 1;

	[[nodiscard]] inline Driver DriverOf(std::optional<std::uint64_t> a_stepAge, std::optional<std::uint64_t> a_placedAge)
	{
		Driver out;
		out.placedThisFrame = a_placedAge && *a_placedAge <= THIS_FRAME;
		out.steppedThisFrame = a_stepAge && *a_stepAge <= THIS_FRAME;
		out.driver = out.placedThisFrame ? "placed" : out.steppedThisFrame ? "engine" : "none";
		return out;
	}

	// An age in ticks as describe writes it ("none": never).
	[[nodiscard]] inline std::string Age(std::optional<std::uint64_t> a_age)
	{
		return a_age ? std::to_string(*a_age) : std::string{ "none" };
	}

	// ---- a face's fingerprint (describe; the rig's mirror check proves a stand-in shows its own friend's face) ----------
	//
	// What the engine itself lists as a character's face when it writes one out (SE 1.7.104 +3C6BD0: sex, race, the 19
	// sliders and 4 preset parts of FaceData, the hair colour, the weight, each head part that is no extra part, each
	// tint mask's colour), gathered by the caller from where the engine keeps it for a player and for an NPC, and hashed
	// here the same way for both: forms as FormToken, lists sorted (the order the engine holds them in is not the face),
	// numbers rounded (a slider to 0.01, the weight to 0.1) so a float sent and read back compares.
	struct FaceParts
	{
		std::string                race;       // FormToken
		std::string                sex;        // "m", "f"
		std::vector<std::string>   headParts;  // FormTokens, any order
		std::optional<std::uint32_t> hairRgb;  // 0xRRGGBB; none: no hair colour
		std::vector<std::pair<std::uint16_t, std::uint32_t>> tints;  // the race's tint mask index, 0xRRGGBB; any order
		std::vector<float>         morphs;     // FaceData's sliders (empty: no FaceData); unset ones any value past 1e30
		std::vector<std::int32_t>  presets;    // FaceData's preset parts
		float                      weight = 0.0f;
	};

	struct FacePrint
	{
		std::string face;        // the hash of all of it: 8 hex digits
		std::string headParts;   // the parts, sorted, comma joined ("none")
		std::string hairColor;   // RRGGBB or none
		std::string tintColors;  // index:RRGGBB, sorted, comma joined ("none")
		std::string morphs;      // the hash of the rounded sliders and preset parts: 8 hex digits, or none
		std::string weight;      // to 0.1
	};

	// FNV-1a, 32 bits: the same in every game and every build.
	[[nodiscard]] constexpr std::uint32_t Fnv1a(std::string_view a_text)
	{
		std::uint32_t hash = 2166136261u;
		for (const char c : a_text) {
			hash = (hash ^ static_cast<std::uint8_t>(c)) * 16777619u;
		}
		return hash;
	}

	// A number rounded to a_steps a unit, as text ("u": not set, or not finite).
	[[nodiscard]] inline std::string Rounded(float a_value, float a_steps)
	{
		if (!std::isfinite(a_value) || std::fabs(a_value) > 1e30f) {
			return "u";
		}
		return std::to_string(std::lround(static_cast<double>(a_value) * a_steps));
	}

	[[nodiscard]] inline FacePrint FaceFingerprint(const FaceParts& a_face)
	{
		FacePrint out;
		out.headParts = TokenList(a_face.headParts);
		out.hairColor = a_face.hairRgb ? std::format("{:06X}", *a_face.hairRgb & 0xFFFFFFu) : "none";
		auto tints = a_face.tints;
		std::ranges::sort(tints);
		tints.erase(std::unique(tints.begin(), tints.end()), tints.end());
		std::vector<std::string> tintWords;
		for (const auto& [index, rgb] : tints) {
			tintWords.push_back(std::format("{}:{:06X}", index, rgb & 0xFFFFFFu));
		}
		out.tintColors = tintWords.empty() ? "none" : "";
		for (const auto& word : tintWords) {
			out.tintColors += (out.tintColors.empty() ? "" : ",") + word;
		}
		std::string morphs;
		for (const auto v : a_face.morphs) {
			morphs += Rounded(v, 100.0f) + ",";
		}
		morphs += "/";
		for (const auto v : a_face.presets) {
			morphs += std::to_string(v) + ",";
		}
		out.morphs = a_face.morphs.empty() && a_face.presets.empty() ? "none" : std::format("{:08X}", Fnv1a(morphs));
		out.weight = Rounded(a_face.weight, 10.0f);
		out.weight = out.weight == "u" ? "u" : std::format("{:.1f}", std::lround(static_cast<double>(a_face.weight) * 10.0) / 10.0);
		const auto all = std::format("race={}|sex={}|parts={}|hair={}|tints={}|morphs={}|weight={}", a_face.race, a_face.sex, out.headParts,
			out.hairColor, out.tintColors, morphs, out.weight);
		out.face = std::format("{:08X}", Fnv1a(all));
		return out;
	}
}
