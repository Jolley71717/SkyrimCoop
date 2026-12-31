#include "game/NpcSync.h"

#include "ActionLog.h"
#include "game/Allies.h"
#include "game/CopyHealth.h"
#include "game/NpcRules.h"
#include "game/NpcSyncParts.h"
#include "game/OutOfSight.h"
#include "game/PeaceRules.h"
#include "game/RaisedRules.h"
#include "game/SharedRolls.h"

#include <algorithm>
#include <map>
#include <mutex>
#include <set>
#include <utility>
#include <vector>

// Raised dead (docs/DESIGN.md, "Raised dead"; RaisedRules.h), the game's side: those our player's spells and the NPCs we run have up,
// said as they stand and fall, and those of friends, shown by a body of ours or a copy. Main thread.
namespace NpcSync
{
	namespace
	{
		std::vector<Key> ourDowns;           // up as their world went (a load): said down next frame
		bool             upsAsked = false;   // the server was told that this game reads of them
		bool             upsPassed = false;  // and passes them on
	}

	inline namespace Parts
	{
		std::map<Key, OurUp>             ourUps;    // up by our player's spell, or one of an NPC we run
		std::set<Key>                    wereUp;    // those of this world, fallen since too: no fall of theirs is a death to say
		std::map<Key, TheirUp>           theirUps;  // up by a friend's
		std::map<Key, Stood>             stood;     // the actors here that show those
		PeaceRules::IdSet<MAX_STOOD_IDS> stoodIds;  // ... for the hooks on any thread (NoteStood)

		std::uint32_t LifeOf(RE::Actor* a_actor)
		{
			const auto state = a_actor->AsActorState();
			return state ? std::to_underlying(state->GetLifeState()) : RaisedRules::LIFE_DEAD;
		}

		// The engine's setter of the life state (hooked in NpcSync.cpp, whose hook lets these two pass): SE 1.7.104 +693200; 1.5.97 +5EDEF0.
		void SetLife(RE::Actor* a_actor, std::uint32_t a_life)
		{
			using SetFn = void(RE::Actor*, std::uint32_t);
			static REL::Relocation<SetFn> set{ REL::RelocationID(36604, 37612) };  // +693200; SE +5EDEF0
			set(a_actor, a_life);
		}

		// A raised body's copy lies again. Not killed: the engine's kill (+6A9E50, ID 37896; SE +603B30, 36872) tells every
		// quest and script of a death, which this NPC had long ago, and counts it. The state goes from 4 to 2 as the engine
		// itself puts one down that loads (+69A5A0, 37652), and it drops as the engine drops a body whose spell ended (+671DC0,
		// 37186, called by the effect's end, +5DAA70, 34751; SE +5CED30, 36207, and +55B440, 33951). Nothing it carries is touched.
		void LayDown(RE::Actor* a_actor)
		{
			ActionLog::Did("stop the combat of", a_actor);
			a_actor->StopCombat();
			SetLife(a_actor, RaisedRules::LIFE_DEAD);
			if (a_actor->Is3DLoaded()) {
				struct Drop
				{
					void* target = nullptr;
					bool  animated = true;
					bool  variables = true;
					bool  unk0A = true;
				} drop;
				using DropFn = void(RE::Actor*, Drop*);
				static REL::Relocation<DropFn> fall{ REL::RelocationID(36207, 37186) };  // +671DC0; SE +5CED30
				fall(a_actor, &drop);
			}
		}

		// ---- raised dead (RaisedRules.h) ----
		// Ours, or one that lives here while a friend's world has it dead and raised: no copy of theirs, whatever their game says.
		bool KeptOurs(const Key& a_key, RE::Actor* a_actor, bool a_placed)
		{
			return ourUps.contains(a_key) || (!a_placed && !a_key.IsSpawn() && storyLeft.Has(a_key.id)) ||
			       (theirUps.contains(a_key) && !a_placed && !a_key.IsSpawn() && !stood.contains(a_key) && !a_actor->IsDead() && !Reanimated(a_actor));
		}

		// At each change of `stood`.
		void NoteStood()
		{
			std::vector<std::uint32_t> ids;
			for (const auto& [key, one] : stood) {
				if (!one.unseen) {
					ids.push_back(one.id);
				}
			}
			std::ranges::sort(ids);
			static_cast<void>(stoodIds.Assign(ids));  // (the rest: a kill move's kill on it is held all the same, KillHook)
		}

		void KeepBodiesUnseen()
		{
			NoteStood();
			std::set<std::uint32_t> ids;
			for (const auto& [key, one] : stood) {
				if (one.unseen) {
					ids.insert(one.id);
				}
			}
			OutOfSight::KeepBodies(ids);
		}

		RE::NiPointer<RE::Actor> ActorOfStood(const Stood& a_one)
		{
			auto actor = a_one.handle.get();
			return actor && actor->GetFormID() == a_one.id && !actor->IsDeleted() ? actor : nullptr;
		}

		// What showed a friend's raised body lies again (none here any more: nothing).
		RE::NiPointer<RE::Actor> LayStood(const Stood& a_one)
		{
			auto actor = ActorOfStood(a_one);
			if (actor) {
				if (a_one.inSave) {
					SetLife(actor.get(), RaisedRules::LIFE_RAISED);  // dead for the save alone: it still stands
				}
				if (!actor->IsDead()) {
					LayDown(actor.get());
				}
			}
			return actor;
		}

		// a_actor, alive, shows a friend's raised body from now, in the state the engine has such a one in. a_told: its death had
		// been told before it was raised here (RaisedRules::DeathTold).
		void StandUp(const Key& a_key, RE::Actor* a_actor, bool a_placed, bool a_told)
		{
			if (const auto it = stood.find(a_key); it != stood.end() && it->second.id != a_actor->GetFormID()) {
				static_cast<void>(LayStood(it->second));  // another actor showed it till now (our own, a placed copy from here)
			}
			SetLife(a_actor, RaisedRules::LIFE_RAISED);
			if (RaisedRules::DeathTold(a_told, a_placed)) {
				a_actor->GetActorRuntimeData().boolBits.set(RE::Actor::BOOL_BITS::kSetOnDeath);  // engine-direct: no call sets it but the end of a dying, which tells of the death, +6A1170
			}
			stood[a_key] = { .handle = a_actor->GetHandle(), .id = a_actor->GetFormID(), .placed = a_placed };
			NoteStood();
			logs::info("NPCs: {}, which player {}'s spell raised, stands here (our {:08X})", KeyText(a_key), theirUps[a_key].player, a_actor->GetFormID());
		}

		// Each look at the actor that shows a friend's raised body: false while it is to be left lying (its caster is elsewhere
		// with it, and it is seen there, not here as well).
		bool ShowsRaised(const Key& a_key, RE::Actor* a_actor, bool a_placed, bool a_noStates, Clock::time_point a_now)
		{
			const auto up = theirUps.find(a_key);
			if (up == theirUps.end()) {
				return true;
			}
			auto& since = up->second.noStatesSince;
			since = a_noStates ? std::optional{ since.value_or(a_now) } : std::nullopt;
			const auto it = stood.find(a_key);
			if (since && RaisedRules::LiesUnseen(a_placed, a_noStates, a_now - *since)) {
				if (it == stood.end() || !it->second.unseen) {
					if (!a_actor->IsDead()) {
						LayDown(a_actor);
					}
					stood[a_key] = { .handle = a_actor->GetHandle(), .id = a_actor->GetFormID(), .unseen = true };
					KeepBodiesUnseen();
					logs::info("NPCs: {} is elsewhere with player {}, who raised it: our body {:08X} is out of sight till it falls or is back", KeyText(a_key), up->second.player,
						a_actor->GetFormID());
				}
				return false;
			}
			if (a_noStates && !a_placed) {
				return false;  // not raised before its game says where it is
			}
			if (it != stood.end() && it->second.unseen) {
				stood.erase(it);
				KeepBodiesUnseen();
			}
			if (RaisedRules::StandsAsRaised(LifeOf(a_actor), false, a_placed)) {
				StandUp(a_key, a_actor, a_placed, false);
			}
			return true;
		}

		// A friend's raised body fell, or its caster is gone: what showed it here lies as a body again.
		void FriendsFell(const Key& a_key)
		{
			if (theirUps.erase(a_key) == 0) {
				return;
			}
			const auto it = stood.find(a_key);
			if (it != stood.end()) {
				if (const auto actor = LayStood(it->second)) {
					logs::info("NPCs: {}, raised by a friend, lies again here (our {:08X})", KeyText(a_key), actor->GetFormID());
				}
				stood.erase(it);
				KeepBodiesUnseen();
			}
			const auto own = a_key.IsSpawn() ? nullptr : RE::TESForm::LookupByID<RE::Actor>(a_key.id);
			if (RaisedRules::StaysDead(a_key.IsSpawn(), sessionDead.contains(a_key), own && own->IsDead())) {
				if (health.size() < Protocol::MAX_NPCS || health.contains(a_key)) {
					auto& copy = health[a_key] = {};  // what it took and showed while it was up is over
					copy.Died(true);                  // an old death: nobody's kill now
				}
				return;
			}
			health.erase(a_key);
			std::scoped_lock l{ copyLock };
			if (const auto copy = copies.find(a_key); copy != copies.end() && copy->second.spawned) {
				TakeAwaySpawn(a_key, copy->second, "a friend's raised body, no death of this world's");
			}
		}

		// Ours was raised by a friend too, whose word came first: ours lies again and its spell ends, with nothing it carries
		// touched. It lies before the effect ends, which would kill it otherwise (+5DAA70, ID 34751).
		void GiveUpOurs(const Key& a_key)
		{
			const auto it = ourUps.find(a_key);
			if (it == ourUps.end()) {
				return;
			}
			const auto actor = it->second.handle.get();
			ourUps.erase(it);
			if (!actor || actor->IsDeleted()) {
				return;
			}
			const auto commander = actor->GetCommandingActor();
			const auto maker = FindMaker(actor.get(), commander.get());
			if (Reanimated(actor.get())) {
				LayDown(actor.get());
			}
			if (maker.effect) {
				maker.effect->Dispel(true);
			}
			logs::info("NPCs: {} was raised by a friend first: our spell on it ended", KeyText(a_key));
		}

		// Those our player's spells, and those of the NPCs we run, have up: said as they stand, their health, their fall.
		void TendOurUps(const SendFn& a_send, Clock::time_point a_now)
		{
			using What = Protocol::UpWhat;
			if (!upsAsked) {
				upsAsked = true;
				a_send(Protocol::Encode(Protocol::NpcUp{}), true);
			}
			const auto down = [&](const Key& a_key, Protocol::UpEnd a_end) {
				a_send(Protocol::Encode(Protocol::NpcUp{ .key = a_key, .what = What::kDown, .end = a_end }), true);
			};
			for (const auto& key : std::exchange(ourDowns, {})) {
				down(key, Protocol::UpEnd::kLeft);
			}
			const auto       player = RE::PlayerCharacter::GetSingleton();
			std::vector<Key> taken;
			for (const auto& [key, npc] : loaded) {
				const auto actor = npc.handle.get();
				if (!actor || actor->GetFormID() != npc.id || !Reanimated(actor.get()) || ourUps.contains(key) || stood.contains(key)) {
					continue;
				}
				const auto by = CommanderOf(actor.get(), player);
				if (by != NpcRules::Commander::kOurPlayer && by != NpcRules::Commander::kOurNpc) {
					continue;
				}
				const auto life = key.IsSpawn() ? 0 : SharedRolls::LifeHere(npc.id, true);
				const bool old = !key.IsSpawn() && life < SharedRolls::SessionLife(npc.id);  // its cell brought it back elsewhere since
				ourUps[key] = { .handle = npc.handle, .id = npc.id, .alone = old, .life = life };
				Allies::LookSoon();
				logs::info("NPCs: {} is up here by a spell of {}{}", KeyText(key), by == NpcRules::Commander::kOurPlayer ? "our player's" : "an NPC's we run",
					upsPassed ? "" : " (this session's server passes no such word on)");
				wereUp.insert(key);
				if (!old && theirUps.contains(key)) {
					taken.push_back(key);
				}
			}
			for (const auto& key : taken) {
				GiveUpOurs(key);
			}
			for (auto it = ourUps.begin(); it != ourUps.end();) {
				auto&      up = it->second;
				const auto actor = up.handle.get();
				RaisedRules::Seen seen{ .there = actor && actor->GetFormID() == up.id && !actor->IsDeleted() };
				if (seen.there) {
					seen.life = LifeOf(actor.get());
					seen.has3D = actor->Is3DLoaded();
					const auto commander = actor->GetCommandingActor();
					seen.effect = seen.life != RaisedRules::LIFE_RAISED && FindMaker(actor.get(), commander.get()).effect != nullptr;
				}
				if (up.rules.Fell(seen, a_now)) {
					if (up.said) {
						down(it->first, Protocol::UpEnd::kFell);
					}
					logs::info("NPCs: {}, up by a spell here, fell", KeyText(it->first));
					it = ourUps.erase(it);
					continue;
				}
				if (upsPassed && !up.alone && seen.life == RaisedRules::LIFE_RAISED) {
					const auto max = actor->GetActorValueMax(RE::ActorValue::kHealth);
					const auto share = CopyHealth::LivingShare(CopyHealth::ShareOf(HealthOf(actor.get()), max));
					if (up.reporter.Due(share, hitApplied.contains(it->first), a_now)) {
						up.reporter.Sent(share, a_now);
						a_send(Protocol::Encode(Protocol::NpcUp{ .key = it->first, .what = What::kUp, .share = share, .life = up.life }), true);
						if (!std::exchange(up.said, true)) {
							logs::info("NPCs: {} is up by a spell here: said to the session", KeyText(it->first));
						}
					}
				}
				++it;
			}
		}

		// Frame's: up again after a save, and those whose place we left.
		void TendStood()
		{
			for (auto& [key, one] : stood) {
				if (std::exchange(one.inSave, false)) {
					if (const auto actor = ActorOfStood(one); actor && actor->IsDead()) {
						SetLife(actor.get(), RaisedRules::LIFE_RAISED);  // the save is written: up again
					}
				}
			}
			// One of our own whose place we left lies there: no cell of ours, and no save, keeps it up. It stands again as it loads.
			const auto fewer = std::erase_if(stood, [](const auto& a_one) {
				const auto actor = a_one.second.placed || a_one.second.unseen ? nullptr : ActorOfStood(a_one.second);
				if (!actor || actor->Is3DLoaded()) {
					return false;
				}
				if (!actor->IsDead()) {
					LayDown(actor.get());
				}
				return true;
			});
			if (fewer != 0) {
				NoteStood();
			}
		}

		// Clear's.
		void ClearRaised()
		{
			// Friends' raised bodies lie again as we go on alone; ours stay up, as their spells have them.
			for (const auto& [key, one] : stood) {
				static_cast<void>(LayStood(one));
			}
			stood.clear();
			KeepBodiesUnseen();
			theirUps.clear();
			ourUps.clear();
			wereUp.clear();
			ourDowns.clear();
			upsAsked = false;
			upsPassed = false;
		}

		// ForgetWorld's.
		void RaisedWorldGone()
		{
			// Bodies our spells had up are down until the new world has them up again; friends' are raised again as they load.
			for (const auto& [key, up] : ourUps) {
				if (up.said) {
					ourDowns.push_back(key);
				}
			}
			ourUps.clear();
			wereUp.clear();
			stood.clear();
			KeepBodiesUnseen();
		}

		// BeforeSave's.
		void StoodGoForSave()
		{
			// Our own body that shows a friend's raised one is saved as the body it is: loaded without them it lies dead. The bits
			// alone, for as long as the save is written (the engine's setter would have its 3D and its process follow).
			for (auto& [key, one] : stood) {
				const auto actor = one.placed ? nullptr : ActorOfStood(one);
				if (const auto state = actor ? actor->AsActorState() : nullptr; state && Reanimated(actor.get())) {
					state->actorState1.lifeState = RE::ACTOR_LIFE_STATE::kDead;  // engine-direct: for the save's writing alone, undone next frame by the engine's own setter, +693200
					one.inSave = true;
					logs::info("Save: {}, which a friend's spell has up, is written as the body it is", KeyText(key));
				}
			}
		}
	}

