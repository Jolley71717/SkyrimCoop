#include "game/NpcSync.h"

#include "DevLine.h"
#include "game/CopyHealth.h"
#include "game/Gear.h"
#include "game/MadeRules.h"
#include "game/NpcRules.h"
#include "game/NpcSyncParts.h"
#include "game/QuestFlags.h"
#include "game/RemotePlayers.h"
#include "game/SpellRules.h"
#include "game/Water.h"
#include "net/FormsCommand.h"

#include <array>
#include <atomic>
#include <map>
#include <mutex>
#include <set>

// What NpcSync answers on the developer channel: `npcs` and all under it, and the copies' part of `swim` (NpcSync.h). It reads what
// the other files know, and changes only what `npcs spells arm` and `refuse` are for, and the count that `npcs deaths` takes.
namespace NpcSync
{
	namespace
	{
		std::string Spells(const std::vector<std::string_view>& a_words);  // `npcs spells` (below)

		// A form id as the console shows it (hex, an 0x before it or not).
		std::optional<std::uint32_t> FormId(std::string_view a_text)
		{
			if (a_text.starts_with("0x") || a_text.starts_with("0X")) {
				a_text.remove_prefix(2);
			}
			std::uint32_t value = 0;
			const auto [end, error] = std::from_chars(a_text.data(), a_text.data() + a_text.size(), value, 16);
			if (a_text.empty() || error != std::errc{} || end != a_text.data() + a_text.size()) {
				return std::nullopt;
			}
			return value;
		}

		std::string SourceText(const Protocol::MadeSource& a_s)
		{
			return std::format("{}made={:08X} pick={:08X} body={:08X} cell={:08X} ws={:08X} pos=({:.0f},{:.0f},{:.0f}){}",
				a_s.ByAlias() ? std::format("quest={:08X} alias={} ", a_s.quest, a_s.alias) : std::string{}, a_s.made, a_s.pick, a_s.body, a_s.cell, a_s.worldspace,
				a_s.x, a_s.y, a_s.z, a_s.Gone() ? " gone=1" : "");
		}

		// `npcs made`: the counts, then each NPC our game made that nobody commands (its local id, phase, the friend's it
		// shows as a twin, whether we kept it from a friend, what made it) and each friend's we heard of.
		// `npcs made quests [<from>]`: for the rig, quests that are not running, not done and do not start with the game,
		// with an alias that creates an NPC (or a leveled one) at another alias: the quest, the alias, what it creates,
		// the alias it is created at and that alias's fill type (forced=1: a fixed reference the rig can start it at).
		std::string Made(const std::vector<std::string_view>& a_words)
		{
			if (a_words.size() >= 2 && a_words[1] == "quests") {
				const auto handler = RE::TESDataHandler::GetSingleton();
				if (!handler) {
					return "error: no data";
				}
				std::size_t from = 0;
				if (a_words.size() >= 3) {
					static_cast<void>(std::from_chars(a_words[2].data(), a_words[2].data() + a_words[2].size(), from));
				}
				std::string out;
				std::size_t found = 0;
				std::size_t listed = 0;
				for (const auto quest : handler->GetFormArray<RE::TESQuest>()) {
					if (!quest || QuestFlags::Runs(*quest) || quest->IsCompleted() || quest->data.flags.any(RE::QuestFlag::kStartsEnabled)) {
						continue;
					}
					for (const auto alias : quest->aliases) {
						if (!alias || alias->GetVMTypeID() != RE::BGSRefAlias::VMTYPEID || alias->fillType != RE::BGSBaseAlias::FILL_TYPE::kCreated) {
							continue;
						}
						const auto& created = static_cast<const RE::BGSRefAlias*>(alias)->fillData.created;
						if (!created.object || (!created.object->Is(RE::FormType::NPC) && !created.object->Is(RE::FormType::LeveledNPC))) {
							continue;
						}
						const RE::BGSBaseAlias* at = nullptr;
						for (const auto other : quest->aliases) {
							if (other && other->aliasID == created.alias.alias) {
								at = other;
							}
						}
						if (found++ < from || listed >= 40) {
							continue;
						}
						++listed;
						const bool forced = at && at->GetVMTypeID() == RE::BGSRefAlias::VMTYPEID && at->fillType == RE::BGSBaseAlias::FILL_TYPE::kForced;
						const auto ref = forced ? static_cast<const RE::BGSRefAlias*>(at)->fillData.forced.forcedRef.get() : RE::NiPointer<RE::TESObjectREFR>{};
						out += std::format(" | quest={:08X} edid={} alias={} creates={:08X} at={} atFill={} forced={} forcedRef={:08X}", quest->GetFormID(), quest->GetFormEditorID() ? quest->GetFormEditorID() : "",
							alias->aliasID, created.object->GetFormID(), created.alias.alias, at ? static_cast<int>(at->fillType.get()) : -1, forced ? 1 : 0, ref ? ref->GetFormID() : 0);
					}
				}
				return std::format("quests={}{}", found, out);
			}
			const auto& c = madeCounts;
			std::string out = std::format(
				"ours={} adopted={} theirs={} said={} shared={} twins={} waits={} paired={} unpaired={} copiesReplaced={} adoptedIn={} adoptedOut={} gone={} theirsGone={} theirsHeard={} "
				"noSource={} staleAnswers={}",
				ourMade.size(), adopted.size(), theirMade.size(), c.said, c.shared, c.twins, c.waits, c.paired, c.unpaired, c.copiesReplaced, c.adopted, c.adoptedOut, c.gone, c.theirsGone,
				c.theirsHeard, c.noSource, c.staleAnswers);
			std::size_t listed = 0;
			for (const auto& [id, made] : ourMade) {
				if (listed++ >= 40) {
					out += " | ...";
					break;
				}
				const auto& r = made.rules;
				out += std::format(" | ours local={:08X} phase={} adopted={} twin={} {}", id, MadeRules::PhaseName(r.phase), r.adopted ? 1 : 0,
					r.phase == MadeRules::Phase::kTwin ? std::format("{:08X}@{}", r.twin.id, r.twin.spawner) : std::string{ "none" }, SourceText(r.source));
			}
			listed = 0;
			for (const auto& [key, theirs] : theirMade) {
				if (listed++ >= 40) {
					out += " | ...";
					break;
				}
				out += std::format(" | theirs {:08X} spawner={} {}", key.id, key.spawner, SourceText(theirs.source));
			}
			return out;
		}

