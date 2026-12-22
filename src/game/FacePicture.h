#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The picture on a face (the face tint texture the engine draws a head with: skin tone, make-up, war paint, dirt), ours
// and a stand-in's compared. A check of names and lists says what a face was told to show; only the pixels say what it
// shows: a stand-in's lists once agreed in every word while another face's paint was on it. No game here
// (tests/FacePictureTests.cpp); FacePicture.cpp reads the textures back.
namespace FacePicture
{
	// Pixels in red, green, blue order, 3 bytes each, the top row first.
	struct Picture
	{
		std::uint32_t             width = 0;
		std::uint32_t             height = 0;
		std::vector<std::uint8_t> rgb;

		[[nodiscard]] bool Ok() const { return width > 0 && height > 0 && rgb.size() == std::size_t{ width } * height * 3; }
	};

	// Compared on a grid: small enough that a friend's texture of another size, or drawn a hair's breadth elsewhere, is the
	// same, and fine enough that a scar's worth of paint is not lost.
	inline constexpr std::uint32_t GRID = 16;
	using Cell = std::array<float, 3>;
	using Cells = std::array<Cell, std::size_t{ GRID } * GRID>;

	// The mean colour of each cell; a picture smaller than the grid lends a pixel to several.
	[[nodiscard]] inline std::optional<Cells> CellsOf(const Picture& a_picture)
	{
		if (!a_picture.Ok()) {
			return std::nullopt;
		}
		Cells      out{};
		const auto span = [](std::uint32_t a_cell, std::uint32_t a_size) {
			const auto from = a_cell * a_size / GRID;
			return std::pair{ from, (std::max)(from + 1, (a_cell + 1) * a_size / GRID) };
		};
		for (std::uint32_t row = 0; row < GRID; ++row) {
			const auto [top, bottom] = span(row, a_picture.height);
			for (std::uint32_t column = 0; column < GRID; ++column) {
				const auto [left, right] = span(column, a_picture.width);
				std::array<double, 3> sum{};
				for (auto y = top; y < bottom; ++y) {
					for (auto x = left; x < right; ++x) {
						for (std::size_t c = 0; c < 3; ++c) {
							sum[c] += a_picture.rgb[(std::size_t{ y } * a_picture.width + x) * 3 + c];
						}
					}
				}
				const auto pixels = static_cast<double>(bottom - top) * (right - left);
				for (std::size_t c = 0; c < 3; ++c) {
					out[std::size_t{ row } * GRID + column][c] = static_cast<float>(sum[c] / pixels);
				}
			}
		}
		return out;
	}

	// How much a picture's cells differ among themselves (its widest channel, 0 to 255). One colour all over: 0.
	[[nodiscard]] inline float Spread(const Cells& a_cells)
	{
		float out = 0.0f;
		for (std::size_t c = 0; c < 3; ++c) {
			const auto [low, high] = std::ranges::minmax(a_cells, {}, [&](const Cell& a_cell) { return a_cell[c]; });
			out = (std::max)(out, high[c] - low[c]);
		}
		return out;
	}

	inline constexpr float CELL_OFF = 8.0f;     // a cell this far off in a channel is another colour (of 255)
	inline constexpr float MEAN_OFF = 2.0f;     // the whole face this far off is another tone
	inline constexpr float SPREAD_LEAST = 8.0f;  // our own face must show something, or two blank pictures would agree

	struct Difference
	{
		float       mean = 0.0f;  // over every cell and channel
		float       most = 0.0f;  // the worst cell's worst channel
		std::size_t cellsOff = 0;
	};

	[[nodiscard]] inline Difference Compare(const Cells& a_ours, const Cells& a_theirs)
	{
		Difference out;
		double     sum = 0.0;
		for (std::size_t i = 0; i < a_ours.size(); ++i) {
			float worst = 0.0f;
			for (std::size_t c = 0; c < 3; ++c) {
				const float off = std::fabs(a_ours[i][c] - a_theirs[i][c]);
				sum += off;
				worst = (std::max)(worst, off);
			}
			out.most = (std::max)(out.most, worst);
			out.cellsOff += worst > CELL_OFF ? 1 : 0;
		}
		out.mean = static_cast<float>(sum / static_cast<double>(a_ours.size() * 3));
		return out;
	}

