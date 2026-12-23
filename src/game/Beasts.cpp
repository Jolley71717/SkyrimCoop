#include "game/Beasts.h"

#include "FormIds.h"
#include "game/BeastRules.h"
#include "game/MoveActions.h"
#include "game/NpcSync.h"
#include "game/RemotePlayers.h"

#include <algorithm>
#include <format>
#include <map>
#include <set>

namespace Beasts
{
	namespace
	{
		using Clock = BeastRules::Clock;
		using Key = Protocol::NpcKey;
		using namespace std::chrono_literals;

		constexpr auto        LOOK_EVERY = 250ms;
		constexpr std::size_t MAX_FORMS = 256;
		constexpr std::size_t MAX_LISTED = 16;

		std::uint32_t                          ourId = 0;
		std::uint32_t                          hostId = 0;
		bool                                   active = false;
		Clock::time_point                      nextLook{};
		bool                                   ourHover = false;  // as last said
		std::map<std::uint32_t, bool>          friendsHover;
		std::map<Key, bool>                    npcsHover;  // others' word
		std::map<Key, bool>                    saidHover;  // ours
		std::map<std::uint32_t, BeastRules::Hover> fixPlayer;
		std::map<Key, BeastRules::Hover>       fixNpc;

		struct Npc
		{
			BeastRules::Form form;
			RE::FormID       actor = 0;
			RE::FormID       base = 0;
			bool             hidden = false;  // its record is its own for a save just written
		};
		std::map<Key, Npc>           npcs;
		std::map<Key, std::uint32_t> words;  // the session's last word on each NPC's race
		struct Counts
		{
			std::uint64_t said = 0, heard = 0, given = 0, refused = 0, hidden = 0, toggles = 0;
		};
		Counts counts;

		// The race of an NPC's record set as the actor's switch does it (+6AD970, ID 37925), the actor itself left as it is: its
		// parts and attacks with it, and the change marked for the save, or unmarked when it is the record's own again.
		void SetRecordRace(RE::TESNPC* a_npc, RE::TESRace* a_race)
		{
			using Fn = bool (*)(RE::TESNPC*, RE::TESRace*);
			static REL::Relocation<Fn> set{ REL::RelocationID(24165, 24669) };  // +3BE3C0; SE +35E7D0
			if (a_npc && a_race) {
				(void)set(a_npc, a_race);
			}
		}

		RE::TESNPC*  RecordOf(const Npc& a_npc) { return a_npc.base != 0 ? RE::TESForm::LookupByID<RE::TESNPC>(a_npc.base) : nullptr; }
		RE::TESRace* RaceOf(std::uint32_t a_id) { return a_id != 0 ? RE::TESForm::LookupByID<RE::TESRace>(a_id) : nullptr; }

		// Its record is its own again, its actor too when that can still be told (the engine switches no dead one's).
		void TakeBack(Npc& a_npc, bool a_actor)
		{
			if (a_npc.form.ours == 0) {
				return;
			}
			const auto own = RaceOf(a_npc.form.was);
			if (const auto actor = a_actor ? RE::TESForm::LookupByID<RE::Actor>(a_npc.actor) : nullptr; own && actor && !actor->IsDeleted()) {
				if (a_npc.hidden) {
					SetRecordRace(RecordOf(a_npc), RaceOf(a_npc.form.ours));  // or the switch finds nothing to change, and its 3D stays
				}
				actor->SwitchRace(own, false);
			}
			SetRecordRace(RecordOf(a_npc), own);  // nothing when the switch did it
			a_npc.form = {};
			a_npc.hidden = false;
		}

		std::map<Key, RE::NiPointer<RE::Actor>> Here()
		{
			std::map<Key, RE::NiPointer<RE::Actor>> out;
			for (auto& [key, actor] : NpcSync::ShownActors()) {
				out.emplace(key, std::move(actor));
			}
			return out;
		}