		// `npcs`: all there is to count.
		std::string DescribeAll()
		{
			std::array<std::size_t, static_cast<std::size_t>(NpcRules::Kind::kCount)> kinds{};
			std::size_t run = 0;
			for (const auto& [key, npc] : loaded) {
				++kinds[static_cast<std::size_t>(npc.kind)];
				run += Runs(key) ? 1 : 0;
			}
			std::string kindList;
			for (std::size_t i = 0; i < kinds.size(); ++i) {
				kindList += std::format("{}{}:{}", kindList.empty() ? "" : ",", NpcRules::KindName(static_cast<NpcRules::Kind>(i)), kinds[i]);
			}
			std::scoped_lock l{ copyLock };
			std::size_t      mirrored = 0;
			std::size_t      shown = 0;
			std::size_t      spawnCopies = 0;
			std::uint64_t    played = 0;
			std::uint64_t    refused = 0;
			std::uint64_t    walkRefused = 0;
			for (const auto& [key, copy] : copies) {
				mirrored += copy.mirror ? 1 : 0;
				shown += copy.actorId != 0 ? 1 : 0;
				spawnCopies += copy.spawned && copy.actorId != 0 ? 1 : 0;
				played += copy.played;
				refused += copy.refused;
				walkRefused += copy.walkRefused;
			}
			return std::format(
				"active={} loaded={} run={} owners={} copies={} shown={} mirrored={} spawnCopies={} kinds={} claims={} granted={} refused={} released={} hands={} handedInMenu={} letGo={} graphsReset={} landingsTold={} landingsForced={} takeOffsTold={} takeOffsForced={} landingsEnded={} statesSent={} statesIn={} "
				"actionsSent={} actionsIn={} echoesSkipped={} played={} refusedEvents={} walkRefused={} eventsLost={} gearSent={} gearIn={} gearMissing={} "
				"gearSkipped={} gearTakenOff={} spawnsEnded={} spawnsEndedLate={} spawnsGone={} keysReused={} spawnsPlaced={} spawnsTaken={} spawnsBack={} bodiesOpened={} bodiesClosed={} unshared={} lookDiffers={} fallbacks={}/{}/{} talkOwnAi={} recelled={} recelledMounts={} hooked={} "
				"hitsSent={} hitsApplied={} hitsRefused={} hitsLost={} givenBack={} takenBack={} hitsIn={} hitsInApplied={} ownBlowsSaid={} healthsSent={} healthsIn={} deathsSent={} "
				"deathsIn={} copyKills={} killsOnLoad={} deadRisen={} deadGivenUp={} keptDead={} sessionRaises={} nextLives={} raisesHooked={} saveKills={} revived={} healthSets={} dead={} "
				"pairActionsSent={} heldActionsDropped={} crashes={} crashStatesIn={} deathsHeld={} deathsHeldOurs={} heldKills={} killMovesLet={} deathsHeldScript={} "
				"scriptKills={} owedKillsPut={} deathsHeldEssential={} scriptKillsRefused={} scriptsKept={} made={} madeShared={} madeTwins={} madeAdopted={} hitTicks={} hitsAgain={} farSnaps={} ourCommanded={} ourCommandedOutside={} upsOurs={} upsTheirs={} upsShown={} placesTaken={} wentAway={} away={}",
				active ? 1 : 0, loaded.size(), run, owners.size(), copies.size(), shown, mirrored, spawnCopies, kindList, counts.claims, counts.granted, counts.refused, counts.released,
				counts.hands, counts.handedInMenu, counts.letGo, counts.graphsReset, counts.landingsTold, counts.landingsForced, counts.takeOffsTold, counts.takeOffsForced, counts.landingsEnded, counts.statesSent, counts.statesIn, counts.actionsSent, counts.actionsIn, counts.echoesSkipped, played, refused, walkRefused, eventsLost.load(), counts.gearSent, counts.gearIn,
				counts.gearMissing, counts.gearSkipped, counts.gearTakenOff, counts.spawnsEnded, counts.spawnsEndedLate, counts.spawnsGone, counts.keysReused, counts.spawnsPlaced, counts.spawnsTaken, counts.spawnsBack, counts.bodiesOpened, counts.bodiesClosed, counts.unshared, counts.lookDiffers, counts.fallbackSilent, counts.fallbackElsewhere,
				counts.fallbackFar, counts.fallbackTalking, counts.recelled, counts.recelledMounts, originalNotify ? 1 : 0, healthCounts.sent, healthCounts.applied, healthCounts.refused, healthCounts.lost,
				healthCounts.givenBack, healthCounts.takenBack, counts.hitsIn, counts.hitsApplied, counts.ownBlowsSaid, counts.healthsSent, counts.healthsIn, counts.deathsSent, counts.deathsIn,
				healthCounts.kills, counts.killsOnLoad, deadHere.risen, deadHere.givenUp, keptDead.load(), counts.sessionRaises, counts.nextLives, raisesHooked.load(), healthCounts.saveKills, healthCounts.revived,
				counts.healthSets, sessionDead.size(), pairActionsSent, heldActionsDropped.load(), counts.crashes, counts.crashStatesIn, deathsHeld.load(), deathsHeldOurs.load(),
				healthCounts.heldKills, deathsLetMoves.load(), deathsHeldScript.load(), healthCounts.scriptKills, owedKillsPut.load(), deathsHeldEssential.load(),
				scriptKillsRefused.load(), scriptsKept.load(), ourMade.size(), madeCounts.shared, madeCounts.twins, madeCounts.adopted, healthCounts.ticks, healthCounts.again, counts.farSnaps, counts.ourCommanded, counts.ourCommandedOutside, ourUps.size(),
				theirUps.size(), stood.size(), counts.placesTaken, counts.wentAway, away.size());
		}

