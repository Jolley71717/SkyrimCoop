#include "game/NpcSync.h"

#include "ActionLog.h"
#include "Numbers.h"
#include "game/ActorEngine.h"
#include "game/CellKeep.h"
#include "game/Changes.h"
#include "game/Conversations.h"
#include "game/Followers.h"
#include "game/GameThread.h"
#include "game/Horses.h"
#include "game/Knocks.h"
#include "game/LocalPlayer.h"
#include "game/LootSync.h"
#include "game/NpcRules.h"
#include "game/NpcSyncParts.h"
#include "game/Pairs.h"
#include "game/PlaceRules.h"
#include "game/QuestFlags.h"
#include "game/Scenes.h"

#include <atomic>
#include <map>
#include <mutex>
#include <set>

// One place for each NPC (PlaceRules.h), the game's side: those we run that went out of our loaded world by themselves, our own of
// those another game runs put where that game has them, whose day stands still meanwhile, and all of it back as our own world had it.
namespace NpcSync
{
	namespace
	{
		PlaceRules::Homes               homes;      // under homesLock; outlives the session until each is back, and is in the co-save
		std::mutex                      homesLock;  // (a load reads its record on a thread of its own)
		Clock::time_point               nextHomes{};
		PlaceRules::Stops               stops;      // under stopsLock: ours whose day stands still (PlaceRules::Word::Rests), and those owed it back
		std::mutex                      stopsLock;  // (as homesLock, and taken last: nothing else is locked under it)
		std::set<RE::FormID>            restAgain;  // under stopsLock: those of them awake for a save being written
		bool                            mayRest = false;  // every way the game writes a save is one that wakes them first (SaveCall)
		std::atomic<Clock::rep>         stageMade{ 0 };  // when a quest's stage was last made here

		// Its place alone, for one that need not be loaded (Read asks its graph and its water too).
		std::optional<Protocol::PlayerState> PlaceOf(RE::Actor* a_actor)
		{
			auto state = Space(a_actor);
			if (state) {
				const auto at = a_actor->GetPosition();
				state->x = at.x;
				state->y = at.y;
				state->z = at.z;
				state->heading = a_actor->GetAngleZ();
			}
			return state && state->IsFinite() ? state : std::nullopt;
		}

		// Whether a quest that runs here says what it does: it plays in a scene, or its package is the quest's, or one of those the
		// quest gave it as it filled an alias with it (a package need not name its quest). A quest's script that only moved it
		// leaves nothing to see here.
		bool QuestSends(RE::Actor* a_actor)
		{
			const auto package = a_actor->GetCurrentPackage();
			if (a_actor->GetCurrentScene() || (package && package->ownerQuest && QuestFlags::Runs(*package->ownerQuest))) {
				return true;
			}
			const auto held = package ? a_actor->extraList.GetByType<RE::ExtraAliasInstanceArray>() : nullptr;
			if (!held) {
				return false;
			}
			RE::BSReadLockGuard l{ held->lock };
			return std::ranges::any_of(held->aliases, [&](const RE::BGSRefAliasInstanceData* a_one) {
				return a_one && a_one->quest && a_one->instancedPackages && QuestFlags::Runs(*a_one->quest) && std::ranges::find(*a_one->instancedPackages, package) != a_one->instancedPackages->end();
			});
		}

		bool PutAt(RE::Actor* a_actor, const Protocol::PlayerState& a_at)
		{
			ActionLog::Did("move", a_actor);
			if (!CellKeep::PutInto(a_actor, a_at.cell, a_at.worldspace, Numbers::Point(RE::NiPoint3{ a_at.x, a_at.y, a_at.z }, a_actor->GetPosition(), "an NPC's place"),
					Numbers::Or(a_at.heading, a_actor->GetAngleZ(), "an NPC's heading"))) {
				return false;
			}
			ActorEngine::NotePlaced(a_actor);
			return true;
		}

