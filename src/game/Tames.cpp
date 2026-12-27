#include "game/Tames.h"

#include "Text.h"
#include "game/NpcSync.h"
#include "game/RemotePlayers.h"
#include "game/TameRules.h"

#include <atomic>
#include <format>
#include <map>
#include <string_view>
#include <utility>

namespace Tames
{
	namespace
	{
		using Clock = TameRules::Clock;
		using Key = Protocol::NpcKey;
		using TameRules::Do;

		constexpr std::string_view PLUGIN = "Dragonborn.esm";
		constexpr RE::FormID       EFFECT = 0x0179E0;  // of Bend Will's third word, 2 s, on a dragon
		constexpr RE::FormID       PERSON = 0x01FF1F;  // of the second and third word, on a person: an ally of the game's own player
		constexpr RE::FormID       QUEST = 0x0179E2;   // DLC2TameDragon: its alias "Dragon" is the one this game's player has tamed
		constexpr RE::FormID       WORLDS = 0x0200E8;  // the worldspaces its script works in
		constexpr float            LETTING_GO = 99.0f;  // the dragon's Variable01 once its quest means to let it go

		std::atomic<bool>       active{ false };
		std::atomic<RE::FormID> effect{ 0 };  // as the game loaded it; 0: no such file
		std::atomic<RE::FormID> person{ 0 };
		std::uint32_t           ourId = 0;

		struct Dragon
		{
			TameRules::Taming     rules;
			std::function<bool()> put;
			bool                  ran = false;   // a real one of ours at the last look
			bool                  held = false;  // NpcSync::Hold
		};
		std::map<Key, Dragon> dragons;
		std::map<Key, std::uint32_t> tamed;  // as the server said: whose

		struct Counts
		{
			std::uint64_t shouts = 0, passed = 0, asked = 0, begun = 0, taken = 0, notNow = 0, refusedByGame = 0, letGo = 0;
		};
		Counts counts;

		RE::TESQuest* Quest()
		{
			const auto data = RE::TESDataHandler::GetSingleton();
			return data ? data->LookupForm<RE::TESQuest>(QUEST, PLUGIN) : nullptr;
		}

		// Who is in the quest's alias of that name now.
		RE::NiPointer<RE::Actor> InAlias(std::string_view a_name)
		{
			const auto quest = Quest();
			if (!quest) {
				return nullptr;
			}
			RE::ObjectRefHandle handle;
			{
				RE::BSReadLockGuard guard{ quest->aliasAccessLock };
				for (const auto alias : quest->aliases) {
					if (alias && alias->GetVMTypeID() == RE::BGSRefAlias::VMTYPEID && std::string_view{ alias->aliasName.c_str() } == a_name) {
						if (const auto it = quest->refAliasMap.find(alias->aliasID); it != quest->refAliasMap.end()) {
							handle = it->second;
						}
						break;
					}
				}
			}
			const auto ref = handle.get();
			return RE::NiPointer<RE::Actor>{ ref ? ref->As<RE::Actor>() : nullptr };
		}

		bool WorksHere()
		{
			const auto data = RE::TESDataHandler::GetSingleton();
			const auto worlds = data ? data->LookupForm<RE::BGSListForm>(WORLDS, PLUGIN) : nullptr;
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto cell = player ? player->GetParentCell() : nullptr;
			const auto world = player ? player->GetWorldspace() : nullptr;
			return worlds && cell && !cell->IsInteriorCell() && world && worlds->HasForm(world);
		}

		std::uint32_t TamedBy(const Key& a_key)
		{
			const auto it = tamed.find(a_key);
			return it == tamed.end() ? 0 : it->second;
		}

		void Hold(const Key& a_key, Dragon& a_dragon, bool a_on)
		{
			if (std::exchange(a_dragon.held, a_on) != a_on) {
				NpcSync::Hold(a_key, a_on);
			}
		}

		void Say(const SendFn& a_send, const Key& a_key, Protocol::ClaimWhy a_why)
		{
			a_send(Protocol::Encode(Protocol::NpcClaims{ .claims = { { a_key, a_why } } }), true);
		}
	}