		// Of one actor: how it is in the water, and hp=, its health here as a share of its most. Under copyLock.
		void DescribeBody(std::string& out, RE::Actor* actor, std::map<Key, Copy>::const_iterator copy)
		{
			// In water, as this game's engine has it: its actor state's swimming, its character controller's state (5:
			// swimming), its share under water, and whether the water holds it (Water::HeldByWater); for a copy, whether
			// its runner has it swimming.
			const auto  state = actor->AsActorState();
			const auto  controller = actor->GetCharController();
			const auto  cell = actor->GetParentCell();
			const float submerged = cell ? actor->GetSubmergedLevel(actor->GetPositionZ(), cell) : -1.0f;
			out += std::format(" swimming={} charState={} submerged={:.2f} waterRef={}", state && state->IsSwimming() ? 1 : 0,
				controller ? static_cast<int>(std::to_underlying(controller->context.currentState)) : -1, std::isfinite(submerged) ? submerged : -1.0f,
				Water::HeldByWater(actor) ? 1 : 0);
			if (copy != copies.end() && copy->second.hasDrawn) {
				out += std::format(" runnerSwims={}", (copy->second.lastDrawn.flags & Protocol::kSwimming) != 0 ? 1 : 0);
			}
			out += std::format(" hp={:.3f}", CopyHealth::ShareOf(HealthOf(actor), actor->GetActorValueMax(RE::ActorValue::kHealth)));
		}

		// Of the one asked for alone: its values.
		void DescribeValues(std::string& out, RE::Actor* actor)
		{
			// One NPC asked for: its base confidence and aggression too (the rig sets them for a fight and puts them back).
			if (const auto values = actor->AsActorValueOwner()) {
				out += std::format(" confidence={:.0f} aggression={:.0f}", values->GetBaseActorValue(RE::ActorValue::kConfidence), values->GetBaseActorValue(RE::ActorValue::kAggression));
				// and its health (the rig's combat step brings it low with the console before it is killed), essential or not
				out += std::format(" health={:.0f} max={:.0f} essential={} protected={}", values->GetActorValue(RE::ActorValue::kHealth), actor->GetActorValueMax(RE::ActorValue::kHealth),
					actor->IsEssential() ? 1 : 0, actor->IsProtected() ? 1 : 0);
			}
			// how many of its base died in this game, as it counts them (GetDeadCount): a copy's death adds none (KillPlaced)
			const auto dead = DeadCountOf(actor->GetObjectReference());
			out += std::format(" baseDead={}", dead ? *dead : 0);
			// whom it fights here: targetsUs, our player is its combat target; fought, this game's fight with it counts
			// (FIGHT_HOLD: what keeps this game's fight claim of it going; the rig's damage step holds its runner's)
			const auto target = actor->GetActorRuntimeData().currentCombatTarget.get();
			const auto player = RE::PlayerCharacter::GetSingleton();
			out += std::format(" targetsUs={} fought={}", target && target.get() == player ? 1 : 0, FoughtLately(actor->GetFormID(), Clock::now()) ? 1 : 0);
		}