	enum class Verdict
	{
		kSame,
		kOther,
		kNothingShown,  // our own picture is one colour: it proves nothing
	};

	[[nodiscard]] inline Verdict Judge(const Cells& a_ours, const Cells& a_theirs)
	{
		if (Spread(a_ours) < SPREAD_LEAST) {
			return Verdict::kNothingShown;
		}
		const auto off = Compare(a_ours, a_theirs);
		return off.cellsOff == 0 && off.mean <= MEAN_OFF ? Verdict::kSame : Verdict::kOther;
	}

	// The pictures our own game drew on our own face, each kept under a name: what every owner's face must look like,
	// whoever wears it now. Several faces are told apart by them: one that shows another's paint is named as that one's.
	class Kept
	{
	public:
		// False: it is one colour, or looks like one kept under another name, so it would tell nobody apart. Nothing is kept.
		bool Keep(std::string_view a_name, const Cells& a_cells)
		{
			if (a_name.empty() || Spread(a_cells) < SPREAD_LEAST) {
				return false;
			}
			for (const auto& [name, cells] : pictures) {
				if (name != a_name && Judge(cells, a_cells) == Verdict::kSame) {
					return false;
				}
			}
			std::erase_if(pictures, [&](const auto& a_kept) { return a_kept.first == a_name; });
			pictures.emplace_back(a_name, a_cells);
			return true;
		}

		// Whose picture it is; "other" when it is none of those kept.
		[[nodiscard]] std::string Whose(const Cells& a_cells) const
		{
			for (const auto& [name, cells] : pictures) {
				if (Judge(cells, a_cells) == Verdict::kSame) {
					return name;
				}
			}
			return "other";
		}

		[[nodiscard]] std::size_t Size() const { return pictures.size(); }

	private:
		std::vector<std::pair<std::string, Cells>> pictures;
	};

	// A 24-bit BMP file of a picture (bottom row first, each row filled to 4 bytes): any viewer opens it.
	[[nodiscard]] inline std::vector<std::uint8_t> Bmp(const Picture& a_picture)
	{
		std::vector<std::uint8_t> out;
		if (!a_picture.Ok()) {
			return out;
		}
		const std::uint32_t row = (a_picture.width * 3 + 3) & ~3u;
		const std::uint32_t pixels = row * a_picture.height;
		constexpr std::uint32_t HEAD = 14 + 40;
		out.reserve(std::size_t{ HEAD } + pixels);
		const auto put = [&](std::uint32_t a_value, int a_bytes) {
			for (int i = 0; i < a_bytes; ++i) {
				out.push_back(static_cast<std::uint8_t>(a_value >> (8 * i)));
			}
		};
		out.push_back('B');
		out.push_back('M');
		put(HEAD + pixels, 4);
		put(0, 4);
		put(HEAD, 4);
		put(40, 4);
		put(a_picture.width, 4);
		put(a_picture.height, 4);
		put(1, 2);
		put(24, 2);
		put(0, 4);
		put(pixels, 4);
		put(0, 4);
		put(0, 4);
		put(0, 4);
		put(0, 4);
		for (std::uint32_t y = a_picture.height; y-- > 0;) {
			for (std::uint32_t x = 0; x < a_picture.width; ++x) {
				const auto at = (std::size_t{ y } * a_picture.width + x) * 3;
				out.push_back(a_picture.rgb[at + 2]);
				out.push_back(a_picture.rgb[at + 1]);
				out.push_back(a_picture.rgb[at]);
			}
			for (auto x = a_picture.width * 3; x < row; ++x) {
				out.push_back(0);
			}
		}
		return out;
	}
}
