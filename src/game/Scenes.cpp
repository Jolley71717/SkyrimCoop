#include "game/Scenes.h"

#include "game/CallHook.h"
#include "game/NpcSync.h"
#include "game/PexRead.h"
#include "game/QuestFlags.h"
#include "game/QuestSync.h"
#include "game/SceneRules.h"
#include "game/WorldObjects.h"

#include <atomic>
#include <cstring>
#include <format>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>

#undef GetObject  // Windows' macro; a script variable's member is meant

namespace Scenes
{
	namespace
	{
		using SceneRules::Clock;
		using SceneRules::Lead;
		using Key = Protocol::NpcKey;
		using What = Protocol::SceneWhat;
		using namespace std::chrono_literals;

		constexpr auto LOOK_EVERY = 250ms;
		// A look later than this after the last counts this much of a scene's standing still: a load, a stall, a menu.
		constexpr Clock::duration LONGEST_LOOK = 1s;

		// The engine's own bits of a step (BGSSceneAction +14): it has begun, it is done (+3A97A0; SE the same class, +34D430).
		constexpr std::uint8_t BEGUN = 1 << 0;
		constexpr std::uint8_t DONE = 1 << 1;

		struct Playing
		{
			SceneRules::Play  play;
			SceneBook::Place  at;
			Clock::duration   stood{ 0 };  // in this phase, of play
			Clock::time_point nextSay{};
			std::uint32_t     leader = 0;
			std::vector<Key>  given;
			std::uint32_t     marked = 0;  // steps of copies counted done
		};
		std::uint32_t                          ourId = 0;
		bool                                   active = false;
		Clock::time_point                      nextLook{};
		Clock::time_point                      lastLook{};
		std::map<RE::FormID, Playing>          playing;
		std::map<RE::FormID, std::uint32_t>    rounds;
		SceneRules::Elsewhere                  elsewhere;

		// Whether a fragment of a scene moves a quest on: read from its scripts' files once, on the reading thread.
		struct Moves
		{
			std::mutex                     lock;
			std::map<RE::FormID, bool>     known;   // under lock
		};
		const auto             moves = std::make_shared<Moves>();
		std::set<RE::FormID>   asked;
		struct Counts
		{
			std::uint64_t led = 0, followed = 0, waited = 0, lost = 0, marked = 0, markedLocked = 0, cut = 0, letGo = 0;
		};
		Counts counts;

		// The scenes the engine ended by itself since we last looked, and how (SceneRules::Ending). The phase update may come from an
		// actor's update too (+679D50,
		// SE +5D6840).
		std::atomic<bool>                     seesEnds{ false };
		std::mutex                            endsLock;
		std::map<RE::FormID, SceneRules::End> ends;  // under endsLock
		using StopFn = std::uintptr_t (*)(RE::BGSScene*, bool);
		StopFn stop = nullptr;
		std::uintptr_t RanOut(RE::BGSScene* a_scene, bool a_now)
		{
			if (a_scene) {
				std::uint8_t closing = 0;
				std::memcpy(&closing, &a_scene->isShuttingDown, sizeof(closing));  // +B4, as it is before the call: any value, no bool's alone
				std::scoped_lock l{ endsLock };
				auto&            end = ends[a_scene->GetFormID()];
				end = SceneRules::Ending(end, closing);
			}
			return stop(a_scene, a_now);
		}
		// Phases the rules let end without their own condition (SceneRules::NeverSits), a scene's one at a time. As the engine ends one that
		// has none: once its steps are done (a_stepsDone), and its fragment is run, which sets the stage. Asked for each playing scene at each
		// of its updates, so the scene's condition is out of the way for the length of that one call and put back. No lock is held over the
		// call: it tells the phase's end to every listener at once (+3AE2B0), another plugin's too, and what those do isn't ours to know.
		std::mutex                          letGoLock;
		std::map<RE::FormID, std::uint32_t> letGo;  // under letGoLock
		std::map<RE::BGSScenePhase*, SceneRules::OutOfTheWay<RE::TESConditionItem>> hidden;  // under letGoLock: who is in the call now
		std::atomic<bool>                   anyLetGo{ false };
		using PhaseEndFn = bool (*)(RE::BGSScenePhase*, RE::BGSScene*, std::uint32_t, bool);
		PhaseEndFn phaseEnd = nullptr;
		bool       PhaseEnds(RE::BGSScenePhase* a_phase, RE::BGSScene* a_scene, std::uint32_t a_index, bool a_stepsDone)
		{
			if (!anyLetGo || !a_phase || !a_scene) {
				return phaseEnd(a_phase, a_scene, a_index, a_stepsDone);
			}
			bool theirs = false;  // the engine's to judge, as ever
			{
				std::scoped_lock l{ letGoLock };
				const auto       it = letGo.find(a_scene->GetFormID());
				if (it == letGo.end() || it->second != a_index) {
					theirs = true;
				} else {
					hidden[a_phase].Take(a_phase->completionConditions.head);
				}
			}
			const bool ends = phaseEnd(a_phase, a_scene, a_index, a_stepsDone);
			if (!theirs) {
				std::scoped_lock l{ letGoLock };
				if (const auto it = hidden.find(a_phase); it != hidden.end() && it->second.Back(a_phase->completionConditions.head)) {
					hidden.erase(it);
				}
			}
			return ends;
		}

