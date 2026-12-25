#include "game/Sneaking.h"

#include "DevLine.h"
#include "game/CallHook.h"
#include "game/NpcSync.h"
#include "game/RemotePlayers.h"
#include "game/SneakRules.h"
#include "net/FormsCommand.h"

#include <atomic>
#include <bit>
#include <format>
#include <map>

namespace Sneaking
{
	namespace
	{
		using Clock = SneakRules::Clock;
		using EntryPoint = RE::BGSEntryPoint::ENTRY_POINT;

		std::uint32_t                                ourId = 0;  // 0: not in a session's world
		SneakRules::SelfTeller                       teller;
		std::optional<Protocol::SneakSelf>           ours;  // as last read
		std::map<std::uint32_t, Protocol::SneakSelf> theirs;
		SneakRules::Watch                            watch;
		SneakRules::Cost                             cost;
		SneakRules::Words                            words;
		Clock::time_point                            nextLook{};
		std::uint64_t                                selvesSaid = 0;
		std::uint64_t                                selvesHeard = 0;
		std::uint64_t                                sightsSaid = 0;
		std::uint64_t                                sightsHeard = 0;

		// Read by the hooks, on the engine's threads.
		SneakRules::Friends        friends;
		SneakRules::Sights         sights;
		std::atomic<bool>          anyFriend{ false };
		std::atomic<std::uint64_t> reckoned{ 0 };   // the formula given a friend's numbers
		std::atomic<std::uint64_t> lit{ 0 };        // ... and their light
		std::atomic<std::uint64_t> attacks{ 0 };    // our sneak attack told a runner's word
		std::atomic<std::uint64_t> eyes{ 0 };       // the eye likewise

		// ---- an NPC's detection of a friend's stand-in ----

		// The game works detection out in one job of each frame's list (+7C5220, ID 42742; SE +719990, ID 41659; started
		// from +6E52B0), on any of its job threads: for each asked pair +6A33B0 (ID 37774; SE +5FD870,
		// ID 36758) reads the two actors and gives what it read to the formula (+41CD90, ID 26365; SE +3BC410, ID 25812). So the formula's call is where a friend's numbers
		// go in, and the call for the light on the target (+6FF470, ID 39509; SE +659CF0, ID 38499) where their light does.
		// What the formula takes after the two skills lies on the stack, eight bytes each, and is passed on as it lies.
		using Raw = std::uint64_t;
		using FormulaFn = int (*)(RE::Actor*, RE::Actor*, float, float, Raw, Raw, Raw, Raw, Raw, Raw, Raw, Raw, Raw, Raw, Raw, Raw, Raw, Raw, Raw, Raw, Raw,
			Raw, Raw, Raw, Raw);
		FormulaFn nextFormula = nullptr;

		[[nodiscard]] Raw   Put(float a_v) { return std::bit_cast<std::uint32_t>(a_v); }
		[[nodiscard]] Raw   Put(int a_v) { return std::bit_cast<std::uint32_t>(a_v); }
		[[nodiscard]] float AsFloat(Raw a_v) { return std::bit_cast<float>(static_cast<std::uint32_t>(a_v)); }
		[[nodiscard]] int   AsInt(Raw a_v) { return std::bit_cast<int>(static_cast<std::uint32_t>(a_v)); }
		[[nodiscard]] bool  AsBool(Raw a_v) { return (a_v & 0xFF) != 0; }

		int FormulaCall(RE::Actor* a_observer, RE::Actor* a_target, float a_observerSkill, float a_skill, Raw a_size, Raw a_sight, Raw a_inView, Raw a_distance,
			Raw a_light, Raw a_blind, Raw a_unseen, Raw a_weight, Raw a_moving, Raw a_sneaking, Raw a_noise, Raw a_running, Raw a_asleep, Raw a_fighting,
			Raw a_sound, Raw a_outside, Raw a_busy, Raw a_alert, Raw a_outSound, Raw a_outSight, Raw a_outSkill)
		{
			if (a_target && anyFriend.load(std::memory_order_acquire)) {
				if (const auto self = friends.Of(a_target->GetFormID())) {
					const auto now = SneakRules::Theirs(*self, { .skill = a_skill,
																  .light = AsInt(a_light),
																  .blind = AsInt(a_blind),
																  .unseen = AsBool(a_unseen),
																  .weight = AsFloat(a_weight),
																  .moving = AsBool(a_moving),
																  .sneaking = AsBool(a_sneaking),
																  .noise = AsFloat(a_noise),
																  .running = AsBool(a_running) });
					a_skill = now.skill;
					a_light = Put(now.light);
					a_blind = Put(now.blind);
					a_unseen = now.unseen ? 1 : 0;
					a_weight = Put(now.weight);
					a_moving = now.moving ? 1 : 0;
					a_noise = Put(now.noise);
					a_running = now.running ? 1 : 0;
					reckoned.fetch_add(1, std::memory_order_relaxed);
				}
			}
			return nextFormula(a_observer, a_target, a_observerSkill, a_skill, a_size, a_sight, a_inView, a_distance, a_light, a_blind, a_unseen, a_weight, a_moving,
				a_sneaking, a_noise, a_running, a_asleep, a_fighting, a_sound, a_outside, a_busy, a_alert, a_outSound, a_outSight, a_outSkill);
		}

