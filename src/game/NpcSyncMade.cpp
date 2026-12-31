#include "game/NpcSync.h"

#include "FormIds.h"
#include "game/GameThread.h"
#include "game/LootSync.h"
#include "game/MadeRules.h"
#include "game/Minds.h"
#include "game/NpcRules.h"
#include "game/NpcSyncParts.h"
#include "game/RemotePlayers.h"
#include "game/SpellRules.h"

#include <algorithm>
#include <map>
#include <mutex>
#include <set>
#include <unordered_map>
#include <vector>

// The NPCs made as the game ran (MadeRules.h, SpellRules.h), the game's side: what made one of ours and that it is said to the
// server, what a friend's game says of theirs, a friend's kept as ours, and the end of what a stand-in or a copy made here.
namespace NpcSync
{
	namespace
	{
		// Actors a stand-in or a copy made here, on their way out (SpellRules::NextMade): when their effect's dispel was
		// last tried, whether it found one, and whether a runtime one was handed to the way out.
		struct MadeEnding
		{
			std::optional<Clock::time_point> triedAt;
			bool                             dispelled = false;
			bool                             takenOut = false;
		};
		std::unordered_map<RE::FormID, MadeEnding> madeEnding;
		std::vector<Protocol::NpcMade> madeToSay;  // said with the next frame's messages
	}

