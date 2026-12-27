#include "game/Tames.h"

#include "Text.h"
#include "game/LentRules.h"
#include "game/NpcSync.h"
#include "game/RemotePlayers.h"
#include "game/TameRules.h"

#include <atomic>
#include <format>
#include <map>
#include <optional>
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

		// ---- letting go of a dragon that leaves our world, and what a load may have left (main thread) ----
		//
		// The quest makes the dragon in its alias persistent, takes it for the player's follower and has scenes of its own on it. One taken
		// out of our world with all that on would stay in it for good, marked as deleted, and the quest would take no other till a load. The
		// save has none of it, but a scene can have been under way: it would hold up the next taming.
		constexpr RE::FormID SCENES[] = { 0x017EB8, 0x026E8F, 0x01BD7E };  // two of the taming, one of letting it go
		constexpr auto       LOOK_AGAIN = 5s;  // an update of the quest's already sent can begin the last one after all
		std::optional<Clock::time_point> lookAgain;
		std::map<RE::FormID, RE::ActorHandle> freed;  // out of the quest's hold, not deleted yet

		// The functions below were read in these versions alone.
		bool Knows()
		{
			static const bool known = REL::Module::get().version() == SKSE::RUNTIME_SSE_1_7_104 || REL::Module::get().version() == SKSE::RUNTIME_SSE_1_5_97;
			return known;
		}

		template <class Fn>
		void EachScene(Fn&& a_do)
		{
			const auto data = RE::TESDataHandler::GetSingleton();
			for (const auto id : SCENES) {
				if (const auto scene = data ? data->LookupForm<RE::BGSScene>(id, PLUGIN) : nullptr) {
					a_do(scene);
				}
			}
		}

		// One is under way, or its end is.
		bool ScenePlays()
		{
			bool plays = false;
			EachScene([&](const RE::BGSScene* a_scene) { plays = plays || a_scene->isPlaying || a_scene->isShuttingDown; });
			return plays;
		}

		void EndScenes()
		{
			const auto quest = Quest();
			if (!quest || !Knows()) {
				return;
			}
			EachScene([](RE::BGSScene* a_scene) {
				if (a_scene->isPlaying) {
					using stop_t = void(RE::BGSScene*, bool);
					static REL::Relocation<stop_t> stop{ REL::RelocationID(23675, 24140) };  // +3A8060 (SE +348820)
					logs::info("Dragons: scene {:08X} of the taming plays with no dragon: stopped", a_scene->GetFormID());
					stop(a_scene, false);  // engine-direct: what the scripts' own Stop ends in, +3A8060
				}
			});
			const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			const auto policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			const auto handle = policy ? policy->GetHandleForObject(quest->GetFormType(), quest) : 0;
			if (policy && handle != policy->EmptyHandle()) {
				RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> none;
				vm->DispatchMethodCall2(handle, "DLC2TameDragonScript", "UnregisterForUpdateGameTime", RE::MakeFunctionArguments(), none);
			}
		}

		void Empty(std::string_view a_name)
		{
			const auto          quest = Quest();
			RE::BGSBaseAlias*   found = nullptr;
			if (quest) {
				RE::BSReadLockGuard guard{ quest->aliasAccessLock };
				for (const auto alias : quest->aliases) {
					if (alias && alias->GetVMTypeID() == RE::BGSRefAlias::VMTYPEID && std::string_view{ alias->aliasName.c_str() } == a_name) {
						found = alias;
						break;
					}
				}
			}
			if (found) {
				using clear_t = void(RE::TESQuest*, RE::BGSBaseAlias*);
				static REL::Relocation<clear_t> clear{ REL::RelocationID(24522, 25051) };  // +3D4BC0 (SE +374B20)
				clear(quest, found);  // engine-direct: what the scripts' own Clear ends in, +3D4BC0; it takes the lock let go of above
			}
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

	std::uint32_t Whose(const Protocol::NpcKey& a_key) { return TamedBy(a_key); }

	void Renamed(const Protocol::NpcKey& a_old, const Protocol::NpcKey& a_new)
	{
		if (auto node = dragons.extract(a_old)) {
			node.key() = a_new;
			dragons.erase(a_new);
			dragons.insert(std::move(node));
		}
		if (auto node = tamed.extract(a_old)) {
			node.key() = a_new;
			tamed.erase(a_new);
			tamed.insert(std::move(node));
		}
	}

	void Leaves(RE::Actor* a_actor)
	{
		if (!a_actor) {
			return;
		}
		const auto mine = InAlias("Dragon");
		const auto released = InAlias("DragonReleased");
		const bool named = mine && mine.get() == a_actor;
		const bool let = released && released.get() == a_actor;
		if ((!named && !let) || !Knows()) {
			return;  // no friend's is ever tamed where these aren't known (Shouted)
		}
		if (a_actor->IsPlayerTeammate()) {
			using teammate_t = void(RE::Actor*, bool, bool);
			static REL::Relocation<teammate_t> setTeammate{ REL::RelocationID(36707, 37717) };  // +6A01C0 (SE +5FA750)
			setTeammate(a_actor, false, true);  // engine-direct: the scripts' own SetPlayerTeammate, +6A01C0: the player's count goes with it
		}
		if (named) {
			Empty("Dragon");
		}
		if (let) {
			Empty("DragonReleased");
		}
		if ((named || !mine) && (let || !released)) {
			EndScenes();
			lookAgain = Clock::now() + LOOK_AGAIN;
		}
		freed[a_actor->GetFormID()] = a_actor->GetHandle();
		logs::info("Dragons: {:08X} leaves our world: our quest let go of it", a_actor->GetFormID());
	}

	bool Held(const RE::Actor* a_actor)
	{
		std::erase_if(freed, [](const auto& a_one) {
			const auto actor = a_one.second.get();
			return !actor || actor->GetFormID() != a_one.first || (actor->GetFormFlags() & RE::TESForm::RecordFlags::kPersistent) == 0;
		});
		return a_actor && freed.contains(a_actor->GetFormID());
	}

	void Tick()
	{
		if (lookAgain && Clock::now() >= *lookAgain) {
			lookAgain.reset();
			if (!InAlias("Dragon") && !InAlias("DragonReleased") && ScenePlays()) {
				EndScenes();
			}
		}
	}

	void AfterLoad()
	{
		if (Quest() && !InAlias("Dragon") && !InAlias("DragonReleased")) {
			EndScenes();
			lookAgain = Clock::now() + LOOK_AGAIN;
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
		if (LentRules::Friends(*key, ourId) && !Knows()) {
			// Only a copy is here, and how the quest lets go of one is not known in this version of the game.
			++counts.notNow;
			logs::info("Dragons: {:08X} is not tamed: player {}'s game made it, and this version of the game is not known well enough", key->id, key->spawner);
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
		// What the last one left is to be over first: its end would let go of this one.
		const bool over = mine || InAlias("DragonReleased") || !ScenePlays();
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
				.real = real && dragon.ran && over,
				.ours = ours,
				.spawn = LentRules::Ours(key, ourId),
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