		// Of a copy: its runner's states and events, and what it wears. Under copyLock.
		void DescribeCopy(std::string& out, RE::Actor* actor, std::map<Key, Copy>::const_iterator copy)
		{
			const auto& c = copy->second;
			std::string target = "none";
			std::string apart = "?";
			if (c.hasDrawn) {
				target = std::format("({:.0f},{:.0f},{:.0f})", c.lastDrawn.x, c.lastDrawn.y, c.lastDrawn.z);
				if (actor) {
					const auto p = actor->GetPosition();
					apart = std::format("{:.0f}", std::hypot(p.x - c.lastDrawn.x, p.y - c.lastDrawn.y, p.z - c.lastDrawn.z));
				}
			}
			float graphSpeed = 0.0f;
			const bool hasSpeed = actor && actor->GetGraphVariableFloat(Name("Speed"), graphSpeed);
			// played/refused: the runner's events; refusedLast: the last few of those turned away (NpcRules::RecentNames);
			// drawAsks/drawFixes: told to draw or put away as its runner has it (DrawAsRunner); walkRefused: the walk's own (Gait.h); gear: its runner's gear came,
			// geared: it was dressed; wears/left/hands/ammo/lacks: what it wears and holds, read back after (NpcRules::CheckGear),
			// and dressed=1 when that is all of it apart from what it lacks (?: not read back yet).
			std::string wears = " wears=? dressed=?";
			if (c.gear && c.geared && c.wears) {
				const auto& w = *c.wears;
				wears = std::format(" wears={}/{} leftOn={} hands={} ammo={} lacks={} dressed={}", w.matched, w.named, w.extra,
					w.right && w.left ? std::string{ "ok" } : std::format("{}/{}", w.right ? "ok" : "differs", w.left ? "ok" : "differs"), w.ammo ? "ok" : "differs", c.gearLacks,
					w.Complete(c.gearLacks) ? 1 : 0);
			}
			out += std::format(" runner={} mode={} target={} apart={} base={:08X} states={} drawn={} played={} refused={} walkRefused={}{} refusedLast={} drawAsks={} drawFixes={} gear={} geared={}{} graphSpeed={} twin={} adopted={} waitPlaced={}",
				c.feed.runner, NpcRules::ModeName(c.mode), target, apart, c.base, c.buffer.snapshots.size(), c.drawn, c.played, c.refused, c.walkRefused,
				c.lastRefused.empty() ? "" : " last=" + c.lastRefused, c.refusedRecent.Line(), c.drawFix.asks, c.drawFix.fixes, c.gear ? 1 : 0, c.geared ? 1 : 0, wears, hasSpeed ? std::format("{:.0f}", graphSpeed) : "none", c.twin ? 1 : 0, adopted.contains(c.actorId) ? 1 : 0, c.waitPlaced);
		}
	}

	// npcs holddeath <form id> on|off|say: its death held back and let go of as a script's StartDeferredKill and EndDeferredKill do it
	// (+A03B90, +A03BA0, which call these two with 1), for a lane: no console command does. Let go of with a kill waiting, it dies.
	std::string HoldDeath(const std::vector<std::string_view>& a_words)
	{
		const auto id = a_words.size() == 3 ? FormId(a_words[1]) : std::nullopt;
		if (!id || (a_words[2] != "on" && a_words[2] != "off" && a_words[2] != "say")) {
			return "error: usage: npcs holddeath <form id> on|off|say";
		}
		const auto actor = RE::TESForm::LookupByID<RE::Actor>(*id);
		if (!actor || !actor->GetActorRuntimeData().currentProcess) {
			return "error: no such actor loaded";
		}
		using HoldFn = void (*)(RE::Actor*, std::uint8_t);
		static const REL::Relocation<HoldFn> hold{ REL::RelocationID(37662, 38616) };  // +6CC910; SE +628260
		static const REL::Relocation<HoldFn> end{ REL::RelocationID(37664, 38618) };   // +6CC950; SE +6282A0
		// The kills that wait, whose hold it is, whether a kill stands in the engine's queue (+727F20) and in whose name it will be.
		const auto say = [&] {
			const auto high = actor->GetActorRuntimeData().currentProcess->middleHigh;
			const auto killer = actor->GetActorRuntimeData().myKiller.get();
			return std::format("waiting={} whose={} queued={} killer={:08X} dead={} life={} health={:.0f}", high ? high->unk2F8 : 0,
				high ? *reinterpret_cast<const std::uint8_t*>(&high->inDeferredKill) : 0, high && high->killQueued ? 1 : 0,
				killer ? killer->GetFormID() : 0, actor->IsDead() ? 1 : 0, static_cast<std::uint32_t>(actor->AsActorState()->GetLifeState()),
				actor->AsActorValueOwner()->GetActorValue(RE::ActorValue::kHealth));
		};
		const auto before = say();
		if (a_words[2] == "say") {
			return "holddeath say: " + before;
		}
		(a_words[2] == "on" ? hold : end)(actor, CopyHealth::SCRIPTS_HOLD);
		return std::format("holddeath {}: {}; before: {}", a_words[2], say(), before);
	}