	inline namespace Parts
	{
		// ---- run-time NPCs (MadeRules.h, common/MadeBook.h; docs/DESIGN.md "Run-time NPCs"; main thread) ----
		// The NPCs our game made as it ran that nobody commands, by their id: said to the server, shared as our spawn, or
		// the twin of a friend's.
		std::map<RE::FormID, OurMade> ourMade;
		// What made each made NPC of a friend's (kNpcMades), and when nobody ran it and no copy stood here since.
		std::map<Key, TheirMade> theirMade;
		// Copies we placed of a friend's made NPC, ours since its maker let go of it while it stood here (MadeRules::
		// LetGo::kAdopt): placed by this game, so taken out before every save, when it leaves our loaded world, and at the
		// session's end, as a copy is.
		std::map<RE::FormID, Adoptee> adopted;
		MadeCounts madeCounts;

		// ---- what made a run-time NPC (MadeRules.h; main thread) ----

		// The quest whose "create reference" alias holds it and that alias, and what the alias creates (none: no quest's
		// created alias holds it; a script or the engine placed it).
		struct AliasMade
		{
			RE::FormID    quest = 0;
			std::uint32_t alias = 0;
			RE::FormID    object = 0;
		};

		std::optional<AliasMade> CreatedAliasOf(RE::Actor* a_actor)
		{
			const auto aliases = a_actor->extraList.GetByType<RE::ExtraAliasInstanceArray>();
			if (!aliases) {
				return std::nullopt;
			}
			RE::BSReadLockGuard l{ aliases->lock };
			for (const auto* instance : aliases->aliases) {
				if (!instance || !instance->quest || !instance->alias || FormIds::IsRuntime(instance->quest->GetFormID())) {
					continue;
				}
				const auto alias = instance->alias;
				if (alias->GetVMTypeID() != RE::BGSRefAlias::VMTYPEID || alias->fillType != RE::BGSBaseAlias::FILL_TYPE::kCreated) {
					continue;
				}
				AliasMade out{ instance->quest->GetFormID(), alias->aliasID, 0 };
				const auto object = static_cast<const RE::BGSRefAlias*>(alias)->fillData.created.object;
				out.object = object && !FormIds::IsRuntime(object->GetFormID()) ? object->GetFormID() : 0;
				return out;
			}
			return std::nullopt;
		}

		// What made a_actor, and where it stands, as the server is told (Protocol::MadeSource); none when it has no race of
		// a plugin, or stands nowhere a state can say.
		std::optional<Protocol::MadeSource> SourceOf(RE::Actor* a_actor)
		{
			const auto at = Read(a_actor);
			const auto race = a_actor->GetRace();
			if (!at || !race) {
				return std::nullopt;
			}
			Protocol::MadeSource source;
			source.body = race->HasKeywordID(ACTOR_TYPE_NPC) ? Protocol::BODY_PERSON : FormIds::IsRuntime(race->GetFormID()) ? 0 : race->GetFormID();
			if (source.body == 0) {
				return std::nullopt;
			}
			if (const auto alias = CreatedAliasOf(a_actor)) {
				source.flags = static_cast<std::uint8_t>(source.flags | Protocol::kMadeByAlias);
				source.quest = alias->quest;
				source.alias = alias->alias;
				source.made = alias->object;
			}
			if (source.made == 0) {
				// What a script placed it as: the leveled actor it was rolled from, else its own base (a plugin's).
				const auto leveled = a_actor->extraList.GetByType<RE::ExtraLeveledCreature>();
				const auto original = leveled ? leveled->originalBase : nullptr;
				const auto base = a_actor->GetActorBase();
				if (original && !FormIds::IsRuntime(original->GetFormID())) {
					source.made = original->GetFormID();
				} else if (base && !FormIds::IsRuntime(base->GetFormID())) {
					source.made = base->GetFormID();
				}
			}
			source.pick = BaseOf(a_actor);
			source.cell = at->cell;
			source.worldspace = at->worldspace;
			source.x = at->x;
			source.y = at->y;
			source.z = at->z;
			return source;
		}

		// Who made an actor this game made as it ran, of those the scan does not share: a friend's stand-in, a copy of an
		// NPC another game runs, or anyone else.
		SpellRules::MadeBy MadeByOf(RE::Actor* a_commander)
		{
			if (!a_commander) {
				return SpellRules::MadeBy::kNobody;
			}
			if (RemotePlayers::IsOurs(a_commander)) {
				return SpellRules::MadeBy::kStandIn;
			}
			std::scoped_lock l{ copyLock };
			const auto       byActor = copyByActor.find(a_commander);
			const auto       copy = byActor != copyByActor.end() ? copies.find(byActor->second) : copies.end();
			return copy != copies.end() && copy->second.othersRun && copy->second.actorId == a_commander->GetFormID() ? SpellRules::MadeBy::kOthersCopy :
			                                                                                                            SpellRules::MadeBy::kOther;
		}

		Maker FindMaker(RE::Actor* a_made, RE::Actor* a_commander)
		{
			for (auto* holder : { a_commander, a_made }) {
				const auto target = holder ? holder->AsMagicTarget() : nullptr;
				const auto list = target ? target->GetActiveEffectList() : nullptr;
				if (!list) {
					continue;
				}
				for (auto* effect : *list) {
					if (!effect) {
						continue;
					}
					RE::ActorHandle commanded;
					const auto      summon = skyrim_cast<RE::SummonCreatureEffect*>(effect);
					if (summon) {
						commanded = summon->commandedActor;
					} else if (const auto command = skyrim_cast<RE::CommandEffect*>(effect)) {
						commanded = command->commandedActor;
					} else {
						continue;
					}
					if (const auto actor = commanded.get(); actor && actor.get() == a_made) {
						return { effect, summon };
					}
				}
			}
			return {};
		}

		// A summon ended with no death (SpellRules, "How such an actor is ended", step 0). The effect's own end
		// (SummonCreatureEffect::Finish, SE 1.7.104 +5E3540) kills a summon loaded near (+6779C0) and so sets off whatever its
		// death does (a Flame Atronach's burst); it takes the other way, its release, a delete and its unpinning, only
		// for one in a lower process. So the parts of that other way that touch the caster are run here, as Finish runs
		// them: the summon's release from its caster (+6D8AC0, Finish's first call either way: the caster's commanded list
		// and the summon's commanding actor emptied, through +726CE0), and its pin to its caster undone (+204BA0, Finish's
		// last; the pin, +2049C0, was put when the summon was made, +5E3A50). Then the effect's handle of the summon is
		// cleared, so its dispel's Finish finds no actor (it looks the handle up first and, with none, only ends the
		// summoning light), and the actor itself goes the stand-ins' way out (disabled, then deleted: Retire.h). Main thread.
		void EndSummonQuietly(RE::SummonCreatureEffect* a_effect, RE::Actor* a_summon, RE::Actor* a_caster)
		{
			using ReleaseFn = void (*)(RE::Actor*, RE::ActiveEffect*);
			using UnpinFn = bool (*)(void*, RE::TESObjectREFR*, RE::TESObjectREFR*, bool);
			static REL::Relocation<ReleaseFn>     release{ REL::RelocationID(37846, 38800) };  // +6D8AC0; SE +633E90
			static REL::Relocation<UnpinFn>       unpin{ REL::RelocationID(15158, 15331) };    // +204BA0; SE +1B2910
			static REL::Relocation<std::uintptr_t> pins{ REL::RelocationID(514177, 400326) };  // +219E5B8; SE +1EBEB18, its first argument (unused by it)
			release(a_summon, a_effect);
			if (a_caster) {
				static_cast<void>(unpin(*reinterpret_cast<void* const*>(pins.address()), a_summon, a_caster, false));
			}
			a_effect->commandedActor.reset();
			a_effect->Dispel(true);
		}

		// Who made it, as an actor that made one (an actor this game shows for another game) is said.
		std::string_view MadeByName(SpellRules::MadeBy a_by)
		{
			return a_by == SpellRules::MadeBy::kStandIn ? "the stand-in" : "the copy";
		}

		// Each actor a stand-in or another game's NPC's copy made here, a step further out (SpellRules::NextMade): its
		// making effect dispelled; a runtime one with none, or still there after, handed to the stand-ins' way out
		// (RemotePlayers::TakeOut: disabled, deleted only once the game has taken it out); a load-order one never deleted.
		void EndMades(const std::vector<MadeOne>& a_made, Clock::time_point a_now)
		{
			std::erase_if(madeEnding, [&](const auto& a_entry) { return std::ranges::none_of(a_made, [&](const MadeOne& a_m) { return a_m.id == a_entry.first; }); });
			for (const auto& made : a_made) {
				const auto actor = made.actor.get();
				if (!actor || actor->GetFormID() != made.id || actor->IsDeleted() || actor->IsDisabled()) {
					continue;
				}
				const bool loadOrder = !FormIds::IsRuntime(made.id);
				const auto commander = made.commander.get();
				auto [it, fresh] = madeEnding.try_emplace(made.id);
				auto& ending = it->second;
				if (fresh) {
					++counts.madeEnded;
					counts.madeRaised += loadOrder ? 1 : 0;
				}
				const auto maker = ending.takenOut ? Maker{} : FindMaker(actor.get(), commander.get());
				const auto facts = [&] {
					return SpellRules::MadeFacts{ .loadOrder = loadOrder,
						.sinceTried = ending.triedAt ? std::optional{ a_now - *ending.triedAt } : std::nullopt,
						.dispelled = ending.dispelled,
						.takenOut = ending.takenOut,
						.summon = maker.summon != nullptr };
				};
				auto step = SpellRules::NextMade(facts());
				if (step == SpellRules::MadeStep::kQuiet) {
					ending.triedAt = a_now;
					ending.takenOut = true;
					++counts.madeQuiet;
					++counts.madeRemoved;
					logs::info("NPCs: {:08X} (made as the game ran, made here by {} {:08X}): its summon ended with no death (released, its effect ended, taken out "
							   "of the world): its game makes the real one",
						made.id, MadeByName(made.by), commander ? commander->GetFormID() : 0);
					EndSummonQuietly(maker.summon, actor.get(), commander.get());
					RemotePlayers::TakeOut(actor.get(), {});
					continue;
				}
				if (step == SpellRules::MadeStep::kDispel) {
					const bool first = !ending.triedAt;
					ending.triedAt = a_now;
					ending.dispelled = maker.effect != nullptr;
					if (maker.effect) {
						maker.effect->Dispel(true);
					}
					counts.madeDispelled += ending.dispelled ? 1 : 0;
					if (first || !ending.dispelled) {
						logs::info("NPCs: {:08X} ({}, made here by {} {:08X}) {}: its game makes the real one", made.id, loadOrder ? "of the load order" : "made as the game ran",
							MadeByName(made.by), commander ? commander->GetFormID() : 0,
							ending.dispelled ? "ended by its effect's dispel" : loadOrder ? "has no effect of it found; left (never deleted), tried again" : "has no effect of it found; taken out");
					}
					step = SpellRules::NextMade(facts());
				}
				if (step == SpellRules::MadeStep::kTakeOut) {
					ending.takenOut = true;
					++counts.madeRemoved;
					logs::info("NPCs: {:08X} (made here by {} {:08X}) taken out of the world{}", made.id, MadeByName(made.by), commander ? commander->GetFormID() : 0,
						ending.dispelled ? ": still there after its effect's dispel" : "");
					RemotePlayers::TakeOut(actor.get(), {});
				}
			}
		}

		// One of our run-time NPCs that nobody commands, seen loaded by the scan: said to the server when it is time
		// (MadeRules::SayNow; with what made it, where it stands now), and what the scan does with it.
		MadeRules::Seen SeeMade(RE::Actor* a_actor, Clock::time_point a_now)
		{
			const auto id = a_actor->GetFormID();
			auto       it = ourMade.find(id);
			if (it == ourMade.end()) {
				if (ourMade.size() >= MadeRules::MAX_OURS) {
					// the ones no longer loaded make room (they are seen again, and said again, if they load)
					std::erase_if(ourMade, [](const auto& a_entry) {
						const auto actor = a_entry.second.handle.get();
						return a_entry.second.rules.phase != MadeRules::Phase::kTwin && !adopted.contains(a_entry.first) && (!actor || !actor->Is3DLoaded());
					});
					if (ourMade.size() >= MadeRules::MAX_OURS) {
						return MadeRules::Seen::kWait;
					}
				}
				it = ourMade.emplace(id, OurMade{ .handle = a_actor->GetHandle() }).first;
			}
			auto& made = it->second;
			if (MadeRules::SayNow(made.rules, !a_actor->IsDead(), a_now)) {
				std::optional<Protocol::MadeSource> source;
				if (made.rules.adopted) {
					// said as its maker said it, where it stands here now
					if (const auto at = Read(a_actor)) {
						source = MadeRules::Adopted(made.rules.source, *at, BaseOf(a_actor));
					}
				} else {
					source = SourceOf(a_actor);
				}
				if (!source) {
					if (!made.saidNoSource) {
						made.saidNoSource = true;
						++madeCounts.noSource;
						const auto race = a_actor->GetRace();
						logs::info("NPCs: {:08X}, made here as the game ran, is not shared: its race {:08X} is no plugin's, or it stands nowhere a state can say", id,
							race ? race->GetFormID() : 0);
					}
					return MadeRules::Seen::kWait;
				}
				MadeRules::Said(made.rules, *source, a_now);
				madeToSay.push_back({ Key{ id, ourId }, *source });
				++madeCounts.said;
			}
			return MadeRules::SeenAs(made.rules);
		}

		// Our made NPCs gone from our world (deleted or disabled: its quest or script done with it) are forgotten, and the
		// end of a shared one is said, so the friends' copies go rather than stay as theirs; an adopted copy that left our
		// loaded world (not seen by this scan) is taken out, as a copy is (a_seen: the run-time NPCs the scan saw).
		void TendOurMade(const std::set<RE::FormID>& a_seen, Clock::time_point a_now)
		{
			for (auto it = ourMade.begin(); it != ourMade.end();) {
				auto&      made = it->second;
				const auto actor = made.handle.get();
				const bool gone = !actor || actor->GetFormID() != it->first || actor->IsDeleted() || actor->IsDisabled();
				if (gone) {
					theDead.Ended(Key{ it->first, ourId });  // (one not loaded any more too: a body left behind)
					OurIdGone(it->first);
				}
				if (gone && MadeRules::SayGone(made.rules)) {
					made.rules.goneSaid = true;
					auto source = made.rules.source;
					source.flags = static_cast<std::uint8_t>(source.flags | Protocol::kMadeGone);
					madeToSay.push_back({ Key{ it->first, ourId }, source });
					++madeCounts.gone;
					logs::info("NPCs: our made NPC {:08X} is gone from our world: its end is said", it->first);
				}
				if (const auto adoptedIt = adopted.find(it->first); adoptedIt != adopted.end() && made.rules.phase != MadeRules::Phase::kTwin &&
																	(gone || !a_seen.contains(it->first))) {
					if (actor && !gone) {
						RemotePlayers::TakeOut(actor.get(), a_now);
						logs::info("NPCs: {:08X}, a friend's made NPC kept here, left our loaded world: taken out", it->first);
					} else if (!actor) {
						RemotePlayers::PutBy(it->first, adoptedIt->second.base);
					}
					++madeCounts.adoptedOut;
					adopted.erase(adoptedIt);
					OurIdGone(it->first);
					if (made.rules.phase == MadeRules::Phase::kShared && !made.rules.goneSaid) {
						made.rules.goneSaid = true;
						auto source = made.rules.source;
						source.flags = static_cast<std::uint8_t>(source.flags | Protocol::kMadeGone);
						madeToSay.push_back({ Key{ it->first, ourId }, source });
						++madeCounts.gone;
					}
					it = ourMade.erase(it);
					continue;
				}
				if (gone) {
					it = ourMade.erase(it);
					continue;
				}
				++it;
			}
		}

		void SendMades(const SendFn& a_send)
		{
			for (std::size_t first = 0; first < madeToSay.size(); first += Protocol::MAX_NPC_MADES) {
				Protocol::NpcMades msg;
				const auto         end = (std::min)(madeToSay.size(), first + Protocol::MAX_NPC_MADES);
				msg.mades.assign(madeToSay.begin() + static_cast<std::ptrdiff_t>(first), madeToSay.begin() + static_cast<std::ptrdiff_t>(end));
				a_send(Protocol::Encode(msg), true);
			}
			madeToSay.clear();
		}

		// Our made NPC a_id shows a friend's (a_theirs, its twin: the server heard theirs first). It is no NPC of ours to
		// run from now (a shared one is let go of: the server took it back as it said so); a copy we placed of theirs
		// goes, and ours is the copy, moved by their states, never placed nor taken out.
		void PairTwin(RE::FormID a_id, OurMade& a_made, const Key& a_theirs)
		{
			const auto actor = a_made.handle.get();
			if (!actor || actor->GetFormID() != a_id || actor->IsDeleted()) {
				MadeRules::Again(a_made.rules);
				return;
			}
			loaded.erase(Key{ a_id, ourId });
			{
				std::scoped_lock l{ copyLock };
				auto&            copy = CopyOf(a_theirs, a_theirs.spawner);
				if (copy.actorId != 0 && copy.actorId != a_id) {
					if (copy.spawned) {
						++madeCounts.copiesReplaced;
						TakeAwaySpawn(a_theirs, copy, "our own made NPC shows it now");
					} else if (const auto was = copy.handle.get()) {
						copyByActor.erase(was.get());
						LetCopyGo(was.get());
					}
				}
				copy.handle = actor->GetHandle();
				copy.actorId = a_id;
				copy.twin = true;
				copy.spawned = false;
				copy.mirror = false;
				copy.geared = false;
				copyByActor[actor.get()] = a_theirs;
				RemotePlayers::SetCopies(copyByActor.size());
			}
			++madeCounts.paired;
			const auto& s = a_made.rules.source;
			logs::info("NPCs: our made NPC {:08X} ({}{}) is the twin of player {}'s {:08X}: it shows that one", a_id,
				s.ByAlias() ? std::format("quest {:08X} alias {}", s.quest, s.alias) : std::format("made of {:08X}", s.made), s.pick != 0 ? std::format(", rolled {:08X}", s.pick) : "",
				a_theirs.spawner, a_theirs.id);
		}

		// Clear's and ForgetWorld's.
		void ForgetEndings()
		{
			madeEnding.clear();
		}

		// Clear's.
		void ClearMades()
		{
			// Copies of friends' made NPCs kept as ours were placed by this game: they go as copies do. Our own made NPCs stay
			// our world's (each its quest's or script's), never touched.
			const auto now = Clock::now();
			for (const auto& [id, kept] : adopted) {
				const auto actor = kept.handle.get();
				if (!actor) {
					RemotePlayers::PutBy(id, kept.base);
				} else if (actor->GetFormID() == id && !actor->IsDeleted()) {
					RemotePlayers::TakeOut(actor.get(), now);
				}
			}
			adopted.clear();
			ourMade.clear();
			theirMade.clear();
			madeToSay.clear();
		}

		// ForgetWorld's.
		void MadesWorldGone()
		{
			// Our made NPCs and the copies kept as ours were the old world's: the new one's are seen and said afresh.
			ourMade.clear();
			adopted.clear();
			madeToSay.clear();
		}

		// BeforeSave's: how many went.
		std::size_t AdoptedGoForSave()
		{
			// Copies of friends' made NPCs kept as ours (MadeRules::LetGo::kAdopt) were placed by this game: taken out as copies
			// are (the stand-ins' save guard names them), their ends said so the friends' copies of them go too.
			const auto  now = Clock::now();
			std::size_t out = 0;
			for (const auto& [id, kept] : adopted) {
				const auto actor = kept.handle.get();
				if (!actor) {
					RemotePlayers::PutBy(id, kept.base);  // before the stand-ins' save guard, which names these too
				} else if (actor->GetFormID() == id && !actor->IsDeleted()) {
					RemotePlayers::TakeOut(actor.get(), now);
					++out;
				}
				OurIdGone(id);
				if (const auto made = ourMade.find(id); made != ourMade.end()) {
					if (MadeRules::SayGone(made->second.rules)) {
						auto source = made->second.rules.source;
						source.flags = static_cast<std::uint8_t>(source.flags | Protocol::kMadeGone);
						madeToSay.push_back({ Key{ id, ourId }, source });
						++madeCounts.gone;
					}
					ourMade.erase(made);
				}
				++madeCounts.adoptedOut;
			}
			adopted.clear();
			return out;
		}
	}