		SceneRules::End TakeEnd(RE::FormID a_scene)
		{
			std::scoped_lock l{ endsLock };
			const auto       it = ends.find(a_scene);
			const auto       out = it != ends.end() ? it->second : SceneRules::End::kNotSeen;
			ends.erase(a_scene);
			return out;
		}

		// The scripts on a scene: those bound to it now, else those its record carries, as the engine keeps them until it plays
		// (Beasts.cpp, BoundScript).
		std::vector<std::string> ScriptsOf(const RE::BGSScene* a_scene)
		{
			std::vector<std::string> out;
			const auto               vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			const auto               handles = vm ? vm->GetObjectHandlePolicy() : nullptr;
			const auto               handle = handles ? handles->GetHandleForObject(static_cast<RE::VMTypeID>(RE::BGSScene::FORMTYPE), a_scene) : 0;
			if (!handles || handle == handles->EmptyHandle()) {
				return out;
			}
			RE::BSSpinLockGuard guard{ vm->attachedScriptsLock };
			if (const auto it = vm->attachedScripts.find(handle); it != vm->attachedScripts.end()) {
				for (const auto& script : it->second) {
					const auto object = script.get();
					const auto type = object ? object->GetTypeInfo() : nullptr;
					if (type && type->GetName()) {
						out.emplace_back(type->GetName());
					}
				}
			}
			return out;
		}

		// Whether a phase of a_quest's scenes waits for a step of a_scene (IsSceneActionComplete).
		bool WaitedFor(const RE::TESQuest* a_quest, const RE::BGSScene* a_scene)
		{
			const auto asks = [&](const RE::TESCondition& a_condition) {
				for (auto item = a_condition.head; item; item = item->next) {
					if (item->data.functionData.function == RE::FUNCTION_DATA::FunctionID::kIsSceneActionComplete && item->data.functionData.params[0] == a_scene) {
						return true;
					}
				}
				return false;
			};
			return std::ranges::any_of(a_quest->scenes, [&](const RE::BGSScene* a_other) {
				return a_other && std::ranges::any_of(a_other->phases, [&](const RE::BGSScenePhase* a_phase) {
					return a_phase && (asks(a_phase->startConditions) || asks(a_phase->completionConditions));
				});
			});
		}

		bool Matters(const RE::BGSScene* a_scene)
		{
			const auto       quest = a_scene->parentQuest;
			SceneRules::Look look;
			look.questShared = QuestFlags::Runs(*quest) && QuestSync::SharesQuest(quest->GetFormID());
			look.walks = std::ranges::any_of(a_scene->actions, [](const RE::BGSSceneAction* a_step) { return a_step && a_step->GetType() == RE::BGSSceneAction::Type::kPackage; });
			if (!look.questShared || !look.walks) {
				return false;
			}
			const auto id = a_scene->GetFormID();
			if (asked.insert(id).second) {
				auto scripts = ScriptsOf(a_scene);
				if (scripts.empty()) {
					asked.erase(id);  // not bound yet, or it has none: looked at again
				} else {
					WorldObjects::ReadScripts(std::move(scripts), [id, of = moves](const std::string&, const PexRead::Script* a_script, double) {
						const bool       on = a_script && SceneRules::MovesOn(*a_script);
						std::scoped_lock l{ of->lock };
						of->known[id] = of->known[id] || on;
					});
				}
			}
			{
				std::scoped_lock l{ moves->lock };
				const auto       it = moves->known.find(id);
				look.movesOn = it != moves->known.end() && it->second;
			}
			look.waitedFor = !look.movesOn && WaitedFor(quest, a_scene);
			return SceneRules::Matters(look);
		}