	std::string Describe(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		if (!words.empty() && words[0] == "holddeath") {
			return HoldDeath(words);
		}
		if (!words.empty() && words[0] == "spells") {
			return Spells(words);
		}
		if (!words.empty() && words[0] == "made") {
			return Made(words);
		}
		if (!words.empty() && words[0] == "deaths") {
			const auto id = words.size() == 2 ? FormsCommand::ParseHex(words[1]) : std::nullopt;
			return id ? std::format("deaths={}", deathSink.Take(*id)) : "error: usage: npcs deaths <form id>";
		}
		if (words.empty()) {
			return DescribeAll();
		}
		std::scoped_lock l{ copyLock };
		// One line per NPC: `npcs list`, or `npcs <form id>` for one. Its local form id, who runs it, its kind, where its
		// actor is here (at=) and, for a copy, where its runner's state puts it (target=) and how far apart they are.
		const auto only = words[0] == "list" ? std::nullopt : FormId(words[0]);
		if (words[0] != "list" && !only) {
			return "error: usage: npcs [list | <form id>]";
		}
		std::set<Key> keys;
		for (const auto& [key, npc] : loaded) {
			keys.insert(key);
		}
		for (const auto& [key, copy] : copies) {
			keys.insert(key);
		}
		for (const auto& [key, one] : away) {
			keys.insert(key);
		}
		std::string out = std::format("npcs={}", keys.size());
		std::size_t listed = 0;
		for (const auto& key : keys) {
			const auto npc = loaded.find(key);
			const auto copy = copies.find(key);
			const auto gone = npc == loaded.end() ? away.find(key) : away.end();
			const auto localId = npc != loaded.end() ? npc->second.id : gone != away.end() ? gone->second.id : copy != copies.end() ? copy->second.actorId : 0;
			if (only && *only != key.id && *only != localId) {
				continue;
			}
			if (listed++ >= 60) {
				out += " | ...";
				break;
			}
			const auto owner = owners.find(key);
			const auto runner = owner == owners.end() ? 0u : owner->second;
			RE::Actor* actor = nullptr;
			if (npc != loaded.end()) {
				const auto held = npc->second.handle.get();
				actor = held && held->GetFormID() == npc->second.id ? held.get() : nullptr;
			} else if (gone != away.end()) {
				out += std::format(" | {:08X} local={:08X} owner={} role=run away=1", key.id, localId, runner);  // not loaded: nothing of its body to read
				continue;
			} else if (copy != copies.end() && copy->second.actorId != 0) {
				const auto held = copy->second.handle.get();
				actor = held && held->GetFormID() == copy->second.actorId ? held.get() : nullptr;
			}
			std::string at = "none";
			if (actor) {
				const auto p = actor->GetPosition();
				at = std::format("({:.0f},{:.0f},{:.0f})", p.x, p.y, p.z);
			}
			const auto role = runner == ourId ? "run" : copy != copies.end() && copy->second.mirror ? "copy" : runner != 0 ? "other" : "none";
			// child: a child (kind human includes children); weapon: its weapon or hands drawn; combat: in combat.
			out += std::format(" | {:08X}{} local={:08X} owner={} role={} kind={} at={} dead={} child={} weapon={} combat={}", key.id,
				key.IsSpawn() ? std::format(" spawner={}", key.spawner) : "", localId, runner, role, npc != loaded.end() ? NpcRules::KindName(npc->second.kind) : "?", at,
				actor && actor->IsDead() ? 1 : 0, actor && actor->IsChild() ? 1 : 0, actor && actor->AsActorState() && actor->AsActorState()->IsWeaponDrawn() ? 1 : 0, actor && actor->IsInCombat() ? 1 : 0);
			// hp: its health here, as a share of its most; for a copy, its runner's word and our hits on it not answered yet;
			// sessionDead: its runner said it died.
			if (actor) {
				DescribeBody(out, actor, copy);
			}
			if (const auto h = health.find(key); h != health.end()) {
				const auto word = h->second.RunnersWord();
				out += std::format(" word={} inFlight={} runnerDead={}", word ? std::format("{:.3f}", *word) : std::string{ "none" }, h->second.InFlight(), h->second.RunnerDead() ? 1 : 0);
			}
			if (const auto death = sessionDead.find(key); death != sessionDead.end()) {
				out += std::format(" sessionDead=1 killer={}", death->second.killer);
			} else {
				out += " sessionDead=0";
			}
			out += storyLeft.Has(key.id) && !key.IsSpawn() ? " storyLeft=1" : " storyLeft=0";
			if (only && actor) {
				DescribeValues(out, actor);
			}
			if (copy != copies.end()) {
				DescribeCopy(out, actor, copy);
			}
		}
		return out;
	}

	namespace
	{
		std::string HexOrNone(const RE::TESForm* a_form)
		{
			return std::format("{:08X}", a_form ? a_form->GetFormID() : 0u);
		}

		// `npcs spells find <aimed|self|summon|power>`: a spell of the load order of that kind, for the rig: aimed, a
		// one-handed spell cast at a target; self, a one-handed spell on its caster (a heal, a flesh spell; no summon, no
		// bound weapon); summon, one whose costliest effect conjures a creature; power, a lesser power or a power. The
		// lowest id of Skyrim.esm first.
		std::string FindSpell(std::string_view a_kind)
		{
			using RE::MagicSystem::Delivery;
			using RE::MagicSystem::SpellType;
			const auto dh = RE::TESDataHandler::GetSingleton();
			if (!dh) {
				return "none: no data yet";
			}
			if (a_kind != "aimed" && a_kind != "self" && a_kind != "summon" && a_kind != "power") {
				return "error: usage: npcs spells find <aimed|self|summon|power>";
			}
			RE::SpellItem* best = nullptr;
			for (const auto spell : dh->GetFormArray<RE::SpellItem>()) {
				if (!spell || std::string_view{ spell->GetName() }.empty()) {
					continue;
				}
				const auto effect = spell->GetCostliestEffectItem();
				const auto setting = effect ? effect->baseEffect : nullptr;
				if (!setting) {
					continue;
				}
				const auto archetype = static_cast<std::int32_t>(std::to_underlying(setting->GetArchetype()));
				const auto type = spell->GetSpellType();
				const auto delivery = spell->GetDelivery();
				const bool oneHand = type == SpellType::kSpell && !Gear::TwoHanded(spell);
				bool       fits = false;
				if (a_kind == "aimed") {
					fits = oneHand && delivery == Delivery::kAimed && archetype != SpellRules::kArchSummonCreature;
				} else if (a_kind == "self") {
					fits = oneHand && delivery == Delivery::kSelf && SpellRules::JudgeCopyMagic(archetype) == SpellRules::CopyMagic::kLet && archetype != SpellRules::kArchBoundWeapon;
				} else if (a_kind == "summon") {
					fits = type == SpellType::kSpell && archetype == SpellRules::kArchSummonCreature;
				} else {
					fits = (type == SpellType::kLesserPower || type == SpellType::kPower) && SpellRules::JudgeCopyMagic(archetype) == SpellRules::CopyMagic::kLet;
				}
				if (fits && (!best || spell->GetFormID() < best->GetFormID())) {
					best = spell;
				}
			}
			if (!best) {
				return std::format("none: no {} spell", a_kind);
			}
			return std::format("spell id={:08X} kind={} casting={} name=\"{}\"", best->GetFormID(), a_kind,
				best->GetCastingType() == RE::MagicSystem::CastingType::kConcentration ? "held" : "ff", best->GetName());
		}