		// Whether ours may be put somewhere else now: nothing here holds it or would be cut off.
		bool FreeToGo(const Key& a_key, RE::Actor* a_actor, Clock::time_point a_now)
		{
			return !a_actor->IsDeleted() && !a_actor->IsDisabled() && !a_actor->IsDead() && !Reanimated(a_actor) && !a_actor->IsOnMount() &&
			       RiddenByOf(a_actor, RE::PlayerCharacter::GetSingleton()) == RiddenBy::kNobody &&
			       !a_actor->IsPlayerTeammate() && !a_actor->GetCommandingActor() && !Followers::IsFollower(a_key.id) && !Followers::IsUnseen(a_key.id) && !Horses::IsUnseen(a_key.id) &&
			       !Horses::Named(a_key.id) && !a_actor->GetCurrentScene() && !a_actor->IsInCombat() && !a_actor->AsActorState()->IsBleedingOut() && !a_actor->IsInKillMove() && !Pairs::Held(a_actor) && !Knocks::Held(a_actor) && Conversations::TalkTarget() != a_key.id &&
			       !FoughtLately(a_key.id, a_now) && !LootSync::MenuShows(a_key.id) && !Changes::Told(a_key) && !kept.contains(a_key) && !standing.contains(a_key) && !stood.contains(a_key) &&
			       !storyLeft.Has(a_key.id) && !sessionDead.contains(a_key);
		}

		// The update hook still moves it as a copy: let go of at the next look over the copies.
		bool MovedAsCopy(const Key& a_key)
		{
			std::scoped_lock l{ copyLock };
			const auto       copy = copies.find(a_key);
			return copy != copies.end() && copy->second.mirror && !copy->second.spawned;
		}

		// Whether the engine does its day, but for our own stopping it: scripts and the console have that flag off for reasons of
		// their own (the one that sets it is +688FB0; its callers are theirs), and those stand.
		bool Awake(RE::Actor* a_actor)
		{
			std::scoped_lock l{ stopsLock };
			return stops.ByUs(a_actor->GetFormID()) || a_actor->GetActorRuntimeData().boolBits.all(RE::Actor::BOOL_BITS::kProcessMe);
		}

		// Put there, and its first place kept; not moved when that can't be kept.
		bool PutAndNote(RE::Actor* a_actor, const Protocol::PlayerState& a_at, const Protocol::PlayerState& a_was, bool a_host)
		{
			std::scoped_lock l{ homesLock };
			const bool awake = Awake(a_actor);
			if (!homes.Room(a_actor->GetFormID(), a_host) || !PutAt(a_actor, a_at)) {
				return false;
			}
			homes.Moved(a_actor->GetFormID(), a_was, a_at, awake, a_host);
			return true;
		}

		// What quests here hold it with packages of theirs, and its scene, as one number.
		std::uint64_t QuestsOf(RE::Actor* a_actor)
		{
			std::uint64_t out = a_actor->GetCurrentScene() ? 1 : 0;
			if (const auto held = a_actor->extraList.GetByType<RE::ExtraAliasInstanceArray>()) {
				RE::BSReadLockGuard l{ held->lock };
				for (const auto* one : held->aliases) {
					if (one && one->quest && one->alias && one->instancedPackages && !one->instancedPackages->empty() && QuestFlags::Runs(*one->quest)) {
						out += ((static_cast<std::uint64_t>(one->quest->GetFormID()) << 32) | one->alias->aliasID) * 0x9E3779B97F4A7C15ull;  // in any order
					}
				}
			}
			return out;
		}

		bool MayStop(RE::Actor* a_actor)
		{
			return PlaceRules::MayStop({
				.persistent = (a_actor->GetFormFlags() & RE::TESForm::RecordFlags::kPersistent) != 0,
				.byRecord = a_actor->inGameFormFlags.all(RE::TESForm::InGameFormFlag::kRefOriginalPersistent),
				.goesOn = a_actor->GetActorRuntimeData().boolBits.all(RE::Actor::BOOL_BITS::kProcessMe),
			});
		}