		std::vector<Key> CastOf(const RE::BGSScene* a_scene)
		{
			std::vector<Key> out;
			for (const auto alias : a_scene->actors) {
				const auto ref = a_scene->parentQuest->GetAliasedRef(alias).get();
				const auto actor = ref ? ref->As<RE::Actor>() : nullptr;
				const auto key = actor ? NpcSync::KeyOf(actor) : std::nullopt;  // none: a player, or nobody the session has
				if (key && SceneRules::AsksFor({ .player = actor->IsPlayerRef(), .here = NpcSync::DrawnHere(actor), .dead = actor->IsDead(),
							   .friendsSpawn = key->IsSpawn() && key->spawner != ourId })) {
					out.push_back(*key);
				}
			}
			return out;
		}

		// The steps of copies the rules count done here: marked by the engine's own function for it (slot 0x11: a package's sets
		// the done mark and nothing else, +3AC2B0, ID 24245; SE +34D430, ID 23793).
		void MarkSteps(const RE::BGSScene* a_scene, Playing& a_playing, bool a_locked)
		{
			for (const auto step : a_scene->actions) {
				if (!step || (step->unk14 & BEGUN) == 0) {
					continue;
				}
				SceneRules::Step here{ .package = step->GetType() == RE::BGSSceneAction::Type::kPackage,
					.done = (step->unk14 & DONE) != 0,
					.firstPhase = step->startPhase,
					.lastPhase = step->endPhase,
					.stood = a_playing.stood,
					.locked = a_locked };
				if (!here.package || here.done) {
					continue;
				}
				const auto ref = a_scene->parentQuest->GetAliasedRef(step->actorID).get();
				const auto actor = ref ? ref->As<RE::Actor>() : nullptr;
				if (!actor || actor->IsPlayerRef()) {
					continue;
				}
				const auto key = NpcSync::KeyOf(actor).value_or(Key{ actor->GetFormID(), 0 });
				const auto runner = NpcSync::RunnerOf(key);
				SceneRules::RunBy(here, runner, ourId, NpcSync::DrawnHere(actor));
				if (!SceneRules::Completes(here, a_playing.at.phase, a_playing.play)) {
					continue;
				}
				step->Unk_11();
				++a_playing.marked;
				++counts.marked;
				const bool past = a_playing.play.Past(here.lastPhase);
				counts.markedLocked += !past && a_locked ? 1 : 0;
				logs::info("Scenes: {:08X}, phase {}: the step of {:08X} (phases {} to {}), run by player {}, counts as done here: {}", a_scene->GetFormID(), a_playing.at.phase,
					actor->GetFormID(), here.firstPhase, here.lastPhase, runner, past ? "the game that leads is past it" : "nobody has said more for too long");
			}
		}

		// Whom the phase a scene is in waits to see seated, if it waits for that.
		SceneRules::Seat SeatOf(const RE::BGSScene* a_scene, std::uint32_t a_phase)
		{
			SceneRules::Seat out;
			const auto       phase = a_phase < a_scene->phases.size() ? a_scene->phases[a_phase] : nullptr;
			const auto       item = [&]() -> const RE::TESConditionItem* {
				if (!phase) {
					return nullptr;
				}
				std::scoped_lock l{ letGoLock };  // it may be out of the way just now
				const auto       it = hidden.find(phase);
				return it != hidden.end() ? it->second.Kept() : phase->completionConditions.head;
			}();
			if (!item || item->data.functionData.function != RE::FUNCTION_DATA::FunctionID::kGetSitting) {
				return out;
			}
			out.only = !item->next;
			out.atLeast = item->data.flags.opCode == RE::CONDITION_ITEM_DATA::OpCode::kGreaterThanOrEqualTo;
			out.state = item->data.flags.global ? 0.0f : item->data.comparisonValue.f;
			if (item->data.object.get() == RE::CONDITIONITEMOBJECT::kQuestAlias) {
				const auto ref = a_scene->parentQuest->GetAliasedRef(item->data.dataID).get();
				const auto actor = ref ? ref->As<RE::Actor>() : nullptr;
				out.ofCast = actor && !actor->IsPlayerRef();
				out.dead = actor && actor->IsDead();
			}
			return out;
		}

		void LetGo(const RE::BGSScene* a_scene, const Playing& a_playing)
		{
			const auto id = a_scene->GetFormID();
			const bool go = phaseEnd && SceneRules::NeverSits(SeatOf(a_scene, a_playing.at.phase), a_playing.stood);
			std::scoped_lock l{ letGoLock };
			const auto       it = letGo.find(id);
			if (!go) {
				if (it != letGo.end()) {
					letGo.erase(it);
				}
			} else if (it == letGo.end() || it->second != a_playing.at.phase) {
				letGo[id] = a_playing.at.phase;
				++counts.letGo;
				logs::info("Scenes: {:08X}, phase {}: waits to see somebody seated who is dead here: goes on without", id, a_playing.at.phase);
			}
			anyLetGo = !letGo.empty();
		}

