#include "game/Crime.h"

#include "DevLine.h"
#include "FormIds.h"
#include "Text.h"
#include "game/CrimeRules.h"
#include "game/NpcSync.h"
#include "game/RemotePlayers.h"
#include "net/FormsCommand.h"

#include <cstddef>
#include <cstring>

namespace Crime
{
	namespace
	{
		using Clock = CrimeRules::Clock;

		CrimeRules::Concerns concerns;
		CrimeRules::News     news;
		Clock::time_point    nextLook{};
		Clock::time_point    nextBeat{};
		std::size_t          eyed = 0;  // copies asked at the last look
		std::uint64_t        said = 0;
		std::uint64_t        heard = 0;
		std::string          lastHeard;  // for the lanes: kind, player, hold, gold

		RE::PlayerCharacter* Player()
		{
			return RE::PlayerCharacter::GetSingleton();
		}

		// A field of the engine's crime CommonLib has not named. The type and the criminal are at +4 and +0xC on both
		// runtimes (the alarms write them as they make one: theft +681DE0, ID 37422; SE 36427 +5DD770).
		template <class T>
		T At(const RE::Crime* a_crime, std::size_t a_offset)
		{
			T out;
			std::memcpy(&out, reinterpret_cast<const std::byte*>(a_crime) + a_offset, sizeof(T));
			return out;
		}
		constexpr std::size_t CRIME_TYPE = 0x04;
		constexpr std::size_t CRIME_CRIMINAL = 0x0C;
		constexpr std::size_t CRIME_REPORTED = 0x4C;
		constexpr std::size_t CRIME_GOLD = 0x58;

		std::uint32_t Bounty(const RE::TESFaction* a_faction)
		{
			const auto gold = a_faction ? a_faction->GetCrimeGold() : 0;
			return gold > 0 ? static_cast<std::uint32_t>(gold) : 0u;
		}

		RE::FormID Jail(RE::PlayerCharacter* a_player)
		{
			const auto& data = a_player->GetPlayerRuntimeData();
			return data.currentPrisonFaction && data.jailSentence > 0 ? data.currentPrisonFaction->GetFormID() : 0;
		}

		bool IsOurs(const RE::Crime* a_crime, RE::PlayerCharacter* a_player)
		{
			return a_crime && At<std::uint32_t>(a_crime, CRIME_CRIMINAL) == a_player->GetHandle().native_handle();
		}

		CrimeRules::Facts Read(RE::Actor* a_npc, RE::PlayerCharacter* a_player, bool a_look)
		{
			CrimeRules::Facts facts;
			facts.alive = !a_npc->IsDead() && !a_npc->IsDisabled() && a_npc->Is3DLoaded();
			facts.distance = a_npc->GetPosition().GetDistance(a_player->GetPosition());
			if (!facts.alive || facts.distance > CrimeRules::KEEP_RANGE) {
				return facts;
			}
			const auto process = a_npc->GetActorRuntimeData().currentProcess;
			facts.saw = process && process->high && IsOurs(process->high->crimeToReactTo, a_player);
			if (const auto package = a_npc->GetCurrentPackage()) {
				// Made by the engine for a crime of the player's alone (AlarmPackage +68FB70, ID 37554; +690B20, 37558;
				// +690780, 37556).
				switch (package->packData.packType.get()) {
				case RE::PACKAGE_TYPE::kAlarm:
				case RE::PACKAGE_TYPE::kTrespass:
				case RE::PACKAGE_TYPE::kStealWarning:
				case RE::PACKAGE_TYPE::kPickPocketWarning:
					facts.warns = true;
					break;
				default:
					break;
				}
			}
			facts.trespassing = a_player->IsTrespassing();
			facts.guard = a_npc->IsGuard();
			facts.wanted = facts.guard && Bounty(a_npc->GetCrimeFaction()) != 0;
			facts.serving = Jail(a_player) != 0;
			if (a_look && facts.distance <= CrimeRules::LOOK_RANGE) {
				facts.sees = a_npc->RequestDetectionLevel(a_player) > 0;
			}
			return facts;
		}

		void Look(RE::PlayerCharacter* a_player, Clock::time_point a_now)
		{
			eyed = 0;
			for (const auto& [key, actor] : NpcSync::CopyActors()) {
				const auto facts = Read(actor.get(), a_player, true);
				eyed += facts.alive && facts.distance <= CrimeRules::LOOK_RANGE;
				concerns.Note(actor->GetFormID(), CrimeRules::Judge(facts), a_now);
			}
			// Those this game runs ask for themselves (their AI): their answer is read, for as long as they are after us.
			for (const auto& [key, actor] : NpcSync::RunActors()) {
				concerns.Note(actor->GetFormID(), CrimeRules::Judge(Read(actor.get(), a_player, true)), a_now);
			}
			concerns.Tidy(a_now);
		}

