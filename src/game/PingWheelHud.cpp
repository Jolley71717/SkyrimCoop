#include "game/PingWheelHud.h"

#include "Text.h"
#include "game/Canvas.h"
#include "game/MarkerRules.h"

#include <array>
#include <mutex>
#include <string>

namespace PingWheelHud
{
	namespace
	{
		using PingWheel::Choice;

		constexpr const char* HUD_BASE_PATH = "_root.HUDMovieBaseInstance";
		constexpr const char* LAYER = "skcPingWheel";

		// In the HUD's units (a stage of 1280 by 720), from the crosshair to the near edge of a word's box.
		constexpr float WIDE = 190.0f;
		constexpr float HIGH = 30.0f;
		constexpr float ASIDE = 60.0f;
		constexpr float APART = 55.0f;
		constexpr float STRIPE = 5.0f;  // the meaning's color, at the box's left
		constexpr int   SIZE = 18;

		constexpr std::uint32_t WHITE = 0xFFFFFF;
		constexpr std::uint32_t DIM = 0x7A7A7A;
		constexpr std::uint32_t BLACK = 0x000000;

		struct View
		{
			bool                                          open = false;
			bool                                          answer = false;
			Choice                                        chosen = Choice::kGoing;
			std::array<std::string, PingWheel::CHOICES> words;
			bool                                          operator==(const View&) const = default;
		};

		// The HUD's advance may be on another thread: all it shares with the frame is here.
		std::mutex lock;
		View       view;           // lock
		bool       dirty = false;  // lock
		bool       hooked = false;

		std::string WordOf(Choice a_choice)
		{
			switch (a_choice) {
			case Choice::kEnemy:
				return Text::Get("ping.wheel.enemy");
			case Choice::kLook:
				return Text::Get("ping.wheel.look");
			case Choice::kAnswer:
				return Text::Get("ping.wheel.answer");
			default:
				return Text::Get("ping.wheel.going");
			}
		}

		std::uint32_t ColorOf(Choice a_choice)
		{
			using PingGestures::Reading;
			switch (a_choice) {
			case Choice::kEnemy:
				return MarkerRules::PingColour(Reading::kEnemy);
			case Choice::kLook:
				return MarkerRules::PingColour(Reading::kLook);
			default:
				return MarkerRules::PingColour(Reading::kGoing);
			}
		}

		void Draw(RE::GFxMovieView& a_movie, RE::GFxValue& a_base, const View& a_view)
		{
			Canvas canvas{ a_movie, a_base, LAYER, MarkerRules::kWheelDepth };  // empty: what was there is gone
			if (!canvas.Ready() || !a_view.open) {
				return;
			}
			const auto stage = a_movie.GetVisibleFrameRect();
			const auto [x, y] = canvas.FromStage((stage.left + stage.right) / 2.0f, (stage.top + stage.bottom) / 2.0f);
			for (int i = 0; i < PingWheel::CHOICES; ++i) {
				const auto  choice = static_cast<Choice>(i);
				const auto  way = PingWheel::WayOf(choice);
				const float left = x - WIDE / 2 + way.x * (ASIDE + WIDE / 2);
				const float top = y - HIGH / 2 + way.y * (APART + HIGH / 2);
				const bool  can = choice != Choice::kAnswer || a_view.answer;
				const bool  lit = choice == a_view.chosen;
				canvas.Box(left, top, left + WIDE, top + HIGH, lit ? WHITE : BLACK, lit ? 90 : 60);
				canvas.Box(left, top, left + STRIPE, top + HIGH, can ? ColorOf(choice) : DIM, 100);
				canvas.Write(a_view.words[static_cast<std::size_t>(i)], left + STRIPE, top + 3, WIDE - STRIPE, HIGH - 3, SIZE, !can ? DIM : lit ? BLACK : WHITE, "center");
			}
		}
	}

	void Install(bool a_hudHooked)
	{
		hooked = a_hudHooked;
		if (!hooked) {
			logs::warn("Pings: no wheel (the HUD menu is not hooked): holding the ping key is \"going here\" at once");
		}
	}

	bool Ready() { return hooked; }

	void Show(const PingWheel::Wheel& a_wheel)
	{
		View next;
		if (a_wheel.IsOpen()) {
			next.open = true;
			next.answer = a_wheel.CanAnswer();
			next.chosen = a_wheel.Chosen();
			for (int i = 0; i < PingWheel::CHOICES; ++i) {
				next.words[static_cast<std::size_t>(i)] = WordOf(static_cast<Choice>(i));
			}
		}
		const std::scoped_lock held{ lock };
		if (view != next) {
			view = std::move(next);
			dirty = true;
		}
	}

	void OnHud(RE::IMenu& a_hud)
	{
		const auto   movie = a_hud.uiMovie.get();
		RE::GFxValue base;
		{
			const std::scoped_lock held{ lock };
			if (!dirty && !view.open) {
				return;
			}
		}
		if (!movie || !movie->GetVariable(&base, HUD_BASE_PATH) || !base.IsDisplayObject()) {
			return;
		}
		View next;
		{
			const std::scoped_lock held{ lock };
			// A HUD loaded anew has no layer of ours: drawn again.
			RE::GFxValue layer;
			if (!dirty && base.GetMember(LAYER, &layer) && layer.IsDisplayObject()) {
				return;
			}
			dirty = false;
			next = view;
		}
		Draw(*movie, base, next);
	}
}
