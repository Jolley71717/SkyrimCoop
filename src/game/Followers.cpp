#include "game/Followers.h"

#include "FormIds.h"
#include "MainThread.h"
#include "Text.h"
#include "game/Conversations.h"
#include "game/FollowerRules.h"
#include "game/LocalPlayer.h"
#include "game/NpcSync.h"
#include "game/RemotePlayers.h"

#include <array>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <utility>

namespace Followers
{
	namespace
	{
		using Clock = FollowerRules::Clock;
		using namespace std::chrono_literals;

		// The game's follower quest (Skyrim.esm). Follower mods keep to it: its faction and its counts are what the game's own
		// dialogue asks.
		constexpr RE::FormID FOLLOWER_QUEST = 0x000750BA;    // DialogueFollower
		constexpr RE::FormID CURRENT_FOLLOWER = 0x0005C84E;  // CurrentFollowerFaction: who its aliases hold
		constexpr RE::FormID HIRE_COUNTS[] = { 0x000BCC98, 0x0005C84A };  // PlayerFollowerCount, PlayerAnimalCount

		// Said again now and then: the server drops one past its budget.
		constexpr auto SAY_AGAIN = 30s;
		// The follower quest's alias starts its own clock as one that waits unloads (Papyrus, a few frames later).
		constexpr auto WAIT_CLOCK_STARTS = 5s;

		struct Held
		{
			bool                             loaded = false;
			std::optional<Clock::time_point> stopClockAt;
		};

		bool                                   active = false;
		std::uint32_t                          ourId = 0;
		std::map<std::uint32_t, std::uint32_t> owners;
		FollowerRules::Roster                  roster;
		std::optional<std::set<std::uint32_t>> said;
		Clock::time_point                      saidAt{};
		Clock::time_point                      nextLook{};
		std::map<std::uint32_t, Held>          held;     // ours, told to wait for a friend's
		std::map<std::uint32_t, std::uint32_t> noticed;  // ... and whose our player was told they are
		std::set<std::uint32_t>                watched;  // friends' followers to shut, or their bodies
		std::map<std::uint32_t, std::uint32_t> shut;     // those shut now, and the flags that did it
		std::array<FollowerRules::HireGate, std::size(HIRE_COUNTS)> gates;

		RE::Actor* ActorById(std::uint32_t a_id)
		{
			const auto actor = RE::TESForm::LookupByID<RE::Actor>(a_id);
			return actor && !actor->IsDeleted() ? actor : nullptr;
		}

		std::uint32_t OwnerOf(std::uint32_t a_id)
		{
			const auto it = owners.find(a_id);
			return it == owners.end() ? 0 : it->second;
		}

		bool Waits(RE::Actor* a_actor)
		{
			const auto values = a_actor->AsActorValueOwner();
			return values && values->GetActorValue(RE::ActorValue::kWaitingForPlayer) != 0.0f;
		}

		// As the follower quest's own scripts do it: the value its package asks (0005C84B: it follows at 0, waits at 1), then
		// the package looked at again.
		void TellToWait(RE::Actor* a_actor, bool a_wait)
		{
			if (const auto values = a_actor->AsActorValueOwner()) {
				values->SetActorValue(RE::ActorValue::kWaitingForPlayer, a_wait ? 1.0f : 0.0f);
				a_actor->EvaluatePackage(false, false);
			}
		}

