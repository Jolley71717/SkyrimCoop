#pragma once

#include "Protocol.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

// What looks mods add to a character beyond the game's own face (docs/DESIGN.md, "Players": "Looks from mods"). Each kind
// (Protocol::ModLookKind) is one run of bytes, whole each time, sent in parts (Protocol::ModLookPart, message 111) behind
// everything else a game says: small kinds first, a few parts at a time. The bytes hold no form ids, so no part of them
// is translated: what they name, they name by text. Both the server and the friends' games read them before they are kept
// or used, and take all of a run or nothing.
namespace ModLooks
{
	using Kind = Protocol::ModLookKind;
	using Bytes = std::vector<std::uint8_t>;
	using Shared = std::shared_ptr<const Bytes>;

	// ---- body sliders ---------------------------------------------------------------

	// One slider of the body, as a body mod's meshes name it, and the sum of all who set it.
	struct Slider
	{
		std::string name;
		float       value = 0.0f;
		bool operator==(const Slider&) const = default;
	};

	inline constexpr std::size_t MAX_SLIDER_NAME = 255;  // Str's longest
	inline constexpr std::size_t MAX_SLIDERS = 4096;     // a body with every known slider set has a few hundred
	inline constexpr float       MAX_SLIDER_VALUE = 100.0f;  // 1 is a slider's full way; editors go a few times past it

	[[nodiscard]] inline bool SliderOk(const Slider& a_slider)
	{
		return !a_slider.name.empty() && a_slider.name.size() <= MAX_SLIDER_NAME &&
		       std::ranges::all_of(a_slider.name, [](const char c) { return c >= 0x20 && c <= 0x7E; }) &&
		       std::isfinite(a_slider.value) && std::fabs(a_slider.value) <= MAX_SLIDER_VALUE;
	}

	// What of a_sliders goes: those that change the body and can be sent, each name once, by name. a_left: how many that
	// change it can't go.
	[[nodiscard]] inline std::vector<Slider> Sendable(std::vector<Slider> a_sliders, std::size_t& a_left)
	{
		a_left = 0;
		std::erase_if(a_sliders, [&](const Slider& a_slider) {
			if (a_slider.value == 0.0f) {
				return true;
			}
			const bool ok = SliderOk(a_slider);
			a_left += ok ? 0 : 1;
			return !ok;
		});
		std::ranges::stable_sort(a_sliders, {}, &Slider::name);
		const auto twice = std::ranges::unique(a_sliders, {}, &Slider::name);
		a_sliders.erase(twice.begin(), twice.end());
		if (a_sliders.size() > MAX_SLIDERS) {
			a_left += a_sliders.size() - MAX_SLIDERS;
			a_sliders.resize(MAX_SLIDERS);
		}
		return a_sliders;
	}

	// Whether two bodies are the same but for what a sum of floats loses.
	[[nodiscard]] inline bool SameBody(const std::vector<Slider>& a_one, const std::vector<Slider>& a_other)
	{
		return std::ranges::equal(a_one, a_other, [](const Slider& a_a, const Slider& a_b) { return a_a.name == a_b.name && std::fabs(a_a.value - a_b.value) < 0.001f; });
	}

	// a_sliders as Sendable leaves them.
	[[nodiscard]] inline Bytes EncodeSliders(const std::vector<Slider>& a_sliders)
	{
		Protocol::Writer w;
		w.U16(static_cast<std::uint16_t>(a_sliders.size()));
		for (const auto& slider : a_sliders) {
			w.Str(slider.name, MAX_SLIDER_NAME);
			w.F32(slider.value);
		}
		return w.Data();
	}