		// `npcs spells arm <local id> <right|left|voice> <spell id | 0>`: the rig's set-up of an NPC this game runs: the
		// spell (or power, or shout for the voice) taught if it does not know it and put in that hand; 0 empties the hand
		// (or the voice) and takes back what arm taught it that it no longer holds.
		std::string Arm(const std::vector<std::string_view>& a_words)
		{
			const auto local = a_words.size() == 5 ? FormId(a_words[2]) : std::nullopt;
			const auto id = a_words.size() == 5 ? FormId(a_words[4]) : std::nullopt;
			const auto handWord = a_words.size() == 5 ? a_words[3] : std::string_view{};
			if (!local || !id || (handWord != "right" && handWord != "left" && handWord != "voice")) {
				return "error: usage: npcs spells arm <local id> <right|left|voice> <spell id | 0>";
			}
			const auto actor = RE::TESForm::LookupByID<RE::Actor>(*local);
			const auto key = actor ? KeyOf(actor) : std::nullopt;
			if (!actor || !key || !Runs(*key)) {
				return std::format("error: {:08X} is no NPC this game runs", *local);
			}
			const bool voice = handWord == "voice";
			const auto hand = handWord == "left" ? NpcRules::Hand::kLeft : NpcRules::Hand::kRight;
			const auto holds = [&] {
				return voice ? HexOrNone(Gear::VoiceOf(actor)) : HexOrNone(actor->GetEquippedObject(hand == NpcRules::Hand::kLeft));
			};
			if (*id == 0) {
				if (voice) {
					Gear::SetVoice(actor, 0, false);
				} else if (const auto held = actor->GetEquippedObject(hand == NpcRules::Hand::kLeft); Gear::IsSpell(held)) {
					// DeselectSpell empties both hands of it: the other hand's, when it held the same, is put back.
					const bool other = actor->GetEquippedObject(hand != NpcRules::Hand::kLeft) == held;
					actor->DeselectSpell(held->As<RE::SpellItem>());
					if (other) {
						static_cast<void>(Gear::EquipOne(actor, held, hand == NpcRules::Hand::kLeft ? NpcRules::Hand::kRight : NpcRules::Hand::kLeft));
					}
				}
				std::size_t untaught = 0;
				for (auto it = armTaught.begin(); it != armTaught.end();) {
					const auto spell = it->first == actor->GetFormID() ? RE::TESForm::LookupByID<RE::SpellItem>(it->second) : nullptr;
					const bool held = spell && (actor->GetEquippedObject(false) == spell || actor->GetEquippedObject(true) == spell || Gear::VoiceOf(actor) == spell);
					if (spell && !held) {
						actor->RemoveSpell(spell);
						++untaught;
						it = armTaught.erase(it);
					} else {
						++it;
					}
				}
				return std::format("cleared {} holds={} untaught={}", handWord, holds(), untaught);
			}
			const auto form = RE::TESForm::LookupByID(*id);
			const auto spell = form && Gear::IsSpell(form) ? form->As<RE::SpellItem>() : nullptr;
			if (!spell && !(voice && form && form->Is(RE::FormType::Shout))) {
				return std::format("error: {:08X} is no spell{}", *id, voice ? ", power or shout" : "");
			}
			bool taught = false;
			if (spell && !actor->HasSpell(spell)) {
				actor->AddSpell(spell);
				armTaught.emplace(actor->GetFormID(), spell->GetFormID());
				taught = true;
			}
			if (voice) {
				if (!Gear::SetVoice(actor, *id, true)) {
					return std::format("error: the voice refused {:08X} (taught={})", *id, taught ? 1 : 0);
				}
			} else if (const auto why = Gear::EquipOne(actor, form, hand); !why.empty()) {
				return std::format("error: {} (taught={})", why, taught ? 1 : 0);
			}
			return std::format("armed {} {:08X} taught={} holds={}", handWord, *id, taught ? 1 : 0, holds());
		}

		// How many actors a stand-in or another game's NPC's copy commands here now (up: alive or raised; enabled), made as
		// the game ran (a summon) or of the load order (a raised corpse, a thrall).
		std::size_t MadeNow()
		{
			const auto lists = RE::ProcessLists::GetSingleton();
			std::size_t n = 0;
			if (!lists) {
				return n;
			}
			for (const auto* handles : { &lists->highActorHandles, &lists->middleHighActorHandles }) {
				for (const auto& handle : *handles) {
					const auto actor = handle.get();
					if (!actor || actor->IsDisabled() || actor->IsDeleted() || !Up(actor.get())) {
						continue;
					}
					const auto by = actor->GetCommandingActor();
					n += by && SpellRules::EndsMade(MadeByOf(by.get())) ? 1 : 0;
				}
			}
			return n;
		}