		// The quest dismisses one that waited three game days away from the player: its alias's script starts that clock as
		// they unload (OnUnload, then OnUpdateGameTime). Ours waits for a friend, not on our player's word, so the clock is
		// stopped by the script's own call, and no hire lapses by it.
		void StopWaitClock(RE::Actor* a_actor)
		{
			using namespace RE::BSScript;
			const auto vm = Internal::VirtualMachine::GetSingleton();
			const auto policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			const auto extra = a_actor->extraList.GetByType<RE::ExtraAliasInstanceArray>();
			if (!policy || !extra) {
				return;
			}
			std::vector<const RE::BGSBaseAlias*> aliases;
			{
				RE::BSReadLockGuard l{ extra->lock };
				for (const auto data : extra->aliases) {
					if (data && data->alias && data->quest && data->quest->GetFormID() == FOLLOWER_QUEST) {
						aliases.push_back(data->alias);
					}
				}
			}
			for (const auto alias : aliases) {
				const auto handle = policy->GetHandleForObject(alias->GetVMTypeID(), alias);
				if (handle == policy->EmptyHandle()) {
					continue;
				}
				for (const auto script : { "FollowerAliasScript", "TrainedAnimalScript" }) {
					RE::BSTSmartPointer<IStackCallbackFunctor> none;
					vm->DispatchMethodCall2(handle, script, "UnregisterForUpdateGameTime", RE::MakeFunctionArguments(), none);
				}
			}
		}

		std::string NameOfPlayer(std::uint32_t a_player)
		{
			auto name = RemotePlayers::NameOf(a_player);
			return name.empty() ? Text::Get("talk.another") : name;
		}

		std::string NameOfActor(RE::Actor* a_actor)
		{
			const auto name = a_actor->GetDisplayFullName();
			return name ? name : "";
		}

		void Notice(const std::string& a_text)
		{
			RE::SendHUDMessage::ShowHUDMessage(a_text.c_str(), nullptr, false);
		}

		// Every follower of our player's, wherever they are: the game keeps each actor that has an AI, near or far, in one of
		// four lists. One known before is asked by itself, whatever list it left.
		void LookForOurs(Clock::time_point a_now)
		{
			std::set<std::uint32_t> living;
			std::set<std::uint32_t> dead;
			const auto look = [&](RE::Actor* a_actor) {
				if (!a_actor || a_actor->IsPlayerRef() || a_actor->IsDeleted() || FormIds::IsRuntime(a_actor->GetFormID())) {
					return;
				}
				if (a_actor->IsDead()) {
					dead.insert(a_actor->GetFormID());
				} else if (a_actor->IsPlayerTeammate() && living.size() < Protocol::MAX_FOLLOWERS) {
					living.insert(a_actor->GetFormID());
				}
			};
			for (const auto id : roster.Living()) {
				look(ActorById(id));
			}
			if (const auto lists = RE::ProcessLists::GetSingleton()) {
				for (const auto handles : { &lists->highActorHandles, &lists->middleHighActorHandles, &lists->middleLowActorHandles, &lists->lowActorHandles }) {
					for (const auto& handle : *handles) {
						look(handle.get().get());
					}
				}
			}
			roster.Look(living, dead, a_now);
		}

		// Ours that a friend has wait, and follow again once the friend let go.
		void TendOurs(Clock::time_point a_now)
		{
			const auto faction = RE::TESForm::LookupByID<RE::TESFaction>(CURRENT_FOLLOWER);
			auto       ids = roster.Living();
			for (const auto& [id, one] : held) {
				ids.insert(id);
			}
			for (const auto id : ids) {
				const auto actor = ActorById(id);
				if (!actor) {
					held.erase(id);
					continue;
				}
				const FollowerRules::Facts facts{
					.teammate = roster.Living().contains(id),
					.waits = faction && actor->IsInFaction(faction),
					.owner = OwnerOf(id),
					.us = ourId,
					.held = held.contains(id),
					.waiting = Waits(actor),
				};
				switch (FollowerRules::Judge(facts)) {
				case FollowerRules::Do::kWait:
					TellToWait(actor, true);
					held.try_emplace(id, Held{ .loaded = actor->Is3DLoaded() });
					logs::info("Followers: our {:08X} waits: player {} has them", id, facts.owner);
					if (std::exchange(noticed[id], facts.owner) != facts.owner) {
						Notice(Text::Format("follow.taken", { { "name", NameOfActor(actor) }, { "player", NameOfPlayer(facts.owner) } }));
					}
					break;
				case FollowerRules::Do::kGoOn:
					TellToWait(actor, false);
					held.erase(id);
					noticed.erase(id);
					logs::info("Followers: our {:08X} follows again: no friend has them", id);
					Notice(Text::Format("follow.back", { { "name", NameOfActor(actor) } }));
					break;
				case FollowerRules::Do::kForget:
					held.erase(id);
					noticed.erase(id);
					break;
				case FollowerRules::Do::kNothing:
					break;
				}
				if (const auto it = held.find(id); it != held.end()) {
					const bool loaded = actor->Is3DLoaded();
					if (it->second.loaded && !loaded) {
						it->second.stopClockAt = a_now + WAIT_CLOCK_STARTS;
					}
					it->second.loaded = loaded;
					if (it->second.stopClockAt && a_now >= *it->second.stopClockAt) {
						it->second.stopClockAt.reset();
						StopWaitClock(actor);
					}
				}
			}
		}