		void TendForms(const std::map<Key, RE::NiPointer<RE::Actor>>& a_here, const SendFn& a_send)
		{
			for (const auto& [key, actor] : a_here) {
				const auto base = actor->GetActorBase();
				const auto race = actor->GetRace();
				if (!base || !race || actor->IsDead() || !actor->Is3DLoaded()) {
					continue;
				}
				const auto word = words.find(key);
				const auto own = base->originalRace ? base->originalRace->GetFormID() : race->GetFormID();
				auto       it = npcs.find(key);
				if (it == npcs.end() || it->second.actor != actor->GetFormID()) {
					if (it != npcs.end()) {
						TakeBack(it->second, true);
					}
					it = npcs.insert_or_assign(key, Npc{ .actor = actor->GetFormID(), .base = base->GetFormID() }).first;
				}
				auto&      npc = it->second;
				const auto step = npc.form.Look(race->GetFormID(), own, word != words.end() ? std::optional{ word->second } : std::nullopt, ourId == hostId);
				if (step.say && !FormIds::IsRuntime(*step.say) && (word != words.end() || words.size() < MAX_FORMS)) {
					words[key] = *step.say;
					a_send(Protocol::Encode(Protocol::NpcRace{ .key = key, .race = *step.say }), true);
					++counts.said;
					logs::info("Beasts: {:08X} is of race {:08X} here by a script: told to the others", key.id, race->GetFormID());
				} else if (const auto give = RaceOf(step.give)) {
					actor->SwitchRace(give, false);  // what the script's SetRace calls; refused in a paired animation, and asked again
					if (const auto now = actor->GetRace(); now == give) {
						npc.form.Given(step.give, own);
						++counts.given;
						logs::info("Beasts: {:08X} given race {:08X}, as in the friend's game where a script changed it", key.id, step.give);
					} else {
						++counts.refused;
					}
				}
			}
		}

