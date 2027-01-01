#include "game/QuestSync.h"

#include "Config.h"
#include "FormIds.h"
#include "Protocol.h"
#include "Text.h"
#include "game/LocalPlayer.h"
#include "game/QuestRules.h"
#include "game/QuestRunRules.h"
#include "game/QuestSyncParts.h"
#include "game/RemotePlayers.h"
#include "game/SideQuests.h"
#include "game/SideRows.h"
#include "game/SideScripts.h"
#include "game/StoryLives.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <format>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// One side for the group, in the stories with two (SideRows.h, SideRules.h). The main thread.
namespace QuestSync
{
	inline namespace Parts
	{
		// The stories with two sides (SideRows.h): the group takes one.
		SideRules::SideWatch           sides;
		std::set<std::uint32_t>        sidesApart;    // the quests that are our player's own for it now
		std::optional<bool>            sidesOn;       // the host's game: whether the rule was on as its rows were said
		std::optional<bool>            sidesAsked;    // ... the developer channel's word on that, over the setting's
		StoryLives::Named              leaders;       // whom the records of those stories' quests name (NoteLeaders)
		std::set<std::uint32_t>        guarded;       // who was essential here in this session, by their own id or their base's
		std::vector<Protocol::SideAsk> sideAsks;      // our player is about to choose: to say
		std::vector<std::string>       sideNotices;   // to show
		std::vector<StageEvent>        sideHeld;      // what our own world did in a story whose answer is not here yet (HoldForSides)
		// ... and the two-sided stories of mods, found in their quests' scripts a few quests a frame (StepSideScan)
		std::size_t                    sideScan = 0;       // how far, in the catalog
		double                         sideScanMs = 0;     // the time it took the game's own thread
		bool                           sideRead = false;   // its scripts are with the reading thread, or read
		std::vector<SideQuests::Fragment> sideFragments;
		std::vector<Protocol::SideMark>  modSides;

		// ---- one side for the group (SideRows.h) ----

		bool OneSideOn() { return sidesAsked.value_or(Config::Get().oneSide); }

		// Whom the quests of the stories name as theirs in their records (StoryLives.h): a reference forced into an alias, or the unique
		// actor an alias is of. Not a job that runs again and again (a siege, whose aliases name half a hold's court): it
		// holds its people only while it runs, which StoryHolds sees. A set of no stories leaves the last one's be, for who stands apart then.
		void NoteLeaders()
		{
			if (sides.Marks().empty()) {
				return;
			}
			leaders.Clear();
			std::set<std::uint32_t> done;
			for (const auto& mark : sides.Marks()) {
				const auto it = byId.find(mark.questId);
				if (it == byId.end() || catalog[it->second].record != Class::kShared || !done.insert(mark.questId).second) {
					continue;
				}
				const auto quest = catalog[it->second].quest;
				RE::BSReadLockGuard l{ quest->aliasAccessLock };
				for (const auto* alias : quest->aliases) {
					if (!alias || !IsRefAlias(alias)) {
						continue;
					}
					const auto& fill = static_cast<const RE::BGSRefAlias*>(alias)->fillData;
					if (FillTypeOf(alias) == QuestRunRules::FillType::kForced) {
						const auto ref = fill.forced.forcedRef.get();
						if (const auto actor = ref ? ref->As<RE::Actor>() : nullptr) {
							leaders.Add(actor->GetFormID(), mark.questId);
							if (const auto base = actor->GetActorBase(); base && base->IsEssential()) {
								guarded.insert(actor->GetFormID());  // also of one our player has not met yet
							}
						}
					} else if (FillTypeOf(alias) == QuestRunRules::FillType::kUniqueActor && fill.uniqueActor.uniqueActor) {
						leaders.Add(fill.uniqueActor.uniqueActor->GetFormID(), mark.questId);
						if (fill.uniqueActor.uniqueActor->IsEssential()) {
							guarded.insert(fill.uniqueActor.uniqueActor->GetFormID());
						}
					}
				}
			}
			logs::info("Quests: the records of the stories with two sides name {} people of theirs", leaders.Size());
		}

		// The host's game: the stories with two sides, those of the game and its add-ons and those found in mods.
		void SaySideRows(const SendFn& a_send)
		{
			sidesOn = OneSideOn();
			std::vector<Protocol::SideMark> marks;
			if (*sidesOn) {
				std::vector<std::pair<std::string, std::uint32_t>> names;
				for (const auto& known : catalog) {
					if ((known.record == Class::kShared || known.record == Class::kRadiant) && QuestRules::OfAuditedMaster(known.quest->GetFormID())) {
						names.emplace_back(EditorId(known.quest), known.quest->GetFormID());
					}
				}
				std::vector<std::pair<std::string_view, std::uint32_t>> quests;
				for (const auto& [name, id] : names) {
					quests.emplace_back(name, id);
				}
				marks = SideRules::MarksOf(quests);
				marks.insert(marks.end(), modSides.begin(), modSides.end());
			}
			sides.Rows({ true, marks });
			NoteLeaders();
			for (auto& packet : Protocol::SideRowBatches(marks)) {
				a_send(std::move(packet));
			}
			logs::info("Quests: one side for the group is {}: {} stories with two sides ({} of mods)", *sidesOn ? "on" : "off", SideRules::Stories(marks),
				*sidesOn && !modSides.empty() ? SideRules::Stories(marks) - SideRules::kStories : 0);
		}

		// Two quests of a mod that shut each other are a story with two sides too (SideScripts.h). Looked for once in a game: a few
		// quests a frame are asked which scripts their stages run, the thread that reads ahead reads those from their files, and
		// then the quests they speak of are looked up. True: some stories were found, now that all are read.
		bool StepSideScan()
		{
			constexpr int A_FRAME = 4;
			const auto    began = Clock::now();
			const auto    spent = [&] { sideScanMs += std::chrono::duration<double, std::milli>(Clock::now() - began).count(); };
			if (sideScan < catalog.size()) {
				for (int n = 0; sideScan < catalog.size() && n < A_FRAME; ++sideScan) {
					const auto& known = catalog[sideScan];
					const auto  id = known.quest->GetFormID();
					// ... and one the game may start again is no choice for good: two such that end each other take turns
					if (known.record != Class::kShared || QuestRules::OfAuditedMaster(id) || FormIds::IsRuntime(id) || !SideScripts::ForGood(known.quest->data.flags.underlying())) {
						continue;
					}
					++n;
					std::size_t walked = 0;
					for (auto node = reinterpret_cast<const StageNode*>(&known.quest->executedStages); node && walked < MAX_STAGES; node = node->next, ++walked) {
						// a quest's start-up stage is no choice: two quests of which one runs at a time are not two sides
						if (!node->stage || node->stage->data.flags.any(RE::QUEST_STAGE_DATA::Flag::kStartUpStage)) {
							continue;
						}
						std::uint8_t items = 0;
						for (auto at = ItemsOf(node->stage); at && items < 32; at = at->next) {
							++items;
						}
						std::ranges::move(SideQuests::FragmentsOf(id, node->stage->data.index, items), std::back_inserter(sideFragments));
					}
				}
				spent();
				return false;
			}
			if (!std::exchange(sideRead, true)) {
				SideQuests::Read(std::exchange(sideFragments, {}));
			}
			const auto read = SideQuests::Take();
			if (!read) {
				return false;
			}
			std::vector<SideScripts::Shuts> shuts;
			for (const auto& one : read->found) {
				const auto quest = QuestOf(one.fragment.quest);
				for (const auto& set : one.sets) {
					const auto to = quest ? QuestOf(SideQuests::QuestIn(*quest, one.fragment.script, set.property)) : nullptr;
					if (!to || to == quest) {
						continue;
					}
					const auto stages = Stages(to);
					const auto it = std::ranges::find(stages, set.stage, &StageRead::index);
					if (it != stages.end() && (it->ends || it->shutDown)) {
						shuts.push_back({ one.fragment.quest, one.fragment.stage, to->GetFormID() });
					}
				}
			}
			modSides = SideScripts::Stories(shuts, SideRules::kStories);
			spent();
			logs::info("Quests: looked for mods' stories with two sides: {} marks; {} scripts read in {:.1f} ms on the reading thread, {:.1f} ms of the game's own in all",
				modSides.size(), read->scripts, read->ms, sideScanMs);
			for (const auto& mark : modSides) {
				if (mark.kind == Protocol::SideMark::kCommitA || mark.kind == Protocol::SideMark::kCommitB) {
					logs::info("Quests: {} stage {} is a choice of side {} in a mod's story with two (it shuts the other's quest, and that one this)", QuestName(mark.questId), mark.stage,
						mark.kind == Protocol::SideMark::kCommitA ? "A" : "B");
				}
			}
			return !modSides.empty();
		}

		// What our world is on, said when it is another or an oath was made: before any word of ours on a quest that follows it.
		void SaySides(const SendFn& a_send, Clock::time_point a_now)
		{
			const auto said = sides.Step([](std::uint32_t a_quest, std::uint16_t a_stage) {
				const auto quest = QuestOf(a_quest);
				return quest && StageDone(quest, a_stage);
			}, a_now);
			if (!said) {
				return;
			}
			a_send(Protocol::Encode(*said));
			// ... and the stages that make it so, right behind it: the server takes a side only with them
			std::vector<Entry> made;
			for (const auto& mark : sides.Proof()) {
				made.push_back({ mark.questId, Entry::kStage, mark.stage, 0 });
				(void)view.Offer(made.back());  // its event, read next, says it no second time
			}
			for (auto& packet : Protocol::Batches(made, Protocol::MessageType::kQuests)) {
				a_send(std::move(packet));
			}
		}

		// The events to read now: those of a story whose answer is still to come wait for it. An oath starts its side's next
		// quest within its own stage, and in a tie with another player's that quest is our player's own: nothing of it is said
		// or asked of the host's game before it is known.
		std::vector<StageEvent> HoldForSides(std::vector<StageEvent> a_events)
		{
			auto all = std::exchange(sideHeld, {});
			std::ranges::move(a_events, std::back_inserter(all));
			std::vector<StageEvent> now;
			for (const auto& event : all) {
				if (sides.Waits(event.quest) && sideHeld.size() < MAX_QUEUED) {
					sideHeld.push_back(event);
				} else {
					now.push_back(event);
				}
			}
			return now;
		}

		// The quests of a story whose other side the group took are our player's own, all of them, those both sides have too:
		// here they are neither made nor said nor stopped, and go on as in play alone. On one side again, they are the session's.
		void ApplySides(Clock::time_point a_now)
		{
			if (host || sides.Waits()) {
				return;  // the host's world is the session's; not known yet: as it was
			}
			auto now = sides.ApartQuests();
			if (now == sidesApart) {
				return;
			}
			const auto before = std::exchange(sidesApart, std::move(now));
			Reclass();
			std::size_t own = 0;
			for (const auto id : sidesApart) {
				if (!before.contains(id)) {
					ForgetQuest(id);
					follower.OwnNow(id);
					++own;
				}
			}
			std::vector<RE::TESQuest*> back;
			for (const auto id : before) {
				const auto quest = sidesApart.contains(id) ? nullptr : QuestOf(id);
				if (quest && (ClassOf(quest) == Class::kShared || ClassOf(quest) == Class::kRadiant)) {
					back.push_back(quest);
				}
			}
			logs::info("Quests: the group's side in a story: {} quests are our player's own from now on, {} are the session's again", own, back.size());
			if (!back.empty()) {
				SharedAgain(back, a_now);
			}
		}

		// The names our player reads.
		std::string SideName(std::uint8_t a_story, std::uint8_t a_side)
		{
			const bool a = a_side == Protocol::kSideA;
			switch (a_story) {
			case SideRules::kCivilWar:
				return Text::Get(a ? "side.legion" : "side.stormcloaks");
			case SideRules::kDawnguard:
				return Text::Get(a ? "side.vampires" : "side.dawnguard");
			case SideRules::kThirsk:
				return Text::Get(a ? "side.nords" : "side.rieklings");
			default:
				break;
			}
			const auto quest = QuestOf(sides.QuestOf(a_story, a_side));
			const auto name = quest ? quest->GetFullName() : nullptr;
			return name && *name ? std::string{ name } : quest ? EditorId(quest) : std::string{ "?" };
		}
		std::string StoryName(std::uint8_t a_story) { return std::format("{} / {}", SideName(a_story, Protocol::kSideA), SideName(a_story, Protocol::kSideB)); }

		// Our player's asks said, and what there is to tell them shown.
		void StepSideNotices(const SendFn& a_send)
		{
			for (const auto& ask : std::exchange(sideAsks, {})) {
				a_send(Protocol::Encode(ask));
			}
			for (const auto& text : std::exchange(sideNotices, {})) {
				NoteThread();
				RE::SendHUDMessage::ShowHUDMessage(text.c_str(), nullptr, false);
				logs::info("Quests: our player is told about the sides of a story");
			}
		}
	}