	void Mades(const Protocol::NpcMades& a_msg)
	{
		if (!active || a_msg.sender == ourId) {
			return;
		}
		const auto now = Clock::now();
		if (a_msg.full) {
			theirMade.clear();
		}
		std::vector<Key> reused;  // a key whose made NPC was gone and is made again: the game gave a new NPC its free id
		for (const auto& made : a_msg.mades) {
			if (!made.key.IsSpawn() || made.key.spawner == ourId) {
				continue;
			}
			if (made.source.Gone()) {
				// gone from its maker's world: the copy of it here goes when it is let go of (not kept as ours)
				if (const auto it = theirMade.find(made.key); it != theirMade.end()) {
					it->second.source.flags = static_cast<std::uint8_t>(it->second.source.flags | Protocol::kMadeGone);
					++madeCounts.theirsGone;
				}
				Minds::SpawnGone(made.key);
				LootSync::SpawnGone(made.key);
				HeldDeadKey(made.key);
				continue;
			}
			if (theirMade.size() >= Protocol::MAX_NPCS && !theirMade.contains(made.key)) {
				continue;
			}
			if (const auto it = theirMade.find(made.key); it != theirMade.end() && it->second.source.Gone()) {
				reused.push_back(made.key);
				NewHolder(made.key);
			}
			theirMade[made.key] = TheirMade{ .source = made.source };
			++madeCounts.theirsHeard;
		}
		// What made a friend's NPC nobody runs and no copy shows is forgotten after a while.
		std::scoped_lock l{ copyLock };
		// A runtime id the maker's game gave again to a new NPC (the rig saw FF001090 deleted and the next placeatme get
		// it 2 s later): its copy's states are the new NPC's from here, never blended with the old one's last ones.
		for (const auto& key : reused) {
			if (const auto it = copies.find(key); it != copies.end()) {
				it->second.buffer.Clear();
				it->second.replace = it->second.spawned;
				it->second.NoBody();
				logs::info("NPCs: player {}'s made NPC {:08X} is a new one (its id given again): its copy's old states forgotten", key.spawner, key.id);
			}
		}
		for (auto it = theirMade.begin(); it != theirMade.end();) {
			if (owners.contains(it->first) || copies.contains(it->first)) {
				it->second.unusedSince.reset();
			} else if (!it->second.unusedSince) {
				it->second.unusedSince = now;
			} else if (now - *it->second.unusedSince >= MadeRules::THEIRS_KEPT) {
				it = theirMade.erase(it);
				continue;
			}
			++it;
		}
	}