		// Whoever is owed its day: one we could not find as it was to go on, and those a save names. One of these that sleeps was
		// saved while we had its day stopped, by a way of saving we do not know. (One in memory at a time, as each comes.)
		void WakeLoaded()
		{
			std::scoped_lock l{ stopsLock };
			stops.GiveBack([](RE::FormID a_id) {
				const auto actor = RE::TESForm::LookupByID<RE::Actor>(a_id);
				if (!actor) {
					return false;
				}
				if (!actor->GetActorRuntimeData().boolBits.all(RE::Actor::BOOL_BITS::kProcessMe)) {
					actor->GetActorRuntimeData().boolBits.set(RE::Actor::BOOL_BITS::kProcessMe);  // engine-direct: the flag alone, as the engine reads it, +679D50
					logs::warn("NPCs: our {:08X} was out of memory, or saved, with its day stopped: it goes on", a_id);
				}
				return true;
			});
		}

		void WakeAll()
		{
			std::set<RE::FormID> now;
			{
				std::scoped_lock l{ stopsLock };
				restAgain.clear();
				now = stops.Now();
			}
			for (const auto id : now) {
				SetRest(id, nullptr, false);
			}
		}
	}

	inline namespace Parts
	{
		// One place for each NPC (PlaceRules.h; main thread). Those we run that went out of our loaded world by themselves; what is
		// known of where each NPC another game ran is; and those whose place here our own quest made, which we ask for.
		std::map<Key, AwayOne>          away;
		std::map<Key, PlaceRules::Word> places;
		std::set<Key>                   sentHere;
		std::set<Key>                   placeOwed;  // to be put where its last runner had it, and not yet: not asked for from here meanwhile

		std::optional<PlaceRules::Space> SpaceNow(RE::Actor* a_actor)
		{
			const auto space = Space(a_actor);
			return space ? std::optional{ PlaceRules::SpaceOf(*space) } : std::nullopt;
		}

		// The game's clock, in hours.
		float HoursNow()
		{
			const auto calendar = RE::Calendar::GetSingleton();
			return calendar ? calendar->GetHoursPassed() : 0.0f;
		}

		// One the scan finds in our loaded world no more: kept as ours when it went by itself.
		void GoesAway(const Key& a_key, const Loaded& a_npc)
		{
			const auto actor = a_npc.handle.get();
			if (a_key.IsSpawn() || !Runs(a_key) || away.size() >= PlaceRules::MOST_AWAY || !actor || actor->GetFormID() != a_npc.id || actor->IsDeleted() ||
				actor->IsDisabled() || actor->IsDead()) {
				return;
			}
			const auto now = SpaceNow(actor.get());
			if (PlaceRules::WentAway(a_npc.space, now) && away.try_emplace(a_key, AwayOne{ .handle = a_npc.handle, .id = a_npc.id }).second) {
				++counts.wentAway;
				logs::info("NPCs: {:08X} went to cell {:08X} world {:08X} by itself: still run here, and said to be there", a_key.id, now->cell, now->worldspace);
			}
		}

		// After each scan, before its releases: where those are, and which a friend has come to (let go of below, for their game).
		void TendAway(const SendFn& a_send, Clock::time_point a_now, const std::vector<Protocol::PlayerState>& a_friends)
		{
			Protocol::NpcStates states;
			const auto          flush = [&] {
				if (!states.npcs.empty()) {
					counts.statesSent += states.npcs.size();
					a_send(Protocol::Encode(states), false);
					states.npcs.clear();
				}
			};
			for (auto it = away.begin(); it != away.end();) {
				auto& [key, one] = *it;
				if (!Runs(key) || loaded.contains(key)) {
					it = away.erase(it);  // another game's now, or seen here again
					continue;
				}
				const auto actor = one.handle.get();
				PlaceRules::AwayFacts facts;
				facts.there = actor && actor->GetFormID() == one.id && !actor->IsDeleted() && !actor->IsDisabled();
				const auto at = facts.there ? PlaceOf(actor.get()) : std::nullopt;
				facts.there = at.has_value();
				facts.alive = facts.there && !actor->IsDead();
				for (const auto& state : a_friends) {
					if (const auto apart = at ? PlaceRules::Apart(*at, state) : std::nullopt) {
						facts.nearestFriend = (std::min)(facts.nearestFriend.value_or(*apart), *apart);
					}
				}
				const bool stays = PlaceRules::StaysOurs(facts);
				if (facts.alive && (!stays || a_now >= one.nextState)) {
					one.nextState = a_now + PlaceRules::AWAY_EVERY;
					auto state = *at;
					state.sequence = sequences.Next(key);
					state.sentMs = Protocol::SentMs(a_now);
					states.npcs.push_back({ .key = key, .base = BaseOf(actor.get()), .state = state });
					if (states.npcs.size() >= Protocol::MAX_NPC_STATES) {
						flush();
					}
				}
				if (!stays) {
					logs::info("NPCs: {:08X}, away from here, is let go of: {}", key.id, facts.alive ? "a friend is where it is" : "it is not there any more");
				}
				it = stays ? std::next(it) : away.erase(it);
			}
			flush();
		}

		// Its day stands still, or goes on. The three loops over the actors that are not loaded (+77BE80, +77C280, +77C5F0) and
		// what they call for each (+679D50) pass one without this flag by. Never left off: not in a save, nor after the session;
		// one that can't be found is owed it (PlaceRules::Stops).
		void SetRest(RE::FormID a_id, RE::Actor* a_actor, bool a_rest)
		{
			std::scoped_lock l{ stopsLock };
			if (a_rest == stops.Stopped(a_id) || (a_rest && !mayRest)) {
				return;
			}
			const auto actor = a_actor ? a_actor : RE::TESForm::LookupByID<RE::Actor>(a_id);
			if (!a_rest) {
				if (actor) {
					actor->GetActorRuntimeData().boolBits.set(RE::Actor::BOOL_BITS::kProcessMe);  // engine-direct: the flag alone, as the engine reads it, +679D50
				}
				stops.GoesOn(a_id, actor != nullptr);
			} else if (actor && MayStop(actor)) {
				stops.Stop(a_id);
				actor->GetActorRuntimeData().boolBits.reset(RE::Actor::BOOL_BITS::kProcessMe);  // engine-direct: the flag alone, as the engine reads it, +679D50
			}
		}

		// Before each scan, so none is asked for from a place its last runner did not have it in: our own of each NPC another game
		// runs, or ran last, put there when it is seen here, or is about to be run here, somewhere else.
		void TendPlaces(Clock::time_point a_now, const std::optional<Protocol::PlayerState>& a_here)
		{
			sentHere.clear();
			placeOwed.clear();
			if (!LocalPlayer::InWorld()) {
				return;
			}
			std::size_t hostMoves = 0;
			const auto  hours = HoursNow();
			const auto  madeAt = stageMade.load(std::memory_order_relaxed);
			const auto  stage = madeAt != 0 ? std::optional{ Clock::time_point{ Clock::duration{ madeAt } } } : std::nullopt;
			for (auto& [key, word] : places) {
				if (!word.Open()) {
					SetRest(key.id, nullptr, false);
					continue;
				}
				const auto owner = owners.find(key);
				PlaceRules::Facts facts;
				facts.owner = owner == owners.end() ? PlaceRules::Owner::kNobody : owner->second == ourId ? PlaceRules::Owner::kUs : PlaceRules::Owner::kOther;
				const auto own = facts.owner == PlaceRules::Owner::kUs ? nullptr : RE::TESForm::LookupByID<RE::Actor>(key.id);
				if (own) {
					facts.ours = PlaceOf(own);
					facts.drawn = NpcRules::OursHere(ReadOurs(own)).drawn;
					facts.theirsFromUs = a_here && OverLoadedCell(word.At()) ? PlaceRules::Apart(word.At(), *a_here) : std::nullopt;
					if (facts.drawn || facts.theirsFromUs) {  // else it stays where it is, whatever these say
						facts.host = ourId == hostId;
						facts.sent = QuestSends(own);
						facts.ledElsewhere = facts.host && Scenes::LedElsewhere(own);
						facts.free = FreeToGo(key, own, a_now);
					}
				}
				if (own && facts.owner == PlaceRules::Owner::kOther && MovedAsCopy(key)) {
					std::scoped_lock l{ homesLock };
					homes.Stands(key.id, *facts.ours);
				}
				if (word.StoryMoved(facts.owner, facts.ours, stage, a_now)) {
					logs::info("NPCs: our {:08X} was moved by a quest's stage made here: where its last runner had it holds no more", key.id);
				}
				switch (word.Judge(facts, a_now, hours)) {
				case PlaceRules::Do::kNothing:
					break;
				case PlaceRules::Do::kAsk:
					sentHere.insert(key);
					break;
				case PlaceRules::Do::kFollow:
					{
						const auto& at = word.At();
						GameThread::Stage("NpcSync::TendPlaces", key.id);
						if (!MovedAsCopy(key) && !(facts.host && hostMoves++ >= PlaceRules::HOST_FOLLOWS) && PutAndNote(own, at, *facts.ours, facts.host)) {
							word.Followed(a_now);
							++counts.placesTaken;
							logs::info("NPCs: our {:08X} goes from cell {:08X} world {:08X} to where {} it, cell {:08X} world {:08X} ({:.0f},{:.0f},{:.0f})", key.id, facts.ours->cell,
								facts.ours->worldspace, facts.owner == PlaceRules::Owner::kOther ? "its runner has" : "its last runner had", at.cell, at.worldspace, at.x, at.y, at.z);
						} else {
							placeOwed.insert(key);
						}
						break;
					}
				}
				const auto stands = ReadOurs(own);
				SetRest(key.id, own, word.Rests(facts.owner, !stands.on || stands.has3D || stands.attached || stands.attaching, own ? QuestsOf(own) : 0, a_now));
			}
		}

		// Those awake for a save sleep on, once it is written.
		void RestAgain()
		{
			std::set<RE::FormID> again;
			{
				std::scoped_lock l{ stopsLock };
				again.swap(restAgain);
			}
			for (const auto id : again) {
				SetRest(id, nullptr, true);  // the save is written; at the next scan it would have walked out
			}
		}

		// The session ends, or the world goes: whoever we stopped goes on.
		void WakeHomes()
		{
			WakeAll();
			nextHomes = {};  // back at once, before their own day takes them on
		}

		void ClearPlaces()
		{
			away.clear();
			places.clear();
			sentHere.clear();
			placeOwed.clear();
		}

		// Those away are let go of with the rest; what their runners said of the others holds in the new world too.
		void PlacesWorldGone()
		{
			away.clear();
			sentHere.clear();
			placeOwed.clear();
			for (auto& [key, word] : places) {
				const auto owner = owners.find(key);
				word.World(owner != owners.end() && owner->second != ourId);
			}
		}
	}