		void SetHireCount(std::size_t a_index, bool a_withFriends)
		{
			const auto global = RE::TESForm::LookupByID<RE::TESGlobal>(HIRE_COUNTS[a_index]);
			if (!global) {
				return;
			}
			if (const auto value = gates[a_index].Look(a_withFriends, global->value)) {
				global->value = *value;
				logs::info("Followers: the game's count {:08X} of our followers is {:.0f} {}", HIRE_COUNTS[a_index], *value,
					a_withFriends ? "while our player talks with a friend's" : "again");
			}
		}

		void Open(std::uint32_t a_id, std::uint32_t a_flags)
		{
			if (const auto actor = ActorById(a_id)) {
				actor->extraList.SetExtraFlags(static_cast<RE::ExtraFlags::Flag>(a_flags), false);
			}
		}

		// Blocked to activation as a copy is (TESObjectREFR::ActivateRef +2F11B0, ID 19796; SE ID 19369, refuses a reference
		// with these flags), and only where a script of the game's has not blocked it itself.
		void Shut()
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const bool sneaking = player && player->IsSneaking();
			constexpr auto FLAGS = std::to_underlying(RE::ExtraFlags::Flag::kBlockActivate) | std::to_underlying(RE::ExtraFlags::Flag::kBlockPlayerActivate);
			for (auto it = shut.begin(); it != shut.end();) {
				const auto actor = ActorById(it->first);
				if (actor && FollowerRules::Shut(watched.contains(it->first) && !actor->IsPlayerTeammate(), actor->IsDead(), sneaking)) {
					++it;
					continue;
				}
				Open(it->first, it->second);
				it = shut.erase(it);
			}
			for (const auto id : watched) {
				const auto actor = shut.contains(id) ? nullptr : ActorById(id);
				if (!actor || !actor->Is3DLoaded() || !FollowerRules::Shut(!actor->IsPlayerTeammate(), actor->IsDead(), sneaking)) {
					continue;
				}
				const auto extra = actor->extraList.GetByType<RE::ExtraFlags>();
				const auto now = extra ? extra->flags.underlying() : 0u;
				const auto ours = static_cast<std::uint32_t>(FLAGS & ~now);
				if (ours != 0) {
					actor->extraList.SetExtraFlags(static_cast<RE::ExtraFlags::Flag>(ours), true);
				}
				shut.emplace(id, ours);
			}
		}