	void MadeAnswers(const Protocol::NpcMadeAnswers& a_msg)
	{
		if (!active) {
			return;
		}
		const auto now = Clock::now();
		for (const auto& answer : a_msg.answers) {
			const auto it = answer.key.spawner == ourId ? ourMade.find(answer.key.id) : ourMade.end();
			if (it == ourMade.end()) {
				++madeCounts.staleAnswers;  // gone from our world meanwhile (a load, its quest done with it)
				continue;
			}
			auto& made = it->second;
			const auto was = made.rules.phase;
			if (!MadeRules::Answered(made.rules, answer, now)) {
				++madeCounts.staleAnswers;
				continue;
			}
			switch (answer.verdict) {
			case Protocol::MadeVerdict::kShared:
				if (was != MadeRules::Phase::kShared) {
					++madeCounts.shared;
					const auto& s = made.rules.source;
					logs::info("NPCs: our made NPC {:08X} ({}) is shared as our spawn", answer.key.id,
						s.ByAlias() ? std::format("quest {:08X} alias {}", s.quest, s.alias) : std::format("made of {:08X}", s.made));
				}
				break;
			case Protocol::MadeVerdict::kTwin:
				++madeCounts.twins;
				PairTwin(answer.key.id, made, answer.twin);
				break;
			case Protocol::MadeVerdict::kFull:
			case Protocol::MadeVerdict::kRefused:
				++madeCounts.waits;
				break;
			}
		}
		ResetLetGo();
	}

}