	void TendHomes()
	{
		const auto now = Clock::now();
		if (now < nextHomes || !LocalPlayer::InWorld()) {
			return;
		}
		nextHomes = now + SCAN_EVERY;
		std::scoped_lock l{ homesLock };
		WakeLoaded();
		if (active || homes.homes.empty()) {
			return;
		}
		const auto ui = RE::UI::GetSingleton();
		const bool talk = ui && ui->IsMenuOpen(RE::DialogueMenu::MENU_NAME);
		std::erase_if(homes.homes, [&](const auto& a_one) {
			const auto& [id, home] = a_one;
			PlaceRules::HomeFacts facts;
			const auto            own = RE::TESForm::LookupByID<RE::Actor>(id);
			if (own) {
				facts.now = PlaceOf(own);
				facts.gone = own->IsDeleted() || own->IsDead();
				facts.follows = own->IsPlayerTeammate();
				facts.directed = QuestSends(own);
				facts.free = !talk && FreeToGo(Key{ id, 0 }, own, now);
			}
			const auto what = PlaceRules::Returns(home, facts);
			if (what == PlaceRules::Return::kForget) {
				logs::info("NPCs: our {:08X} is not put back any more: it is home, or its own world has it elsewhere since", id);
				return true;
			}
			if (what == PlaceRules::Return::kWait) {
				return false;
			}
			if (!PutAt(own, home.at)) {
				return false;  // its cell is attached only just
			}
			logs::info("NPCs: our {:08X} is back where our own world had it, cell {:08X} world {:08X}: no session goes on", id, home.at.cell, home.at.worldspace);
			return true;
		});
	}

