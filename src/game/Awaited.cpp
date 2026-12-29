#include "game/Awaited.h"

#include "ActionLog.h"
#include "game/AwaitedRule.h"
#include "game/Console.h"
#include "game/Keeps.h"
#include "game/LocalPlayer.h"
#include "game/NpcSync.h"
#include "game/QuestSync.h"
#include "game/RemotePlayers.h"
#include "game/Scenes.h"

#include <array>
#include <format>
#include <string>
#include <string_view>
#include <vector>

namespace Awaited
{
	namespace
	{
		using AwaitedRule::Clock;
		using AwaitedRule::ROWS;

		constexpr auto LOOK_EVERY = std::chrono::seconds{ 1 };

		std::array<AwaitedRule::Watch, ROWS.size()> watches;
		AwaitedRule::LessonWatch                    lesson;
		AwaitedRule::Bitten                         bitten;  // of the session: a load forgets it not
		Clock::time_point                           nextLook{};
		std::uint32_t                               placed = 0;

		template <class T>
		T* FormOf(const AwaitedRule::Row& a_row, std::uint32_t a_id)
		{
			const auto data = a_id != 0 ? RE::TESDataHandler::GetSingleton() : nullptr;
			return data ? data->LookupForm<T>(a_id, a_row.plugin) : nullptr;
		}

		AwaitedRule::Seen Look(const AwaitedRule::Row& a_row, RE::Actor* a_who, RE::TESObjectREFR* a_marker)
		{
			AwaitedRule::Seen out;
			const auto quest = QuestSync::StagesHere(a_row.quest, a_row.from, a_row.brought);
			const auto later = QuestSync::StagesHere(a_row.later, a_row.until, 0);
			if (!quest || !(quest->first || quest->second) || !later || !a_who || !a_marker) {
				return out;
			}
			out.from = quest->first;
			out.brought = quest->running && quest->second;
			const auto scene = FormOf<RE::BGSScene>(a_row, a_row.scene);
			out.behind = scene && scene->isPlaying && scene->currentPhaseIndex < a_row.ends && !Scenes::LedElsewhere(a_who);
			out.past = later->first || later->current >= a_row.until;
			out.there = !a_who->IsDeleted() && !a_who->IsDead();
			out.off = a_who->IsDisabled();
			out.friends = NpcSync::OthersCopy(a_who);
			if (a_who->GetWorldspace() == a_marker->GetWorldspace()) {
				out.away = a_who->GetPosition().GetDistance(a_marker->GetPosition());
			}
			return out;
		}

		AwaitedRule::Lesson LookLesson()
		{
			const auto story = QuestSync::StagesHere(AwaitedRule::LESSON_STORY, AwaitedRule::LESSON_TAKEN, AwaitedRule::LESSON_OVER);
			const auto taught = QuestSync::StagesHere(AwaitedRule::LESSON, AwaitedRule::LESSON_BEGUN, 0);
			if (!story || !taught) {
				return {};
			}
			AwaitedRule::Lesson out{ .taken = story->running && story->first, .over = story->second, .ours = taught->running || taught->first };
			if (out.taken && !out.over && !out.ours) {
				std::vector<AwaitedRule::Bitten::Player> others;
				for (const auto& one : RemotePlayers::Friends()) {
					others.push_back({ one.id, one.name, RemotePlayers::Vampire(one.id) });
				}
				out.friends = !others.empty();
				out.gone = bitten.Gone(others);
			}
			return out;
		}
	}

	void Frame()
	{
		const auto now = Clock::now();
		if (now < nextLook) {
			return;
		}
		const auto ui = RE::UI::GetSingleton();
		if (!LocalPlayer::InWorld() || (ui && ui->GameIsPaused())) {
			return;
		}
		nextLook = now + LOOK_EVERY;
		if (lesson.Look(LookLesson())) {
			const auto why = Console::Run(std::format("setstage {} {}", AwaitedRule::LESSON_STORY, AwaitedRule::LESSON_OVER));
			logs::info("Quests: {} {} is done here and {} never began, for the one Harkon bit is not here to end it: {} is set here{}{}", AwaitedRule::LESSON_STORY,
				AwaitedRule::LESSON_TAKEN, AwaitedRule::LESSON, AwaitedRule::LESSON_OVER, why.empty() ? "" : ", which did not run: ", why);
		}
		for (std::size_t k = 0; k < ROWS.size(); ++k) {
			const auto& row = ROWS[k];
			const auto  who = FormOf<RE::Actor>(row, row.ref);
			const auto  marker = FormOf<RE::TESObjectREFR>(row, row.marker);
			const auto  seen = Look(row, who, marker);
			switch (watches[k].Look(row, seen, now)) {
			case AwaitedRule::Do::kNothing:
				break;
			case AwaitedRule::Do::kPlace: {
				ActionLog::Did("move to a reference", who);
				who->MoveTo(marker);  // while they are off still, as the quest's own scripts do
				const bool on = !seen.off || Keeps::Enable(who);
				++placed;
				if (watches[k].Tries() > AwaitedRule::MOST_TRIES) {
					break;  // once a minute from now on: said already
				}
				logs::info("Quests: {} ({:08X}) was {} here though {} {} is done: a friend's game brought them, so ours is put where they wait{}", row.what, who->GetFormID(),
					seen.off ? "off" : "somewhere else", row.quest, row.from, on ? "" : " (the script engine took no call to switch them on)");
				break;
			}
			case AwaitedRule::Do::kSetStage: {
				const auto why = Console::Run(std::format("setstage {} {}", row.quest, row.from));
				logs::info("Quests: {} {} was done for {} s of play and {} is off here: whoever had them there is gone, so {} is set here{}{}", row.quest, row.brought,
					AwaitedRule::STAGE_LOOKS, row.what, row.from, why.empty() ? "" : ", which did not run: ", why);
				break;
			}
			case AwaitedRule::Do::kEndScene: {
				const bool asked = Keeps::EndScene(FormOf<RE::BGSScene>(row, row.scene));
				logs::info("Quests: the scene {:08X} of {} stood still here though its {} is done: ended, so that {} can be talked to{}", row.scene, row.quest, row.from, row.what,
					asked ? "" : " (the script engine took no call)");
				break;
			}
			}
		}
	}

	void Heard(std::string_view a_quest, std::uint16_t a_stage, std::uint32_t a_playerId, bool a_ours)
	{
		if (a_stage != AwaitedRule::LESSON_TAKEN || a_quest != AwaitedRule::LESSON_STORY) {
			return;
		}
		if (a_ours) {
			bitten.WeTook();
		} else if (a_playerId != 0) {
			bitten.Took(a_playerId, RemotePlayers::NameOf(a_playerId));
		}
	}

	void Clear()
	{
		bitten = {};
	}

	void ForgetWorld()
	{
		watches = {};
		lesson = {};
		nextLook = {};
	}

	std::string Describe()
	{
		return std::format("placed={}", placed);
	}
}
