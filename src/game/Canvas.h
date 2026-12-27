#pragma once

#include "game/ChatRules.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <initializer_list>
#include <optional>
#include <string>
#include <utility>

// Boxes and plain text drawn in a movie of the game: the mod's menu (Menu.cpp) and the chat's lines on the HUD (Chat.cpp).
// Every text goes in a field of its own that reads no HTML, as its `text`: what a player typed is never markup.
class Canvas
{
public:
	static constexpr auto FONT = "$EverywhereMediumFont";  // the game's own, from the font library every movie can use

	// A clip a_name at a_depth in a_parent. One made at a depth that has one takes its place: each drawing starts from
	// nothing.
	Canvas(RE::GFxMovieView& a_movie, RE::GFxValue& a_parent, const char* a_name, std::int32_t a_depth) :
		movie(a_movie)
	{
		ready = a_parent.IsDisplayObject() && a_parent.CreateEmptyMovieClip(&clip, a_name, a_depth) && clip.IsDisplayObject();
	}

	[[nodiscard]] bool          Ready() const { return ready; }
	[[nodiscard]] RE::GFxValue& Clip() { return clip; }

	// A point of the movie's stage in the clip's own units.
	std::pair<float, float> FromStage(float a_x, float a_y)
	{
		RE::GFxValue point;
		movie.CreateObject(&point);
		point.SetMember("x", RE::GFxValue{ static_cast<double>(a_x) });
		point.SetMember("y", RE::GFxValue{ static_cast<double>(a_y) });
		clip.Invoke("globalToLocal", nullptr, &point, 1);
		RE::GFxValue x, y;
		if (point.GetMember("x", &x) && x.IsNumber() && point.GetMember("y", &y) && y.IsNumber()) {
			return { static_cast<float>(x.GetNumber()), static_cast<float>(y.GetNumber()) };
		}
		return { a_x, a_y };
	}

	void Box(float a_left, float a_top, float a_right, float a_bottom, std::uint32_t a_color, int a_alpha)
	{
		Call("beginFill", { a_color, a_alpha });
		Call("moveTo", { a_left, a_top });
		Call("lineTo", { a_right, a_top });
		Call("lineTo", { a_right, a_bottom });
		Call("lineTo", { a_left, a_bottom });
		Call("lineTo", { a_left, a_top });
		clip.Invoke("endFill");
	}

	// Returns how wide the text came out, -1 when there is no field.
	double Write(const std::string& a_text, float a_left, float a_top, float a_width, float a_height, int a_size, std::uint32_t a_color, const char* a_align = "left",
		bool a_lines = false)
	{
		auto field = Field(a_text, a_left, a_top, a_width, a_height, a_size, a_color, a_align, a_lines);
		return Number(field, "textWidth");
	}

	// How high a text of several lines comes out, whatever it has room for; 0 for none.
	float Needs(const std::string& a_text, float a_width, int a_size)
	{
		if (a_text.empty()) {
			return 0;
		}
		auto       field = Field(a_text, 0, 0, a_width, 1, a_size, 0, "left", true);
		const auto high = static_cast<float>(Number(field, "textHeight"));
		if (field.IsObject()) {
			field.Invoke("removeTextField");
		}
		return (std::max)(high, 0.0f);
	}

	// What a_who says: their name, and beside it the text in a column of its own, so no row of the text starts where names
	// do. It stands on a_bottom and takes the rows it needs, up to a_limit. Returns its top, or nothing (and draws nothing)
	// when it needs more; a_newest is cut there instead (ChatRules::Height).
	std::optional<float> Entry(const std::string& a_who, std::uint32_t a_whoColor, const std::string& a_text, float a_left, float a_bottom, float a_width, float a_limit,
		int a_size, std::uint32_t a_color, bool a_newest)
	{
		constexpr float MARGIN = 5;  // a field's own, above and below its text
		const auto      row = static_cast<float>(a_size) * 1.4f;
		auto            who = Field(a_who, a_left, 0, a_width * 0.4f, row + MARGIN, a_size, a_whoColor, "left", false);
		const auto      wide = static_cast<float>(Number(who, "textWidth"));
		const auto      indent = (std::min)(wide > 0 ? wide + 10 : a_width * 0.4f, a_width * 0.4f);
		const auto      room = a_bottom - a_limit;
		// As high as the room is: the field itself shows no more. textHeight is all of the text's, laid out again when asked for
		// (GFx's TextField, AE ID 85653, SE ID 83733), whatever the field shows.
		auto            text = Field(a_text, a_left + indent, 0, a_width - indent, (std::max)(room, 1.0f), a_size, a_color, "left", true);
		const auto      high = static_cast<float>(Number(text, "textHeight"));
		const auto      height = ChatRules::Height((std::max)(high, row) + MARGIN, room, a_newest);
		if (!height) {
			for (auto* field : { &who, &text }) {
				if (field->IsObject()) {
					field->Invoke("removeTextField");
				}
			}
			return std::nullopt;
		}
		const auto top = a_bottom - *height;
		for (auto* field : { &who, &text }) {
			if (field->IsObject()) {
				field->SetMember("_y", RE::GFxValue(static_cast<double>(top)));
			}
		}
		return top;
	}

private:
	void Call(const char* a_name, std::initializer_list<RE::GFxValue> a_args) { clip.Invoke(a_name, nullptr, a_args.begin(), static_cast<RE::UPInt>(a_args.size())); }

	static double Number(const RE::GFxValue& a_field, const char* a_name)
	{
		RE::GFxValue value;
		return a_field.IsObject() && a_field.GetMember(a_name, &value) && value.IsNumber() ? value.GetNumber() : -1;
	}

	RE::GFxValue Field(const std::string& a_text, float a_left, float a_top, float a_width, float a_height, int a_size, std::uint32_t a_color, const char* a_align, bool a_lines)
	{
		const auto name = std::format("text{}", ++fields);
		Call("createTextField", { name.c_str(), fields, a_left, a_top, a_width, a_height });
		RE::GFxValue field;
		if (!clip.GetMember(name.c_str(), &field) || !field.IsObject()) {
			return {};
		}
		RE::GFxValue format;
		movie.CreateObject(&format, "TextFormat");
		format.SetMember("font", RE::GFxValue(FONT));
		format.SetMember("size", RE::GFxValue(static_cast<double>(a_size)));
		format.SetMember("color", RE::GFxValue(static_cast<double>(a_color)));
		format.SetMember("align", RE::GFxValue(a_align));
		field.SetMember("embedFonts", RE::GFxValue(true));
		field.SetMember("selectable", RE::GFxValue(false));
		field.SetMember("html", RE::GFxValue(false));
		field.SetMember("multiline", RE::GFxValue(a_lines));
		field.SetMember("wordWrap", RE::GFxValue(a_lines));
		field.Invoke("setNewTextFormat", nullptr, &format, 1);
		field.SetMember("text", RE::GFxValue(a_text.c_str()));
		return field;
	}

	RE::GFxMovieView& movie;
	RE::GFxValue      clip;
	bool              ready = false;
	int               fields = 0;
};
