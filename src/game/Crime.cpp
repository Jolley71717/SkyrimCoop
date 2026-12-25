#include "game/Crime.h"

#include "DevLine.h"
#include "FormIds.h"
#include "Text.h"
#include "game/Allies.h"
#include "game/CrimeRules.h"
#include "game/EntryHook.h"
#include "game/NpcSync.h"
#include "game/RemotePlayers.h"
#include "net/FormsCommand.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <mutex>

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

		// A field of the engine's crime CommonLib has not named, at the same place on both runtimes: the type, the victim and
		// the criminal as its constructor has them (SE +70C310, ID 41434), the gold as it is booked (+69D730, ID 37679; SE
		// +5F7D20).
		template <class T>
		T At(const RE::Crime* a_crime, std::size_t a_offset)
		{
			T out;
			std::memcpy(&out, reinterpret_cast<const std::byte*>(a_crime) + a_offset, sizeof(T));
			return out;
		}
		constexpr std::size_t CRIME_TYPE = 0x04;
		constexpr std::size_t CRIME_VICTIM = 0x08;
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

		std::int32_t Setting(const char* a_name)
		{
			const auto settings = RE::GameSettingCollection::GetSingleton();
			const auto setting = settings ? settings->GetSetting(a_name) : nullptr;
			return setting ? setting->GetInteger() : 0;
		}

		// Whether a guard's crime faction has our player stopped on sight (CrimeRules::Wanted).
		bool Wanted(const RE::TESFaction* a_faction)
		{
			if (!a_faction) {
				return false;
			}
			const auto gold = [](std::int32_t a_gold) { return a_gold > 0 ? static_cast<std::uint32_t>(a_gold) : 0u; };
			return CrimeRules::Wanted({ .gold = Bounty(a_faction),
										  .violent = gold(a_faction->GetCrimeGoldViolent()),
										  .nonViolent = gold(a_faction->GetCrimeGoldNonViolent()),
										  .enemy = a_faction->IsPlayerEnemy() },
				{ .violent = Setting("iArrestOnSightViolent"), .nonViolent = Setting("iArrestOnSightNonViolent") });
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
			facts.wanted = facts.guard && Wanted(a_npc->GetCrimeFaction());
			facts.staged = a_npc->GetCurrentScene() != nullptr;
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
			const auto base = a_npc->GetActorBase();
			const auto ai = base ? base->aiData : RE::AIDATA_GAME{};
			return CrimeRules::HostileByNature({ .aggression = aggression,
				.reaction = reaction,
				.keepsOff = ai.aggroRadiusBehaviour,
				.attacksNear = ai.aggroRadius[RE::ACTOR_AGGRO_RADIUS::kWarnAndAttack] != 0 || ai.aggroRadius[RE::ACTOR_AGGRO_RADIUS::kAttack] != 0 });
		}

		// The engine's own note that an NPC knows of a crime (+7B7210, ID 42506; SE +70C7E0, ID 41437): the crime and the
		// NPC's handle. Every kind of crime comes to it, on whatever thread the blow or the theft was. Its lists of crimes
		// (ProcessLists +B0) are not read: they are added to (+781C50) where a blow lands and taken from (+781D60, +7822B0) as
		// actors update, neither on the main thread alone, and neither with a lock.
		using KnowsFn = void (*)(RE::Crime*, const std::uint32_t*);
		constexpr std::array<std::uint8_t, 9> KNOWS_START{ 0x40, 0x56, 0x57, 0x41, 0x56, 0x48, 0x83, 0xEC, 0x40 };  // push rsi, rdi, r14; sub rsp, 40h
		constexpr std::array<std::uint8_t, 6> KNOWS_START_SE{ 0x40, 0x57, 0x48, 0x83, 0xEC, 0x30 };                 // push rdi; sub rsp, 30h
		KnowsFn             originalKnows = nullptr;
		std::mutex          grudgeLock;  // nothing of the game is called under it
		CrimeRules::Grudges grudges;

		void Knows(RE::Crime* a_crime, const std::uint32_t* a_who)
		{
			const auto player = Player();
			if (a_crime && a_who && player && IsOurs(a_crime, player)) {
				const auto now = Clock::now();
				const auto victim = At<std::uint32_t>(a_crime, CRIME_VICTIM);
				const auto us = player->GetHandle().native_handle();
				std::scoped_lock l{ grudgeLock };
				for (const auto npc : { victim, *a_who }) {
					if (npc != us) {
						grudges.Note(npc, now);
					}
				}
			}
			originalKnows(a_crime, a_who);
		}

		// What a_npc would be angry with our player for. Main thread.
		CrimeRules::Signs SignsOf(RE::Actor* a_npc, RE::PlayerCharacter* a_player)
		{
			CrimeRules::Signs signs;
			const auto        process = a_npc->GetActorRuntimeData().currentProcess;
			signs.reacting = process && process->high && IsOurs(process->high->crimeToReactTo, a_player);
			const auto faction = a_npc->GetCrimeFaction();
			signs.outlaw = faction && faction->IsPlayerEnemy();
			const auto list = a_npc->extraList.GetByType<RE::ExtraPlayerCrimeList>();
			signs.listed = list && list->crimes && !list->crimes->empty();
			const auto       npc = a_npc->GetHandle().native_handle();
			std::scoped_lock l{ grudgeLock };
			signs.knows = grudges.Has(npc);
			return signs;
		}

		// Actor's assault alarm (+682ED0, ID 37425; SE +5DE870, ID 36430): the victim, the attacker, how it came to it and the
		// victim's aggression. Every blow that lands on an NPC not fighting yet comes to it (+6CCC50), whatever harm it does:
		// a friend's companion is no teammate of ours to it, so a stray blow, which friendly fire takes the harm out of, booked
		// an assault on our player. A friend's stand-in comes to it as well, as the criminal when it hits our player.
		using AssaultFn = void (*)(RE::Actor*, RE::Actor*, bool, std::int32_t);
		constexpr std::array<std::uint8_t, 5> ASSAULT_START{ 0x44, 0x88, 0x44, 0x24, 0x18 };  // mov [rsp+18h], r8b (both runtimes)
		AssaultFn                  originalAssault = nullptr;
		std::atomic<std::uint64_t> spared{ 0 };

		void Assault(RE::Actor* a_victim, RE::Actor* a_attacker, bool a_first, std::int32_t a_aggression)
		{
			if (a_victim && a_attacker &&
				!CrimeRules::RaisesAssault(RemotePlayers::IsStandInId(a_victim->GetFormID()), RemotePlayers::IsStandInId(a_attacker->GetFormID()), Allies::Between(a_attacker, a_victim),
					NpcSync::RaisedElsewhere(a_victim))) {
				spared.fetch_add(1, std::memory_order_relaxed);
				return;
			}
			originalAssault(a_victim, a_attacker, a_first, a_aggression);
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

	void Install()
	{
		EntryHook::Hook<AssaultFn>(REL::RelocationID(36430, 37425).address(),  // +682ED0; SE +5DE870
			ASSAULT_START, &Assault, originalAssault, "Crime", "actor's assault alarm", "a stray blow on a friend's companion may book an assault on our player, and a friend's on our player bring the guards");
		const auto knows = REL::RelocationID(41437, 42506).address();  // +7B7210; SE +70C7E0
		constexpr auto LOST = "an NPC our player wronged may take it out on a friend";
		if (REL::Module::IsSE()) {
			EntryHook::Hook<KnowsFn>(knows, KNOWS_START_SE, &Knows, originalKnows, "Crime", "note of who knows of a crime", LOST);
		} else {
			EntryHook::Hook<KnowsFn>(knows, KNOWS_START, &Knows, originalKnows, "Crime", "note of who knows of a crime", LOST);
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

	void Calm(RE::Actor* a_npc)
	{
		const auto npc = a_npc ? a_npc->GetHandle().native_handle() : 0;
		std::scoped_lock l{ grudgeLock };
		grudges.Calm(npc, Clock::now());
	}

	bool OursAlone(RE::Actor* a_npc)
	{
		const auto player = Player();
		if (!a_npc || !player) {
			return false;
		}
		const bool wronged = CrimeRules::Wronged(SignsOf(a_npc, player));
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
		std::scoped_lock l{ grudgeLock };
		grudges.Clear();
	}

	std::string Command(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		const auto player = Player();
		if (!player) {
			return "error: no player";
		}
		const auto now = Clock::now();
		if ((words.size() == 2 || words.size() == 3) && words[0] == "assault") {
			// What a blow on that actor, our player's or the second one's, has the engine book, without the blow (for the lanes).
			const auto id = FormsCommand::ParseHex(words[1]);
			const auto npc = id ? RE::TESForm::LookupByID<RE::Actor>(*id) : nullptr;
			const auto by = words.size() == 3 ? FormsCommand::ParseHex(words[2]) : std::optional<std::uint32_t>{ player->GetFormID() };
			const auto attacker = by ? RE::TESForm::LookupByID<RE::Actor>(*by) : nullptr;
			if (!npc || !npc->Is3DLoaded() || npc->IsDead() || !attacker || !attacker->Is3DLoaded()) {
				return "error: usage: crime assault <hex id of an actor loaded here> [<the attacker's: our player's if none>]";
			}
			const auto values = npc->AsActorValueOwner();
			static REL::Relocation<AssaultFn> alarm{ REL::RelocationID(36430, 37425) };  // +682ED0; SE +5DE870
			alarm(npc, attacker, false, values ? static_cast<std::int32_t>(values->GetActorValue(RE::ActorValue::kAggression)) : 0);
			return std::format("assaulted={:08X} spared={}", npc->GetFormID(), spared.load(std::memory_order_relaxed));
		}
		if (!words.empty()) {
			const auto id = FormsCommand::ParseHex(words[0]);
			const auto npc = id ? RE::TESForm::LookupByID<RE::Actor>(*id) : nullptr;
			if (!npc || words.size() != 1) {
				return "error: usage: crime [hex id of an NPC loaded here | assault <hex id>]";
			}
			const auto facts = Read(npc, player, true);
			return std::format("ref={:08X} base={:08X} copy={} why={} held={} saw={} warns={} sees={} guard={} wanted={} scene={} dist={:.0f} hostile={} angry={} wronged={} byNature={} oursAlone={}", npc->GetFormID(), npc->GetActorBase() ? npc->GetActorBase()->GetFormID() : 0,
				NpcSync::OthersCopy(npc) ? 1 : 0, CrimeRules::WhyName(CrimeRules::Judge(facts)), CrimeRules::WhyName(concerns.Of(npc->GetFormID(), now)), facts.saw ? 1 : 0,
				facts.warns ? 1 : 0, facts.sees ? 1 : 0, facts.guard ? 1 : 0, facts.wanted ? 1 : 0, facts.staged ? 1 : 0, facts.distance, npc->IsHostileToActor(player) ? 1 : 0, npc->IsAngryWithPlayer() ? 1 : 0,
				CrimeRules::Wronged(SignsOf(npc, player)) ? 1 : 0, HostileByNature(npc, player) ? 1 : 0, OursAlone(npc) ? 1 : 0);
		}
		std::uint64_t total = 0;
		std::string   holds;
		for (const auto& [id, gold] : Bounties()) {
			total += gold;
			holds += std::format("{}{:08X}:{}", holds.empty() ? "" : ",", id, gold);
		}
		// The engine's lists walked, for this reply alone (see Knows): a crime taken off them just then could spoil it.
		std::size_t crimes = 0;
		std::size_t reported = 0;
		std::size_t any = 0;  // whoever's
		std::string list;
		if (const auto lists = RE::ProcessLists::GetSingleton()) {
			for (const auto& kind : lists->globalCrimes) {
				if (!kind) {
					continue;
				}
				for (const auto crime : *kind) {
					any += crime != nullptr;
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
		return std::format("bounty={} holds={} crimes={} any={} reported={} list={} trespassing={} jail={:08X} sentence={} eyed={} concerned={} who={} said={} heard={} spared={} last={}", total,
			holds.empty() ? "-" : holds, crimes, any, reported, list.empty() ? "-" : list, player->IsTrespassing() ? 1 : 0, Jail(player), player->GetPlayerRuntimeData().jailSentence, eyed, concerned,
			who.empty() ? "-" : who, said, heard, spared.load(std::memory_order_relaxed), lastHeard.empty() ? "-" : lastHeard);
	}
}
