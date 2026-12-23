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
#include <limits>
#include <optional>

namespace Duels
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		using What = Protocol::DuelWhat;
		using Word = Protocol::DuelWord;

		DuelRules::Ours                ours;  // main thread
		DuelRules::Aftermath           after;  // main thread
		std::vector<Protocol::DuelSay> toSay;
		bool                           toldOn = false;  // "Fight!" was said for this one
		std::uint32_t                  begun = 0, won = 0, lost = 0, ended = 0;  // ended: effects of a foe's taken off our player
		std::atomic<std::uint32_t>     foe{ 0 };  // the stand-in whose harm counts
		std::atomic<bool>              fighting{ false };
		constexpr Clock::rep           NEVER = (std::numeric_limits<Clock::rep>::min)();
		std::atomic<Clock::rep>        foeHurtUs{ NEVER };  // when this duel's foe last took health from our player

		void Show(const std::string& a_text)
		{
			RE::SendHUDMessage::ShowHUDMessage(a_text.c_str());
		}

		std::string NameOf(std::uint32_t a_player)
		{
			auto name = RemotePlayers::NameOf(a_player);
			return name.empty() ? std::format("player {}", a_player) : name;
		}

		// Every harmful effect on our player that a_standIn cast (0: nobody's), ended as the engine ends one: a poison, a fire, a
		// paralysis, a drain. Main thread.
		void EndHarmOf(std::uint32_t a_standIn)
		{
			const auto player = a_standIn != 0 ? RE::PlayerCharacter::GetSingleton() : nullptr;
			const auto target = player && LocalPlayer::InWorld() ? player->AsMagicTarget() : nullptr;
			const auto harms = [&](RE::ActiveEffect* a_effect) {
				using Flag = RE::EffectSetting::EffectSettingData::Flag;
				const auto base = a_effect ? a_effect->GetBaseObject() : nullptr;
				if (!base || !base->data.flags.any(Flag::kHostile, Flag::kDetrimental) || a_effect->flags.any(RE::ActiveEffect::Flag::kDispelled)) {
					return false;
				}
				const auto caster = a_effect->caster.get();
				return caster && caster->GetFormID() == a_standIn;
			};
			std::uint32_t did = 0;
			for (; target && did < 64; ++did) {  // the list is read afresh each time: an effect's end may end others
				RE::ActiveEffect* next = nullptr;
				if (const auto list = target->GetActiveEffectList()) {
					for (const auto effect : *list) {
						if (harms(effect)) {
							next = effect;
							break;
						}
					}
				}
				if (!next) {
					break;
				}
				next->Dispel(true);
			}
			if (did != 0) {
				ended += did;
				logs::info("Duels: {} effect(s) of stand-in {:08X} on our player ended with the duel, or with the stand-in", did, a_standIn);
			}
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
		const auto before = ours.With();
		if (!ours.Heard(a_news, a_us, Clock::now())) {
			logs::info("Duels: one with player {} began that our player did not agree to in this world: stopped", a_news.first == a_us ? a_news.second : a_news.first);
			Say(Word::kStop);
			return;
		}
		if (const auto text = NoticeOf(a_news, a_us); !text.empty()) {
			Show(text);
		}
		if (a_news.what == What::kBegan && ours.With() != 0) {
			++begun;
			foeHurtUs.store(NEVER, std::memory_order_relaxed);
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
		if (LocalPlayer::InWorld()) {
			EndHarmOf(after.Frame(standIn ? standIn->GetFormID() : 0, HostRules::FriendlyFire(), Clock::now()));
		}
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

	void ForgetWorld(bool a_gone)
	{
		// The last world's question or yes is not said any more, and what the server holds of it ends.
		const auto asks = ours.Asks();
		std::erase_if(toSay, [](const Protocol::DuelSay& a_say) { return a_say.word == Word::kAsk || a_say.word == Word::kYes; });
		if (HostRules::Duels()) {
			if (asks != 0) {
				Say(Word::kNo, asks);
			}
			Say(Word::kStop);
		}
		ours.ForgetWorld();
		if (a_gone) {
			after.Clear();  // the effects went with it; in a world a failed load leaves, the next Frame ends them
		}
		foe.store(0, std::memory_order_relaxed);
	}

	void StandInGoes(std::uint32_t a_standIn)
	{
		if (a_standIn == 0) {
			return;
		}
		auto mine = a_standIn;
		(void)foe.compare_exchange_strong(mine, 0, std::memory_order_relaxed);  // nothing of it lands from here on
		EndHarmOf(after.Gone(a_standIn, HostRules::FriendlyFire()));
	}

	void BeforeSave()
	{
		if (!HostRules::FriendlyFire()) {
			for (const auto standIn : after.Now()) {
				EndHarmOf(standIn);
			}
		}
	}

	void HurtUs(std::uint32_t a_dealer)
	{
		if (a_dealer != 0 && a_dealer == foe.load(std::memory_order_relaxed)) {
			foeHurtUs.store(Clock::now().time_since_epoch().count(), std::memory_order_relaxed);
		}
	}

	void Clear()
	{
		foe.store(0, std::memory_order_relaxed);
		EndHarmOf(after.Gone(0, HostRules::FriendlyFire()));
		after.Clear();
		ours.Clear();
		toSay.clear();
		fighting.store(false, std::memory_order_relaxed);
	}

	bool Harms(std::uint32_t a_standIn)
	{
		return DuelRules::Harms(HostRules::FriendlyFire(), foe.load(std::memory_order_relaxed), a_standIn);
	}

	bool EffectHarms(std::uint32_t a_standIn, std::int32_t a_archetype)
	{
		return DuelRules::EffectHarms(HostRules::FriendlyFire(), foe.load(std::memory_order_relaxed), a_standIn, a_archetype);
	}

	bool Any()
	{
		return HostRules::FriendlyFire() || fighting.load(std::memory_order_relaxed);
	}

	const DuelRules::Ours& Ours()
	{
		return ours;
	}

	bool Fighting()
	{
		const auto now = Clock::now();
		const auto at = foeHurtUs.load(std::memory_order_relaxed);
		return DuelRules::DownCounts(ours.Fighting(now), at == NEVER ? std::nullopt : std::optional{ now - Clock::time_point{ Clock::duration{ at } } });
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
		return std::format("allowed={} with={} on={} foe={:08X} asks={} asked={} begun={} won={} lost={} ended={}", HostRules::Duels() ? 1 : 0, ours.With(), ours.On(Clock::now()) ? 1 : 0,
			foe.load(), ours.Asks(), ours.Asked(), begun, won, lost, ended);
	}
}