		void TendHover(const std::map<Key, RE::NiPointer<RE::Actor>>& a_here, const SendFn& a_send, Clock::time_point a_now)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			if (player && player->Is3DLoaded()) {
				if (const bool hover = MoveActions::Hovers(player).value_or(false); hover != ourHover) {
					ourHover = hover;
					a_send(Protocol::Encode(Protocol::Hover{ .hovers = hover }), true);
				}
			}
			for (const auto& [id, wanted] : friendsHover) {
				const auto standIn = RemotePlayers::StandInOf(id);
				const auto shown = standIn && standIn->Is3DLoaded() ? MoveActions::Hovers(standIn.get()) : std::nullopt;
				if (shown && fixPlayer[id].Due(wanted, *shown, a_now)) {
					++counts.toggles;
					MoveActions::ToggleHover(standIn.get());
				}
			}
			for (const auto& [key, actor] : a_here) {
				const auto race = actor->GetRace();
				if (!race || race->data.flags.any(RE::RACE_DATA::Flag::kFaceGenHead) || !actor->Is3DLoaded() || actor->IsDead()) {
					continue;  // no person's graph has it: not asked of each of them
				}
				const auto shown = MoveActions::Hovers(actor.get());
				if (!shown) {
					continue;
				}
				if (NpcSync::RunnerOf(key) == ourId) {
					const auto before = npcsHover.extract(key);  // the last runner's word, the session's until ours
					if (auto& said = saidHover.try_emplace(key, before && before.mapped()).first->second; said != *shown) {
						said = *shown;
						a_send(Protocol::Encode(Protocol::Hover{ .key = key, .hovers = *shown }), true);
					}
				} else if (const auto wanted = npcsHover.find(key); wanted != npcsHover.end()) {
					saidHover.erase(key);
					if (fixNpc[key].Due(wanted->second, *shown, a_now)) {
						++counts.toggles;
						MoveActions::ToggleHover(actor.get());
					}
				}
			}
		}
	}

	void Started(std::uint32_t a_ourId, std::uint32_t a_hostId)
	{
		Clear();
		ourId = a_ourId;
		hostId = a_hostId;
		active = true;
	}

	void Clear()
	{
		for (auto& [key, npc] : npcs) {
			TakeBack(npc, true);
		}
		active = ourHover = false;
		ourId = hostId = 0;
		friendsHover.clear();
		npcsHover.clear();
		saidHover.clear();
		fixPlayer.clear();
		fixNpc.clear();
		npcs.clear();
		words.clear();
	}

	void Frame(const SendFn& a_send)
	{
		const auto now = Clock::now();
		if (!active) {
			return;
		}
		for (auto& [key, npc] : npcs) {
			if (std::exchange(npc.hidden, false)) {
				SetRecordRace(RecordOf(npc), RaceOf(npc.form.ours));  // the save is written
			}
		}
		if (now < nextLook) {
			return;
		}
		nextLook = now + LOOK_EVERY;
		const auto here = Here();
		TendForms(here, a_send);
		TendHover(here, a_send, now);
	}

	void Heard(const Protocol::Hover& a_msg)
	{
		if (!active) {
			return;
		}
		if (a_msg.player != 0) {
			if (a_msg.player != ourId) {
				friendsHover[a_msg.player] = a_msg.hovers;
			}
		} else if (npcsHover.contains(a_msg.key) || npcsHover.size() < MAX_FORMS) {
			npcsHover[a_msg.key] = a_msg.hovers;
		}
	}

	void Heard(const Protocol::NpcRace& a_msg)
	{
		if (!active || (!words.contains(a_msg.key) && words.size() >= MAX_FORMS)) {
			return;
		}
		++counts.heard;
		words[a_msg.key] = a_msg.race;
		nextLook = {};
	}

	void Left(std::uint32_t a_player)
	{
		friendsHover.erase(a_player);
		fixPlayer.erase(a_player);
	}

	void BeforeSave()
	{
		for (auto& [key, npc] : npcs) {
			if (npc.form.ours != 0 && !npc.hidden) {
				SetRecordRace(RecordOf(npc), RaceOf(npc.form.was));
				npc.hidden = true;
				++counts.hidden;
			}
		}
	}

	void ForgetWorld()
	{
		for (auto& [key, npc] : npcs) {
			TakeBack(npc, false);  // the actors go with the world, the records stay in memory
		}
		npcs.clear();
		saidHover.clear();
		fixPlayer.clear();
		fixNpc.clear();
	}

	std::string Describe()
	{
		std::string out = std::format("active={} hover={} said={} heard={} given={} refused={} hidden={} toggles={}", active ? 1 : 0, ourHover ? 1 : 0, counts.said, counts.heard,
			counts.given, counts.refused, counts.hidden, counts.toggles);
		for (const auto& [id, wanted] : friendsHover) {
			const auto standIn = RemotePlayers::StandInOf(id);
			const auto shown = standIn && standIn->Is3DLoaded() ? MoveActions::Hovers(standIn.get()) : std::nullopt;
			out += std::format(" | friend player={} hover={} shown={}", id, wanted ? 1 : 0, shown ? (*shown ? "1" : "0") : "none");
		}
		std::size_t listed = 0;
		for (const auto& [key, word] : words) {
			if (++listed > MAX_LISTED) {
				break;
			}
			const auto it = npcs.find(key);
			const auto actor = it != npcs.end() ? RE::TESForm::LookupByID<RE::Actor>(it->second.actor) : nullptr;
			const auto base = it != npcs.end() ? RecordOf(it->second) : nullptr;
			out += std::format(" | npc={:08X} word={:08X} race={:08X} ours={:08X} record={:08X}", key.id, word, actor && actor->GetRace() ? actor->GetRace()->GetFormID() : 0u,
				it != npcs.end() ? it->second.form.ours : 0u, base && base->race ? base->race->GetFormID() : 0u);
		}
		return out;
	}
}