		// `npcs spells [<form id>]`: the counts, then each copy that holds or should hold a spell or a voice (its runner's
		// against its own, each hand judged: SpellRules::JudgeHand), its magicka and the casts its graph played, and each
		// NPC this game runs that holds one, with the casts it said. One NPC asked for is listed whatever it holds.
		std::string Spells(const std::vector<std::string_view>& a_words)
		{
			if (a_words.size() >= 2 && a_words[1] == "find") {
				return a_words.size() == 3 ? FindSpell(a_words[2]) : "error: usage: npcs spells find <aimed|self|summon|power>";
			}
			if (a_words.size() >= 2 && a_words[1] == "arm") {
				return Arm(a_words);
			}
			if (a_words.size() >= 2 && a_words[1] == "refuse") {
				if (a_words.size() != 3 || (a_words[2] != "on" && a_words[2] != "off")) {
					return "error: usage: npcs spells refuse <on|off>";
				}
				refuseCopyMagic = a_words[2] == "on";
				return std::format("refuse={}", refuseCopyMagic ? 1 : 0);
			}
			if (a_words.size() >= 2 && a_words[1] == "knows") {
				// Whether an actor (any: the rig asks of a copy before its console teaches it) knows a spell, a power or a
				// shout, so the step takes back only what it taught.
				const auto local = a_words.size() == 4 ? FormId(a_words[2]) : std::nullopt;
				const auto id = a_words.size() == 4 ? FormId(a_words[3]) : std::nullopt;
				if (!local || !id) {
					return "error: usage: npcs spells knows <local id> <spell id>";
				}
				const auto actor = RE::TESForm::LookupByID<RE::Actor>(*local);
				if (!actor) {
					return std::format("error: {:08X} is no actor", *local);
				}
				if (!Gear::IsMagic(*id)) {
					return std::format("error: {:08X} is no spell, power or shout", *id);
				}
				return std::format("knows={}", Gear::Knows(actor, *id) ? 1 : 0);
			}
			const auto only = a_words.size() == 2 ? FormId(a_words[1]) : std::nullopt;
			if (a_words.size() > 2 || (a_words.size() == 2 && !only)) {
				return "error: usage: npcs spells [<form id> | find <kind> | arm <local id> <right|left|voice> <spell id | 0> | knows <local id> <spell id> | refuse <on|off>]";
			}
			const auto  madeNow = MadeNow();
			std::string refused;
			for (std::size_t i = 1; i < copyMagicRefused.size(); ++i) {
				refused += std::format("{}{}:{}", refused.empty() ? "" : ",", SpellRules::CopyMagicName(static_cast<SpellRules::CopyMagic>(i)), copyMagicRefused[i].load());
			}
			std::uint64_t castsSent = 0;
			for (const auto& [key, npc] : loaded) {
				castsSent += npc.castsSent;
			}
			std::string   rows;
			std::size_t   others = 0;
			std::size_t   holding = 0;
			std::uint64_t played = 0;
			std::uint64_t turned = 0;
			std::array<std::size_t, 5> states{};
			{
				std::scoped_lock l{ copyLock };
				for (const auto& [key, copy] : copies) {
					if (!copy.othersRun || copy.actorId == 0) {
						continue;
					}
					++others;
					holding += copy.holdsMagic ? 1 : 0;
					played += copy.castsPlayed;
					turned += copy.castsRefused;
					const auto actor = copy.handle.get();
					if (!actor || actor->GetFormID() != copy.actorId) {
						continue;
					}
					const auto  gear = copy.gear.value_or(Protocol::NpcGear{});
					const auto  [right, left] = Gear::HeldObjects(actor.get());
					const auto  voice = Gear::VoiceOf(actor.get());
					const bool  spawned = copy.spawned;
					std::string hands;
					bool        magic = false;
					const auto  judge = [&](std::string_view a_name, std::uint32_t a_want, std::uint8_t a_bit, const RE::TESForm* a_held) {
						const auto held = a_held ? a_held->GetFormID() : 0u;
						const bool wantMagic = Gear::IsMagic(a_want);
						magic = magic || wantMagic || Gear::IsMagic(held);
						const auto state = SpellRules::JudgeHand(a_want, (gear.unnamed & a_bit) != 0, held, wantMagic, Gear::Knows(actor.get(), a_want), spawned);
						++states[static_cast<std::size_t>(state)];
						hands += std::format(" {}={:08X}/{:08X}:{}", a_name, a_want, held, SpellRules::HandName(state));
					};
					judge("right", gear.right, Protocol::kRightUnnamed, right);
					judge("left", gear.left, Protocol::kLeftUnnamed, left);
					judge("voice", gear.voice, Protocol::kVoiceUnnamed, voice);
					const bool asked = only && (*only == key.id || *only == copy.actorId);
					if ((!magic && !asked) || (only && !asked)) {
						continue;
					}
					const auto values = actor->AsActorValueOwner();
					rows += std::format(" | {:08X}{} local={:08X} role=copy runner={} mirror={} gear={}{} magicka={:.0f}/{:.0f} magickaBack={:.0f} castsPlayed={} castsRefused={} lastCast={}", key.id,
						key.IsSpawn() ? std::format(" spawner={}", key.spawner) : "", copy.actorId, copy.feed.runner, copy.mirror ? 1 : 0, copy.gear ? 1 : 0, hands,
						values ? values->GetActorValue(RE::ActorValue::kMagicka) : 0.0f, actor->GetActorValueMax(RE::ActorValue::kMagicka), copy.magickaBack, copy.castsPlayed,
						copy.castsRefused, copy.lastCast.empty() ? "none" : copy.lastCast);
				}
			}
			for (const auto& [key, npc] : loaded) {
				if (!Runs(key)) {
					continue;
				}
				const auto actor = npc.handle.get();
				if (!actor || actor->GetFormID() != npc.id) {
					continue;
				}
				const bool asked = only && (*only == key.id || *only == npc.id);
				if ((only && !asked) || (!asked && !Gear::HoldsMagic(actor.get()))) {
					continue;
				}
				const auto [right, left] = Gear::HeldObjects(actor.get());
				rows += std::format(" | {:08X}{} local={:08X} role=run right={} left={} voice={} castsSent={}", key.id, key.IsSpawn() ? std::format(" spawner={}", key.spawner) : "", npc.id,
					HexOrNone(right), HexOrNone(left), HexOrNone(Gear::VoiceOf(actor.get())), npc.castsSent);
			}
			return std::format("spells copies={} holding={} hands=shown:{},lacks:{},unnamed:{},differs:{} castsPlayed={} castsRefused={} castsSent={} voicesSet={} voicesLacked={} "
							   "magickaTopUps={} refuse={} refused={} madeEnded={} madeDispelled={} madeRemoved={} madeRaised={} madeQuiet={} handRedresses={} madeNow={}{}",
				others, holding, states[static_cast<std::size_t>(SpellRules::Hand::kShown)], states[static_cast<std::size_t>(SpellRules::Hand::kLacks)],
				states[static_cast<std::size_t>(SpellRules::Hand::kUnnamed)], states[static_cast<std::size_t>(SpellRules::Hand::kDiffers)], played, turned, castsSent, counts.voicesSet,
				counts.voicesLacked, counts.magickaTopUps, refuseCopyMagic ? 1 : 0, refused, counts.madeEnded, counts.madeDispelled, counts.madeRemoved, counts.madeRaised, counts.madeQuiet, counts.handRedresses, madeNow, rows);
		}
	}

