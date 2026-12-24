#pragma once

#include "BodyShapes.h"
#include "Protocol.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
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

	// Whether two texts are the same to RaceMenu, which tells no capital from a small letter.
	[[nodiscard]] inline bool SameText(std::string_view a_one, std::string_view a_other)
	{
		const auto low = [](const char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
		return std::ranges::equal(a_one, a_other, {}, low, low);
	}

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

	// ---- overlays -------------------------------------------------------------------

	// What a shape is drawn with in place of what its file says. Only what was set of it is there; what was not is left as the
	// friend's game has it.
	struct Drawn
	{
		enum Has : std::uint8_t
		{
			kGlow = 1 << 0,
			kGlowStrength = 1 << 1,
			kGloss = 1 << 2,
			kSpecular = 1 << 3,
			kTint = 1 << 4,
			kAlpha = 1 << 5,
			kSoft = 1 << 6,
			kRim = 1 << 7,
		};
		// One of its textures: 0 the picture itself, then the others a skin has (its normals, its glow...).
		struct Texture
		{
			std::uint8_t index = 0;
			std::string  path;  // Protocol::TexturePathOk
			bool operator==(const Texture&) const = default;
		};

		std::uint8_t         has = 0;
		std::uint32_t        glow = 0;  // a colour, as the game packs it
		float                glowStrength = 0.0f;
		float                gloss = 0.0f;
		float                specular = 0.0f;
		std::uint32_t        tint = 0;
		float                alpha = 0.0f;  // 0 to 1
		float                soft = 0.0f;   // the shader's two effects of light: soft light, and light around the edge
		float                rim = 0.0f;
		std::vector<Texture> textures;  // by index

		bool operator==(const Drawn&) const = default;
	};

	inline constexpr std::size_t DRAWN_TEXTURES = 9;  // a skin's texture set
	inline constexpr float       MAX_DRAWN_VALUE = 100000.0f;  // a shader's number: any a person sets, nothing endless
	inline constexpr std::size_t MAX_DRAWN_SIZE = 1 + 8 * 4 + 1 + DRAWN_TEXTURES * (2 + Protocol::MAX_TEXTURE_PATH);

	[[nodiscard]] inline bool DrawnOk(const Drawn& a_drawn)
	{
		const auto number = [](float a_value) { return std::isfinite(a_value) && a_value >= 0.0f && a_value <= MAX_DRAWN_VALUE; };
		if (!number(a_drawn.glowStrength) || !number(a_drawn.gloss) || !number(a_drawn.specular) || !number(a_drawn.alpha) || a_drawn.alpha > 1.0f || !number(a_drawn.soft) ||
			!number(a_drawn.rim) || a_drawn.textures.size() > DRAWN_TEXTURES) {
			return false;
		}
		for (std::size_t i = 0; i < a_drawn.textures.size(); ++i) {
			const auto& texture = a_drawn.textures[i];
			if (texture.index >= DRAWN_TEXTURES || (i > 0 && texture.index <= a_drawn.textures[i - 1].index) || !Protocol::TexturePathOk(texture.path)) {
				return false;
			}
		}
		return true;
	}

	inline void WriteDrawn(Protocol::Writer& a_writer, const Drawn& a_drawn)
	{
		a_writer.U8(a_drawn.has);
		const auto colour = [&](std::uint8_t a_bit, std::uint32_t a_value) {
			if (a_drawn.has & a_bit) {
				a_writer.U32(a_value);
			}
		};
		const auto number = [&](std::uint8_t a_bit, float a_value) {
			if (a_drawn.has & a_bit) {
				a_writer.F32(a_value);
			}
		};
		colour(Drawn::kGlow, a_drawn.glow);
		number(Drawn::kGlowStrength, a_drawn.glowStrength);
		number(Drawn::kGloss, a_drawn.gloss);
		number(Drawn::kSpecular, a_drawn.specular);
		colour(Drawn::kTint, a_drawn.tint);
		number(Drawn::kAlpha, a_drawn.alpha);
		number(Drawn::kSoft, a_drawn.soft);
		number(Drawn::kRim, a_drawn.rim);
		a_writer.U8(static_cast<std::uint8_t>(a_drawn.textures.size()));
		for (const auto& texture : a_drawn.textures) {
			a_writer.U8(texture.index);
			a_writer.Str(texture.path, Protocol::MAX_TEXTURE_PATH);
		}
	}

	[[nodiscard]] inline bool ReadDrawn(Protocol::Reader& a_reader, Drawn& a_drawn)
	{
		a_drawn.has = a_reader.U8();
		const auto colour = [&](std::uint8_t a_bit) { return a_drawn.has & a_bit ? a_reader.U32() : 0; };
		const auto number = [&](std::uint8_t a_bit) { return a_drawn.has & a_bit ? a_reader.F32() : 0.0f; };
		a_drawn.glow = colour(Drawn::kGlow);
		a_drawn.glowStrength = number(Drawn::kGlowStrength);
		a_drawn.gloss = number(Drawn::kGloss);
		a_drawn.specular = number(Drawn::kSpecular);
		a_drawn.tint = colour(Drawn::kTint);
		a_drawn.alpha = number(Drawn::kAlpha);
		a_drawn.soft = number(Drawn::kSoft);
		a_drawn.rim = number(Drawn::kRim);
		const auto textures = a_reader.U8();
		for (std::size_t t = 0; t < textures && a_reader.Ok(); ++t) {
			const auto index = a_reader.U8();
			a_drawn.textures.push_back({ index, a_reader.Str(Protocol::MAX_TEXTURE_PATH) });
		}
		return a_reader.Ok() && DrawnOk(a_drawn);
	}

	// One picture laid over the skin (a tattoo, paint, a scar): where, and what it is drawn with.
	struct Overlay : Drawn
	{
		std::uint8_t place = 0;      // 0 body, 1 hands, 2 feet, 3 face
		std::uint8_t slot = 0;       // which of the place's
		bool         magic = false;  // of the place's own row for magic's looks

		bool operator==(const Overlay&) const = default;
	};

	inline constexpr std::uint8_t OVERLAY_PLACES = 4;
	inline constexpr std::size_t  MAX_OVERLAYS = std::size_t{ OVERLAY_PLACES } * 2 * 256;  // every slot a place can have

	// The picture itself is always among its textures.
	[[nodiscard]] inline bool OverlayOk(const Overlay& a_overlay)
	{
		return a_overlay.place < OVERLAY_PLACES && DrawnOk(a_overlay) && !a_overlay.textures.empty() && a_overlay.textures.front().index == 0;
	}

	// The name of the shape a slot is drawn on, by RaceMenu's own pattern for its place: "Body [Ovl%d]", or "Body [Ovl{}]" from
	// 0.5 on. The number goes in here: another plugin's text is never a format of ours. Empty for a pattern that has not
	// exactly one of the two, and for a slot that no place can have.
	[[nodiscard]] inline std::string OverlayShape(std::string_view a_pattern, std::uint32_t a_slot)
	{
		const auto at = a_pattern.find_first_of("%{}");
		if (at == std::string_view::npos || a_slot > (std::numeric_limits<std::uint8_t>::max)()) {
			return {};
		}
		const auto mark = a_pattern.substr(at, 2);
		const auto rest = a_pattern.substr(at + mark.size());
		if ((mark != "%d" && mark != "{}") || rest.find_first_of("%{}") != std::string_view::npos) {
			return {};
		}
		return std::string{ a_pattern.substr(0, at) } + std::to_string(a_slot) + std::string{ rest };
	}

	// Where an overlay is, as one number: no two of a character's are in one place.
	[[nodiscard]] constexpr std::uint32_t PlaceOf(const Overlay& a_overlay)
	{
		return (static_cast<std::uint32_t>(a_overlay.place) << 9) | (a_overlay.magic ? 1u << 8 : 0u) | a_overlay.slot;
	}

	// a_overlays each OverlayOk, by PlaceOf.
	[[nodiscard]] inline Bytes EncodeOverlays(const std::vector<Overlay>& a_overlays)
	{
		Protocol::Writer w;
		w.U16(static_cast<std::uint16_t>(a_overlays.size()));
		for (const auto& overlay : a_overlays) {
			w.U8(static_cast<std::uint8_t>(overlay.place | (overlay.magic ? 0x80 : 0)));
			w.U8(overlay.slot);
			WriteDrawn(w, overlay);
		}
		return w.Data();
	}

	[[nodiscard]] inline std::optional<std::vector<Overlay>> DecodeOverlays(std::span<const std::uint8_t> a_bytes)
	{
		Protocol::Reader r{ a_bytes };
		const auto       count = r.U16();
		if (!r.Ok() || count > MAX_OVERLAYS) {
			return std::nullopt;
		}
		std::vector<Overlay> overlays;
		for (std::size_t i = 0; i < count; ++i) {
			Overlay    overlay;
			const auto place = r.U8();
			overlay.place = place & 0x7F;
			overlay.magic = (place & 0x80) != 0;
			overlay.slot = r.U8();
			if (!ReadDrawn(r, overlay) || !OverlayOk(overlay) || (!overlays.empty() && PlaceOf(overlay) <= PlaceOf(overlays.back()))) {
				return std::nullopt;
			}
			overlays.push_back(std::move(overlay));
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return overlays;
	}

	// ---- skin -----------------------------------------------------------------------

	// What the skin of the pieces that cover some slots of the body is drawn with (another skin's textures, a shine).
	struct Skin : Drawn
	{
		std::uint32_t slots = 0;  // the body's 32, a bit each

		bool operator==(const Skin&) const = default;
	};

	inline constexpr std::size_t MAX_SKINS = 256;  // each slot, and the sets of slots that worn pieces have

	[[nodiscard]] inline bool SkinOk(const Skin& a_skin)
	{
		return a_skin.slots != 0 && DrawnOk(a_skin) && (a_skin.has != 0 || !a_skin.textures.empty());
	}

	// a_skins each SkinOk, by their slots, at most MAX_SKINS.
	[[nodiscard]] inline Bytes EncodeSkins(const std::vector<Skin>& a_skins)
	{
		Protocol::Writer w;
		w.U16(static_cast<std::uint16_t>(a_skins.size()));
		for (const auto& skin : a_skins) {
			w.U32(skin.slots);
			WriteDrawn(w, skin);
		}
		return w.Data();
	}

	[[nodiscard]] inline std::optional<std::vector<Skin>> DecodeSkins(std::span<const std::uint8_t> a_bytes)
	{
		Protocol::Reader r{ a_bytes };
		const auto       count = r.U16();
		if (!r.Ok() || count > MAX_SKINS) {
			return std::nullopt;
		}
		std::vector<Skin> skins;
		for (std::size_t i = 0; i < count; ++i) {
			Skin skin;
			skin.slots = r.U32();
			if (!ReadDrawn(r, skin) || !SkinOk(skin) || (!skins.empty() && skin.slots <= skins.back().slots)) {
				return std::nullopt;
			}
			skins.push_back(std::move(skin));
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return skins;
	}

	// ---- the head's shape -----------------------------------------------------------

	struct Point
	{
		float x = 0.0f, y = 0.0f, z = 0.0f;
		bool operator==(const Point&) const = default;
	};

	// One part of a head (the face, the mouth, the hair...), by the text its game names it with: how far each of its points is
	// from the part's own mesh. The mesh itself never goes, only a fingerprint of it: with another mesh there the offsets
	// would be another head's, so they go on none but the same.
	struct HeadPart
	{
		std::string               name;
		std::uint64_t             mesh = 0;      // FingerprintOf
		std::uint16_t             points = 0;    // the mesh's: a part has no more than 65,535 in the game itself
		float                     step = 0.0f;   // one unit of an offset; 0: every point is where the mesh has it
		std::vector<std::int16_t> offsets;       // x, y, z of each point, none with step 0
		bool operator==(const HeadPart&) const = default;
	};

	inline constexpr std::size_t MAX_HEAD_PARTS = 64;       // a character has about seven, a face editor's extras with them a few more
	inline constexpr std::size_t MAX_HEAD_POINTS = 4 * 0xFFFF + 0x8000;  // of all parts together: four of the largest a part can be, and a head's small ones
	inline constexpr float       MAX_HEAD_OFFSET = 64.0f;   // in the game's units; a head is about twenty high
	inline constexpr float       HEAD_STEPS = 32767.0f;

	[[nodiscard]] inline std::uint64_t FingerprintOf(std::span<const Point> a_mesh)
	{
		std::uint64_t hash = 14695981039346656037ull;
		for (const auto byte : std::as_bytes(a_mesh)) {
			hash = (hash ^ static_cast<std::uint8_t>(byte)) * 1099511628211ull;
		}
		return hash;
	}

	[[nodiscard]] inline bool HeadPartOk(const HeadPart& a_part)
	{
		return !a_part.name.empty() && a_part.name.size() <= 255 && std::ranges::all_of(a_part.name, [](const char c) { return c >= 0x20 && c <= 0x7E; }) &&
		       a_part.points > 0 && std::isfinite(a_part.step) && a_part.step >= 0.0f && a_part.step * HEAD_STEPS <= MAX_HEAD_OFFSET * 1.001f &&
		       a_part.offsets.size() == (a_part.step > 0.0f ? std::size_t{ a_part.points } * 3 : 0) &&
		       std::ranges::none_of(a_part.offsets, [](const std::int16_t v) { return v == std::numeric_limits<std::int16_t>::min(); });
	}

	// A part as it is sent, from its mesh and its points as they are. None: it can't go (a name no text can be, points and mesh
	// not as many, a point nowhere or too far off).
	[[nodiscard]] inline std::optional<HeadPart> HeadPartOf(std::string a_name, std::span<const Point> a_mesh, std::span<const Point> a_points)
	{
		if (a_mesh.empty() || a_mesh.size() > 0xFFFF || a_mesh.size() != a_points.size()) {
			return std::nullopt;
		}
		std::vector<float> off;
		off.reserve(a_mesh.size() * 3);
		float most = 0.0f;
		for (std::size_t i = 0; i < a_mesh.size(); ++i) {
			for (const float d : { a_points[i].x - a_mesh[i].x, a_points[i].y - a_mesh[i].y, a_points[i].z - a_mesh[i].z }) {
				if (!std::isfinite(d) || std::fabs(d) > MAX_HEAD_OFFSET) {
					return std::nullopt;
				}
				off.push_back(d);
				most = (std::max)(most, std::fabs(d));
			}
		}
		HeadPart part{ .name = std::move(a_name), .mesh = FingerprintOf(a_mesh), .points = static_cast<std::uint16_t>(a_mesh.size()) };
		if (most > 0.0001f) {  // less is what a sum of floats loses
			part.step = most / HEAD_STEPS;
			part.offsets.reserve(off.size());
			for (const float d : off) {
				part.offsets.push_back(static_cast<std::int16_t>(std::clamp(std::lround(d / part.step), -32767l, 32767l)));
			}
		}
		return HeadPartOk(part) ? std::optional{ std::move(part) } : std::nullopt;
	}

	// Where the points of a_part are on a_mesh. None for another mesh.
	[[nodiscard]] inline std::optional<std::vector<Point>> PointsOf(const HeadPart& a_part, std::span<const Point> a_mesh)
	{
		if (!HeadPartOk(a_part) || a_mesh.size() != a_part.points || FingerprintOf(a_mesh) != a_part.mesh) {
			return std::nullopt;
		}
		std::vector<Point> points{ a_mesh.begin(), a_mesh.end() };
		for (std::size_t i = 0; i * 3 < a_part.offsets.size(); ++i) {
			points[i].x += a_part.offsets[i * 3] * a_part.step;
			points[i].y += a_part.offsets[i * 3 + 1] * a_part.step;
			points[i].z += a_part.offsets[i * 3 + 2] * a_part.step;
		}
		return points;
	}

	// How far apart two shapes of one mesh are at most, along any one axis.
	[[nodiscard]] inline float Farthest(std::span<const Point> a_one, std::span<const Point> a_other)
	{
		float most = a_one.size() == a_other.size() ? 0.0f : std::numeric_limits<float>::infinity();
		for (std::size_t i = 0; i < (std::min)(a_one.size(), a_other.size()); ++i) {
			most = (std::max)({ most, std::fabs(a_one[i].x - a_other[i].x), std::fabs(a_one[i].y - a_other[i].y), std::fabs(a_one[i].z - a_other[i].z) });
		}
		return most;
	}

	// a_parts as they are sent: by name, each once, no more than a head's most: the largest go first out of it. How many went.
	[[nodiscard]] inline std::size_t FitHead(std::vector<HeadPart>& a_parts)
	{
		const auto before = a_parts.size();
		std::ranges::stable_sort(a_parts, {}, &HeadPart::name);
		const auto twice = std::ranges::unique(a_parts, {}, &HeadPart::name);
		a_parts.erase(twice.begin(), twice.end());
		const auto points = [&] {
			std::size_t all = 0;
			for (const auto& part : a_parts) {
				all += part.points;
			}
			return all;
		};
		while (a_parts.size() > MAX_HEAD_PARTS || points() > MAX_HEAD_POINTS) {
			a_parts.erase(std::ranges::max_element(a_parts, {}, &HeadPart::points));
		}
		return before - a_parts.size();
	}

	// a_parts each HeadPartOk, as FitHead leaves them.
	[[nodiscard]] inline Bytes EncodeHead(const std::vector<HeadPart>& a_parts)
	{
		Protocol::Writer w;
		w.U8(static_cast<std::uint8_t>(a_parts.size()));
		for (const auto& part : a_parts) {
			w.Str(part.name, 255);
			w.U64(part.mesh);
			w.U16(part.points);
			w.F32(part.step);
			for (const auto offset : part.offsets) {
				w.U16(static_cast<std::uint16_t>(offset));
			}
		}
		return w.Data();
	}

	[[nodiscard]] inline std::optional<std::vector<HeadPart>> DecodeHead(std::span<const std::uint8_t> a_bytes)
	{
		Protocol::Reader r{ a_bytes };
		const auto       count = r.U8();
		if (!r.Ok() || count > MAX_HEAD_PARTS) {
			return std::nullopt;
		}
		std::vector<HeadPart> parts;
		std::size_t           points = 0;
		for (std::size_t i = 0; i < count; ++i) {
			HeadPart part;
			part.name = r.Str(255);
			part.mesh = r.U64();
			part.points = r.U16();
			part.step = r.F32();
			points += part.points;
			if (!r.Ok() || points > MAX_HEAD_POINTS) {
				return std::nullopt;
			}
			if (part.step != 0.0f) {
				const auto bytes = r.Bytes(std::size_t{ part.points } * 3 * sizeof(std::int16_t));
				if (!r.Ok()) {
					return std::nullopt;
				}
				part.offsets.resize(std::size_t{ part.points } * 3);
				std::memcpy(part.offsets.data(), bytes.data(), bytes.size());
			}
			if (!HeadPartOk(part) || (!parts.empty() && part.name <= parts.back().name)) {
				return std::nullopt;
			}
			parts.push_back(std::move(part));
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return parts;
	}

	// ---- bones ------------------------------------------------------------------------

	// One change of a bone (its place, its turn, its size), as one who made it named it: a bone may have several, and RaceMenu
	// puts them together. By text, the bone's and the maker's.
	struct Bone
	{
		enum Has : std::uint8_t
		{
			kPlace = 1 << 0,
			kTurn = 1 << 1,
			kSize = 1 << 2,
			kSizeMode = 1 << 3,
			kAll = (1 << 4) - 1,
		};
		std::string          node;
		std::string          maker;
		std::uint8_t         has = 0;
		std::array<float, 3> place{};  // the game's units
		std::array<float, 3> turn{};   // degrees
		float                size = 1.0f;
		std::uint8_t         sizeMode = 0;  // how its size goes with the others': times, the mean, added, the largest

		bool operator==(const Bone&) const = default;
	};

	inline constexpr std::size_t MAX_BONES = 4096;         // a skeleton has a few hundred
	inline constexpr float       MAX_BONE_PLACE = 1000.0f;  // a character is about 128 high
	inline constexpr float       MAX_BONE_TURN = 3600.0f;
	inline constexpr float       MAX_BONE_SIZE = 100.0f;
	inline constexpr std::uint8_t BONE_SIZE_MODES = 4;

	// What a piece of armour's own file does to the bones (a heel's height), RaceMenu keeps under this maker. It does it to
	// everyone who wears the piece, a stand-in too: never sent, or it would count twice.
	inline constexpr std::string_view ARMOUR_MAKER = "internal";

	[[nodiscard]] inline bool PlainName(std::string_view a_name)
	{
		return !a_name.empty() && a_name.size() <= 255 && std::ranges::all_of(a_name, [](const char c) { return c >= 0x20 && c <= 0x7E; });
	}

	[[nodiscard]] inline bool BoneOk(const Bone& a_bone)
	{
		const auto within = [](const std::array<float, 3>& a_values, float a_most) {
			return std::ranges::all_of(a_values, [&](const float v) { return std::isfinite(v) && std::fabs(v) <= a_most; });
		};
		return PlainName(a_bone.node) && PlainName(a_bone.maker) && !SameText(a_bone.maker, ARMOUR_MAKER) && a_bone.has != 0 && (a_bone.has & ~Bone::kAll) == 0 &&
		       within(a_bone.place, MAX_BONE_PLACE) && within(a_bone.turn, MAX_BONE_TURN) && std::isfinite(a_bone.size) && a_bone.size >= 0.0f && a_bone.size <= MAX_BONE_SIZE &&
		       a_bone.sizeMode < BONE_SIZE_MODES;
	}

	// What of a_bones goes: not an armour's own, each bone and maker once, in their order. a_left: how many that should go can't.
	[[nodiscard]] inline std::vector<Bone> Sendable(std::vector<Bone> a_bones, std::size_t& a_left)
	{
		a_left = 0;
		std::erase_if(a_bones, [&](const Bone& a_bone) {
			if (SameText(a_bone.maker, ARMOUR_MAKER) || a_bone.has == 0) {
				return true;
			}
			const bool ok = BoneOk(a_bone);
			a_left += ok ? 0 : 1;
			return !ok;
		});
		const auto by = [](const Bone& a_bone) { return std::tie(a_bone.node, a_bone.maker); };
		std::ranges::stable_sort(a_bones, {}, by);
		const auto twice = std::ranges::unique(a_bones, {}, by);
		a_bones.erase(twice.begin(), twice.end());
		if (a_bones.size() > MAX_BONES) {
			a_left += a_bones.size() - MAX_BONES;
			a_bones.resize(MAX_BONES);
		}
		return a_bones;
	}

	// a_bones as Sendable leaves them.
	[[nodiscard]] inline Bytes EncodeBones(const std::vector<Bone>& a_bones)
	{
		Protocol::Writer w;
		w.U16(static_cast<std::uint16_t>(a_bones.size()));
		for (const auto& bone : a_bones) {
			w.Str(bone.node, 255);
			w.Str(bone.maker, 255);
			w.U8(bone.has);
			for (const float v : bone.place) {
				if (bone.has & Bone::kPlace) {
					w.F32(v);
				}
			}
			for (const float v : bone.turn) {
				if (bone.has & Bone::kTurn) {
					w.F32(v);
				}
			}
			if (bone.has & Bone::kSize) {
				w.F32(bone.size);
			}
			if (bone.has & Bone::kSizeMode) {
				w.U8(bone.sizeMode);
			}
		}
		return w.Data();
	}

	[[nodiscard]] inline std::optional<std::vector<Bone>> DecodeBones(std::span<const std::uint8_t> a_bytes)
	{
		Protocol::Reader r{ a_bytes };
		const auto       count = r.U16();
		if (!r.Ok() || count > MAX_BONES) {
			return std::nullopt;
		}
		std::vector<Bone> bones;
		for (std::size_t i = 0; i < count; ++i) {
			Bone bone;
			bone.node = r.Str(255);
			bone.maker = r.Str(255);
			bone.has = r.U8();
			for (float& v : bone.place) {
				v = bone.has & Bone::kPlace ? r.F32() : 0.0f;
			}
			for (float& v : bone.turn) {
				v = bone.has & Bone::kTurn ? r.F32() : 0.0f;
			}
			bone.size = bone.has & Bone::kSize ? r.F32() : 1.0f;
			bone.sizeMode = bone.has & Bone::kSizeMode ? r.U8() : std::uint8_t{ 0 };
			if (!r.Ok() || !BoneOk(bone) || (!bones.empty() && std::tie(bone.node, bone.maker) <= std::tie(bones.back().node, bones.back().maker))) {
				return std::nullopt;
			}
			bones.push_back(std::move(bone));
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return bones;
	}

	// ---- dyes -----------------------------------------------------------------------

	// The dyes of one piece of armour: what each layer of its textures was given. Only what was set is there.
	struct Dye
	{
		struct Layer
		{
			std::uint8_t  texture = 0;  // which of the piece's textures
			std::uint8_t  layer = 0;
			std::uint32_t colour = 0;  // as the game packs it; 0: not set
			std::uint32_t type = 0;    // 0: not set
			std::string   blend;       // how it is laid on what is below, by its name
			std::string   path;        // its own texture, Protocol::TexturePathOk

			bool operator==(const Layer&) const = default;
		};
		std::uint64_t      piece = 0;  // PieceOf
		std::vector<Layer> layers;     // by texture and layer

		bool operator==(const Dye&) const = default;
	};

	inline constexpr std::size_t  MAX_DYES = 64;  // pieces worn at once: the body has 32 slots
	inline constexpr std::uint8_t DYE_TEXTURES = 9;
	inline constexpr std::uint8_t DYE_LAYERS = 16;  // more than RaceMenu's own dye menu offers
	inline constexpr std::size_t  MAX_BLEND_NAME = 32;

	// Which piece of armour, the same number in every game that has its mod: its plugin's name in any case, and its id in it.
	[[nodiscard]] constexpr std::uint64_t PieceOf(std::string_view a_plugin, std::uint32_t a_localId)
	{
		std::uint64_t hash = 0xCBF29CE484222325;
		const auto    byte = [&](std::uint8_t a_byte) { hash = (hash ^ a_byte) * 0x100000001B3; };
		for (const char c : a_plugin) {
			byte(static_cast<std::uint8_t>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c));
		}
		for (int i = 0; i < 4; ++i) {
			byte(static_cast<std::uint8_t>(a_localId >> (8 * i)));
		}
		return hash;
	}

	[[nodiscard]] inline bool LayerOk(const Dye::Layer& a_layer)
	{
		return a_layer.texture < DYE_TEXTURES && a_layer.layer < DYE_LAYERS && (a_layer.blend.empty() || (a_layer.blend.size() <= MAX_BLEND_NAME && PlainName(a_layer.blend))) &&
		       (a_layer.path.empty() || Protocol::TexturePathOk(a_layer.path)) && (a_layer.colour != 0 || a_layer.type != 0 || !a_layer.blend.empty() || !a_layer.path.empty());
	}

	[[nodiscard]] constexpr std::uint32_t PlaceOf(const Dye::Layer& a_layer)
	{
		return (static_cast<std::uint32_t>(a_layer.texture) << 8) | a_layer.layer;
	}

	// a_dyes by their pieces, each once, their layers LayerOk and by PlaceOf.
	[[nodiscard]] inline Bytes EncodeDyes(const std::vector<Dye>& a_dyes)
	{
		Protocol::Writer w;
		w.U8(static_cast<std::uint8_t>(a_dyes.size()));
		for (const auto& dye : a_dyes) {
			w.U64(dye.piece);
			w.U8(static_cast<std::uint8_t>(dye.layers.size()));
			for (const auto& layer : dye.layers) {
				w.U8(static_cast<std::uint8_t>(layer.texture << 4 | layer.layer));
				w.U32(layer.colour);
				w.U32(layer.type);
				w.Str(layer.blend, MAX_BLEND_NAME);
				w.Str(layer.path, Protocol::MAX_TEXTURE_PATH);
			}
		}
		return w.Data();
	}

	[[nodiscard]] inline std::optional<std::vector<Dye>> DecodeDyes(std::span<const std::uint8_t> a_bytes)
	{
		Protocol::Reader r{ a_bytes };
		const auto       count = r.U8();
		if (!r.Ok() || count > MAX_DYES) {
			return std::nullopt;
		}
		std::vector<Dye> dyes;
		for (std::size_t i = 0; i < count; ++i) {
			Dye dye;
			dye.piece = r.U64();
			const auto layers = r.U8();
			for (std::size_t l = 0; l < layers; ++l) {
				Dye::Layer layer;
				const auto place = r.U8();
				layer.texture = place >> 4;
				layer.layer = place & 0xF;
				layer.colour = r.U32();
				layer.type = r.U32();
				layer.blend = r.Str(MAX_BLEND_NAME);
				layer.path = r.Str(Protocol::MAX_TEXTURE_PATH);
				if (!r.Ok() || !LayerOk(layer) || (!dye.layers.empty() && PlaceOf(layer) <= PlaceOf(dye.layers.back()))) {
					return std::nullopt;
				}
				dye.layers.push_back(std::move(layer));
			}
			if (!r.Ok() || dye.layers.empty() || (!dyes.empty() && dye.piece <= dyes.back().piece)) {
				return std::nullopt;
			}
			dyes.push_back(std::move(dye));
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return dyes;
	}

	// ---- any kind -------------------------------------------------------------------

	// Whether a kind goes from one game to another and is kept by none (the rest: to everyone, the newest kept).
	[[nodiscard]] constexpr bool PassedOn(Kind a_kind) { return a_kind == Kind::kShapeWanted || a_kind == Kind::kShapePlaces; }

	// The most bytes a kind's run may hold (0: no such kind).
	[[nodiscard]] constexpr std::size_t MaxSize(Kind a_kind)
	{
		switch (a_kind) {
		case Kind::kSliders:
			return 2 + MAX_SLIDERS * (1 + MAX_SLIDER_NAME + 4);
		case Kind::kOverlays:
			return 2 + MAX_OVERLAYS * (2 + MAX_DRAWN_SIZE);
		case Kind::kHead:
			return 1 + MAX_HEAD_PARTS * (1 + 255 + 8 + 2 + 4) + MAX_HEAD_POINTS * 6;
		case Kind::kBones:
			return 2 + MAX_BONES * (2 * 256 + 1 + 7 * 4 + 1);
		case Kind::kSkin:
			return 2 + MAX_SKINS * (4 + MAX_DRAWN_SIZE);
		case Kind::kDyes:
			return 1 + MAX_DYES * (8 + 1 + std::size_t{ DYE_TEXTURES } * DYE_LAYERS * (1 + 4 + 4 + 1 + MAX_BLEND_NAME + 1 + Protocol::MAX_TEXTURE_PATH));
		case Kind::kShapes:
			return 2 + BodyShapes::MAX_PRINTS * (3 * 8 + 2);
		case Kind::kShapeWanted:
			return BodyShapes::WANTED_SIZE;
		case Kind::kShapePlaces:
			return BodyShapes::MAX_PLACES_SIZE;
		}
		return 0;
	}
	static_assert((std::max)({ MaxSize(Kind::kSliders), MaxSize(Kind::kOverlays), MaxSize(Kind::kHead), MaxSize(Kind::kBones), MaxSize(Kind::kSkin), MaxSize(Kind::kDyes) }) <= Protocol::MAX_MOD_LOOK_PART * std::size_t{ 0xFFFF });

	// Whether a run of bytes from another player reads whole as its kind.
	[[nodiscard]] inline bool Valid(Kind a_kind, std::span<const std::uint8_t> a_bytes)
	{
		switch (a_kind) {
		case Kind::kSliders:
			return DecodeSliders(a_bytes).has_value();
		case Kind::kOverlays:
			return DecodeOverlays(a_bytes).has_value();
		case Kind::kHead:
			return DecodeHead(a_bytes).has_value();
		case Kind::kBones:
			return DecodeBones(a_bytes).has_value();
		case Kind::kSkin:
			return DecodeSkins(a_bytes).has_value();
		case Kind::kDyes:
			return DecodeDyes(a_bytes).has_value();
		case Kind::kShapes:
			return BodyShapes::DecodePrints(a_bytes).has_value();
		case Kind::kShapeWanted:
			return BodyShapes::DecodeWanted(a_bytes).has_value();
		case Kind::kShapePlaces:
			return BodyShapes::DecodePlaces(a_bytes).has_value();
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
	// another's bigger things. A newer run of the same player and kind takes the place of one not finished;
	// those passed on (PassedOn) go one after the other instead, each whole.
	class Outbox
	{
	public:
		void Put(std::uint32_t a_player, Kind a_kind, Shared a_bytes)
		{
			if (a_bytes) {
				const bool passed = PassedOn(a_kind);
				waiting += passed ? a_bytes->size() : 0;
				runs[{ a_kind, passed ? ++last : 0, a_player }] = { std::move(a_bytes), 0 };
			}
		}

		// The player left: nothing more of theirs goes.
		void Forget(std::uint32_t a_player)
		{
			std::erase_if(runs, [&](const auto& a_run) {
				const bool gone = std::get<2>(a_run.first) == a_player;
				waiting -= gone && PassedOn(std::get<0>(a_run.first)) ? a_run.second.bytes->size() : 0;
				return gone;
			});
		}

		void Clear()
		{
			runs.clear();
			waiting = 0;
		}

		[[nodiscard]] bool Empty() const { return runs.empty(); }

		// The bytes of the runs passed on that are not all sent.
		[[nodiscard]] std::size_t Waiting() const { return waiting; }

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
			part.player = std::get<2>(it->first);
			part.kind = std::get<0>(it->first);
			part.index = static_cast<std::uint16_t>(index);
			part.count = static_cast<std::uint16_t>(parts);
			part.bytes.assign(bytes->begin() + static_cast<std::ptrdiff_t>(first), bytes->begin() + static_cast<std::ptrdiff_t>(first + length));
			if (++index >= parts) {
				waiting -= PassedOn(part.kind) ? bytes->size() : 0;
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
		std::map<std::tuple<Kind, std::uint64_t, std::uint32_t>, Run> runs;
		std::uint64_t                                                 last = 0;
		std::size_t                                                   waiting = 0;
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
