#include "game/LootSync.h"

#include "ActionLog.h"
#include "MainThread.h"
#include "Numbers.h"
#include "Text.h"

#include "DevLine.h"
#include "LootMarksRecord.h"
#include "LootWaitRecord.h"
#include "game/MadeThings.h"
#include "game/MarkedThings.h"
#include "game/BodyThings.h"
#include "game/CallHook.h"
#include "game/DropSync.h"
#include "game/EachRules.h"
#include "game/FarHolders.h"
#include "FormIds.h"
#include "game/GameThread.h"
#include "game/LocalPlayer.h"
#include "game/LootRules.h"
#include "game/Followers.h"
#include "game/HouseChests.h"
#include "game/HouseRules.h"
#include "game/Houses.h"
#include "game/Horses.h"
#include "game/NpcSync.h"
#include "game/SharedRolls.h"
#include "game/WorldObjects.h"
#include "net/FormsCommand.h"
#include "net/Identity.h"
#include "net/Session.h"

#include <array>
#include <memory>
#include <numeric>
#include <utility>

namespace LootSync
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		using LootEntry = Protocol::LootEntry;

		// A move of our player's the sink queued, read on the next frame.
		// What the moved stack itself was, read as the engine gave it over (GiveCall): its list, or null for a plain one.
		struct Moving
		{
			RE::FormID        item = 0;
			bool              read = false;
			bool              instance = false;
			std::uint64_t     mark = 0;  // HouseChests::MarkOf
			std::uint64_t     cleanMark = 0;  // ... but for whom it is stolen from
			BodyThings::Stack stack;
			RE::FormID        stolenFrom = 0;
			std::optional<MarkedThings::Told> told;  // what makes it that one, as the session is told it; nothing: plain, or can't be said
		};

		struct Event
		{
			RE::FormID    holder = 0;
			RE::FormID    item = 0;
			std::uint32_t count = 0;
			Moving        moving;        // which stack it was
			std::uint16_t uniqueID = 0;  // the moved stack's own id: the engine gives one only to the forms a script is on (GiveCall)
			bool          take = true;   // from the holder to our player; false: from our player into the holder
			bool          pocket = false;  // through the pickpocket menu: the holder is a living person
			bool          shown = false;   // made while our container menu showed the holder: the stolen ones are known (StolenBook)
		};

		std::mutex         queueLock;
		std::vector<Event> queue;  // under queueLock
		// A Take All of a big chest is a few dozen; past this a new event is dropped (the first kept) and counted.
		constexpr std::size_t MAX_QUEUED = 2048;
		std::uint64_t         queueDropped = 0;  // under queueLock

		constexpr RE::FormID PLAYER_REF = 0x14;
		constexpr RE::FormID PLAYER_BASE = 0x7;
		constexpr RE::FormID PLAYER_FACTION = 0xDB1;
		constexpr auto       RETRY_EVERY = std::chrono::seconds(1);

		// The holder the container menu shows, from the menu's own open and close events (on the UI's thread, which is
		// the thread the menu reads its list on); 0: none. menuShut: it shut since the tick last looked.
		std::atomic<RE::FormID> menuHolder{ 0 };
		std::atomic<bool>       menuShut{ false };
		std::atomic<RE::FormID> menuLeft{ 0 };  // which it showed, until the frame has read its last moves: that body stays till then
		std::atomic<bool>       menuOpened{ false };  // it opened since the tick last looked
		std::atomic<bool>       menuPocket{ false };  // it shows a living person's pockets
		thread_local bool       devMoving = false;    // the developer channel moves an item as our player's hand does (`loot put`)

		// Everything below, for the tick and SKSE's callbacks (a load, the co-save, a new game), all on the main thread
		// (GameThread.h). Taken by every entry point of LootSync, never
		// while sending (a send may end the session, which calls Clear). The event sinks never take it (the sink queues
		// under queueLock; the menu's sink writes atomics only), so a game write made under it never waits on itself.
		std::mutex stateLock;

		std::uint32_t                  ourId = 0;
		LootRules::Ledger              ledger;
		LootRules::Waiting             waiting;
		EachRules::Told                leftOut;  // a move that failed: said to our player by Frame
		LootRules::TakenBook           taken;
		LootRules::EmptyWatch          empty;
		LootRules::HolderWatch         holderWatch;  // which body each run-time id was, for the two above
		LootRules::SpawnBook           spawnBook;  // friends' spawns' bodies: their moves, for a copy placed again
		std::map<LootRules::SpawnBook::Key, Clock::time_point> deadSince;  // friends' spawns' bodies here: first seen dead
		BodyThings::Readings           readings;   // ... and when each is read next
		BodyThings::PutIn              putIn;      // what is our player's alone and lies in such a body: back into the bag
		thread_local bool              givingBack = false;  // ... as it goes: no move of theirs
		// Which copy holds a spawn's things (its handle), for NpcSync under copyLock: a lock of its own, held for nothing else.
		std::mutex                                        bodyLock;
		std::map<LootRules::SpawnBook::Key, std::uint32_t> bodyOn;
		LootRules::StolenBook          stolenBook;  // what the holder shown in our container menu holds stolen, by whom from
		std::unordered_set<RE::FormID> vendorChests;  // every faction's merchant container
		std::unordered_set<RE::FormID> jailChests;    // every faction's containers for what its jail takes from the player
		// The containers a script put everything our player carried in: said by the script engine's own threads (TookAll), so
		// behind a lock of its own, held for nothing else.
		std::mutex          keptLock;
		LootRules::KeptBook kept;
		bool                           installed = false;
		Clock::time_point              lastBarter{};
		Clock::time_point              nextRetry{};
		Clock::time_point              nextSweep{};
		// Read from the co-save at a load, taken by AfterLoad.
		std::optional<LootRules::Ledger::Mark> loadedMark;
		std::vector<LootEntry>                 loadedWaiting;
		std::vector<std::uint32_t>             loadedPlaces;  // where each was in the save's list
		std::vector<LootMarksRecord::Marked>   loadedMarked;     // the marked ones among them
		std::vector<LootMarksRecord::Marked>   loadedOutMarked;  // ... and among our own on their way
		// ... and of the record of our moves on their way as the save was made: whether the save has one, and what it says.
		bool                                   loadedOutThere = false;
		std::optional<LootSaveRecord::Record>  loadedOut;
		// Our moves on their way as each save of this run was made, by its name; the save being written, and the one being loaded.
		LootRules::SaveBook                    saveBook;
		std::string                            savingName;
		std::string                            loadingName;
		bool                                   guessed = false;  // this world's save is not of this run: such moves of it are not known
		bool                                   loadedUnread = false;  // ... a ledger was there and could not be read
		// The catch-up of this world's newest ask as far as it is here, looked at once its end is (CaughtUp).
		std::vector<LootEntry> catching;

		struct Counts
		{
			std::uint64_t events = 0;         // queued by the sink
			std::uint64_t readAtSave = 0;     // of them, read at a save (BeforeSave)
			std::uint64_t backInBag = 0;      // our player's own things out of a body that won't last, back in the bag
			std::uint64_t backFailed = 0;     // ... that would not go
			std::uint64_t bodyThingsLost = 0;  // of a body placed again: a thing with no form here any more
			std::uint64_t sent = 0;           // our moves sent
			std::uint64_t again = 0;          // ... of them that had waited (busy, a save, a catch-up)
			std::uint64_t emptiedSent = 0;    // our emptied markers
			std::uint64_t heard = 0;          // moves of the session heard
			std::uint64_t made = 0;           // ... made here
			std::uint64_t takes = 0;          // ... of them takes
			std::uint64_t puts = 0;           // ... puts
			std::uint64_t emptied = 0;        // ... emptied markers
			std::uint64_t removed = 0;        // items the markers took out of our copies
			std::uint64_t oldLife = 0;        // moves at a levelled NPC's body of a life before the one that is here
			std::uint64_t shortTakes = 0;     // takes that found fewer here than the move took
			std::uint64_t markedSaid = 0;     // moves of ours of what a player made, said with what makes it that one
			std::uint64_t markedMade = 0;     // ... of friends, made here
			std::uint64_t own = 0;            // our own, echoed (nothing to make)
			std::uint64_t undone = 0;         // our own, made in a world a load replaced: not made here
			std::uint64_t takenBack = 0;      // moves told to take those back in the others' games
			std::uint64_t markersLeft = 0;    // emptied markers not made: the holder has again what we took
			std::uint64_t had = 0;            // numbered before what this world holds
			std::uint64_t held = 0;           // heard while a catch-up was coming
			std::uint64_t voided = 0;         // a catch-up asked for a world since replaced
			std::uint64_t waited = 0;         // waited for their holder
			std::uint64_t skipped = 0;        // not this game's to make (its own judgement)
			std::uint64_t asks = 0;           // catch-ups asked for
			std::uint64_t caughtUp = 0;       // catch-ups done
			std::uint64_t caughtUpMade = 0;   // moves a catch-up made
			std::uint64_t busy = 0;           // our moves answered busy
			std::uint64_t full = 0;           // ... the log full
			std::uint64_t refused = 0;        // ... refused
			std::uint64_t closed = 0;         // ... at a house's chest that is closed to our player
			std::uint64_t stray = 0;          // answers matching no move of ours out
			std::uint64_t replaced = 0;       // our moves answered busy that a load had taken out of the world: not sent again
			std::uint64_t openHeld = 0;       // moves held while their holder was open in our container menu
			std::array<std::uint64_t, LootRules::SCOPE_COUNT> kept{};  // our moves by scope (kShared: reported)
			std::uint64_t stolenSaid = 0;     // our moves of stolen goods, said whom from
			std::uint64_t stolenPuts = 0;     // the session's puts of stolen goods, marked so here
		};
		Counts counts;

		RE::PlayerCharacter* Player()
		{
			return RE::PlayerCharacter::GetSingleton();
		}

		RE::TESObjectREFR* Find(RE::FormID a_id)
		{
			return a_id != 0 ? RE::TESForm::LookupByID<RE::TESObjectREFR>(a_id) : nullptr;
		}

		// The spawn a runtime actor shows (NpcSync: our own spawn, or our copy of a friend's), none for any other. From the
		// tick (NpcSync's frame runs on it too), as Riding asks it.
		std::optional<Protocol::NpcKey> SpawnOf(RE::Actor* a_actor)
		{
			auto key = NpcSync::KeyOf(a_actor);
			return key && key->IsSpawn() ? key : std::nullopt;
		}

		void NoteThread(std::string_view a_what)
		{
			MainThread::Assert(std::format("Loot: {}", a_what));
		}
	}

	// The kind of an item, as the loot rules and quest rewards (QuestRewards.cpp) judge it.
	LootRules::ItemKind KindOf(const RE::TESForm* a_form)
	{
		using K = LootRules::ItemKind;
		if (!a_form) {
			return K::kOther;
		}
		switch (a_form->GetFormType()) {
		case RE::FormType::Weapon:
			return K::kWeapon;
		case RE::FormType::Armor:
			return K::kArmor;
		case RE::FormType::Ammo:
			return K::kAmmo;
		case RE::FormType::AlchemyItem:
			return K::kPotion;
		case RE::FormType::Ingredient:
			return K::kIngredient;
		case RE::FormType::Misc:
			return K::kMisc;
		case RE::FormType::Book:
			return K::kBook;
		case RE::FormType::KeyMaster:
			return K::kKey;
		case RE::FormType::SoulGem:
			return K::kSoulGem;
		case RE::FormType::Scroll:
			return K::kScroll;
		case RE::FormType::Light:
			return K::kLight;
		case RE::FormType::Apparatus:
			return K::kApparatus;
		default:
			return K::kOther;
		}
	}

	const char* KindName(LootRules::ItemKind a_kind)
	{
		using K = LootRules::ItemKind;
		switch (a_kind) {
		case K::kWeapon:
			return "weapon";
		case K::kArmor:
			return "armor";
		case K::kAmmo:
			return "ammo";
		case K::kPotion:
			return "potion";
		case K::kIngredient:
			return "ingredient";
		case K::kMisc:
			return "misc";
		case K::kBook:
			return "book";
		case K::kKey:
			return "key";
		case K::kSoulGem:
			return "soulgem";
		case K::kScroll:
			return "scroll";
		case K::kLight:
			return "light";
		case K::kApparatus:
			return "apparatus";
		case K::kOther:
			break;
		}
		return "other";
	}

	namespace
	{
		// A stack with extras of its own: tempered, enchanted or poisoned by a player, renamed, a soul a player put in. A
		// move carries the base form only, so such a stack is never shared, and never taken here for another game's
		// plain one.
		bool IsInstance(RE::ExtraDataList* a_list)
		{
			if (!a_list) {
				return false;
			}
			if (a_list->HasType<RE::ExtraEnchantment>() || a_list->HasType<RE::ExtraPoison>() || a_list->HasType<RE::ExtraTextDisplayData>() ||
				a_list->HasType<RE::ExtraSoul>()) {
				return true;
			}
			const auto health = a_list->GetByType<RE::ExtraHealth>();
			return health && health->health > 1.0f;
		}

		bool OwnedByPlayer(const RE::TESForm* a_owner)
		{
			return a_owner && (a_owner->GetFormID() == PLAYER_BASE || a_owner->GetFormID() == PLAYER_FACTION);
		}

		bool IsQuestList(RE::ExtraDataList* a_list)
		{
			return a_list && a_list->HasQuestObjectAlias();
		}
	}

	// Whom a stack is marked as stolen from: its owner, but for our player (their own things keep that mark after a drop:
	// DropSync's OwnerForm) and one made at run time, whom no other game knows. 0: nobody.
	RE::FormID StolenFrom(RE::ExtraDataList* a_list)
	{
		const auto owner = a_list ? a_list->GetOwner() : nullptr;
		return owner && !OwnedByPlayer(owner) && !FormIds::IsRuntime(owner->GetFormID()) && owner->Is(RE::FormType::NPC, RE::FormType::Faction) ? owner->GetFormID() : 0;
	}

	namespace
	{
		// How many of a_item a_ref holds as plain stacks, by whom they were stolen from: its count less the stacks that are
		// instances or quest objects.
		HouseRules::ByOwner PlainBy(RE::TESObjectREFR* a_ref, RE::TESBoundObject* a_item)
		{
			auto inventory = a_ref->GetInventory([&](RE::TESBoundObject& a_object) { return &a_object == a_item; });
			const auto it = inventory.find(a_item);
			if (it == inventory.end()) {
				return {};
			}
			HouseRules::ByOwner out;
			auto&               clean = out[0];
			clean = it->second.first;
			if (const auto& entry = it->second.second; entry && entry->extraLists) {
				for (const auto list : *entry->extraLists) {
					if (list && (IsInstance(list) || IsQuestList(list))) {
						clean -= list->GetCount();
					} else if (const auto from = StolenFrom(list); from != 0) {
						const auto n = (std::max)(list->GetCount(), 1);
						clean -= n;
						out[from] += n;
					}
				}
			}
			return out;
		}

		std::int64_t PlainCount(RE::TESObjectREFR* a_ref, RE::TESBoundObject* a_item)
		{
			std::int64_t n = 0;
			for (const auto& [from, count] : PlainBy(a_ref, a_item)) {
				n += count;
			}
			return n;
		}

		// Whether our player taking from a_ref through the menu is a theft: it is owned by someone else, or it has no owner
		// of its own and its cell does (an inn's barrels, a house's chests). For the rig (`loot near`: owned=).
		bool OwnedByOther(RE::TESObjectREFR* a_ref)
		{
			if (const auto owner = a_ref->GetOwner()) {
				return !OwnedByPlayer(owner);
			}
			const auto cell = a_ref->GetParentCell();
			const auto cellOwner = cell ? cell->GetOwner() : nullptr;
			return cellOwner && !OwnedByPlayer(cellOwner);
		}
	}

	namespace
	{
		void CountStolen(const RE::InventoryEntryData* a_entry, LootRules::Stolen& a_out)
		{
			if (!a_entry || !a_entry->extraLists) {
				return;
			}
			for (const auto list : *a_entry->extraLists) {
				if (const auto from = StolenFrom(list); from != 0 && !IsInstance(list) && !IsQuestList(list)) {
					a_out[from] += static_cast<std::uint32_t>((std::max)(list->GetCount(), 1));
				}
			}
		}

		// How many of a_item a_ref holds stolen, by whom from.
		LootRules::Stolen StolenAt(RE::TESObjectREFR* a_ref, RE::TESBoundObject* a_item)
		{
			LootRules::Stolen out;
			for (const auto& [object, value] : a_ref->GetInventory([&](RE::TESBoundObject& a_object) { return &a_object == a_item; })) {
				CountStolen(value.second.get(), out);
			}
			return out;
		}

		// What a_holder holds stolen now, into the book: before our player moves anything there. What it holds at all, when a house's
		// (HouseChests).
		void ReadStolen(RE::FormID a_holder)
		{
			HouseChests::Opened(a_holder);
			std::map<std::uint32_t, LootRules::Stolen> stolen;
			if (const auto ref = Find(a_holder)) {
				for (const auto& [object, value] : ref->GetInventory()) {
					if (LootRules::Stolen of; object && (CountStolen(value.second.get(), of), !of.empty())) {
						stolen.emplace(object->GetFormID(), std::move(of));
					}
				}
			}
			stolenBook.Opened(a_holder, std::move(stolen));
		}

		// n of a_item stolen from a_from into a_ref, marked so. The engine's own way with a stack that carries something: a
		// list from its heap, its constructor's (+157420, ID 11583; SE ID 11437, both CommonLib's), given to AddObjectToContainer,
		// which keeps it (+362610, ID 22507: 0x20 bytes, the same two calls); a stack of more than one says its count on it
		// (+23C660, ID 16130: SetCount, then the owner). CommonLib's class is smaller than the engine's in a build for more than one runtime, so
		// plain new would give it too little room. False: a_from can't be an owner here.
		bool AddStolen(RE::TESObjectREFR* a_ref, RE::TESBoundObject* a_item, std::uint32_t a_count, RE::FormID a_from)
		{
			constexpr std::size_t LIST_BYTES = 0x20;  // 0x18 on 1.5.97, which has no vtable there
			static_assert(sizeof(RE::ExtraDataList) <= LIST_BYTES);
			constexpr std::uint32_t MOST = 0x7FFF;  // a stack's count is 16 bits
			const auto owner = RE::TESForm::LookupByID(a_from);
			if (!owner || !owner->Is(RE::FormType::NPC, RE::FormType::Faction) || FormIds::IsRuntime(a_from)) {
				return false;
			}
			for (auto left = a_count; left != 0;) {
				const auto n = (std::min)(left, MOST);
				const auto memory = RE::malloc(LIST_BYTES);
				if (!memory) {
					ActionLog::Did("give an item to", a_ref);
					a_ref->AddObjectToContainer(a_item, nullptr, static_cast<std::int32_t>(left), nullptr);  // never lost for a mark
					return true;
				}
				const auto list = std::construct_at(static_cast<RE::ExtraDataList*>(memory));
				if (n > 1) {
					list->SetCount(static_cast<std::uint16_t>(n));
				}
				list->SetOwner(owner);
				ActionLog::Did("give an item to", a_ref);
				a_ref->AddObjectToContainer(a_item, list, static_cast<std::int32_t>(n), nullptr);
				left -= n;
			}
			return true;
		}

		// n plain ones of a_item out of a_ref, the stacks stolen from a_from first. How many went: never an instance or a quest's, so
		// fewer when the plain ones run out (LootRules::NextPlain says why the engine is not left to choose; +22DA70, ID 16059, with no
		// list named takes what is in none, and then the first list). a_ours stay (LootRules::Reserve).
		std::uint32_t TakeOut(RE::TESObjectREFR* a_ref, RE::TESBoundObject* a_item, std::uint32_t a_count, RE::FormID a_from, const HouseRules::ByOwner& a_ours = {})
		{
			auto left = a_count;
			// Read anew for each stack: taking one whole frees its list.
			for (int tries = 0; left != 0 && tries < 256; ++tries) {
				std::vector<RE::ExtraDataList*> lists;
				std::vector<LootRules::Stack>   stacks;
				std::int64_t                    unlisted = 0;
				auto                            inventory = a_ref->GetInventory([&](RE::TESBoundObject& a_object) { return &a_object == a_item; });
				for (const auto& [object, value] : inventory) {
					unlisted += value.first;
					if (!value.second || !value.second->extraLists) {
						continue;
					}
					for (const auto list : *value.second->extraLists) {
						if (list) {
							const auto size = static_cast<std::uint32_t>((std::max)(list->GetCount(), 1));
							lists.push_back(list);
							stacks.push_back({ StolenFrom(list), size, IsInstance(list) || IsQuestList(list) });
							unlisted -= size;
						}
					}
				}
				LootRules::Reserve(stacks, unlisted, a_ours);
				auto pick = LootRules::NextStack(stacks, left, a_from);
				if (!pick) {
					pick = LootRules::NextPlain(stacks, unlisted, left);
				}
				if (!pick) {
					break;
				}
				ActionLog::Did("take an item from", a_ref);
				a_ref->RemoveItem(a_item, static_cast<std::int32_t>(pick->count), RE::ITEM_REMOVE_REASON::kRemove, pick->stack == LootRules::UNLISTED ? nullptr : lists[pick->stack], nullptr);
				left -= pick->count;
			}
			if (left != 0) {
				logs::warn("Loot: {} of {:08X} not taken out of {:08X}: only tempered, enchanted, named or quest ones are left there", left, a_item->GetFormID(), a_ref->GetFormID());
			}
			return a_count - left;
		}

		LootRules::Holder HolderOf(RE::TESObjectREFR* a_ref)
		{
			LootRules::Holder holder;
			if (!a_ref || a_ref == Player()) {
				return holder;
			}
			holder.runtime = FormIds::IsRuntime(a_ref->GetFormID());
			holder.asSpawn = Horses::Named(a_ref->GetFormID());
			if (const auto actor = a_ref->As<RE::Actor>()) {
				holder.kind = LootRules::HolderKind::kActor;
				holder.dead = actor->IsDead();
				const auto state = actor->AsActorState();
				holder.raised = state && state->IsReanimated();
				holder.spawn = holder.runtime && SpawnOf(actor).has_value();
				holder.follower = !holder.runtime && (Followers::IsFollower(a_ref->GetFormID()) || NpcSync::DiedFollower(a_ref->GetFormID()));
			} else if (const auto base = a_ref->GetBaseObject(); base && base->GetFormType() == RE::FormType::Container) {
				holder.kind = LootRules::HolderKind::kContainer;
			}
			holder.vendor = vendorChests.contains(a_ref->GetFormID());
			{
				std::lock_guard guard{ keptLock };
				holder.stash = LootRules::IsStash(a_ref->GetFormID(), jailChests, kept);
			}
			const auto cell = a_ref->GetParentCell();
			const auto house = holder.kind == LootRules::HolderKind::kContainer ? Houses::Of(a_ref) : 0;
			holder.house = house != 0;
			holder.storage = OwnedByPlayer(a_ref->GetOwner()) || (cell && OwnedByPlayer(cell->GetOwner())) || Houses::Ours(house);  // a homestead's cells have no owner
			return holder;
		}

		// Which life of a levelled NPC a_ref is in here (LootEntry::life); 0 for every other holder.
		std::uint32_t LifeOf(RE::TESObjectREFR* a_ref)
		{
			// A player's own horse has none: the others see it as a copy, which has no life to compare.
			const auto actor = a_ref && !FormIds::IsRuntime(a_ref->GetFormID()) && !Horses::Named(a_ref->GetFormID()) ? a_ref->As<RE::Actor>() : nullptr;
			return actor ? SharedRolls::LifeHere(actor->GetFormID(), actor->IsDead()) : 0;
		}

		// The item a move is about: the stack moved as it was read when it went (a_moving), else as the side that holds it now
		// reads it by its unique id, is an instance or a quest object, or a plain stack (then a quest object of that item there counts).
		LootRules::Item ItemOf(RE::TESBoundObject* a_item, RE::TESObjectREFR* a_side, std::uint16_t a_uniqueID, const Moving& a_moving = {})
		{
			LootRules::Item item;
			item.kind = KindOf(a_item);
			item.runtime = FormIds::IsRuntime(a_item->GetFormID());
			if (a_moving.read) {
				item.instance = a_moving.instance;
				item.quest = a_moving.stack.quest;
				item.told = a_moving.told.has_value();
				return item;
			}
			item.told = item.runtime && MarkedThings::Read(a_item, nullptr).has_value();  // a brew, which has no list
			if (!a_side) {
				return item;
			}
			auto       inventory = a_side->GetInventory([&](RE::TESBoundObject& a_object) { return &a_object == a_item; });
			const auto it = inventory.find(a_item);
			if (it == inventory.end() || !it->second.second) {
				return item;
			}
			const auto& entry = it->second.second;
			if (a_uniqueID != 0 && entry->extraLists) {
				for (const auto list : *entry->extraLists) {
					const auto id = list ? list->GetByType<RE::ExtraUniqueID>() : nullptr;
					if (id && id->uniqueID == a_uniqueID) {
						item.instance = IsInstance(list);
						item.quest = IsQuestList(list);
						return item;
					}
				}
			}
			item.quest = entry->IsQuestObject();
			return item;
		}

		bool Bartering(Clock::time_point a_now)
		{
			return a_now - lastBarter < LootRules::BARTER_GRACE;
		}

		// Whether a_ref holds anything the session shares, as plain stacks.
		bool HoldsShared(RE::TESObjectREFR* a_ref)
		{
			for (const auto& [object, value] : a_ref->GetInventory()) {
				if (!object || value.first <= 0) {
					continue;
				}
				LootRules::Item item{ .kind = KindOf(object), .runtime = FormIds::IsRuntime(object->GetFormID()) };
				if (LootRules::ItemScope(item) == LootRules::Scope::kShared && PlainCount(a_ref, object) > 0) {
					return true;
				}
			}
			return false;
		}

		// The holder our player's container menu shows now (0: none open), as the UI says it when asked.
		RE::FormID OpenHolder()
		{
			const auto ui = RE::UI::GetSingleton();
			if (!ui || !ui->IsMenuOpen(RE::ContainerMenu::MENU_NAME)) {
				return 0;
			}
			const auto ref = RE::TESObjectREFR::LookupByHandle(RE::ContainerMenu::GetTargetRefHandle());
			return ref ? ref->GetFormID() : 0;
		}

		// Whether our container menu shows a_holder: by its open event (set on the UI's thread as it opens), or by the UI
		// asked now. The menu's list holds that holder's inventory entries, read on the UI's thread as the player takes
		// or stores, so no move is made there while it shows (Make): removing a stack would free an entry the list still
		// names (a crash, or a take of an item that is gone).
		bool ShownInMenu(RE::FormID a_holder)
		{
			return a_holder != 0 && (menuHolder.load() == a_holder || OpenHolder() == a_holder);
		}

		// The menu's rows point at the holder's own extra data lists, and a row is made anew only for an item named as changed: with
		// its holder gone the others point at freed memory. A list that waits for an update (the flag ItemList::Update sets, +905930, ID 51031;
		// SE +856A50, ID 50099) has no row for a click, a hover or "take all". The flag alone, not that call: the refresh it queues would
		// be done before the hide, and lift it.
		void ShutMenu(RE::FormID a_holder)
		{
			const auto ui = RE::UI::GetSingleton();
			const auto queue = RE::UIMessageQueue::GetSingleton();
			if (!ui || !queue || !ShownInMenu(a_holder) || !ui->IsMenuOpen(RE::ContainerMenu::MENU_NAME)) {
				return;
			}
			if (const auto menu = ui->GetMenu<RE::ContainerMenu>(); menu && menu->GetRuntimeData().itemList) {
				menu->GetRuntimeData().itemList->updatePending = true;
			}
			queue->AddMessage(RE::ContainerMenu::MENU_NAME, RE::UI_MESSAGE_TYPE::kHide, nullptr);
			logs::info("Loot: our container menu is shut: {:08X}, which it shows, goes from our world", a_holder);
		}

		// Whether this game can make a move at a_ref now: its cell is in the game's loaded area (an ash pile's or a
		// disabled body's too).
		bool Loaded(RE::TESObjectREFR* a_ref)
		{
			if (!a_ref || a_ref->IsDeleted()) {
				return false;
			}
			const auto cell = a_ref->GetParentCell();
			return cell && cell->IsAttached();
		}

		// A holder about to be read or changed: another body than the one last seen under its id owes nothing of it.
		void Meet(RE::TESObjectREFR* a_holder)
		{
			const auto id = a_holder->GetFormID();
			if (FormIds::IsRuntime(id) && holderWatch.Another(id, a_holder->GetHandle().native_handle())) {
				taken.Forget(id);
				empty.Forget(id);
			}
		}

		// Whether a plugin of this load order numbers a_id.
		bool HasPlugin(RE::FormID a_id)
		{
			const auto place = FormIds::PlaceOf(a_id);
			const auto data = RE::TESDataHandler::GetSingleton();
			return place && data && (place->light ? data->LookupLoadedLightModByIndex(place->index) : data->LookupLoadedModByIndex(static_cast<std::uint8_t>(place->index)));
		}

		// Known by its id alone: a holder whose things are never shared, wherever it is.
		bool KeepsOwnThings(RE::FormID a_id)
		{
			std::lock_guard guard{ keptLock };
			return vendorChests.contains(a_id) || LootRules::IsStash(a_id, jailChests, kept);
		}

		// One move that failed: said, and the next is made (EachRules).
		void LeftOut(const LootEntry& a_move, const char* a_why)
		{
			leftOut.Failed();
			logs::error("Loot: move {} (kind {}, {:08X} x{} at {:08X}) failed and is left out: {}", a_move.number, static_cast<int>(a_move.kind), a_move.itemId, a_move.count, a_move.holderId, a_why);
		}

		// The stacks of what a marked move names in a_ref, less the ones that are our player's own there and in no other game.
		std::vector<MarkedThings::Stack> MarkedIn(RE::TESObjectREFR* a_ref, const LootEntry& a_move, bool a_doubts = true)
		{
			auto                                        stacks = MarkedThings::In(a_ref, a_move);
			std::map<HouseRules::Kind, std::uint32_t> ours;
			for (auto& stack : stacks) {
				const HouseRules::Kind kind{ stack.item->GetFormID(), stack.list ? HouseChests::MarkOf(stack.list) : 0 };
				auto&                  own = ours.try_emplace(kind, HouseChests::OwnAt(a_ref, kind, a_doubts)).first->second;
				const auto             n = (std::min)(own, stack.count);
				own -= n;
				stack.count -= n;
			}
			std::erase_if(stacks, [](const MarkedThings::Stack& a_stack) { return a_stack.count == 0; });
			return stacks;
		}

		// A friend's take of a marked thing, made here. How many went.
		std::uint32_t TakeMarked(RE::TESObjectREFR* a_ref, const LootEntry& a_move)
		{
			auto left = a_move.count;
			for (int tries = 0; left != 0 && tries < 64; ++tries) {  // read anew for each: a stack that goes whole frees its list
				const auto stacks = MarkedIn(a_ref, a_move);
				if (stacks.empty()) {
					break;
				}
				auto it = std::ranges::find(stacks, a_move.stolenFrom, [](const MarkedThings::Stack& a_stack) { return StolenFrom(a_stack.list); });
				it = it != stacks.end() ? it : stacks.begin();
				const auto n = (std::min)(left, it->count);
				ActionLog::Did("take an item from", a_ref);
				a_ref->RemoveItem(it->item, static_cast<std::int32_t>(n), RE::ITEM_REMOVE_REASON::kRemove, it->list, nullptr);
				left -= n;
			}
			return a_move.count - left;
		}

		// Makes a move of the session's here, or says why not now.
		LootRules::Verdict Make(const LootEntry& a_move)
		{
			const auto ref = Find(a_move.holderId);
			const auto item = a_move.kind == LootEntry::kEmptied ? nullptr : RE::TESForm::LookupByID<RE::TESBoundObject>(a_move.itemId);
			if (a_move.kind != LootEntry::kEmptied && !item) {
				++counts.skipped;
				return LootRules::Verdict::kSkip;  // a form this game lacks (FormTranslate leaves those out)
			}
			const bool runtime = FormIds::IsRuntime(a_move.holderId);
			if (!ref) {
				const auto verdict = LootRules::Absent(runtime, HasPlugin(a_move.holderId), KeepsOwnThings(a_move.holderId));
				counts.skipped += verdict == LootRules::Verdict::kSkip ? 1 : 0;
				return verdict;
			}
			if (!runtime && ref->IsDeleted()) {
				LeftOut(a_move, "its holder is deleted here");  // for good: no cell brings it back
				return LootRules::Verdict::kSkip;
			}
			if (Loaded(ref)) {
				if (const auto other = LootRules::OfAnotherLife(a_move.life, LifeOf(ref), ledger.Asking())) {
					counts.oldLife += *other == LootRules::Verdict::kSkip ? 1 : 0;
					return *other;
				}
			}
			const auto facts = HolderOf(ref);
			LootRules::Item itemFacts{ .kind = KindOf(item), .runtime = item && FormIds::IsRuntime(item->GetFormID()) };
			const auto judged = LootRules::Judge(Loaded(ref), facts, itemFacts, a_move.kind == LootEntry::kEmptied, a_move.Pocket());
			if (judged.verdict == LootRules::Verdict::kSkip) {
				++counts.skipped;
			}
			if (judged.verdict != LootRules::Verdict::kMake) {
				return !runtime && !Loaded(ref) && judged.verdict == LootRules::Verdict::kWait ? LootRules::Verdict::kFar : judged.verdict;
			}
			if (ShownInMenu(a_move.holderId) || HouseChests::Watching(a_move.holderId)) {
				// Held until the menu shuts (its close event makes the tick retry at once); the moves after it at this holder
				// wait behind it, in order. Our player sees the copy as it was when the menu opened until then.
				if (counts.openHeld++ == 0) {
					logs::info("Loot: a move at {:08X} waits while our container menu shows it (made once the menu shuts)", a_move.holderId);
				}
				return LootRules::Verdict::kWait;
			}
			if (!HouseChests::MayBeMade(ref, a_move, ourId)) {
				++counts.skipped;
				return LootRules::Verdict::kSkip;
			}
			Meet(ref);
			NoteThread("a container's inventory changed");
			// Its inventory as this game makes it when the place loads (its leveled roll), before the move goes in.
			(void)ref->GetInventoryChanges();
			if (!a_move.marks.Plain()) {
				// What a player made, by itself: no emptied marker is of it (TakenBook), and a plain one never goes in its place.
				if (a_move.Puts()) {
					MarkedThings::Put(ref, a_move);
					++counts.puts;
				} else {
					counts.shortTakes += TakeMarked(ref, a_move) < a_move.count ? 1 : 0;
					++counts.takes;
				}
				HouseChests::MarkedMade(ref, a_move, a_move.playerId == ourId);
				++counts.markedMade;
				++counts.made;
				return LootRules::Verdict::kMake;
			}
			switch (a_move.kind) {
			case LootEntry::kTake:
			case LootEntry::kPick:
				{
					const auto there = PlainBy(ref, item);
					const auto ours = HouseChests::Kept(ref, a_move.itemId, there);
					const auto n = LootRules::TakeHere(a_move.count, HouseRules::ForOthers(there, ours));
					if (n < a_move.count) {
						++counts.shortTakes;
					}
					if (n > 0) {
						(void)TakeOut(ref, item, n, a_move.stolenFrom, ours);
					}
					taken.Took(a_move.holderId, a_move.itemId, a_move.playerId != ourId);
					++counts.takes;
					break;
				}
			case LootEntry::kPut:
			case LootEntry::kPlant:
				if (a_move.stolenFrom != 0 && AddStolen(ref, item, a_move.count, a_move.stolenFrom)) {
					++counts.stolenPuts;
				} else {
					ActionLog::Did("give an item to", ref);
					ref->AddObjectToContainer(item, nullptr, static_cast<std::int32_t>(a_move.count), nullptr);
				}
				taken.Put(a_move.holderId, a_move.itemId, a_move.count, a_move.number);
				empty.AfterPut(a_move.holderId);  // it holds something again: said empty again once our player takes that
				++counts.puts;
				break;
			case LootEntry::kEmptied:
				{
					const auto holder = a_move.holderId;
					const auto spawner = FormIds::IsRuntime(holder) || Horses::Named(holder) ? ourId : 0;  // our own spawn's body; a friend's comes to no marker while undone (Do)
					const auto keeps = [&](std::uint32_t a_item) { return ledger.PutsOut(holder, a_item) + ledger.TakesUndone(holder, spawner, a_item, a_move.life); };
					for (const auto& [itemId, keep] : taken.Emptied(holder, a_move.count, keeps)) {
						const auto object = RE::TESForm::LookupByID<RE::TESBoundObject>(itemId);
						const auto n = object ? LootRules::EmptyHere(PlainCount(ref, object), keep) : 0;
						if (n > 0) {
							counts.removed += TakeOut(ref, object, n, 0);
						}
					}
					++counts.emptied;
					break;
				}
			default:
				return LootRules::Verdict::kSkip;
			}
			++counts.made;
			return LootRules::Verdict::kMake;
		}

		// Whom a_move waits for (Waiting::For): a_spawn, the friend's spawn its holder shows (none: 0, 0).
		LootRules::Waiting::For WaitsFor(const LootEntry& a_move, const LootRules::SpawnBook::Key& a_spawn)
		{
			LootRules::Waiting::For whose{ .spawn = a_spawn };
			if (const auto actor = FormIds::IsRuntime(a_move.holderId) ? RE::TESForm::LookupByID<RE::Actor>(a_move.holderId) : nullptr) {
				whose.saved = NpcSync::StaysInSave(actor);
				if (a_spawn.second != 0 || !whose.saved) {
					whose.handle = actor->GetHandle().native_handle();
				}
			}
			return whose;
		}

		// Waits; what there is no room for any more is said.
		void Wait(const LootEntry& a_move, Clock::time_point a_now, const LootRules::Waiting::For& a_for)
		{
			if (const auto lost = waiting.Add(a_move, a_now, a_for)) {
				LeftOut(*lost, "too many wait for their holder");
			}
		}

		// A move to make: now, or after the ones for its holder that wait already.
		void MakeOrWait(const LootEntry& a_move, Clock::time_point a_now, const LootRules::SpawnBook::Key& a_spawn = {})
		{
			if (waiting.Has(a_move.holderId) || !LocalPlayer::InWorld()) {
				Wait(a_move, a_now, WaitsFor(a_move, a_spawn));
				++counts.waited;
				return;
			}
			switch (Make(a_move)) {
			case LootRules::Verdict::kWait:
			case LootRules::Verdict::kFar:
			case LootRules::Verdict::kDead:
				Wait(a_move, a_now, WaitsFor(a_move, a_spawn));
				++counts.waited;
				break;
			default:
				break;
			}
		}

		// The moves of a friend's spawn's body not yet made on a_copy, our copy of it shown now: all of them when NpcSync placed
		// it again (around a save or a load: a new reference, holding only its base's roll), so it holds what its runner's
		// body holds (SpawnBook).
		LootRules::SpawnBook::Copy AsCopy(RE::Actor* a_actor)
		{
			return a_actor ? LootRules::SpawnBook::Copy{ .id = a_actor->GetFormID(), .handle = a_actor->GetHandle().native_handle() } : LootRules::SpawnBook::Copy{};
		}

		void SyncSpawn(const LootRules::SpawnBook::Key& a_key, RE::Actor* a_actor, Clock::time_point a_now)
		{
			const auto again0 = spawnBook.placedAgain;
			const auto copy = AsCopy(a_actor);
			const auto a_copy = copy.id;
			const auto moves = spawnBook.Sync(a_key, copy);
			if (spawnBook.placedAgain != again0) {
				waiting.Forget(a_key);  // what waited for the copy before is among the moves given now: never made twice
			}
			EachRules::Each(moves, [&](LootEntry a_move) {
				a_move.holderId = a_copy;
				a_move.spawner = 0;
				MakeOrWait(a_move, a_now, a_key);
			}, LeftOut);
			if (spawnBook.placedAgain != again0) {
				logs::info("Loot: our copy {:08X} of player {}'s spawn {:08X} is placed anew: its {} move(s) made on it again", a_copy, a_key.second, a_key.first, moves.size());
			}
		}

		std::int64_t PlayerCount(RE::TESBoundObject* a_item)
		{
			std::int64_t n = 0;
			for (const auto& [object, value] : Player()->GetInventory([&](RE::TESBoundObject& a_object) { return &a_object == a_item; })) {
				n += value.first;
			}
			return n;
		}

		bool HasQueued()
		{
			std::lock_guard guard{ queueLock };
			return !queue.empty();
		}

		// ---- what a friend's spawn's body holds, for its next copy (SpawnBook) ----

		// A stack as it can be made again: its marks, and whether it is worn. a_list none: the plain ones.
		BodyThings::Stack StackOf(RE::TESBoundObject* a_item, RE::ExtraDataList* a_list, std::uint32_t a_count)
		{
			BodyThings::Stack stack{ .kind = { .base = a_item->GetFormID() }, .count = a_count };
			if (!a_list) {
				return stack;
			}
			auto& kind = stack.kind;
			stack.worn = a_list->HasType<RE::ExtraWorn>() || a_list->HasType<RE::ExtraWornLeft>();
			stack.quest = IsQuestList(a_list);
			if (const auto health = a_list->GetByType<RE::ExtraHealth>(); health && health->health > 1.0f) {
				kind.health = health->health;
			}
			if (const auto ench = a_list->GetByType<RE::ExtraEnchantment>(); ench && ench->enchantment) {
				kind.enchantmentMax = ench->charge;
				if (!FormIds::IsRuntime(ench->enchantment->GetFormID())) {
					kind.enchantment = ench->enchantment->GetFormID();
				} else {
					for (const auto effect : ench->enchantment->effects) {
						if (effect && effect->baseEffect) {
							kind.effects.push_back({ effect->baseEffect->GetFormID(), effect->effectItem.magnitude, effect->effectItem.area, effect->effectItem.duration });
						}
					}
				}
			}
			if (const auto charge = a_list->GetByType<RE::ExtraCharge>()) {
				kind.charge = charge->charge;  // a staff's and a game-made enchanted weapon's too, whose enchantment is the form's own
			}
			if (const auto poison = a_list->GetByType<RE::ExtraPoison>(); poison && poison->poison && poison->count > 0) {
				kind.poison = poison->poison->GetFormID();
				kind.poisonCount = poison->count;
			}
			if (const auto soul = a_list->GetByType<RE::ExtraSoul>()) {
				kind.soul = static_cast<std::uint8_t>(soul->GetContainedSoul());
			}
			if (const auto text = a_list->GetExtraTextDisplayData(); text && text->IsPlayerSet() && !text->displayName.empty()) {
				std::string_view name{ text->displayName.c_str() };
				if (text->customNameLength > 0 && text->customNameLength < name.size()) {
					name = name.substr(0, text->customNameLength);  // without the temper's word
				}
				kind.name = name;
			}
			if (const auto owner = a_list->GetOwner(); owner && !FormIds::IsRuntime(owner->GetFormID())) {
				kind.owner = owner->GetFormID();
			}
			return stack;
		}

		// Everything a_body holds now, in the order of the forms' ids, but for a potion made as the game ran: the engine frees one
		// that nothing in the world names (+63F650, ID 36171; SE ID 35269) and may give its id to another. No body rolls one, and
		// our player's own go back to them (GiveBack).
		BodyThings::Things ThingsOf(RE::Actor* a_body)
		{
			BodyThings::Things things;
			for (const auto& [item, value] : a_body->GetInventory()) {
				if (!item || value.first <= 0 || item->Is(RE::FormType::LeveledItem) || (item->Is(RE::FormType::AlchemyItem) && FormIds::IsRuntime(item->GetFormID()))) {
					continue;
				}
				auto left = static_cast<std::uint32_t>(value.first);
				if (const auto& entry = value.second; entry && entry->extraLists) {
					for (const auto list : *entry->extraLists) {
						if (list && left != 0) {
							const auto n = (std::min)(left, static_cast<std::uint32_t>((std::max)(list->GetCount(), 1)));
							auto stack = StackOf(item, list, n);
							if (FormIds::IsRuntime(stack.kind.poison)) {
								stack.kind.poison = stack.kind.poisonCount = 0;
							}
							BodyThings::Add(things, stack);
							left -= n;
						}
					}
				}
				BodyThings::Add(things, StackOf(item, nullptr, left));
			}
			std::ranges::stable_sort(things, {}, [](const BodyThings::Stack& a_one) { return a_one.kind.base; });
			return things;
		}

		std::string ThingsText(std::span<const BodyThings::Stack> a_things)
		{
			std::string text;
			for (const auto& one : a_things) {
				text += std::format("{}{:08X}:{}{}{}", text.empty() ? "" : " ", one.kind.base, one.count, one.kind.Plain() ? "" : "m", one.worn ? "w" : "");
			}
			return text;
		}

		// The enchantment a stack gets: its form, or for one made as the game ran one that does the same (MadeThings::Make).
		RE::FormID EnchantmentOf(const BodyThings::Kind& a_kind, RE::TESBoundObject* a_item)
		{
			if (a_kind.effects.empty()) {
				return a_kind.enchantment;
			}
			std::vector<Protocol::MadePart> parts;
			for (const auto& one : a_kind.effects) {
				parts.push_back({ .effect = one.id, .magnitude = one.magnitude, .area = one.area, .duration = one.duration });
			}
			const auto made = MadeThings::Make(a_item, parts);
			return made ? made->GetFormID() : 0;
		}

		void PutStack(RE::Actor* a_body, const BodyThings::Stack& a_stack)
		{
			constexpr std::size_t   LIST_BYTES = 0x20;  // as AddStolen
			constexpr std::uint32_t MOST = 0x7FFF;
			const auto              item = RE::TESForm::LookupByID<RE::TESBoundObject>(a_stack.kind.base);
			if (!item) {
				++counts.bodyThingsLost;
				logs::warn("Loot: {} of {:08X} can't be put back on a body: no such form any more", a_stack.count, a_stack.kind.base);
				return;
			}
			const auto& kind = a_stack.kind;
			for (auto left = a_stack.count; left != 0;) {
				const auto n = (std::min)(left, MOST);
				const auto memory = kind.Plain() ? nullptr : RE::malloc(LIST_BYTES);
				if (!memory) {
					ActionLog::Did("give an item to", a_body);
					a_body->AddObjectToContainer(item, nullptr, static_cast<std::int32_t>(left), nullptr);
					return;
				}
				const auto            list = std::construct_at(static_cast<RE::ExtraDataList*>(memory));
				Protocol::DroppedItem marks;
				marks.base = kind.base;
				marks.count = 1;
				marks.health = kind.health;
				marks.enchantment = EnchantmentOf(kind, item);
				marks.enchantmentMax = kind.enchantmentMax;
				marks.charge = kind.charge;
				marks.poison = kind.poison;
				marks.poisonCount = kind.poisonCount;
				marks.soul = kind.soul;
				marks.name = kind.name;
				DropSync::DressStack(*list, marks);
				if (n > 1) {
					list->SetCount(static_cast<std::uint16_t>(n));
				}
				if (const auto owner = kind.owner != 0 ? RE::TESForm::LookupByID(kind.owner) : nullptr; owner && owner->Is(RE::FormType::NPC, RE::FormType::Faction)) {
					list->SetOwner(owner);
				}
				ActionLog::Did("give an item to", a_body);
				a_body->AddObjectToContainer(item, list, static_cast<std::int32_t>(n), nullptr);
				left -= n;
			}
		}

		void TakeStack(RE::Actor* a_body, const BodyThings::Stack& a_stack)
		{
			const auto item = RE::TESForm::LookupByID<RE::TESBoundObject>(a_stack.kind.base);
			auto       left = item ? a_stack.count : 0;
			// Read anew for each: taking one whole frees its list.
			for (int tries = 0; left != 0 && tries < 64; ++tries) {
				RE::ExtraDataList* from = nullptr;
				std::uint32_t      n = 0;
				auto               inventory = a_body->GetInventory([&](RE::TESBoundObject& a_object) { return &a_object == item; });
				for (const auto& [object, value] : inventory) {
					if (!value.second || !value.second->extraLists) {
						continue;
					}
					for (const auto list : *value.second->extraLists) {
						if (list && !from && !IsQuestList(list) && StackOf(item, list, 1).kind == a_stack.kind) {
							from = list;
							n = (std::min)(left, static_cast<std::uint32_t>((std::max)(list->GetCount(), 1)));
						}
					}
				}
				if (!from) {
					break;
				}
				ActionLog::Did("take an item from", a_body);
				a_body->RemoveItem(item, static_cast<std::int32_t>(n), RE::ITEM_REMOVE_REASON::kRemove, from, nullptr);
				left -= n;
			}
			if (left != 0 && a_stack.kind.Plain()) {
				(void)TakeOut(a_body, item, left, 0);
			}
		}

		// Our player's own things out of a body that won't last (PutIn), once no menu shows it: the stack itself with all it carries,
		// by the engine's own move (RemoveItem into another, as the container menu's), never one made anew. What will not go stays there,
		// and is read with the body's.
		// a_all: from under an open menu too, as the body goes now.
		void GiveBack(bool a_all = false)
		{
			for (const auto& on : putIn.Bodies()) {
				if (ShownInMenu(on.first)) {
					if (!a_all) {
						continue;
					}
					ShutMenu(on.first);
				}
				const auto player = Player();
				const auto body = Find(on.first);
				if (!player || !body || body->GetHandle().native_handle() != on.second) {
					logs::warn("Loot: the body {:08X} is gone, with {} thing(s) of our player's own in it", on.first, BodyThings::Count(putIn.Back(on)));
					continue;
				}
				NoteThread("our player's own things go back");
				std::size_t back = 0;
				for (const auto& stack : putIn.Back(on)) {
					const auto item = RE::TESForm::LookupByID<RE::TESBoundObject>(stack.kind.base);
					auto       left = item ? stack.count : 0;
					// Read anew for each: a stack that goes whole takes its list along.
					for (int tries = 0; left != 0 && tries < 64; ++tries) {
						RE::ExtraDataList* from = nullptr;
						bool               exact = false;  // the event does not say it of a quest's plain thing: one of those will do too
						std::int64_t       plain = 0;
						std::uint32_t      n = 0;
						auto               inventory = body->GetInventory([&](RE::TESBoundObject& a_object) { return &a_object == item; });
						for (const auto& [object, value] : inventory) {
							plain = value.first;
							if (!value.second || !value.second->extraLists) {
								continue;
							}
							for (const auto list : *value.second->extraLists) {
								if (!list) {
									continue;
								}
								const auto size = (std::max)(list->GetCount(), 1);
								auto       kind = StackOf(item, list, 1).kind;
								kind.owner = 0;
								plain -= size;
								const bool same = IsQuestList(list) == stack.quest;
								if (kind == stack.kind && (same ? !exact : !from)) {
									from = list;
									exact = same;
									n = (std::min)(left, static_cast<std::uint32_t>(size));
								}
							}
						}
						if (!exact && stack.kind.Plain() && !stack.quest && plain > 0) {
							from = nullptr;
							n = static_cast<std::uint32_t>((std::min)(static_cast<std::int64_t>(left), plain));
						}
						if (n == 0) {
							break;
						}
						const auto had = PlayerCount(item);
						givingBack = true;
						ActionLog::Did("take an item from", body);
						body->RemoveItem(item, static_cast<std::int32_t>(n), RE::ITEM_REMOVE_REASON::kStoreInContainer, from, player);
						givingBack = false;
						if (PlayerCount(item) <= had) {
							break;
						}
						left -= n;
						back += n;
					}
					if (left != 0) {
						counts.backFailed += left;
						logs::warn("Loot: {} of {:08X} our player put into the body {:08X} would not go back into the bag: it stays there", left, stack.kind.base, on.first);
					}
				}
				if (back != 0) {
					counts.backInBag += back;
					logs::info("Loot: {} thing(s) that are our player's alone are back in the bag from the body {:08X}, which won't last", back, on.first);
					RE::SendHUDMessage::ShowHUDMessage(Text::Get("loot.own_back").c_str());
				}
			}
		}

		// What it wears, as the body before wore it: armor alone, a dead hand holds nothing.
		void WearAs(RE::Actor* a_body, std::span<const BodyThings::Stack> a_want)
		{
			const auto manager = RE::ActorEquipManager::GetSingleton();
			if (!manager) {
				return;
			}
			const auto worn = [](std::span<const BodyThings::Stack> a_things, RE::FormID a_base) {
				return std::ranges::any_of(a_things, [&](const BodyThings::Stack& a_one) { return a_one.worn && a_one.kind.base == a_base; });
			};
			const auto now = ThingsOf(a_body);
			for (const bool on : { false, true }) {
				std::set<RE::FormID> done;
				for (const auto& one : on ? a_want : std::span<const BodyThings::Stack>{ now }) {
					const auto armor = one.worn && !worn(on ? std::span<const BodyThings::Stack>{ now } : a_want, one.kind.base) ? RE::TESForm::LookupByID<RE::TESObjectARMO>(one.kind.base) : nullptr;
					if (!armor || !done.insert(one.kind.base).second) {
						continue;
					}
					if (on) {
						ActionLog::Did("equip", a_body);
						manager->EquipObject(a_body, armor, nullptr, 1, nullptr, false, true, false, true);
					} else {
						ActionLog::Did("unequip", a_body);
						manager->UnequipObject(a_body, armor, nullptr, 1, nullptr, false, true, false, true);
					}
				}
			}
		}

		// Each friend's spawn's body here: what it holds is read, once its death things are on it (they come in the very call that
		// kills it, +672B90, ID 37198, from +6A9E50, Actor::KillImpl; its own death scripts a little later), and then as Readings says.
		// Another copy of it is made to hold that, before it may be searched (BodyHolds) and before any later move is made there.
		constexpr auto DEAD_FOR = std::chrono::seconds(1);
		void TendBodies(Clock::time_point a_now, bool a_all)
		{
			const auto bodies = NpcSync::SpawnBodies();
			std::erase_if(deadSince, [&](const auto& a_one) { return std::ranges::none_of(bodies, [&](const auto& a_body) { return a_body.first.id == a_one.first.first && a_body.first.spawner == a_one.first.second; }); });
			for (const auto& [spawn, body] : bodies) {
				const LootRules::SpawnBook::Key key{ spawn.id, spawn.spawner };
				const auto                      since = deadSince.try_emplace(key, a_now).first->second;
				const auto                      copy = AsCopy(body.get());
				if (ShownInMenu(copy.id)) {
					if (!a_all) {
						readings.AtOnce(key);  // as it shuts
						continue;
					}
					ShutMenu(copy.id);  // a save takes it out next
				}
				if (!Loaded(body.get()) || !body->Is3DLoaded()) {
					continue;
				}
				if (const auto held = spawnBook.Held(key, copy)) {
					NoteThread("a body's things put back");
					Meet(body.get());
					waiting.Forget(key);  // those after what it held are given to it again (Sync)
					const auto now = ThingsOf(body.get());
					const auto change = BodyThings::ToHold(now, held->things);
					for (const auto& one : change.out) {
						TakeStack(body.get(), one);
					}
					for (const auto& one : change.in) {
						PutStack(body.get(), one);
					}
					WearAs(body.get(), held->things);
					taken.Give(copy.id, held->taken);
					spawnBook.Given(key, copy);
					{
						std::lock_guard guard{ bodyLock };
						bodyOn[key] = copy.handle;
					}
					logs::info("Loot: the body {:08X} of player {}'s spawn {:08X} holds [{}] as before (its own roll was [{}])", copy.id, key.second, key.first, ThingsText(ThingsOf(body.get())),
						ThingsText(now));
					continue;
				}
				if ((!a_all && !readings.Due(key, a_now)) || a_now - since < DEAD_FOR || !spawnBook.Reads(key, copy, waiting.Has(copy.id))) {
					continue;
				}
				auto things = ThingsOf(body.get());
				if (HasQueued()) {
					return;  // our player moved something meanwhile, not noted yet: it would be in these things and be made again too
				}
				readings.Read(key, a_now);
				const auto text = ThingsText(things);
				if (spawnBook.Keep(key, copy, std::move(things), taken.RecordOf(copy.id))) {
					logs::info("Loot: the body {:08X} of player {}'s spawn {:08X} holds [{}]: kept for its next copy", copy.id, key.second, key.first, text);
				}
				std::lock_guard guard{ bodyLock };
				bodyOn[key] = copy.handle;
			}
		}

		// The stack a move was of, on the side that holds it now (as ItemOf reads it).
		BodyThings::Stack MovedStack(RE::TESBoundObject* a_item, RE::TESObjectREFR* a_side, std::uint16_t a_uniqueID)
		{
			auto inventory = a_side->GetInventory([&](RE::TESBoundObject& a_object) { return &a_object == a_item; });
			for (const auto& [object, value] : inventory) {
				if (a_uniqueID == 0 || !value.second || !value.second->extraLists) {
					continue;
				}
				for (const auto list : *value.second->extraLists) {
					const auto id = list ? list->GetByType<RE::ExtraUniqueID>() : nullptr;
					if (id && id->uniqueID == a_uniqueID) {
						return StackOf(a_item, list, 1);
					}
				}
			}
			return StackOf(a_item, nullptr, 1);
		}

		using Packets = std::vector<std::vector<std::uint8_t>>;

		std::vector<LootEntry> outbox;  // our moves this frame, sent at its end

		// Our move at a spawn's body goes out naming the spawn (its spawner's own id and the spawner), which every game
		// finds in its own actor of it (protocol 43). Moves already so named (sent again) go as they are.
		void Queue(const LootEntry& a_move)
		{
			auto move = a_move;
			if (move.spawner == 0 && (FormIds::IsRuntime(move.holderId) || Horses::Named(move.holderId))) {
				const auto actor = RE::TESForm::LookupByID<RE::Actor>(move.holderId);
				if (const auto key = actor ? SpawnOf(actor) : std::nullopt) {
					if (!move.marks.Plain()) {  // never said of a spawn's body (LootRules::Of): one that can't be read would spoil its batch
						logs::warn("Loot: a thing our player made, moved at the body {:08X}, is not told", a_move.holderId);
						return;
					}
					move.holderId = key->id;
					move.spawner = key->spawner;
					if (key->spawner != ourId) {
						// Our own, on the copy shown now: what a copy placed again is given too (its echo is not noted).
						SyncSpawn({ key->id, key->spawner }, actor, Clock::now());
						spawnBook.Add(move, AsCopy(actor));
					}
				}
			}
			outbox.push_back(move);
		}

		// A move the session passed on, its holder made this game's: a spawn's body is our own actor of that spawn (the
		// spawn itself when it is ours, else our copy of it; 0 when this game shows none now: not made here).
		LootEntry Localized(const LootEntry& a_move)
		{
			auto move = a_move;
			if (move.spawner != 0) {
				if (move.spawner != ourId) {
					const auto actor = NpcSync::ActorOf(Protocol::NpcKey{ .id = move.holderId, .spawner = move.spawner });
					move.holderId = actor ? actor->GetFormID() : 0;
				}
				move.spawner = 0;
			} else if (Horses::Named(move.holderId)) {
				move.holderId = 0;  // the same reference in everybody's world: ours is another horse
			}
			return move;
		}

		// A move at a friend's dead spawn's body: it is read again at once, and of what is our player's alone we note what lies in it now.
		void NoteOwn(const Event& a_event, RE::TESObjectREFR* a_ref, RE::TESBoundObject* a_item, const LootRules::Holder& a_holder, const LootRules::Item& a_facts)
		{
			const auto body = ourId != 0 && a_holder.spawn && a_holder.dead ? a_ref->As<RE::Actor>() : nullptr;
			const auto key = body ? SpawnOf(body) : std::nullopt;
			if (!key || key->spawner == ourId) {
				return;
			}
			readings.AtOnce({ key->id, key->spawner });
			auto facts = a_facts;
			facts.told = false;  // not said at a spawn's body (LootRules::Of)
			if (LootRules::ItemScope(facts) != LootRules::Scope::kShared) {
				const auto stack = a_event.moving.read ? a_event.moving.stack : MovedStack(a_item, a_event.take ? Player() : a_ref, a_event.uniqueID);
				putIn.Moved({ a_event.holder, body->GetHandle().native_handle() }, stack.kind, stack.quest, a_event.count, !a_event.take, a_event.shown);
			}
		}

		// A put of our player's, a_reported of it told to the session, at a house's chest whose menu didn't show it.
		void NotePut(const Event& a_event, RE::TESObjectREFR* a_ref, const LootRules::Holder& a_holder, std::uint32_t a_reported)
		{
			if (a_event.take || !a_holder.house) {
				return;
			}
			const auto n = HouseRules::Unwatched({ .count = a_event.count, .reported = a_reported, .watched = a_event.shown && HouseChests::Watching(a_event.holder),
				.keepsOwn = a_holder.stash || a_holder.vendor, .quest = a_event.moving.stack.quest });
			HouseChests::PutUnwatched(a_ref, { { a_event.item, a_event.moving.mark }, n });
		}

		// Whom a marked thing our player moved is said to be stolen from. Taken out of its owner's own holder it is marked so by that very
		// take: in the holder it was not.
		RE::FormID OwnerSaid(const Event& a_event, RE::TESObjectREFR* a_ref)
		{
			const auto from = a_event.moving.stolenFrom;
			if (!a_event.take || from == 0) {
				return from;
			}
			const auto cell = a_ref->GetParentCell();
			const auto owner = a_ref->GetOwner() ? a_ref->GetOwner() : cell ? cell->GetOwner() : nullptr;
			return owner && owner->GetFormID() == from ? 0 : from;
		}

		// A queued event, read now: reported when the session shares it. A holder whose moves are the session's and our
		// player took from goes on a_takenFrom (once), for the emptied marker after every event of the frame.
		void Look(const Event& a_event, Clock::time_point a_now, std::vector<RE::FormID>& a_takenFrom)
		{
			const auto ref = Find(a_event.holder);
			const auto item = RE::TESForm::LookupByID<RE::TESBoundObject>(a_event.item);
			if (!ref || !item || a_event.count == 0) {
				return;
			}
			Meet(ref);
			const auto holder = HolderOf(ref);
			if (a_event.shown) {
				HouseChests::Touched(a_event.holder);
			}
			const auto at = HouseChests::At(ref, a_event.shown);
			const auto barter = Bartering(a_now);
			const auto itemFacts = ItemOf(item, a_event.take ? Player() : ref, a_event.uniqueID, a_event.moving);
			const auto scope = LootRules::Of(holder, itemFacts, barter, a_event.pocket);
			++counts.kept[static_cast<std::size_t>(scope)];
			std::uint32_t reported = 0;
			if (scope == LootRules::Scope::kShared && at.told) {
				const auto kind = a_event.pocket ? (a_event.take ? LootEntry::kPick : LootEntry::kPlant) : (a_event.take ? LootEntry::kTake : LootEntry::kPut);
				// What its player made goes by what it is (a brew with no list too); the book of stolen ones is of stacks no list tells apart.
				const auto told = a_event.moving.told ? a_event.moving.told : itemFacts.runtime ? MarkedThings::Read(item, nullptr) : std::nullopt;
				const auto count = (std::min)(a_event.count, Protocol::MAX_LOOT_COUNT);
				const auto shares = itemFacts.instance ? std::vector<LootRules::Share>{ { OwnerSaid(a_event, ref), count } } :
				                                         stolenBook.Moved(a_event.holder, a_event.item, StolenAt(ref, item), count, a_event.take, a_event.shown);
				for (const auto& share : shares) {
					// As it was in the holder: a take out of its owner's own marks it stolen only on its way (OwnerSaid).
					const auto             mark = share.stolenFrom == a_event.moving.stolenFrom ? a_event.moving.mark : a_event.moving.cleanMark;
					const HouseRules::Kind real{ a_event.item, itemFacts.instance ? mark : HouseRules::Mark({ .stolenFrom = share.stolenFrom }) };
					LootEntry move{ .holderId = a_event.holder, .itemId = a_event.item, .count = share.count, .stolenFrom = share.stolenFrom, .house = at.house, .kind = kind, .life = LifeOf(ref) };
					if (told) {
						move.itemId = told->item;
						move.marks = told->marks;
						++counts.markedSaid;
						logs::info("Loot: our player {} {:08X} {} x {:08X} of their own making, or changed by them: the session is told what it is", a_event.take ? "took from" : "put into",
							a_event.holder, share.count, a_event.item);
					}
					HouseChests::Reported(move, real);
					reported += share.count;
					if (a_event.take && at.house != 0) {
						move.count -= HouseChests::TookOwn(ref, real, share.count);
						if (move.count == 0) {
							continue;
						}
					}
					Queue(move);
					if (share.stolenFrom != 0) {
						++counts.stolenSaid;
						logs::info("Loot: {} of {:08X} our player {} {:08X} were stolen from {:08X}: said so", share.count, a_event.item, a_event.take ? "took from" : "put into",
							a_event.holder, share.stolenFrom);
					}
				}
				if (a_event.pocket) {
					logs::info("Loot: our player {} {} of {:08X} {} {:08X}'s pockets; the session is told", a_event.take ? "picked" : "slipped", a_event.count,
						a_event.item, a_event.take ? "out of" : "into", a_event.holder);
				}
			}
			NotePut(a_event, ref, holder, reported);
			NoteOwn(a_event, ref, item, holder, itemFacts);
			if (LootRules::HolderScope(holder, barter) != LootRules::Scope::kShared || holder.storage || holder.house) {
				return;  // storage keeps each player's own, and so does a chest of any player's house: never said empty
			}
			if (!a_event.take) {
				empty.AfterPut(a_event.holder);
			} else if (std::ranges::find(a_takenFrom, a_event.holder) == a_takenFrom.end()) {
				a_takenFrom.push_back(a_event.holder);
			}
		}

		// After the frame's takes from a_holder (a Take All is a few dozen events, all read in one frame): when its copy
		// here holds nothing the session shares now, the emptied marker goes after those takes, so every other game has
		// made them before it reads the marker.
		void AfterTakes(RE::FormID a_holder)
		{
			const auto ref = Find(a_holder);
			if (ref && empty.AfterTake(a_holder, HoldsShared(ref))) {
				Queue(LootEntry{ .holderId = a_holder, .itemId = 0, .count = ledger.Saved().next, .kind = LootEntry::kEmptied, .life = LifeOf(ref) });
				++counts.emptiedSent;
				logs::info("Loot: our player emptied {:08X} of what the session shares; the others' copies are told", a_holder);
			}
		}

		// What our moves a load has undone come to, for the others (Ledger::TakeBack). This world is the save's already, so
		// nothing is made here.
		std::vector<LootEntry> Undone()
		{
			auto moves = ledger.TakeBack();
			if (!moves.empty()) {
				counts.takenBack += moves.size();
				logs::info("Loot: the save loaded is from before moves of ours: chests and bags are the save's here, and the session is told to take back what they came to ({} move(s))",
					moves.size());
			}
			return moves;
		}

		// The frame's moves onto a_packets (sent once the state lock is let go), in the order the others must make them:
		// what a load has undone, then ours in the order made. Each is tagged at once, and waits in the ledger while a
		// catch-up is coming or one before it must wait (Ledger::Due).
		void Flush(Packets& a_packets, Clock::time_point a_now)
		{
			std::vector<LootEntry> tagged;
			for (const auto& move : Undone()) {
				tagged.push_back(ledger.Sent(move, a_now, false, true));
			}
			const auto waited = ledger.Unsent();
			for (const auto& move : std::exchange(outbox, {})) {
				(void)ledger.Sent(move, a_now, true);
			}
			const auto due = ledger.Due(a_now);
			counts.again += (std::min)(waited, due.size());  // the ones that waited go first
			tagged.insert(tagged.end(), due.begin(), due.end());
			if (tagged.empty()) {
				return;
			}
			for (auto& packet : Protocol::LootBatches(tagged, Protocol::MessageType::kLoot)) {
				a_packets.push_back(std::move(packet));
			}
			counts.sent += tagged.size();
		}

		std::vector<Event> TakeQueue()
		{
			std::lock_guard guard{ queueLock };
			return std::exchange(queue, {});
		}

		void Push(const Event& a_event)
		{
			std::lock_guard guard{ queueLock };
			if (queue.size() < MAX_QUEUED) {
				queue.push_back(a_event);
			} else {
				++queueDropped;
			}
		}

		// The event of a move names its stack by a unique id, and the engine gives a stack one only when its form or reference must
		// keep its id (+22C310, ID 16053, asks bit 22 of the form's flags; SE +1D9E10, ID 15815), which a script on it sets. A tempered
		// or enchanted thing has none and looked plain. So the stack's list is read where the engine hands it to the one that gets it:
		// TESObjectREFR::AddObjectToContainer (+2E7C40, ID 19688; SE +28D960, ID 19262) and its like for a list that is owned (+2E8940,
		// ID 19708; SE +28E680, ID 19282), each with one call of the add. The event is sent within that call, on the same thread, and
		// the list may be merged into another by then (+22C310's own end), so it is read before.
		using Give = void (*)(RE::InventoryChanges*, RE::TESBoundObject*, RE::ExtraDataList*, std::int32_t, RE::TESObjectREFR*);
		std::array<Give, 2>        give{};
		thread_local const Moving* moving = nullptr;

		template <std::size_t N>
		void GiveCall(RE::InventoryChanges* a_to, RE::TESBoundObject* a_item, RE::ExtraDataList* a_list, std::int32_t a_count, RE::TESObjectREFR* a_from)
		{
			const auto player = Player();
			if (!a_to || !a_item || !a_list || !a_from || !player || (a_to->owner != player && a_from != player)) {
				// A plain one, or none of our player's: made within another move (by a mod, at its event), it is not that one's stack.
				const auto outer = std::exchange(moving, nullptr);
				give[N](a_to, a_item, a_list, a_count, a_from);
				moving = outer;
				return;
			}
			const Moving now{ .item = a_item->GetFormID(), .read = true, .instance = IsInstance(a_list), .mark = HouseChests::MarkOf(a_list), .cleanMark = HouseChests::MarkOf(a_list, false), .stack = StackOf(a_item, a_list, 1),
				.stolenFrom = StolenFrom(a_list), .told = MarkedThings::Read(a_item, a_list) };
			const auto   before = std::exchange(moving, &now);
			give[N](a_to, a_item, a_list, a_count, a_from);
			moving = before;
		}

		Moving MovingOf(RE::FormID a_item)
		{
			return moving && moving->item == a_item ? *moving : Moving{};
		}

		bool HookGive()
		{
			const auto add = RELOCATION_ID(15815, 16053).address();  // +22C310; SE +1D9E10
			const bool se = REL::Module::IsSE();
			const auto plain = RELOCATION_ID(19262, 19688).address();  // +2E7C40; SE +28D960
			const auto owning = RELOCATION_ID(19282, 19708).address();  // +2E8940; SE +28E680
			const auto one = CallHook::Find(plain, se ? 0x73 : 0x6F, add, 1, "Loot", "a thing given to a container");
			const auto owned = CallHook::Find(owning, 0x240, add, 1, "Loot", "an owned thing given to a container");
			if (one.empty() || owned.empty()) {
				return false;
			}
			CallHook::Write(one[0], &GiveCall<0>, give[0]);
			CallHook::Write(owned[0], &GiveCall<1>, give[1]);
			return true;
		}

		class Sink : public RE::BSTEventSink<RE::TESContainerChangedEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::TESContainerChangedEvent* a_event, RE::BSTEventSource<RE::TESContainerChangedEvent>*) override
			{
				// Only our player's own moves: one side is our player, the other a holder. A move made here for the session
				// (between a holder and nobody) or between two others is not.
				if (givingBack || !a_event || a_event->itemCount <= 0 || a_event->baseObj == 0 || HouseChests::GivingBack()) {
					return RE::BSEventNotifyControl::kContinue;
				}
				// Of what our player moves, what was lent them for a friend's use is not the session's: their game says that
				// item's own moves (WorldObjects::PutByUs, TakenByUs).
				auto count = static_cast<std::uint32_t>(a_event->itemCount);
				if (a_event->newContainer == PLAYER_REF && a_event->oldContainer != 0 && a_event->oldContainer != PLAYER_REF) {
					count = WorldObjects::TakenByUs(a_event->oldContainer, a_event->baseObj, count);
					if (count == 0) {
						return RE::BSEventNotifyControl::kContinue;
					}
					Push({ .holder = a_event->oldContainer, .item = a_event->baseObj, .count = count, .moving = MovingOf(a_event->baseObj), .uniqueID = a_event->uniqueID, .take = true,
						.pocket = menuPocket && menuHolder == a_event->oldContainer, .shown = devMoving || menuHolder == a_event->oldContainer });
				} else if (a_event->oldContainer == PLAYER_REF && a_event->newContainer != 0 && a_event->newContainer != PLAYER_REF) {
					const bool byHand = devMoving || menuHolder == a_event->newContainer;  // else a script put it there
					count = WorldObjects::PutByUs(a_event->newContainer, a_event->baseObj, count, byHand);
					if (count == 0) {
						return RE::BSEventNotifyControl::kContinue;
					}
					Push({ .holder = a_event->newContainer, .item = a_event->baseObj, .count = count, .moving = MovingOf(a_event->baseObj), .uniqueID = a_event->uniqueID, .take = false,
						.pocket = menuPocket && menuHolder == a_event->newContainer, .shown = byHand });
				} else if (a_event->oldContainer != 0 && a_event->newContainer != 0) {
					HouseChests::Moved(a_event->oldContainer, a_event->newContainer, a_event->baseObj, static_cast<std::uint32_t>(a_event->itemCount));
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		Sink sink;

		// The references whose cell the engine attached (+2CB870 sends one event for each), while moves wait for one that is far.
		std::mutex              attachLock;
		std::vector<RE::FormID> attached;  // under attachLock
		std::atomic<bool>       anyFar{ false };
		constexpr std::size_t   MAX_ATTACHED = 16384;  // past it the sweep finds them

		class AttachSink : public RE::BSTEventSink<RE::TESCellAttachDetachEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::TESCellAttachDetachEvent* a_event, RE::BSTEventSource<RE::TESCellAttachDetachEvent>*) override
			{
				if (anyFar && a_event && a_event->attached && a_event->reference) {
					const auto base = a_event->reference->GetBaseObject();
					if (base && (base->Is(RE::FormType::Container) || base->Is(RE::FormType::NPC))) {
						std::lock_guard guard{ attachLock };
						if (attached.size() < MAX_ATTACHED) {
							attached.push_back(a_event->reference->GetFormID());
						}
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		AttachSink attachSink;

		constexpr std::size_t SWEEP = 256;  // far holders looked at each second

		// Those far holders that came, or never will.
		void TendFar(Clock::time_point a_now)
		{
			std::vector<RE::FormID> came;
			{
				std::lock_guard guard{ attachLock };
				came.swap(attached);
			}
			for (const auto id : came) {
				waiting.Came(id, a_now);
			}
			if (!came.empty()) {
				nextRetry = {};  // before our player opens what they walked up to
			}
			if (waiting.FarCount() != 0 && a_now >= nextSweep) {
				nextSweep = a_now + RETRY_EVERY;
				waiting.Sweep(SWEEP, a_now, [](std::uint32_t a_id) { return Loaded(Find(a_id)); });
				for (const auto id : FarHolders::Never(a_now, [] {
						 auto away = waiting.Far();
						 std::erase_if(away, [](std::uint32_t a_id) { return Find(a_id) != nullptr; });
						 return away;
					 })) {
					if (!Find(id)) {
						for (const auto& move : waiting.LeaveOut(id)) {
							LeftOut(move, "its holder is in no plugin here, or deleted by one");
						}
					}
				}
			}
		}

		// The container menu's open and close, on the UI's thread: which holder it shows (no move is made there while it
		// does), and that it shut (the moves held for it are made at once). Atomics only: no lock taken on the UI's thread.
		class MenuSink : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* a_event, RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
			{
				if (!a_event || a_event->menuName != RE::ContainerMenu::MENU_NAME) {
					return RE::BSEventNotifyControl::kContinue;
				}
				if (a_event->opening) {
					const auto ref = RE::TESObjectREFR::LookupByHandle(RE::ContainerMenu::GetTargetRefHandle());
					menuPocket = RE::ContainerMenu::GetContainerMode() == RE::ContainerMenu::ContainerMode::kPickpocket;
					menuHolder = ref ? ref->GetFormID() : 0;
					menuOpened = true;
				} else {
					menuLeft = menuHolder.load();
					menuHolder = 0;
					menuShut = true;
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		MenuSink menuSink;

		std::uint32_t Counted(std::uint64_t a_n)
		{
			return static_cast<std::uint32_t>((std::min<std::uint64_t>)(a_n, 0xFFFFFFFF));
		}

		// Our player's moves since the last frame, read as Frame does, but nothing sent. How many.
		std::size_t ReadQueued(Clock::time_point a_now)
		{
			std::vector<RE::FormID> takenFrom;
			std::size_t             read = 0;
			for (const auto& event : TakeQueue()) {
				++counts.events;
				++read;
				Look(event, a_now, takenFrom);
			}
			HouseChests::Settle();
			for (const auto holder : takenFrom) {
				AfterTakes(holder);
			}
			return read;
		}

		// Ours to be sent yet are the ledger's from now, each with its tag; they go out with the next frame of a session.
		void TagUnsent(Clock::time_point a_now)
		{
			for (const auto& move : Undone()) {
				(void)ledger.Sent(move, a_now, true, true);
			}
			for (const auto& move : std::exchange(outbox, {})) {
				(void)ledger.Sent(move, a_now, true);
			}
		}

		// Our player's moves with no session: nobody is told, and only what they do at a house's chests is looked at.
		void ReadAlone()
		{
			for (const auto& event : TakeQueue()) {
				if (event.shown) {
					HouseChests::Touched(event.holder);
				}
				if (const auto ref = event.take ? nullptr : Find(event.holder); ref && RE::TESForm::LookupByID<RE::TESBoundObject>(event.item)) {
					NotePut(event, ref, HolderOf(ref), 0);
				}
			}
			HouseChests::Settle();
			if (menuOpened.exchange(false)) {
				HouseChests::Opened(menuHolder.load());
			}
		}

		// Our moves this world made while the session was not there are not news: they are in this world already.
		void Forget()
		{
			TakeQueue();
			outbox.clear();
			catching.clear();
			empty.Clear();
			holderWatch.Clear();
			spawnBook.Clear();
			deadSince.clear();
			readings.Clear();
			putIn.Clear();
			{
				std::lock_guard guard{ bodyLock };
				bodyOn.clear();
			}
			stolenBook.Clear();
		}
	}

	bool Install()
	{
		std::lock_guard guard{ stateLock };
		if (installed) {
			return true;
		}
		const auto events = RE::ScriptEventSourceHolder::GetSingleton();
		if (!events) {
			logs::warn("Loot: the game's event source is not there; containers and loot are not shared");
			return false;
		}
		if (!HookGive()) {
			logs::warn("Loot: a tempered, enchanted or named thing our player moves is told as a plain one of its kind");
		}
		events->AddEventSink<RE::TESContainerChangedEvent>(&sink);
		events->AddEventSink<RE::TESCellAttachDetachEvent>(&attachSink);
		if (const auto ui = RE::UI::GetSingleton()) {
			ui->AddEventSink<RE::MenuOpenCloseEvent>(&menuSink);
		} else {
			logs::warn("Loot: the UI is not there yet; a container menu is known only by asking it each move");
		}
		if (const auto data = RE::TESDataHandler::GetSingleton()) {
			for (const auto faction : data->GetFormArray<RE::TESFaction>()) {
				if (faction && faction->vendorData.merchantContainer) {
					vendorChests.insert(faction->vendorData.merchantContainer->GetFormID());
				}
				// Where PlayerCharacter::GoToPrison (+759E50, through +75F920) and PayFine (+75A660) put what they take, and
				// ServePrisonTime (+75A390) takes it back from: the faction's crime data.
				if (faction) {
					for (const auto chest : { faction->crimeData.factionPlayerInventoryContainer, faction->crimeData.factionStolenContainer }) {
						if (chest) {
							jailChests.insert(chest->GetFormID());
						}
					}
				}
			}
		}
		std::random_device random;
		ledger.FirstTag(random());
		installed = true;
		logs::info("Loot: watching our player's takes and puts ({} merchants' chests known; {} jail chests and {} script stashes are each player's own)", vendorChests.size(),
			jailChests.size(), LootRules::STASHES.size());
		return true;
	}

	RE::FormID MenuHolder()
	{
		const auto holder = menuHolder.load();
		return holder != 0 ? holder : OpenHolder();
	}

	bool Unread() { return HasQueued(); }

	bool MenuUnread() { return menuOpened.load(); }

	void Alone()
	{
		std::lock_guard guard{ stateLock };
		if (ourId == 0 && LocalPlayer::InWorld()) {
			ReadAlone();
		}
	}

	void Welcomed(std::uint32_t a_playerId)
	{
		std::lock_guard guard{ stateLock };
		if (ourId == 0) {
			ReadAlone();  // what our player did just before
		}
		ourId = a_playerId;
		leftOut.NewSession();
		ledger.Disconnected();
		Forget();
		ledger.Begin();  // from now, moves passed on are held until the catch-up: the ask goes out from the world
	}

	void Frame(const SendFn& a_send)
	{
		Packets packets;
		bool    tell = false;
		{
			std::lock_guard guard{ stateLock };
			const auto      now = Clock::now();
			if (!LocalPlayer::InWorld()) {
				return;  // a loading screen, the main menu: the events wait in the queue, the ask waits, moves heard are held
			}
			// Not before the server knows whose the houses are in this world: until then it goes by the world before a load, and would send
			// moves at a chest that is our player's own here.
			if (const auto ask = Houses::Told() ? ledger.AskDue() : std::nullopt) {
				packets.push_back(Protocol::Encode(*ask));
				++counts.asks;
				logs::info("Loot: asked the session for its moves from {} ({}; ask {})", ask->from, ask->logId == 0 ? "this world was in no session" : "this world's ledger",
					ask->ask);
			}
			if (const auto ui = RE::UI::GetSingleton(); ui && ui->IsMenuOpen(RE::BarterMenu::MENU_NAME)) {
				lastBarter = now;
			}
			std::vector<RE::FormID> takenFrom;
			for (const auto& event : TakeQueue()) {
				++counts.events;
				Look(event, now, takenFrom);
			}
			stolenBook.Settle();
			HouseChests::Settle();
			for (const auto holder : takenFrom) {
				AfterTakes(holder);
			}
			// The menu opened since the last frame: what its holder holds stolen now, before our player moves anything there.
			// After the queue, which may hold the last moves of the menu before.
			if (menuOpened.exchange(false)) {
				ReadStolen(menuHolder.load());
			} else if (menuHolder.load() == 0) {
				stolenBook.Clear();  // it shut, and its last moves are read: others move things there from now on
			}
			if (!HasQueued()) {  // a put on its way to be read may be taken out again by the next
				GiveBack();
				if (menuHolder.load() == 0) {
					menuLeft = 0;
				}
			}
			TendBodies(now, false);
			for (const auto& key : spawnBook.Keys()) {
				const auto copy = NpcSync::ActorOf(Protocol::NpcKey{ .id = key.first, .spawner = key.second });
				SyncSpawn(key, copy.get(), now);
			}
			Flush(packets, now);
			ledger.Expire(now);

			// The moves that wait: every RETRY_EVERY, and at once when our container menu shuts (the moves held while it
			// showed their holder go in then).
			const bool shut = menuShut.exchange(false);
			TendFar(now);
			if (waiting.Size() != 0 && (now >= nextRetry || shut)) {
				nextRetry = now + RETRY_EVERY;
				waiting.Retry(now, [](const LootEntry& a_move) { return EachRules::Or(a_move, Make, LeftOut, LootRules::Verdict::kSkip); }, [](std::uint32_t a_id) {
					const auto ref = Find(a_id);
					return ref ? ref->GetHandle().native_handle() : 0u;
				});
			}
			anyFar = waiting.FarCount() != 0;
			tell = leftOut.Due();
		}
		if (tell) {
			Session::Tell(Text::Note{ "notice.loot_left_out" });
		}
		for (auto& packet : packets) {
			a_send(std::move(packet));
		}
	}

	namespace
	{
		// Does what a move the session passed on is to this world (a_what). a_heard is named as the session named it.
		void Do(const LootEntry& a_heard, LootRules::Ledger::Heard a_what, Clock::time_point a_now)
		{
			const auto move = Localized(a_heard);
			const bool friendsSpawn = a_heard.spawner != 0 && a_heard.spawner != ourId;
			switch (a_what) {
			case LootRules::Ledger::Heard::kMake:
				if (a_heard.kind == LootEntry::kEmptied && ledger.AnyTakesUndone(a_heard.holderId, a_heard.spawner, a_heard.life) &&
					(friendsSpawn || waiting.Has(move.holderId) || !LocalPlayer::InWorld() || !Loaded(Find(move.holderId)))) {
					// Its sender's copy lacked what we took, which is here again. Made now, the marker keeps that (Make); made
					// later, nobody would know.
					++counts.markersLeft;
				} else if (a_heard.count == 0 && !a_heard.Puts() && a_heard.kind != LootEntry::kEmptied) {
					// All they took was what we had put there, which the save has in our bags, or was never here (Ledger::CatchUp).
					if (move.holderId != 0 && move.marks.Plain() && !LootRules::OfAnotherLife(move.life, LifeOf(Find(move.holderId)))) {
						taken.Took(move.holderId, move.itemId, true);
					}
				} else if (friendsSpawn) {
					// With no copy of the spawn shown now: made on the one placed next.
					const LootRules::SpawnBook::Key spawn{ a_heard.holderId, a_heard.spawner };
					const auto                      actor = move.holderId != 0 ? RE::TESForm::LookupByID<RE::Actor>(move.holderId) : nullptr;
					if (spawnBook.Add(a_heard, {})) {
						SyncSpawn(spawn, actor, a_now);
					} else if (move.holderId != 0) {
						MakeOrWait(move, a_now, spawn);
					}
				} else if (move.holderId != 0) {  // 0: a holder this game lacks
					MakeOrWait(move, a_now);
				}
				break;
			case LootRules::Ledger::Heard::kOwn:
				++counts.own;
				ledger.Reached(a_heard);
				HouseChests::Arrived(a_heard.tag);
				// Our put, numbered: a friend's emptied marker as of before it keeps it.
				if (move.Puts() && move.holderId != 0 && move.marks.Plain()) {
					taken.Put(move.holderId, move.itemId, move.count, move.number);
				}
				break;
			case LootRules::Ledger::Heard::kUndone:
				++counts.undone;
				break;
			case LootRules::Ledger::Heard::kHeld:
				++counts.held;
				break;
			case LootRules::Ledger::Heard::kHad:
				++counts.had;
				break;
			case LootRules::Ledger::Heard::kVoid:
				++counts.voided;
				break;
			}
		}
	}

	void Heard(const Protocol::LootBatch& a_batch)
	{
		std::lock_guard guard{ stateLock };
		counts.heard += a_batch.entries.size();
		if (a_batch.ask != 0) {
			// A part of a catch-up: looked at as one, with its end. One of an older ask is none of this world's.
			if (ledger.Awaits(a_batch.ask)) {
				catching.insert(catching.end(), a_batch.entries.begin(), a_batch.entries.end());
			} else {
				counts.voided += a_batch.entries.size();
			}
			return;
		}
		const auto    now = Clock::now();
		std::uint32_t made = 0;
		std::uint32_t player = 0;
		EachRules::Each(a_batch.entries, [&](const LootEntry& a_move) {
			const auto before = counts.made;
			Do(a_move, ledger.Take(a_move, 0, ourId), now);
			if (counts.made != before) {
				++made;
				player = a_move.playerId;
			}
		}, LeftOut);
		if (made != 0) {
			logs::info("Loot: made {} move(s) of player {}'s here (now at {})", made, player, ledger.Saved().next);
		}
	}

	void CaughtUp(const Protocol::LootCaughtUp& a_msg)
	{
		std::lock_guard guard{ stateLock };
		// How many of a move's item its holder holds here now, when that can be known.
		// CatchUp itself takes off our moves still out, when they are this log's: they aren't taken off as in doubt as well.
		const bool same = ledger.Saved().logId == a_msg.logId;
		if (ledger.Awaits(a_msg.ask) && LocalPlayer::InWorld()) {
			(void)ReadQueued(Clock::now());  // what our player took out of a house's chest of their own is off the book first
		}
		const auto have = [same](const LootEntry& a_heard) -> std::optional<std::int64_t> {
			const auto move = Localized(a_heard);
			if ((a_heard.spawner != 0 && a_heard.spawner != ourId) || move.holderId == 0 || waiting.Has(move.holderId) || !LocalPlayer::InWorld()) {
				return std::nullopt;
			}
			const auto ref = Find(move.holderId);
			const auto item = RE::TESForm::LookupByID<RE::TESBoundObject>(move.itemId);
			if (!ref || !item || LootRules::OfAnotherLife(move.life, LifeOf(ref)) || !LootRules::Countable(Loaded(ref), HolderOf(ref), move.Pocket())) {
				return std::nullopt;
			}
			(void)ref->GetInventoryChanges();  // its roll, as in Make
			if (!move.marks.Plain()) {
				std::int64_t n = 0;
				for (const auto& stack : MarkedIn(ref, move, !same)) {
					n += stack.count;
				}
				return n;
			}
			const auto there = PlainBy(ref, item);
			return HouseRules::ForOthers(there, HouseChests::Kept(ref, move.itemId, there, !same));
		};
		const auto uncounted = ledger.uncounted;
		const auto steps = ledger.CatchUp(catching, a_msg, ourId, have);
		if (!steps) {
			return;
		}
		if (!same) {
			waiting.ForgetLives();
		}
		if (ledger.uncounted != uncounted) {
			logs::error("Loot: {} time(s) a holder could not be looked at for the catch-up: its moves are made as they were said", ledger.uncounted - uncounted);
		}
		catching.clear();
		if (const auto undone = std::ranges::count(*steps, LootRules::Ledger::Heard::kUndone, &LootRules::Ledger::Step::what); undone > 0 && std::exchange(guessed, false)) {
			// Not known which of the two: taken so, a thing may be there twice, and none is lost.
			logs::info("Loot: {} move(s) of ours are not in this save's number, and the save is not of this run of the game: taken as made after it, so given back; one still on its way as it was made may be there twice now, or be gone if a friend had just emptied its chest", undone);
		}
		const auto now = Clock::now();
		// The ledger stands past all of them now: nobody says them again.
		EachRules::Each(*steps, [&](const LootRules::Ledger::Step& a_step) {
			Do(a_step.move, a_step.what, now);
			counts.caughtUpMade += a_step.what == LootRules::Ledger::Heard::kMake ? 1 : 0;
		}, [](const LootRules::Ledger::Step& a_step, const char* a_why) { LeftOut(a_step.move, a_why); });
		HouseChests::Settled(ledger.StillOut());
		++counts.caughtUp;
		logs::info("Loot: caught up with the session's moves from {} to {} (ask {}; {} made here, {} waiting for their holder)", a_msg.from, a_msg.next, a_msg.ask,
			counts.caughtUpMade, waiting.Size());
	}

	void SpawnGone(const Protocol::NpcKey& a_spawn)
	{
		std::lock_guard guard{ stateLock };
		spawnBook.Gone({ a_spawn.id, a_spawn.spawner });
		std::lock_guard bodyGuard{ bodyLock };
		bodyOn.erase({ a_spawn.id, a_spawn.spawner });
	}

	bool BodyHolds(const Protocol::NpcKey& a_spawn, RE::Actor* a_body)
	{
		const auto      handle = a_body->GetHandle().native_handle();
		std::lock_guard guard{ bodyLock };
		const auto      it = bodyOn.find({ a_spawn.id, a_spawn.spawner });
		return it == bodyOn.end() || it->second == handle;
	}

	void NextLife(std::uint32_t a_ref)
	{
		std::lock_guard guard{ stateLock };
		taken.Forget(a_ref);
		empty.Forget(a_ref);
	}

	LootRules::SpawnBook::Cut BodiesCutShort()
	{
		std::lock_guard guard{ stateLock };
		return spawnBook.CutShort();
	}

	void Answered(const Protocol::LootBatch& a_batch)
	{
		std::lock_guard guard{ stateLock };
		const auto      now = Clock::now();
		for (const auto& move : a_batch.entries) {
			LootEntry  sent;
			const auto mine = ledger.Answered(move, sent, now);  // one answered busy goes again (Ledger::Due)
			if (mine == LootRules::Ledger::Mine::kNone) {
				++counts.stray;
			}
			if (mine == LootRules::Ledger::Mine::kNow && move.answer != LootEntry::kBusy) {
				HouseChests::NotTaken(sent, move.answer);  // at a house's chest: it goes back, or is remembered as only this game's
			}
			switch (move.answer) {
			case LootEntry::kClosed:
				++counts.closed;
				break;
			case LootEntry::kBusy:
				++counts.busy;
				if (mine == LootRules::Ledger::Mine::kBefore) {
					++counts.replaced;  // made in a world a load took it out of: not this world's to report
				}
				break;
			case LootEntry::kFull:
				if (counts.full++ == 0) {
					logs::info("Loot: the session's log is full; our moves stay this game's own");
				}
				break;
			default:
				if (counts.refused++ == 0) {
					logs::info("Loot: the session refused our move at {:08X} (item {:08X}); it stays this game's own", mine != LootRules::Ledger::Mine::kNone ? sent.holderId : move.holderId,
						mine != LootRules::Ledger::Mine::kNone ? sent.itemId : move.itemId);
				}
				break;
			}
		}
	}

	void BeforeSave(std::string_view a_name)
	{
		std::lock_guard guard{ stateLock };
		savingName = a_name;
		if (ourId == 0) {
			ReadAlone();  // out of a session nobody is told; the save's page of a house's chests holds what they did
			return;
		}
		// The takes since the last frame, read now (Frame's read, without the send): each one at a spawn's body is named by
		// the spawn while our copy of it is still here (Queue: SpawnOf), before NpcSync::BeforeSave takes the copies away.
		// They go out with the next frame, tagged now: the save's page says they are out (WriteCoSave), as it holds them.
		const auto now = Clock::now();
		if (const auto read = ReadQueued(now); read > 0) {
			counts.readAtSave += read;
			logs::info("Loot: {} move(s) of our player read at the save, before the copies are taken out of it; sent with the next frame", read);
		}
		GiveBack(true);
		TendBodies(now, true);  // the copies are taken out next
		TagUnsent(now);
	}

	bool CatchingUp()
	{
		std::lock_guard guard{ stateLock };
		return ledger.Asking();
	}

	bool MayTell(RE::FormID a_holder)
	{
		std::lock_guard guard{ stateLock };
		return ourId != 0 && !ledger.Asking() && !waiting.Has(a_holder);  // a friend's take that waited while the chest was far comes first
	}

	void HandedBack(const LootEntry& a_move)
	{
		std::lock_guard guard{ stateLock };
		auto            move = a_move;
		move.life = LifeOf(Find(move.holderId));
		++counts.markedSaid;
		Queue(move);
	}

	bool MenuShows(RE::FormID a_holder)
	{
		return ShownInMenu(a_holder) || (a_holder != 0 && menuLeft.load() == a_holder);
	}

	bool MenuOpenOn(RE::FormID a_holder)
	{
		const auto ui = RE::UI::GetSingleton();
		return ui && ui->IsMenuOpen(RE::ContainerMenu::MENU_NAME) && ShownInMenu(a_holder);  // a close event missed holds nothing
	}

	void ShutMenuOn(RE::FormID a_holder)
	{
		ShutMenu(a_holder);
	}

	void BodiesGo()
	{
		std::lock_guard guard{ stateLock };
		if (ourId == 0 || !Player()) {
			return;
		}
		std::vector<Event> moves;
		{
			std::lock_guard queued{ queueLock };
			moves = queue;  // they stay there, for what else is made of them
		}
		for (const auto& event : moves) {
			const auto ref = Find(event.holder);
			const auto item = RE::TESForm::LookupByID<RE::TESBoundObject>(event.item);
			if (ref && item && event.count != 0) {
				NoteOwn(event, ref, item, HolderOf(ref), ItemOf(item, event.take ? Player() : ref, event.uniqueID, event.moving));
			}
		}
		GiveBack(true);
	}

	void BeforeLoad(std::string_view a_name)
	{
		std::lock_guard guard{ stateLock };
		loadingName = a_name;
	}

	void AfterLoad(bool a_worked)
	{
		std::lock_guard guard{ stateLock };
		if (!a_worked) {
			// The world is not the save's: what was read for it goes, and the ledger stays the one of the world there is.
			loadingName.clear();
			loadedMark.reset();
			loadedWaiting.clear();
			loadedMarked.clear();
			loadedOutMarked.clear();
			loadedUnread = false;
			loadedOutThere = false;
			loadedOut.reset();
			logs::warn("Loot: the load failed; the ledger stays as it was (next {})", ledger.Saved().next);
			return;
		}
		// What was read is taken here, whatever comes of it: none of it is the next load's.
		const auto saved = std::exchange(loadedMark, std::nullopt);
		if (loadedUnread) {
			loadedMarked.clear();  // the record they go with can't be read: the session is asked for everything, and these would be made twice
		}
		const auto moves = LootMarksRecord::Join(std::exchange(loadedWaiting, {}), std::exchange(loadedPlaces, {}), std::exchange(loadedMarked, {}));
		auto       outRead = std::exchange(loadedOut, std::nullopt);
		if (const auto marked = std::exchange(loadedOutMarked, {}); outRead) {
			std::vector<std::uint32_t> places(outRead->moves.size());
			std::iota(places.begin(), places.end(), 0u);
			outRead->moves = LootMarksRecord::Join(outRead->moves, places, marked);
		}
		const auto name = std::exchange(loadingName, {});
		const bool unread = std::exchange(loadedUnread, false);
		const bool outThere = std::exchange(loadedOutThere, false);
		LootRules::OutAtSave out;
		using From = LootRules::OutAtSave::From;
		taken.Clear();
		guessed = false;
		// The world is the save's from now: moves passed on are held from this moment (the loading screen still up, the
		// ask not sent yet), so the catch-up asked from the save's ledger brings them with the ones before.
		LootRules::TakeWorld(ledger, waiting, ourId != 0, Clock::now(), [&] {
			Forget();
			const auto mark = saved.value_or(LootRules::Ledger::Mark{});
			out = LootRules::JudgeOut(outThere, outRead, mark, saveBook.Of(name, mark), Identity::Get());
			ledger.Loaded(mark, out.moves, Clock::now(), !unread && out.Known());
			guessed = saved && out.from == From::kNowhere;
			const auto now = Clock::now();
			for (const auto& move : moves) {
				Wait(move, now, {});  // one not made, and in the save's number all the same: none may be missing here
			}
		});
		HouseChests::Unanswered(ledger.StillOut());
		if (out.from == From::kIgnored) {
			logs::warn("Loot: this save's record of our moves still on their way is of another ledger, or can't be read, and is left out: none of our moves is taken back, so a thing may be there twice, and none is lost");
		} else if (out.from == From::kAnothers) {
			logs::info("Loot: this save was made by another player: none of our moves was on its way in it, and theirs are theirs to send");
		}
		logs::info("Loot: this world's ledger is {} (next {}), {} move(s) waiting for their holder, {} of ours not numbered yet{}", saved ? "the save's" : "none",
			ledger.Saved().next, moves.size(), ledger.StillOut().size(),
			out.from == From::kRecord ? " (the save says so)" :
			out.from == From::kAnothers ? " (another player's save)" :
			out.from == From::kPage   ? " (this run of the game remembers)" :
			guessed                   ? " (the save has no record of them, and is not of this run of the game: whether any were on their way as it was made is not known)" :
										"");
	}

	void Clear()
	{
		std::lock_guard guard{ stateLock };
		if (ourId != 0 && LocalPlayer::InWorld()) {
			// What our player did just before the end: the session may never hear of it.
			const auto now = Clock::now();
			(void)ReadQueued(now);
			for (const auto& move : std::exchange(outbox, {})) {
				(void)ledger.Sent(move, now, true);
			}
			HouseChests::Unanswered(ledger.StillOut());
		}
		ourId = 0;
		ledger.Disconnected();
		Forget();
	}

	void TookAll(RE::TESObjectREFR* a_holder)
	{
		if (!a_holder) {
			return;
		}
		const auto base = a_holder->GetBaseObject();
		const bool container = base && base->GetFormType() == RE::FormType::Container;
		std::lock_guard guard{ keptLock };
		if (kept.Took(a_holder->GetFormID(), container, FormIds::IsRuntime(a_holder->GetFormID()))) {
			logs::info("Loot: a script put everything our player carries in {:08X}: each player's own from now", a_holder->GetFormID());
		}
	}

	void WriteKept(SKSE::SerializationInterface* a_intf)
	{
		std::vector<RE::FormID> all;
		{
			std::lock_guard guard{ keptLock };
			all.assign(kept.All().begin(), kept.All().end());
		}
		if (all.empty()) {
			return;
		}
		if (!a_intf->OpenRecord(COSAVE_KEPT, COSAVE_KEPT_VERSION)) {
			logs::warn("Co-save: could not open the record of the containers that keep our player's things");
			GameThread::SaveFailed();
			return;
		}
		a_intf->WriteRecordData(all.data(), static_cast<std::uint32_t>(all.size() * sizeof(RE::FormID)));
	}

	void ReadKept(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		if (a_version != COSAVE_KEPT_VERSION || a_length % sizeof(RE::FormID) != 0 || a_length / sizeof(RE::FormID) > LootRules::KeptBook::MAX_KEPT) {
			logs::warn("Co-save: a record of the containers that keep our player's things that can't be read (version {}, {} bytes)", a_version, a_length);
			return;
		}
		std::vector<RE::FormID> all(a_length / sizeof(RE::FormID));
		if (const auto read = a_intf->ReadRecordData(all.data(), a_length); read != a_length) {
			all.resize((std::min<std::size_t>)(read / sizeof(RE::FormID), all.size()));
			logs::warn("Co-save: the record of the containers that keep our player's things ended early: {} of {} read", all.size(), a_length / sizeof(RE::FormID));
		}
		std::lock_guard guard{ keptLock };
		for (const auto saved : all) {
			RE::FormID now = 0;
			if (a_intf->ResolveFormID(saved, now)) {  // a plugin no longer loaded took its container with it
				(void)kept.Took(now, true, false);
			}
		}
	}

	bool SharesPut(std::uint32_t a_holder, std::uint32_t a_item)
	{
		std::lock_guard guard{ stateLock };
		const auto ref = Find(a_holder);
		const auto item = a_item != 0 ? RE::TESForm::LookupByID<RE::TESBoundObject>(a_item) : nullptr;
		if (!ref || !item) {
			return false;
		}
		// As the user's game judges our player's put there (LootSync::Look), with no barter: a script made it.
		return LootRules::Of(HolderOf(ref), ItemOf(item, ref, 0), false) == LootRules::Scope::kShared;
	}

	namespace
	{
		void WriteMarked(SKSE::SerializationInterface* a_intf, std::uint32_t a_type, const std::vector<LootMarksRecord::Marked>& a_marked)
		{
			if (a_marked.empty()) {
				return;
			}
			const auto bytes = LootMarksRecord::Write(a_marked);
			if (!a_intf->OpenRecord(a_type, LootMarksRecord::VERSION) || !a_intf->WriteRecordData(bytes.data(), static_cast<std::uint32_t>(bytes.size()))) {
				logs::warn("Co-save: could not write the moves of what players made ({})", a_marked.size());
				GameThread::SaveFailed();
			}
		}
	}

	void WriteCoSave(SKSE::SerializationInterface* a_intf)
	{
		std::lock_guard guard{ stateLock };  // the tick may be making (and erasing) the moves that wait right now
		const auto      mark = ledger.Saved();
		// Our moves the session has not numbered yet: this save holds them, and the ledger's number does not say so.
		auto       stillOut = ledger.StillOut();
		const auto outCount = stillOut.size();
		// Each record in a guard of its own, its bytes made before it is opened.
		GameThread::Part("Loot: what this run remembers of a save", [&] {
			HouseChests::Settled(stillOut);  // its record, written after this, leaves out what this one holds
			saveBook.Note(std::exchange(savingName, {}), mark, stillOut);
		});
		// Into the save too, for a game started anew: also when there are none, so that is known.
		GameThread::Part("Loot: our moves on their way, into a save", [&] {
			if (mark.logId == 0 && waiting.Size() == 0 && outCount == 0) {
				return;
			}
			auto lists = LootMarksRecord::Split(stillOut);
			WriteMarked(a_intf, COSAVE_OUT_MARKED, lists.marked);
			const auto bytes = LootSaveRecord::Write({ mark.logId, mark.next, LootSaveRecord::Owner(Identity::Get(), mark.logId), std::move(lists.plain) });
			if (!a_intf->OpenRecord(COSAVE_OUT, LootSaveRecord::VERSION) || !a_intf->WriteRecordData(bytes.data(), static_cast<std::uint32_t>(bytes.size()))) {
				logs::warn("Co-save: could not write the record of our moves of loot still on their way");
				GameThread::SaveFailed();
			} else if (outCount != 0) {
				logs::info("Co-save: {} move(s) of loot of ours still on their way written into the save (ledger at {})", outCount, mark.next);
			}
		});
		if (mark.logId == 0 && waiting.Size() == 0) {
			return;  // a world that never was in a session
		}
		std::vector<LootEntry> held;
		waiting.ForEach([&](const LootEntry& a_move) { held.push_back(a_move); });
		const auto all = held.size();
		auto       lists = LootMarksRecord::Split(held);
		held = std::move(lists.plain);
		GameThread::Part("Loot: what players made, of what waits, into a save", [&] { WriteMarked(a_intf, COSAVE_MARKED, lists.marked); });
		const auto written = LootWaitRecord::Write({ mark.logId, mark.next, held });
		if (!a_intf->OpenRecord(COSAVE_LOOT, LootWaitRecord::VERSION)) {
			logs::warn("Co-save: could not open the loot record");
			GameThread::SaveFailed();
			return;
		}
		if (!a_intf->WriteRecordData(written.data(), static_cast<std::uint32_t>(written.size()))) {
			logs::warn("Co-save: could not write the loot record");
			GameThread::SaveFailed();
			return;
		}
		logs::info("Co-save: loot ledger written (next {}, {} move(s) waiting)", mark.next, all);
		// The houses of those moves, in a record of their own: an older version leaves it, and reads the one above as before.
		GameThread::Part("Loot: the houses of what waits, into a save", [&] {
			const auto houses = LootRules::HousesOf(held);
			if (!houses.empty() && (!a_intf->OpenRecord(COSAVE_HOUSES, COSAVE_HOUSES_VERSION) ||
									   !a_intf->WriteRecordData(houses.data(), static_cast<std::uint32_t>(houses.size() * sizeof(LootRules::MoveHouse))))) {
				logs::warn("Co-save: could not write the houses of the moves of loot that wait");
				GameThread::SaveFailed();
			}
		});
		// And the lives of their holders, the same way.
		GameThread::Part("Loot: the lives of what waits, into a save", [&] {
			const auto lives = LootWaitRecord::WriteLives(held);
			if (!lives.empty() && (!a_intf->OpenRecord(COSAVE_LIVES, LootWaitRecord::LIVES_VERSION) || !a_intf->WriteRecordData(lives.data(), static_cast<std::uint32_t>(lives.size())))) {
				logs::warn("Co-save: could not write the lives of the moves of loot that wait");
				GameThread::SaveFailed();
			}
		});
	}

	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		std::lock_guard guard{ stateLock };
		loadedMark.reset();
		loadedWaiting.clear();
		loadedPlaces.clear();
		loadedUnread = true;  // until it is read to its end
		std::vector<std::uint8_t> bytes;
		if (a_length <= LootWaitRecord::MAX_BYTES) {  // before anything is read or held
			bytes.resize(a_length);
			bytes.resize((std::min)(a_intf->ReadRecordData(bytes.data(), a_length), a_length));
		}
		const auto record = LootWaitRecord::Read(a_version, bytes);
		if (!record) {
			logs::warn("Co-save: a loot record that can't be read (version {}, {} bytes); this world asks the session for every move", a_version, a_length);
			return;
		}
		const LootRules::Ledger::Mark mark{ record->logId, record->next };
		std::uint32_t                 lacking = 0;
		for (std::size_t i = 0; i < record->moves.size(); ++i) {
			auto move = record->moves[i];
			// Saved in that game's numbering: the load order may have changed since.
			RE::FormID holder = 0;
			RE::FormID item = 0;
			if (!a_intf->ResolveFormID(move.holderId, holder) || (move.itemId != 0 && !a_intf->ResolveFormID(move.itemId, item))) {
				++lacking;
				continue;
			}
			move.holderId = holder;
			move.itemId = item;
			RE::FormID from = 0;
			move.stolenFrom = move.stolenFrom != 0 && a_intf->ResolveFormID(move.stolenFrom, from) ? from : 0;
			loadedWaiting.push_back(move);
			loadedPlaces.push_back(static_cast<std::uint32_t>(i));
		}
		loadedMark = mark;
		loadedUnread = false;
		logs::info("Co-save: this save's loot ledger is at {} with {} move(s) waiting{}", mark.next, loadedWaiting.size(),
			lacking ? std::format(" ({} of a plugin no longer loaded dropped)", lacking) : "");
	}

	void ReadCoSaveLives(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		std::lock_guard guard{ stateLock };
		std::vector<std::uint8_t> bytes;
		if (a_length <= LootWaitRecord::MAX_MOVES * LootWaitRecord::LIFE_BYTES) {
			bytes.resize(a_length);
			bytes.resize((std::min)(a_intf->ReadRecordData(bytes.data(), a_length), a_length));
		}
		if (bytes.size() != a_length || !LootWaitRecord::NameLives(a_version, bytes, loadedWaiting, loadedPlaces)) {
			logs::warn("Co-save: a record of the lives of waiting moves that can't be read (version {}, {} bytes)", a_version, a_length);
		}
	}

	void ReadCoSaveHouses(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		std::lock_guard guard{ stateLock };
		if (a_version != COSAVE_HOUSES_VERSION || a_length % sizeof(LootRules::MoveHouse) != 0 || a_length / sizeof(LootRules::MoveHouse) > LootRules::Waiting::MAX_WAITING) {
			logs::warn("Co-save: a record of the houses of waiting moves that can't be read (version {}, {} bytes)", a_version, a_length);
			return;
		}
		std::vector<LootRules::MoveHouse> houses(a_length / sizeof(LootRules::MoveHouse));
		if (a_intf->ReadRecordData(houses.data(), a_length) != a_length) {
			logs::warn("Co-save: the record of the houses of waiting moves ended early");
			return;
		}
		for (auto& of : houses) {
			RE::FormID now = 0;
			of.house = a_intf->ResolveFormID(of.house, now) ? now : 0;
		}
		LootRules::NameHouses(loadedWaiting, houses);
	}

	static void ReadMarked(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length, bool a_out)
	{
		std::lock_guard           guard{ stateLock };
		auto&                     into = a_out ? loadedOutMarked : loadedMarked;
		std::vector<std::uint8_t> bytes;
		into.clear();
		if (a_version == LootMarksRecord::VERSION && a_length <= LootMarksRecord::MAX_BYTES) {  // before anything is read or held
			bytes.resize(a_length);
			bytes.resize((std::min)(a_intf->ReadRecordData(bytes.data(), a_length), a_length));
		}
		auto read = LootMarksRecord::Read(a_version, bytes);
		if (!read) {
			logs::warn("Co-save: a record of moves of what players made that can't be read (version {}, {} bytes): those of friends are not made here", a_version, a_length);
			return;
		}
		// Saved in that game's numbering. False: of a plugin no longer loaded.
		const auto now = [&](std::uint32_t& a_id) {
			RE::FormID id = 0;
			const bool there = a_id == 0 || a_intf->ResolveFormID(a_id, id);
			a_id = there ? id : 0;
			return there;
		};
		std::size_t lacking = 0;
		for (auto& one : *read) {
			auto&      move = one.move;
			const bool spawn = move.spawner != 0 && FormIds::IsRuntime(move.holderId);  // named by its spawner's own number
			bool       there = (spawn || now(move.holderId)) && now(move.itemId) && now(move.marks.enchantment) && now(move.marks.poison);
			for (const auto list : { &move.marks.made, &move.marks.poisonMade }) {
				for (auto& part : *list) {
					there = now(part.effect) && there;
				}
			}
			(void)now(move.stolenFrom);
			(void)now(move.house);
			if (!there) {
				++lacking;
				if (!a_out) {
					continue;
				}
				move.itemId = 0;  // ours is known by its tag, whatever became of its forms
				move.marks = {};
				move.back = false;
			}
			if (a_out) {
				move.life = LootEntry::ANY_LIFE;  // as ReadCoSaveOut
			}
			into.push_back(std::move(one));
		}
		logs::info("Co-save: {} move(s) of what players made {}{}", into.size(), a_out ? "of ours on their way" : "wait for their holder",
			lacking ? std::format(" ({} of a plugin no longer loaded)", lacking) : "");
	}

	void ReadCoSaveMarked(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		ReadMarked(a_intf, a_version, a_length, false);
	}

	void ReadCoSaveOutMarked(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		ReadMarked(a_intf, a_version, a_length, true);
	}

	void ReadCoSaveOut(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		std::lock_guard guard{ stateLock };
		loadedOutThere = true;
		loadedOut.reset();
		std::optional<LootSaveRecord::Record> read;
		std::vector<std::uint8_t>             bytes;
		if (a_version != 0 && a_version <= LootSaveRecord::VERSION && a_length <= LootSaveRecord::MAX_BYTES) {  // before anything is read or held
			bytes.resize(a_length);
			bytes.resize((std::min)(a_intf->ReadRecordData(bytes.data(), a_length), a_length));
			read = LootSaveRecord::Read(a_version, bytes);
		}
		if (!read) {
			logs::warn("Co-save: a record of our moves of loot still on their way that can't be read (version {}, {} bytes)", a_version, a_length);
			return;
		}
		// Saved in that game's numbering. Each is known by its tag, whatever became of its forms; a spawn's body is named by its
		// spawner's own number, which is in no load order (a player's own horse may be of it).
		const auto now = [&](std::uint32_t a_saved) {
			RE::FormID id = 0;
			return a_saved != 0 && a_intf->ResolveFormID(a_saved, id) ? id : 0;
		};
		for (auto& move : read->moves) {
			move.holderId = move.spawner != 0 && FormIds::IsRuntime(move.holderId) ? move.holderId : now(move.holderId);
			move.itemId = now(move.itemId);
			move.stolenFrom = now(move.stolenFrom);
			move.life = LootEntry::ANY_LIFE;  // as above
			move.house = now(move.house);
		}
		loadedOut = std::move(read);
		logs::info("Co-save: {} move(s) of loot of ours were still on their way as this save was made (ledger at {})", loadedOut->moves.size(), loadedOut->next);
	}

	void RevertCoSave()
	{
		std::lock_guard guard{ stateLock };
		loadedOutThere = false;
		loadedMarked.clear();
		loadedOutMarked.clear();
		loadedOut.reset();
		loadedUnread = false;
		loadedMark.reset();
		loadedWaiting.clear();
		std::lock_guard keptGuard{ keptLock };
		kept.Clear();
	}

	namespace
	{
		std::string Line(RE::TESObjectREFR* a_ref, float a_dist)
		{
			const auto holder = HolderOf(a_ref);
			std::size_t items = 0;
			std::size_t shared = 0;
			for (const auto& [object, value] : a_ref->GetInventory()) {
				if (!object || value.first <= 0) {
					continue;
				}
				++items;
				LootRules::Item item{ .kind = KindOf(object), .runtime = FormIds::IsRuntime(object->GetFormID()) };
				if (LootRules::ItemScope(item) == LootRules::Scope::kShared && PlainCount(a_ref, object) > 0) {
					++shared;
				}
			}
			const char* kind = holder.kind == LootRules::HolderKind::kContainer ? "container" :
			                   holder.kind == LootRules::HolderKind::kActor     ? (holder.dead ? "body" : "npc") :
			                                                                      "other";
			bool creature = false;
			bool essential = false;
			bool dying = false;
			if (const auto actor = a_ref->As<RE::Actor>()) {
				const auto race = actor->GetRace();
				creature = race && !race->data.flags.any(RE::RACE_DATA::Flag::kPlayable);
				essential = actor->IsEssential() || actor->IsProtected();
				// dying=1: dead to IsDead, its death not done (life state kDying). The game's own activate of an NPC refuses
				// it then (TESNPC::Activate +3C05C0 at 1.7.104 asks +690B60, false for life state 1): no menu opens on it.
				dying = actor->AsActorState()->GetLifeState() == RE::ACTOR_LIFE_STATE::kDying;
			}
			const auto at = a_ref->GetPosition();
			// owned=1: our player taking from it through the menu is a theft (its owner's or its cell's: an inn's barrels).
			return std::format(
				"ref={:08X} kind={} loaded={} items={} shared={} vendor={} storage={} runtime={} owned={} creature={} essential={} dist={:.0f} at=({:.0f},{:.0f},{:.0f}) dying={}",
				a_ref->GetFormID(), kind, Loaded(a_ref) ? 1 : 0, items, shared, holder.vendor ? 1 : 0, holder.storage ? 1 : 0, holder.runtime ? 1 : 0,
				OwnedByOther(a_ref) ? 1 : 0, creature ? 1 : 0, essential ? 1 : 0, a_dist, at.x, at.y, at.z, dying ? 1 : 0);
		}

		float Distance(const RE::TESObjectREFR* a_a, const RE::TESObjectREFR* a_b)
		{
			const auto cellA = a_a ? a_a->GetParentCell() : nullptr;
			const auto cellB = a_b ? a_b->GetParentCell() : nullptr;
			if (!cellA || !cellB) {
				return -1.0f;
			}
			if ((cellA->IsInteriorCell() || cellB->IsInteriorCell()) ? cellA != cellB : a_a->GetWorldspace() != a_b->GetWorldspace()) {
				return -1.0f;
			}
			return a_a->GetPosition().GetDistance(a_b->GetPosition());
		}

		std::string Near(const std::vector<std::string_view>& a_words)
		{
			const auto radius = a_words.size() == 2 ? DevLine::Number(a_words[1]) : std::optional<std::uint64_t>{ 3000 };
			if (a_words.size() > 2 || !radius || *radius == 0 || *radius > 20000) {
				return "error: usage: loot near [radius 1-20000]";
			}
			const auto player = Player();
			const auto tes = RE::TES::GetSingleton();
			if (!player || !tes || !LocalPlayer::InWorld()) {
				return "error: not in the world";
			}
			std::vector<std::pair<float, RE::TESObjectREFR*>> found;
			tes->ForEachReferenceInRange(player, static_cast<float>(*radius), [&](RE::TESObjectREFR* a_ref) {
				if (a_ref && a_ref != player && !a_ref->IsDisabled() && HolderOf(a_ref).kind != LootRules::HolderKind::kOther) {
					found.emplace_back(Distance(player, a_ref), a_ref);
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
			std::ranges::sort(found, {}, &std::pair<float, RE::TESObjectREFR*>::first);
			std::string out = std::format("near={}", found.size());
			for (std::size_t i = 0; i < found.size() && i < 30; ++i) {
				out += " | " + Line(found[i].second, found[i].first);
			}
			return out;
		}

		std::string Inventory(const std::vector<std::string_view>& a_words)
		{
			const auto id = a_words.size() == 2 ? FormsCommand::ParseHex(a_words[1]) : std::nullopt;
			const auto ref = id ? Find(*id) : nullptr;
			if (!ref) {
				return "error: usage: loot inv <hex id of a reference loaded here>";
			}
			std::vector<std::string> items;
			for (const auto& [object, value] : ref->GetInventory()) {
				if (!object || value.first <= 0) {
					continue;
				}
				LootRules::Item item{ .kind = KindOf(object), .runtime = FormIds::IsRuntime(object->GetFormID()) };
				// plain:kind:scope, and the whole count after them when stacks of instances or quest objects make it more
				const auto plain = PlainCount(ref, object);
				// and :from<whom>x<n> for each it was stolen from
				LootRules::Stolen stolen;
				CountStolen(value.second.get(), stolen);
				std::string marks;
				for (const auto& [from, n] : stolen) {
					marks += std::format(":from{:08X}x{}", from, n);
				}
				items.push_back(std::format("{:08X}:{}:{}:{}{}{}", object->GetFormID(), plain, KindName(item.kind), LootRules::ScopeName(LootRules::ItemScope(item)),
					plain != value.first ? std::format(":all{}", value.first) : std::string{}, marks));
			}
			std::ranges::sort(items);
			std::string out = std::format("ref={:08X} items={}", ref->GetFormID(), items.size());
			for (std::size_t i = 0; i < items.size() && i < 80; ++i) {
				out += (i == 0 ? " | " : " ") + items[i];
			}
			return out;
		}

		std::string MarksText(const BodyThings::Kind& a_kind)
		{
			return std::format("health={:.2f} ench={:08X} effects={} max={} charge={:.0f} name={}", a_kind.health, a_kind.enchantment, a_kind.effects.size(), a_kind.enchantmentMax,
				a_kind.charge, a_kind.name.empty() ? "-" : a_kind.name);
		}

		// `loot marks <hex> <item>`: how many of the item a reference holds, and the marks of each stack of it that is no plain one.
		std::string Marks(const std::vector<std::string_view>& a_words)
		{
			const auto id = a_words.size() == 3 ? FormsCommand::ParseHex(a_words[1]) : std::nullopt;
			const auto itemId = a_words.size() == 3 ? FormsCommand::ParseHex(a_words[2]) : std::nullopt;
			const auto ref = id ? Find(*id) : nullptr;
			const auto item = itemId ? RE::TESForm::LookupByID<RE::TESBoundObject>(*itemId) : nullptr;
			if (!ref || !item) {
				return "error: usage: loot marks <hex id of a reference loaded here> <item hex>";
			}
			std::int64_t all = 0;
			std::size_t  marked = 0;
			std::string  text;
			auto         inventory = ref->GetInventory([&](RE::TESBoundObject& a_object) { return &a_object == item; });
			for (const auto& [object, value] : inventory) {
				all += value.first;
				if (!value.second || !value.second->extraLists) {
					continue;
				}
				for (const auto list : *value.second->extraLists) {
					if (!list) {
						continue;
					}
					if (const auto kind = StackOf(item, list, 1).kind; !kind.Plain()) {
						++marked;
						text += " | " + MarksText(kind);
					}
				}
			}
			return std::format("count={} marked={}{}", all, marked, text);
		}

		// `loot take|put <holder> <item> 1 marked`: one that is no plain item (tempered, enchanted, named), its own marks with it, as the
		// menu hands the engine the stack's list. The answer says the marks, read before it moves.
		std::string MoveMarked(RE::TESObjectREFR* a_from, RE::TESObjectREFR* a_to, RE::TESBoundObject* a_item, bool a_take, RE::TESObjectREFR* a_holder)
		{
			auto inventory = a_from->GetInventory([&](RE::TESBoundObject& a_object) { return &a_object == a_item; });
			for (const auto& [object, value] : inventory) {
				if (!value.second || !value.second->extraLists) {
					continue;
				}
				for (const auto list : *value.second->extraLists) {
					if (!list || IsQuestList(list)) {
						continue;
					}
					const auto kind = StackOf(a_item, list, 1).kind;
					if (kind.Plain()) {
						continue;
					}
					if (menuHolder.load() == 0) {
						ReadStolen(a_holder->GetFormID());
					}
					devMoving = true;
					ActionLog::Did("take an item from", a_from);
					a_from->RemoveItem(a_item, 1, RE::ITEM_REMOVE_REASON::kStoreInContainer, list, a_to);
					devMoving = false;
					return std::format("{} 1 marked {}", a_take ? "took" : "put", MarksText(kind));
				}
			}
			return std::format("error: {} holds none of {:08X} with marks", a_take ? "the holder" : "our player", a_item->GetFormID());
		}

		// `loot take|put <holder> <item> <n>`: our player moves n of the item as the container menu's take and store do.
		std::string Move(const std::vector<std::string_view>& a_words)
		{
			const bool take = a_words[0] == "take";
			const bool marked = a_words.size() == 5 && a_words[3] == "1" && a_words[4] == "marked";
			const bool reads = a_words.size() == 4 || marked;
			const auto holderId = reads ? FormsCommand::ParseHex(a_words[1]) : std::nullopt;
			const auto itemId = reads ? FormsCommand::ParseHex(a_words[2]) : std::nullopt;
			const auto n = reads ? DevLine::Number(a_words[3]) : std::nullopt;
			const auto holder = holderId ? Find(*holderId) : nullptr;
			const auto item = itemId ? RE::TESForm::LookupByID<RE::TESBoundObject>(*itemId) : nullptr;
			const auto player = Player();
			if (!holder || !item || !n || *n == 0 || *n > Protocol::MAX_LOOT_COUNT || !player || holder == player) {
				return std::format("error: usage: loot {} <holder hex> <item hex> <count>, or 1 marked", take ? "take" : "put");
			}
			const auto from = take ? holder : static_cast<RE::TESObjectREFR*>(player);
			const auto to = take ? static_cast<RE::TESObjectREFR*>(player) : holder;
			if (marked) {
				return MoveMarked(from, to, item, take, holder);
			}
			const auto have = PlainCount(from, item);
			if (have < static_cast<std::int64_t>(*n)) {
				return std::format("error: {} holds {} of {:08X} plain", take ? "the holder" : "our player", have, item->GetFormID());
			}
			logs::info("Loot: the developer channel has our player {} {} x {:08X} {} {:08X}", take ? "take" : "put", *n, item->GetFormID(), take ? "from" : "into",
				holder->GetFormID());
			if (menuHolder.load() == 0) {
				ReadStolen(holder->GetFormID());  // as the menu's opening does; a tick later it is dropped, once the move is read
			}
			devMoving = true;
			ActionLog::Did("take an item from", from);
			from->RemoveItem(item, static_cast<std::int32_t>(*n), RE::ITEM_REMOVE_REASON::kStoreInContainer, nullptr, to);
			devMoving = false;
			return std::format("{} {}", take ? "took" : "put", *n);
		}

		// `loot find <kind>`: the first playable item of that kind the base game (Skyrim.esm) has, by form id.
		std::string FindKind(const std::vector<std::string_view>& a_words)
		{
			if (a_words.size() != 2) {
				return "error: usage: loot find <book|key|weapon|misc>";
			}
			const auto data = RE::TESDataHandler::GetSingleton();
			if (!data) {
				return "error: no game data";
			}
			RE::FormID best = 0;
			const auto consider = [&](RE::TESForm* a_form, bool a_ok) {
				if (a_ok && a_form && a_form->GetPlayable() && (a_form->GetFormID() >> 24) == 0 && a_form->GetName() && a_form->GetName()[0] != '\0' &&
					(best == 0 || a_form->GetFormID() < best)) {
					best = a_form->GetFormID();
				}
			};
			if (a_words[1] == "book") {
				for (const auto book : data->GetFormArray<RE::TESObjectBOOK>()) {
					consider(book, book && book->CanBeTaken() && !book->TeachesSpell() && !book->TeachesSkill());
				}
			} else if (a_words[1] == "key") {
				for (const auto key : data->GetFormArray<RE::TESKey>()) {
					consider(key, true);
				}
			} else if (a_words[1] == "weapon") {
				for (const auto weapon : data->GetFormArray<RE::TESObjectWEAP>()) {
					consider(weapon, weapon && !weapon->formEnchanting && weapon->GetWeaponType() == RE::WEAPON_TYPE::kOneHandDagger);
				}
			} else if (a_words[1] == "misc") {
				for (const auto misc : data->GetFormArray<RE::TESObjectMISC>()) {
					consider(misc, misc && misc->GetFormID() != 0xF);  // not gold: the rig moves gold on its own
				}
			} else {
				return "error: usage: loot find <book|key|weapon|misc>";
			}
			return best != 0 ? std::format("found={:08X}", best) : "found=none";
		}
	}

	std::string Command(std::string_view a_args)
	{
		std::lock_guard guard{ stateLock };
		const auto      words = DevLine::Words(a_args);
		if (words.empty()) {
			std::uint64_t dropped = 0;
			{
				std::lock_guard queueGuard{ queueLock };

				dropped = queueDropped;
			}
			std::string kept;
			for (std::size_t i = 1; i < LootRules::SCOPE_COUNT; ++i) {
				if (counts.kept[i] != 0) {
					kept += std::format("{}{}:{}", kept.empty() ? "" : ",", LootRules::ScopeName(static_cast<LootRules::Scope>(i)), Counted(counts.kept[i]));
				}
			}
			const auto mark = ledger.Saved();
			return std::format("installed={} log={:08X} next={} asking={} out={} waiting={} again={} events={} sent={} resent={} emptiedSent={} heard={} made={} far={} "
							   "takes={} puts={} emptied={} removed={} short={} oldLife={} own={} undone={} takenBack={} markersLeft={} had={} held={} voided={} waited={} skipped={} asks={} caughtUp={} "
							   "busy={} full={} refused={} closed={} stray={} replaced={} lost={} openHeld={} menu={:08X} dropped={} expired={} eventsDropped={} kept={} offmain={} readAtSave={} spawnBooks={} placedAgain={} bookFull={} stolenSaid={} stolenPuts={} othersId={} bodies={} bodiesGiven={} bodyThingsLost={} ownBack={} ownBackFailed={} markedSaid={} markedMade={}",
				installed ? 1 : 0, static_cast<std::uint32_t>(mark.logId), mark.next, ledger.Asking() ? 1 : 0, ledger.Out(), waiting.Size(), ledger.Unsent(),
				Counted(counts.events), Counted(counts.sent), Counted(counts.again), Counted(counts.emptiedSent), Counted(counts.heard), Counted(counts.made), waiting.FarCount(),
				Counted(counts.takes), Counted(counts.puts), Counted(counts.emptied), Counted(counts.removed), Counted(counts.shortTakes), Counted(counts.oldLife), Counted(counts.own),
				Counted(counts.undone), Counted(counts.takenBack), Counted(counts.markersLeft),
				Counted(counts.had), Counted(counts.held), Counted(counts.voided), Counted(counts.waited), Counted(counts.skipped), Counted(counts.asks),
				Counted(counts.caughtUp), Counted(counts.busy), Counted(counts.full), Counted(counts.refused), Counted(counts.closed), Counted(counts.stray), Counted(counts.replaced),
				Counted(ledger.Lost()), Counted(counts.openHeld), menuHolder.load(), Counted(waiting.Dropped()), Counted(waiting.Expired()), Counted(dropped),
				kept.empty() ? "-" : kept, Counted(MainThread::OffThread()), Counted(counts.readAtSave), spawnBook.Size(), Counted(spawnBook.placedAgain), Counted(spawnBook.overflow),
				Counted(counts.stolenSaid), Counted(counts.stolenPuts), Counted(waiting.OthersId()),
				spawnBook.Bodies(), Counted(spawnBook.bodiesGiven), Counted(counts.bodyThingsLost), Counted(counts.backInBag), Counted(counts.backFailed),
				Counted(counts.markedSaid), Counted(counts.markedMade));
		}
		if (words[0] == "near") {
			return Near(words);
		}
		if (words[0] == "inv") {
			return Inventory(words);
		}
		if (words[0] == "marks") {
			return Marks(words);
		}
		if (words[0] == "take" || words[0] == "put") {
			return Move(words);
		}
		if (words[0] == "find") {
			return FindKind(words);
		}
		return "error: usage: loot [near [radius] | inv <hex> | marks <hex> <item> | take <holder> <item> <n>|1 marked | put <holder> <item> <n>|1 marked | find <book|key|weapon|misc>]";
	}
}