	void HeardSideRows(const Protocol::SideRows& a_rows)
	{
		if (host) {
			return;
		}
		sides.Rows(a_rows);
		NoteLeaders();
		logs::info("Quests: the host's game has {} stories with two sides, of which the group takes one", SideRules::Stories(sides.Marks()));
		ApplySides(Clock::now());  // none: every quest is as without the rule
	}

	void HeardSides(const Protocol::Sides& a_sides)
	{
		const auto now = Clock::now();
		const auto news = sides.Heard(a_sides, now);
		if (host) {
			if (sides.AnyApart()) {
				// a friend's oath was heard a moment before our player's own, the other way. This game's world is the session's: it
				// says all of it anew, its side with it, as after a load
				logs::info("Quests: a friend took the other side in the moment our player took theirs: the host's world is the session's, so its quests are said again");
				Forget();
				keeper.Forsake();
				rebase = true;
				sayWorld = true;
				addsWorld = false;
				return;
			}
		}
		ApplySides(now);
		for (const auto& one : news.chosen) {
			sideNotices.push_back(Text::Format("side.chosen", { { "side", SideName(one.story, one.side) } }));
		}
		for (const auto& one : news.sworn) {
			sideNotices.push_back(Text::Format("side.sworn", { { "side", SideName(one.story, one.side) } }));
			logs::info("Quests: our player has come to the group's side {} in story {}", one.side, one.story);
		}
		for (const auto& one : news.alone) {
			sideNotices.push_back(Text::Format("side.alone", { { "sides", StoryName(one.story) } }));
			logs::info("Quests: the group is on no side in story {} and our player on one: that story is their own until the group has theirs", one.story);
		}
		for (const auto& one : news.apart) {
			sideNotices.push_back(Text::Format("side.apart", { { "side", SideName(one.story, one.side) } }));
			logs::info("Quests: the group is on side {} in story {} and our player on the other: that story is their own", one.side, one.story);
		}
	}