		using LightFn = float (*)(RE::AIProcess*);
		LightFn nextLight = nullptr;
		float   LightCall(RE::AIProcess* a_process)
		{
			if (anyFriend.load(std::memory_order_acquire)) {
				if (const auto self = friends.OfProcess(a_process)) {
					lit.fetch_add(1, std::memory_order_relaxed);
					return self->light;
				}
			}
			return nextLight(a_process);
		}

		// ---- our player's sneak attack on a copy, and the eye ----

		// A hit's sneak attack bonus (+7F17C0, ID 44016; SE +7442F0, ID 42844) is given to the player at the keyboard alone, and
		// twice asks whether the target has noticed them (+6A2520, ID 37764; SE +5FC9A0, ID 36748; no more than 0: hidden).
		using LevelFn = int (*)(RE::Actor*, RE::Actor*, std::int32_t);
		LevelFn nextLevel = nullptr;
		int     SneakAttackCall(RE::Actor* a_target, RE::Actor* a_attacker, std::int32_t a_priority)
		{
			const auto own = nextLevel(a_target, a_attacker, a_priority);
			if (!a_target || !a_attacker || !a_attacker->IsPlayerRef()) {
				return own;
			}
			const auto word = sights.Of(a_target->GetFormID());
			if (word) {
				attacks.fetch_add(1, std::memory_order_relaxed);
			}
			return SneakRules::ForSneakAttack(own, word);
		}

		// The eye asks each NPC near for its whole answer (+786350, ID 41408; SE +6DE9A0, ID 40394, through +6A2300, ID 37758; SE
		// +5FC770, ID 36742), of which it reads the level at +10 and whether they are in its sight at +15. It is given a copy
		// of that answer with the level changed, never the engine's own.
		using StateFn = std::byte* (*)(RE::Actor*, RE::Actor*, std::int32_t);
		constexpr std::size_t STATE_SIZE = 0x48;
		constexpr std::size_t STATE_LEVEL = 0x10;
		StateFn               nextState = nullptr;
		std::byte*            EyeCall(RE::Actor* a_npc, RE::Actor* a_other, std::int32_t a_priority)
		{
			const auto own = nextState(a_npc, a_other, a_priority);
			if (!own || !a_npc || !a_other || !a_other->IsPlayerRef()) {
				return own;
			}
			const auto word = sights.Of(a_npc->GetFormID());
			if (!word) {
				return own;
			}
			int level = 0;
			std::memcpy(&level, own + STATE_LEVEL, sizeof(level));
			const auto shown = SneakRules::ForEye(level, word);
			if (shown == level) {
				return own;
			}
			eyes.fetch_add(1, std::memory_order_relaxed);
			alignas(8) thread_local std::byte changed[STATE_SIZE];
			std::memcpy(changed, own, sizeof(changed));
			std::memcpy(changed + STATE_LEVEL, &shown, sizeof(shown));
			return changed;
		}

		struct In
		{
			std::uint64_t se, ae;          // the function's ids
			std::size_t   seSize, aeSize;  // and its length

			[[nodiscard]] std::uintptr_t Address() const { return REL::RelocationID(se, ae).address(); }  // the detection +6A33B0, SE +5FD870; the others above
			[[nodiscard]] std::size_t    Size() const { return REL::Module::IsSE() ? seSize : aeSize; }
		};
		constexpr In DETECTION{ 36758, 37774, 2797, 3180 };
		constexpr In SNEAK_ATTACK{ 42844, 44016, 1160, 1273 };
		constexpr In EYE{ 40394, 41408, 345, 348 };

