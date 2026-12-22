#include "Test.h"

#include "game/FacePicture.h"

#include <vector>

// Two faces' pictures compared (src/game/FacePicture.h): what `faces picture` judges in the game.

namespace
{
	using FacePicture::Picture;
	using FacePicture::Verdict;

	// A face of a skin colour with a mouth and a stripe of paint across the brow, if any.
	Picture Drawn(std::uint32_t a_size, bool a_paint, int a_brighter = 0)
	{
		Picture out{ .width = a_size, .height = a_size, .rgb = {} };
		for (std::uint32_t y = 0; y < a_size; ++y) {
			for (std::uint32_t x = 0; x < a_size; ++x) {
				std::array<int, 3> color{ 160, 120, 100 };
				const auto         row = y * 16 / a_size;
				const auto         column = x * 16 / a_size;
				if (row == 11 && column >= 6 && column < 10) {
					color = { 180, 70, 70 };
				}
				if (a_paint && row == 5 && column >= 4 && column < 12) {
					color = { 30, 60, 150 };
				}
				for (const int c : color) {
					out.rgb.push_back(static_cast<std::uint8_t>(c + a_brighter));
				}
			}
		}
		return out;
	}

	Picture Plain(std::uint32_t a_size, std::uint8_t a_grey)
	{
		return { .width = a_size, .height = a_size, .rgb = std::vector<std::uint8_t>(std::size_t{ a_size } * a_size * 3, a_grey) };
	}

	Verdict Judged(const Picture& a_ours, const Picture& a_theirs)
	{
		return FacePicture::Judge(*FacePicture::CellsOf(a_ours), *FacePicture::CellsOf(a_theirs));
	}
}

TEST("face picture: the same face is the same, in another size too")
{
	CHECK(Judged(Drawn(256, true), Drawn(256, true)) == Verdict::kSame);
	CHECK(Judged(Drawn(256, true), Drawn(512, true)) == Verdict::kSame);
	CHECK(Judged(Drawn(256, true), Drawn(256, true, 1)) == Verdict::kSame);  // a rounding's worth
}

TEST("face picture: paint that is missing, or on the wrong face, is another picture")
{
	CHECK(Judged(Drawn(256, true), Drawn(256, false)) == Verdict::kOther);
	CHECK(Judged(Drawn(256, false), Drawn(256, true)) == Verdict::kOther);
	const auto off = FacePicture::Compare(*FacePicture::CellsOf(Drawn(256, true)), *FacePicture::CellsOf(Drawn(256, false)));
	CHECK(off.cellsOff == 8u);  // the stripe's eight cells
}

TEST("face picture: one colour laid over a face is another picture, and a whole face a tone off is too")
{
	CHECK(Judged(Drawn(256, false), Plain(4, 128)) == Verdict::kOther);
	CHECK(Judged(Drawn(256, true), Drawn(256, true, 5)) == Verdict::kOther);
}

TEST("face picture: two blank pictures prove nothing")
{
	CHECK(Judged(Plain(4, 128), Plain(4, 128)) == Verdict::kNothingShown);
	CHECK(Judged(Plain(256, 0), Drawn(256, true)) == Verdict::kNothingShown);
}

TEST("face picture: a picture that was not read is none")
{
	CHECK(!FacePicture::CellsOf({}).has_value());
	CHECK(!FacePicture::CellsOf({ .width = 4, .height = 4, .rgb = std::vector<std::uint8_t>(10) }).has_value());
	CHECK(FacePicture::Bmp({}).empty());
}

TEST("face picture: a saved picture is a BMP, its bottom row first, blue before red")
{
	const Picture two{ .width = 1, .height = 2, .rgb = { 1, 2, 3, 4, 5, 6 } };
	const auto    file = FacePicture::Bmp(two);
	CHECK(file.size() == 54u + 8u);
	CHECK(file[0] == 'B' && file[1] == 'M');
	CHECK(file[2] == 62 && file[10] == 54 && file[18] == 1 && file[22] == 2 && file[26] == 1 && file[28] == 24 && file[34] == 8);
	CHECK(file[54] == 6 && file[55] == 5 && file[56] == 4 && file[57] == 0);
	CHECK(file[58] == 3 && file[59] == 2 && file[60] == 1 && file[61] == 0);
}

namespace
{
	// A face with one patch of paint of its own colour on it: a friend's among several.
	FacePicture::Cells With(std::array<std::uint8_t, 3> a_paint)
	{
		auto picture = Drawn(64, false);
		for (std::size_t y = 16; y < 32; ++y) {
			for (std::size_t x = 16; x < 48; ++x) {
				std::ranges::copy(a_paint, picture.rgb.begin() + static_cast<std::ptrdiff_t>((y * 64 + x) * 3));
			}
		}
		return *FacePicture::CellsOf(picture);
	}
}

TEST("face pictures kept: each face is named by the picture it shows, one that shows another's as that one's")
{
	FacePicture::Kept kept;
	CHECK(kept.Whose(With({ 150, 30, 30 })) == "other");  // nothing kept: nobody's
	CHECK(kept.Keep("red", With({ 150, 30, 30 })));
	CHECK(kept.Keep("blue", With({ 30, 60, 150 })));
	CHECK(kept.Size() == 2u);
	CHECK(kept.Whose(With({ 30, 60, 150 })) == "blue");
	CHECK(kept.Whose(With({ 150, 30, 30 })) == "red");
	CHECK(kept.Whose(With({ 30, 130, 40 })) == "other");
	CHECK(kept.Whose(*FacePicture::CellsOf(Plain(4, 128))) == "other");
}

TEST("face pictures kept: one that would tell nobody apart is not kept")
{
	FacePicture::Kept kept;
	CHECK(kept.Keep("red", With({ 150, 30, 30 })));
	CHECK(!kept.Keep("blue", With({ 150, 30, 30 })));                     // the same picture under another name
	CHECK(!kept.Keep("grey", *FacePicture::CellsOf(Plain(256, 128))));  // one colour
	CHECK(!kept.Keep("", With({ 30, 60, 150 })));
	CHECK(kept.Size() == 1u);
	CHECK(kept.Keep("red", With({ 30, 60, 150 })));  // kept anew under its own name
	CHECK(kept.Size() == 1u);
	CHECK(kept.Whose(With({ 30, 60, 150 })) == "red");
}
