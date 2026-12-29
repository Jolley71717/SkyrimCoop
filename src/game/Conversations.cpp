#include "game/Conversations.h"

#include "Config.h"
#include "MainThread.h"

#include "DevLine.h"
#include "FormIds.h"
#include "Numbers.h"
#include "Text.h"
#include "TokenBucket.h"
#include "game/EntryHook.h"
#include "game/GameThread.h"
#include "game/LineSounds.h"
#include "game/LocalPlayer.h"
#include "game/NpcSync.h"
#include "game/RemotePlayers.h"
#include "game/SubtitleTime.h"
#include "game/TalkRules.h"
#include "game/WorldObjects.h"

#include <Windows.h>  // TryEnterCriticalSection: the menu's own lock (ReadTopic)

// windows.h names GetObject a macro (GetObjectA); BGSDefaultObjectManager::GetObject is the engine's own.
#ifdef GetObject
#	undef GetObject
#endif

namespace Conversations
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		using Sounds = LineSounds<RE::BSSoundHandle>;
		using Protocol::Line;

		constexpr std::uint32_t VOICE_FLAGS = 0x10;     // a 3D sound, heard from where it is (as F4Multiplayer's lines)
		constexpr std::uint32_t VOICE_PRIORITY = 128;
		constexpr std::uint16_t VOICE_CUT_MS = 100;     // a speaker's next line fades the one before out this fast
		constexpr std::size_t   MAX_VOICE_READ = 4u << 20;
		constexpr auto          CUT_LOG_EVERY = 30s;
		constexpr auto          CHECK_LISTED = 200ms;   // a subtitle we added is looked for again this much later
		constexpr std::uint64_t MAX_SUBTITLE_DROPS = 3;  // the engine dropped this many of ours: notices for the session
		constexpr std::size_t   MAX_QUEUED = 256;
		constexpr float         PICK_RANGE = 1500.0f;    // `talk pick`: NPCs this near our player
		constexpr auto          BEGUN_FOR_END = 60s;     // a line's info, when its response is not found: the one begun this lately

		// ---- the topic events (the sink only queues; the tick reads them) -----------------------------------------------

		struct TopicEvent
		{
			std::uint32_t speaker = 0;
			std::uint32_t info = 0;
			bool          begin = true;
		};

		std::mutex              queueLock;
		std::vector<TopicEvent> queue;
		std::uint64_t           eventsDropped = 0;  // under queueLock
		std::atomic<std::uint64_t> eventsSeen{ 0 };

		void Queue(const TopicEvent& a_event)
		{
			std::lock_guard lock{ queueLock };
			if (queue.size() >= MAX_QUEUED) {
				++eventsDropped;
				return;
			}
			queue.push_back(a_event);
		}

		std::vector<TopicEvent> TakeQueue()
		{
			std::lock_guard lock{ queueLock };
			return std::exchange(queue, {});
		}

		// A row of the Dialogue Menu clicked by our player: the engine's own handler of the menu's TopicClicked (AE +92AB70,
		// ID 51509; SE +8761F0, ID 50615) makes it the selected row (AE +5EE6D0, ID 35269; SE +56E5F0, ID 34444) and plays it
		// out, all under the manager's lock. Nothing else calls that select: the topics the engine goes on to by itself, or
		// opens a talk with, are played out without it (its callers, read in both versions). So its call is the click.
		using SelectRowFn = bool (*)(RE::MenuTopicManager*, std::int32_t);
		SelectRowFn                originalSelectRow = nullptr;
		std::vector<std::string>   clickedRows;  // under queueLock: the words of the rows clicked, until the tick takes them

		bool SelectRow(RE::MenuTopicManager* a_topics, std::int32_t a_row)
		{
			const bool selected = originalSelectRow(a_topics, a_row);
			if (selected && a_topics && a_topics->selectedResponseNode && a_topics->selectedResponseNode->item) {
				const auto text = a_topics->selectedResponseNode->item->topicText.c_str();
				std::lock_guard lock{ queueLock };
				if (clickedRows.size() < TalkRules::Clicks::MAX) {
					clickedRows.emplace_back(text ? text : "");
				}
			}
			return selected;
		}

		std::vector<std::string> TakeClicks()
		{
			std::lock_guard lock{ queueLock };
			return std::exchange(clickedRows, {});
		}

		class Sink : public RE::BSTEventSink<RE::TESTopicInfoEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::TESTopicInfoEvent* a_event, RE::BSTEventSource<RE::TESTopicInfoEvent>*) override
			{
				if (a_event && a_event->speakerRef) {
					++eventsSeen;
					Queue({ a_event->speakerRef->GetFormID(), a_event->topicInfoFormID, a_event->type.get() == RE::TESTopicInfoEvent::TopicInfoEventType::kTopicBegin });
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		Sink sink;

		// The actor our player activated last, and when (TalkRules::TalkTarget): its greeting begins on that activation,
		// before the Dialogue Menu is open with it. The event comes on the main thread; kept under queueLock all the same.
		std::uint32_t     activated = 0;  // under queueLock
		Clock::time_point activatedAt{};  // under queueLock

		class ActivateSink : public RE::BSTEventSink<RE::TESActivateEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::TESActivateEvent* a_event, RE::BSTEventSource<RE::TESActivateEvent>*) override
			{
				if (!a_event || !a_event->objectActivated || !a_event->actionRef) {
					return RE::BSEventNotifyControl::kContinue;
				}
				const auto by = a_event->actionRef->As<RE::Actor>();
				const auto actor = a_event->objectActivated->As<RE::Actor>();
				// Our player's activation of a living actor while standing (a sneak's opens its pockets: no talk).
				if (!by || !by->IsPlayerRef() || by->IsSneaking() || !actor || actor->IsPlayerRef() || actor->IsDead()) {
					return RE::BSEventNotifyControl::kContinue;
				}
				std::lock_guard lock{ queueLock };
				activated = actor->GetFormID();
				activatedAt = Clock::now();
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		ActivateSink activateSink;
		bool         installed = false;

		// The actor our player activated last, and how long ago (0: none).
		std::pair<std::uint32_t, Clock::duration> Activated(Clock::time_point a_now)
		{
			std::lock_guard lock{ queueLock };
			return { activated, activated != 0 ? a_now - activatedAt : Clock::duration::zero() };
		}

		// ---- what is counted (the dev line `talk`) -----------------------------------------------------------------------

		struct Counts
		{
			// our talk
			std::uint64_t said = 0;         // NPC lines sent
			std::uint64_t playerLines = 0;  // our player's topics sent
			std::uint64_t ends = 0;
			std::uint64_t talks = 0;        // talk words said to the session
			std::uint64_t busyRefused = 0;  // a greeting of an NPC another player talks with: left to run, kept home
			std::uint64_t busyClosed = 0;   // our talk with an NPC another player talks with, ended
			std::uint64_t primed = 0;       // a subtitle already up when the watch turned to its speaker: not sent
			std::uint64_t endsOther = 0;    // an end of another topic info than the line's: not its end
			std::uint64_t topicUnlisted = 0;  // a picked topic the engine holds with no info (+5ED830 built none): not read
			std::uint64_t topicBusy = 0;      // the menu's lock held elsewhere: the topic read next tick
			std::uint64_t menuNoSpeaker = 0;  // a Dialogue Menu open with no speaker (MenuTopicManager::speaker)
			std::uint64_t noSpeakerWaited = 0;  // of them, those the game had still a speaker to give (StillToStart)
			std::uint64_t noSpeakerShut = 0;  // such a menu shut as the engine shuts one (TalkRules::Speakerless)
			// friends' lines
			std::uint64_t heard = 0;        // an NPC's lines
			std::uint64_t heardTalker = 0;  // the talker's own (the topics they pick)
			std::uint64_t subtitled = 0;  // shown in the subtitle area (still listed CHECK_LISTED after)
			std::uint64_t noticed = 0;
			std::uint64_t dropped = 0;    // added to the subtitle area and gone at once: shown as a notice instead
			std::uint64_t voiced = 0;
			std::uint64_t missing = 0;    // no recording of that path here
			std::uint64_t unplayed = 0;   // a recording here the audio manager would not play
			std::uint64_t silent = 0;     // this game's sound is off
			std::uint64_t farAway = 0;
			std::uint64_t selfOther = 0;  // a friend's line shown over another line our copy of its speaker says itself
			std::uint64_t noSpeaker = 0;  // an NPC named that this game has, not loaded here
			std::uint64_t repeats = 0;
			std::uint64_t tooMany = 0;
			std::uint64_t cutLong = 0;
			std::uint64_t cutCrowded = 0;
			std::uint64_t cutEnded = 0;
		};
		Counts counts;

		// Lines said near a player (kNear; the dev line `lines`).
		struct LineCounts
		{
			// ours: begun by an actor near us (its talking edge), and what came of it
			std::uint64_t begun = 0;
			std::uint64_t sent = 0;
			std::uint64_t sentVoiced = 0;  // with a recording's path
			std::uint64_t repeat = 0;      // the same words again within NearWatch::REPEAT
			std::uint64_t budget = 0;      // past our budget (NEAR_BURST, NEAR_PER_SECOND)
			std::uint64_t ourTalk = 0;     // our talk's NPC: the talk sends it
			std::uint64_t copy = 0;        // a copy of another game's NPC said it here (its own AI ran): its runner sends it
			std::uint64_t notRun = 0;
			std::uint64_t unshared = 0;
			std::uint64_t tooFar = 0;
			std::uint64_t creature = 0;
			// friends': heard, and what came of it
			std::uint64_t heard = 0;
			std::uint64_t played = 0;
			std::uint64_t subtitled = 0;   // put in the subtitle area
			std::uint64_t listed = 0;      // ... and still there CHECK_LISTED after
			std::uint64_t dropped = 0;     // ... and taken out by the engine at once
			std::uint64_t voiceOnly = 0;   // its text not shown: the game would not show a nearby line now
			std::uint64_t missing = 0;     // no recording of that path here
			std::uint64_t unplayed = 0;    // a recording here the audio manager would not play
			std::uint64_t silent = 0;      // this game's sound is off
			std::uint64_t noSpeaker = 0;   // no copy of the speaker loaded here, in our space
			std::uint64_t farHere = 0;
			std::uint64_t saysItself = 0;  // our copy says a line of its own now
			std::uint64_t ourTalkHere = 0; // the NPC our player talks with: our talk says it
			std::uint64_t repeats = 0;
			std::uint64_t tooMany = 0;
			std::uint64_t selfSaid = 0;    // a talk's line (kRef) of an NPC whose copy here says a line of its own: skipped
		};
		LineCounts lineCounts;

		// Our near lines' budget: a burst of NEAR_BURST, then NEAR_PER_SECOND (the server's is the same, per player).
		constexpr double NEAR_BURST = 8.0;
		constexpr double NEAR_PER_SECOND = 2.0;
		constexpr auto   NEAR_FORGET = 10s;  // an actor not seen in the high process this long: its watch forgotten
		TokenBucket          nearBudget{ NEAR_BURST, NEAR_PER_SECOND };
		TalkRules::NearWatch nearWatch;
		std::uint32_t        lastNear = 0;       // our last near line sent: its text's hash, for the rig
		std::uint32_t        lastNearHeard = 0;  // a friend's last near line heard: the same

		// ---- our talk ------------------------------------------------------------------------------------------------------

		struct OpenLine
		{
			std::uint32_t seq = 0;  // 0: none
			std::uint32_t speaker = 0;
			std::uint32_t info = 0;  // its topic info (0: not known): only that info's end is its end
		};

		// The topic our player picked last (MenuTopicManager::lastSelectedDialogue), copied: ReadTopic.
		struct Topic
		{
			const void*                                      at = nullptr;  // the engine's dialogue: compared, never read
			bool                                             copied = false;  // read and copied (an info there: ReadTopic)
			bool                                             notRow = false;  // the engine's copy of a line no player picks (a greeting): not a pick
			std::string                                      text;
			std::uint32_t                                    info = 0;
			std::vector<std::pair<std::string, std::string>> responses;  // each one's text and recording
		};

		std::uint32_t              ourId = 0;
		TalkRules::Claimer         claimer;
		TalkRules::LineWatch       watch;
		TalkRules::MenuWatch       menuWatch;    // the lines of the talk in the Dialogue Menu (MenuLineOf)
		std::uint64_t              menuLines = 0;  // of them, sent
		TalkRules::Begins          begins;       // the lines the engine began, each speaker's last
		std::uint32_t              watched = 0;  // whose subtitle the watch reads
		std::uint32_t              seq = 0;      // our lines' numbers, rising for the plugin's life
		OpenLine                   openLine;     // our NPC's last line, until its end is said
		bool                       wasOpen = false;
		bool                       speakerless = false;  // this menu was counted in menuNoSpeaker
		Clock::time_point          menuOpened{};         // when the Dialogue Menu open now came up, for the log
		bool                       menuShutHere = false;  // ShutMenu was asked of it: the mod's doing, not the game's
		TalkRules::Speakerless     noSpeakerMenu;        // a menu with no speaker: shut, its NPC still claimed a while
		bool                       startedByPlayer = false;
		Topic                      picked;                    // its copy, read while the menu was open (the linger's goodbye uses it)
		TalkRules::Clicks          clicks;                    // which of the menu's topics our player picked
		const void*                unlistedAt = nullptr;      // the last picked topic not read (counted once)
		std::uint32_t              lastSaid = 0;    // the NPC's last line sent: its text's hash, for the rig
		constexpr std::uint64_t    TALK_TOLD = 200;  // talk lines said and heard logged at info (Heard)
		std::uint64_t              talkTold = 0;
		std::uint64_t              turnsTold = 0;  // the line watch's turns to a speaker logged (TurnWatch)
		std::uint32_t              lastPicked = 0;  // our player's last topic sent: its text's hash, for the rig

		// ---- friends' lines ----------------------------------------------------------------------------------------------

		struct Up
		{
			RE::ObjectRefHandle speaker;
			std::string         text;
			std::string         notice;  // shown instead when the engine drops it
			std::uint64_t       key = 0;
			Clock::time_point   checkAt{};
			Clock::time_point   until{};
			bool                checked = false;
		};

		struct LastLine
		{
			std::uint32_t seq = 0;
			std::uint64_t key = 0;
		};

		Sounds                                      sounds;
		TalkRules::Hearing                          hearing;
		std::vector<Up>                             up;  // our lines in the engine's subtitle list
		std::unordered_map<std::uint32_t, LastLine> lastOf;  // each friend's last line, for its end
		std::uint64_t                               subtitleDrops = 0;
		bool                                        subtitlesOff = false;  // the engine drops ours: notices only, this session
		std::optional<Clock::time_point>            cutLoggedAt;
		std::uint64_t                               cutUnlogged = 0;
		std::uint32_t                               lastHeard = 0;        // an NPC's last line shown: its text's hash, for the rig
		std::uint32_t                               lastHeardTalker = 0;  // a talker's own last line shown: the same
		std::uint32_t                               lastFrom = 0;

		std::uint32_t Hash(std::string_view a_text)
		{
			std::uint32_t hash = 2166136261u;
			for (const unsigned char c : a_text) {
				hash ^= c;
				hash *= 16777619u;
			}
			return hash;
		}

		// A game write made here asserts the main thread (MainThread::Assert: off it, logged once and counted, offmain=).
		void NoteThread()
		{
			MainThread::Assert("Talk: a subtitle, sound or menu written");
		}

		std::string NameOfRef(RE::TESObjectREFR* a_ref)
		{
			const auto name = a_ref ? a_ref->GetDisplayFullName() : nullptr;
			return name ? std::string{ name } : std::string{};
		}

		void Notice(const std::string& a_text)
		{
			NoteThread();
			RE::SendHUDMessage::ShowHUDMessage(a_text.c_str(), nullptr, false);
		}

		RE::Setting* FindSetting(const char* a_name)
		{
			const auto prefs = RE::INIPrefSettingCollection::GetSingleton();
			if (const auto setting = prefs ? prefs->GetSetting(a_name) : nullptr) {
				return setting;
			}
			const auto ini = RE::INISettingCollection::GetSingleton();
			return ini ? ini->GetSetting(a_name) : nullptr;
		}

		// The game's own: lines said near the player, not to them, shown (Interface, General Subtitles).
		bool GeneralSubtitles()
		{
			static RE::Setting* const setting = FindSetting("bGeneralSubtitles:Interface");
			return setting && setting->GetBool();
		}

		bool DialogueSubtitles()
		{
			static RE::Setting* const setting = FindSetting("bDialogueSubtitles:Interface");
			return setting && setting->GetBool();
		}

		// Whether this game plays sound at all (a rig's VM may run with it off: tools/rig/start.ps1 -NoAudio).
		bool AudioOn()
		{
			static RE::Setting* const setting = [] {
				const auto ini = RE::INISettingCollection::GetSingleton();
				return ini ? ini->GetSetting("bEnableAudio:Audio") : nullptr;
			}();
			return !setting || setting->GetBool();
		}

		RE::MenuTopicManager* Topics()
		{
			return RE::MenuTopicManager::GetSingleton();
		}

		bool DialogueOpen()
		{
			const auto ui = RE::UI::GetSingleton();
			const auto topics = Topics();
			return ui && topics && topics->menuOpen && ui->IsMenuOpen(RE::DialogueMenu::MENU_NAME);
		}

		RE::TESObjectREFR* Partner()
		{
			const auto topics = Topics();
			if (!topics || !DialogueOpen()) {
				return nullptr;
			}
			return topics->speaker.get().get();
		}

		// The distance from our player to a_ref, in the same place only (one cell inside, one worldspace outside), loaded
		// and enabled: none otherwise.
		std::optional<float> DistanceTo(RE::TESObjectREFR* a_ref)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			if (!a_ref || !player || a_ref->IsDisabled() || !a_ref->Is3DLoaded()) {
				return std::nullopt;
			}
			const auto theirs = a_ref->GetParentCell();
			const auto ours = player->GetParentCell();
			if (!theirs || !ours) {
				return std::nullopt;
			}
			if (theirs->IsInteriorCell() || ours->IsInteriorCell()) {
				if (theirs != ours) {
					return std::nullopt;
				}
			} else if (a_ref->GetWorldspace() != player->GetWorldspace()) {
				return std::nullopt;
			}
			return player->GetPosition().GetDistance(a_ref->GetPosition());
		}

		// ---- our talk: what is said --------------------------------------------------------------------------------------

		std::string SubtitleOf(RE::Actor* a_actor)
		{
			const auto high = a_actor ? a_actor->GetHighProcess() : nullptr;
			const auto text = high ? high->voiceSubtitle.c_str() : nullptr;
			return text ? std::string{ text } : std::string{};
		}

		// Whether the actor is saying a line now: its voice not done (Actor boolBits kVoiceFileDone, 0x100), which
		// Actor::UpdateInDialogue (+68CC00) clears as it says a response (+68D490) and UpdateSoundCallBack (+68E150) and
		// StopCurrentDialogue (+6A1630) set again once it is over. The sister project goes by the same edge (IsTalking).
		bool Talking(RE::Actor* a_actor)
		{
			return a_actor && !a_actor->GetActorRuntimeData().boolBits.all(RE::Actor::BOOL_BITS::kVoiceFileDone);
		}

		// The response the engine is saying with that text: its info, its number (from 1) and its recording's path.
		struct Response
		{
			std::uint32_t info = 0;
			std::uint8_t  number = 0;
			std::string   voice;
			bool          descriptor = false;  // the engine plays a sound descriptor for it, not its voice file (a growl)
		};

		// The response a_response, the a_number-th of a_info's item. Its voice (DialogueResponse +0x18) is the path the
		// engine built for this speaker's voice type as it made the item (DialogueResponse's maker +5ED020, AE 35249: the
		// speaker's voice type, its quest and info, through +3ED0B0, AE 25502, "Data\Sound\Voice", "%s_%08X_%u"); a
		// response with a sound descriptor (+0x30) is played by it instead (+71EB00, AE 39771), never by its file.
		Response ResponseOf(const RE::DialogueResponse& a_response, const RE::TESTopicInfo* a_info, std::uint32_t a_number)
		{
			Response found;
			found.info = a_info ? a_info->GetFormID() : 0;
			found.number = found.info != 0 && a_number <= 255 ? static_cast<std::uint8_t>(a_number) : 0;
			const auto voice = a_response.voice.c_str();
			found.voice = voice ? voice : "";
			found.descriptor = a_response.voiceSound != nullptr;
			return found;
		}

		std::optional<Response> InList(RE::BSSimpleList<RE::DialogueResponse*>& a_list, const RE::TESTopicInfo* a_info, std::string_view a_text)
		{
			std::uint32_t number = 0;
			for (const auto response : a_list) {
				++number;
				const auto text = response ? response->text.c_str() : nullptr;
				if (text && a_text == text) {
					return ResponseOf(*response, a_info, number);
				}
			}
			return std::nullopt;
		}

		// The response the actor's dialogue item is saying now, when its text is a_text: the item the engine keeps on the
		// actor's process for every line it says through it (HighProcessData::greetTopic, +0x360, set with the subtitle,
		// +0x218, from the item's current response by +70ABF0, AE 39643, which then speaks it: +71EDF0, AE 39772), its
		// current response (DialogueItem::currentResponse, as +5EC790, AE 35224, reads it); else the item's response with
		// that text (the engine may have moved on to its next one). Read under a reference of our own.
		std::optional<Response> FromItem(RE::Actor* a_actor, std::string_view a_text)
		{
			const auto high = a_actor ? a_actor->GetHighProcess() : nullptr;
			if (!high) {
				return std::nullopt;
			}
			auto item = high->greetTopic;
			if (!item) {
				return std::nullopt;
			}
			if (const auto node = item->currentResponse; node && node->item) {
				const auto text = node->item->text.c_str();
				if (text && a_text == text) {
					std::uint32_t number = 0;
					std::uint32_t at = 0;
					for (const auto response : item->responses) {
						if (++number > 255) {
							break;
						}
						if (response == node->item) {
							at = number;
							break;
						}
					}
					return ResponseOf(*node->item, item->info, at);
				}
			}
			return InList(item->responses, item->info, a_text);
		}

		// The most nodes walked in the menu's list, and responses copied of a topic: a list longer than any menu shows is
		// not one (walked no further).
		constexpr std::size_t MAX_LIST_WALK = 1024;
		constexpr std::size_t MAX_RESPONSES = 64;
		constexpr std::uint32_t LOCK_BUSY_SAY = 120;  // ticks in a row the menu's lock is not free: said once (about 2 s)

		// The topic our player picked last, copied (its text, its info, each response's text and recording), read only
		// while the menu is open (the caller's to check), under the manager's own lock. None when the lock is held
		// elsewhere: read again next tick.
		//
		// What the engine holds there (MenuTopicManager::lastSelectedDialogue, +0x38) is never one of the menu's rows.
		// A click (the menu's "TopicClicked", +92AB70) takes the lock, points selectedResponseNode (+0x18) at the row's
		// node (+5EE6D0) and plays the pick out (+5EFB90, then +5EFE90): that frees the copy held before (+5F2420) and
		// makes a NEW Dialogue (0x58 bytes, +5ED830) from the row's quest (+0x28), topic (+0x50) and info (+0x30), with
		// its own text and responses, and stores it at +0x38. A talk's start (+5EF4C0) stores the greeting's copy there
		// the same way, and the talk's end (+5EE910, from +5F0AD0 and the manager's destructor +5F2520) frees it and
		// writes null. Each of those writes is under the lock (criticalSection, +0x40), so under it the pointer is null or
		// the manager's own live copy. (The plugin once read it only when found in the menu's lists: the copy never is,
		// so no pick was ever read.) A copy with no info (+5ED830 builds nothing without a topic and an info) is not
		// read: counted as topicUnlisted.
		std::optional<Topic> ReadTopic(RE::MenuTopicManager* a_topics)
		{
			static_assert(sizeof(REX::W32::CRITICAL_SECTION) == sizeof(::CRITICAL_SECTION));
			const auto section = reinterpret_cast<::CRITICAL_SECTION*>(&a_topics->criticalSection);
			static std::uint32_t busyStreak = 0;
			static bool          busySaid = false;
			if (!::TryEnterCriticalSection(section)) {
				++counts.topicBusy;
				if (++busyStreak >= LOCK_BUSY_SAY && !busySaid) {
					busySaid = true;  // never free in that many ticks: the topics picked are not read (an engine assumption)
					logs::warn("Talk: the dialogue menu's lock was held elsewhere for {} ticks in a row; the topics our player picks are not read while it is", busyStreak);
				}
				return std::nullopt;
			}
			busyStreak = 0;
			Topic topic;
			const auto dialogue = a_topics->lastSelectedDialogue;
			topic.at = dialogue;
			// Only a row the player can click is a pick: the menu lists branched topics only (player and command dialogue,
			// DIALOGUE_TYPE below kBranchedTotal). The copy a talk's start stores there (+5EF4C0) is the greeting's, a
			// miscellaneous topic: f15 sent it as the player's line and the other game took the NPC's greeting for the talker's.
			const auto parent = dialogue ? dialogue->parentTopic : nullptr;
			if (dialogue && dialogue->parentTopicInfo && !TalkRules::PickableType(parent ? static_cast<int>(parent->data.type.underlying()) : -1)) {
				topic.notRow = true;
			} else if (dialogue && dialogue->parentTopicInfo) {
				topic.copied = true;
				const auto text = dialogue->topicText.c_str();
				topic.text = text ? text : "";
				topic.info = dialogue->parentTopicInfo ? dialogue->parentTopicInfo->GetFormID() : 0;
				for (const auto response : dialogue->responses) {
					if (topic.responses.size() >= MAX_RESPONSES) {
						break;
					}
					const auto said = response ? response->text.c_str() : nullptr;
					const auto voice = response ? response->voice.c_str() : nullptr;
					topic.responses.emplace_back(said ? said : "", voice ? voice : "");
				}
			}
			::LeaveCriticalSection(section);
			return topic;
		}

		// Where a line our NPC says comes from: what it greets with (its process's greeting, held by a reference of our
		// own while it is read), or the topic our player picked (its copy, made while the menu was open: never the
		// engine's pointer, which may be gone once the menu closed). None: a line the engine said some other way (its
		// recording is not known, the text still goes).
		std::optional<Response> FindResponse(RE::Actor* a_actor, std::string_view a_text)
		{
			if (auto found = FromItem(a_actor, a_text)) {
				return found;
			}
			if (picked.copied) {
				std::uint32_t number = 0;
				for (const auto& [text, voice] : picked.responses) {
					++number;
					if (text == a_text) {
						Response found;
						found.info = picked.info;
						found.number = found.info != 0 && number <= 255 ? static_cast<std::uint8_t>(number) : 0;
						found.voice = voice;
						return found;
					}
				}
			}
			return std::nullopt;
		}

		// Our talk's line as the engine has it now.
		struct MenuLine
		{
			bool                                    inTalk = false;  // a_actor talks with our player: its subtitle is none of the talk's lines
			bool                                    unread = false;  // the menu's lock was held elsewhere: read next tick
			std::optional<TalkRules::MenuWatch::At> at;
			std::string                             text;
			Response                                response;
		};

		// The response the menu's dialogue is at (MenuTopicManager +0x38, its node +0x40), copied under the menu's lock. The
		// engine puts these words up for a speaker in a talk with the player (UpdateSoundCallBack +68E150, SE +5E9270 (ID 36543): the process says it
		// talks to the player, high +0x458, +6F5180, and the menu has a dialogue: +5EDF10), never the process's voiceSubtitle
		// (+0x218). The dialogue is freed and replaced only under that lock (ReadTopic above: +5EFE90, +5EE910), its
		// responses with it (+5F2420); a line's end only moves the node on (+5EFDF0), to null after the last.
		MenuLine MenuLineOf(RE::MenuTopicManager* a_topics, RE::Actor* a_actor, bool a_open)
		{
			MenuLine   line;
			const auto high = a_actor->GetHighProcess();
			const auto speaker = a_topics->speaker.get();
			const bool speaks = speaker && speaker.get() == a_actor;
			line.inTalk = (high && high->talkingToPC) || (a_open && speaks);
			if (!line.inTalk || !speaks) {
				return line;
			}
			const auto section = reinterpret_cast<::CRITICAL_SECTION*>(&a_topics->criticalSection);
			if (!::TryEnterCriticalSection(section)) {
				line.unread = true;
				return line;
			}
			if (const auto dialogue = a_topics->lastSelectedDialogue) {
				const auto node = dialogue->currentResponse;
				if (const auto response = node ? node->item : nullptr) {
					std::uint32_t number = 0;
					std::uint32_t at = 0;
					for (const auto one : dialogue->responses) {
						if (++number > MAX_RESPONSES) {
							break;
						}
						if (one == response) {
							at = number;
							break;
						}
					}
					const auto text = response->text.c_str();
					line.text = text ? text : "";
					line.response = ResponseOf(*response, dialogue->parentTopicInfo, at);
					line.at = TalkRules::MenuWatch::At{ dialogue, node, line.response.info, at == 1 };
				}
			}
			::LeaveCriticalSection(section);
			return line;
		}

		void SayEnd(const SendFn& a_send)
		{
			if (openLine.seq == 0) {
				return;
			}
			Line end;
			end.kind = Line::kEnd;
			end.speakerKind = Line::kRef;
			end.speaker = openLine.speaker;
			end.seq = openLine.seq;
			a_send(Protocol::Encode(end));
			++counts.ends;
			openLine = {};
		}

		void SayNpcLine(RE::Actor* a_actor, const std::string& a_text, const std::optional<Response>& a_found, const SendFn& a_send, Clock::time_point a_now)
		{
			Line line;
			line.kind = Line::kSay;
			line.speakerKind = Line::kRef;
			line.speaker = a_actor->GetFormID();
			line.seq = ++seq;
			line.name = NameOfRef(a_actor);
			line.text = a_text;
			if (a_found) {
				line.info = a_found->info;
				line.response = a_found->number;
				if (!a_found->descriptor) {
					line.voice = TalkRules::VoiceBase(a_found->voice).value_or(std::string{});
				}
			}
			a_send(Protocol::Encode(line));
			++counts.said;
			lastSaid = Hash(a_text);
			if (++talkTold <= TALK_TOLD) {
				logs::info("Talk: {:08X}'s line {:08X} said (seq {}, info {:08X})", line.speaker, lastSaid, line.seq, line.info);
			}
			// Its info, for its end: the response's, or else the one its speaker began last (the line on its subtitle now).
			auto info = line.info;
			if (info == 0) {
				if (const auto begun = begins.Of(line.speaker, a_now, BEGUN_FOR_END)) {
					info = begun->info;
				}
			}
			openLine = { line.seq, line.speaker, info };
		}

		void SayPlayerLine(const std::string& a_text, const SendFn& a_send)
		{
			Line line;
			line.kind = Line::kSay;
			line.speakerKind = Line::kTalker;
			line.seq = ++seq;
			line.text = a_text;
			a_send(Protocol::Encode(line));
			++counts.playerLines;
			lastPicked = Hash(a_text);
		}

		RE::Actor* ActorOf(std::uint32_t a_ref)
		{
			const auto ref = a_ref != 0 ? RE::TESForm::LookupByID<RE::TESObjectREFR>(a_ref) : nullptr;
			return ref ? ref->As<RE::Actor>() : nullptr;
		}

		// The watch turns to a_who (a talk begins, the NPC before is left for this one, or the session or the world is
		// new): the subtitle up now is not a line of this talk (the engine keeps a speaker's last one: a goodbye, an
		// ambient line), unless the engine began a line of it just before (BEGUN_RECENT), which is then sent once it reads
		// the same SAME_AGAIN after its begin (LineWatch::Prime).
		void TurnWatch(std::uint32_t a_who, Clock::time_point a_now)
		{
			watched = a_who;
			menuWatch.Clear();
			const auto actor = ActorOf(a_who);
			if (!actor) {
				watch.Clear();
				return;
			}
			const auto text = SubtitleOf(actor);
			const auto begun = begins.Of(a_who, a_now, TalkRules::Begins::BEGUN_RECENT);
			watch.Prime(text, begun ? std::optional{ begun->at } : std::nullopt);
			// What the watch starts from, for the log: a greeting never sent (the gate030o VM's of 00013485: no line read in
			// its talk, none logged) is told from one primed away as the subtitle kept from before (sent only on a begun line).
			if (++turnsTold <= TALK_TOLD) {
				// high: whether it has the high process data the subtitle is read from (SubtitleOf; none: always blank, rerun000848's
				// host greeting of 00013485, begun and voiced, never read).
				logs::info("Talk: the line watch turns to {:08X}: its subtitle now {}, a line begun {}, talking {}, high {}", a_who,
					SubtitleTime::Blank(text) ? std::string{ "blank" } : std::format("{:08X}", Hash(text)),
					begun ? std::format("{} ms ago (info {:08X})", std::chrono::duration_cast<std::chrono::milliseconds>(a_now - begun->at).count(), begun->info) : std::string{ "none" },
					Talking(actor) ? 1 : 0, actor->GetHighProcess() ? 1 : 0);
			}
			if (!SubtitleTime::Blank(text)) {
				++counts.primed;
			}
		}

		// Whom the Dialogue Menu came up with, who began it and the quests that hold them in an alias, so a menu nobody meant is
		// told from one the mod had a part in.
		void TellMenu(RE::MenuTopicManager* a_topics, RE::TESObjectREFR* a_partner)
		{
			const auto  last = a_topics->lastSpeaker.get();
			const auto  who = a_partner ? a_partner : last.get();
			std::string quests;
			if (const auto held = who ? who->extraList.GetByType<RE::ExtraAliasInstanceArray>() : nullptr) {
				RE::BSReadLockGuard guard{ held->lock };
				for (const auto item : held->aliases) {
					if (item && item->quest) {
						quests += quests.empty() ? "" : ",";
						quests += std::format("{}({:08X})", item->quest->formEditorID.c_str() ? item->quest->formEditorID.c_str() : "", item->quest->GetFormID());
					}
				}
			}
			logs::info("Talk: the Dialogue Menu is up with {:08X} ({}), {}; held by {}", who ? who->GetFormID() : 0, a_partner ? NameOfRef(who) : "no speaker, the last one",
				a_topics->isGreetingPlayer ? "who greets our player" : "whom our player spoke to", quests.empty() ? "no quest" : quests);
		}

		// The menu's last speaker while the game still has a talk with our player to start with it, else null: the activation that
		// opens the menu ahead of its speaker marks it (+3C05C0, through +702600), and its own update starts the talk and takes the
		// mark away (+704C70). The mark is the high process' byte +464 in both editions (SE: +65CAE0, +65F040).
		RE::HighProcessData* StillToStart(RE::MenuTopicManager* a_topics)
		{
			const auto last = a_topics ? a_topics->lastSpeaker.get() : nullptr;
			const auto actor = last && !last->IsPlayerRef() ? last->As<RE::Actor>() : nullptr;
			const auto process = actor ? actor->GetActorRuntimeData().currentProcess : nullptr;
			return process && process->high && process->high->unk464 ? process->high : nullptr;
		}

		// The Dialogue Menu shut as the engine shuts it (+98E450): kHide with a BSUIMessageData whose flag (+0x20) is set,
		// which the menu (DialogueMenu::ProcessMessage +92A5A0) plays out (StartHideMenu) before it asks to go (+92AC00,
		// kHide with no data); its close event then has the MenuTopicManager end the talk with its speaker, if any
		// (+5EE850, shutMenu). A kHide with no data is that last step alone: the menu goes without its own close.
		// A talk the game still had to start with it (StillToStart) is called off, or it would open by itself later on.
		void ShutMenu()
		{
			menuShutHere = true;
			NoteThread();
			if (const auto high = StillToStart(Topics())) {
				high->unk464 = false;
			}
			RE::BSUIMessageData::SendUIBoolMessage(RE::DialogueMenu::MENU_NAME, RE::UI_MESSAGE_TYPE::kHide, true);
		}

		// ---- who ends a talk (developer channel only: without it nothing is hooked) ----

		// The engine's end of a talk (+5F0AD0, ID 35294; SE +5706E0): with a_shut it has the menu go as well. And its own word to the menu
		// to go (+98E450, ID 52856; SE +8D5DA0), which a moved or deleted speaker, a line and a package that fail say with no end before it.
		using EndTalkFn = void (*)(RE::MenuTopicManager*, RE::TESObjectREFR*, bool);
		using HideMenuFn = void (*)();
		EndTalkFn  originalEndTalk = nullptr;
		HideMenuFn originalHideMenu = nullptr;

		// Said in the log while the menu is up: what asked, by the engine's functions on the way there, and how the speaker stood.
		void TellEnd(std::string_view a_what)
		{
			const auto topics = Topics();
			if (!topics || !topics->menuOpen) {
				return;
			}
			std::array<void*, 32> frames{};
			const auto            taken = ::RtlCaptureStackBackTrace(0, static_cast<DWORD>(frames.size()), frames.data(), nullptr);
			const auto            text = REL::Module::get().segment(REL::Segment::textx);
			std::string           way;
			for (std::size_t i = 0; i < taken; ++i) {
				const auto at = reinterpret_cast<std::uintptr_t>(frames[i]);
				if (at >= text.address() && at < text.address() + text.size()) {
					way += std::format(" +{:X}", at - REL::Module::get().base());
				}
			}
			const auto speaker = topics->speaker.get();
			const auto actor = speaker ? speaker->As<RE::Actor>() : nullptr;
			const auto package = actor ? actor->GetCurrentPackage() : nullptr;
			logs::info("Talk: {} with {:08X}: the menu's own close {}, goodbye {}, package {:08X}, combat {}, dead {}, {:.0f} units off; asked by{}", a_what,
				speaker ? speaker->GetFormID() : 0, topics->shutMenu ? 1 : 0, topics->forceGoodbye ? 1 : 0, package ? package->GetFormID() : 0,
				actor && actor->IsInCombat() ? 1 : 0, actor && actor->IsDead() ? 1 : 0, speaker ? DistanceTo(speaker.get()).value_or(-1.0f) : -1.0f,
				way.empty() ? " nothing of the game's" : way);
		}

		void EndTalk(RE::MenuTopicManager* a_topics, RE::TESObjectREFR* a_ref, bool a_shut)
		{
			TellEnd(a_shut ? "the game ends the talk" : "the game ends the talk, the menu stays");
			originalEndTalk(a_topics, a_ref, a_shut);
		}

		void HideMenu()
		{
			TellEnd("the game has the menu go");
			originalHideMenu();
		}

		void WatchEnds()
		{
			if (!Config::Get().devChannel) {
				return;
			}
			constexpr std::array<std::uint8_t, 6> END_START{ 0x48, 0x8B, 0xC4, 0x55, 0x56, 0x57 };
			const std::array<std::uint8_t, 6>     HIDE_START{ static_cast<std::uint8_t>(REL::Module::IsAE() ? 0x40 : 0x41), static_cast<std::uint8_t>(REL::Module::IsAE() ? 0x57 : 0x56), 0x48, 0x83, 0xEC, 0x30 };
			EntryHook::Hook<EndTalkFn>(REL::RelocationID(34467, 35294).address(),  // +5F0AD0; SE +5706E0
				END_START, &EndTalk, originalEndTalk, "Talk", "talk's end", "the log does not say what ends one");
			EntryHook::Hook<HideMenuFn>(REL::RelocationID(51918, 52856).address(),  // +98E450; SE +8D5DA0
				HIDE_START, &HideMenu, originalHideMenu, "Talk", "menu's end", "the log does not say what ends one");
		}

		// The NPC a menu with no speaker was for: the menu's last speaker (MenuTopicManager::lastSpeaker), else the actor
		// our player activated just now (TalkRules::TalkTarget). 0: none known.
		std::uint32_t SpeakerlessNpc(RE::MenuTopicManager* a_topics, Clock::time_point a_now)
		{
			if (const auto last = a_topics->lastSpeaker.get(); last && last->As<RE::Actor>() && !last->IsPlayerRef()) {
				return last->GetFormID();
			}
			const auto [id, since] = Activated(a_now);
			return TalkRules::TalkTarget(0, id, since);
		}

		void FrameTalk(const SendFn& a_send, Clock::time_point a_now)
		{
			const auto topics = Topics();
			const bool open = DialogueOpen();
			const bool coming = open && StillToStart(topics);  // before the speaker: TalkRules::Speakerless
			const auto partner = open ? Partner() : nullptr;
			const auto partnerId = partner ? partner->GetFormID() : 0;
			// The topic picked, read while the menu is open only (ReadTopic); none when its lock is held elsewhere.
			std::optional<Topic> read;
			if (open) {
				read = ReadTopic(topics);
				if (read && read->at && !read->copied && !read->notRow && read->at != unlistedAt) {
					unlistedAt = read->at;
					if (counts.topicUnlisted++ == 0) {
						logs::info("Talk: the topic last picked has no topic info in the engine (lastSelectedDialogue); not read (counted in `talk` as topicUnlisted)");
					}
				}
			}
			if (open && !partner && !speakerless) {
				// Nothing to claim, nothing to send: said once a menu, for the rig (the talk would never reach the session).
				speakerless = true;
				const auto last = topics->lastSpeaker.get();
				if (counts.menuNoSpeaker++ == 0) {
					logs::info("Talk: the Dialogue Menu is open with no speaker (its last {:08X}): no talk said (counted in `talk` as noSpeakerMenu)", last ? last->GetFormID() : 0);
				}
				if (coming) {
					++counts.noSpeakerWaited;
					logs::info("Talk: the Dialogue Menu is open ahead of its speaker {:08X}, whose talk the game has still to start: it is given a while", last ? last->GetFormID() : 0);
				}
			}
			if (partner && speakerless) {
				logs::info("Talk: the speaker {:08X} has come to the Dialogue Menu, {} ms after it opened", partnerId,
					std::chrono::duration_cast<std::chrono::milliseconds>(a_now - menuOpened).count());
			}
			if (!open || partner) {
				speakerless = false;
			}
			// A menu with no speaker is shut, at once unless one can still come: nothing in it can be said or picked
			// (TalkRules::Speakerless). Its NPC is claimed meanwhile, so the session's answer that another player talks with it
			// is heard as ever (Answered).
			const auto player = open && !partner ? RE::PlayerCharacter::GetSingleton() : nullptr;
			const auto health = player ? player->AsActorValueOwner()->GetActorValue(RE::ActorValue::kHealth) : 0.0f;
			if (noSpeakerMenu.Frame(open, partner != nullptr, open && !partner ? SpeakerlessNpc(topics, a_now) : 0, coming, health, a_now)) {
				++counts.noSpeakerShut;
				logs::info("Talk: the Dialogue Menu open with no speaker is shut (its NPC {:08X} claimed a while; its talk {})", noSpeakerMenu.Claimed(a_now),
					coming ? "was still to start and is called off" : "is not to start");
				ShutMenu();
			}
			const auto speakerlessClaim = partnerId == 0 ? noSpeakerMenu.Claimed(a_now) : 0;
			if (open && !wasOpen) {
				menuOpened = a_now;
				TellMenu(topics, partner);
				// A talk begins: our player's (a greeting of the NPC's is not; Answered leaves that one running), and the
				// topic there when the menu opened is no line of this talk (its pointer compared only; its text when read).
				startedByPlayer = !topics->isGreetingPlayer;
				picked = {};
			}
			if (!open && wasOpen) {
				logs::info("Talk: the Dialogue Menu is gone after {} ms, {}", std::chrono::duration_cast<std::chrono::milliseconds>(a_now - menuOpened).count(),
					menuShutHere ? "shut by this plugin" : "by the game or our player");
				menuShutHere = false;
			}
			wasOpen = open;
			if (read && read->copied) {
				picked = *read;  // kept for the linger: the goodbye's recording is found in the copy
			}

			const bool wereTalking = claimer.Talking();
			for (const auto& say : claimer.Frame(partnerId != 0 ? partnerId : speakerlessClaim, a_now)) {
				a_send(Protocol::Encode(Protocol::Talk{ say.ref, say.on }));
				++counts.talks;
			}

			for (const auto& event : TakeQueue()) {
				if (event.begin) {
					begins.Note(event.speaker, event.info, a_now);
					if (event.speaker != 0 && event.speaker == watched) {
						watch.Begin(a_now);
					}
				} else if (openLine.seq != 0 && event.speaker == openLine.speaker) {
					// The end of the line we sent last, when it is that line's info: an earlier info's end fired late (a
					// greeting cut short by a topic) is not the answer's.
					if (TalkRules::EndsLine(openLine.info, event.info)) {
						SayEnd(a_send);
					} else {
						++counts.endsOther;
					}
				}
			}

			// Our player's own line first: it is said before the NPC answers it.
			for (const auto& row : TakeClicks()) {
				clicks.Click(row);
			}
			for (const auto& row : clicks.Take(open, claimer.Talking() || (!open && wereTalking))) {
				SayPlayerLine(row, a_send);
			}

			// The NPC's lines: the one we talk with, or the one whose goodbye is still said.
			// (none for a menu that had no speaker: its NPC is claimed, nothing of it is said)
			const auto who = speakerlessClaim != 0 && claimer.Current() == speakerlessClaim ? 0
			               : claimer.Current() != 0                                       ? claimer.Current()
			                                                                              : claimer.Lingering();
			if (who != watched) {
				if (openLine.seq != 0 && openLine.speaker == watched) {
					SayEnd(a_send);  // the conversation was left: a line still said ends here
				}
				TurnWatch(who, a_now);
			}
			if (who == 0 || !claimer.Shares(who)) {
				return;
			}
			const auto actor = ActorOf(who);
			if (!actor) {
				return;  // a talking activator, a thing: no process, no subtitle to read (docs/DESIGN.md, "Not yet")
			}
			// In the talk its lines are the menu's (MenuLineOf); its subtitle only outside one (a goodbye after the menu shut).
			const auto line = MenuLineOf(topics, actor, open && partnerId == who);
			const auto text = SubtitleOf(actor);
			const bool talking = Talking(actor);  // after the line: MenuWatch::Read
			if (line.inTalk) {
				watch.Hold(text, talking);
				const auto begun = begins.Of(who, a_now, BEGUN_FOR_END);  // its last, whenever it began
				if (line.unread) {
					menuWatch.Unread(talking);
				} else if (menuWatch.Read(line.at, talking, begun ? begun->info : 0) && !SubtitleTime::Blank(line.text)) {
					++menuLines;
					SayNpcLine(actor, line.text, line.response, a_send, a_now);
				}
			} else {
				(void)menuWatch.Read(std::nullopt, talking, 0);  // no talk's line
				if (watch.Read(text, a_now, talking)) {
					SayNpcLine(actor, text, FindResponse(actor, text), a_send, a_now);
				}
			}
			if (static bool told = false; menuWatch.Missed() > 0 && !told) {
				told = true;
				logs::warn("Talk: a line {:08X} said in our talk was not sent (info {:08X}); counted after this (missedLines=)", who, line.response.info);
			}
		}

		// ---- lines said near our player (kNear) ----------------------------------------------------------------------------

		// A creature: a race our player can't talk with (a wolf, a skeever, a dragon's roar; a dragon that talks is heard by
		// its recordings: TalkRules::JudgeNear).
		bool IsCreature(RE::Actor* a_actor)
		{
			const auto race = a_actor->GetRace();
			return race && !race->data.flags.any(RE::RACE_DATA::Flag::kAllowPCDialogue);
		}

		// Whether our copy of an NPC says a line of its own now: its voice not done, with words up (an actor that never
		// spoke has none, whatever its bit says).
		bool SaysItself(RE::Actor* a_actor)
		{
			return a_actor && Talking(a_actor) && !SubtitleTime::Blank(SubtitleOf(a_actor));
		}

		bool OurTalkWith(std::uint32_t a_ref)
		{
			return a_ref != 0 && (a_ref == watched || a_ref == claimer.Current() || a_ref == claimer.Lingering());
		}

		void SayNear(RE::Actor* a_actor, const std::string& a_text, const std::optional<Response>& a_found, const SendFn& a_send)
		{
			Line line;
			line.kind = Line::kSay;
			line.speakerKind = Line::kNear;
			line.speaker = a_actor->GetFormID();
			line.seq = ++seq;
			line.name = NameOfRef(a_actor);
			line.text = a_text;
			if (a_found) {
				line.info = a_found->info;
				line.response = a_found->number;
				if (!a_found->descriptor) {
					line.voice = TalkRules::VoiceBase(a_found->voice).value_or(std::string{});
				}
			}
			a_send(Protocol::Encode(line));
			++lineCounts.sent;
			lineCounts.sentVoiced += line.voice.empty() ? 0 : 1;
			lastNear = Hash(a_text);
		}

		// Every actor in the game's high process list (the ones near enough to have a voice and a subtitle) is watched for
		// a line it begins, as the sister project watches them: its talking edge (TalkRules::NearWatch, Talking) and its
		// subtitle (HighProcessData::voiceSubtitle, +0x218, which +70ABF0, AE 39643, sets from the line's response as it
		// begins it, for a hello, idle chatter, a combat taunt or a scene's line alike: they all go through the actor's
		// dialogue item, +70A780, AE 39642). A line of an NPC our game runs, out of our talk, near our player, goes to the
		// session (TalkRules::JudgeNear); every other is counted by why not.
		void FrameNear(const SendFn& a_send, Clock::time_point a_now)
		{
			const auto lists = RE::ProcessLists::GetSingleton();
			const auto player = RE::PlayerCharacter::GetSingleton();
			if (!lists || !player) {
				return;
			}
			std::unordered_map<std::uint32_t, bool> ours;  // the NPCs our game runs, and whether the session can name them
			for (const auto& [key, actor] : NpcSync::RunActors()) {
				if (actor) {
					ours.emplace(actor->GetFormID(), !key.IsSpawn() && !FormIds::IsRuntime(actor->GetFormID()));
				}
			}
			for (auto& handle : lists->highActorHandles) {
				const auto pointer = handle.get();
				const auto actor = pointer.get();
				if (!actor || actor == player || !actor->GetHighProcess()) {
					continue;
				}
				const auto id = actor->GetFormID();
				const auto text = SubtitleOf(actor);
				const auto read = nearWatch.See(id, text, Talking(actor), a_now);
				if (read == TalkRules::NearWatch::Read::kNone) {
					continue;
				}
				++lineCounts.begun;
				if (read == TalkRules::NearWatch::Read::kRepeat) {
					++lineCounts.repeat;
					continue;
				}
				const auto              run = ours.find(id);
				std::optional<Response> found;
				TalkRules::NearActor    seen;
				seen.ourTalk = OurTalkWith(id);
				seen.othersCopy = NpcSync::OthersCopy(actor);
				seen.runs = run != ours.end();
				seen.shareable = seen.runs && run->second;
				seen.distance = DistanceTo(actor);
				if (seen.runs && !seen.othersCopy && !seen.ourTalk) {
					found = FromItem(actor, text);
					seen.creature = IsCreature(actor);
					seen.recorded = found && !found->descriptor && !found->voice.empty();
				}
				switch (TalkRules::JudgeNear(seen)) {
				case TalkRules::NearWhy::kSend:
					if (!nearBudget.Take(a_now)) {
						++lineCounts.budget;
						break;
					}
					SayNear(actor, text, found, a_send);
					break;
				case TalkRules::NearWhy::kPlayer:
					break;
				case TalkRules::NearWhy::kOurTalk:
					++lineCounts.ourTalk;
					break;
				case TalkRules::NearWhy::kCopy:
					// A copy said a line of its own here: its AI ran (our talk with it, or its runner's states late). Its
					// runner's line of the moment is not played here meanwhile (TalkRules::HearNear, kSaysItself).
					++lineCounts.copy;
					break;
				case TalkRules::NearWhy::kNotRun:
					++lineCounts.notRun;
					break;
				case TalkRules::NearWhy::kUnshared:
					++lineCounts.unshared;
					break;
				case TalkRules::NearWhy::kFar:
					++lineCounts.tooFar;
					break;
				case TalkRules::NearWhy::kCreature:
					++lineCounts.creature;
					break;
				}
			}
			nearWatch.Forget(a_now, NEAR_FORGET);
		}

		// ---- friends' lines: the sound -----------------------------------------------------------------------------------

		// The length of a recording, from its start (the lip sync, and the audio's header and packet table:
		// SubtitleTime::HeaderBytes), read through the game's own file system (loose or in an archive).
		std::optional<double> SecondsOf(RE::BSResourceNiBinaryStream& a_stream)
		{
			std::vector<std::uint8_t> bytes;
			bool                      ended = false;
			const auto                readTo = [&](std::size_t a_want) {
				a_want = (std::min)(a_want, MAX_VOICE_READ);
				while (!ended && bytes.size() < a_want) {
					const auto chunk = static_cast<std::uint32_t>((std::min<std::size_t>)(4096, a_want - bytes.size()));
					const auto at = bytes.size();
					const auto from = a_stream.tell();
					bytes.resize(at + chunk);
					if (!a_stream.read(bytes.data() + at, chunk)) {
						const auto to = a_stream.tell();
						bytes.resize(at + (to > from ? (std::min<std::size_t>)(chunk, to - from) : 0));
						ended = true;  // the file's end
					}
				}
			};
			readTo(SubtitleTime::HEADER_PROBE);
			readTo(SubtitleTime::HeaderBytes(bytes));
			return SubtitleTime::VoiceSeconds(bytes);
		}

		// Ends a friend's line's sound: faded out and let go, whether the audio manager still says it plays or not. One
		// still sounding at its hard end, or crowded out, is logged (now and then): it would have run on by itself.
		void EndSound(Sounds::Entry& a_entry, Sounds::Why a_why)
		{
			const bool sounding = a_entry.handle.IsPlaying();
			a_entry.handle.FadeOutAndRelease(VOICE_CUT_MS);
			if (!sounding || a_why == Sounds::Why::kNext) {
				return;
			}
			if (a_why == Sounds::Why::kEnded) {
				++counts.cutEnded;
				return;
			}
			const bool tooLong = a_why == Sounds::Why::kTooLong;
			++(tooLong ? counts.cutLong : counts.cutCrowded);
			const auto now = Clock::now();
			if (cutLoggedAt && now - *cutLoggedAt < CUT_LOG_EVERY) {
				++cutUnlogged;
				return;
			}
			const auto after = std::chrono::duration<double>(now - a_entry.started).count();
			const auto length = a_entry.seconds ? std::format("{:.1f} s", *a_entry.seconds) : std::string{ "unknown" };
			logs::info("Talk: the sound of player {}'s line (speaker {:08X}) still played {:.1f} s after it started (its recording: {}) {}: ended ({} at the end, {} crowded out so far, {} not logged)",
				static_cast<std::uint32_t>(a_entry.key >> 32), static_cast<std::uint32_t>(a_entry.key), after, length,
				tooLong ? std::string{ "at its end" } : std::format("with {} newer ones", Sounds::MAX_PLAYING), counts.cutLong, counts.cutCrowded, cutUnlogged);
			cutLoggedAt = now;
			cutUnlogged = 0;
		}

		// Plays a recording at a_speaker and follows it while it lasts: a sound like any other, nothing of the dialogue
		// system (no conversation, scene or lip sync), with a hard end (LineSounds).
		bool Play(RE::TESObjectREFR* a_speaker, const std::string& a_file, std::uint64_t a_key, std::optional<double> a_seconds)
		{
			const auto audio = RE::BSAudioManager::GetSingleton();
			if (!audio) {
				return false;
			}
			NoteThread();
			RE::BSSoundHandle handle;
			for (const auto& path : { a_file, "data\\" + a_file }) {
				RE::BSResource::ID id;
				id.GenerateFromPath(path.c_str());
				handle = RE::BSSoundHandle{};
				audio->GetSoundHandleByFile(handle, id, VOICE_FLAGS, VOICE_PRIORITY);
				if (handle.IsValid()) {
					break;
				}
			}
			if (!handle.IsValid()) {
				return false;
			}
			if (const auto defaults = RE::BGSDefaultObjectManager::GetSingleton()) {
				if (const auto model = defaults->GetObject<RE::BGSSoundOutput>(RE::DEFAULT_OBJECTS::kDialogueOutputModel3D)) {
					handle.SetOutputModel(model);  // how far an NPC's own lines carry, and how they fade
				}
			}
			if (const auto at = a_speaker->GetPosition(); Numbers::Good("a voice's place", at.x, at.y, at.z)) {
				handle.SetPosition(a_speaker->GetPosition());
			}
			if (const auto root = a_speaker->Get3D()) {
				handle.SetObjectToFollow(root);
			}
			if (!handle.Play()) {
				handle.Stop();  // made and never played: let go
				return false;
			}
			sounds.Start(a_key, handle, Clock::now(), a_seconds, EndSound);
			return true;
		}

		// The recording of a friend's line, played at its speaker when this game has it: its length (for how long the
		// subtitle stays up), or none.
		std::optional<double> Speak(RE::TESObjectREFR* a_speaker, const Line& a_line, std::uint64_t a_key)
		{
			const auto base = TalkRules::VoiceBase(a_line.voice);
			if (!base) {
				++counts.missing;
				return std::nullopt;
			}
			for (const auto& file : TalkRules::VoiceFiles(*base)) {
				RE::BSResourceNiBinaryStream stream{ file };
				if (!stream.good()) {
					continue;
				}
				const auto seconds = SecondsOf(stream);
				if (!AudioOn()) {
					++counts.silent;
				} else if (Play(a_speaker, file, a_key, seconds)) {
					++counts.voiced;
				} else {
					++counts.unplayed;
					logs::debug("Talk: the audio manager made no sound of a recording player {} named ({})", a_line.playerId, file);
				}
				return seconds;
			}
			++counts.missing;
			logs::debug("Talk: no recording here of the one player {}'s line named", a_line.playerId);
			return std::nullopt;
		}

		// ---- friends' lines: the subtitle area ---------------------------------------------------------------------------

		// The engine's own two calls. It keeps a list of who says what, and each update shows the nearest speaker's line
		// within fMaxSubtitleDistance (it works out each line's distance itself, +9847C0) as General Subtitles allows
		// (+984530); a speaker already on screen keeps the text it has until RemoveSubtitle.
		// - AddSubtitle(manager, speaker, text, force): nothing for no speaker, the player, a blank text, or with General
		//   and Dialogue Subtitles both off. force shows it at any distance: the engine's for lines marked so, never ours.
		// - RemoveSubtitle(manager, speaker): every line of the speaker out of the list, and off the screen when the
		//   speaker's is the one shown. The engine calls it as an actor's line ends (+68E150).
		// Both take the manager's lock themselves. The list is only read here, under that lock.
		void AddSubtitle(RE::SubtitleManager* a_manager, RE::TESObjectREFR* a_speaker, const char* a_text)
		{
			using func_t = void (*)(RE::SubtitleManager*, RE::TESObjectREFR*, const char*, bool);
			static REL::Relocation<func_t> func{ REL::RelocationID(51753, 52626) };  // +983E80; SE +8CCBB0
			func(a_manager, a_speaker, a_text, false);
		}

		void RemoveSubtitle(RE::SubtitleManager* a_manager, RE::TESObjectREFR* a_speaker)
		{
			using func_t = void (*)(RE::SubtitleManager*, RE::TESObjectREFR*);
			static REL::Relocation<func_t> func{ REL::RelocationID(51754, 52627) };  // +984080; SE +8CCDF0
			func(a_manager, a_speaker);
		}

		struct InArea
		{
			bool ours = false;    // our line is in the engine's list
			bool others = false;  // so is another of its speaker's
		};
		InArea FindListed(const Up& a_up)
		{
			InArea     found;
			const auto manager = RE::SubtitleManager::GetSingleton();
			if (!manager) {
				return found;
			}
			RE::BSSpinLockGuard guard{ manager->lock };
			for (const auto& entry : manager->subtitles) {
				if (entry.speaker != a_up.speaker) {
					continue;
				}
				const auto text = entry.subtitle.c_str();
				if (!found.ours && text && a_up.text == text) {
					found.ours = true;
				} else {
					found.others = true;
				}
			}
			return found;
		}
		bool Listed(const Up& a_up) { return FindListed(a_up).ours; }

		// Takes our line down by the engine's own call (TalkRules::TakesDown).
		void TakeDown(const Up& a_up, bool a_always = false)
		{
			const auto manager = RE::SubtitleManager::GetSingleton();
			if (!manager) {
				return;
			}
			const auto speaker = a_up.speaker.get();
			const auto listed = FindListed(a_up);
			const bool own = listed.others || (speaker && SaysItself(speaker->As<RE::Actor>()));
			if (TalkRules::TakesDown(speaker != nullptr, listed.ours, own, a_always)) {
				NoteThread();
				RemoveSubtitle(manager, speaker.get());
			}
		}

		template <class Pred>
		void TakeDownWhere(Pred&& a_pred, bool a_always = false)
		{
			for (auto it = up.begin(); it != up.end();) {
				if (a_pred(*it)) {
					TakeDown(*it, a_always);
					it = up.erase(it);
				} else {
					++it;
				}
			}
		}

		// A friend's line in the game's subtitle area over a_speaker, as the engine lists a nearby NPC's line, for a_for.
		// A speaker says one line at a time: its line before goes. False when the engine did not take it (its settings).
		bool ShowSubtitle(RE::TESObjectREFR* a_speaker, const Line& a_line, std::uint64_t a_key, std::string a_notice, std::chrono::milliseconds a_for, Clock::time_point a_now)
		{
			const auto manager = RE::SubtitleManager::GetSingleton();
			if (!manager || !a_speaker) {
				return false;
			}
			const auto handle = a_speaker->GetHandle();
			if (!handle) {
				return false;
			}
			TakeDownWhere([&](const Up& a_up) { return a_up.key == a_key || a_up.speaker == handle; });
			NoteThread();
			AddSubtitle(manager, a_speaker, a_line.text.c_str());
			Up line{ handle, a_line.text, std::move(a_notice), a_key, a_now + CHECK_LISTED, a_now + a_for, false };
			if (!Listed(line)) {
				return false;
			}
			up.push_back(std::move(line));
			return true;
		}

		void FrameHear(Clock::time_point a_now)
		{
			sounds.EndDue(a_now, EndSound);
			for (auto it = up.begin(); it != up.end();) {
				if (!it->checked && a_now >= it->checkAt) {
					it->checked = true;
					if (!Listed(*it)) {
						// The engine took it out (its speaker's own line ended, or it was unloaded): the notice instead.
						// A line said near has no notice (chatter is no news), and is counted in `lines`, not `talk`.
						const bool nearLine = it->notice.empty();
						++(nearLine ? lineCounts.dropped : counts.dropped);
						if (++subtitleDrops >= MAX_SUBTITLE_DROPS && !subtitlesOff) {
							subtitlesOff = true;
							logs::info("Talk: the game took {} of friends' lines out of its subtitle area at once: notices only for the rest of the session", subtitleDrops);
						}
						if (!nearLine) {
							Notice(it->notice);
							++counts.noticed;
						}
						it = up.erase(it);
						continue;
					}
					++(it->notice.empty() ? lineCounts.listed : counts.subtitled);
				}
				if (a_now >= it->until) {
					TakeDown(*it);
					it = up.erase(it);
					continue;
				}
				++it;
			}
		}

		void EndEverything()
		{
			sounds.EndAll([](Sounds::Entry& a_entry) { a_entry.handle.FadeOutAndRelease(VOICE_CUT_MS); });
			TakeDownWhere([](const Up&) { return true; }, true);
			lastOf.clear();
		}

		// ---- friends' lines said near them (kNear) --------------------------------------------------------------------

		// A friend's line said near them by an NPC their game runs: played at our copy of it through the game's audio (a
		// 3D sound that follows its head, through the dialogue output model, with a hard end: Play) and its text put in
		// the subtitle area as the game shows a nearby NPC's line (TalkRules::HearNear). Never a notice.
		// The actor that says a friend's NPC's line here: the one that shows it (NpcSync: ours, or a copy placed for it while
		// ours is elsewhere), else the reference itself (a talking thing, an NPC nobody runs).
		RE::NiPointer<RE::TESObjectREFR> SpeakerOf(RE::FormID a_id)
		{
			if (a_id == 0) {
				return {};
			}
			if (const auto shown = NpcSync::ActorOf({ a_id, 0 })) {
				return RE::NiPointer<RE::TESObjectREFR>{ shown.get() };
			}
			return RE::NiPointer<RE::TESObjectREFR>{ RE::TESForm::LookupByID<RE::TESObjectREFR>(a_id) };
		}

		void HeardNear(const Line& a_line)
		{
			++lineCounts.heard;
			const auto now = Clock::now();
			const auto ref = SpeakerOf(a_line.speaker);
			const auto actor = ref ? ref->As<RE::Actor>() : nullptr;
			TalkRules::NearHeard heard;
			heard.distance = actor && !actor->IsDead() ? DistanceTo(actor) : std::nullopt;
			heard.saysItself = SaysItself(actor);
			heard.ourTalk = OurTalkWith(a_line.speaker);
			const auto how = TalkRules::HearNear(heard, GeneralSubtitles() && !subtitlesOff, DialogueOpen());
			switch (how) {
			case TalkRules::NearHear::kNoSpeaker:
				++lineCounts.noSpeaker;
				return;
			case TalkRules::NearHear::kFar:
				++lineCounts.farHere;
				return;
			case TalkRules::NearHear::kSaysItself:
				++lineCounts.saysItself;
				return;
			case TalkRules::NearHear::kOurTalk:
				++lineCounts.ourTalkHere;
				return;
			case TalkRules::NearHear::kVoice:
			case TalkRules::NearHear::kVoiceSubtitle:
				break;
			}
			const auto key = TalkRules::KeyOf(a_line.playerId, a_line.speaker);
			switch (hearing.Judge(key, a_line.text, now)) {
			case TalkRules::Hearing::Verdict::kRepeat:
				++lineCounts.repeats;
				return;
			case TalkRules::Hearing::Verdict::kTooMany:
				++lineCounts.tooMany;
				return;
			case TalkRules::Hearing::Verdict::kShow:
				break;
			}
			lastNearHeard = Hash(a_line.text);
			std::optional<double> seconds;
			if (!a_line.voice.empty()) {
				// Speak counts in `talk`; a line said near is counted in `lines`, and the talk's counts are left as they were.
				const auto talkCounts = counts;
				seconds = Speak(actor, a_line, key);
				lineCounts.played += counts.voiced - talkCounts.voiced;
				lineCounts.missing += counts.missing - talkCounts.missing;
				lineCounts.unplayed += counts.unplayed - talkCounts.unplayed;
				lineCounts.silent += counts.silent - talkCounts.silent;
				counts.voiced = talkCounts.voiced;
				counts.missing = talkCounts.missing;
				counts.unplayed = talkCounts.unplayed;
				counts.silent = talkCounts.silent;
			}
			if (how == TalkRules::NearHear::kVoiceSubtitle &&
				ShowSubtitle(actor, a_line, key, std::string{}, SubtitleTime::ShowFor(seconds, a_line.text), now)) {
				++lineCounts.subtitled;
				return;
			}
			++lineCounts.voiceOnly;
		}

		// ---- the dev line ------------------------------------------------------------------------------------------------

		// `lines`: the lines said near a player, ours and friends'.
		std::string DescribeLines()
		{
			const auto& c = lineCounts;
			return std::format(
				"begun={} sent={} sentVoiced={} repeat={} budget={} ourTalk={} copy={} notRun={} unshared={} far={} creature={} lastNear={:08X} "
				"heard={} played={} missing={} unplayed={} silent={} subtitled={} listed={} dropped={} voiceOnly={} noSpeaker={} farHere={} saysItself={} ourTalkHere={} "
				"repeats={} tooMany={} selfSaid={} lastNearHeard={:08X} watched={} audio={} general={}",
				c.begun, c.sent, c.sentVoiced, c.repeat, c.budget, c.ourTalk, c.copy, c.notRun, c.unshared, c.tooFar, c.creature, lastNear, c.heard, c.played, c.missing,
				c.unplayed, c.silent, c.subtitled, c.listed, c.dropped, c.voiceOnly, c.noSpeaker, c.farHere, c.saysItself, c.ourTalkHere, c.repeats, c.tooMany, c.selfSaid,
				lastNearHeard, nearWatch.Size(), AudioOn() ? 1 : 0, GeneralSubtitles() ? 1 : 0);
		}

		// `talk pick [n]`: the n-th NPC near our player who can talk with it (alive, enabled, loaded, not hostile, of a race
		// that talks with the player, not a stand-in or a runtime one), lowest form ID first.
		std::string Pick(std::uint64_t a_skip)
		{
			const auto lists = RE::ProcessLists::GetSingleton();
			const auto player = RE::PlayerCharacter::GetSingleton();
			if (!lists || !player || !LocalPlayer::InWorld()) {
				return "error: not in the world";
			}
			std::vector<std::pair<RE::Actor*, float>> found;
			for (auto& handle : lists->highActorHandles) {
				const auto pointer = handle.get();
				const auto actor = pointer.get();
				if (!actor || actor == player || actor->IsDead() || FormIds::IsRuntime(actor->GetFormID())) {
					continue;
				}
				const auto base = actor->GetActorBase();
				const auto race = actor->GetRace();
				if (!base || base->IsPreset() || !race || !race->data.flags.any(RE::RACE_DATA::Flag::kAllowPCDialogue) || actor->IsHostileToActor(player)) {
					continue;
				}
				const auto distance = DistanceTo(actor);
				if (distance && *distance <= PICK_RANGE) {
					found.emplace_back(actor, *distance);
				}
			}
			std::ranges::sort(found, {}, [](const auto& a_found) { return a_found.first->GetFormID(); });
			if (a_skip >= found.size()) {
				return std::format("error: {} NPCs to talk with near, none at {}", found.size(), a_skip);
			}
			return std::format("ref={:08X} dist={:.0f} of={}", found[a_skip].first->GetFormID(), found[a_skip].second, found.size());
		}

		// The rows the open Dialogue Menu shows, in its order, for the rig to move the highlight to one topic and verify the
		// pick: shown=<row>:<topic>:<info>,... picked=<topic>:<info> (the last topic picked: the manager's copy of its row,
		// which names the row's topic and info, +5ED830 setting the topic at +38 and +50 alike; none when no copy is held:
		// ReadTopic). The rows are the engine's own: the list fill (+92B0D0) walks dialogueList from its head (+5EE620: the
		// head node skipped when skipHeadResponse, +B7, is set), takes each node's dialogue (+5EE800) until a node with
		// none (+5EE6A0), and passes over a dialogue whose byte +4A is set (hidden); it gives the menu each one it keeps in
		// that order, unsorted. Read under the manager's own lock, as ReadTopic is; pointers to the topic and its info only.
		std::string ShownTopics()
		{
			const auto topics = Topics();
			if (!topics || !DialogueOpen()) {
				return "error: no Dialogue Menu open";
			}
			const auto section = reinterpret_cast<::CRITICAL_SECTION*>(&topics->criticalSection);
			if (!::TryEnterCriticalSection(section)) {
				return "error: the menu's lock is held elsewhere; ask again";
			}
			using Node = RE::BSSimpleList<RE::MenuTopicManager::Dialogue*>::Node;
			std::string   shown;
			std::size_t   rows = 0;
			std::size_t   walked = 0;
			std::uint32_t pickedTopic = 0;
			std::uint32_t pickedInfo = 0;
			// The list object begins with its head node, as +5EE620 reads it.
			auto node = reinterpret_cast<Node*>(topics->dialogueList);
			if (node && topics->skipHeadResponse) {
				node = node->next;
			}
			for (; node && node->item && walked < MAX_LIST_WALK; node = node->next, ++walked) {
				const auto dialogue = node->item;
				if ((dialogue->unk4A & 0xFF) != 0) {
					continue;  // the byte at +4A: not shown (+92B0D0)
				}
				shown += std::format("{}{}:{:08X}:{:08X}", rows == 0 ? "" : ",", rows, dialogue->parentTopic ? dialogue->parentTopic->GetFormID() : 0u,
					dialogue->parentTopicInfo ? dialogue->parentTopicInfo->GetFormID() : 0u);
				++rows;
			}
			const auto last = topics->lastSelectedDialogue;
			const bool listed = last != nullptr;  // the manager's own copy, live under the lock (ReadTopic)
			if (listed) {
				pickedTopic = last->parentTopic ? last->parentTopic->GetFormID() : 0u;
				pickedInfo = last->parentTopicInfo ? last->parentTopicInfo->GetFormID() : 0u;
			}
			::LeaveCriticalSection(section);
			return std::format("rows={} shown={} picked={}", rows, rows ? shown : "-", listed ? std::format("{:08X}:{:08X}", pickedTopic, pickedInfo) : "none");
		}

		std::string Subs()
		{
			const auto     manager = RE::SubtitleManager::GetSingleton();
			std::size_t    listed = 0;
			std::uint32_t  newest = 0;  // the words the engine put up last, whoever says them: a lane sets a line heard against them
			if (manager) {
				RE::BSSpinLockGuard guard{ manager->lock };
				listed = manager->subtitles.size();
				if (listed > 0) {
					const auto text = manager->subtitles.back().subtitle.c_str();
					newest = text ? Hash(text) : 0;
				}
			}
			return std::format("general={} dialogue={} manager={} listed={} ours={} off={} drops={} newest={:08X}", GeneralSubtitles() ? 1 : 0, DialogueSubtitles() ? 1 : 0,
				manager ? 1 : 0, listed, up.size(), subtitlesOff ? 1 : 0, subtitleDrops, newest);
		}

		std::string Describe()
		{
			std::uint64_t dropped = 0;
			{
				std::lock_guard lock{ queueLock };
				dropped = eventsDropped;
			}
			const auto partner = Partner();
			return std::format(
				"installed={} us={} menu={} partner={:08X} current={:08X} lingering={:08X} granted={} busy={} holder={} started={} said={} playerLines={} ends={} "
				"talks={} lastSaid={:08X} heard={} subtitled={} noticed={} dropped={} voiced={} missing={} unplayed={} silent={} far={} noSpeaker={} repeats={} "
				"tooMany={} busyRefused={} busyClosed={} sounds={} cutLong={} cutCrowded={} cutEnded={} subUp={} subsOff={} lastHeard={:08X} lastFrom={} audio={} "
				"offmain={} events={} eventsDropped={} lastPicked={:08X} heardTalker={} lastHeardTalker={:08X} primed={} endsOther={} topicUnlisted={} topicBusy={} noSpeakerMenu={} noSpeakerWaited={} noSpeakerShut={} selfSaid={} selfOther={} missedLines={} allSent={}",
				installed ? 1 : 0, ourId, DialogueOpen() ? 1 : 0, partner ? partner->GetFormID() : 0, claimer.Current(), claimer.Lingering(), claimer.Granted() ? 1 : 0,
				claimer.Busy() ? 1 : 0, claimer.Holder(), startedByPlayer ? 1 : 0, counts.said, counts.playerLines, counts.ends, counts.talks, lastSaid, counts.heard,
				counts.subtitled, counts.noticed, counts.dropped, counts.voiced, counts.missing, counts.unplayed, counts.silent, counts.farAway, counts.noSpeaker,
				counts.repeats, counts.tooMany, counts.busyRefused, counts.busyClosed, sounds.Kept(), counts.cutLong, counts.cutCrowded, counts.cutEnded, up.size(),
				subtitlesOff ? 1 : 0, lastHeard, lastFrom, AudioOn() ? 1 : 0, MainThread::OffThread(), eventsSeen.load(), dropped, lastPicked, counts.heardTalker, lastHeardTalker,
				counts.primed, counts.endsOther, counts.topicUnlisted, counts.topicBusy, counts.menuNoSpeaker, counts.noSpeakerWaited, counts.noSpeakerShut, lineCounts.selfSaid, counts.selfOther, menuWatch.Missed(),
				menuLines > 0 && menuWatch.Missed() == 0 ? 1 : 0);
		}
	}

	bool Install()
	{
		if (installed) {
			return true;
		}
		const auto events = RE::ScriptEventSourceHolder::GetSingleton();
		if (!events) {
			logs::warn("Talk: the game's event source is not there; conversations are not shared");
			return false;
		}
		events->AddEventSink<RE::TESTopicInfoEvent>(&sink);
		events->AddEventSink<RE::TESActivateEvent>(&activateSink);
		constexpr std::array<std::uint8_t, 6> SELECT_ROW_START{ 0x40, 0x57, 0x48, 0x83, 0xEC, 0x40 };  // the same in both versions
		EntryHook::Hook<SelectRowFn>(REL::RelocationID(34444, 35269).address(),  // +5EE6D0; SE +56E5F0
			SELECT_ROW_START, &SelectRow, originalSelectRow, "Talk", "Dialogue Menu's row select",
			"the topics our player picks are not shown to friends");
		WatchEnds();
		installed = true;
		logs::info("Talk: watching the dialogue's topic events; conversations are read each tick");
		return true;
	}

	void Welcomed(std::uint32_t a_playerId)
	{
		ourId = a_playerId;
		claimer.Clear();  // a talk under way is said again on the next tick
		watch.Clear();
		if (wasOpen && watched != 0) {
			menuWatch.SkipSaid();
		}
		watched = 0;  // the watch turns again next tick, primed: the line up now is not sent again (TurnWatch)
		openLine = {};
		hearing.Clear();
		nearWatch.Clear();
		lastOf.clear();
		subtitleDrops = 0;
		subtitlesOff = false;
	}

	void Frame(const SendFn& a_send)
	{
		const auto now = Clock::now();
		FrameHear(now);
		if (!LocalPlayer::InWorld()) {
			(void)TakeQueue();
			return;
		}
		FrameTalk(a_send, now);
		FrameNear(a_send, now);  // after the talk: its NPC is known (OurTalkWith)
	}

	// Each line of a talk said and heard (its speaker, its text's hash, and where a heard one went), the first TALK_TOLD at
	// info: the rig once read a talk's line heard and never shown (heard=1 lastHeard=0) with no Talk line to say why.
	void Heard(const Line& a_line)
	{
		if (a_line.playerId == 0 || a_line.playerId == ourId) {
			return;
		}
		if (a_line.speakerKind == Line::kNear) {
			HeardNear(a_line);
			return;
		}
		const auto now = Clock::now();
		// The speaker in the key: the talker themselves (0), the NPC, or one our game can't name (all of them as one).
		const auto speakerKey = a_line.speakerKind == Line::kTalker ? 0u : (a_line.speaker != 0 ? a_line.speaker : 0xFFFFFFFFu);
		const auto key = TalkRules::KeyOf(a_line.playerId, speakerKey);
		if (a_line.kind == Line::kEnd) {
			const auto it = lastOf.find(a_line.playerId);
			if (it != lastOf.end() && it->second.seq == a_line.seq && it->second.key == key) {
				const bool cut = sounds.End(key, [&](const Sounds::Entry& a_entry) { return TalkRules::CutOnEnd(a_entry.started, a_entry.seconds, now); }, EndSound);
				if (cut) {
					TakeDownWhere([&](const Up& a_up) { return a_up.key == key; });
				}
				lastOf.erase(it);
			}
			return;
		}
		const bool own = a_line.speakerKind == Line::kTalker;  // the talker's own line (a topic they picked)
		const auto told = [&](std::string_view a_where) {
			if (++talkTold <= TALK_TOLD) {
				logs::info("Talk: player {}'s line {:08X} of {:08X} (seq {}{}) heard: {}", a_line.playerId, Hash(a_line.text), a_line.speaker, a_line.seq, own ? ", their own" : "", a_where);
			}
		};
		++(own ? counts.heardTalker : counts.heard);
		const auto shown = RemotePlayers::StandInOf(a_line.playerId);
		const bool here = shown && !shown->IsDisabled() && !shown->IsDeleted() && shown->Is3DLoaded();
		const auto talker = here ? static_cast<RE::TESObjectREFR*>(shown.get()) : nullptr;
		RE::TESObjectREFR* speaker = talker;
		RE::NiPointer<RE::TESObjectREFR> held;
		if (a_line.speakerKind == Line::kRef) {
			held = SpeakerOf(a_line.speaker);
			speaker = held.get();
		}
		TalkRules::Where where{ DistanceTo(speaker), DistanceTo(talker) };
		if (!where.speaker) {
			if (a_line.speakerKind == Line::kRef && a_line.speaker != 0) {
				++counts.noSpeaker;
			}
			speaker = nullptr;
		}
		// Our copy of the NPC says this same line itself now (its own AI ran a moment): the engine's voice is the one heard,
		// as in the sister project (TalkRules::SelfSaysSame). Another line of its own is talked over.
		if (a_line.speakerKind == Line::kRef && speaker && SaysItself(speaker->As<RE::Actor>())) {
			const auto ownLine = SubtitleOf(speaker->As<RE::Actor>());
			if (TalkRules::SelfSaysSame(ownLine, a_line.text)) {
				++lineCounts.selfSaid;
				told("not shown: our copy of its speaker says this same line itself now");
				return;
			}
			++counts.selfOther;
			told(std::format("our copy of its speaker says another line of its own ({:08X}): shown over it", Hash(ownLine)));
		}
		const auto show = TalkRules::HowToShow(where, GeneralSubtitles() && !subtitlesOff, DialogueOpen());
		if (show == TalkRules::Show::kFar) {
			++counts.farAway;
			told(std::format("not shown: too far (speaker {}, talker {})", where.speaker ? std::format("{:.0f}", *where.speaker) : std::string{ "none" },
				where.talker ? std::format("{:.0f}", *where.talker) : std::string{ "none" }));
			return;
		}
		switch (hearing.Judge(key, a_line.text, now)) {
		case TalkRules::Hearing::Verdict::kRepeat:
			++counts.repeats;
			told("not shown: a repeat");
			return;
		case TalkRules::Hearing::Verdict::kTooMany:
			++counts.tooMany;
			told("not shown: too many at once");
			return;
		case TalkRules::Hearing::Verdict::kShow:
			break;
		}
		(own ? lastHeardTalker : lastHeard) = Hash(a_line.text);
		lastFrom = a_line.playerId;
		lastOf[a_line.playerId] = { a_line.seq, key };
		told(speaker ? "shown" : "shown (its speaker not here)");

		std::string name = a_line.speakerKind == Line::kTalker ? NameOfRef(talker) : a_line.name;
		if (name.empty()) {
			name = NameOfRef(speaker);
		}
		auto notice = Text::Format("talk.line", { { "speaker", name }, { "line", a_line.text } });

		std::optional<double> seconds;
		if (speaker && a_line.speakerKind == Line::kRef && !a_line.voice.empty()) {
			seconds = Speak(speaker, a_line, key);
		}
		if (show == TalkRules::Show::kSubtitle && ShowSubtitle(speaker, a_line, key, notice, SubtitleTime::ShowFor(seconds, a_line.text), now)) {
			return;  // counted as subtitled once still listed (FrameHear)
		}
		Notice(notice);
		++counts.noticed;
	}

	void Answered(const Protocol::TalkAnswer& a_answer)
	{
		if (claimer.Answer(a_answer.ref, a_answer.holderId, ourId) != TalkRules::Claimer::Heard::kBusy) {
			return;
		}
		if (openLine.speaker == a_answer.ref) {
			openLine = {};  // the server passed none of its lines on: no end to say
		}
		if (!startedByPlayer) {
			// A greeting of the NPC's (a forcegreet): ending it would have the NPC greet again. It runs, its lines kept home.
			++counts.busyRefused;
			logs::info("Talk: {:08X} greets our player while player {} talks with it: its lines are not shared", a_answer.ref, a_answer.holderId);
			return;
		}
		++counts.busyClosed;
		logs::info("Talk: player {} talks with {:08X}: our talk with it is ended", a_answer.holderId, a_answer.ref);
		// Shut as the engine shuts it (ShutMenu), unless a menu with no speaker was shut already (TalkRules::Speakerless).
		if (DialogueOpen()) {
			ShutMenu();
		}
		const auto ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_answer.ref);
		std::string holder = RemotePlayers::NameOf(a_answer.holderId);
		if (holder.empty()) {
			holder = Text::Get("talk.another");
		}
		Notice(Text::Format("talk.busy", { { "name", NameOfRef(ref) }, { "player", holder } }));
	}

	std::uint32_t TalkTarget()
	{
		const auto partner = Partner();
		const auto [id, since] = Activated(Clock::now());
		return TalkRules::TalkTarget(partner ? partner->GetFormID() : 0, id, since);
	}

	void Left(std::uint32_t a_playerId)
	{
		lastOf.erase(a_playerId);
	}

	void BeforeLoad()
	{
		EndEverything();
		openLine = {};
		watch.Clear();
		menuWatch.Clear();
	}

	void AfterLoad()
	{
		watch.Clear();
		menuWatch.Clear();
		watched = 0;
		wasOpen = false;
		menuShutHere = false;
		openLine = {};
		begins.Clear();
		nearWatch.Clear();
		picked = {};
		noSpeakerMenu.Clear();
		(void)TakeQueue();
	}

	void Clear()
	{
		EndEverything();
		hearing.Clear();
		claimer.Clear();
		noSpeakerMenu.Clear();
		watch.Clear();
		menuWatch.Clear();
		watched = 0;
		openLine = {};
		begins.Clear();
		nearWatch.Clear();
		picked = {};
		wasOpen = false;
		menuShutHere = false;
		ourId = 0;
		(void)TakeQueue();
	}

	namespace
	{
		// The Dialogue Menu opened ahead of its speaker, as the activation does it (+3C05C0): with the mark that the talk is still
		// to start (a_waiting), or with none, as after a talk that ended before its menu was there.
		std::string OpenEmpty(std::string_view a_id, bool a_waiting)
		{
			const auto id = DevLine::Hex(a_id);
			const auto actor = id ? ActorOf(static_cast<std::uint32_t>(*id)) : nullptr;
			const auto topics = Topics();
			const auto process = actor ? actor->GetActorRuntimeData().currentProcess : nullptr;
			if (!topics || !process || !process->high || !actor->Is3DLoaded()) {
				return "error: usage: talk empty <hex id of an NPC loaded here> [waiting]";
			}
			if (DialogueOpen()) {
				return "in a talk";
			}
			topics->lastSpeaker = actor->GetHandle();
			process->high->unk464 = a_waiting;
			topics->menuOpen = true;
			using OpenFn = void (*)(const char*);
			const REL::Relocation<OpenFn> show{ REL::RelocationID(51915, 52853) };  // +98E180; SE +8D5A80
			show(actor->GetDisplayFullName());
			return "opened";
		}
	}

	std::string Command(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		if (words.empty() || words[0] == "status") {
			return Describe();
		}
		if (words[0] == "pick") {
			const auto skip = words.size() >= 2 ? DevLine::Number(words[1]) : std::optional<std::uint64_t>{ 0 };
			if (!skip) {
				return "error: usage: talk pick [n]";
			}
			return Pick(*skip);
		}
		if (words[0] == "subs") {
			return Subs();
		}
		if (words[0] == "topics") {
			return ShownTopics();
		}
		// The talk shut as the game's own close does; and one taken up with an NPC loaded here, as the activate key does, unless
		// our player is in one.
		if (words[0] == "shut" && words.size() == 1) {
			if (!DialogueOpen()) {
				return "no talk open";
			}
			ShutMenu();
			return "shut";
		}
		if (words[0] == "with" && words.size() == 2) {
			return DialogueOpen() ? "in a talk" : WorldObjects::Use(words[1]);
		}
		if (words[0] == "empty" && (words.size() == 2 || (words.size() == 3 && words[2] == "waiting"))) {
			return OpenEmpty(words[1], words.size() == 3);
		}
		return "error: usage: talk [status] | talk pick [n] | talk subs | talk topics | talk shut | talk with <hex id> | talk empty <hex id> [waiting]";
	}

	std::string Lines(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		if (words.empty() || words[0] == "status") {
			return DescribeLines();
		}
		return "error: usage: lines [status]";
	}
}