		CrimeRules::News::Bounties Bounties()
		{
			CrimeRules::News::Bounties out;
			if (const auto data = RE::TESDataHandler::GetSingleton()) {
				for (const auto faction : data->GetFormArray<RE::TESFaction>()) {
					if (faction && faction->TracksCrimes() && !FormIds::IsRuntime(faction->GetFormID())) {
						if (const auto gold = Bounty(faction); gold != 0) {
							out[faction->GetFormID()] = gold;
						}
					}
				}
			}
			return out;
		}

		// How a_one's faction takes a_other's, by the faction's own record. Not const: CommonLib's list has no walk of a const one.
		CrimeRules::Reaction ReactionOf(RE::TESFaction* a_one, const RE::TESFaction* a_other)
		{
			for (const auto reaction : a_one->reactions) {
				if (reaction && reaction->form == a_other) {
					return static_cast<CrimeRules::Reaction>(reaction->fightReaction);
				}
			}
			return CrimeRules::Reaction::kNeutral;
		}

		bool HostileByNature(RE::Actor* a_npc, RE::PlayerCharacter* a_player)
		{
			const auto values = a_npc->AsActorValueOwner();
			const auto aggression = values ? static_cast<int>(values->GetActorValue(RE::ActorValue::kAggression)) : 0;
			auto       reaction = CrimeRules::Reaction::kNeutral;
			// The records' reactions, not the engine's sum of them: that one adds the crime faction's anger at the player
			// (+69CAD0, ID 37667), which is what this is to tell apart. A rank below 0 is no member.
			std::vector<const RE::TESFaction*> players;
			a_player->VisitFactions([&](RE::TESFaction* a_faction, std::int8_t a_rank) {
				if (a_faction && a_rank >= 0) {
					players.push_back(a_faction);
				}
				return false;
			});
			a_npc->VisitFactions([&](RE::TESFaction* a_faction, std::int8_t a_rank) {
				if (a_faction && a_rank >= 0) {
					for (const auto other : players) {
						reaction = CrimeRules::Combine(reaction, ReactionOf(a_faction, other));
					}
				}
				return false;
			});
			return CrimeRules::HostileByNature(aggression, reaction);
		}

		std::string Hold(RE::FormID a_id)
		{
			const auto faction = a_id != 0 ? RE::TESForm::LookupByID<RE::TESFaction>(a_id) : nullptr;
			const auto name = faction ? faction->GetFullName() : nullptr;
			return name ? name : "";
		}

		const char* KindName(std::uint8_t a_kind)
		{
			switch (a_kind) {
			case Protocol::CrimeNews::kCleared:
				return "cleared";
			case Protocol::CrimeNews::kJailed:
				return "jailed";
			default:
				return "bounty";
			}
		}
	}

	void Frame(const SendFn& a_send)
	{
		const auto player = Player();
		const auto now = Clock::now();
		if (!player || !player->Is3DLoaded()) {
			return;
		}
		if (now >= nextLook) {
			nextLook = now + CrimeRules::LOOK_EVERY;
			Look(player, now);
		}
		if (now >= nextBeat) {
			nextBeat = now + CrimeRules::BEAT_EVERY;
			for (const auto& msg : news.Beat(Bounties(), Jail(player), now)) {
				++said;
				logs::info("Crime: our player {} in {:08X} ({} gold): said", KindName(msg.kind), msg.hold, msg.gold);
				a_send(Protocol::Encode(msg), true);
			}
		}
	}

	bool Concerned(std::uint32_t a_id)
	{
		return concerns.Of(a_id, Clock::now()) != CrimeRules::Why::kNone;
	}

	bool OursAlone(RE::Actor* a_npc)
	{
		const auto player = Player();
		if (!a_npc || !player) {
			return false;
		}
		const auto faction = a_npc->GetCrimeFaction();
		const auto list = a_npc->extraList.GetByType<RE::ExtraPlayerCrimeList>();
		const bool wronged = a_npc->IsAngryWithPlayer() || (list && list->crimes && !list->crimes->empty()) || (faction && faction->IsPlayerEnemy());
		return CrimeRules::OursAlone(wronged, wronged && HostileByNature(a_npc, player));
	}