		std::vector<CallHook::Site> Find(const In& a_in, std::uintptr_t a_called, std::size_t a_wanted, std::string_view a_what)
		{
			return CallHook::Find(a_in.Address(), a_in.Size(), a_called, a_wanted, "Sneaking", a_what);
		}

		// ---- our player ----

		float Setting(const char* a_name, float a_else)
		{
			const auto settings = RE::GameSettingCollection::GetSingleton();
			const auto setting = settings ? settings->GetSetting(a_name) : nullptr;
			return setting ? setting->GetFloat() : a_else;
		}

		// What the detection would read of our player, its perks reckoned in here. The engine asks those of the observer too;
		// no entry of the base game and its add-ons at these four points looks at the observer, and one of a mod that does is
		// asked of our player.
		std::optional<Protocol::SneakSelf> ReadOurs()
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto values = player ? player->AsActorValueOwner() : nullptr;
			const auto process = player ? player->GetActorRuntimeData().currentProcess : nullptr;
			if (!values || !process || !process->high || !player->Is3DLoaded()) {
				return std::nullopt;
			}
			const auto perks = [&](EntryPoint a_point, float a_value) {
				RE::Actor* const observer = player;
				RE::BGSEntryPoint::HandleEntryPoint(a_point, player, observer, &a_value);
				return a_value;
			};
			using SneakRules::Sound;
			Protocol::SneakSelf self;
			// The player's skill counts by two settings of its own (+41CD90), a stand-in's not: so it is reckoned here.
			self.skill = Sound(perks(EntryPoint::kModDetectionSneakSkill,
								   Setting("fPlayerDetectionSneakBase", 0.0f) + Setting("fPlayerDetectionSneakMult", 1.0f) * values->GetClampedActorValue(RE::ActorValue::kSneak)),
				0.0f);
			self.noise = Sound(values->GetActorValue(RE::ActorValue::kMovementNoiseMult), 1.0f);
			self.weight = Sound(player->GetEquippedWeight(), 0.0f);
			self.light = Sound(process->high->lightLevel, 0.0f);
			// What perks add to a number and what they take it times, from two numbers.
			self.lightPlus = Sound(perks(EntryPoint::kModDetectionLight, 0.0f), 0.0f);
			self.lightTimes = Sound((perks(EntryPoint::kModDetectionLight, 100.0f) - self.lightPlus) / 100.0f, 1.0f);
			self.moving = Sound(perks(EntryPoint::kModDetectionMovement, 1.0f), 1.0f);
			float lightFoot = 0.0f;
			RE::BGSEntryPoint::HandleEntryPoint(EntryPoint::kIgnoreRunningDuringDetection, player, &lightFoot);
			// As the engine has it of our player, whose controller moves them. In a paused game it keeps the last speed.
			const auto ui = RE::UI::GetSingleton();
			const bool moves = !(ui && ui->GameIsPaused()) && player->IsMoving();
			// engine-direct: no quest: Actor::IsRunning is the engine's own function, the detection's question, +6742A0; SE +5D1190
			self.flags = static_cast<std::uint8_t>((moves ? Protocol::SneakSelf::kMoving : 0) | (moves && player->IsRunning() ? Protocol::SneakSelf::kRunning : 0) |
												   (values->GetActorValue(RE::ActorValue::kInvisibility) > 0.0f ? Protocol::SneakSelf::kUnseen : 0) |
												   (lightFoot != 0.0f ? Protocol::SneakSelf::kLightFoot : 0));
			return self;
		}

		std::string Say(const Protocol::SneakSelf& a_self)
		{
			return std::format("skill={:.1f} noise={:.2f} weight={:.1f} light={:.0f} lightPerks=x{:.2f}{:+.1f} seenMoving=x{:.2f} unseen={} lightFoot={} moving={} running={}", a_self.skill, a_self.noise,
				a_self.weight, a_self.light, a_self.lightTimes, a_self.lightPlus, a_self.moving, (a_self.flags & Protocol::SneakSelf::kUnseen) != 0 ? 1 : 0,
				(a_self.flags & Protocol::SneakSelf::kLightFoot) != 0 ? 1 : 0, (a_self.flags & Protocol::SneakSelf::kMoving) != 0 ? 1 : 0,
				(a_self.flags & Protocol::SneakSelf::kRunning) != 0 ? 1 : 0);
		}