		void OpenAll()
		{
			for (const auto& [id, flags] : shut) {
				Open(id, flags);
			}
			shut.clear();
		}
	}

	void Started(std::uint32_t a_ourId)
	{
		// A session come back to: whose each is comes anew (nothing when nobody has any).
		ourId = a_ourId;
		owners.clear();
		said.reset();
		nextLook = {};
		active = true;
	}

	void Heard(const Protocol::FollowerOwners& a_msg)
	{
		if (!active) {
			return;
		}
		owners.clear();
		for (const auto& one : a_msg.owners) {
			owners[one.id] = one.player;
		}
		nextLook = {};
	}

	void Frame(const SendFn& a_send)
	{
		if (!active || !LocalPlayer::InWorld()) {
			return;
		}
		MainThread::Assert("Followers: followers told to wait, shut or counted");
		const auto now = Clock::now();
		if (now >= nextLook) {
			nextLook = now + FollowerRules::LOOK_EVERY;
			LookForOurs(now);
			auto ours = roster.Said();
			if (!said || *said != ours || now - saidAt >= SAY_AGAIN) {
				Protocol::Followers msg;
				msg.ids.assign(ours.begin(), ours.end());
				a_send(Protocol::Encode(msg), true);
				said = std::move(ours);
				saidAt = now;
			}
			TendOurs(now);
			watched.clear();
			for (const auto& [id, owner] : owners) {
				if (owner != ourId) {
					watched.insert(id);
				}
			}
			for (const auto id : NpcSync::DeadFollowers()) {
				watched.insert(id);
			}
		}
		Shut();
		const auto with = Conversations::TalkTarget();
		const bool friends = with != 0 && IsFriends(with) && !roster.Living().contains(with);
		for (std::size_t i = 0; i < gates.size(); ++i) {
			SetHireCount(i, friends);
		}
	}

	void BeforeSave()
	{
		OpenAll();
		for (std::size_t i = 0; i < gates.size(); ++i) {
			SetHireCount(i, false);
		}
		for (const auto& [id, one] : held) {
			if (const auto actor = ActorById(id); actor && Waits(actor)) {
				TellToWait(actor, false);  // told again at the next look
			}
		}
		nextLook = {};
	}

	void Clear()
	{
		if (active) {
			BeforeSave();
		}
		ForgetWorld();
		active = false;
		ourId = 0;
		owners.clear();
	}

	void ForgetWorld()
	{
		roster.Clear();
		said.reset();
		held.clear();
		noticed.clear();
		watched.clear();
		shut.clear();
		for (auto& gate : gates) {
			gate.Forget();
		}
		nextLook = {};
	}

	bool IsFollower(std::uint32_t a_id)
	{
		return active && OwnerOf(a_id) != 0;
	}

	bool IsFriends(std::uint32_t a_id)
	{
		const auto owner = active ? OwnerOf(a_id) : 0;
		return owner != 0 && owner != ourId;
	}

	bool ShowsFriends(std::uint32_t a_id)
	{
		return IsFriends(a_id) && (!roster.Living().contains(a_id) || held.contains(a_id));
	}

	std::string Command(std::string_view)
	{
		const auto list = [](const auto& a_items, const auto& a_text) {
			std::string out;
			for (const auto& item : a_items) {
				out += (out.empty() ? "" : ",") + a_text(item);
			}
			return out.empty() ? std::string{ "none" } : out;
		};
		const auto id = [](std::uint32_t a_id) { return std::format("{:08X}", a_id); };
		const auto first = [](const auto& a_one) { return std::format("{:08X}", a_one.first); };
		const auto count = RE::TESForm::LookupByID<RE::TESGlobal>(HIRE_COUNTS[0]);
		return std::format("us={} ours={} waiting={} owners={} shut={} hired={:.0f}", ourId, list(roster.Living(), id), list(held, [](const auto& a_one) {
				const auto actor = ActorById(a_one.first);
				const auto values = actor ? actor->AsActorValueOwner() : nullptr;
				return std::format("{:08X}:{:.0f}", a_one.first, values ? values->GetActorValue(RE::ActorValue::kWaitingForPlayer) : -1.0f);
			}),
			list(owners, [](const auto& a_one) { return std::format("{:08X}:{}", a_one.first, a_one.second); }), list(shut, first), count ? count->value : -1.0f);
	}
}