	void Heard(const Protocol::CrimeNews& a_msg)
	{
		++heard;
		const auto place = Hold(a_msg.hold);
		const auto name = RemotePlayers::NameOf(a_msg.player);
		lastHeard = std::format("{}:{}:{:08X}:{}", KindName(a_msg.kind), a_msg.player, a_msg.hold, a_msg.gold);
		logs::info("Crime: player {} {} in {:08X} ({} gold){}", a_msg.player, KindName(a_msg.kind), a_msg.hold, a_msg.gold, place.empty() ? ", a place without a name here: no notice" : "");
		if (place.empty()) {
			return;
		}
		std::string text;
		switch (a_msg.kind) {
		case Protocol::CrimeNews::kCleared:
			text = Text::Format("crime.cleared", { { "player", name }, { "place", place } });
			break;
		case Protocol::CrimeNews::kJailed:
			text = Text::Format("crime.jailed", { { "player", name }, { "place", place } });
			break;
		default:
			text = Text::Format("crime.bounty", { { "player", name }, { "place", place }, { "n", std::to_string(a_msg.gold) } });
			break;
		}
		RE::SendHUDMessage::ShowHUDMessage(text.c_str());
	}

	void Clear()
	{
		concerns.Clear();
		news.Forget();
		eyed = 0;
	}

	void ForgetWorld()
	{
		Clear();
	}

	std::string Command(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		const auto player = Player();
		if (!player) {
			return "error: no player";
		}
		const auto now = Clock::now();
		if (!words.empty()) {
			const auto id = FormsCommand::ParseHex(words[0]);
			const auto npc = id ? RE::TESForm::LookupByID<RE::Actor>(*id) : nullptr;
			if (!npc || words.size() != 1) {
				return "error: usage: crime [hex id of an NPC loaded here]";
			}
			const auto facts = Read(npc, player, true);
			return std::format("ref={:08X} copy={} why={} held={} saw={} warns={} sees={} guard={} wanted={} dist={:.0f} hostile={} oursAlone={}", npc->GetFormID(),
				NpcSync::OthersCopy(npc) ? 1 : 0, CrimeRules::WhyName(CrimeRules::Judge(facts)), CrimeRules::WhyName(concerns.Of(npc->GetFormID(), now)), facts.saw ? 1 : 0,
				facts.warns ? 1 : 0, facts.sees ? 1 : 0, facts.guard ? 1 : 0, facts.wanted ? 1 : 0, facts.distance, npc->IsHostileToActor(player) ? 1 : 0, OursAlone(npc) ? 1 : 0);
		}
		std::uint64_t total = 0;
		std::string   holds;
		for (const auto& [id, gold] : Bounties()) {
			total += gold;
			holds += std::format("{}{:08X}:{}", holds.empty() ? "" : ",", id, gold);
		}
		std::size_t crimes = 0;
		std::size_t reported = 0;
		std::string list;
		if (const auto lists = RE::ProcessLists::GetSingleton()) {
			for (const auto& kind : lists->globalCrimes) {
				if (!kind) {
					continue;
				}
				for (const auto crime : *kind) {
					if (!IsOurs(crime, player)) {
						continue;
					}
					++crimes;
					const bool known = At<std::uint8_t>(crime, CRIME_REPORTED) != 0;
					reported += known;
					if (crimes <= 8) {
						list += std::format("{}type{}:seen{}:reported{}:gold{}", list.empty() ? "" : ",", At<std::uint32_t>(crime, CRIME_TYPE), crime->actorsKnowOfCrime.size(), known ? 1 : 0,
							At<std::uint32_t>(crime, CRIME_GOLD));
					}
				}
			}
		}
		std::string who;
		std::size_t concerned = 0;
		for (const auto& [id, one] : concerns.All()) {
			if (concerns.Of(id, now) != CrimeRules::Why::kNone && ++concerned <= 12) {
				who += std::format("{}{:08X}:{}", who.empty() ? "" : ",", id, CrimeRules::WhyName(one.first));
			}
		}
		return std::format("bounty={} holds={} crimes={} reported={} list={} trespassing={} jail={:08X} sentence={} eyed={} concerned={} who={} said={} heard={} last={}", total,
			holds.empty() ? "-" : holds, crimes, reported, list.empty() ? "-" : list, player->IsTrespassing() ? 1 : 0, Jail(player), player->GetPlayerRuntimeData().jailSentence, eyed, concerned,
			who.empty() ? "-" : who, said, heard, lastHeard.empty() ? "-" : lastHeard);
	}
}