	bool AnyStoryPeople()
	{
		return ourId != 0 && leaders.Size() != 0;
	}

	StoryLives::Hold StoryHolds(RE::Actor* a_actor, bool a_essential)
	{
		StoryLives::Hold out;
		if (!a_actor || !AnyStoryPeople()) {
			return out;
		}
		const auto id = a_actor->GetFormID();
		const auto base = a_actor->GetActorBase();
		const auto baseId = base ? base->GetFormID() : 0;
		if (a_essential) {
			guarded.insert(id);
		}
		out.guarded = guarded.contains(id) || guarded.contains(baseId);
		out.together = sidesApart.empty();
		const auto by = [&](std::uint32_t a_quest) { out.By(sides.WhoseIs(a_quest), sides.Together(a_quest)); };
		leaders.Each(id, baseId, by);
		if (const auto held = a_actor->extraList.GetByType<RE::ExtraAliasInstanceArray>()) {
			RE::BSReadLockGuard l{ held->lock };
			for (const auto* instance : held->aliases) {
				if (instance && instance->quest) {
					by(instance->quest->GetFormID());
				}
			}
		}
		return out;
	}

	void HeardSideAsk(const Protocol::SideAsk& a_ask)
	{
		const auto name = a_ask.playerId == ourId ? LocalPlayer::CharacterName() : RemotePlayers::NameOf(a_ask.playerId);
		if (name.empty()) {
			return;  // no name for them (gone already): the line would say nobody
		}
		sideNotices.push_back(Text::Format(a_ask.crown ? "side.crown" : "side.ask", { { "player", name }, { "sides", StoryName(a_ask.story) } }));
	}
}