	void Raised(const Protocol::NpcUp& a_msg)
	{
		if (!active) {
			return;
		}
		using What = Protocol::UpWhat;
		switch (a_msg.what) {
		case What::kReads:
			upsPassed = true;
			break;
		case What::kUp:
			if (a_msg.player == ourId || a_msg.player == 0 || (!a_msg.key.IsSpawn() && a_msg.life < SharedRolls::SessionLife(a_msg.key.id))) {
				break;
			}
			if (const auto up = ourUps.find(a_msg.key); up != ourUps.end() && up->second.life == a_msg.life) {
				GiveUpOurs(a_msg.key);  // (one of an older life is another body: it stays up in our world)
			}
			if (theirUps.size() < Protocol::MAX_NPCS || theirUps.contains(a_msg.key)) {
				theirUps[a_msg.key].player = a_msg.player;
				Allies::LookSoon();
				if (health.size() < Protocol::MAX_NPCS || health.contains(a_msg.key)) {
					// Shown at that health as one that lives is; the session has it dead all the same.
					auto& copy = health[a_msg.key];
					copy.Word(a_msg.share);
					copy.SessionRaised();
				}
			}
			break;
		case What::kDown:
			if (a_msg.player != ourId) {
				FriendsFell(a_msg.key);
			}
			break;
		case What::kTaken:
			GiveUpOurs(a_msg.key);
			break;
		case What::kLives:
			if (const auto it = ourUps.find(a_msg.key); it != ourUps.end()) {
				it->second.alone = true;
				it->second.said = false;
				logs::info("NPCs: {}, up by a spell here, lives in player {}'s game: it stays up in our world only", KeyText(a_msg.key), a_msg.player);
			}
			break;
		}
	}
}