		// ---- each frame ----

		void ShowFriends(const std::vector<std::pair<std::uint32_t, RE::NiPointer<RE::Actor>>>& a_standIns)
		{
			std::vector<SneakRules::Friends::Entry> entries;
			for (const auto& [player, actor] : a_standIns) {
				const auto it = theirs.find(player);
				if (actor && it != theirs.end() && entries.size() < SneakRules::Friends::MOST) {
					entries.push_back({ actor->GetFormID(), actor->GetActorRuntimeData().currentProcess,
						SneakRules::WhileComing(it->second, RemotePlayers::GoesOn(player)) });
				}
			}
			friends.Assign(entries);
			anyFriend.store(!entries.empty(), std::memory_order_release);
		}

		void ShowWords(Clock::time_point a_now)
		{
			std::vector<std::pair<std::uint32_t, std::int8_t>> ready;
			const auto                                         us = RE::PlayerCharacter::GetSingleton();
			const bool                                         sneaking = us && us->IsSneaking();
			for (const auto& [key, level] : words.Live(a_now, sneaking, [](const Protocol::NpcKey& a_key) { return NpcSync::RunnerOf(a_key); })) {
				if (const auto actor = NpcSync::ActorOf(key); actor && NpcSync::OthersCopy(actor.get())) {
					ready.emplace_back(actor->GetFormID(), level);
				}
			}
			sights.Assign(ready);
		}