	std::string Swim()
	{
		constexpr std::size_t MAX_SWIM_LISTED = 8;
		std::size_t           swimming = 0;  // copies whose runner's newest state drawn has them swimming
		std::size_t           under = 0;
		std::size_t           shown = 0;  // ... shown swimming (their graph told so)
		std::uint64_t         taken = 0, refused = 0, refloats = 0;
		std::string           list;
		std::size_t           listed = 0;
		std::scoped_lock      l{ copyLock };
		for (const auto& [key, copy] : copies) {
			taken += copy.swimTaken;
			refused += copy.swimRefused;
			refloats += copy.refloats;
			if (!copy.hasDrawn) {
				continue;
			}
			const auto actor = copy.handle.get();
			const bool here = actor && actor->GetFormID() == copy.actorId;
			const bool runnerSwims = (copy.lastDrawn.flags & Protocol::kSwimming) != 0;
			const bool walks = !here || RemotePlayers::SwimsAsMode(actor.get());
			// Listed: each copy whose runner has it swimming, and each copy of a race that does not walk (a fish, never
			// given the engine's swim start: the rig checks swimTaken=0).
			if (!runnerSwims && walks) {
				continue;
			}
			if (runnerSwims) {
				++swimming;
				under += (copy.lastDrawn.flags & Protocol::kUnderwater) != 0 ? 1 : 0;
				shown += copy.shown.swimming ? 1 : 0;
			}
			if (listed < MAX_SWIM_LISTED) {
				// What the engine says of it: its actor state's swimming bit (SetSwimming's alone) and its character
				// controller's state (5 is swimming).
				int   engineSwimming = -1;
				int   charState = -1;
				int   waterRef = -1;
				float submerged = -1.0f;
				float gap = -1.0f;
				if (here) {
					waterRef = Water::HeldByWater(actor.get()) ? 1 : 0;
					if (const auto cell = actor->GetParentCell()) {
						const float level = actor->GetSubmergedLevel(actor->GetPositionZ(), cell);
						submerged = std::isfinite(level) ? level : -1.0f;
					}
					const auto p = actor->GetPosition();
					gap = std::hypot(p.x - copy.lastDrawn.x, p.y - copy.lastDrawn.y, p.z - copy.lastDrawn.z);
					const auto state = actor->AsActorState();
					engineSwimming = state && state->IsSwimming() ? 1 : 0;
					if (const auto controller = actor->GetCharController()) {
						charState = static_cast<int>(std::to_underlying(controller->context.currentState));
					}
				}
				list += std::format(" | copy {:08X}{} base={:08X} walks={} runnerSwims={} shown={} under={} engineSwimming={} charState={} swimTaken={} swimRefused={} swimNone={}"
									" refloats={} drift={:.0f} z={} runnerZ={:.0f} depthErr={} waterRef={} submerged={:.2f} gap={:.0f}",
					key.id, key.IsSpawn() ? std::format(" spawner={}", key.spawner) : "", copy.base, walks ? 1 : 0, runnerSwims ? 1 : 0,
					copy.shown.swimming ? "w" : "-", (copy.lastDrawn.flags & Protocol::kUnderwater) != 0 ? 1 : 0, engineSwimming, charState, copy.swimTaken,
					copy.swimRefused, copy.swimNone, copy.refloats, copy.drift, here ? std::format("{:.0f}", actor->GetPositionZ()) : "none", copy.lastDrawn.z,
					here ? std::format("{:.0f}", actor->GetPositionZ() - copy.lastDrawn.z) : "none", waterRef, submerged, gap);
				++listed;
			}
		}
		return std::format(" | copies swimming={} under={} shownSwimming={} swimTaken={} swimRefused={} refloats={}{}", swimming, under, shown, taken,
			refused, refloats, list);
	}
}