		void ForgetLetGo(std::optional<RE::FormID> a_scene = std::nullopt)
		{
			std::scoped_lock l{ letGoLock };
			if (a_scene) {
				letGo.erase(*a_scene);
			} else {
				letGo.clear();
			}
			anyLetGo = !letGo.empty();
		}

		void HoldCasts()
		{
			std::set<Key> all;
			for (const auto& [id, one] : playing) {
				if (one.play.Who() == Lead::kOurs) {
					all.insert(one.given.begin(), one.given.end());
				}
			}
			NpcSync::HoldCast(std::move(all));
		}
	}

	bool Install()
	{
		const auto update = REL::RelocationID(23669, 24126).address();  // +3A7970; SE +348490
		const auto sites = CallHook::Find(update, CallHook::SizeOf(update), REL::RelocationID(23675, 24140).address(), 1, "Scenes", "the end of a scene past its last phase");  // +3A8060; SE +348820
		// both looked for before either is written: a call of ours isn't the game's any more, and must not be taken for the other
		const auto ends = CallHook::Find(update, CallHook::SizeOf(update), REL::RelocationID(23841, 24305).address(), 1, "Scenes", "the end of a scene's phase");  // +3ADE60; SE +34EC80
		if (!sites.empty()) {
			CallHook::Write(sites.front(), &RanOut, stop);
			seesEnds = true;
		}
		if (!ends.empty()) {
			CallHook::Write(ends.front(), &PhaseEnds, phaseEnd);
		}
		return !sites.empty() && !ends.empty();
	}

	void Started(std::uint32_t a_ourId)
	{
		Clear();
		ourId = a_ourId;
		active = true;
	}

	void Clear()
	{
		active = false;
		ForgetWorld();
		rounds.clear();
		elsewhere.Clear();
	}

	bool LedElsewhere(const RE::Actor* a_actor)
	{
		return a_actor && std::ranges::any_of(elsewhere.Scenes(), [&](std::uint32_t a_id) {
			const auto scene = RE::TESForm::LookupByID<RE::BGSScene>(a_id);
			return scene && scene->parentQuest && std::ranges::any_of(scene->actors, [&](const auto a_alias) { return scene->parentQuest->GetAliasedRef(a_alias).get().get() == a_actor; });
		});
	}

	void ForgetWorld()
	{
		playing.clear();  // its row lapses at the server if we led
		ForgetLetGo();
		asked.clear();    // a quest may have other scripts bound now; what the files say stays
		NpcSync::HoldCast({});
		std::scoped_lock l{ endsLock };
		ends.clear();
	}

	void Heard(const Protocol::Scene& a_msg)
	{
		if (active) {
			elsewhere.Heard(a_msg.scene, a_msg.what);
		}
		const auto it = playing.find(a_msg.scene);
		if (!active || it == playing.end()) {
			return;  // not ours to play
		}
		auto&      one = it->second;
		const auto was = one.play.Who();
		switch (a_msg.what) {
		case What::kLeads:
			one.play.Answered(SceneBook::Answer::kLeads);
			one.given = a_msg.cast;
			one.leader = ourId;
			break;
		case What::kFollows:
			if (a_msg.player == ourId) {
				return;
			}
			one.play.Answered(SceneBook::Answer::kFollows);
			one.play.Heard({ a_msg.round, a_msg.phase }, a_msg.player);
			one.leader = a_msg.player;
			break;
		case What::kWaits:
		case What::kRefused:
			one.play.Answered(a_msg.what == What::kWaits ? SceneBook::Answer::kWaits : SceneBook::Answer::kRefused);
			one.leader = 0;
			break;
		case What::kOver:
			one.play.Ended();
			break;
		case What::kLost:
			one.play.Lost();
			one.nextSay = {};
			break;
		case What::kPlays:
			break;
		}
		if (one.play.Who() != was) {
			const auto who = one.play.Who();
			counts.led += who == Lead::kOurs ? 1 : 0;
			counts.followed += who == Lead::kTheirs ? 1 : 0;
			counts.waited += a_msg.what == What::kWaits ? 1 : 0;
			counts.lost += a_msg.what == What::kLost ? 1 : 0;
			logs::info("Scenes: {:08X} is led {}", a_msg.scene,
				who == Lead::kOurs   ? std::format("by our game, with {} of its cast", one.given.size()) :
				who == Lead::kTheirs ? std::format("by player {}'s, at phase {}", a_msg.player, a_msg.phase) :
									   std::string{ "by nobody we follow" });
		}
		HoldCasts();
	}