	void Started(std::uint32_t a_ourId)
	{
		Clear();
		ourId = a_ourId;
		const auto data = RE::TESDataHandler::GetSingleton();
		const auto base = data ? data->LookupForm<RE::EffectSetting>(EFFECT, PLUGIN) : nullptr;
		effect = base && Quest() ? base->GetFormID() : 0;
		const auto wins = data ? data->LookupForm<RE::EffectSetting>(PERSON, PLUGIN) : nullptr;
		person = wins ? wins->GetFormID() : 0;
		active = true;
	}

	void Clear()
	{
		ForgetWorld();
		active = false;
		tamed.clear();
		ourId = 0;
		counts = {};
	}

	void ForgetWorld()
	{
		for (auto& [key, dragon] : dragons) {
			Hold(key, dragon, false);
		}
		dragons.clear();
	}

	bool IsTaming(const RE::EffectSetting* a_base)
	{
		const auto id = effect.load(std::memory_order_relaxed);
		return a_base && id != 0 && active.load(std::memory_order_relaxed) && a_base->GetFormID() == id;
	}

	bool WinsOver(const RE::EffectSetting* a_base)
	{
		const auto id = person.load(std::memory_order_relaxed);
		return a_base && id != 0 && active.load(std::memory_order_relaxed) && a_base->GetFormID() == id;
	}

	void Owners(const Protocol::NpcOwners& a_msg)
	{
		if (!active) {
			return;
		}
		if (a_msg.full) {
			tamed.clear();
		}
		for (const auto& one : a_msg.owners) {
			tamed.erase(one.key);
			if (const auto it = dragons.find(one.key); a_msg.noTame && it != dragons.end() && it->second.rules.Refused()) {
				logs::info("Dragons: {:08X} is ours in the session no more, and a friend may tame it too: our quest keeps it", one.key.id);
			}
		}
		for (const auto& one : a_msg.tamed) {
			tamed[one.key] = one.owner;
		}
	}

	void Shouted(RE::Actor* a_dragon, std::function<bool()> a_put)
	{
		++counts.shouts;
		const auto key = NpcSync::KeyOf(a_dragon);
		const auto mine = InAlias("Dragon");
		const auto released = InAlias("DragonReleased");
		const auto values = a_dragon->AsActorValueOwner();
		const TameRules::Before before{ .shared = key.has_value(),
			.named = mine && mine.get() == a_dragon,
			.lettingGo = values && values->GetActorValue(RE::ActorValue::kVariable01) == LETTING_GO,
			.other = mine && mine.get() != a_dragon && !mine->IsDead(),
			.released = released && !released->IsDead(),
			.worksHere = WorksHere() };
		if (!TameRules::Asks(before)) {
			++counts.passed;
			static_cast<void>(a_put());  // the game's own answer, whatever it is
			return;
		}
		if (key->IsSpawn() && key->spawner != ourId) {
			// Only a copy is here, and it can't be made a real one yet (docs/DESIGN.md, "Known gap"): the server would give it to us.
			++counts.notNow;
			logs::info("Dragons: {:08X} is not tamed: player {}'s game made it", key->id, key->spawner);
			RE::SendHUDMessage::ShowHUDMessage(Text::Get("notice.dragon_not_now").c_str());
			return;
		}
		auto& dragon = dragons[*key];
		if (dragon.rules.Shouted(Clock::now())) {
			dragon.put = std::move(a_put);
			dragon.ran = false;
			logs::info("Dragons: our player shouts at {:08X} to tame it (run by player {}): the session is asked", key->id, NpcSync::RunnerOf(*key));
		}
	}

