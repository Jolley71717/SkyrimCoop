#include "game/Horses.h"

#include "FormIds.h"
#include "game/FollowerRules.h"
#include "game/Followers.h"
#include "game/HorseRules.h"
#include "game/LocalPlayer.h"
#include "game/NpcSync.h"
#include "game/OutOfSight.h"
#include "game/QuestFlags.h"

#include <format>
#include <map>
#include <optional>
#include <set>

namespace Horses
{
	namespace
	{
		using Clock = HorseRules::Clock;
		using namespace std::chrono_literals;

		constexpr RE::FormID PLAYER_BASE = 0x7;
		constexpr RE::FormID PLAYER_FACTION = 0x000DB1;
		constexpr RE::FormID PLAYER_HORSES = 0x068D78;  // PlayerHorseFaction: rank 1 as a stable sells one; a homestead's by its base
		constexpr RE::FormID SHADOWMERE = 0x09CCD8;     // no owner and no faction of ours says she is

		constexpr auto LOOK_EVERY = 2s;
		constexpr auto SAY_AGAIN = 30s;  // the server drops one past its budget

		bool                                   active = false;
		std::uint32_t                          ourId = 0;
		std::set<std::uint32_t>                known;  // ours at the last look, asked by themselves whatever list of the engine's they left
		std::map<std::uint32_t, HorseRules::Facts> ours;
		std::set<std::uint32_t>                named;  // as NpcSync names them: `ours`, and those of them that lie dead
		FollowerRules::Unseen                  unseen;
		std::optional<std::set<std::uint32_t>> said;
		Clock::time_point                      saidAt{};
		Clock::time_point                      nextLook{};
		std::size_t                            tooMany = 0;
		std::uint32_t                          inUse = 0;    // a horse of the world's our player rides or rode last
		bool                                   anew = true;  // the server hasn't heard of this world's horses: another save's, or the first
		std::vector<Protocol::HorseOwner>      book;

		std::uint32_t LastRidden()
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto last = player ? player->QLastRiddenMount().get() : RE::NiPointer<RE::Actor>{};
			return last ? last->GetFormID() : 0;
		}

		HorseRules::Facts Read(RE::Actor* a_actor, std::uint32_t a_last, const RE::TESFaction* a_horses)
		{
			const auto id = a_actor->GetFormID();
			const auto race = a_actor->GetRace();
			const auto extra = a_actor->extraList.GetByType<RE::ExtraOwnership>();
			const auto owner = extra && extra->owner ? extra->owner->GetFormID() : 0;
			const bool us = owner == PLAYER_BASE || owner == PLAYER_FACTION;
			return {
				.mount = a_actor->IsAMount() && !(race && race->data.flags.all(RE::RACE_DATA::Flag::kFlies)),
				.dead = a_actor->IsDead(),
				.commanded = static_cast<bool>(a_actor->GetCommandingActor()),
				.raised = a_actor->AsActorState() && a_actor->AsActorState()->IsReanimated(),
				.borrowed = FormIds::IsRuntime(id) && !NpcSync::StaysInSave(a_actor),  // any copy we placed, one on its way out as well
				.gone = a_actor->IsDisabled() || a_actor->IsDeleted(),
				.ownerUs = us,
				.horseFaction = a_horses && a_actor->IsInFaction(a_horses),
				.given = id == SHADOWMERE,
				.ownerOther = owner != 0 && !us,
				.lastRidden = id == a_last,
			};
		}

		bool Note(std::uint32_t a_id, const HorseRules::Facts& a_facts)
		{
			const bool is = HorseRules::Named(a_facts);
			if (is) {
				named.insert(a_id);
			} else {
				named.erase(a_id);
			}
			return is;
		}

		// The game keeps each actor that has an AI, near or far, in one of four lists.
		void LookForOurs()
		{
			const auto last = LastRidden();
			const auto faction = RE::TESForm::LookupByID<RE::TESFaction>(PLAYER_HORSES);
			std::map<std::uint32_t, HorseRules::Facts> now;
			std::size_t                                more = 0;
			const auto look = [&](RE::Actor* a_actor) {
				if (!a_actor || !a_actor->IsAMount() || now.contains(a_actor->GetFormID())) {
					return;
				}
				const auto facts = Read(a_actor, last, faction);
				Note(a_actor->GetFormID(), facts);
				if (HorseRules::Ours(facts)) {
					if (now.size() < Protocol::MAX_HORSES) {
						now.emplace(a_actor->GetFormID(), facts);
					} else {
						++more;
					}
				} else if (HorseRules::InUse(facts)) {
					inUse = a_actor->GetFormID();
				}
			};
			inUse = 0;
			auto ids = known;
			ids.insert({ last, SHADOWMERE });
			ids.insert(named.begin(), named.end());
			for (const auto id : ids) {
				look(id != 0 ? RE::TESForm::LookupByID<RE::Actor>(id) : nullptr);
			}
			if (const auto lists = RE::ProcessLists::GetSingleton()) {
				for (const auto handles : { &lists->highActorHandles, &lists->middleHighActorHandles, &lists->middleLowActorHandles, &lists->lowActorHandles }) {
					for (const auto& handle : *handles) {
						look(handle.get().get());
					}
				}
			}
			known.clear();
			for (const auto& [id, facts] : now) {
				known.insert(id);
			}
			ours = std::move(now);
			if (std::exchange(tooMany, more) != more && more != 0) {
				logs::warn("Horses: our player has {} horses; those past the first {} are not said, so they are nobody's in the session", ours.size() + more, Protocol::MAX_HORSES);
			}
		}