	void Frame(const SendFn& a_send)
	{
		const auto now = Clock::now();
		if (!active || now < nextLook) {
			return;
		}
		nextLook = now + LOOK_EVERY;
		const auto ui = RE::UI::GetSingleton();
		const auto data = RE::TESDataHandler::GetSingleton();
		if (!data || (ui && ui->GameIsPaused())) {
			return;  // our scenes stand still: said no more, so another game may lead them (SceneBook::LAPSE)
		}
		const auto step = std::min<Clock::duration>(now - lastLook, LONGEST_LOOK);
		lastLook = now;

		std::set<RE::FormID> seen;
		for (const auto quest : data->GetFormArray<RE::TESQuest>()) {
			if (!quest) {
				continue;
			}
			for (const auto scene : quest->scenes) {
				if (!scene || !scene->isPlaying || scene->currentPhaseIndex == static_cast<std::uint32_t>(-1) || scene->parentQuest != quest) {
					continue;
				}
				const auto id = scene->GetFormID();
				auto       it = playing.find(id);
				if (it == playing.end()) {
					if (!Matters(scene)) {
						continue;
					}
					TakeEnd(id);  // of a round before
					it = playing.emplace(id, Playing{ .at = { ++rounds[id], scene->currentPhaseIndex } }).first;
					logs::info("Scenes: {:08X} plays here, round {}, phase {}", id, it->second.at.round, scene->currentPhaseIndex);
				}
				seen.insert(id);
				auto&      one = it->second;
				const bool on = one.at.phase != scene->currentPhaseIndex;
				if (scene->currentPhaseIndex < one.at.phase) {  // ended and begun again since the last look
					TakeEnd(id);
					one.at.round = ++rounds[id];
					one.play = {};
				}
				one.at.phase = scene->currentPhaseIndex;
				one.stood = on ? Clock::duration{ 0 } : one.stood + step;
				if (one.play.Asks() && (on || now >= one.nextSay)) {
					if (auto cast = CastOf(scene); !cast.empty()) {  // with none of them here it is another game's to lead
						one.nextSay = now + SceneBook::SAY_EVERY;
						a_send(Protocol::Encode(Protocol::Scene{ .scene = id,
								   .quest = quest->GetFormID(),
								   .what = What::kPlays,
								   .round = static_cast<std::uint16_t>(one.at.round),
								   .phase = static_cast<std::uint16_t>(one.at.phase),
								   .cast = std::move(cast) }),
							true);
					}
				}
				const auto controls = RE::ControlMap::GetSingleton();
				MarkSteps(scene, one, controls && !controls->IsMovementControlsEnabled());
				LetGo(scene, one);
			}
		}
		for (auto it = playing.begin(); it != playing.end();) {
			if (seen.contains(it->first)) {
				++it;
				continue;
			}
			const auto word = SceneRules::WordAtEnd(seesEnds, TakeEnd(it->first));
			counts.cut += word == What::kLost ? 1 : 0;
			logs::info("Scenes: {:08X} {} here, {} step(s) of copies counted done", it->first, word == What::kLost ? "was cut off before its end" : "is over", it->second.marked);
			if (it->second.play.Who() == Lead::kOurs) {
				a_send(Protocol::Encode(Protocol::Scene{ .scene = it->first, .what = word }), true);
			}
			ForgetLetGo(it->first);
			it = playing.erase(it);
			HoldCasts();
		}
	}

	std::string Describe()
	{
		std::string out = std::format("playing={} led={} followed={} waited={} lost={} marked={} markedLocked={} cut={} letGo={}", playing.size(), counts.led, counts.followed, counts.waited, counts.lost,
			counts.marked, counts.markedLocked, counts.cut, counts.letGo);
		for (const auto& [id, one] : playing) {
			const auto who = one.play.Who();
			out += std::format(" | scene={:08X} lead={} leader={} round={} phase={} stood={} cast={} marked={}", id, who == Lead::kOurs ? "ours" : who == Lead::kTheirs ? "theirs" : "nobody",
				one.leader, one.at.round, one.at.phase, std::chrono::duration_cast<std::chrono::seconds>(one.stood).count(), one.given.size(), one.marked);
		}
		return out;
	}
}
