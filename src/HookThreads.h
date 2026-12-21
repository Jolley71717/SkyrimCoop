#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>

// Which thread each of our hooks runs on, counted as it runs: docs/DESIGN.md's table says what the engine's code says, and
// `status` hooks= says what a game did. Each hook notes itself (MainThread::Saw), so a hook the table has on the wrong
// thread shows in the first game run. No game here, so it is unit-tested.
namespace HookThreads
{
	enum class Hook : std::uint8_t
	{
		kActorUpdate,   // Character's Update (RemotePlayers)
		kMovement,      // its movement step (ActorEngine)
		kIdlePick,      // an actor's special idle (RemotePlayers)
		kAction,        // an actor's action (RemotePlayers)
		kGraphPoll,     // an animation graph's channel reading Speed (RemotePlayers)
		kNpcGraph,      // an NPC's graph event (NpcSync)
		kPlayerGraph,   // our player's (PlayerActions)
		kWorldGraph,    // a mechanism's (WorldObjects)
		kEffectAdd,     // a magic effect put on an actor (RemotePlayers)
		kEffectModify,  // a value effect's change (Damage)
		kHealth,        // an actor's health damage (RemotePlayers, Damage)
		kMelee,         // a blow landed (PlayerHits)
		kKill,          // Character's kill (NpcSync)
		kResurrect,     // Character's resurrection (NpcSync)
		kProjectile,    // a projectile's update (Shots)
		kImpacts,       // a projectile's impacts (Shots)
		kExplosion,     // an explosion's update (LooseObjects)
		kPeace,         // what an actor's AI asks about another (StandInPeace)
		kTrigger,       // the script machine's trigger events (WorldObjects)
		kPlayerItem,    // our player's item dropped or removed (DropSync)
		kHud,           // the HUD's advance (FriendMarkers)
		kMap,           // the map's advance (FriendMarkers)
		kCompass,       // the compass's update (FriendMarkers)
		kOurMenu,       // our own menu's advance (Menu)
		kInputPoll,     // the keyboard's and the mouse's poll (VirtualKeys)
		kInputEvent,    // the game's input events (Menu, TravelTogether)
		kHitEvent,      // the game's hit events (RemotePlayers)
		kQuestEvent,    // the game's quest stage events (QuestSync)
		kItemEvent,     // the game's container events (LootSync)
		kScriptAnswer,  // a script call's answer (TravelTogether)
		kSaving,        // SKSE's word that a save is about to be written (main.cpp)
		kLoading,       // SKSE's words of a load and a new game (main.cpp)
		kCoSave,        // SKSE's co-save callbacks (main.cpp)
		kDeathLoad,     // the game's reload after a death (SaveGuard)
		kCount
	};

	inline constexpr std::size_t COUNT = static_cast<std::size_t>(Hook::kCount);

	// As `status` and docs/DESIGN.md name them, in the enum's order.
	inline constexpr std::array<std::string_view, COUNT> NAMES{ "actorUpdate", "movement", "idlePick", "action", "graphPoll", "npcGraph", "playerGraph", "worldGraph",
		"effectAdd", "effectModify", "health", "melee", "kill", "resurrect", "projectile", "impacts", "explosion", "peace", "trigger", "playerItem", "hud", "map",
		"compass", "ourMenu", "inputPoll", "inputEvent", "hitEvent", "questEvent", "itemEvent", "scriptAnswer", "saving", "loading", "coSave", "deathLoad" };

	class Record
	{
	public:
		// A count stops here: from then on a hook that runs for every actor each frame only reads it.
		static constexpr std::uint32_t MOST = 9999;

		// a_tick: our tick was running on the main thread at that moment. Asked only when the hook runs on another.
		template <class Tick>
		void Note(Hook a_hook, bool a_main, Tick&& a_tick)
		{
			const auto i = static_cast<std::size_t>(a_hook);
			if (i >= COUNT) {
				return;
			}
			auto& row = rows[i];
			Add(a_main ? row.main : row.other);
			if (!a_main && a_tick()) {
				Add(row.beside);
			}
		}

		// "actorUpdate:0/9999/0,..." (main thread / another / of those, while our tick ran), the hooks that ran; "none".
		[[nodiscard]] std::string Text() const
		{
			std::string out;
			for (std::size_t i = 0; i < COUNT; ++i) {
				const auto main = rows[i].main.load(std::memory_order_relaxed);
				const auto other = rows[i].other.load(std::memory_order_relaxed);
				if (main != 0 || other != 0) {
					out += std::format("{}{}:{}/{}/{}", out.empty() ? "" : ",", NAMES[i], main, other, rows[i].beside.load(std::memory_order_relaxed));
				}
			}
			return out.empty() ? "none" : out;
		}

	private:
		struct Row
		{
			std::atomic<std::uint32_t> main{ 0 };
			std::atomic<std::uint32_t> other{ 0 };
			std::atomic<std::uint32_t> beside{ 0 };
		};

		static void Add(std::atomic<std::uint32_t>& a_count)
		{
			if (a_count.load(std::memory_order_relaxed) < MOST) {
				a_count.fetch_add(1, std::memory_order_relaxed);
			}
		}

		std::array<Row, COUNT> rows{};
	};
}
