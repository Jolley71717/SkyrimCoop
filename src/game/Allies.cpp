#include "game/Allies.h"

#include "game/AllyRules.h"
#include "game/NpcSync.h"
#include "game/PeaceRules.h"

#include <algorithm>
#include <atomic>
#include <format>
#include <set>

namespace Allies
{
	namespace
	{
		using Clock = AllyRules::Clock;
		using Key = Protocol::NpcKey;
		using namespace std::chrono_literals;

		constexpr auto        LOOK_EVERY = 500ms;
		constexpr std::size_t MAX_FRIENDS = 64;

		std::uint32_t                           ourId = 0;
		std::atomic<bool>                       active{ false };
		PeaceRules::IdSet<Protocol::MAX_ALLIES> ours;     // written on the main thread, read on any
		PeaceRules::IdSet<MAX_FRIENDS>          friends;
		AllyRules::Saying<Key>                  saying;
		AllyRules::Friends<Key>                 theirs;
		Clock::time_point                       nextLook{};
		std::vector<std::uint32_t>              oursNow;
		std::vector<std::uint32_t>              friendsNow;
		std::uint64_t                           said = 0;
		std::uint64_t                           heard = 0;

		bool Follows(RE::Actor* a_actor, RE::PlayerCharacter* a_player)
		{
			if (a_actor->IsDead()) {
				return false;
			}
			if (a_actor->IsPlayerTeammate()) {
				return true;
			}
			if (const auto commander = a_actor->GetCommandingActor(); commander && (commander.get() == a_player || commander->IsPlayerTeammate())) {
				return true;
			}
			RE::NiPointer<RE::Actor> mount;
			return a_player->GetMount(mount) && mount.get() == a_actor;
		}
	}

	void Started(std::uint32_t a_ourId)
	{
		ourId = a_ourId;
		saying.Clear();
		nextLook = {};
		active = true;
	}

	void Clear()
	{
		active = false;
		ourId = 0;
		ours.Assign({});
		friends.Assign({});
		oursNow.clear();
		friendsNow.clear();
		saying.Clear();
		theirs.Clear();
	}

	void Frame(const SendFn& a_send)
	{
		const auto now = Clock::now();
		const auto player = RE::PlayerCharacter::GetSingleton();
		if (!active || !player || now < nextLook) {
			return;
		}
		nextLook = now + LOOK_EVERY;

		oursNow.clear();
		Protocol::Allies msg;
		std::set<Key>    keys;
		for (const auto& [key, actor] : NpcSync::RunActors()) {
			if (actor && msg.npcs.size() < Protocol::MAX_ALLIES && Follows(actor.get(), player)) {
				oursNow.push_back(actor->GetFormID());
				msg.npcs.push_back(key);
				keys.insert(key);
			}
		}
		ours.Assign(oursNow);
		if (saying.Due(keys, now)) {
			a_send(Protocol::Encode(msg), true);
			++said;
		}

		friendsNow.clear();
		for (const auto& [friendId, key] : theirs.Now(now)) {
			// One its player's game lets go of, or that this one came to run, is nobody's companion here.
			if (friendsNow.size() < MAX_FRIENDS && NpcSync::RunnerOf(key) == friendId) {
				if (const auto actor = NpcSync::ActorOf(key)) {
					friendsNow.push_back(actor->GetFormID());
				}
			}
		}
		friends.Assign(friendsNow);
	}

	void Heard(const Protocol::Allies& a_msg)
	{
		if (!active || a_msg.player == ourId) {
			return;
		}
		++heard;
		theirs.Heard(a_msg.player, a_msg.npcs, Clock::now());
		nextLook = {};  // known at the next tick
	}

	bool IsOurs(std::uint32_t a_actor)
	{
		return ours.Contains(a_actor);
	}

	bool IsFriends(std::uint32_t a_actor)
	{
		return friends.Contains(a_actor);
	}

	bool Between(const RE::Actor* a_dealer, const RE::Actor* a_target)
	{
		if (!a_dealer || !a_target || a_dealer == a_target || !active.load(std::memory_order_relaxed)) {
			return false;
		}
		const auto dealer = a_dealer->GetFormID();
		const auto target = a_target->GetFormID();
		if (IsFriends(target)) {
			return a_dealer->IsPlayerRef() || IsOurs(dealer);
		}
		return IsFriends(dealer) && (a_target->IsPlayerRef() || IsOurs(target));
	}

	std::string Command(std::string_view)
	{
		const auto list = [](const std::vector<std::uint32_t>& a_ids) {
			std::string out;
			for (const auto id : a_ids) {
				out += std::format("{}{:08X}", out.empty() ? "" : ",", id);
			}
			return out.empty() ? std::string{ "none" } : out;
		};
		return std::format("ours={} friends={} said={} heard={}", list(oursNow), list(friendsNow), said, heard);
	}
}