	void Frame(const SendFn& a_send)
	{
		if (!active || effect == 0) {
			return;
		}
		const auto now = Clock::now();
		const auto ui = RE::UI::GetSingleton();
		const bool stopped = ui && ui->GameIsPaused();
		const auto mine = InAlias("Dragon");
		// By its reference when it is not loaded here: it is the same dragon still.
		const auto mineKey = mine ? std::optional{ NpcSync::KeyOf(mine.get()).value_or(NpcSync::OwnKeyOf(mine.get())) } : std::nullopt;
		const auto player = RE::PlayerCharacter::GetSingleton();
		RE::NiPointer<RE::Actor> mount;
		if (player) {
			static_cast<void>(player->GetMount(mount));
		}
		// Those with no shout: one our save brings, and a mark of ours nobody needs.
		if (mineKey && !mine->IsDead()) {
			static_cast<void>(dragons[*mineKey]);
		}
		for (const auto& [key, who] : tamed) {
			if (who == ourId) {
				static_cast<void>(dragons[key]);
			}
		}
		std::erase_if(dragons, [&](auto& a_one) {
			auto&      [key, dragon] = a_one;
			const bool named = mineKey == key;
			const auto actor = named ? mine : NpcSync::ActorOf(key);
			const bool ours = NpcSync::RunnerOf(key) == ourId;
			const bool here = actor && actor->Is3DLoaded();
			const bool real = ours && here && !NpcSync::OthersCopy(actor.get());
			const TameRules::Facts facts{ .named = named,
				.other = mine && mineKey != key && !mine->IsDead(),
				.dead = actor && actor->IsDead(),
				.here = here,
				.real = real && dragon.ran,
				.ours = ours,
				.spawn = key.IsSpawn(),
				.settled = here && NpcSync::AsRunners(key),
				.ridden = actor && mount == actor,
				.stopped = stopped,
				.tamedBy = TamedBy(key) };
			dragon.ran = real;
			const auto what = dragon.rules.Look(facts, ourId, now);
			switch (what) {
			case Do::kAsk:
				++counts.asked;
				Say(a_send, key, Protocol::ClaimWhy::kTame);
				break;
			case Do::kStill:
				Say(a_send, key, Protocol::ClaimWhy::kStillTame);
				break;
			case Do::kLetGo:
				++counts.letGo;
				logs::info("Dragons: {:08X} is tame no more", key.id);
				Say(a_send, key, Protocol::ClaimWhy::kLetGo);
				break;
			case Do::kBegin:
				++counts.begun;
				logs::info("Dragons: {:08X} is ours to tame: the shout's effect begins", key.id);
				if (const auto put = std::exchange(dragon.put, nullptr); put && !put()) {
					++counts.refusedByGame;
					dragon.rules.Failed();
					logs::info("Dragons: {:08X} is not tamed: the game refused the effect", key.id);
					RE::SendHUDMessage::ShowHUDMessage(Text::Get("notice.dragon_not_now").c_str());
				}
				break;
			case Do::kTaken:
			case Do::kNotNow:
				{
					dragon.put = nullptr;
					const auto name = what == Do::kTaken ? RemotePlayers::NameOf(facts.tamedBy) : std::string{};
					++(what == Do::kTaken ? counts.taken : counts.notNow);
					logs::info("Dragons: {:08X} is not tamed: {}", key.id, what == Do::kTaken ? std::format("player {} has it", facts.tamedBy) : "the session did not give it, or it was not here in time");
					RE::SendHUDMessage::ShowHUDMessage((name.empty() ? Text::Get("notice.dragon_not_now") : Text::Format("notice.dragon_taken", { { "name", name } })).c_str());
					break;
				}
			case Do::kNothing:
				break;
			}
			Hold(key, dragon, dragon.rules.Keeps());
			return dragon.rules.State() == TameRules::Taming::At::kNone && !facts.named && facts.tamedBy != ourId;
		});
	}

	std::string Describe()
	{
		auto out = std::format("ok active={} known={} shouts={} passed={} asked={} begun={} taken={} notNow={} refused={} letGo={}", active.load(), effect != 0, counts.shouts, counts.passed, counts.asked,
			counts.begun, counts.taken, counts.notNow, counts.refusedByGame, counts.letGo);
		const auto mine = InAlias("Dragon");
		out += std::format(" mine={:08X}", mine ? mine->GetFormID() : 0);
		for (const auto& [key, who] : tamed) {
			out += std::format("; {:08X} tamed by player {}, run by {}", key.id, who, NpcSync::RunnerOf(key));
		}
		for (const auto& [key, dragon] : dragons) {
			out += std::format("; {:08X} here: {}", key.id, TameRules::AtName(dragon.rules.State()));
		}
		return out;
	}
}