		// Our NPCs, asked what they have noticed of each friend who sneaks. The asking has the engine work it out, too, for an
		// NPC that has no reason of its own to look.
		void LookForFriends(const std::vector<std::pair<std::uint32_t, RE::NiPointer<RE::Actor>>>& a_standIns, Clock::time_point a_now, const SendFn& a_send)
		{
			std::vector<std::pair<Protocol::NpcKey, RE::NiPointer<RE::Actor>>> run;
			bool                                                                 listed = false;
			std::size_t                                                          asked = 0;
			const auto                                                           began = Clock::now();
			for (const auto& [player, standIn] : a_standIns) {
				if (!standIn || standIn->IsDead() || !standIn->Is3DLoaded() || !standIn->IsSneaking()) {
					watch.Stood(player);
					continue;
				}
				if (!listed) {
					run = NpcSync::RunActors();
					listed = true;
				}
				Protocol::SneakSeen msg{ .player = player };
				const auto          flush = [&] {
                    sightsSaid += msg.npcs.size();
                    a_send(Protocol::Encode(msg), true);
                    msg.npcs.clear();
				};
				for (const auto& [key, npc] : run) {
					if (!npc || npc->IsDead() || !npc->Is3DLoaded()) {
						continue;
					}
					++asked;
					if (const auto level = watch.Look(player, key, npc->RequestDetectionLevel(standIn.get()), a_now)) {
						msg.npcs.push_back({ key, *level });
						if (msg.npcs.size() == Protocol::MAX_SNEAK_SEEN) {
							flush();
						}
					}
				}
				if (!msg.npcs.empty()) {
					flush();
				}
			}
			watch.Forget(a_now);
			if (const auto told = cost.Took(asked, std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - began))) {
				logs::info("Sneaking: asking what our NPCs noticed of friends takes {} us a look, {} at most, for up to {} questions, four looks a second", told->average.count(),
					told->longest.count(), told->most);
			}
		}
	}

	void Install()
	{
		// Both of the detection's calls, or neither: a friend's skill in the light of a stand-in would be half an answer.
		const auto formula = Find(DETECTION, REL::RelocationID(25812, 26365).address(), 1, "the detection's formula");  // +41CD90; SE +3BC410
		const auto light = Find(DETECTION, REL::RelocationID(38499, 39509).address(), 1, "the detection's light");  // +6FF470; SE +659CF0
		if (formula.size() == 1 && light.size() == 1 && formula[0].at != light[0].at) {
			CallHook::Write(formula[0], &FormulaCall, nextFormula);
			CallHook::Write(light[0], &LightCall, nextLight);
			logs::info("Sneaking: hooked the detection");
		} else {
			logs::warn("Sneaking: NPCs of this game notice a friend by their stand-in's own sneaking");
		}
		const auto level = REL::RelocationID(36748, 37764).address();  // +6A2520; SE +5FC9A0
		if (const auto asks = Find(SNEAK_ATTACK, level, 2, "the sneak attack"); asks.size() == 2 && asks[0].target == asks[1].target) {
			for (const auto& site : asks) {
				CallHook::Write(site, &SneakAttackCall, nextLevel);
			}
			logs::info("Sneaking: hooked the sneak attack");
		} else {
			logs::warn("Sneaking: a sneak attack on a copy goes by what the copy noticed");
		}
		const auto state = REL::RelocationID(36742, 37758).address();  // +6A2300; SE +5FC770
		if (const auto eye = Find(EYE, state, 1, "the sneak eye"); eye.size() == 1) {
			CallHook::Write(eye[0], &EyeCall, nextState);
			logs::info("Sneaking: hooked the sneak eye");
		} else {
			logs::warn("Sneaking: the sneak eye goes by what copies noticed");
		}
	}

	void Started(std::uint32_t a_ourId)
	{
		Clear();
		ourId = a_ourId;
	}

	void Clear()
	{
		ourId = 0;
		teller.Clear();
		ours.reset();
		theirs.clear();
		watch.Clear();
		words.Clear();
		friends.Assign({});
		anyFriend.store(false, std::memory_order_release);
		sights.Assign({});
	}

	void Frame(const SendFn& a_send)
	{
		if (ourId == 0 || !a_send) {
			return;
		}
		const auto now = Clock::now();
		if (teller.Due(now)) {
			if (const auto self = ReadOurs()) {
				ours = self;
				if (teller.Say(*self)) {
					++selvesSaid;
					a_send(Protocol::Encode(*self), true);
				}
			}
		}
		const auto standIns = RemotePlayers::StandIns();
		ShowFriends(standIns);  // each frame: a stand-in made anew has another form and process
		ShowWords(now);         // each frame: an NPC that changed hands has no word at once
		if (now >= nextLook) {
			nextLook = now + SneakRules::LOOK_EVERY;
			LookForFriends(standIns, now, a_send);
			std::erase_if(theirs, [](const auto& a_entry) { return RemotePlayers::NameOf(a_entry.first).empty(); });
		}
	}

	void Heard(const Protocol::SneakSelf& a_msg)
	{
		if (ourId == 0 || a_msg.player == 0 || a_msg.player == ourId) {
			return;
		}
		++selvesHeard;
		if (theirs.insert_or_assign(a_msg.player, a_msg).second) {
			logs::info("Sneaking: player {} is noticed by their own: {}", a_msg.player, Say(a_msg));
		}
	}

	void Heard(const Protocol::SneakSeen& a_msg)
	{
		if (ourId == 0 || a_msg.player == 0 || a_msg.player == ourId) {
			return;
		}
		sightsHeard += a_msg.npcs.size();
		words.Heard(a_msg, Clock::now());
	}

	std::string Command(std::string_view a_args)
	{
		const auto args = DevLine::Words(a_args);
		if (!args.empty() && args[0] == "look") {
			const auto id = args.size() == 2 ? FormsCommand::ParseHex(args[1]) : std::nullopt;
			const auto npc = id ? RE::TESForm::LookupByID<RE::Actor>(*id) : nullptr;
			const auto player = RE::PlayerCharacter::GetSingleton();
			if (!npc || npc->IsPlayerRef() || !player) {
				return "usage: sneak look <local id of an NPC>";
			}
			const auto word = sights.Of(npc->GetFormID());
			auto       out = std::format("npc={:08X} us={} word={}", npc->GetFormID(), npc->RequestDetectionLevel(player), word ? std::to_string(*word) : "none");
			for (const auto& [friendId, standIn] : RemotePlayers::StandIns()) {
				if (standIn) {
					out += std::format(" player{}={}", friendId, npc->RequestDetectionLevel(standIn.get()));
				}
			}
			return out;
		}
		auto out = std::format("ours=({}) said={} heard={} sightsSaid={} sightsHeard={} watched={} reckoned={} lit={} attacks={} eyes={}", ours ? Say(*ours) : "none", selvesSaid,
			selvesHeard, sightsSaid, sightsHeard, watch.Size(), reckoned.load(), lit.load(), attacks.load(), eyes.load());
		for (const auto& [player, self] : theirs) {
			out += std::format(" | player={} {}", player, Say(self));
		}
		return out;
	}
}