	[[nodiscard]] inline std::optional<std::vector<Slider>> DecodeSliders(std::span<const std::uint8_t> a_bytes)
	{
		Protocol::Reader r{ a_bytes };
		const auto       count = r.U16();
		if (!r.Ok() || count > MAX_SLIDERS) {
			return std::nullopt;
		}
		std::vector<Slider> sliders;
		for (std::size_t i = 0; i < count; ++i) {
			Slider slider;
			slider.name = r.Str(MAX_SLIDER_NAME);
			slider.value = r.F32();
			// In order, each name once: one way to say a body, so the same body is the same bytes.
			if (!r.Ok() || !SliderOk(slider) || slider.value == 0.0f || (!sliders.empty() && slider.name <= sliders.back().name)) {
				return std::nullopt;
			}
			sliders.push_back(std::move(slider));
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return sliders;
	}

	// ---- any kind -------------------------------------------------------------------

	// The most bytes a kind's run may hold (0: no such kind).
	[[nodiscard]] constexpr std::size_t MaxSize(Kind a_kind)
	{
		switch (a_kind) {
		case Kind::kSliders:
			return 2 + MAX_SLIDERS * (1 + MAX_SLIDER_NAME + 4);
		}
		return 0;
	}
	static_assert(MaxSize(Kind::kSliders) <= Protocol::MAX_MOD_LOOK_PART * std::size_t{ 0xFFFF });

	// Whether a run of bytes from another player reads whole as its kind.
	[[nodiscard]] inline bool Valid(Kind a_kind, std::span<const std::uint8_t> a_bytes)
	{
		switch (a_kind) {
		case Kind::kSliders:
			return DecodeSliders(a_bytes).has_value();
		}
		return false;
	}

	// How many parts a run goes in: at least one, so that an emptied kind is said too.
	[[nodiscard]] constexpr std::size_t PartsOf(std::size_t a_size)
	{
		return a_size == 0 ? 1 : (a_size + Protocol::MAX_MOD_LOOK_PART - 1) / Protocol::MAX_MOD_LOOK_PART;
	}

	// ---- parts put together ---------------------------------------------------------

	// One player's one kind, as its parts come: in order, every part but the last full. A first part starts afresh,
	// whatever was there; a part that does not follow the last ends the run, and nothing of it is used.
	class Assembler
	{
	public:
		// The whole run, with its last part.
		std::optional<Bytes> Add(const Protocol::ModLookPart& a_part)
		{
			if (a_part.index == 0) {
				Reset();
				count = a_part.count;
			}
			const auto limit = MaxSize(a_part.kind);
			const bool last = a_part.index + 1 == count;
			if (count == 0 || a_part.count != count || a_part.index != next || count > PartsOf(limit) ||
				(!last && a_part.bytes.size() != Protocol::MAX_MOD_LOOK_PART) || bytes.size() + a_part.bytes.size() > limit) {
				Reset();
				return std::nullopt;
			}
			bytes.insert(bytes.end(), a_part.bytes.begin(), a_part.bytes.end());
			++next;
			if (!last) {
				return std::nullopt;
			}
			auto whole = std::move(bytes);
			Reset();
			return whole;
		}

		void Reset()
		{
			bytes = {};
			count = next = 0;
		}

		[[nodiscard]] std::size_t Held() const { return bytes.size(); }

	private:
		Bytes         bytes;
		std::uint16_t count = 0;
		std::uint16_t next = 0;
	};

	// ---- parts still to send --------------------------------------------------------

	// What one connection is still to be sent: the lower kind first, whoever's it is, so a friend's body is not held up by
	// another's bigger things. A newer run of the same player and kind takes the place of one not finished.
	class Outbox
	{
	public:
		void Put(std::uint32_t a_player, Kind a_kind, Shared a_bytes)
		{
			if (a_bytes) {
				runs[{ a_kind, a_player }] = { std::move(a_bytes), 0 };
			}
		}

		// The player left: nothing more of theirs goes.
		void Forget(std::uint32_t a_player)
		{
			std::erase_if(runs, [&](const auto& a_run) { return a_run.first.second == a_player; });
		}

		void Clear() { runs.clear(); }

		[[nodiscard]] bool Empty() const { return runs.empty(); }

		std::optional<Protocol::ModLookPart> Next()
		{
			if (runs.empty()) {
				return std::nullopt;
			}
			const auto it = runs.begin();
			auto& [bytes, index] = it->second;
			const auto parts = PartsOf(bytes->size());
			const auto first = index * Protocol::MAX_MOD_LOOK_PART;
			const auto length = (std::min)(bytes->size() - first, Protocol::MAX_MOD_LOOK_PART);

			Protocol::ModLookPart part;
			part.player = it->first.second;
			part.kind = it->first.first;
			part.index = static_cast<std::uint16_t>(index);
			part.count = static_cast<std::uint16_t>(parts);
			part.bytes.assign(bytes->begin() + static_cast<std::ptrdiff_t>(first), bytes->begin() + static_cast<std::ptrdiff_t>(first + length));
			if (++index >= parts) {
				runs.erase(it);
			}
			return part;
		}

	private:
		struct Run
		{
			Shared      bytes;
			std::size_t index = 0;
		};
		std::map<std::pair<Kind, std::uint32_t>, Run> runs;
	};

	// ---- when ours goes -------------------------------------------------------------

	// Our own run of one kind, read now and then: it goes once two reads in a row agree and it is not what was sent
	// (dragging a slider sends its end, not its way), and never while an editor is open. One with nothing in it goes too: the
	// friend's stand-in is then to have none, whatever a mod in that game gives everyone.
	class Settle
	{
	public:
		// a_read's bytes, when they are to be sent now.
		std::optional<Bytes> Next(const Bytes& a_read, bool a_editing)
		{
			if (a_editing) {
				last.reset();
				return std::nullopt;
			}
			const bool still = last && *last == a_read;
			last = a_read;
			if (!still || sent == a_read) {
				return std::nullopt;
			}
			sent = a_read;
			return a_read;
		}

		void Reset()
		{
			last.reset();
			sent.reset();
		}

	private:
		std::optional<Bytes> last;
		std::optional<Bytes> sent;
	};
}