		bool QuestWants(RE::Actor* a_actor)
		{
			const auto extra = a_actor->extraList.GetByType<RE::ExtraAliasInstanceArray>();
			if (!extra) {
				return false;
			}
			RE::BSReadLockGuard l{ extra->lock };
			for (const auto data : extra->aliases) {
				if (!data || !data->alias || !data->quest) {
					continue;
				}
				HorseRules::QuestFacts facts{ .running = QuestFlags::Runs(*data->quest), .questObject = data->alias->IsQuestObject() };
				for (const auto objective : data->quest->objectives) {
					facts.objective = facts.objective || (objective && objective->state.get() != RE::QUEST_OBJECTIVE_STATE::kDormant);
				}
				if (HorseRules::QuestWants(facts)) {
					return true;
				}
			}
			return false;
		}

		std::string Marks(const HorseRules::Facts& a_facts)
		{
			std::string out;
			const auto  add = [&](bool a_is, std::string_view a_name) {
				if (a_is) {
					out += out.empty() ? "" : "+";
					out += a_name;
				}
			};
			add(a_facts.ownerUs, "owner");
			add(a_facts.horseFaction, "faction");
			add(a_facts.given, "given");
			add(a_facts.lastRidden, "last");
			return out;
		}

		std::string Describe()
		{
			std::string out;
			for (const auto& [id, facts] : ours) {
				out += std::format("{}{:08X}:{}", out.empty() ? "" : ",", id, Marks(facts));
			}
			return out.empty() ? "none" : out;
		}
	}

	void Started(std::uint32_t a_ourId)
	{
		ourId = a_ourId;
		book.clear();
		said.reset();
		nextLook = {};
		active = true;
	}

	void Heard(const Protocol::HorseOwners& a_msg)
	{
		if (active) {
			book = a_msg.horses;
		}
	}

	bool Name(RE::Actor* a_actor)
	{
		if (!active || !a_actor || !a_actor->IsAMount()) {
			return false;
		}
		return Note(a_actor->GetFormID(), Read(a_actor, LastRidden(), RE::TESForm::LookupByID<RE::TESFaction>(PLAYER_HORSES)));
	}

	bool Named(std::uint32_t a_id) { return named.contains(a_id); }

	bool IsUnseen(std::uint32_t a_id) { return unseen.Has(a_id); }

	void KeepUnseen(const std::set<std::uint32_t>& a_near)
	{
		if (!OutOfSight::Ready()) {
			return;
		}
		const auto now = Clock::now();
		auto       ids = a_near;
		ids.merge(unseen.Known());
		for (const auto id : ids) {
			const auto actor = RE::TESForm::LookupByID<RE::Actor>(id);
			if (!actor || actor->IsDeleted() || actor->IsDisabled()) {
				unseen.Forget(id);
				continue;
			}
			const bool was = unseen.Has(id);
			const bool drawn = actor->Is3DLoaded();
			// The one our player rode last stays: they left it there and may want it again.
			const bool free = id != LastRidden() && !actor->GetCurrentScene() && Followers::Free(actor);
			const HorseRules::RefFacts facts{ .ours = Named(id), .friendsNear = true, .free = free, .needed = QuestWants(actor) };
			const bool apart = !actor->IsDead() && HorseRules::ShownAs(facts) == HorseRules::Shown::kUnseen;
			const bool is = unseen.Tend(id, { .copyNear = a_near.contains(id) && drawn, .apart = apart, .drawn = drawn, .free = true, .fighting = !was && actor->IsInCombat() }, now);
			if (is != was) {
				logs::info("Horses: our world's {:08X} is {}", id, is ? "out of sight: a friend's own of the same is near" : "back in sight, where it was");
			}
		}
		OutOfSight::KeepHorses(unseen.Known());
	}

	void Frame(const SendFn& a_send)
	{
		const auto now = Clock::now();
		if (!active || now < nextLook || !LocalPlayer::InWorld()) {
			return;
		}
		nextLook = now + LOOK_EVERY;
		LookForOurs();
		const bool news = !said || *said != known;
		if (news || now - saidAt >= SAY_AGAIN) {
			if (news && (said || !known.empty())) {
				logs::info("Horses: our player's are {}", Describe());
			}
			a_send(Protocol::Encode(Protocol::Horses{ { known.begin(), known.end() }, std::exchange(anew, false) }), true);
			said = known;
			saidAt = now;
		}
	}

	void ForgetWorld()
	{
		known.clear();
		ours.clear();
		named.clear();
		unseen.Clear();
		OutOfSight::KeepHorses({});
		said.reset();
		tooMany = 0;
		inUse = 0;
		anew = true;
		nextLook = {};
	}

	void Clear()
	{
		ForgetWorld();
		active = false;
		ourId = 0;
		book.clear();
	}

	std::string Command(std::string_view)
	{
		std::string all;
		std::string hidden;
		for (const auto id : unseen.Known()) {
			hidden += std::format("{}{:08X}", hidden.empty() ? "" : ",", id);
		}
		for (const auto& one : book) {
			all += std::format("{}{}:{:08X}:{}", all.empty() ? "" : ",", one.player, one.id, one.by);
		}
		return std::format("us={} ours={} last={:08X} inuse={:08X} unseen={} owners={}", ourId, Describe(), LastRidden(), inUse, hidden.empty() ? "none" : hidden, all.empty() ? "none" : all);
	}
}
