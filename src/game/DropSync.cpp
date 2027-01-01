#include "game/DropSync.h"

#include "ActionLog.h"
#include "MainThread.h"

#include "DevLine.h"
#include "FormIds.h"
#include "MadeWords.h"
#include "Numbers.h"
#include "game/DropRules.h"
#include "game/SaveWatch.h"
#include "game/CellLists.h"
#include "game/Downed.h"
#include "game/EngineDelete.h"
#include "game/GameThread.h"
#include "game/LocalPlayer.h"
#include "game/MadeThings.h"
#include "game/QuestFlags.h"
#include "game/RemotePlayers.h"
#include "game/Retire.h"
#include "game/SaveCall.h"
#include "game/WorldObjects.h"
#include "net/FormsCommand.h"
#include "Text.h"

#include <array>
#include <atomic>
#include <iterator>
#include <map>
#include <set>
#include <unordered_map>

// Windows.h (through the library) renames every GetObject to GetObjectA; InventoryEntryData::GetObject is meant here.
#undef GetObject

namespace DropSync
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		using DroppedItem = Protocol::DroppedItem;

		constexpr RE::FormID PLAYER_REF = 0x14;

		// An item our player dropped, as the container event named it, read on the next frame. One the event names
		// none for (ref 0) is found by our player's drop call or a search near our player (DropRules::Naming).
		struct DropEvent
		{
			RE::FormID          ref = 0;
			bool                late = false;  // ... and no reference had that ID yet as the event came
			RE::FormID          base = 0;
			std::uint32_t       count = 0;
			bool                byPlayer = false;  // a drop menu was open (the inventory, the console), or the dev channel dropped it
			std::uint32_t       lent = 0;          // of count, those lent our player for a friend's use (dropped by hand: none stays)
		};

		// A reference our player's drop call made (the hooks on the player's RemoveItem and DropObject, below).
		struct DropCall
		{
			RE::FormID        ref = 0;
			RE::FormID        base = 0;
			std::uint32_t     count = 0;
			Clock::time_point at{};
		};

		// What the sinks and the drop hooks queue (under queueLock, never stateLock): our player's drops, the references
		// its drop calls made, and the references it activated.
		std::mutex              queueLock;
		std::vector<DropEvent>  dropQueue;
		std::vector<DropCall>   callQueue;
		std::vector<RE::FormID> activateQueue;
		constexpr std::size_t   MAX_QUEUED = 256;
		std::uint64_t           queueDropped = 0;

		// The dev channel's drop (`drops drop`, a script's DropObject as a weapon rack's is): the event it makes is our
		// player's own, by this flag when the engine sends it from inside the call, by the reference the call returned
		// when it sends it later. Every other drop with no drop menu open is a script's (DropRules::Givable::kScripted).
		std::atomic<bool>     devDropping{ false };
		std::set<RE::FormID>  devDrops;  // under stateLock
		constexpr std::size_t MAX_DEV_DROPS = 32;

		// Whether a menu our player drops items from is open: the inventory (Drop), or the console (player.drop).
		bool DropMenuOpen()
		{
			const auto ui = RE::UI::GetSingleton();
			return ui && (ui->IsMenuOpen(RE::InventoryMenu::MENU_NAME) || ui->IsMenuOpen(RE::Console::MENU_NAME));
		}

		// Everything below, between the tick and SKSE's callbacks on the main thread. Never held while sending.
		std::mutex stateLock;

		// Our drop, coming to rest before it is reported.
		struct Pending
		{
			RE::FormID        ref = 0;
			RE::FormID        base = 0;
			Clock::time_point dropped{};
			Clock::time_point moved{};
			RE::NiPoint3      last{};
			bool              linkLost = false;  // of a lost connection (DropRules::JudgeRest)
			std::uint32_t     receiver = 0;      // given by hand to that friend (Hand)
		};
		constexpr std::size_t MAX_PENDING = 256;  // as many as one player may have lying

		// A take the server granted us, being finished.
		struct Grant
		{
			RE::FormID                       copy = 0;
			RE::FormID                       base = 0;
			std::uint32_t                    count = 0;
			std::int64_t                     before = 0;
			std::uint32_t                    tries = 1;
			Clock::time_point                lastTry{};
			std::optional<Clock::time_point> gone;
			DroppedItem                      item;  // as it lay there
			std::vector<DroppedItem>         ended;  // our loans it ended, being the item back: lent again if it can't be finished
		};

		// A reference on its way out: disabled first, deleted later (Retire.h).
		struct Retiring
		{
			RE::FormID                       id = 0;
			RE::FormID                       base = 0;
			std::optional<Clock::time_point> disabledAt;
			std::uint64_t                    disabledTick = 0;
			CellRules::Steady                steady;   // its cell, since when it is as it is
			CellRules::Refusal               refusal;  // the cells do not list it right: it is not given to the collector
		};

		// One of our items going back to our world after a session (its copy, when one lies here), and the session the
		// record says it left our world in: unmade there once it is back (the record is bound to no session by then).
		struct Return
		{
			DroppedItem   item;
			RE::FormID    copy = 0;
			std::uint64_t session = 0;
			int           tries = 0;  // it failed this often already
			bool          bare = false;  // its player's own enchantment is lost (DropRules::LostMade): said once it is back
			RE::FormID    copyBase = 0;  // what that copy was placed with (a brew's own form)
		};

		bool          installed = false;
		std::uint32_t ourId = 0;
		std::uint64_t book = 0;  // the server's book of drops (kDropBook); 0: not named yet
		bool          linkLost = false;  // out of a session we may come back to by ourselves: our drops wait for it
		Clock::time_point nextLost{};
		bool          recordDue = false;
		bool          savedDue = false;  // our takes that a save holds are to be said (kDropsSaved)
		// The number of this world: our loads and new games so far, from 1. Our claims carry it, and a grant counts only when
		// it echoes it (DropRules::AnswersClaim).
		std::uint32_t worldNonce = 1;
		std::uint64_t staleGrants = 0;  // grants to us that answered no claim of this world: not picked up

		std::vector<Pending>                   pending;
		DropRules::Naming                      naming;  // which reference each of our drops became
		DropRules::Reports                     reported;
		DropRules::Unconfirmed                 unconfirmed;
		DropRules::Lying                       lying;
		DropRules::Pledges                     lent;  // ours that friends took and no save of theirs holds
		DropRules::Claims                      claims;
		DropRules::Gifts                       gifts;  // those given to our player by hand
		DropRules::Record                      record;
		SaveWatch<DropRules::Record::Takes>    saves;  // written, and not seen on the disk yet: the takes each holds
		DropRules::Originals                   originals;  // what a plugin placed, put away while its item lies in the session
		Clock::time_point                      nextSaves{};
		std::map<std::uint32_t, RE::FormID>    copies;  // drop ID -> our copy
		std::map<std::uint32_t, Grant>         grants;
		// The base of each copy placed: one whose cell unloaded is no form any more, and can't be asked.
		std::unordered_map<RE::FormID, RE::FormID> copyBases;
		std::vector<Retiring>                  graveyard;
		// Copies the game took away with their cell when it unloaded (+2DC620: every reference made at run time that is not persistent):
		// it keeps each with the cell's changes and makes it again, id and all, when the cell loads next. Sent out when they are back,
		// and named in every co-save until then: the save has them.
		Retire::Lost                           away{ 1024 };
		Clock::time_point                      nextAway{};
		std::vector<Return>                    returns;
		std::vector<std::vector<std::uint8_t>> outbox;  // from the session's handlers, sent by the next Frame
		Clock::time_point                      nextCopies{};
		constexpr auto                         COPIES_EVERY = std::chrono::milliseconds(250);
		std::mt19937_64                        nonces{ std::random_device{}() };

		// Read from the co-save at a load, taken by AfterLoad.
		std::optional<std::vector<std::uint8_t>>     loadedRecord;
		std::vector<std::pair<RE::FormID, RE::FormID>> loadedOut;  // copies the save was written without (id, base)
		std::vector<DroppedItem> owed;        // our items the save being written keeps whole: no place for them in its world
		std::vector<std::optional<DroppedItem>> loadedOwed;   // ... those the save being loaded kept, in its order (none: can't be read)
		std::vector<DropRules::Kept>            loadedNames;  // ... and the names of their forms, in the same order
		bool                                    loadedNamesShort = false;  // ... which were there, and could not all be read
		// Our items that could not come back as they were (a mod of theirs is gone, or the pack did not take them): in no world, and
		// whole in every save of this one until a load can bring them back.
		std::vector<DropRules::Kept> waiting;
		bool                     refuseSpots = false;  // a lane's: every place counts as unusable (drops refuse)
		std::vector<std::pair<RE::FormID, RE::FormID>> savedOut;   // ... the ones the next save is written without
		// Our items lying in the session, in the world for the save being written alone (AfterSave takes them out again).
		std::vector<std::pair<RE::FormID, RE::FormID>> forSave;
		std::chrono::microseconds                      placedIn{};  // the time placing them took

		struct Counts
		{
			std::uint64_t events = 0;      // our drops the sink queued
			std::uint64_t reports = 0;     // reported
			std::uint64_t pickedUp = 0;    // picked up again before they came to rest
			std::uint64_t refused = 0;     // offers refused by the server (ours still)
			std::uint64_t swapped = 0;     // our items taken out of our world for the session's copy
			std::uint64_t kept = 0;        // offers our player had picked up again first
			std::uint64_t forgotten = 0;   // reports never answered
			std::uint64_t heard = 0;       // drops heard lying there
			std::uint64_t gone = 0;        // drops heard gone
			std::uint64_t placed = 0;      // copies placed
			std::uint64_t removed = 0;     // copies removed
			std::uint64_t lost = 0;        // copies that left the world on their own (a cell unloaded)
			std::uint64_t cameBack = 0;    // ... that came back with it, and were taken out
			std::uint64_t unplaceable = 0; // drops this game lacks a form of
			std::uint64_t claimsSent = 0;
			std::uint64_t granted = 0;
			std::uint64_t took = 0;
			std::uint64_t unsure = 0;      // taken, the count not seen to rise
			std::uint64_t gaveBack = 0;
			std::uint64_t packed = 0;  // ours whose place could not be used, given to our pack
			std::uint64_t returned = 0;    // our items given back to our world after a session
			std::uint64_t swept = 0;       // copies a load brought back, removed
			std::uint64_t inSaves = 0;     // our items lying in the session that were written into a save
			std::uint64_t keptAtLoad = 0;  // ... and that a load gave back to our world
			std::uint64_t namingFull = 0;  // events past DropRules::Naming::MAX_EVENTS (ordinary items)
			std::array<std::uint64_t, DropRules::GIVABLE_COUNT> judged{};
			std::array<std::uint64_t, DropRules::NAMED_BY_COUNT> namedBy{};  // which way each drop's reference was found
		};
		Counts counts;

		std::uint32_t Counted(std::uint64_t a_n)
		{
			return static_cast<std::uint32_t>((std::min<std::uint64_t>)(a_n, 0xFFFFFFFF));
		}

		RE::PlayerCharacter* Player()
		{
			return RE::PlayerCharacter::GetSingleton();
		}

		// What is said or counted once the thing itself is done: whatever it throws changes nothing of that.
		template <class Do>
		void Quietly(Do&& a_do) noexcept
		{
			try {
				a_do();
			} catch (...) {
			}
		}

		// An item our player dropped stays theirs alone: said with its name. a_line: DropRules::StaysLine.
		void SayStays(std::string_view a_line, const DroppedItem& a_item, const RE::TESForm* a_base)
		{
			if (!a_line.empty()) {
				const auto text = Text::Format(a_line, { { "item", a_item.name.empty() && a_base ? a_base->GetName() : a_item.name.c_str() } });
				RE::SendHUDMessage::ShowHUDMessage(text.c_str());
			}
		}

		// The base being given to our pack on this thread, and whether the game has said meanwhile that our player gained it.
		thread_local RE::FormID giving = 0;
		thread_local bool       givingTold = false;

		void NoteThread(std::string_view a_what)
		{
			MainThread::Assert(std::format("Drops: {}", a_what));
		}

		// A reference of ours by its ID, while it is the same thing (a runtime ID is used again once its form is gone).
		RE::TESObjectREFR* Ref(RE::FormID a_id, RE::FormID a_base)
		{
			if (a_id == 0) {
				return nullptr;
			}
			const auto ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_id);
			if (!ref || ref->IsDeleted() || ref->IsMarkedForDeletion()) {
				return nullptr;
			}
			const auto base = ref->GetBaseObject();
			return base && base->GetFormID() == a_base ? ref : nullptr;
		}

		// The thing a dropped item is in this game: its base, or its brew (MadeThings::Brew, a_count of it counted for what is placed).
		// Null: this game lacks it.
		RE::TESBoundObject* ThingOf(const DroppedItem& a_item, std::uint32_t a_count)
		{
			const auto base = a_item.base != 0 ? RE::TESForm::LookupByID<RE::TESBoundObject>(a_item.base) : nullptr;
			if (!base || !MadeThings::IsBrew(a_item)) {
				return base;
			}
			return MadeThings::Can(a_item) ? MadeThings::Brew(base->As<RE::AlchemyItem>(), a_item.made, a_count) : nullptr;
		}

		// A reference of ours that is a_item: a brew has the form this game made, not the one it is told of by.
		RE::TESObjectREFR* Ref(RE::FormID a_id, const DroppedItem& a_item)
		{
			if (!MadeThings::IsBrew(a_item)) {
				return Ref(a_id, a_item.base);
			}
			const auto known = a_id ? RE::TESForm::LookupByID<RE::TESObjectREFR>(a_id) : nullptr;
			const auto object = known ? known->GetBaseObject() : nullptr;
			const auto brew = object ? object->As<RE::AlchemyItem>() : nullptr;
			const auto base = RE::TESForm::LookupByID<RE::AlchemyItem>(a_item.base);
			return brew && base && MadeThings::IsBrew(brew) && brew->IsPoison() == base->IsPoison() && MadeThings::PartsOf(brew) == a_item.made ? Ref(a_id, brew->GetFormID()) : nullptr;
		}

		// The base a copy of a_drop was placed with.
		RE::FormID CopyBase(RE::FormID a_copy, const DroppedItem& a_drop)
		{
			const auto known = copyBases.find(a_copy);
			return known != copyBases.end() ? known->second : a_drop.base;
		}

		// In the world: enabled and in a cell.
		bool InWorld(RE::TESObjectREFR* a_ref)
		{
			return a_ref && !a_ref->IsDisabled() && a_ref->GetParentCell();
		}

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

		// Where a reference is: its interior cell, or its worldspace.
		void PlaceOf(RE::TESObjectREFR* a_ref, std::uint32_t& a_cell, std::uint32_t& a_world)
		{
			a_cell = 0;
			a_world = 0;
			const auto cell = a_ref ? a_ref->GetParentCell() : nullptr;
			if (!cell) {
				return;
			}
			if (cell->IsInteriorCell()) {
				a_cell = cell->GetFormID();
			} else if (const auto world = a_ref->GetWorldspace()) {
				a_world = world->GetFormID();
			} else {
				a_cell = cell->GetFormID();
			}
		}

		std::int64_t CountOf(RE::TESBoundObject* a_base)
		{
			const auto player = Player();
			if (!player || !a_base) {
				return 0;
			}
			const auto held = player->GetInventoryCounts([&](RE::TESBoundObject& a_object) { return &a_object == a_base; });
			const auto it = held.find(a_base);
			return it != held.end() ? it->second : 0;
		}

		// The item a dropped reference is, as the wire carries it (our own IDs; FormTranslate maps them), and the facts it
		// is judged by.
		DroppedItem DescribeStack(RE::TESBoundObject* base, std::uint32_t a_count, RE::ExtraDataList& extra, DropRules::ItemFacts& a_facts)
		{
			DroppedItem item;
			item.base = base ? base->GetFormID() : 0;
			item.count = a_count;
			if (const auto health = extra.GetByType<RE::ExtraHealth>(); health && health->health > 1.0f) {
				item.health = health->health;
			}
			if (const auto ench = extra.GetByType<RE::ExtraEnchantment>(); ench && ench->enchantment) {
				item.enchantment = ench->enchantment->GetFormID();
				item.enchantmentMax = ench->charge;
				a_facts.runtimeEnchantment = FormIds::IsRuntime(item.enchantment);
			}
			if (const auto charge = extra.GetByType<RE::ExtraCharge>(); charge && item.enchantment != 0) {
				item.charge = charge->charge;
			}
			if (const auto poison = extra.GetByType<RE::ExtraPoison>(); poison && poison->poison && poison->count > 0) {
				item.poison = poison->poison->GetFormID();
				item.poisonCount = (std::min<std::uint32_t>)(poison->count, 65535);
				a_facts.runtimePoison = FormIds::IsRuntime(item.poison);
				a_facts.poisoned = true;
			}
			const auto us = Player() ? Player()->GetActorBase() : nullptr;
			if (const auto owner = extra.GetOwner(); owner && owner != us) {
				a_facts.stolen = true;
				a_facts.ownerUntold = FormIds::IsRuntime(owner->GetFormID()) || !owner->Is(RE::FormType::NPC, RE::FormType::Faction);  // OwnerForm places no other
				if (!a_facts.poisoned) {
					item.poison = owner->GetFormID();  // Protocol::StolenFrom
				}
			}
			if (const auto soul = static_cast<std::int32_t>(extra.GetSoulLevel()); soul > 0 && soul <= Protocol::MAX_SOUL) {
				item.soul = static_cast<std::uint8_t>(soul);
			}
			if (const auto text = extra.GetExtraTextDisplayData(); text && text->IsPlayerSet() && !text->displayName.empty()) {
				std::string_view name{ text->displayName.c_str() };
				if (text->customNameLength > 0 && text->customNameLength < name.size()) {
					name = name.substr(0, text->customNameLength);  // without the temper's word
				}
				item.name = std::string{ name.substr(0, Protocol::MAX_ITEM_NAME_LENGTH) };
			}
			a_facts.kind = KindOf(base);
			a_facts.count = item.count;
			a_facts.runtimeBase = FormIds::IsRuntime(item.base);
			a_facts.quest = extra.HasQuestObjectAlias();
			// One our player made goes by what it does: its ID means nothing in another game.
			if (a_facts.runtimeEnchantment) {
				item.made = MadeThings::PartsOf(RE::TESForm::LookupByID<RE::EnchantmentItem>(item.enchantment));
				const bool armor = base && base->Is(RE::FormType::Armor);
				a_facts.made = DropRules::JudgeMade(item.made, armor || (base && base->Is(RE::FormType::Weapon)), item.charge,
					[&](std::uint32_t a_effect) { return MadeThings::Known(a_effect, armor); });
				if (a_facts.made == DropRules::Made::kTold) {
					item.enchantment = 0;
				} else {
					item.made.clear();
				}
			}
			// So does a potion or poison they brewed, in the place of its own base the one every game starts a brew from.
			if (const auto brew = a_facts.runtimeBase && MadeThings::IsBrew(base) ? base->As<RE::AlchemyItem>() : nullptr) {
				const auto start = MadeThings::BrewBase(brew->IsPoison());
				auto       parts = MadeThings::PartsOf(brew);
				a_facts.brew = DropRules::JudgeMade(parts, start != nullptr, -1.0f, MadeThings::KnownInBrews);
				if (a_facts.brew == DropRules::Made::kTold) {
					item.base = start->GetFormID();
					item.made = std::move(parts);
				}
			}
			return item;
		}

		// What is asked of a plugin's own reference alone: whether a quest that runs has it in an alias, marked as a quest's object or
		// not (that quest waits for this very reference), and whether it is switched on and off with others, or they with it. A pick-up
		// and a drop leave that tie on the reference: what they take off or move is other extras (+2F38A0, +15A2F0, +16E960).
		void JudgeOriginal(RE::TESObjectREFR& a_ref, DropRules::ItemFacts& a_facts)
		{
			if (DropRules::MayDelete(a_ref.GetFormID())) {
				return;
			}
			if (const auto held = a_ref.extraList.GetByType<RE::ExtraAliasInstanceArray>()) {
				RE::BSReadLockGuard guard{ held->lock };
				for (const auto* one : held->aliases) {
					a_facts.quest = a_facts.quest || (one && one->quest && QuestFlags::Runs(*one->quest));
				}
			}
			a_facts.switches = a_ref.extraList.HasType<RE::ExtraEnableStateChildren>() || a_ref.extraList.HasType<RE::ExtraEnableStateParent>();
		}

		DroppedItem Describe(RE::TESObjectREFR* a_ref, DropRules::ItemFacts& a_facts)
		{
			const auto count = a_ref->extraList.GetCount();
			auto       item = DescribeStack(a_ref->GetBaseObject(), count > 0 ? static_cast<std::uint32_t>(count) : 1, a_ref->extraList, a_facts);
			JudgeOriginal(*a_ref, a_facts);
			PlaceOf(a_ref, item.cell, item.worldspace);
			const auto at = a_ref->GetPosition();
			item.x = at.x;
			item.y = at.y;
			item.z = at.z;
			item.angle = a_ref->GetAngleZ();
			return item;
		}

		// Puts the item's extras on the list of a reference placed for it, or of a stack for the pack.
		void Dress(RE::ExtraDataList& extra, const DroppedItem& a_item)
		{
			if (a_item.count > 1) {
				extra.SetCount(static_cast<std::uint16_t>((std::min<std::uint32_t>)(a_item.count, Protocol::MAX_DROP_COUNT)));
			}
			if (a_item.health > 1.0f && !extra.HasType<RE::ExtraHealth>()) {
				extra.Add(new RE::ExtraHealth(Numbers::Or(a_item.health, 1.0f, "an item's temper")));
			}
			if (!a_item.made.empty() && !MadeThings::Can(a_item)) {
				throw std::runtime_error("its player's own enchantment can't be made here");  // half an item is none: it is kept whole (PlaceItem, GiveToPack)
			}
			if (a_item.enchantment != 0 || (!a_item.made.empty() && !MadeThings::IsBrew(a_item))) {
				const auto ench = a_item.made.empty() ? RE::TESForm::LookupByID<RE::EnchantmentItem>(a_item.enchantment) :
				                                        MadeThings::Make(RE::TESForm::LookupByID<RE::TESBoundObject>(a_item.base), a_item.made);
				if (!ench && !a_item.made.empty()) {
					throw std::runtime_error("its player's own enchantment could not be made");
				}
				if (ench) {
					extra.SetEnchantment(ench, a_item.enchantmentMax, false);
					if (a_item.charge >= 0.0f && !extra.HasType<RE::ExtraCharge>()) {
						auto charge = new RE::ExtraCharge();
						charge->charge = Numbers::Or(a_item.charge, 0.0f, "an item's charge");
						extra.Add(charge);
					}
				}
			}
			if (a_item.poison != 0 && a_item.poisonCount != 0 && !extra.HasType<RE::ExtraPoison>()) {
				if (const auto poison = RE::TESForm::LookupByID<RE::AlchemyItem>(a_item.poison)) {
					extra.Add(new RE::ExtraPoison(poison, static_cast<std::int32_t>(a_item.poisonCount)));
				}
			}
			if (a_item.soul > 0 && a_item.soul <= Protocol::MAX_SOUL && !extra.HasType<RE::ExtraSoul>()) {
				extra.Add(new RE::ExtraSoul(static_cast<RE::SOUL_LEVEL>(a_item.soul)));
			}
			if (!a_item.name.empty()) {
				extra.SetOverrideName(a_item.name.c_str());
			}
		}

		// The owner a reference of the item gets here. Null: it was stolen from someone this game lacks.
		RE::TESForm* OwnerForm(const DroppedItem& a_item)
		{
			using DropRules::FormIs;
			const auto from = Protocol::StolenFrom(a_item) != 0 ? RE::TESForm::LookupByID(Protocol::StolenFrom(a_item)) : nullptr;
			const auto is = !from                                            ? FormIs::kNone :
			                from->Is(RE::FormType::NPC, RE::FormType::Faction) ? FormIs::kSomeone :
			                from->Is(RE::FormType::AlchemyItem)              ? FormIs::kPotion :
			                                                                   FormIs::kOther;
			switch (DropRules::OwnerOf(a_item, is)) {
			case DropRules::Whose::kTheirs:
				return from;
			case DropRules::Whose::kOurs:
				return Player() ? Player()->GetActorBase() : nullptr;
			case DropRules::Whose::kUnknown:
				break;
			}
			return nullptr;
		}

		// A plugin's own reference, out of the world for the session's copy of it: disabled where it lies, and nothing more.
		void PutAway(RE::TESObjectREFR* a_ref)
		{
			if (a_ref->IsDisabled()) {
				return;
			}
			NoteThread("a plugin's own reference put away for the session's copy");
			ActionLog::Did("disable", a_ref);
			a_ref->Disable();
		}

		// The same by its flag alone, and back: for the save being written, and for the take that follows at once. Its 3D is not asked
		// for, which would come in behind a reference that is out of the world again by then.
		void SetOut(RE::TESObjectREFR* a_ref, bool a_out)
		{
			constexpr auto DISABLED = static_cast<std::uint32_t>(RE::TESObjectREFR::RecordFlags::kInitiallyDisabled);
			// engine-direct: the same write and change as the engine's own setter of this flag, +1E6480, which has no name here
			a_ref->formFlags = a_out ? a_ref->formFlags | DISABLED : a_ref->formFlags & ~DISABLED;
			a_ref->AddChange(static_cast<std::uint32_t>(RE::TESForm::ChangeFlags::kFlags));
		}

		void HoldOriginal(std::uint64_t a_nonce, const RE::TESObjectREFR& a_ref, RE::FormID a_base)
		{
			const auto at = a_ref.GetPosition();
			originals.Hold(a_nonce, { .ref = a_ref.GetFormID(), .base = a_base, .x = at.x, .y = at.y, .z = at.z, .byUs = !a_ref.IsDisabled() });
		}

		// The plugin's own reference a drop of ours was, where it lay; null: it was none, or that one is gone or elsewhere by now.
		RE::TESObjectREFR* OriginalOf(std::uint64_t a_nonce)
		{
			const auto known = originals.Find(a_nonce);
			const auto ref = known ? Ref(known->ref, known->base) : nullptr;
			if (!ref) {
				return nullptr;
			}
			const auto at = ref->GetPosition();
			return DropRules::Originals::Still(*known, at.x, at.y, at.z) ? ref : nullptr;
		}

		// The item of that drop is back with our player: its original stands for nothing any more.
		void LetGoOfOriginal(std::uint64_t a_nonce)
		{
			const auto known = originals.Find(a_nonce);
			const auto ref = known ? Ref(known->ref, known->base) : nullptr;
			const auto at = ref ? ref->GetPosition() : RE::NiPoint3{};
			if (ref && DropRules::Originals::LetsGo(*known, ref->IsDisabled(), DropRules::Originals::Still(*known, at.x, at.y, at.z))) {
				NoteThread("a plugin's own reference, moved meanwhile, switched on again");
				logs::info("Drops: the plugin's own {:08X}, put away for the session, was moved meanwhile: switched on where it is", ref->GetFormID());
				ActionLog::Did("enable", ref);
				ref->Enable(false);
			}
			originals.Forget(a_nonce);
		}

		void Bury(RE::FormID a_id, RE::FormID a_base)
		{
			if (a_id == 0) {
				return;
			}
			if (!DropRules::MayDelete(a_id)) {
				if (const auto ref = Ref(a_id, a_base)) {
					PutAway(ref);
				}
				return;
			}
			if (std::ranges::find(graveyard, a_id, &Retiring::id) == graveyard.end()) {
				graveyard.push_back({ .id = a_id, .base = a_base });
			}
		}

		// Buried with its first step taken now (disabled: out of the world and out of our player's reach this frame), the
		// delete still a second and some ticks later (Retire.h). For our own item the session's copy replaces: a Take on it
		// in between would give our player an item that also lies in the session.
		void BuryNow(RE::TESObjectREFR* a_ref, RE::FormID a_base, Clock::time_point a_now)
		{
			if (!a_ref) {
				return;
			}
			const auto id = a_ref->GetFormID();
			if (!DropRules::MayDelete(id)) {
				PutAway(a_ref);
				return;
			}
			auto it = std::ranges::find(graveyard, id, &Retiring::id);
			if (it == graveyard.end()) {
				graveyard.push_back({ .id = id, .base = a_base });
				it = std::prev(graveyard.end());
			}
			if (!it->disabledAt) {
				NoteThread("our dropped item disabled for the session's copy");
				ActionLog::Did("disable", a_ref);
				a_ref->Disable();
				it->disabledAt = a_now;
				it->disabledTick = GameThread::Ticks();
			}
		}

		// As the engine's own drop does (+230E10): without the first flag a save keeps none of what Dress put on, not even the count
		// (+2E0B10 writes the extras only for one of the flags in its mask, this one among them). The owner as the engine's own setter
		// does (+300740: the extra, then the change flag, without which a save forgets it).
		void Own(RE::TESObjectREFR* a_ref, RE::TESForm* a_owner)
		{
			a_ref->AddChange(RE::TESObjectREFR::ChangeFlags::kItemExtraData);
			a_ref->extraList.SetOwner(a_owner);
			a_ref->AddChange(RE::TESObjectREFR::ChangeFlags::kOwnershipExtra);
		}

		// Places a reference of the item where it lies: in its own cell or world, never by our player (their own place is inside
		// their body, and what is put there is thrown, once 2,278 units off). The engine's own maker of references does it, +1BC1C0
		// (SE +16C210), as it does for every created reference a save holds (+6210B0, case 5). Outside it finds the cell from the
		// place (+1B4B50; SE +165770); one that is not in memory: the reference is made persistent and kept with the world (+3106F0) until our
		// player comes there (+2CDB80). Inside it joins the cell named, loaded or not (+2D6F80), and the cell's load only adds to what is
		// there (+2C52D0). A cell's reset passes over every reference made in play, by its ID (+2D2CB0, +2F3830; SE +2991B0), but for
		// ashes and the like (extra 0xA0), so ours stays exactly as long as one the game's own drop made. Null when it can't be: nothing of it is left in
		// the world then. a_made: told of the reference as soon as there is one, before anything is put on it.
		RE::TESObjectREFR* PlaceItem(const DroppedItem& a_item, const std::function<void(RE::TESObjectREFR*)>& a_made = {})
		{
			const auto owner = OwnerForm(a_item);
			const auto data = RE::TESDataHandler::GetSingleton();
			if (!Player() || !data || a_item.base == 0 || !owner) {
				return nullptr;
			}
			const auto cell = a_item.cell != 0 ? RE::TESForm::LookupByID<RE::TESObjectCELL>(a_item.cell) : nullptr;
			const auto world = a_item.worldspace != 0 ? RE::TESForm::LookupByID<RE::TESWorldSpace>(a_item.worldspace) : nullptr;
			if (refuseSpots || DropRules::HomeOf(a_item, cell && cell->IsInteriorCell(), world != nullptr) != DropRules::Home::kSpot) {
				return nullptr;
			}
			if (!Numbers::Good("a dropped item's place", a_item.x, a_item.y, a_item.z, a_item.angle)) {
				return nullptr;
			}
			NoteThread("a dropped item's copy placed");
			const auto base = ThingOf(a_item, a_item.count);
			if (!base) {
				return nullptr;
			}
			const RE::NiPoint3 at{ a_item.x, a_item.y, a_item.z };
			const auto         placed = data->CreateReferenceAtLocation(base, at, RE::NiPoint3{ 0.0f, 0.0f, Numbers::Angle(a_item.angle, 0.0f, "a dropped item's heading") }, cell, cell ? nullptr : world, nullptr, nullptr,
						RE::ObjectRefHandle(), false, true)
			                        .get();
			const auto ref = placed.get();
			if (!ref) {
				return nullptr;
			}
			away.Forget(ref->GetFormID());  // an ID freed and given anew: this one is no copy that went
			if (a_made) {
				a_made(ref);
			}
			// Read back by its ID: what the world does not have, or has elsewhere, is no place for it.
			if (Ref(ref->GetFormID(), base->GetFormID()) != ref || ref->IsDeleted() || ref->GetPosition().GetDistance(at) > 1.0f) {
				BuryNow(ref, base->GetFormID(), Clock::now());
				return nullptr;
			}
			try {
				Dress(ref->extraList, a_item);
				Own(ref, owner);
			} catch (const std::exception& e) {
				logs::error("Drops: {:08X} x {}, placed as {:08X}, could not be given what it had: {}", a_item.base, a_item.count, ref->GetFormID(), e.what());
				BuryNow(ref, base->GetFormID(), Clock::now());  // half an item is none: the caller has another way for it
				return nullptr;
			}
			return ref;
		}

		// A stack's extras for the pack, the engine's own way with one that carries something: a list from its heap, as its constructor
		// makes it (+157420, ID 11583; SE ID 11437), given to AddObjectToContainer, which keeps it (+362610, ID 22507: 0x20 bytes, the same
		// two calls). CommonLib's class is smaller than the engine's in a build for more than one runtime, so plain new would give it too
		// little room. Null: no memory.
		RE::ExtraDataList* NewExtras()
		{
			constexpr std::size_t LIST_BYTES = 0x20;  // 0x18 on 1.5.97, which has no vtable there
			static_assert(sizeof(RE::ExtraDataList) <= LIST_BYTES);
			const auto memory = RE::malloc(LIST_BYTES);
			return memory ? std::construct_at(static_cast<RE::ExtraDataList*>(memory)) : nullptr;
		}

		// The last resort (DropRules::Home::kPack): into our player's pack, with all it had, and a line on the screen. Picked up the
		// way the engine does it, so what is on the reference goes along; or added, where a pick-up is no way (DropRules::PackWayOf).
		// False: it is not in the pack, nor anywhere else. This game lacks the item itself or whom it was stolen from, or did not take it.
		bool GiveToPack(const DroppedItem& a_item)
		{
			const auto player = Player();
			const auto owner = OwnerForm(a_item);
			if (!player || a_item.base == 0 || !owner) {
				return false;
			}
			NoteThread("a dropped item given to our player's pack");
			const auto base = ThingOf(a_item, a_item.count);
			if (!base) {
				return false;
			}
			const bool stolen = owner != player->GetActorBase();
			const auto before = CountOf(base);
			RE::NiPointer<RE::TESObjectREFR> placed;
			if (DropRules::PackWayOf(stolen, base->GetPlayable()) == DropRules::PackWay::kAdd) {
				const auto list = NewExtras();
				if (!list) {
					return false;
				}
				Dress(*list, a_item);
				if (stolen) {
					list->SetOwner(owner);  // the pack's own mark of a stolen stack
				}
				giving = base->GetFormID();
				givingTold = false;
				ActionLog::Did("give an item to", player);
				player->AddObjectToContainer(base, list, static_cast<std::int32_t>(a_item.count), nullptr);
				giving = 0;
			} else {
				ActionLog::Did("place a copy of", base);
				placed = player->PlaceObjectAtMe(base, false);
				const auto ref = placed.get();
				if (!ref) {
					return false;
				}
				away.Forget(ref->GetFormID());
				try {
					Dress(ref->extraList, a_item);
					Own(ref, owner);
				} catch (...) {
					BuryNow(ref, base->GetFormID(), Clock::now());  // it is tried again: half an item stays nowhere
					throw;
				}
				giving = base->GetFormID();
				givingTold = false;
				ActionLog::Did("pick up", ref);
				player->PickUpObject(ref, static_cast<std::int32_t>(a_item.count), false, false);
				giving = 0;
			}
			// Handed over. From here on nothing may throw it back to the caller, who would give it again.
			auto now = before + static_cast<std::int64_t>(a_item.count);
			Quietly([&] { now = CountOf(base); });
			if (!DropRules::WasGiven(before, now, placed && (!InWorld(placed.get()) || placed->IsDeleted() || placed->IsMarkedForDeletion()), givingTold)) {
				if (placed) {
					Quietly([&] { BuryNow(placed.get(), base->GetFormID(), Clock::now()); });  // it is kept elsewhere: not lying by us too
				}
				Quietly([&] { logs::warn("Drops: {:08X} x {} was not taken into our pack (we have {})", a_item.base, a_item.count, now); });
				return false;
			}
			try {
				if (now < before + static_cast<std::int64_t>(a_item.count)) {
					logs::warn("Drops: {:08X} x {} for our pack, but we have {} after {}", a_item.base, a_item.count, now, before);
				}
				++counts.packed;
				if (base->GetPlayable()) {  // the game shows no other in the pack: it is where it was before it was dropped
					RE::SendHUDMessage::ShowHUDMessage(Text::Format("drops.pack", { { "item", a_item.name.empty() ? base->GetName() : a_item.name.c_str() } }).c_str());
				}
			} catch (const std::exception& e) {  // it is ours by now: only the telling failed
				Quietly([&] { logs::error("Drops: {:08X} x {} is in our pack, but that could not be said: {}", a_item.base, a_item.count, e.what()); });
			}
			return true;
		}

		// The names of the item's forms in this load order (DropRules::Kept), by their numbers alone: the plugin's place in it, so one
		// whose form is not found has its name too. One that can't be named keeps its number, so nobody takes it for none.
		DropRules::FormName NameOf(RE::FormID a_id)
		{
			const auto data = RE::TESDataHandler::GetSingleton();
			if (a_id == 0 || !data || FormIds::IsRuntime(a_id)) {
				return { {}, a_id };
			}
			const bool light = (a_id >> 24) == 0xFE;
			const auto local = a_id & (light ? 0xFFFu : 0xFFFFFFu);
			const auto file = light ? data->LookupLoadedLightModByIndex(static_cast<std::uint16_t>((a_id >> 12) & 0xFFF)) :
			                          data->LookupLoadedModByIndex(static_cast<std::uint8_t>(a_id >> 24));
			return file ? DropRules::FormName{ std::string{ file->GetFilename() }, local } : DropRules::FormName{ {}, a_id };
		}

		// The item as the co-save keeps it, with those names, and those of what an enchantment its player made does.
		DropRules::Kept KeptOf(const DroppedItem& a_item, bool a_waits)
		{
			DropRules::Kept kept{ .item = a_item, .names = { NameOf(a_item.base), NameOf(a_item.enchantment), NameOf(a_item.poison) }, .waits = a_waits };
			if (!a_item.made.empty()) {
				kept.names[1] = DropRules::MADE_ENCHANTMENT;
				for (const auto& part : a_item.made) {
					kept.madeNames.push_back(NameOf(part.effect));
				}
			}
			return kept;
		}

		// An item of ours that came back in no way: whole into every save of this world, until a load can bring it back. a_item is
		// taken only when it is kept. The caller has made the room in `waiting` (TendReturns).
		enum class Keep : std::uint8_t
		{
			kKept,
			kNothing,  // no item: a save of 0.3.3 whose item's mod is gone says no more than that
			kFailed,   // not now (no memory)
		};
		Keep KeepWhole(DroppedItem& a_item) noexcept
		{
			if (a_item.base == 0) {
				return Keep::kNothing;
			}
			try {
				auto kept = KeptOf(a_item, true);
				waiting.reserve(waiting.size() + 1);
				waiting.push_back(std::move(kept));  // room made: nothing here throws
				a_item = {};
			} catch (...) {
				return Keep::kFailed;
			}
			Quietly([&] {
				const auto& item = waiting.back().item;
				logs::warn("Drops: ours ({:08X} x {}) can't come back now; our saves keep it whole ({} so kept)", item.base, item.count, waiting.size());
			});
			return Keep::kKept;
		}

		// Our copy of a drop goes (the drop with it, or our player walked away).
		void RemoveCopy(std::uint32_t a_dropId)
		{
			const auto it = copies.find(a_dropId);
			if (it == copies.end()) {
				return;
			}
			const auto drop = lying.Find(a_dropId);
			const auto ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(it->second);
			const auto base = drop ? CopyBase(it->second, *drop) : (ref && ref->GetBaseObject() ? ref->GetBaseObject()->GetFormID() : 0);
			if (base != 0) {
				Bury(it->second, base);
				++counts.removed;
			}
			copies.erase(it);
		}

		RE::FormID BaseOf(RE::FormID a_ref)
		{
			const auto ref = a_ref ? RE::TESForm::LookupByID<RE::TESObjectREFR>(a_ref) : nullptr;
			const auto base = ref ? ref->GetBaseObject() : nullptr;
			if (base) {
				return base->GetFormID();
			}
			const auto known = copyBases.find(a_ref);
			return known != copyBases.end() ? known->second : 0;
		}

		// Whether the game keeps the ID for something in its changes: a reference of a cell that is not loaded.
		bool InChanges(RE::FormID a_id)
		{
			const auto changes = RE::BGSSaveLoadGame::GetSingleton();
			return changes && changes->IsFormIDInUse(a_id);  // +618130
		}

		// A copy no longer in our world: looked for from now on, for it comes back when its cell loads. One freed altogether never
		// does, and its ID may be the next one the game gives, to an item of our player's too: never taken for it.
		void WentAway(RE::FormID a_id, RE::FormID a_base)
		{
			if (a_id != 0 && (Ref(a_id, a_base) || (!RE::TESForm::LookupByID(a_id) && InChanges(a_id)))) {
				away.Add(a_id, a_base);
			}
		}

		// What a copy that went with its cell is now.
		Retire::Lost::Look LookAtAway(const Retire::Lost::Body& a_body)
		{
			const auto form = RE::TESForm::LookupByID(a_body.id);
			const auto ref = form ? form->As<RE::TESObjectREFR>() : nullptr;
			const auto base = ref ? ref->GetBaseObject() : nullptr;
			return Retire::Lost::Judge({
				.form = form != nullptr,
				.idInUse = InChanges(a_body.id),
				.ours = base && base->GetFormID() == a_body.base,
				.held = ref && (ref->IsDeleted() || ref->IsMarkedForDeletion() || std::ranges::find(graveyard, a_body.id, &Retiring::id) != graveyard.end() ||
								   std::ranges::any_of(copies, [&](const auto& a_entry) { return a_entry.second == a_body.id; })),
				.here = ref && ref->IsHandleValid() && ref->GetParentCell(),
			});
		}

		// Those that are back with their cell go out of the world: the session's own copies are placed afresh.
		void TendAway()
		{
			if (!LocalPlayer::InWorld()) {
				return;
			}
			for (const auto id : away.Returned(LookAtAway)) {
				const auto base = BaseOf(id);
				const auto ref = Ref(id, base);
				// One disabled before its cell went is no double seen by anybody: the log tells the two apart.
				logs::info("Drops: a copy ({:08X} of {:08X}) came back with its cell, {}: taken out of the world", id, base, ref && !ref->IsDisabled() ? "enabled" : "disabled");
				Bury(id, base);
				++counts.cameBack;
			}
		}

		// The references on their way out: disabled, then deleted (EngineDelete.h) a second and some ticks later.
		// One placed outdoors in a cell not in memory is persistent and kept with the world (PlaceItem). The delete takes no persistent
		// one out of the changes a save holds (+2E3DE0), nor may the collector have it, so each would stay in every later save. The
		// engine's own setter ends that: the flag goes, and the reference leaves the world's cell (+2E4B20, then +310800), as the
		// engine does before it deletes one (+617F50).
		void LetGoOfWorld(RE::TESObjectREFR* a_ref)
		{
			if (!FormIds::IsRuntime(a_ref->GetFormID()) || (a_ref->GetFormFlags() & RE::TESForm::RecordFlags::kPersistent) == 0) {
				return;
			}
			NoteThread("a copy kept with the world let go of");
			using SetPersistentFn = void (*)(RE::TESObjectREFR*, bool);
			static REL::Relocation<SetPersistentFn> setPersistent{ REL::RelocationID(19182, 19597) };  // +2E4B20; SE +28A990
			setPersistent(a_ref, false);
		}

		void TendGraveyard(Clock::time_point a_now, bool a_saving)
		{
			const auto ticks = GameThread::Ticks();
			for (auto it = graveyard.begin(); it != graveyard.end();) {
				const auto ref = Ref(it->id, it->base);
				if (!ref) {
					WentAway(it->id, it->base);  // its cell unloaded first
					it = graveyard.erase(it);
					continue;
				}
				if (!it->disabledAt) {
					NoteThread("a copy disabled");
					ActionLog::Did("disable", ref);
					ref->Disable();
					it->disabledAt = a_now;
					it->disabledTick = ticks;
					++it;
					continue;
				}
				// Disabled at once, wherever it is (a save must hold it so, and nobody may take it meanwhile), but deleted only
				// when nothing has been done to its cell for some ticks, and the cells list it as they should (CellRules.h).
				// Until then it stays here, disabled, and each save names it. Looked at from its disable on, so where nothing
				// happens to its cell it goes as soon as before.
				const auto cell = ref->GetParentCell();
				CellLists::Note(ref, cell);
				const auto still = it->steady.Look(cell ? cell->GetFormID() : 0, cell ? static_cast<std::uint8_t>(cell->cellState.underlying()) : std::uint8_t{ 0 }, ticks);
				const Retire::Facts facts{
					.has3D = ref->Is3DLoaded(),
					.sincePlaced = Retire::LOAD_WAIT,
					.sinceDisabled = a_now - *it->disabledAt,
					.ticksSinceDisabled = ticks - it->disabledTick,
				};
				if (Retire::Next(facts) == Retire::Step::kDelete) {
					NoteThread("a copy deleted");
					const RE::NiPointer<RE::TESObjectREFR> held{ ref };
					if (a_saving || !LocalPlayer::InWorld()) {
						++it;  // not now; disabled and named by the save as it is
						continue;
					}
					if (still < CellRules::SETTLE_TICKS || !it->refusal.Due(a_now)) {
						++it;
						continue;
					}
					LetGoOfWorld(ref);
					if (const auto listing = EngineDelete::ListingOf(ref); !CellRules::MayCollect(listing, false)) {
						const auto say = it->refusal.Refused(a_now);
						if (say == CellRules::Refusal::Say::kFirst) {
							logs::warn("Drops: the copy {:08X} is not given to the game to free yet: {} (its cell: {:08X}); looked at again", it->id, CellRules::Name(listing),
								cell ? cell->GetFormID() : 0);
						} else if (say == CellRules::Refusal::Say::kGaveUp) {
							logs::error("Drops: the copy {:08X} is left disabled and not deleted: {} (its cell: {:08X})", it->id, CellRules::Name(listing), cell ? cell->GetFormID() : 0);
						}
						++it;
						continue;
					}
					if (EngineDelete::Delete(ref, EngineDelete::Kind::kItem, a_saving) == EngineDelete::Done::kWait) {
						++it;  // a save being written, or a load: asked again at a later tick
						continue;
					}
					it = graveyard.erase(it);
					continue;
				}
				++it;
			}
		}

		// Whether our player is where the item lies, and how far from it.
		bool SameSpace(const DroppedItem& a_item, float& a_distance)
		{
			const auto player = Player();
			std::uint32_t cell = 0;
			std::uint32_t world = 0;
			PlaceOf(player, cell, world);
			if ((cell == 0 && world == 0) || cell != a_item.cell || world != a_item.worldspace) {
				a_distance = -1.0f;
				return false;
			}
			a_distance = player->GetPosition().GetDistance(RE::NiPoint3{ a_item.x, a_item.y, a_item.z });
			return true;
		}

		// Where a reference is, for the log: its place, whether its cell is in memory, and how far our player is.
		std::string SpotText(const RE::TESObjectREFR* a_ref)
		{
			const auto at = a_ref->GetPosition();
			const auto cell = a_ref->GetParentCell();
			const auto player = Player();
			return std::format("at ({:.1f}, {:.1f}, {:.1f}), cell {:08X} attached={}, {:.0f} from our player", at.x, at.y, at.z, cell ? cell->GetFormID() : 0,
				cell && cell->IsAttached() ? 1 : 0, player ? player->GetPosition().GetDistance(at) : -1.0f);
		}

		// Our items going back to our world after a session: where they lay (our copy left there, unblocked, or placed
		// again there, however far our player is), else in our player's pack.
		void TendReturns()
		{
			if (returns.empty() || !LocalPlayer::InWorld()) {
				return;
			}
			// Room for all of them first, in what is tried again and in what waits: no failure below can cost one its place.
			std::vector<Return> again;
			again.reserve(returns.size());
			waiting.reserve(waiting.size() + returns.size());
			auto backs = std::exchange(returns, std::move(again));
			// Those gone with their cell, not to stand beside ours when that loads: all of them before the first is placed, as a
			// placed one may get an ID a later one had.
			for (const auto& back : backs) {
				if (const auto copy = Ref(back.copy, back.item); !copy || !InWorld(copy)) {
					WentAway(back.copy, back.copyBase != 0 ? back.copyBase : back.item.base);
				}
			}
			std::vector<RE::FormID> given;  // the IDs of those placed here: no later one's copy
			for (auto& back : backs) {
				bool isBack = false;  // it is in our world or our pack: whatever fails after that, it never goes back a second time
				try {
					const auto copy = std::ranges::find(given, back.copy) == given.end() ? Ref(back.copy, back.item) : nullptr;
					const auto own = OriginalOf(back.item.nonce);
					if (own && own->IsDisabled()) {
						NoteThread("a plugin's own reference back in the world");
						ActionLog::Did("enable", own);
						own->Enable(false);
					}
					if (own && !own->IsDisabled()) {  // what the plugin placed comes back itself: scripts and mods may point to it
						isBack = true;
						logs::info("Drops: ours ({:08X} x {}) is back as {:08X}, the plugin's own: {}", back.item.base, back.item.count, own->GetFormID(), SpotText(own));
						if (copy) {
							BuryNow(copy, copy->GetBaseObject()->GetFormID(), Clock::now());
						}
					} else if (copy && InWorld(copy)) {
						NoteThread("a copy made our own again");
						copy->SetActivationBlocked(false);
						isBack = true;
						logs::info("Drops: ours ({:08X} x {}) is back as {:08X}, by its copy here: {}", back.item.base, back.item.count, back.copy, SpotText(copy));
					} else {
						if (const auto ref = PlaceItem(back.item); ref) {
							isBack = true;
							given.push_back(ref->GetFormID());
							logs::info("Drops: ours ({:08X} x {}) is back as {:08X}, placed where it lay: {}", back.item.base, back.item.count, ref->GetFormID(), SpotText(ref));
						} else if (GiveToPack(back.item)) {
							isBack = true;
							logs::info("Drops: ours ({:08X} x {}) went to our pack: its place (cell {:08X}, world {:08X}) can't be used", back.item.base, back.item.count,
								back.item.cell, back.item.worldspace);
						} else if (const auto nonce = back.item.nonce; back.item.base != 0) {
							if (KeepWhole(back.item) == Keep::kKept) {
								record.Unmade(back.session, nonce);  // our saves have it: a rejoin must not lay it down too
								LetGoOfOriginal(nonce);
							} else {
								returns.push_back(std::move(back));
							}
							continue;
						} else {
							logs::warn("Drops: an item of ours ({:08X} x {}) could not be given back to our world after the session (this game lacks it)", back.item.base,
								back.item.count);
							continue;
						}
					}
					// Back in our world: the session it left our world in no longer has it out (a rejoin, or a save made now
					// and loaded later in that session, sends this entry). One that could not be given back stays out.
					record.Unmade(back.session, back.item.nonce);
					LetGoOfOriginal(back.item.nonce);
					++counts.returned;
					if (back.bare) {
						const auto base = RE::TESForm::LookupByID<RE::TESBoundObject>(back.item.base);
						RE::SendHUDMessage::ShowHUDMessage(Text::Format("drops.bare", { { "item", back.item.name.empty() && base ? base->GetName() : back.item.name.c_str() } }).c_str());
					}
				} catch (const std::exception& e) {  // the others still go back; this one is tried again at the next tick, if it is not back
					const auto nonce = back.item.nonce;
					Quietly([&] { logs::error("Drops: ours ({:08X} x {}) failed as it went back (back={}, {} of 3): {}", back.item.base, back.item.count, isBack ? 1 : 0,
						back.tries + 1, e.what()); });
					const auto kept = isBack || back.tries < 2 ? Keep::kFailed : KeepWhole(back.item);
					if (isBack || kept == Keep::kKept) {
						record.Unmade(back.session, nonce);
						Quietly([&] { LetGoOfOriginal(nonce); });
					} else if (kept == Keep::kFailed) {
						back.copy = 0;
						++back.tries;
						returns.push_back(std::move(back));
					}
				}
			}
		}

		// One that was in our world for a save alone.
		void OutAgain(RE::FormID a_id, RE::FormID a_base)
		{
			const auto ref = Ref(a_id, a_base);
			if (ref && !DropRules::MayDelete(a_id)) {
				SetOut(ref, true);
			} else {
				BuryNow(ref, a_base, Clock::now());
			}
		}

		// Our items lying in the session, put into our world for the save being written (DropRules::InSave), named in the
		// co-save with the copies: where they lie, however far our player is. One whose place can't be used goes whole into the
		// co-save instead (owed), and comes back from there at a load (DropRules::OwedAtLoad). From kSaveGame, inside the
		// game's own call that writes the world (SaveCall.h): a reference placed now is in the changes that call goes
		// through (+618260 lists them at its start; +1BC1C0, ID 13723, adds a new one at once), and is written with its place (+620BF0)
		// and, by the flag PlaceItem sets, its extras (+2E0B10). AfterSave disables them as the call returns, so no frame,
		// no physics, nobody's hand and no tick of ours ever finds one.
		void PlaceForSave()
		{
			auto items = DropRules::GatheredOrAgain([] { return DropRules::InSave(SaveCall::Inside(), record, lying, unconfirmed, ourId, lent); });
			if (items.empty()) {
				return;
			}
			DropRules::PlacedOrOwed(std::move(items), owed, [&](const std::vector<DroppedItem>& a_items) {
				const auto  start = Clock::now();
				std::size_t told = 0;
				std::vector<std::uint64_t> held;
				held.reserve(a_items.size());
				forSave.reserve(forSave.size() + a_items.size());
				savedOut.reserve(savedOut.size() + a_items.size() + 1);
				savedOut.push_back(DropRules::OURS_FROM_HERE);
				const auto made = [&](RE::TESObjectREFR* a_ref) {
					const auto base = a_ref->GetBaseObject();
					std::erase_if(savedOut, [&](const auto& a_named) { return a_named.first == a_ref->GetFormID(); });  // an ID freed and given anew is ours now
					forSave.emplace_back(a_ref->GetFormID(), base ? base->GetFormID() : 0);
					savedOut.push_back(forSave.back());
				};
				for (const auto& item : a_items) {
					if (const auto own = OriginalOf(item.nonce)) {  // what a plugin placed is in the save itself, as it lay there
						made(own);
						held.push_back(item.nonce);
						SetOut(own, false);
						if (++told <= 5) {
							logs::info("Save: ours ({:08X} x {}) is in it as {:08X}, the plugin's own: {}", item.base, item.count, own->GetFormID(), SpotText(own));
						}
						continue;
					}
					LetGoOfOriginal(item.nonce);  // one moved meanwhile: the save must not hold it switched off for ever
					try {
						if (const auto ref = PlaceItem(item, [&](RE::TESObjectREFR* a_ref) {
								made(a_ref);
								held.push_back(item.nonce);
							})) {
							if (++told <= 5) {
								logs::info("Save: ours ({:08X} x {}) is in it as {:08X}: {}", item.base, item.count, ref->GetFormID(), SpotText(ref));
							}
							continue;
						}
					} catch (const std::exception& e) {
						logs::error("Save: an item of ours lying in the session ({:08X} x {}) failed: {}", item.base, item.count, e.what());
					}
					// One made and then failed is out of this save's world before the co-save has it: never both.
					if (!held.empty() && held.back() == item.nonce) {
						BuryNow(Ref(forSave.back().first, forSave.back().second), forSave.back().second, Clock::now());
					}
					owed.push_back(item);
				}
				record.HeldBySave(held);  // the order they are named in
				placedIn = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start);
				counts.inSaves += forSave.size();
				if (!owed.empty()) {
					logs::warn("Save: {} of our {} item(s) lying in the session have no place to lie in this save; it keeps them for our pack", owed.size(), a_items.size());
				}
			}, [&] {
				// None of ours is named any more, so a load removes any of these that is still there: each comes back once, for our pack.
				std::erase(savedOut, DropRules::OURS_FROM_HERE);
				std::erase_if(forSave, [&](const auto& a_placed) {
					bool out = false;
					Quietly([&] {
						OutAgain(a_placed.first, a_placed.second);
						out = true;
					});
					return out;  // else AfterSave tries again
				});
			});
		}

		void Send(std::vector<std::uint8_t> a_packet)
		{
			outbox.push_back(std::move(a_packet));
		}

		void Claim(std::uint32_t a_dropId, Protocol::DropClaim a_op)
		{
			Send(Protocol::Encode(Protocol::ClaimDrop{ a_dropId, a_op, a_op == Protocol::DropClaim::kTake ? worldNonce : 0 }));
		}

		// The reference a drop of a_count of a_base became, found near our player (the third way, DropRules::Naming):
		// one this game knows already (our drops pending or reported, the session's copies, those on their way out) is
		// never it.
		std::optional<std::uint32_t> SearchNear(RE::FormID a_base, std::uint32_t a_count)
		{
			const auto player = Player();
			const auto tes = RE::TES::GetSingleton();
			if (!player || !tes) {
				return std::nullopt;
			}
			std::unordered_set<std::uint32_t> known;
			for (const auto& drop : pending) {
				known.insert(drop.ref);
			}
			reported.AddTo(known);
			for (const auto& [id, copy] : copies) {
				known.insert(copy);
			}
			for (const auto& retiring : graveyard) {
				known.insert(retiring.id);
			}
			for (const auto& body : away.All()) {
				known.insert(body.id);
			}
			constexpr std::size_t                  MAX_FOUND = 256;
			std::vector<DropRules::Naming::Found> around;
			const auto                             at = player->GetPosition();
			tes->ForEachReferenceInRange(player, DropRules::Naming::SEARCH_RADIUS, [&](RE::TESObjectREFR* a_ref) {
				const auto base = a_ref ? a_ref->GetBaseObject() : nullptr;
				if (!base || base->GetFormID() != a_base || a_ref->IsDeleted() || a_ref->IsMarkedForDeletion()) {
					return RE::BSContainer::ForEachResult::kContinue;
				}
				const auto count = a_ref->extraList.GetCount();
				around.push_back({ .ref = a_ref->GetFormID(),
					.base = a_base,
					.count = count > 0 ? static_cast<std::uint32_t>(count) : 1,
					.runtime = FormIds::IsRuntime(a_ref->GetFormID()),
					.inWorld = InWorld(a_ref),
					.distance = a_ref->GetPosition().GetDistance(at) });
				return around.size() < MAX_FOUND ? RE::BSContainer::ForEachResult::kContinue : RE::BSContainer::ForEachResult::kStop;
			});
			return naming.Search(around, a_base, a_count, known);
		}

		// Our drops: judged as they come, reported once at rest; one picked up again first is forgotten.
		// a_save: those that wait to be named wait no longer.
		void TendPending(Clock::time_point a_now, bool a_save = false)
		{
			std::vector<DropEvent> events;
			std::vector<DropCall>  calls;
			{
				std::lock_guard guard{ queueLock };
				events = std::exchange(dropQueue, {});
				calls = std::exchange(callQueue, {});
			}
			// An item named and gone since (swapped for the session's copy, picked up) leaves its run-time ID to the game, which
			// gives it to the next item: that one is a new drop.
			const auto exists = [](RE::FormID a_id) {
				const auto ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_id);
				return ref && !ref->IsDeleted();
			};
			naming.ForgetGone(exists);
			reported.ForgetGone(exists);
			for (const auto& call : calls) {
				naming.AddCall(call.ref, call.base, call.count, call.at);
			}
			for (const auto& event : events) {
				++counts.events;
				DropRules::Naming::Event named{ .ref = event.ref, .base = event.base, .count = event.count, .byPlayer = event.byPlayer, .late = event.late, .at = a_now, .lent = event.lent };
				if (!Ref(named.ref, named.base)) {
					named.ref = 0;  // gone already, or no reference of that item: the call or the search says
				}
				if (!naming.AddEvent(named)) {
					++counts.namingFull;
				}
			}
			for (auto& [event, by] : naming.Take(a_save ? a_now + DropRules::Naming::CALL_WAIT : a_now)) {
				if (by == DropRules::NamedBy::kSearch) {
					const auto found = SearchNear(event.base, event.count);
					event.ref = found.value_or(0);
					by = found ? DropRules::NamedBy::kSearch : DropRules::NamedBy::kNone;
					if (found) {
						naming.Gave(*found);
					}
				}
				++counts.namedBy[static_cast<std::size_t>(by)];
				if (event.ref != 0) {
					reported.Named(event.ref);  // one reported under this ID was picked up since: its offer takes nothing here
					away.Forget(event.ref);      // and it is our player's, whatever had the ID before
				}
				const auto ref = event.ref != 0 ? RE::TESForm::LookupByID<RE::TESObjectREFR>(event.ref) : nullptr;
				if (event.lent != 0 && ref && FormIds::IsRuntime(event.ref)) {
					// Lent our player for a friend's use, and dropped by hand: the friend still has theirs, so none of it stays
					// here (a script's drop of it stays as the script left it: UseRules::LentWent). Their own in the stack do.
					const auto own = DropRules::Naming::Stays(event.count, event.lent);
					logs::info("Drops: {} of the {} x {:08X} our player dropped were lent for a friend's use: taken out of the world", event.lent, event.count, event.base);
					if (own == 0) {
						BuryNow(ref, event.base, a_now);
						continue;
					}
					ref->extraList.SetCount(static_cast<std::uint16_t>(own));
				}
				DropRules::ItemFacts facts;
				facts.named = ref != nullptr;
				const bool dev = event.ref != 0 && devDrops.erase(event.ref) != 0;
				facts.scripted = !event.byPlayer && !dev;
				DroppedItem item;
				if (ref) {
					item = Describe(ref, facts);
				}
				const auto why = DropRules::Judge(facts);
				++counts.judged[static_cast<std::size_t>(why)];
				const auto thing = RE::TESForm::LookupByID(event.base);
				if (why != DropRules::Givable::kYes || pending.size() >= MAX_PENDING) {
					SayStays(DropRules::StaysLine(why == DropRules::Givable::kYes ? DropRules::Givable::kCount : why, !facts.scripted, book != 0), item, thing);
					continue;
				}
				std::erase_if(pending, [&](const Pending& a_drop) { return a_drop.ref == event.ref; });  // picked up since: the ID is this one's
				pending.push_back({ .ref = event.ref, .base = event.base, .dropped = a_now, .moved = a_now, .last = ref->GetPosition(), .linkLost = linkLost });
			}
			for (auto it = pending.begin(); it != pending.end();) {
				const auto ref = Ref(it->ref, it->base);
				const bool there = ref && InWorld(ref);
				if (there) {
					if (const auto at = ref->GetPosition(); at.GetDistance(it->last) > DropRules::STILL_UNITS) {
						it->last = at;
						it->moved = a_now;
					}
				}
				const auto rest = DropRules::JudgeRest({ .there = there,
					// (a plugin's own stays in memory: carried it is deleted, which Ref does not give)
					.withCell = !there && it->linkLost && (DropRules::MayDelete(it->ref) ? !RE::TESForm::LookupByID(it->ref) && InChanges(it->ref) : ref && !ref->IsDisabled()),
					.settled = DropRules::Settled(a_now - it->dropped, a_now - it->moved),
					.shared = book != 0 && !recordDue,
					.linkLost = it->linkLost,
					.paced = a_now >= nextLost });
				if (rest == DropRules::Rest::kGone) {
					++counts.pickedUp;
					it = pending.erase(it);
					continue;
				}
				if (rest == DropRules::Rest::kWait) {
					++it;
					continue;
				}
				if (it->linkLost) {
					nextLost = a_now + DropRules::LOST_EVERY;
				}
				DropRules::ItemFacts facts;
				auto                 item = Describe(ref, facts);
				std::uint64_t        nonce = 0;
				while (nonce == 0 || reported.Contains(nonce)) {
					nonce = nonces();
				}
				item.nonce = nonce;
				item.receiverId = it->receiver;
				if (facts.quest) {  // a quest took it up while it came to rest
					++counts.judged[static_cast<std::size_t>(DropRules::Givable::kQuest)];
					SayStays(DropRules::StaysLine(DropRules::Givable::kQuest, true, book != 0), item, ref->GetBaseObject());
				} else if (reported.Sent(it->ref, item, a_now)) {
					Send(Protocol::Encode(item, Protocol::MessageType::kReportDrop));
					++counts.reports;
				} else {
					SayStays(DropRules::StaysLine(DropRules::Givable::kCount, true, book != 0), item, ref->GetBaseObject());
				}
				it = pending.erase(it);
			}
			counts.forgotten += reported.Expire(a_now);
		}

		// Our player's Take on a copy: a claim.
		void TendClaims(Clock::time_point a_now)
		{
			std::vector<RE::FormID> used;
			{
				std::lock_guard guard{ queueLock };
				used = std::exchange(activateQueue, {});
			}
			for (const auto id : used) {
				const auto it = std::ranges::find_if(copies, [&](const auto& a_entry) { return a_entry.second == id; });
				if (it == copies.end() || grants.contains(it->first)) {
					continue;
				}
				if (claims.Start(it->first, a_now)) {
					Claim(it->first, Protocol::DropClaim::kTake);
					++counts.claimsSent;
				}
			}
		}

		// What friends gave our player by hand: claimed as if our player had pressed Take, once our copy of it lies here.
		void TendGifts(Clock::time_point a_now)
		{
			if (!gifts.Any() || Downed::OursIsDown()) {
				return;
			}
			for (const auto id : gifts.Waiting()) {
				if (copies.contains(id) && !grants.contains(id) && claims.Start(id, a_now)) {
					gifts.Asked(id);
					Claim(id, Protocol::DropClaim::kTake);
					++counts.claimsSent;
				}
			}
		}

		// Said once for what one friend gives at once.
		void SayGift(const DroppedItem& a_item, Clock::time_point a_now)
		{
			if (a_item.receiverId == ourId && a_item.ownerId != ourId && gifts.Says(a_item.ownerId, a_now)) {
				RE::SendHUDMessage::ShowHUDMessage(Text::Format("trade.from", { { "name", RemotePlayers::NameOf(a_item.ownerId) } }).c_str());
			}
		}

		// One stack in a_box that may be given.
		struct Givable
		{
			RE::TESBoundObject* item = nullptr;
			RE::ExtraDataList*  list = nullptr;  // none: plain ones
			std::uint32_t       count = 0;
		};
		std::optional<Givable> NextToGive(RE::TESObjectREFR& a_box)
		{
			const auto may = [](RE::TESBoundObject* a_item, std::uint32_t a_count, RE::ExtraDataList& a_list) {
				DropRules::ItemFacts facts;
				facts.named = true;
				(void)DescribeStack(a_item, a_count, a_list, facts);
				if (const auto kept = a_list.GetByType<RE::ExtraReferenceHandle>()) {  // the reference it will lie there as
					if (const auto ref = kept->containerRef.get()) {
						JudgeOriginal(*ref, facts);
					}
				}
				return DropRules::Judge(facts) == DropRules::Givable::kYes;
			};
			for (const auto& [object, held] : a_box.GetInventory()) {
				if (!object || held.first <= 0) {
					continue;
				}
				std::int32_t plain = held.first;
				if (const auto lists = held.second ? held.second->extraLists : nullptr) {
					for (const auto list : *lists) {
						if (!list) {
							continue;
						}
						const auto n = (std::max)(1, static_cast<std::int32_t>(list->GetCount()));
						plain -= n;
						if (may(object, static_cast<std::uint32_t>(n), *list)) {
							return Givable{ object, list, static_cast<std::uint32_t>(n) };
						}
					}
				}
				if (plain > 0) {
					const auto        n = (std::min)(static_cast<std::uint32_t>(plain), Protocol::MAX_DROP_COUNT);
					DropRules::ItemFacts facts{ .kind = KindOf(object), .count = n, .named = true, .runtimeBase = FormIds::IsRuntime(object->GetFormID()) };
					if (facts.runtimeBase && MadeThings::IsBrew(object)) {
						const auto brew = object->As<RE::AlchemyItem>();
						facts.brew = DropRules::JudgeMade(MadeThings::PartsOf(brew), MadeThings::BrewBase(brew->IsPoison()) != nullptr, -1.0f, MadeThings::KnownInBrews);
					}
					if (DropRules::Judge(facts) == DropRules::Givable::kYes) {
						return Givable{ object, nullptr, n };
					}
				}
			}
			return std::nullopt;
		}

		void Pick(RE::TESObjectREFR* a_copy, std::uint32_t a_count)
		{
			NoteThread("a granted copy picked up");
			a_copy->SetActivationBlocked(false);
			ActionLog::Did("use", a_copy);
			a_copy->ActivateRef(Player(), 0, nullptr, static_cast<std::int32_t>(a_count), true);
		}

		// A take granted us that can't be finished. One of our own is ours still while the server has not said it lies there again:
		// in the saves made meanwhile, and back with us if we leave first (it was in neither, and lost with the session).
		// So are the loans the take had ended.
		void GiveBack(const DroppedItem& a_item, const std::vector<DroppedItem>& a_ended = {})
		{
			for (const auto& drop : a_ended) {
				lent.Lent(drop);
			}
			Claim(a_item.dropId, Protocol::DropClaim::kGiveBack);
			++counts.gaveBack;
			if (a_item.ownerId == ourId) {
				lent.GivenBack(a_item);
			}
		}

		// The takes granted us: picked up, checked, given back when they can't be finished.
		void TendGrants(Clock::time_point a_now)
		{
			for (auto it = grants.begin(); it != grants.end();) {
				auto&      grant = it->second;
				const auto dropId = it->first;
				const auto copy = Ref(grant.copy, grant.base);
				const bool inWorld = copy && InWorld(copy);
				if (!inWorld && !grant.gone) {
					grant.gone = a_now;
				}
				const DropRules::TakeFacts facts{
					.copyInWorld = inWorld,
					.before = grant.before,
					.now = CountOf(RE::TESForm::LookupByID<RE::TESBoundObject>(grant.base)),
					.count = grant.count,
					.tries = grant.tries,
					.sinceTry = a_now - grant.lastTry,
					.sinceGone = grant.gone ? std::optional<Clock::duration>{ a_now - *grant.gone } : std::nullopt,
				};
				switch (DropRules::JudgeTake(facts)) {
				case DropRules::TakeState::kWait:
					++it;
					continue;
				case DropRules::TakeState::kRetry:
					++grant.tries;
					grant.lastTry = a_now;
					Pick(copy, grant.count);
					++it;
					continue;
				case DropRules::TakeState::kUnsure:
					++counts.unsure;
					logs::warn("Drops: drop {} left the world as we took it, but our count of {:08X} did not rise by {}; kept as taken", dropId, grant.base,
						grant.count);
					[[fallthrough]];
				case DropRules::TakeState::kDone:
					record.Took(dropId);
					LetGoOfOriginal(grant.item.nonce);
					++counts.took;
					SayGift(grant.item, a_now);
					copies.erase(dropId);
					break;
				case DropRules::TakeState::kGiveBack:
					logs::warn("Drops: drop {} could not be picked up in {} tries; given back to the session", dropId, grant.tries);
					if (copy) {
						Bury(grant.copy, grant.base);
					}
					copies.erase(dropId);
					GiveBack(grant.item, grant.ended);
					break;
				}
				it = grants.erase(it);
			}
		}

		// Our takes under way, settled now (DropRules::JudgeTakeAtSave): a save is being made, or we leave. A grant left to the
		// next frame had the save hold the item (picked up, or the copy lying unblocked) with a record lacking the take, so a
		// load of it laid the item down in the session again while the save still had it. The pick-up is the engine's activation
		// of the copy (TESObjectREFR::ActivateRef, +2F11B0, ID 19796): the copy is out of the world once it is done.
		void FinishGrants(std::string_view a_when)
		{
			for (auto it = grants.begin(); it != grants.end();) {
				const auto dropId = it->first;
				const auto grant = it->second;
				const auto copy = Ref(grant.copy, grant.base);
				const bool inWorld = copy && InWorld(copy);
				if (DropRules::JudgeTakeAtSave({ .copyInWorld = inWorld }) == DropRules::SaveTake::kTook) {
					record.Took(dropId);
					LetGoOfOriginal(grant.item.nonce);
					++counts.took;
					logs::info("Drops: drop {} is picked up as {}; recorded taken", dropId, a_when);
				} else {
					Bury(grant.copy, grant.base);
					GiveBack(grant.item, grant.ended);
					logs::info("Drops: drop {} still lay there as {}; taken out of our world and given back to the session", dropId, a_when);
				}
				copies.erase(dropId);
				it = grants.erase(it);
			}
		}

		// The copies near our player: placed, removed, and forgotten when they left on their own.
		void TendCopies(Clock::time_point a_now)
		{
			if (a_now < nextCopies) {
				return;
			}
			nextCopies = a_now + COPIES_EVERY;
			for (auto it = copies.begin(); it != copies.end();) {
				const auto drop = lying.Find(it->first);
				if (grants.contains(it->first)) {
					++it;
					continue;
				}
				if (!drop) {
					const auto base = BaseOf(it->second);
					if (base != 0) {
						Bury(it->second, base);
						++counts.removed;
					}
					it = copies.erase(it);
					continue;
				}
				if (const auto copy = Ref(it->second, CopyBase(it->second, *drop)); !copy || !InWorld(copy)) {
					++counts.lost;  // its cell unloaded with it, or something took it out: placed again when wanted
					WentAway(it->second, CopyBase(it->second, *drop));
					it = copies.erase(it);
					continue;
				}
				++it;
			}
			for (const auto& [id, drop] : lying.All()) {
				if (grants.contains(id)) {
					continue;
				}
				const bool placed = copies.contains(id);
				const bool placeable = drop.base != 0 && RE::TESForm::LookupByID<RE::TESBoundObject>(drop.base) && OwnerForm(drop) && (drop.cell != 0 || drop.worldspace != 0) &&
				                       (drop.made.empty() || MadeThings::Can(drop));
				float      distance = -1.0f;
				const bool same = SameSpace(drop, distance);
				switch (DropRules::Want(placeable, same, distance, placed)) {
				case DropRules::CopyWant::kKeep:
					break;
				case DropRules::CopyWant::kPlace:
					if (const auto ref = PlaceItem(drop)) {
						ref->SetActivationBlocked(true);
						copies[id] = ref->GetFormID();
						copyBases[ref->GetFormID()] = ref->GetBaseObject()->GetFormID();
						++counts.placed;
					} else {
						++counts.unplaceable;
					}
					break;
				case DropRules::CopyWant::kRemove:
					RemoveCopy(id);
					break;
				}
			}
		}

		// The reference the event names, by its form ID; 0: none. The engine writes the ID there, not a handle as CommonLib
		// declares the field (the senders +2310F0 and, for an item gained, +23F640; SE's +1ECE20 the same): read as a handle it
		// found nothing, and could have found some other reference.
		RE::FormID NamedBy(const RE::TESContainerChangedEvent& a_event)
		{
			return static_cast<RE::FormID>(a_event.reference.native_handle());
		}

		class Sinks :
			public RE::BSTEventSink<RE::TESContainerChangedEvent>,
			public RE::BSTEventSink<RE::TESActivateEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::TESContainerChangedEvent* a_event, RE::BSTEventSource<RE::TESContainerChangedEvent>*) override
			{
				if (a_event && giving != 0 && a_event->baseObj == giving && a_event->newContainer == PLAYER_REF) {
					givingTold = true;  // GiveToPack's, on this thread
				}
				// Our player's drop: from our player to nobody, the reference it became named.
				if (!a_event || a_event->oldContainer != PLAYER_REF || a_event->newContainer != 0 || a_event->itemCount <= 0 || a_event->baseObj == 0 || WorldObjects::TakingBack()) {
					return RE::BSEventNotifyControl::kContinue;
				}
				const auto named = NamedBy(*a_event);
				// Our player's own drop (a drop menu open, or the dev channel's call), else a script's.
				const bool      byPlayer = devDropping.exchange(false) || DropMenuOpen();
				const auto      left = WorldObjects::LeftByUs(a_event->baseObj, static_cast<std::uint32_t>(a_event->itemCount), byPlayer);
				std::lock_guard guard{ queueLock };
				if (dropQueue.size() < MAX_QUEUED) {
					dropQueue.push_back({ .ref = named,
						.late = named != 0 && !RE::TESForm::LookupByID<RE::TESObjectREFR>(named),
						.base = a_event->baseObj,
						.count = static_cast<std::uint32_t>(a_event->itemCount),
						.byPlayer = byPlayer,
						.lent = byPlayer ? left.lent : 0 });
				} else {
					++queueDropped;
				}
				return RE::BSEventNotifyControl::kContinue;
			}

			RE::BSEventNotifyControl ProcessEvent(const RE::TESActivateEvent* a_event, RE::BSTEventSource<RE::TESActivateEvent>*) override
			{
				// Our player's Take on a reference made at run time whose activation is blocked: maybe one of our copies.
				if (!a_event || !a_event->objectActivated || !a_event->actionRef) {
					return RE::BSEventNotifyControl::kContinue;
				}
				const auto by = a_event->actionRef.get();
				const auto what = a_event->objectActivated.get();
				if (!by || by->GetFormID() != PLAYER_REF || !what || !FormIds::IsRuntime(what->GetFormID()) || !what->IsActivationBlocked()) {
					return RE::BSEventNotifyControl::kContinue;
				}
				std::lock_guard guard{ queueLock };
				if (activateQueue.size() < MAX_QUEUED) {
					activateQueue.push_back(what->GetFormID());
				} else {
					++queueDropped;
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		Sinks sinks;

		// Our player's drop calls: the reference each one made, whatever made the call (the inventory menu's Drop, the
		// console's player.drop, a script's DropObject, the dev channel's). Two slots of the player's own vtable, so no
		// other actor's call comes here: RemoveItem (0x56) with reason kDropping and no container to move to, and
		// DropObject (0xCB). A call inside another (DropObject going through RemoveItem) is the outer one's: only the
		// outermost is noted. Both return their handle through a hidden pointer (a member function returning a class),
		// so the thunks take it after `this` and give it back. The caller's thread is any: queued under queueLock only.
		thread_local int dropDepth = 0;

		void NoteCall(RE::Actor* a_actor, const RE::ObjectRefHandle& a_made, const RE::TESBoundObject* a_item, std::int32_t a_count)
		{
			if (dropDepth != 0 || !a_actor || a_actor != Player() || !a_item || a_count <= 0) {
				return;
			}
			const auto made = a_made.get();
			if (!made) {
				return;
			}
			std::lock_guard guard{ queueLock };
			if (callQueue.size() < MAX_QUEUED) {
				callQueue.push_back({ made->GetFormID(), a_item->GetFormID(), static_cast<std::uint32_t>(a_count), Clock::now() });
			} else {
				++queueDropped;
			}
		}

		struct RemoveItemHook
		{
			static RE::ObjectRefHandle* Thunk(RE::Actor* a_this, RE::ObjectRefHandle& a_out, RE::TESBoundObject* a_item, std::int32_t a_count,
				RE::ITEM_REMOVE_REASON a_reason, RE::ExtraDataList* a_extra, RE::TESObjectREFR* a_moveTo, const RE::NiPoint3* a_at, const RE::NiPoint3* a_rotate)
			{
				++dropDepth;
				const auto out = Original(a_this, a_out, a_item, a_count, a_reason, a_extra, a_moveTo, a_at, a_rotate);
				--dropDepth;
				if (a_reason == RE::ITEM_REMOVE_REASON::kDropping && !a_moveTo && out) {
					NoteCall(a_this, *out, a_item, a_count);
				}
				return out;
			}
			static inline REL::Relocation<decltype(Thunk)> Original;
		};

		struct DropObjectHook
		{
			static RE::ObjectRefHandle* Thunk(RE::Actor* a_this, RE::ObjectRefHandle& a_out, const RE::TESBoundObject* a_item, RE::ExtraDataList* a_extra,
				std::int32_t a_count, const RE::NiPoint3* a_at, const RE::NiPoint3* a_rotate)
			{
				++dropDepth;
				const auto out = Original(a_this, a_out, a_item, a_extra, a_count, a_at, a_rotate);
				--dropDepth;
				if (out) {
					NoteCall(a_this, *out, a_item, a_count);
				}
				return out;
			}
			static inline REL::Relocation<decltype(Thunk)> Original;
		};
		bool hooked = false;

		// Our player's drops that no session has heard of: ordinary items.
		void ForgetDrops()
		{
			pending.clear();
			naming.Clear();
			std::lock_guard queueGuard{ queueLock };
			dropQueue.clear();
			callQueue.clear();
		}

		// The session's drops forgotten (the copies too: on their way out).
		void ForgetSession()
		{
			for (const auto& [id, copy] : copies) {
				if (const auto base = BaseOf(copy); base != 0) {
					Bury(copy, base);
					++counts.removed;
				}
			}
			copies.clear();
			copyBases.clear();
			lying.Clear();
			lent.Clear();
			claims.Clear();
			gifts.Clear();
			grants.clear();
		}

		// The file the game writes a save of that name to, by its own reckoning (the ini's folder too); empty: not known.
		std::string SaveFile(std::string_view a_name)
		{
			const std::string name{ a_name.substr(0, a_name.find('\0')) };
			const auto        utility = RE::BSWin32SaveDataSystemUtility::GetSingleton();  // ID 109278; SE 101884
			char              path[0x104]{};
			if (name.empty() || !utility) {
				return {};
			}
			(void)utility->PrepareFileSavePath(name.c_str(), path, false, false);  // its result is no promise: an empty path is the no
			path[sizeof(path) - 1] = 0;
			std::string file{ path };
			if (file.empty()) {
				return {};
			}
			if (file.size() < 4 || _stricmp(file.c_str() + file.size() - 4, ".ess") != 0) {
				file += ".ess";
			}
			return file;
		}

		std::optional<std::int64_t> WriteTime(const std::string& a_file)
		{
			if (a_file.empty()) {
				return std::nullopt;
			}
			try {
				std::error_code ec;
				const auto      time = std::filesystem::last_write_time(std::filesystem::path{ a_file }, ec);
				return ec ? std::nullopt : std::optional{ static_cast<std::int64_t>(time.time_since_epoch().count()) };
			} catch (const std::exception&) {  // a name that is no path
				return std::nullopt;
			}
		}

		// The saves on the disk by now: the takes they hold are said to the session.
		void TendSaves(Clock::time_point a_now)
		{
			const auto failed = saves.Failed();
			for (const auto& takes : saves.Check(a_now, [](const std::string& a_file) { return WriteTime(a_file); })) {
				record.MarkSaved(takes);
				savedDue = book != 0;
				logs::info("Drops: a save is on the disk ({} new take(s) in it)", takes.size());
			}
			if (saves.Failed() != failed) {
				logs::warn("Drops: a save was not seen on the disk in {} s; what we took goes on being its owner's too", std::chrono::duration_cast<std::chrono::seconds>(saves.LIMIT).count());
			}
		}

		// Ours lying in the session, ours the server had not confirmed, and ours friends have that no save of theirs holds: back
		// to our world as this book ends for us (the server withdrew them, or emptied it), each unmade in its entry once it is
		// back (TendReturns).
		void GiveOursBack()
		{
			const auto              left = record.Current();
			std::set<std::uint32_t> back;
			const auto              give = [&](const DroppedItem& a_drop) {
				if (!back.insert(a_drop.dropId).second) {
					return;
				}
				const auto it = copies.find(a_drop.dropId);
				returns.push_back({ .item = a_drop, .copy = it != copies.end() ? it->second : 0, .session = left, .copyBase = it != copies.end() ? CopyBase(it->second, a_drop) : 0 });
			};
			for (const auto& drop : lying.OwnedBy(ourId)) {
				give(drop);
			}
			for (const auto& drop : unconfirmed.TakeAll()) {
				give(drop);
			}
			for (const auto& [id, drop] : lent.All()) {
				if (record.HasMade(drop.nonce)) {  // one a load has just given back is in our world already
					give(drop);
				}
			}
			for (const auto id : back) {
				copies.erase(id);  // kept for the give-back, not removed
			}
			if (!returns.empty()) {
				logs::info("Drops: {} item(s) of ours go back to our world: they lie in the session no more", returns.size());
			}
		}

		// Out of the session: what is ours goes back to our world, and what no session has heard of waits.
		void LeaveSession()
		{
			FinishGrants("we leave the session");  // one picked up is ours: else a rejoin would lay it down beside it
			GiveOursBack();
			ForgetSession();
			// No offer comes any more: what lies there unanswered is reported afresh once we are back, with what our player drops
			// until then. Its old report counts for nothing: the server gives an unconfirmed offer back as we leave.
			const auto now = Clock::now();
			for (auto& drop : pending) {
				drop.linkLost = true;
				drop.receiver = 0;  // whoever it was for may have another number once we are back
			}
			for (const auto& report : reported.Lost()) {
				const auto ref = Ref(report.ref, report.item);
				if (ref && pending.size() < MAX_PENDING && std::ranges::find(pending, report.ref, &Pending::ref) == pending.end()) {
					pending.push_back({ .ref = report.ref, .base = ref->GetBaseObject()->GetFormID(), .dropped = now, .moved = now, .last = ref->GetPosition(), .linkLost = true });
				}
			}
			linkLost = linkLost || ourId != 0;
			outbox.clear();
			recordDue = false;
			savedDue = false;
			ourId = 0;
			book = 0;
			record.Bind(0);
		}
	}

	void DressStack(RE::ExtraDataList& a_list, const Protocol::DroppedItem& a_item)
	{
		Dress(a_list, a_item);
		// A staff's, or a game-made enchanted weapon's: its enchantment is the form's own, and the stack has its charge alone.
		if (a_item.enchantment == 0 && a_item.charge >= 0.0f && !a_list.HasType<RE::ExtraCharge>()) {
			auto charge = new RE::ExtraCharge();
			charge->charge = Numbers::Or(a_item.charge, 0.0f, "an item's charge");
			a_list.Add(charge);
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
			logs::warn("Drops: the game's event source is not there; dropped items are not given");
			return false;
		}
		events->AddEventSink<RE::TESContainerChangedEvent>(&sinks);
		events->AddEventSink<RE::TESActivateEvent>(&sinks);
		installed = true;
		logs::info("Drops: watching our player's drops and takes");
		if (!hooked) {
			// The reference each of our player's drop calls made: for an event whose own names nothing (DropRules::Naming).
			REL::Relocation<std::uintptr_t> vtable{ RE::VTABLE_PlayerCharacter[0] };
			RemoveItemHook::Original = vtable.write_vfunc(0x56, RemoveItemHook::Thunk);
			DropObjectHook::Original = vtable.write_vfunc(0xCB, DropObjectHook::Thunk);
			hooked = true;
			logs::info("Drops: reading the reference our player's drop calls make (RemoveItem, DropObject)");
		}
		return true;
	}

	void Welcomed(std::uint32_t a_playerId, bool a_back)
	{
		std::lock_guard guard{ stateLock };
		ourId = a_playerId;
		book = 0;
		ForgetSession();
		record.Bind(0);
		recordDue = false;
		savedDue = false;
		linkLost = false;
		if (!a_back) {
			ForgetDrops();  // dropped before we were in: ordinary items
		} else if (!pending.empty()) {
			logs::info("Drops: {} item(s) our player dropped as the connection was lost, or since, are offered to the session now", pending.size());
		}
		std::lock_guard queueGuard{ queueLock };
		activateQueue.clear();
	}

	void Book(std::uint64_t a_id)
	{
		std::lock_guard guard{ stateLock };
		if (ourId == 0 || a_id == book) {
			return;
		}
		if (book != 0) {
			logs::info("Drops: the server began a new book of dropped items");
			FinishGrants("the book ends");
			GiveOursBack();
			ForgetSession();
			reported.Clear();
			outbox.clear();  // all of it was of that book
		}
		book = a_id;
		record.Bind(book);
		recordDue = true;  // sent from the world: the server answers it with what lies there
	}

	void Frame(const SendFn& a_send)
	{
		std::vector<std::vector<std::uint8_t>> packets;
		{
			std::lock_guard guard{ stateLock };
			const auto      now = Clock::now();
			if (book != 0 && LocalPlayer::InWorld()) {
				// Not while items of ours are still going back to our world (Idle gives them back first): the record would
				// say they are out, and the server would lay them down again.
				if (recordDue && returns.empty()) {
					recordDue = false;
					const auto mine = record.ForSession();
					logs::info("Drops: told the session what this world holds of its drops ({} of ours out, {} taken in)", mine.made.size(), mine.taken.size());
					Send(Protocol::Encode(mine));
					savedDue = true;
				}
				if (savedDue && !recordDue) {  // after the record: the server's book is of this world by then
					savedDue = false;
					if (auto ids = record.SavedTakes(); !ids.empty()) {
						Send(Protocol::Encode(Protocol::DropsSaved{ std::move(ids) }));
					}
				}
				TendPending(now);
				if (!recordDue) {
					TendClaims(now);  // after the record: the server knows what this world holds before a claim
					TendGifts(now);
				}
				TendGrants(now);
				TendCopies(now);
			}
			packets = std::exchange(outbox, {});
		}
		for (auto& packet : packets) {
			a_send(std::move(packet));
		}
	}

	void Idle()
	{
		std::lock_guard guard{ stateLock };
		const auto      now = Clock::now();
		if (now >= nextAway) {
			nextAway = now + COPIES_EVERY;
			TendAway();
		}
		if (saves.Waiting() != 0 && now >= nextSaves) {
			nextSaves = now + COPIES_EVERY;
			TendSaves(now);
		}
		TendGraveyard(now, false);
		if (linkLost && LocalPlayer::InWorld()) {
			TendPending(now);  // named and watched as in a session, and told once we are back
		}
		TendReturns();  // before a new welcome's record goes: it says these are back
	}

	void Placed(const Protocol::DroppedItem& a_drop)
	{
		std::lock_guard guard{ stateLock };
		const auto      mine = a_drop.ownerId == ourId && ourId != 0 ? reported.Find(a_drop.nonce) : nullptr;
		const bool      waiting = mine != nullptr;
		RE::TESObjectREFR* ours = waiting ? Ref(mine->ref, mine->item) : nullptr;
		const RE::FormID   ourBase = ours ? ours->GetBaseObject()->GetFormID() : 0;
		// What lies there now may be another drop, under the ID of ours picked up since (DropRules::Reports).
		std::optional<DroppedItem> there;
		if (ours && InWorld(ours)) {
			DropRules::ItemFacts facts;
			there = Describe(ours, facts);
		}
		// Ours, that our record has as never out of this world: an offer that comes after we stopped waiting for it (Reports::FORGET).
		const bool neverLeft = a_drop.ownerId == ourId && ourId != 0 && !record.HasMade(a_drop.nonce);
		switch (DropRules::HearPlaced(a_drop.dropId, waiting, waiting, waiting && DropRules::Reports::StillThere(*mine, there), neverLeft)) {
		case DropRules::Offer::kRefused:
			if (waiting) {
				++counts.refused;
				if (there) {
					SayStays(DropRules::StaysLine(DropRules::Givable::kCount, true, book != 0), mine->item, ours->GetBaseObject());
				}
				reported.Answered(a_drop.nonce);
			}
			return;
		case DropRules::Offer::kKept:
			++counts.kept;
			reported.Answered(a_drop.nonce);
			Claim(a_drop.dropId, Protocol::DropClaim::kKept);
			return;
		case DropRules::Offer::kSwap:
			reported.Answered(a_drop.nonce);
			if (!unconfirmed.Swapped(a_drop)) {
				++counts.kept;
				Claim(a_drop.dropId, Protocol::DropClaim::kKept);  // too many waiting: it stays ours
				return;
			}
			// Out of our world now, before kPlaced goes: a Take on it this frame would give our player the item the session's
			// copy stands for (disabled at once, deleted later).
			HoldOriginal(a_drop.nonce, *ours, ourBase);  // a plugin's own: it comes back itself
			BuryNow(ours, ourBase, Clock::now());
			record.Made(a_drop.nonce);
			Claim(a_drop.dropId, Protocol::DropClaim::kPlaced);
			++counts.swapped;
			lying.Placed(a_drop);  // our copy of it, in its place, from the next look (never a gift to us: it is ours)
			nextCopies = {};
			return;
		case DropRules::Offer::kLies:
			++counts.heard;
			unconfirmed.Heard(a_drop.dropId);
			lent.Settled(a_drop.dropId);  // it lies there again
			lying.Placed(a_drop);
			gifts.Lies(a_drop, ourId);
			return;
		}
	}

	void Gone(const Protocol::DropGone& a_gone)
	{
		std::lock_guard guard{ stateLock };
		++counts.gone;
		const DropRules::HeardGone heard{ .toUs = a_gone.takerId != 0 && a_gone.takerId == ourId,
			.nonce = a_gone.nonce,
			.ourNonce = worldNonce };
		if (DropRules::EndsClaim(heard)) {
			claims.Answered(a_gone.dropId);
		}
		unconfirmed.Heard(a_gone.dropId);
		gifts.Gone(a_gone.dropId);
		const auto drop = lying.Find(a_gone.dropId);
		if (drop && drop->ownerId == ourId && a_gone.takerId != 0 && !heard.toUs) {
			lent.Lent(*drop);  // a friend has it, but no save of theirs yet: ours keep it, and we take it back if we leave first
		}
		if (heard.toUs && drop && !grants.contains(a_gone.dropId) && !DropRules::AnswersClaim(heard)) {
			// Granted to us, but for no claim of this world (one made before a load, or the record's reconcile): not
			// picked up, not given back; our copy goes, and the record this world sent settles it.
			++staleGrants;
			if (drop->ownerId == ourId && !record.HasTaken(a_gone.dropId)) {
				lent.GivenBack(*drop);  // ours, and nowhere until the server has gone through that record
			}
			logs::info("Drops: drop {} granted to us for no claim of this world (nonce {}, ours {}): not picked up ({} so far)", a_gone.dropId, a_gone.nonce, worldNonce, staleGrants);
		}
		if (heard.toUs && drop && !grants.contains(a_gone.dropId) && DropRules::AnswersClaim(heard)) {
			++counts.granted;
			const auto it = copies.find(a_gone.dropId);
			const auto copy = it != copies.end() ? Ref(it->second, CopyBase(it->second, *drop)) : nullptr;
			if (!copy || !InWorld(copy)) {
				// Granted, but our copy is gone (our player walked off, a load): it lies there again for anyone.
				GiveBack(*drop);
				RemoveCopy(a_gone.dropId);
				lying.Gone(a_gone.dropId);
				return;
			}
			// What a plugin placed is taken up itself, in the place of its copy: then the item in the bag keeps that reference.
			auto taken = copy;
			if (const auto own = drop->ownerId == ourId ? OriginalOf(drop->nonce) : nullptr) {
				SetOut(own, false);
				if (InWorld(own)) {
					BuryNow(copy, copy->GetBaseObject()->GetFormID(), Clock::now());
					it->second = own->GetFormID();
					taken = own;
				} else {
					SetOut(own, true);
				}
			}
			const auto base = taken->GetBaseObject();  // a brew's own form
			grants[a_gone.dropId] = { .copy = taken->GetFormID(), .base = base->GetFormID(), .count = drop->count, .before = CountOf(base), .tries = 1, .lastTry = Clock::now(), .item = *drop };
			Pick(taken, drop->count);
			lying.Gone(a_gone.dropId);
			return;
		}
		if (!grants.contains(a_gone.dropId)) {
			RemoveCopy(a_gone.dropId);
		}
		lying.Gone(a_gone.dropId);
	}

	void Listed(const Protocol::DropList& a_list)
	{
		std::lock_guard guard{ stateLock };
		lying.BeginList();
		for (const auto& drop : a_list.drops) {
			unconfirmed.Heard(drop.dropId);
			lying.Listed(drop);
			gifts.Lies(drop, ourId);
		}
		if (a_list.last) {
			for (const auto id : lying.EndList()) {
				if (!grants.contains(id)) {
					RemoveCopy(id);
				}
			}
			logs::info("Drops: {} item(s) lie in the session", lying.Size());
			nextCopies = {};
		}
	}

	void Saved(const Protocol::DropsSaved& a_saved)
	{
		std::lock_guard guard{ stateLock };
		for (const auto id : a_saved.ids) {
			// The server ends a loan as the take that brings the item back is granted: that take may fail yet.
			if (const auto it = lent.All().find(id); it != lent.All().end()) {
				const auto grant = std::ranges::find_if(grants, [&](const auto& a_entry) {
					const auto& item = a_entry.second.item;
					return item.ownerId != ourId && item.base == it->second.base && (!MadeThings::IsBrew(item) || item.made == it->second.made) && item.count >= it->second.count;
				});
				if (grant != grants.end()) {
					grant->second.ended.push_back(it->second);
				}
			}
			lent.Settled(id);
		}
	}

	void Lent(const Protocol::DropList& a_list)
	{
		std::lock_guard guard{ stateLock };
		lent.Listed(a_list);
		if (a_list.last && lent.Size() != 0) {
			logs::info("Drops: friends have {} item(s) of ours that no save of theirs holds yet; ours keep them", lent.Size());
		}
	}

	void Yours(const Protocol::DroppedItem& a_drop)
	{
		std::lock_guard guard{ stateLock };
		if (book == 0 || a_drop.dropId == 0 || a_drop.base == 0 || record.HasTaken(a_drop.dropId)) {
			return;  // in our world already (said twice, or a load since)
		}
		record.Took(a_drop.dropId);
		returns.push_back({ a_drop, 0, 0 });  // where it lay, else our pack (TendReturns)
		logs::info("Drops: drop {} ({:08X} x {}), which we took and this world lacks, comes into it: whose it was has left", a_drop.dropId, a_drop.base, a_drop.count);
	}

	std::uint32_t Hand(RE::TESObjectREFR& a_box, std::uint32_t a_receiver, const RE::NiPoint3& a_at, std::size_t a_most)
	{
		std::lock_guard guard{ stateLock };
		const auto      player = Player();
		const auto      us = player ? player->GetActorBase() : nullptr;
		const auto      now = Clock::now();
		std::uint32_t   went = 0;
		if (!us || a_receiver == 0 || ourId == 0 || book == 0 || recordDue || !Numbers::Good("a gift's place", a_at.x, a_at.y, a_at.z, 0.0f)) {
			return 0;
		}
		NoteThread("gifts dropped for a friend");
		while (went < a_most && pending.size() < MAX_PENDING) {
			const auto stack = NextToGive(a_box);  // read anew for each: a stack moved whole frees its list here
			if (!stack) {
				break;
			}
			const auto base = stack->item->GetFormID();
			RE::TESForm* const from = stack->list ? stack->list->GetOwner() : nullptr;  // whom it was stolen from; read now, its list may go with the move
			ActionLog::Did("drop from", &a_box);
			// The engine's own drop, as a script's DropObject from a container is (TESObjectREFR's RemoveItem, +2E7CC0, to +22DA70 and
			// +230E10): with a place given it asks nothing of where the box stands but its cell.
			const auto handle = a_box.RemoveItem(stack->item, static_cast<std::int32_t>(stack->count), RE::ITEM_REMOVE_REASON::kDropping, stack->list, nullptr, &a_at, nullptr);
			const auto ref = handle.get();
			if (!ref) {
				logs::error("Drops: {:08X} x {} for player {} did not come into the world; the rest stays our player's", base, stack->count, a_receiver);
				break;
			}
			const auto id = ref->GetFormID();
			// Always said anew: in a cell that has an owner the engine gives what has none to whoever drops it (+22DA70, +300740), and
			// here that is the container's base, which no game can take for an owner.
			Own(ref.get(), from ? from : us);
			reported.Named(id);  // the ID is this one's now, whatever had it before
			away.Forget(id);
			std::erase_if(pending, [&](const Pending& a_drop) { return a_drop.ref == id; });
			pending.push_back({ .ref = id, .base = base, .dropped = now, .moved = now, .last = ref->GetPosition(), .receiver = a_receiver });
			++went;
		}
		return went;
	}

	void TakeOut(RE::TESObjectREFR& a_ref)
	{
		std::lock_guard guard{ stateLock };
		if (const auto base = a_ref.GetBaseObject()) {
			BuryNow(&a_ref, base->GetFormID(), Clock::now());
		}
	}

	void BeforeSave(std::string_view a_name)
	{
		std::lock_guard guard{ stateLock };
		savedOut.clear();
		owed.clear();
		// Each step in a guard of its own: whatever fails, our items lying in the session are placed for this save or kept whole in it.
		bool begun = false;
		GameThread::Part("Drops: the save's file", [&] {
			const auto file = SaveFile(a_name);
			saves.Begin(file, WriteTime(file));
			begun = true;
		});
		if (!begun) {
			saves.Clear();  // this save is not taken for the one begun before it: friends go on keeping what they hold of ours
		}
		GameThread::Part("Drops: ours on their way back, before a save", [] { TendReturns(); });  // in our world before it is saved
		// A lent item dropped by hand and not taken out of the world yet goes now (TendPending: buried, and named below with the rest):
		// the save would keep a copy of what the friend still has.
		GameThread::Part("Drops: a lent one dropped before a save", [] {
			bool lentQueued = false;
			{
				std::lock_guard queueGuard{ queueLock };
				lentQueued = std::ranges::any_of(dropQueue, [](const DropEvent& a_event) { return a_event.lent != 0; });
			}
			if (naming.SaveHoldsLent(lentQueued)) {
				TendPending(Clock::now(), true);
			}
		});
		GameThread::Part("Drops: takes under way at a save", [] { FinishGrants("the save is made"); });
		std::size_t taken = 0;
		for (auto it = copies.begin(); it != copies.end();) {
			RE::FormID base = 0;
			bool       out = false;
			GameThread::Part("Drops: a copy out of a save", [&] {
				base = BaseOf(it->second);
				if (base != 0) {
					Bury(it->second, base);
					++taken;
				}
				out = true;
			});
			if (out) {
				it = copies.erase(it);
			} else {
				Quietly([&] { savedOut.emplace_back(it->second, base); });  // it stays where it is: a load of this save removes it
				++it;
			}
		}
		// Each is disabled now, so none is in the world the save is made of; deleted later (Retire.h), and named in the
		// co-save so a load of this save removes any it kept.
		GameThread::Part("Drops: copies disabled for a save", [] { TendGraveyard(Clock::now(), true); });
		GameThread::Part("Drops: copies gone with their cell, at a save", [] {
			TendAway();  // those just found gone with their cell, and one back since the last look
			TendGraveyard(Clock::now(), true);
		});
		GameThread::Part("Drops: copies named for a save", [] {
			for (const auto& out : graveyard) {
				savedOut.emplace_back(out.id, out.base);
			}
			for (const auto& back : returns) {
				if (back.copy != 0) {
					savedOut.emplace_back(back.copy, back.copyBase != 0 ? back.copyBase : back.item.base);  // still a copy: the item itself is written whole (WriteOwed)
				}
			}
			for (const auto& body : away.All()) {
				savedOut.emplace_back(body.id, body.base);  // with a cell that is not loaded: in the save, enabled as it went
			}
		});
		GameThread::Part("Drops: ours placed for a save", [] { PlaceForSave(); });
		if (taken > 0) {
			logs::info("Save: {} dropped item cop(ies) taken out of the world before the save; placed again after", taken);
		}
	}

	void AfterSave()
	{
		std::lock_guard guard{ stateLock };
		if (forSave.empty()) {
			return;
		}
		const auto start = Clock::now();
		const auto out = std::exchange(forSave, {});
		for (const auto& [id, base] : out) {
			try {
				OutAgain(id, base);
			} catch (const std::exception& e) {
				logs::error("Save: {:08X}, placed for the save, failed to be taken out again: {}", id, e.what());  // the others still are
			}
		}
		logs::info("Save: {} item(s) of ours lying in the session are in this save (placed in {} us, taken out again in {} us)", out.size(), placedIn.count(),
			std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count());
	}

	void AfterLoad(bool a_worked)
	{
		std::lock_guard guard{ stateLock };
		if (!a_worked) {
			// Our player is in the world they were in, or on the way to the main menu: all we keep is still that world's. Emptied, the
			// server took ours lying in the session for back with us, and laid down again what we had taken.
			loadedRecord.reset();
			loadedOut.clear();
			loadedOwed.clear();
			loadedNames.clear();
			loadedNamesShort = false;
			logs::warn("Drops: the load failed; what we know of this world's dropped items stays as it was ({} session(s) in the record, {} lying)", record.Sessions(),
				lying.Size());
			return;
		}
		// What was read is taken here, whatever comes of it: none of it is the next load's.
		const auto bytes = std::exchange(loadedRecord, std::nullopt);
		const auto named = std::exchange(loadedOut, {});
		auto       owedNow = std::exchange(loadedOwed, {});
		auto       names = std::exchange(loadedNames, {});
		const bool namesShort = std::exchange(loadedNamesShort, false);
		// First of all what the world before had in every save of its own: whatever fails below, none of it goes into this one's.
		record.Clear();
		waiting.clear();
		owed.clear();
		savedOut.clear();
		returns.clear();
		// The world before the load is gone, its references with it: none of ours is touched again.
		copies.clear();
		copyBases.clear();
		graveyard.clear();
		away.Clear();
		forSave.clear();
		saves.Clear();   // their takes are of that world
		grants.clear();  // the record decides: a take the save lacks lies there again
		claims.Clear();
		gifts.Clear();  // the list that answers this world's record names them again
		++worldNonce;  // a world of its own: a grant of a claim made before it is not ours
		if (worldNonce == 0) {
			worldNonce = 1;
		}
		pending.clear();
		reported.Clear();
		unconfirmed.Clear();
		originals.Clear();
		devDrops.clear();
		naming.Clear();
		{
			std::lock_guard queueGuard{ queueLock };
			dropQueue.clear();
			callQueue.clear();
			activateQueue.clear();
		}
		// Each step from here in a guard of its own: the items the save keeps whole have their turn whatever becomes of the others'.
		GameThread::Part("Drops: what friends hold, after a load", [] { lent.FromLoad(); });
		bool read = false;
		GameThread::Part("Drops: the save's record", [&] { read = bytes && record.Load(*bytes); });
		if (!read) {
			record.Clear();
		}
		GameThread::Part("Drops: word of the save's record", [&] {
			if (read) {
				logs::info("Load: this save's record of dropped items holds {} session(s)", record.Sessions());
			} else if (bytes) {
				logs::warn("Load: a dropped items record that can't be read; this world is taken to hold none of the session's drops");
			}
		});
		// What the save names: the session's copies go; our own items that lay in the session are ours again, unless this is
		// that session (DropRules::JudgeAtLoad).
		GameThread::Part("Drops: what the save names", [&] {
			std::vector<std::size_t> kept;  // by their places from the end of the list (DropRules::Record::HeldBySave)
			const auto               firstOurs = DropRules::FirstOurs(named);
			std::size_t              removed = 0;
			std::size_t              waited = 0;
			for (std::size_t i = 0; i < named.size(); ++i) {
				const auto& [id, base] = named[i];
				const bool own = !DropRules::MayDelete(id);  // what a plugin placed: in the list only as an item of ours, never as a copy
				if (id == 0 || base == 0 || (own && i < firstOurs)) {
					continue;
				}
				GameThread::Part("Drops: one the save names", [&, id = id, base = base] {
					const auto ref = Ref(id, base);
					const bool there = ref || (!own && !RE::TESForm::LookupByID(id) && InChanges(id));
					// A plugin's own that reads disabled is our item all the same, and switched on below: else nobody would have it.
					switch (DropRules::JudgeAtLoad(i >= firstOurs, there, !own && ref && ref->IsDisabled(), book, record.Newest())) {
					case DropRules::AtLoad::kNothing:
						break;
					case DropRules::AtLoad::kKeep:
						kept.push_back(named.size() - 1 - i);
						if (own && ref->IsDisabled()) {
							ActionLog::Did("enable", ref);
							ref->Enable(false);
						}
						logs::info("Drops: ours ({:08X}) is back as {:08X}, by the save: {}", base, id, ref ? SpotText(ref) : "kept for a cell not loaded");
						break;
					case DropRules::AtLoad::kRemove:
						if (ref) {
							if (own) {
								HoldOriginal(record.NewestAt(named.size() - 1 - i), *ref, base);  // it lies in this very session: as it was before the load
							}
							BuryNow(ref, base, Clock::now());
							++removed;
							++counts.swept;
						} else {
							away.Add(id, base);  // with a cell that is not loaded: out as soon as it is
							++waited;
						}
						break;
					}
				});
			}
			counts.keptAtLoad += kept.size();
			record.NewestBack(kept);
			if (!named.empty()) {
				logs::info("Load: of the dropped items the save named, {} of ours are in our world again, {} removed, {} to be removed when their place loads", kept.size(), removed, waited);
			}
		});
		const auto find = [](const DropRules::FormName& a_name) -> std::uint32_t {
			const auto data = RE::TESDataHandler::GetSingleton();
			const auto form = data ? data->LookupForm(a_name.local, a_name.plugin) : nullptr;
			return form ? form->GetFormID() : 0;
		};
		const auto newest = record.Newest();
		const auto itemCount = owedNow.size();
		const auto nameCount = names.size();
		const auto failed = DropRules::EachOwed(std::move(owedNow), std::move(names), namesShort, DropRules::OwedAtLoad(book, newest), waiting, [&](DropRules::Kept& a_kept) {
			if (!DropRules::ComesBack(a_kept, find)) {
				logs::warn("Load: ours ({:08X} x {}) lacks a mod it is of, or was stolen by: our saves keep it whole until that is back", a_kept.item.base, a_kept.item.count);
				return false;
			}
			const bool bare = DropRules::LostMade(a_kept);
			if (const auto base = bare ? RE::TESForm::LookupByID(a_kept.item.base) : nullptr; base && base->Is(RE::FormType::AlchemyItem)) {
				logs::warn("Load: a brew of ours ({:08X} x {}) stays kept in our saves: this one no longer says what it did", a_kept.item.base, a_kept.item.count);
				return false;  // without that it would come back as the plugin's empty potion
			}
			if (bare) {
				logs::warn("Load: ours ({:08X} x {}) comes back without its player's own enchantment: this save no longer says what that did", a_kept.item.base, a_kept.item.count);
			}
			returns.push_back({ .item = a_kept.item, .session = newest, .bare = bare });  // last: one that failed is not on its way back too
			return true;
		});
		for (const auto& kept : waiting) {
			record.Unmade(newest, kept.item.nonce);  // our saves have it: a rejoin must not lay it down too
		}
		if (ourId != 0) {
			record.Bind(book);
			recordDue = book != 0;
		}
		if (failed != 0) {
			logs::error("Load: {} item(s) for our pack failed to come back: our saves keep them whole", failed);
		}
		if (nameCount != 0 && nameCount != itemCount) {  // a damaged save: both are in one order, so those there are go together
			logs::error("Load: {} item(s) for our pack, but the names of {}", itemCount, nameCount);
		}
	}

	void NewGame()
	{
		{
			std::lock_guard guard{ stateLock };
			loadedRecord.reset();
			loadedOut.clear();
			loadedOwed.clear();
			loadedNames.clear();
			loadedNamesShort = false;
		}
		AfterLoad(true);
	}

	void LinkLost()
	{
		std::lock_guard guard{ stateLock };
		LeaveSession();
	}

	void Forget()
	{
		std::lock_guard guard{ stateLock };
		linkLost = false;
		ForgetDrops();
	}

	void Clear()
	{
		std::lock_guard guard{ stateLock };
		LeaveSession();
		linkLost = false;
		ForgetDrops();
	}


	namespace
	{
		template <class T>
		void Put(std::vector<std::uint8_t>& a_bytes, const T& a_value)
		{
			const auto at = a_bytes.size();
			a_bytes.resize(at + sizeof(T));
			std::memcpy(a_bytes.data() + at, &a_value, sizeof(T));
		}
		// A record of the co-save, its bytes made before it is opened: nothing can fail between the two.
		bool Write(SKSE::SerializationInterface* a_intf, std::uint32_t a_type, std::uint32_t a_version, const std::vector<std::uint8_t>& a_bytes)
		{
			return a_intf->OpenRecord(a_type, a_version) && a_intf->WriteRecordData(a_bytes.data(), static_cast<std::uint32_t>(a_bytes.size()));
		}
		template <class T>
		bool Get(SKSE::SerializationInterface* a_intf, T& a_value)
		{
			return a_intf->ReadRecordData(&a_value, sizeof(T)) == sizeof(T);
		}
	}

	// Our items without a place in the save's world, whole, in a record of their own: an older game passes over it.
	// Then the names of their forms, in one more record (COSAVE_NAMES), which 0.3.3 passes over: it reads the first as ever.
	// a_whole: they are all in the save.
	void WriteOwed(SKSE::SerializationInterface* a_intf, bool& a_whole)
	{
		auto items = waiting;  // they wait on: in the next save too
		// On its way back and not there yet (it failed, or our player is in no world now): in this save's world it is nowhere.
		for (const auto& back : returns) {
			if (back.item.base != 0) {
				items.push_back(KeptOf(back.item, true));
			}
		}
		for (const auto& item : owed) {
			items.push_back(KeptOf(item, false));
		}
		if (items.empty()) {
			a_whole = true;
			return;
		}
		std::vector<std::uint8_t> whole;
		Put(whole, static_cast<std::uint32_t>(items.size()));
		for (const auto& kept : items) {
			const auto bytes = Protocol::DropToSave(kept.item);
			Put(whole, static_cast<std::uint32_t>(bytes.size()));
			whole.insert(whole.end(), bytes.begin(), bytes.end());
		}
		const auto names = DropRules::NamesToBytes(items);
		const bool anyMade = std::ranges::any_of(items, [](const DropRules::Kept& a_kept) { return a_kept.names[1] == DropRules::MADE_ENCHANTMENT; });
		const auto made = anyMade ? DropRules::MadeToBytes(items) : std::vector<std::uint8_t>{};
		if (!Write(a_intf, COSAVE_OWED, COSAVE_OWED_VERSION, whole)) {
			logs::error("Co-save: could not write the record of {} item(s) kept for our pack", items.size());
			GameThread::SaveFailed();
			return;
		}
		a_whole = true;
		owed.clear();
		if (!Write(a_intf, COSAVE_NAMES, COSAVE_NAMES_VERSION, names)) {
			logs::error("Co-save: could not write the record of the names of what is kept for our pack");
			GameThread::SaveFailed();
		}
		if (anyMade && !Write(a_intf, COSAVE_MADE, COSAVE_MADE_VERSION, made)) {
			logs::error("Co-save: could not write the record of our player's own enchantments on what is kept for our pack");
			GameThread::SaveFailed();
		}
		logs::info("Co-save: {} item(s) of ours kept whole for our pack", items.size());
	}

	void ReadNames(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		std::lock_guard guard{ stateLock };
		loadedNames.clear();
		loadedNamesShort = true;  // until all of them are read: an item without its names waits, and is not taken to lie in the session
		constexpr std::uint32_t   MAX_BYTES = 1u << 20;
		std::vector<std::uint8_t> bytes(a_version == COSAVE_NAMES_VERSION && a_length <= MAX_BYTES ? a_length : 0);
		if (!bytes.empty()) {
			bytes.resize((std::min)(a_intf->ReadRecordData(bytes.data(), a_length), a_length));
		}
		if (bytes.empty() || bytes.size() != a_length) {
			logs::warn("Co-save: the names of what is kept for our pack can't all be read (version {}, {} of {} bytes)", a_version, bytes.size(), a_length);
		}
		loadedNames = DropRules::NamesFromBytes(bytes);  // those read whole before the cut
		loadedNamesShort = bytes.empty() || bytes.size() != a_length;
	}

	void ReadMade(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		std::lock_guard           guard{ stateLock };
		constexpr std::uint32_t   MAX_BYTES = 1u << 20;
		std::vector<std::uint8_t> bytes(a_version == COSAVE_MADE_VERSION && a_length <= MAX_BYTES ? a_length : 0);
		if (!bytes.empty()) {
			bytes.resize((std::min)(a_intf->ReadRecordData(bytes.data(), a_length), a_length));
		}
		if (bytes.empty() || bytes.size() != a_length) {
			logs::warn("Co-save: our player's own enchantments on what is kept for our pack can't all be read (version {}, {} of {} bytes): items without them come back so, a brew stays kept", a_version, bytes.size(), a_length);
		}
		DropRules::MadeFromBytes(bytes, loadedNames);  // that record stands before this one; of a short one, those before the cut
	}

	void ReadOwed(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		std::lock_guard guard{ stateLock };
		loadedOwed.clear();
		std::uint32_t n = 0;
		if (a_version != COSAVE_OWED_VERSION || !Get(a_intf, n)) {
			logs::warn("Co-save: a record of items for our pack that can't be read (version {}, {} bytes)", a_version, a_length);
			return;
		}
		const auto resolve = [&](std::uint32_t& a_id) {
			RE::FormID now = 0;
			a_id = a_id != 0 && a_intf->ResolveFormID(a_id, now) ? now : 0;
		};
		for (std::uint32_t i = 0; i < n; ++i) {
			std::uint32_t size = 0;
			if (!Get(a_intf, size) || size == 0 || size > a_length) {
				break;
			}
			std::vector<std::uint8_t> bytes(size);
			if (a_intf->ReadRecordData(bytes.data(), size) != size) {
				break;
			}
			auto item = Protocol::DropFromSave(bytes);
			if (item) {
				for (const auto id : { &item->base, &item->enchantment, &item->poison, &item->cell, &item->worldspace }) {
					resolve(*id);
				}
			}
			loadedOwed.push_back(std::move(item));  // one that can't be read keeps its place, for the names
		}
		if (const auto read = std::ranges::count_if(loadedOwed, [](const auto& a_item) { return a_item.has_value(); }); static_cast<std::uint32_t>(read) != n) {
			logs::error("Co-save: {} of {} item(s) for our pack could be read", read, n);
		}
	}

	void WriteCoSave(SKSE::SerializationInterface* a_intf)
	{
		std::lock_guard guard{ stateLock };
		bool whole = false;
		GameThread::Part("Drops: ours kept whole, into a save", [&] { WriteOwed(a_intf, whole); });
		if (record.Empty() && savedOut.empty()) {
			return;  // a world that never had a drop given
		}
		const auto                saved = record.Save();
		std::vector<std::uint8_t> bytes;
		Put(bytes, static_cast<std::uint32_t>(saved.size()));
		bytes.insert(bytes.end(), saved.begin(), saved.end());
		Put(bytes, static_cast<std::uint32_t>(savedOut.size()));
		for (const auto& [id, base] : savedOut) {
			Put(bytes, id);
			Put(bytes, base);
		}
		if (!Write(a_intf, COSAVE_DROPS, COSAVE_DROPS_VERSION, bytes)) {
			logs::warn("Co-save: could not write the dropped items record");
			GameThread::SaveFailed();
			return;
		}
		logs::info("Co-save: dropped items record written ({} bytes, {} cop(ies) named)", saved.size(), savedOut.size());
		savedOut.clear();
		if (whole) {  // else what we took may be on its way back and not in this save: friends go on keeping it
			saves.Written(record.Unsaved(), Clock::now());  // said once the save itself is on the disk (TendSaves)
		}
	}

	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		std::lock_guard guard{ stateLock };
		loadedRecord.reset();
		loadedOut.clear();
		constexpr std::uint32_t MAX_BYTES = 1u << 20;
		constexpr std::uint32_t MAX_OUT = 4096;
		std::uint32_t           size = 0;
		if (a_version != COSAVE_DROPS_VERSION || !Get(a_intf, size) || size > MAX_BYTES || a_length < sizeof(size) + size + sizeof(std::uint32_t)) {
			logs::warn("Co-save: a dropped items record that can't be read (version {}, {} bytes)", a_version, a_length);
			return;
		}
		std::vector<std::uint8_t> bytes(size);
		if (size != 0 && a_intf->ReadRecordData(bytes.data(), size) != size) {
			logs::warn("Co-save: the dropped items record ended early");
			return;
		}
		std::uint32_t out = 0;
		if (!Get(a_intf, out) || out > MAX_OUT || a_length != sizeof(size) + size + sizeof(out) + out * 2 * sizeof(RE::FormID)) {
			logs::warn("Co-save: the dropped items record's copies can't be read");
			return;
		}
		for (std::uint32_t i = 0; i < out; ++i) {
			RE::FormID id = 0;
			RE::FormID base = 0;
			if (!Get(a_intf, id) || !Get(a_intf, base)) {
				// Which of ours is which is told from the list's end (DropRules::Record::HeldBySave): cut short, it says nothing.
				loadedOut.clear();
				logs::warn("Co-save: the dropped items record ended early, after {} of {} copies: this world is taken to hold none of the session's drops", i, out);
				return;
			}
			RE::FormID resolved = 0;
			if (!a_intf->ResolveFormID(base, resolved)) {
				resolved = 0;  // its mod is gone, and the reference with it: no reference has base 0 (Ref), but the places count
			}
			// A reference's own ID is as it was when it was made at run time; a plugin's goes by the load order of now.
			if (RE::FormID now = 0; id != 0 && !DropRules::MayDelete(id)) {
				if (a_intf->ResolveFormID(id, now)) {
					id = now;
				} else {
					resolved = 0;  // its mod is gone
				}
			}
			loadedOut.emplace_back(id, resolved);
		}
		loadedRecord = std::move(bytes);
	}

	void RevertCoSave()
	{
		std::lock_guard guard{ stateLock };
		loadedRecord.reset();
		loadedOut.clear();
		loadedOwed.clear();  // a load that failed after them: the next save's are its own
		loadedNames.clear();
		loadedNamesShort = false;
	}

	namespace
	{
		std::string List()
		{
			const auto player = Player();
			std::string out = std::format("lying={}", lying.Size());
			std::size_t shown = 0;
			// What our crosshair is on (the rig's real Take: the copy in the crosshair, then the pad's a).
			const auto        pick = RE::CrosshairPickData::GetSingleton();
			const auto        aimedAt = pick ? pick->GetActiveTarget().get() : RE::NiPointer<RE::TESObjectREFR>{};
			for (const auto& [id, drop] : lying.All()) {
				if (shown++ == 40) {
					break;
				}
				const auto it = copies.find(id);
				const auto copy = it != copies.end() ? Ref(it->second, CopyBase(it->second, drop)) : nullptr;
				float      distance = -1.0f;
				if (player) {
					(void)SameSpace(drop, distance);
				}
				out += std::format(" | id={} owner={} base={:08X} count={} health={:.2f} ench={:08X} charge={:.0f} poison={:08X} poisonCount={} soul={} made={} named={} copy={} blocked={} aimed={} dist={:.0f} stolenFrom={:08X}",
					id, drop.ownerId, drop.base, drop.count, drop.health, drop.enchantment, drop.charge, drop.poison, drop.poisonCount, drop.soul, MadeWords::Text(drop.made),
					drop.name.empty() ? 0 : 1, copy ? std::format("{:08X}", copy->GetFormID()) : "none", copy && copy->IsActivationBlocked() ? 1 : 0,
					copy && aimedAt.get() == copy ? 1 : 0, distance, Protocol::StolenFrom(drop));
			}
			return out;
		}

		// The extras of a stack of exactly this many that our player has: the inventory's Drop hands them to DropObject. Null:
		// a plain stack, or no one stack of that many.
		RE::ExtraDataList* StackOf(RE::TESBoundObject* a_item, std::uint32_t a_count)
		{
			const auto inventory = Player()->GetInventory([&](RE::TESBoundObject& a_object) { return &a_object == a_item; });
			for (const auto& [object, held] : inventory) {
				if (!held.second || !held.second->extraLists) {
					continue;
				}
				for (const auto list : *held.second->extraLists) {
					if (list && static_cast<std::uint32_t>((std::max<std::int32_t>)(list->GetCount(), 1)) == a_count) {
						return list;
					}
				}
			}
			return nullptr;
		}

		// The stack of at least a_count that keeps a plugin's own reference. Null: none.
		RE::ExtraDataList* KeptStack(RE::TESBoundObject* a_item, std::uint64_t a_count)
		{
			for (const auto& [object, stack] : Player()->GetInventory([&](RE::TESBoundObject& a_object) { return &a_object == a_item; })) {
				if (const auto lists = stack.second ? stack.second->extraLists : nullptr) {
					for (const auto list : *lists) {
						if (list && list->HasType(RE::ExtraDataType::kReferenceHandle) && static_cast<std::int64_t>(a_count) <= list->GetCount()) {
							return list;
						}
					}
				}
			}
			return nullptr;
		}

		std::string DropCommand(const std::vector<std::string_view>& a_words)
		{
			const auto itemId = a_words.size() == 3 ? FormsCommand::ParseHex(a_words[1]) : std::nullopt;
			const auto n = a_words.size() == 3 ? DevLine::Number(a_words[2]) : std::nullopt;
			const auto item = itemId ? RE::TESForm::LookupByID<RE::TESBoundObject>(*itemId) : nullptr;
			const auto player = Player();
			if (!item || !n || *n == 0 || *n > Protocol::MAX_DROP_COUNT || !player) {
				return "error: usage: drops drop <item hex> <count>";
			}
			if (!LocalPlayer::InWorld()) {
				return "error: not in the world";
			}
			const auto have = CountOf(item);
			if (have < static_cast<std::int64_t>(*n)) {
				return std::format("error: our player has {} of {:08X}", have, item->GetFormID());
			}
			logs::info("Drops: the developer channel has our player drop {} x {:08X}", *n, item->GetFormID());
			// A script's DropObject, which is ours here: the event it makes is our player's drop (devDropping when it is
			// sent from inside the call, devDrops when later); any other script's stays an ordinary local item.
			// The one with a reference of its own first (a persistent item's): by its own extra list, which the drop reads the
			// reference from (+22DA70). Never for more than that list counts, as the menu never does.
			const auto kept = KeptStack(item, *n);
			devDropping = true;
			ActionLog::Did("drop from", player);
			// ... else the one stack of exactly this many, with all it carries (whose it was, a temper).
			const auto handle = player->DropObject(item, kept ? kept : StackOf(item, static_cast<std::uint32_t>(*n)), static_cast<std::int32_t>(*n), nullptr, nullptr);
			devDropping = false;
			const auto ref = handle.get();
			if (ref) {
				if (devDrops.size() >= MAX_DEV_DROPS) {
					devDrops.erase(devDrops.begin());
				}
				devDrops.insert(ref->GetFormID());
			}
			return ref ? std::format("dropped ref={:08X}", ref->GetFormID()) : "dropped ref=none";
		}

		std::string TakeCommand(const std::vector<std::string_view>& a_words)
		{
			const auto id = a_words.size() == 2 ? DevLine::Number(a_words[1]) : std::nullopt;
			if (!id || *id == 0 || *id > 0xFFFFFFFF) {
				return "error: usage: drops take <drop id>";
			}
			const auto dropId = static_cast<std::uint32_t>(*id);
			const auto drop = lying.Find(dropId);
			const auto it = copies.find(dropId);
			const auto copy = drop && it != copies.end() ? Ref(it->second, CopyBase(it->second, *drop)) : nullptr;
			const auto player = Player();
			if (!copy || !player || !InWorld(copy)) {
				return "error: no copy of that drop here";
			}
			logs::info("Drops: the developer channel has our player take drop {}", dropId);
			ActionLog::Did("use", copy);
			// As Take on it: the activation is blocked, and the event is our claim.
			copy->ActivateRef(player, 0, nullptr, 0, false);
			return "asked";
		}

		// enchant <item hex> <enchantment hex> <times>: gives our player one of the item with an enchantment of their own, as a table
		// would: what that plugin's one does, so many times as strong. made=<its effects> form=<its ID, this game's own>.
		std::string EnchantCommand(const std::vector<std::string_view>& a_words)
		{
			const auto itemId = a_words.size() == 4 ? FormsCommand::ParseHex(a_words[1]) : std::nullopt;
			const auto fromId = a_words.size() == 4 ? FormsCommand::ParseHex(a_words[2]) : std::nullopt;
			const auto times = a_words.size() == 4 ? DevLine::Number(a_words[3]) : std::nullopt;
			const auto item = itemId ? RE::TESForm::LookupByID<RE::TESBoundObject>(*itemId) : nullptr;
			const auto from = fromId ? RE::TESForm::LookupByID<RE::EnchantmentItem>(*fromId) : nullptr;
			if (!item || !from || !times || *times == 0 || !(item->Is(RE::FormType::Armor) || item->Is(RE::FormType::Weapon))) {
				return "error: usage: drops enchant <weapon or armor hex> <enchantment hex> <times>";
			}
			if (!LocalPlayer::InWorld()) {
				return "error: not in the world";
			}
			std::vector<Protocol::MadePart> parts;
			for (const auto effect : from->effects) {
				if (effect && effect->baseEffect) {
					parts.push_back({ .effect = effect->baseEffect->GetFormID(),
						.magnitude = effect->effectItem.magnitude * static_cast<float>(*times),
						.area = effect->effectItem.area,
						.duration = effect->effectItem.duration });
				}
			}
			const auto made = MadeThings::Make(item, parts);
			const auto list = made ? NewExtras() : nullptr;
			if (!list) {
				return "error: it can't be made";
			}
			constexpr std::uint16_t CHARGE = 1000;
			list->SetEnchantment(made, item->Is(RE::FormType::Armor) ? 0 : CHARGE, false);
			ActionLog::Did("give an item to", Player());
			Player()->AddObjectToContainer(item, list, 1, nullptr);
			return std::format("made={} form={:08X}", MadeWords::Text(MadeThings::PartsOf(made)), made->GetFormID());
		}

		// temper <item> <hundredths>: the one a plugin placed that our player picked up, improved: the health goes onto that stack's own
		// list, as the workbench's improvement puts it (+9228D0, +23EE00, +160630). kept=1: the plugin's reference is still on it.
		std::string TemperCommand(const std::vector<std::string_view>& a_words)
		{
			const auto itemId = a_words.size() == 3 ? FormsCommand::ParseHex(a_words[1]) : std::nullopt;
			const auto hundredths = a_words.size() == 3 ? DevLine::Number(a_words[2]) : std::nullopt;
			const auto item = itemId ? RE::TESForm::LookupByID<RE::TESBoundObject>(*itemId) : nullptr;
			if (!item || !hundredths || *hundredths <= 100 || *hundredths > 1000 || !LocalPlayer::InWorld()) {
				return "error: usage: drops temper <item hex> <hundredths, past 100>";
			}
			const auto list = KeptStack(item, 1);
			if (!list || list->HasType<RE::ExtraHealth>()) {
				return "error: our player has none that a plugin placed and that is not improved yet";
			}
			list->Add(new RE::ExtraHealth(Numbers::Or(static_cast<float>(*hundredths) / 100.0f, 1.0f, "a lane's temper")));
			return std::format("health={:.2f} kept={}", list->GetByType<RE::ExtraHealth>()->health, list->HasType(RE::ExtraDataType::kReferenceHandle) ? 1 : 0);
		}

		// brew <potion | poison> <its effects, as made= says them> <count>: gives our player that many, as the alchemy table would.
		// form=<its ID, this game's own> base=<the plugin's form it is told of by>.
		std::string BrewCommand(const std::vector<std::string_view>& a_words)
		{
			const bool poison = a_words.size() == 4 && a_words[1] == "poison";
			const auto parts = a_words.size() == 4 && (poison || a_words[1] == "potion") ? MadeWords::Read(a_words[2]) : std::nullopt;
			const auto n = a_words.size() == 4 ? DevLine::Number(a_words[3]) : std::nullopt;
			if (!parts || !n || *n == 0 || *n > 100) {
				return "error: usage: drops brew <potion | poison> <effect hex>/<strength>/<area>/<seconds>[+...] <count>";
			}
			if (!LocalPlayer::InWorld()) {
				return "error: not in the world";
			}
			const auto count = static_cast<std::uint32_t>(*n);
			const auto base = MadeThings::BrewBase(poison);
			const auto brew = base ? MadeThings::Brew(base, *parts, count) : nullptr;
			if (!brew) {
				return "error: it can't be made";
			}
			ActionLog::Did("give an item to", Player());
			Player()->AddObjectToContainer(brew, nullptr, static_cast<std::int32_t>(count), nullptr);
			return std::format("made={} form={:08X} base={:08X} name={}", MadeWords::Text(MadeThings::PartsOf(brew)), brew->GetFormID(), base->GetFormID(), brew->GetName());
		}

		std::string CountCommand(const std::vector<std::string_view>& a_words)
		{
			const auto itemId = a_words.size() == 2 ? FormsCommand::ParseHex(a_words[1]) : std::nullopt;
			const auto item = itemId ? RE::TESForm::LookupByID<RE::TESBoundObject>(*itemId) : nullptr;
			if (!item) {
				return "error: usage: drops count <item hex>";
			}
			return std::format("count={}", CountOf(item));
		}

		// menu [open | close | <item hex>]: the inventory menu, for the rig's drop through it with the pad's x, as a player
		// drops. open shows it and close hides it (through the UI's message queue, as the game's own menu keys do); with
		// no word, or an item, what it shows: inventory=<open: 0|1> selected=<the selected entry's item | none>
		// selCount=<its count> entries=<items listed> has=<the item is among them: 0|1>.
		std::string MenuCommand(const std::vector<std::string_view>& a_words)
		{
			constexpr std::string_view USAGE = "error: usage: drops menu [open | close | <item hex>]";
			const auto                 ui = RE::UI::GetSingleton();
			const auto                 uiQueue = RE::UIMessageQueue::GetSingleton();
			if (!ui || !uiQueue) {
				return "error: no UI";
			}
			if (a_words.size() == 2 && a_words[1] == "open") {
				if (!LocalPlayer::InWorld()) {
					return "error: not in the world";
				}
				uiQueue->AddMessage(RE::BSFixedString{ RE::InventoryMenu::MENU_NAME }, RE::UI_MESSAGE_TYPE::kShow, nullptr);
				return "opening";
			}
			if (a_words.size() == 2 && a_words[1] == "close") {
				uiQueue->AddMessage(RE::BSFixedString{ RE::InventoryMenu::MENU_NAME }, RE::UI_MESSAGE_TYPE::kHide, nullptr);
				return "closing";
			}
			std::optional<RE::FormID> want;
			if (a_words.size() == 2) {
				want = FormsCommand::ParseHex(a_words[1]);
				if (!want) {
					return std::string{ USAGE };
				}
			} else if (a_words.size() > 2) {
				return std::string{ USAGE };
			}
			const bool        open = ui->IsMenuOpen(RE::InventoryMenu::MENU_NAME);
			auto              menu = open ? ui->GetMenu<RE::InventoryMenu>() : RE::GPtr<RE::InventoryMenu>{};
			const auto        list = menu ? menu->GetRuntimeData().itemList : nullptr;
			std::string       selected = "none";
			std::uint32_t     selCount = 0;
			bool              has = false;
			std::size_t       entries = 0;
			if (list) {
				entries = list->items.size();
				for (const auto item : list->items) {
					const auto object = item && item->data.objDesc ? item->data.objDesc->GetObject() : nullptr;
					if (want && object && object->GetFormID() == *want) {
						has = true;
					}
				}
				if (const auto pick = list->GetSelectedItem(); pick && pick->data.objDesc && pick->data.objDesc->GetObject()) {
					selected = std::format("{:08X}", pick->data.objDesc->GetObject()->GetFormID());
					RE::StandardItemData* const data = &pick->data;  // a pointer, so clang calls by the vtable: the function is the game's
					selCount = data->GetCount();
				}
			}
			return std::format("inventory={} selected={} selCount={} entries={} has={}", open ? 1 : 0, selected, selCount, entries, has ? 1 : 0);
		}

		// made [<item hex>]: every reference the running game made that it still knows, in whatever cell: created=<all> disabled=<of them>
		// deleted=<of them, not freed yet> highest=<the highest ID in use>; with an item, those of it: of=<item> here=<in the world>
		// out=<disabled or deleted>. Many saves with items of ours lying in the session must leave these where they were.
		std::string MadeCommand(const std::vector<std::string_view>& a_words)
		{
			const auto item = a_words.size() == 2 ? FormsCommand::ParseHex(a_words[1]) : std::nullopt;
			if (a_words.size() > 2 || (a_words.size() == 2 && !item)) {
				return "error: usage: drops made [<item hex>]";
			}
			std::size_t created = 0;
			std::size_t disabled = 0;
			std::size_t deleted = 0;
			std::size_t here = 0;
			std::size_t out = 0;
			RE::FormID  highest = 0;
			{
				const auto [forms, formsLock] = RE::TESForm::GetAllForms();
				const RE::BSReadLockGuard reading{ formsLock };
				if (!forms) {
					return "error: no forms";
				}
				for (const auto& [id, form] : *forms) {
					const auto ref = form && FormIds::IsRuntime(id) ? form->As<RE::TESObjectREFR>() : nullptr;
					if (!ref) {
						continue;
					}
					++created;
					highest = (std::max)(highest, id);
					const bool gone = ref->IsDeleted() || ref->IsMarkedForDeletion();
					disabled += ref->IsDisabled() ? 1 : 0;
					deleted += gone ? 1 : 0;
					const auto base = ref->GetBaseObject();
					if (item && base && base->GetFormID() == *item) {
						++(gone || !InWorld(ref) ? out : here);
					}
				}
			}
			const auto all = std::format("created={} disabled={} deleted={} highest={:08X}", created, disabled, deleted, highest);
			return item ? std::format("{} of={:08X} here={} out={}", all, *item, here, out) : all;
		}

		// ref <hex>: what became of a reference (the rig's check that a dropper's own item left its world in the swap).
		std::string RefCommand(const std::vector<std::string_view>& a_words)
		{
			const auto id = a_words.size() == 2 ? FormsCommand::ParseHex(a_words[1]) : std::nullopt;
			if (!id) {
				return "error: usage: drops ref <ref hex>";
			}
			const auto ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(*id);
			if (!ref) {
				return std::format("ref={:08X} found=0 inworld=0", *id);
			}
			const bool deleted = ref->IsDeleted() || ref->IsMarkedForDeletion();
			return std::format("ref={:08X} found=1 inworld={} disabled={} deleted={} buried={}", *id, !deleted && InWorld(ref) ? 1 : 0, ref->IsDisabled() ? 1 : 0,
				deleted ? 1 : 0, std::ranges::find(graveyard, *id, &Retiring::id) != graveyard.end() ? 1 : 0);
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
			std::string judged;
			for (std::size_t i = 0; i < DropRules::GIVABLE_COUNT; ++i) {
				if (counts.judged[i] != 0) {
					judged += std::format("{}{}:{}", judged.empty() ? "" : ",", DropRules::GivableName(static_cast<DropRules::Givable>(i)), Counted(counts.judged[i]));
				}
			}
			// Which way each drop's reference was found (DropRules::Naming): event, late, call, search, none.
			std::string named;
			for (std::size_t i = 0; i < DropRules::NAMED_BY_COUNT; ++i) {
				if (counts.namedBy[i] != 0) {
					named += std::format("{}{}:{}", named.empty() ? "" : ",", DropRules::NamedByName(static_cast<DropRules::NamedBy>(i)), Counted(counts.namedBy[i]));
				}
			}
			const auto mine = record.ForSession();
			return std::format("installed={} us={} session={} lying={} copies={} pending={} reported={} unconfirmed={} claims={} grants={} graveyard={} returns={} "
							   "made={} taken={} events={} reports={} pickedUp={} refused={} swapped={} kept={} forgotten={} heard={} gone={} placed={} removed={} "
							   "lost={} unplaceable={} claimsSent={} granted={} took={} unsure={} gaveBack={} returned={} swept={} eventsDropped={} judged={} offmain={} "
							   "hooked={} named={} naming={} calls={} callsForgotten={} namingFull={} world={} staleGrants={} inSaves={} keptAtLoad={} away={} cameBack={}",
				installed ? 1 : 0, ourId, book != 0 ? 1 : 0, lying.Size(), copies.size(), pending.size(), reported.Size(), unconfirmed.Size(), claims.Size(),
				grants.size(), graveyard.size(), returns.size(), mine.made.size(), mine.taken.size(), Counted(counts.events), Counted(counts.reports),
				Counted(counts.pickedUp), Counted(counts.refused), Counted(counts.swapped), Counted(counts.kept), Counted(counts.forgotten), Counted(counts.heard),
				Counted(counts.gone), Counted(counts.placed), Counted(counts.removed), Counted(counts.lost), Counted(counts.unplaceable), Counted(counts.claimsSent),
				Counted(counts.granted), Counted(counts.took), Counted(counts.unsure), Counted(counts.gaveBack), Counted(counts.returned), Counted(counts.swept),
				Counted(dropped), judged.empty() ? "-" : judged, Counted(MainThread::OffThread()), hooked ? 1 : 0, named.empty() ? "-" : named, naming.Waiting(),
				naming.Calls(), Counted(naming.Forgotten()), Counted(counts.namingFull), worldNonce, Counted(staleGrants), Counted(counts.inSaves), Counted(counts.keptAtLoad), away.All().size(), Counted(counts.cameBack));
		}
		if (words[0] == "menu") {
			return MenuCommand(words);
		}
		if (words[0] == "list") {
			return List();
		}
		if (words[0] == "drop") {
			return DropCommand(words);
		}
		if (words[0] == "take") {
			return TakeCommand(words);
		}
		if (words[0] == "enchant") {
			return EnchantCommand(words);
		}
		if (words[0] == "temper") {
			return TemperCommand(words);
		}
		if (words[0] == "brew") {
			return BrewCommand(words);
		}
		if (words[0] == "count") {
			return CountCommand(words);
		}
		if (words[0] == "refuse" && words.size() == 2) {
			refuseSpots = words[1] == "on";  // a lane's: no place can be used, so ours go to the pack
			return std::format("refuse={} packed={}", refuseSpots ? 1 : 0, counts.packed);
		}
		if (words[0] == "made") {
			return MadeCommand(words);
		}
		if (words[0] == "ref") {
			return RefCommand(words);
		}
		return "error: usage: drops [list | drop <item hex> <n> | take <drop id> | count <item hex> | enchant <item hex> <enchantment hex> <times> | temper <item hex> <hundredths> | brew <potion|poison> <effects> <n> | ref <ref hex> | refuse on|off | made [<item hex>] | menu [open | close | <item hex>]]";
	}
}