	void WriteCoSave(SKSE::SerializationInterface* a_intf)
	{
		GameThread::Part("NPCs: whose day we stopped, into a save", [&] {
			std::set<RE::FormID> stopped;
			{
				std::scoped_lock l{ stopsLock };
				stopped = stops.ForSave(restAgain);
			}
			if (!stopped.empty()) {
				const auto words = PlaceRules::WriteStops(stopped);
				if (!a_intf->OpenRecord(COSAVE_STOPS, PlaceRules::STOPS_VERSION) || !a_intf->WriteRecordData(words.data(), static_cast<std::uint32_t>(words.size() * sizeof(words[0])))) {
					logs::warn("Co-save: could not write whose day we stopped: they go on in the save itself");
					GameThread::SaveFailed();
				}
			}
		});
		std::scoped_lock l{ homesLock };
		if (homes.homes.empty()) {
			return;
		}
		const auto words = PlaceRules::WriteHomes(homes.homes);
		if (!a_intf->OpenRecord(COSAVE_HOMES, PlaceRules::HOMES_VERSION) || !a_intf->WriteRecordData(words.data(), static_cast<std::uint32_t>(words.size() * sizeof(words[0])))) {
			logs::warn("Co-save: could not write where our own NPCs stood before the session: after a load of this save they stay where it had them");
			GameThread::SaveFailed();
			return;
		}
		logs::info("Co-save: {} of our own NPCs, elsewhere for the session, are noted, to be put back", homes.homes.size());
	}

	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		std::vector<std::uint32_t> words;
		if (a_length % sizeof(std::uint32_t) == 0 && a_length <= (1 + PlaceRules::MOST_HOMES * PlaceRules::HOME_WORDS) * sizeof(std::uint32_t)) {
			words.resize(a_length / sizeof(std::uint32_t));
			if (a_intf->ReadRecordData(words.data(), a_length) != a_length) {
				words.clear();
			}
		}
		auto read = PlaceRules::ReadHomes(a_version, words, [&](std::uint32_t a_id) {
			RE::FormID now = 0;
			return a_intf->ResolveFormID(a_id, now) ? now : 0u;
		});
		if (!read) {
			logs::warn("Co-save: a list of our own NPCs to be put back that can't be read (version {}, {} bytes): they stay where the save has them", a_version, a_length);
			return;
		}
		logs::info("Co-save: {} of our own NPCs, elsewhere for a session, are to be put back", read->size());
		std::scoped_lock l{ homesLock };
		homes.homes = std::move(*read);  // whose day we stopped is SKNS's to say: a script may have put one of these to sleep since
	}

	void ReadStops(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		std::vector<std::uint32_t> words;
		if (a_length % sizeof(std::uint32_t) == 0 && a_length <= (1 + PlaceRules::MOST_STOPS) * sizeof(std::uint32_t)) {
			words.resize(a_length / sizeof(std::uint32_t));
			if (a_intf->ReadRecordData(words.data(), a_length) != a_length) {
				words.clear();
			}
		}
		const auto read = PlaceRules::ReadStops(a_version, words, [&](std::uint32_t a_id) {
			RE::FormID now = 0;
			return a_intf->ResolveFormID(a_id, now) ? now : 0u;
		});
		if (!read) {
			logs::warn("Co-save: a list of NPCs whose day we stopped that can't be read (version {}, {} bytes)", a_version, a_length);
			return;
		}
		std::scoped_lock l{ stopsLock };
		for (const auto id : *read) {
			stops.Owe(id);
		}
	}

	void RevertCoSave()
	{
		std::scoped_lock l{ homesLock };
		homes.homes.clear();
		std::scoped_lock s{ stopsLock };
		stops.Forget();
		restAgain.clear();
	}

	void WakeForSave()
	{
		std::set<RE::FormID> rested;
		{
			std::scoped_lock l{ stopsLock };
			rested = restAgain;  // two ways of saving may both say so
			rested.insert(stops.Now().begin(), stops.Now().end());
		}
		WakeAll();  // for as long as the save is written
		std::scoped_lock l{ stopsLock };
		restAgain = std::move(rested);
	}

	void LetRest(bool a_may)
	{
		mayRest = a_may;
	}

	void NoteStage()
	{
		stageMade.store(Clock::now().time_since_epoch().count(), std::memory_order_relaxed);
	}
}
