#include "game/Duels.h"

#include "Config.h"
#include "DevLine.h"
#include "Text.h"
#include "game/Downed.h"
#include "game/HostRules.h"
#include "game/LocalPlayer.h"
#include "game/RemotePlayers.h"
#include "game/TravelRules.h"

#include <atomic>
#include <format>

namespace Duels
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		using What = Protocol::DuelWhat;
		using Word = Protocol::DuelWord;

		DuelRules::Ours                ours;  // main thread
		std::vector<Protocol::DuelSay> toSay;
		bool                           toldOn = false;  // "Fight!" was said for this one
		std::uint32_t                  begun = 0, won = 0, lost = 0;
		std::atomic<std::uint32_t>     foe{ 0 };  // the stand-in whose harm counts
		std::atomic<bool>              fighting{ false };

		void Show(const std::string& a_text)
		{
			RE::SendHUDMessage::ShowHUDMessage(a_text.c_str());
		}

		std::string NameOf(std::uint32_t a_player)
		{
			auto name = RemotePlayers::NameOf(a_player);
			return name.empty() ? std::format("player {}", a_player) : name;
		}

		// What our player is told of it ("" for nothing).
		std::string NoticeOf(const Protocol::DuelNews& a_news, std::uint32_t a_us)
		{
			const bool first = a_news.first == a_us, second = a_news.second == a_us;
			if (!first && !second) {
				const auto pair = [&](std::string_view a_key) { return Text::Format(a_key, { { "player", NameOf(a_news.first) }, { "other", NameOf(a_news.second) } }); };
				return a_news.what == What::kBegan ? pair("duel.others_begin") : a_news.what == What::kWon ? pair("duel.others_won") : std::string{};
			}
			const auto with = [&](std::string_view a_key) { return Text::Format(a_key, { { "player", NameOf(first ? a_news.second : a_news.first) } }); };
			switch (a_news.what) {
			case What::kAsked:
				{
					const auto key = Config::Get().menuKey;
					return key == 0 ? with("duel.asked_no_key") : Text::Format("duel.asked", { { "player", NameOf(a_news.first) }, { "key", TravelRules::KeyName(key) } });
				}
			case What::kWaits:
				return with("duel.waits");
			case What::kRefused:
				return with("duel.refused");
			case What::kTakenBack:
				return second ? with("duel.taken_back") : std::string{};
			case What::kNoAnswer:
				return first ? with("duel.no_answer") : std::string{};
			case What::kCannot:
				return with("duel.cannot");
			case What::kBegan:
				return with("duel.begins");
			case What::kWon:
				return with(first ? "duel.won" : "duel.lost");
			case What::kOver:
				return with("duel.over");
			}
			return {};
		}
	}

	void Heard(const Protocol::DuelNews& a_news, std::uint32_t a_us)
	{
		if (const auto text = NoticeOf(a_news, a_us); !text.empty()) {
			Show(text);
		}
		const auto before = ours.With();
		ours.Heard(a_news, a_us, Clock::now());
		if (a_news.what == What::kBegan && ours.With() != 0) {
			++begun;
			toldOn = false;
		} else if (a_news.what == What::kWon && before != 0 && ours.With() == 0) {
			++(a_news.first == a_us ? won : lost);
		}
		if (ours.With() == 0) {
			foe.store(0, std::memory_order_relaxed);  // at once, not at the next tick
		}
		fighting.store(ours.With() != 0, std::memory_order_relaxed);
		logs::info("Duels: {} (players {} and {}); ours with {}", Protocol::Name(a_news.what), a_news.first, a_news.second, ours.With());
	}

	void Frame(const SendFn& a_send)
	{
		const auto player = RE::PlayerCharacter::GetSingleton();
		if (ours.With() != 0 && player && LocalPlayer::InWorld() && (Downed::OursIsDown() || player->IsDead())) {
			foe.store(0, std::memory_order_relaxed);
			if (ours.Lost()) {
				logs::info("Duels: our player is down: nothing more of the duel counts");
				if (!Downed::OursIsDown()) {
					Say(Word::kStop);  // dead with no down before it: the server hears of no down
				}
			}
		}
		const auto id = ours.Foe(Clock::now());
		const auto standIn = id != 0 ? RemotePlayers::StandInOf(id) : nullptr;
		foe.store(standIn ? standIn->GetFormID() : 0, std::memory_order_relaxed);
		if (id != 0 && !toldOn) {
			toldOn = true;
			Show(Text::Get("duel.fight"));
			logs::info("Duels: on, with player {} (stand-in {:08X})", id, standIn ? standIn->GetFormID() : 0);
		}
		for (const auto& say : toSay) {
			a_send(Protocol::Encode(say), true);
		}
		toSay.clear();
	}

	void Say(Word a_word, std::uint32_t a_player)
	{
		const Protocol::DuelSay say{ a_word, a_player };
		if (std::ranges::find(toSay, say) == toSay.end()) {
			toSay.push_back(say);
		}
	}

	void ForgetWorld()
	{
		if (ours.With() != 0 || ours.Asked() != 0) {
			(void)ours.Lost();
			Say(Word::kStop);
		}
		foe.store(0, std::memory_order_relaxed);
	}

	void Clear()
	{
		ours.Clear();
		toSay.clear();
		foe.store(0, std::memory_order_relaxed);
		fighting.store(false, std::memory_order_relaxed);
	}

	bool Harms(std::uint32_t a_standIn)
	{
		return DuelRules::Harms(HostRules::FriendlyFire(), foe.load(std::memory_order_relaxed), a_standIn);
	}

	bool Any()
	{
		return HostRules::FriendlyFire() || fighting.load(std::memory_order_relaxed);
	}

	const DuelRules::Ours& Ours()
	{
		return ours;
	}

	std::string Command(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		if (!words.empty()) {
			std::uint32_t player = 0;
			if (words[0] == "ask") {
				if (words.size() != 2 || std::from_chars(words[1].data(), words[1].data() + words[1].size(), player).ec != std::errc{}) {
					return "error: duel ask N";
				}
				Say(Word::kAsk, player);
			} else if (words[0] == "yes" || words[0] == "no") {
				Say(words[0] == "yes" ? Word::kYes : Word::kNo, ours.Asks());
			} else if (words[0] == "stop") {
				Say(Word::kStop);
			} else {
				return "error: duel [ask N | yes | no | stop]";
			}
		}
		return std::format("allowed={} with={} on={} foe={:08X} asks={} asked={} begun={} won={} lost={}", HostRules::Duels() ? 1 : 0, ours.With(), ours.On(Clock::now()) ? 1 : 0,
			foe.load(), ours.Asks(), ours.Asked(), begun, won, lost);
	}
}
