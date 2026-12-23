#pragma once

// The shape a friend made for a mesh both games have. BodySlide writes the pieces of a mod (a body, an outfit) anew with the
// player's own proportions: the same triangles, the same places on the textures, the vertices elsewhere. Each game says only
// which meshes its player wears and a fingerprint of their shape. A game that wears the same mesh on the stand-in in another
// shape asks for it, showing that it has the mesh by a second fingerprint of it, which can't be made from the first; only that
// game is sent the vertices' places. Never triangles, texture coordinates, weights or textures.

#include "Protocol.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <numeric>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace BodyShapes
{
	using Bytes = std::vector<std::uint8_t>;
	using Point = std::array<float, 3>;

	class Digest
	{
	public:
		explicit constexpr Digest(std::uint64_t a_seed) :
			hash(0xCBF29CE484222325 ^ (a_seed * 0x9E3779B97F4A7C15))
		{}
		constexpr void Add(std::uint32_t a_value)
		{
			hash = (hash ^ a_value) * 0x100000001B3;
			hash ^= hash >> 29;
		}
		void Add(std::string_view a_text)
		{
			for (const char c : a_text) {
				Add(static_cast<std::uint8_t>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c));
			}
			Add(static_cast<std::uint32_t>(a_text.size()));
		}
		[[nodiscard]] constexpr std::uint64_t Value() const { return hash; }

	private:
		std::uint64_t hash;
	};

	// Its shape: the vertices' places, to a 64th of a unit (a character is about 128 high).
	[[nodiscard]] inline std::uint64_t ShapeOf(std::span<const Point> a_points)
	{
		Digest digest{ 1 };
		for (const auto& point : a_points) {
			for (const float v : point) {
				digest.Add(static_cast<std::uint32_t>(std::lround(std::clamp(v, -30000.0f, 30000.0f) * 64.0f)));
			}
		}
		return digest.Value();
	}

	inline constexpr std::size_t MAX_POINTS = 0xFFFF;  // a triangle names its vertices with 16 bits
	inline constexpr float       MAX_REACH = 1000.0f;  // of a vertex from the mesh's middle
	inline constexpr float       MAX_MOVE = 64.0f;     // of a vertex from where the asking game's own mesh has it: half a character

	// ---- what a player wears ----------------------------------------------------------

	struct Print
	{
		std::uint64_t who = 0;     // the piece and the name of its part
		std::uint64_t mesh = 0;    // the triangles and the places on the textures
		std::uint64_t shape = 0;   // ShapeOf
		std::uint16_t points = 0;

		bool operator==(const Print&) const = default;
	};
	inline constexpr std::size_t MAX_PRINTS = 512;  // the drawn parts of all that is worn

	// a_prints by their who, each once.
	[[nodiscard]] inline Bytes EncodePrints(const std::vector<Print>& a_prints)
	{
		Protocol::Writer w;
		w.U16(static_cast<std::uint16_t>(a_prints.size()));
		for (const auto& print : a_prints) {
			w.U64(print.who);
			w.U64(print.mesh);
			w.U64(print.shape);
			w.U16(print.points);
		}
		return w.Data();
	}

	[[nodiscard]] inline std::optional<std::vector<Print>> DecodePrints(std::span<const std::uint8_t> a_bytes)
	{
		Protocol::Reader r{ a_bytes };
		const auto       count = r.U16();
		if (!r.Ok() || count > MAX_PRINTS) {
			return std::nullopt;
		}
		std::vector<Print> prints;
		for (std::size_t i = 0; i < count; ++i) {
			Print print;
			print.who = r.U64();
			print.mesh = r.U64();
			print.shape = r.U64();
			print.points = r.U16();
			if (!r.Ok() || print.points == 0 || (!prints.empty() && print.who <= prints.back().who)) {
				return std::nullopt;
			}
			prints.push_back(print);
		}
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return prints;
	}

	// ---- one asked for ----------------------------------------------------------------

	struct Wanted
	{
		std::uint64_t who = 0;
		std::uint64_t shape = 0;
		std::uint64_t proof = 0;  // the asking game's own mesh, by the second fingerprint

		bool operator==(const Wanted&) const = default;
	};
	inline constexpr std::size_t WANTED_SIZE = 3 * 8;

	[[nodiscard]] inline Bytes EncodeWanted(const Wanted& a_wanted)
	{
		Protocol::Writer w;
		w.U64(a_wanted.who);
		w.U64(a_wanted.shape);
		w.U64(a_wanted.proof);
		return w.Data();
	}

	[[nodiscard]] inline std::optional<Wanted> DecodeWanted(std::span<const std::uint8_t> a_bytes)
	{
		Protocol::Reader r{ a_bytes };
		Wanted           wanted;
		wanted.who = r.U64();
		wanted.shape = r.U64();
		wanted.proof = r.U64();
		if (!r.AtEnd()) {
			return std::nullopt;
		}
		return wanted;
	}

	// ---- the vertices' places ---------------------------------------------------------

	struct Places
	{
		std::uint64_t      mesh = 0;
		std::uint64_t      shape = 0;
		std::vector<Point> points;

		bool operator==(const Places&) const = default;
	};
	inline constexpr std::size_t MAX_PLACES_SIZE = 8 + 8 + 2 + 4 + MAX_POINTS * 6;

	[[nodiscard]] inline bool PointsOk(std::span<const Point> a_points)
	{
		return !a_points.empty() && a_points.size() <= MAX_POINTS &&
		       std::ranges::all_of(a_points, [](const Point& p) { return std::ranges::all_of(p, [](float v) { return std::isfinite(v) && std::fabs(v) <= MAX_REACH; }); });
	}

	// a_places PointsOk. Each place in 16 bits a side: for a body, to a 250th of a unit.
	[[nodiscard]] inline Bytes EncodePlaces(const Places& a_places)
	{
		float most = 0.0f;
		for (const auto& point : a_places.points) {
			for (const float v : point) {
				most = (std::max)(most, std::fabs(v));
			}
		}
		const float      step = (std::max)(most / 32767.0f, 1e-6f);
		Protocol::Writer w;
		w.U64(a_places.mesh);
		w.U64(a_places.shape);
		w.U16(static_cast<std::uint16_t>(a_places.points.size()));
		w.F32(step);
		for (const auto& point : a_places.points) {
			for (const float v : point) {
				w.U16(static_cast<std::uint16_t>(static_cast<std::int16_t>(std::clamp(std::lround(v / step), -32767l, 32767l))));
			}
		}
		return w.Data();
	}

	[[nodiscard]] inline std::optional<Places> DecodePlaces(std::span<const std::uint8_t> a_bytes)
	{
		Protocol::Reader r{ a_bytes };
		Places           places;
		places.mesh = r.U64();
		places.shape = r.U64();
		const auto  count = r.U16();
		const float step = r.F32();
		if (!r.Ok() || !std::isfinite(step) || step <= 0.0f || a_bytes.size() != 8 + 8 + 2 + 4 + std::size_t{ count } * 6) {
			return std::nullopt;
		}
		places.points.resize(count);
		for (auto& point : places.points) {
			for (float& v : point) {
				v = static_cast<float>(static_cast<std::int16_t>(r.U16())) * step;
			}
		}
		if (!r.AtEnd() || !PointsOk(places.points)) {
			return std::nullopt;
		}
		return places;
	}

	// Whether a_theirs can be a shape of the mesh whose places here are a_ours.
	[[nodiscard]] inline bool Fits(std::span<const Point> a_ours, std::span<const Point> a_theirs)
	{
		if (a_ours.size() != a_theirs.size() || !PointsOk(a_theirs)) {
			return false;
		}
		for (std::size_t i = 0; i < a_ours.size(); ++i) {
			for (std::size_t axis = 0; axis < 3; ++axis) {
				if (!(std::fabs(a_ours[i][axis] - a_theirs[i][axis]) <= MAX_MOVE)) {
					return false;
				}
			}
		}
		return true;
	}

	// ---- a mesh's vertices as the game keeps them -------------------------------------

	// One vertex after the other, a_stride bytes each: its place (three floats) first; at a_normal its normal, a byte an axis,
	// and one more; at a_tangent the same (0: not there). The two bytes more and the float after the place are the third
	// direction a normal map needs.
	struct Vertices
	{
		std::span<std::uint8_t> bytes;
		std::size_t             stride = 0;
		std::size_t             normal = 0;
		std::size_t             tangent = 0;

		[[nodiscard]] bool        Ok() const { return stride >= 16 && bytes.size() % stride == 0 && normal + 4 <= stride && tangent + 4 <= stride; }
		[[nodiscard]] std::size_t Count() const { return stride ? bytes.size() / stride : 0; }
	};

	[[nodiscard]] inline std::vector<Point> PointsOf(const Vertices& a_vertices)
	{
		std::vector<Point> points(a_vertices.Count());
		for (std::size_t i = 0; i < points.size(); ++i) {
			std::memcpy(points[i].data(), a_vertices.bytes.data() + i * a_vertices.stride, sizeof(Point));
		}
		return points;
	}

	namespace detail
	{
		[[nodiscard]] inline Point Less(const Point& a, const Point& b) { return { a[0] - b[0], a[1] - b[1], a[2] - b[2] }; }
		[[nodiscard]] inline Point Cross(const Point& a, const Point& b) { return { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] }; }
		[[nodiscard]] inline float Dot(const Point& a, const Point& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

		// Which way the surface faces at each vertex: its triangles' own ways, the larger the more. a_same: the vertex that
		// stands for all at one place (a seam in the texture has two there, one surface).
		[[nodiscard]] inline std::vector<Point> Facing(std::span<const Point> a_points, std::span<const std::uint16_t> a_triangles, std::span<const std::uint32_t> a_same)
		{
			std::vector<Point> facing(a_points.size(), Point{});
			for (std::size_t i = 0; i + 2 < a_triangles.size(); i += 3) {
				const std::array<std::size_t, 3> at{ a_triangles[i], a_triangles[i + 1], a_triangles[i + 2] };
				if (std::ranges::any_of(at, [&](std::size_t v) { return v >= a_points.size(); })) {
					continue;
				}
				const auto way = Cross(Less(a_points[at[1]], a_points[at[0]]), Less(a_points[at[2]], a_points[at[0]]));
				for (const auto v : at) {
					for (std::size_t axis = 0; axis < 3; ++axis) {
						facing[a_same[v]][axis] += way[axis];
					}
				}
			}
			for (std::size_t v = 0; v < facing.size(); ++v) {
				auto&       way = facing[v];
				const float length = std::sqrt(Dot(way, way));
				way = length > 1e-12f ? Point{ way[0] / length, way[1] / length, way[2] / length } : Point{};
			}
			for (std::size_t v = 0; v < facing.size(); ++v) {
				facing[v] = facing[a_same[v]];  // the one it stands for comes before it
			}
			return facing;
		}

		// a_way turned as a_from is turned to come to a_to, the shortest way; both of length 1.
		[[nodiscard]] inline Point Turned(const Point& a_way, const Point& a_from, const Point& a_to)
		{
			const float c = Dot(a_from, a_to);
			if (c < -0.99f || Dot(a_from, a_from) < 0.5f || Dot(a_to, a_to) < 0.5f) {
				return a_way;
			}
			const auto  axis = Cross(a_from, a_to);
			const auto  side = Cross(axis, a_way);
			const float along = Dot(axis, a_way) / (1.0f + c);
			return { a_way[0] * c + side[0] + axis[0] * along, a_way[1] * c + side[1] + axis[1] * along, a_way[2] * c + side[2] + axis[2] * along };
		}

		[[nodiscard]] inline float        FromByte(std::uint8_t a_byte) { return static_cast<float>(a_byte) / 255.0f * 2.0f - 1.0f; }
		[[nodiscard]] inline std::uint8_t ToByte(float a_value)
		{
			return static_cast<std::uint8_t>(std::lround((std::clamp(a_value, -1.0f, 1.0f) * 0.5f + 0.5f) * 255.0f));
		}
	}

	// a_points in place of the vertices' own, which they Fits. What light falls on turns with the surface: each vertex's own
	// normal and the two directions beside it by as much as its triangles turned, so what the mesh's maker made hard or soft
	// stays. Everything else of the vertices (texture places, colours, bones) is not touched.
	inline void Reshape(const Vertices& a_vertices, std::span<const std::uint16_t> a_triangles, std::span<const Point> a_points)
	{
		const auto before = PointsOf(a_vertices);
		if (!a_vertices.Ok() || before.size() != a_points.size()) {
			return;
		}
		for (std::size_t i = 0; i < a_points.size(); ++i) {
			std::memcpy(a_vertices.bytes.data() + i * a_vertices.stride, a_points[i].data(), sizeof(Point));
		}
		if (a_vertices.normal == 0 || a_triangles.empty()) {
			return;
		}
		std::vector<std::uint32_t> order(before.size());
		std::iota(order.begin(), order.end(), 0u);
		std::ranges::sort(order, [&](std::uint32_t a, std::uint32_t b) { return before[a] != before[b] ? before[a] < before[b] : a < b; });
		std::vector<std::uint32_t> same(before.size());
		for (std::size_t i = 0; i < order.size(); ++i) {
			same[order[i]] = i > 0 && before[order[i]] == before[order[i - 1]] ? same[order[i - 1]] : order[i];
		}
		const auto from = detail::Facing(before, a_triangles, same);
		const auto to = detail::Facing(a_points, a_triangles, same);
		for (std::size_t i = 0; i < before.size(); ++i) {
			const auto vertex = a_vertices.bytes.data() + i * a_vertices.stride;
			const auto turn = [&](std::uint8_t* a_bytes) {
				const auto way = detail::Turned({ detail::FromByte(a_bytes[0]), detail::FromByte(a_bytes[1]), detail::FromByte(a_bytes[2]) }, from[i], to[i]);
				for (std::size_t axis = 0; axis < 3; ++axis) {
					a_bytes[axis] = detail::ToByte(way[axis]);
				}
			};
			if (a_vertices.tangent != 0) {
				Point third{ 0.0f, detail::FromByte(vertex[a_vertices.normal + 3]), detail::FromByte(vertex[a_vertices.tangent + 3]) };
				std::memcpy(third.data(), vertex + sizeof(Point), sizeof(float));
				if (std::isfinite(third[0])) {
					third = detail::Turned(third, from[i], to[i]);
					std::memcpy(vertex + sizeof(Point), third.data(), sizeof(float));
					vertex[a_vertices.normal + 3] = detail::ToByte(third[1]);
					vertex[a_vertices.tangent + 3] = detail::ToByte(third[2]);
				}
				turn(vertex + a_vertices.tangent);
			}
			turn(vertex + a_vertices.normal);
		}
	}

	// The two fingerprints of a mesh: its triangles, and each vertex's place on the textures (as the game packs it).
	enum class Which : std::uint64_t
	{
		kSaid = 2,   // told to everyone
		kProof = 3,  // told only by who asks for a shape, and compared by who has it
	};
	[[nodiscard]] inline std::uint64_t MeshOf(Which a_which, std::span<const std::uint16_t> a_triangles, std::span<const std::uint32_t> a_texturePlaces)
	{
		Digest digest{ static_cast<std::uint64_t>(a_which) };
		digest.Add(static_cast<std::uint32_t>(a_triangles.size()));
		for (const auto v : a_triangles) {
			digest.Add(v);
		}
		digest.Add(static_cast<std::uint32_t>(a_texturePlaces.size()));
		for (const auto v : a_texturePlaces) {
			digest.Add(v);
		}
		return digest.Value();
	}
}
