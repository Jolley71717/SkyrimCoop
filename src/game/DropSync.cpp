#include "game/DropSync.h"

#include "MainThread.h"

#include "DevLine.h"
#include "FormIds.h"
#include "Text.h"
#include "game/DropRules.h"
#include "game/EngineDelete.h"
#include "game/GameThread.h"
#include "game/LocalPlayer.h"
#include "game/Retire.h"
#include "game/WorldObjects.h"
#include "net/FormsCommand.h"

#include <array>
#include <atomic>
#include <iterator>
#include <map>
#include <set>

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
		};
		constexpr std::size_t MAX_PENDING = 64;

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
			DroppedItem                      item;
		};

		// A reference on its way out: disabled first, deleted later (Retire.h).
		struct Retiring
		{
			RE::FormID                       id = 0;
			RE::FormID                       base = 0;
			std::optional<Clock::time_point> disabledAt;
			std::uint64_t                    disabledTick = 0;
		};

		// One of our items going back to our world after a session (its copy, when one lies here), and the session the
		// record says it left our world in: unmade there once it is back (the record is bound to no session by then).
		struct Return
		{
			DroppedItem   item;
			RE::FormID    copy = 0;
			std::uint64_t session = 0;
			bool          saved = false;  // out in a session when the save our player loaded was made: back where it lay, however far
		};

		bool          installed = false;
		std::uint32_t ourId = 0;
		std::uint64_t sessionId = 0;
		bool          recordDue = false;
		// The number of this world: our loads and new games so far, from 1. Our claims carry it, and a grant counts only when
		// it echoes it (DropRules::AnswersClaim).
		std::uint32_t worldNonce = 1;
		std::uint64_t staleGrants = 0;  // grants to us that answered no claim of this world: not picked up

		std::vector<Pending>                   pending;
		DropRules::Naming                      naming;  // which reference each of our drops became
		DropRules::Reports                     reported;
		DropRules::Unconfirmed                 unconfirmed;
		DropRules::Lying                       lying;
		DropRules::Claims                      claims;
		DropRules::Record                      record;
		std::map<std::uint32_t, RE::FormID>    copies;  // drop ID -> our copy
		std::map<std::uint32_t, Grant>         grants;
		std::vector<Retiring>                  graveyard;
		std::vector<Return>                    returns;
		DropRules::Held entrusted;   // our items the loaded save has out in the session we are in, until it says where they are
		DropRules::Held givingBack;  // ours, our take of them given back to the session, until they lie there again
		std::vector<std::vector<std::uint8_t>> outbox;  // from the session's handlers, sent by the next Frame
		Clock::time_point                      nextCopies{};
		constexpr auto                         COPIES_EVERY = std::chrono::milliseconds(250);
		std::mt19937_64                        nonces{ std::random_device{}() };

		// Read from the co-save at a load, taken by AfterLoad.
		std::optional<std::vector<std::uint8_t>>     loadedRecord;
		std::vector<DropRules::KeptItem>               loadedKept;
		std::vector<std::pair<RE::FormID, RE::FormID>> loadedOut;  // copies the save was written without (id, base)
		std::vector<std::pair<RE::FormID, RE::FormID>> savedOut;   // ... the ones the next save is written without

		struct Counts
		{
			std::uint64_t events = 0;      // our drops the sink queued
			std::uint64_t reports = 0;     // reported
			std::uint64_t pickedUp = 0;    // picked up again before they came to rest
			std::uint64_t refused = 0;     // offers refused by the server (ours still)
			std::uint64_t putBack = 0;     // a loaded save's items put back into our world
			std::uint64_t swapped = 0;     // our items taken out of our world for the session's copy
			std::uint64_t kept = 0;        // offers our player had picked up again first
			std::uint64_t forgotten = 0;   // reports never answered
			std::uint64_t heard = 0;       // drops heard lying there
			std::uint64_t gone = 0;        // drops heard gone
			std::uint64_t placed = 0;      // copies placed
			std::uint64_t removed = 0;     // copies removed
			std::uint64_t lost = 0;        // copies that left the world on their own (a cell unloaded)
			std::uint64_t unplaceable = 0; // drops this game lacks a form of
			std::uint64_t claimsSent = 0;
			std::uint64_t granted = 0;
			std::uint64_t took = 0;
			std::uint64_t unsure = 0;      // taken, the count not seen to rise
			std::uint64_t gaveBack = 0;
			std::uint64_t returned = 0;    // our items given back to our world after a session
			std::uint64_t swept = 0;       // copies a load brought back, removed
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
		DroppedItem Describe(RE::TESObjectREFR* a_ref, DropRules::ItemFacts& a_facts)
		{
			DroppedItem item;
			const auto  base = a_ref->GetBaseObject();
			item.base = base ? base->GetFormID() : 0;
			auto& extra = a_ref->extraList;
			const auto count = extra.GetCount();
			item.count = count > 0 ? static_cast<std::uint32_t>(count) : 1;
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
			PlaceOf(a_ref, item.cell, item.worldspace);
			const auto at = a_ref->GetPosition();
			item.x = at.x;
			item.y = at.y;
			item.z = at.z;
			item.angle = a_ref->GetAngleZ();

			a_facts.kind = KindOf(base);
			a_facts.count = item.count;
			a_facts.runtimeBase = FormIds::IsRuntime(item.base);
			a_facts.quest = extra.HasQuestObjectAlias();
			return item;
		}

		// Puts the item's extras on a reference placed for it.
		void Dress(RE::ExtraDataList& extra, const DroppedItem& a_item)
		{
			if (a_item.count > 1) {
				extra.SetCount(static_cast<std::uint16_t>((std::min<std::uint32_t>)(a_item.count, Protocol::MAX_DROP_COUNT)));
			}
			if (a_item.health > 1.0f && !extra.HasType<RE::ExtraHealth>()) {
				extra.Add(new RE::ExtraHealth(a_item.health));
			}
			if (a_item.enchantment != 0) {
				if (const auto ench = RE::TESForm::LookupByID<RE::EnchantmentItem>(a_item.enchantment)) {
					extra.SetEnchantment(ench, a_item.enchantmentMax, false);
					if (a_item.charge >= 0.0f && !extra.HasType<RE::ExtraCharge>()) {
						auto charge = new RE::ExtraCharge();
						charge->charge = a_item.charge;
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

		// Makes a reference just placed the item, and a_owner's, in a way a save keeps: the engine's own drop flags the item's
		// extras (+230E10; without it not even the count is saved), its own setter the owner (+300740).
		void Finish(RE::TESObjectREFR* a_ref, const DroppedItem& a_item, RE::TESForm* a_owner)
		{
			Dress(a_ref->extraList, a_item);
			a_ref->AddChange(RE::TESObjectREFR::ChangeFlags::kItemExtraData);
			a_ref->extraList.SetOwner(a_owner);
			a_ref->AddChange(RE::TESObjectREFR::ChangeFlags::kOwnershipExtra);
		}

		// Places a reference of the item: at its own spot (a_atSpot) or at our player's feet. Null when it can't be. a_back: our
		// own item going back into our world, which is better our player's than lost when whom it was stolen from is gone.
		RE::TESObjectREFR* PlaceItem(const DroppedItem& a_item, bool a_atSpot, bool a_back = false)
		{
			const auto player = Player();
			const auto base = a_item.base != 0 ? RE::TESForm::LookupByID<RE::TESBoundObject>(a_item.base) : nullptr;
			auto       owner = OwnerForm(a_item);
			if (!owner && a_back && player) {
				owner = player->GetActorBase();
			}
			if (!player || !base || !owner) {
				return nullptr;
			}
			NoteThread("a dropped item's copy placed");
			const auto placed = player->PlaceObjectAtMe(base, false);
			const auto ref = placed.get();
			if (!ref) {
				return nullptr;
			}
			Finish(ref, a_item, owner);
			if (a_atSpot) {
				ref->SetPosition(RE::NiPoint3{ a_item.x, a_item.y, a_item.z });
				ref->SetAngle(RE::NiPoint3{ 0.0f, 0.0f, a_item.angle });
			}
			return ref;
		}

		// An item of a loaded save, back where it lay, wherever our player is. The engine makes a reference in a place that is
		// not loaded as well as in one that is, and its PlaceAtMe goes through the same call (TESDataHandler's create reference
		// at location, +1BC1C0, ID 13723; SE +16C210, ID 13625): it is added to the interior cell's own list (+2D6F80), or
		// outside, with no cell loaded there, kept as a persistent one of the worldspace (+3106F0), and drawn when a player
		// comes. False when the place is no more (its plugin is gone).
		bool PlaceWhereItLay(const DroppedItem& a_item)
		{
			const auto data = RE::TESDataHandler::GetSingleton();
			const auto base = a_item.base != 0 ? RE::TESForm::LookupByID<RE::TESBoundObject>(a_item.base) : nullptr;
			const auto cell = a_item.cell != 0 ? RE::TESForm::LookupByID<RE::TESObjectCELL>(a_item.cell) : nullptr;
			const auto world = a_item.cell == 0 && a_item.worldspace != 0 ? RE::TESForm::LookupByID<RE::TESWorldSpace>(a_item.worldspace) : nullptr;
			if (!data || !base || !Player() || (!world && (!cell || !cell->IsInteriorCell()))) {
				return false;
			}
			NoteThread("a saved item put back where it lay");
			const auto placed = data->CreateReferenceAtLocation(base, RE::NiPoint3{ a_item.x, a_item.y, a_item.z }, RE::NiPoint3{ 0.0f, 0.0f, a_item.angle },
				cell, world, nullptr, nullptr, RE::ObjectRefHandle(), false, true);
			const auto ref = placed.get();
			if (!ref) {
				return false;
			}
			const auto owner = OwnerForm(a_item);
			Finish(ref.get(), a_item, owner ? owner : Player()->GetActorBase());  // whom it was stolen from is gone: ReadKept
			return true;
		}

		// ... or, with no such place, into our player's inventory, with a message. False when this game lacks the item.
		bool GiveToPlayer(const DroppedItem& a_item)
		{
			const auto player = Player();
			const auto base = a_item.base != 0 ? RE::TESForm::LookupByID<RE::TESBoundObject>(a_item.base) : nullptr;
			if (!player || !base) {
				return false;
			}
			NoteThread("a saved item given to our player");
			RE::ExtraDataList* extra = nullptr;
			if (a_item.health > 1.0f || a_item.enchantment != 0 || a_item.poison != 0 || a_item.soul != 0 || !a_item.name.empty()) {
				extra = new RE::ExtraDataList();
				Dress(*extra, a_item);
				// Stolen, it is so in the bag too: an inventory item's owner is whom it was stolen from. A clean one has none.
				if (const auto from = Protocol::StolenFrom(a_item) != 0 ? OwnerForm(a_item) : nullptr; from && from != player->GetActorBase()) {
					extra->SetOwner(from);
				}
			}
			player->AddObjectToContainer(base, extra, static_cast<std::int32_t>(a_item.count), nullptr);
			RE::SendHUDMessage::ShowHUDMessage(Text::Format("drops.back", { { "item", a_item.name.empty() ? base->GetName() : a_item.name.c_str() } }).c_str());
			return true;
		}

		// The items a save made now keeps (DropRules::ItemsToKeep).
		std::vector<DropRules::KeptItem> ToKeep()
		{
			std::vector<DropRules::KeptItem> others;
			for (const auto& back : returns) {
				others.push_back({ back.session, back.item });
			}
			for (const auto* held : { &entrusted, &givingBack }) {
				others.insert(others.end(), held->All().begin(), held->All().end());
			}
			return DropRules::ItemsToKeep(record, lying, unconfirmed, ourId, others);
		}

		void Bury(RE::FormID a_id, RE::FormID a_base)
		{
			if (a_id == 0) {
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
			auto       it = std::ranges::find(graveyard, id, &Retiring::id);
			if (it == graveyard.end()) {
				graveyard.push_back({ .id = id, .base = a_base });
				it = std::prev(graveyard.end());
			}
			if (!it->disabledAt) {
				NoteThread("our dropped item disabled for the session's copy");
				a_ref->Disable();
				it->disabledAt = a_now;
				it->disabledTick = GameThread::Ticks();
			}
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
			const auto base = drop ? drop->base : (ref && ref->GetBaseObject() ? ref->GetBaseObject()->GetFormID() : 0);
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
			return base ? base->GetFormID() : 0;
		}

		// The references on their way out: disabled, then deleted (EngineDelete.h) a second and some ticks later.
		void TendGraveyard(Clock::time_point a_now, bool a_saving)
		{
			const auto ticks = GameThread::Ticks();
			for (auto it = graveyard.begin(); it != graveyard.end();) {
				const auto ref = Ref(it->id, it->base);
				if (!ref) {
					it = graveyard.erase(it);
					continue;
				}
				if (!it->disabledAt) {
					NoteThread("a copy disabled");
					ref->Disable();
					it->disabledAt = a_now;
					it->disabledTick = ticks;
					++it;
					continue;
				}
				const Retire::Facts facts{
					.has3D = ref->Is3DLoaded(),
					.sincePlaced = Retire::LOAD_WAIT,
					.sinceDisabled = a_now - *it->disabledAt,
					.ticksSinceDisabled = ticks - it->disabledTick,
				};
				if (Retire::Next(facts) == Retire::Step::kDelete) {
					NoteThread("a copy deleted");
					const RE::NiPointer<RE::TESObjectREFR> held{ ref };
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

		// Our items going back to our world after a session: where they lay (our copy left there, unblocked, or placed
		// again) when our player is near, else at their feet.
		void TendReturns()
		{
			if (returns.empty() || !LocalPlayer::InWorld()) {
				return;
			}
			for (auto& back : std::exchange(returns, {})) {
				if (const auto copy = Ref(back.copy, back.item.base); copy && InWorld(copy)) {
					NoteThread("a copy made our own again");
					copy->SetActivationBlocked(false);
				} else if (back.saved) {
					if (!PlaceWhereItLay(back.item) && !GiveToPlayer(back.item)) {
						logs::warn("Drops: an item of ours ({:08X} x {}) this save has out in a session could not be put back (this game lacks it)", back.item.base,
							back.item.count);
						continue;
					}
					++counts.putBack;
					logs::info("Drops: {} x {:08X}, out in a session when this save was made, put back into our world", back.item.count, back.item.base);
				} else {
					float      distance = 0;
					const bool nearby = SameSpace(back.item, distance) && distance <= DropRules::PLACE_WITHIN;
					if (!PlaceItem(back.item, nearby, true)) {
						logs::warn("Drops: an item of ours ({:08X} x {}) could not be given back to our world after the session (this game lacks it)", back.item.base,
							back.item.count);
						continue;
					}
				}
				// Back in our world: the session it left our world in no longer has it out (a rejoin, or a save made now
				// and loaded later in that session, sends this entry). One that could not be given back stays out.
				record.Unmade(back.session, back.item.nonce);
				++counts.returned;
			}
		}

		void Send(std::vector<std::uint8_t> a_packet)
		{
			outbox.push_back(std::move(a_packet));
		}

		void Claim(std::uint32_t a_dropId, Protocol::DropClaim a_op)
		{
			Send(Protocol::Encode(Protocol::ClaimDrop{ a_dropId, a_op, a_op == Protocol::DropClaim::kTake ? worldNonce : 0 }));
		}

		// A take of ours we can't finish goes back to the session: one of our own drops is in neither until the server says it
		// lies there again.
		void GiveBack(const DroppedItem& a_item)
		{
			Claim(a_item.dropId, Protocol::DropClaim::kGiveBack);
			++counts.gaveBack;
			if (a_item.ownerId == ourId && record.HasMade(a_item.nonce)) {
				givingBack.Add({ record.Current(), a_item });
			}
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
				facts.created = FormIds::IsRuntime(event.ref);
				const bool dev = event.ref != 0 && devDrops.erase(event.ref) != 0;
				facts.scripted = !event.byPlayer && !dev;
				if (ref) {
					(void)Describe(ref, facts);
				}
				const auto why = DropRules::Judge(facts);
				++counts.judged[static_cast<std::size_t>(why)];
				if (why != DropRules::Givable::kYes || pending.size() >= MAX_PENDING) {
					continue;
				}
				pending.push_back({ .ref = event.ref, .base = event.base, .dropped = a_now, .moved = a_now, .last = ref->GetPosition() });
			}
			for (auto it = pending.begin(); it != pending.end();) {
				const auto ref = Ref(it->ref, it->base);
				if (!ref || !InWorld(ref)) {
					++counts.pickedUp;
					it = pending.erase(it);
					continue;
				}
				const auto at = ref->GetPosition();
				if (at.GetDistance(it->last) > DropRules::STILL_UNITS) {
					it->last = at;
					it->moved = a_now;
				}
				if (!DropRules::Settled(a_now - it->dropped, a_now - it->moved)) {
					++it;
					continue;
				}
				DropRules::ItemFacts facts;
				auto                 item = Describe(ref, facts);
				facts.named = true;
				facts.created = FormIds::IsRuntime(it->ref);
				// Judged again as it is now: something may have changed it since it fell (its owner, a quest).
				if (const auto why = DropRules::Judge(facts); why != DropRules::Givable::kYes) {
					++counts.judged[static_cast<std::size_t>(why)];
					it = pending.erase(it);
					continue;
				}
				std::uint64_t nonce = 0;
				while (nonce == 0 || reported.Contains(nonce)) {
					nonce = nonces();
				}
				item.nonce = nonce;
				if (reported.Sent(it->ref, item, a_now)) {
					Send(Protocol::Encode(item, Protocol::MessageType::kReportDrop));
					++counts.reports;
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

		void Pick(RE::TESObjectREFR* a_copy, std::uint32_t a_count)
		{
			NoteThread("a granted copy picked up");
			a_copy->SetActivationBlocked(false);
			a_copy->ActivateRef(Player(), 0, nullptr, static_cast<std::int32_t>(a_count), true);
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
					++counts.took;
					copies.erase(dropId);
					break;
				case DropRules::TakeState::kGiveBack:
					logs::warn("Drops: drop {} could not be picked up in {} tries; given back to the session", dropId, grant.tries);
					if (copy) {
						Bury(grant.copy, grant.base);
					}
					copies.erase(dropId);
					GiveBack(grant.item);
					break;
				}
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
				if (const auto copy = Ref(it->second, drop->base); !copy || !InWorld(copy)) {
					++counts.lost;  // its cell unloaded with it, or something took it out: placed again when wanted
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
				const bool placeable = drop.base != 0 && RE::TESForm::LookupByID<RE::TESBoundObject>(drop.base) && OwnerForm(drop) && (drop.cell != 0 || drop.worldspace != 0);
				float      distance = -1.0f;
				const bool same = SameSpace(drop, distance);
				switch (DropRules::Want(placeable, same, distance, placed)) {
				case DropRules::CopyWant::kKeep:
					break;
				case DropRules::CopyWant::kPlace:
					if (const auto ref = PlaceItem(drop, true)) {
						ref->SetActivationBlocked(true);
						copies[id] = ref->GetFormID();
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
			lying.Clear();
			claims.Clear();
			grants.clear();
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
			// The reference each of our player's drop calls made: the container event names none on SE 1.7.104.
			REL::Relocation<std::uintptr_t> vtable{ RE::VTABLE_PlayerCharacter[0] };
			RemoveItemHook::Original = vtable.write_vfunc(0x56, RemoveItemHook::Thunk);
			DropObjectHook::Original = vtable.write_vfunc(0xCB, DropObjectHook::Thunk);
			hooked = true;
			logs::info("Drops: reading the reference our player's drop calls make (RemoveItem, DropObject)");
		}
		return true;
	}

	void Welcomed(std::uint32_t a_playerId, std::uint64_t a_sessionId)
	{
		std::lock_guard guard{ stateLock };
		ourId = a_playerId;
		sessionId = a_sessionId;
		ForgetSession();
		record.Bind(a_sessionId);
		naming.Clear();
		recordDue = true;  // sent from the world: the server answers it with what lies there
		{
			std::lock_guard queueGuard{ queueLock };
			dropQueue.clear();  // dropped before we were in: ordinary items
			callQueue.clear();
			activateQueue.clear();
		}
	}

	void Frame(const SendFn& a_send)
	{
		std::vector<std::vector<std::uint8_t>> packets;
		{
			std::lock_guard guard{ stateLock };
			const auto      now = Clock::now();
			if (LocalPlayer::InWorld()) {
				// Not while items of ours are still going back to our world (Idle gives them back first): the record would
				// say they are out, and the server would lay them down again.
				if (recordDue && returns.empty()) {
					recordDue = false;
					const auto mine = record.ForSession();
					logs::info("Drops: told the session what this world holds of its drops ({} of ours out, {} taken in)", mine.made.size(), mine.taken.size());
					Send(Protocol::Encode(mine));
					entrusted.Told(now);
				}
				if (const auto gone = entrusted.Settle(now); !gone.empty()) {
					logs::info("Drops: {} item(s) of ours this save has out in the session lie there no more: taken since, or the server forgot them", gone.size());
				}
				TendPending(now);
				if (!recordDue) {
					TendClaims(now);  // after the record: the server knows what this world holds before a claim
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
		TendGraveyard(Clock::now(), false);
		TendReturns();  // before a new welcome's record goes: it says these are back
	}

	void Placed(const Protocol::DroppedItem& a_drop)
	{
		std::lock_guard guard{ stateLock };
		const auto      mine = a_drop.ownerId == ourId && ourId != 0 ? reported.Find(a_drop.nonce) : nullptr;
		const bool      waiting = mine != nullptr;
		const RE::FormID   ourBase = waiting ? mine->item.base : 0;
		RE::TESObjectREFR* ours = waiting ? Ref(mine->ref, ourBase) : nullptr;
		// What lies there now may be another drop, under the ID of ours picked up since (DropRules::Reports).
		std::optional<DroppedItem> there;
		if (ours && InWorld(ours)) {
			DropRules::ItemFacts facts;
			there = Describe(ours, facts);
		}
		switch (DropRules::HearPlaced(a_drop.dropId, waiting, waiting, waiting && DropRules::Reports::StillThere(*mine, there))) {
		case DropRules::Offer::kRefused:
			if (waiting) {
				++counts.refused;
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
			BuryNow(ours, ourBase, Clock::now());
			record.Made(a_drop.nonce);
			Claim(a_drop.dropId, Protocol::DropClaim::kPlaced);
			++counts.swapped;
			lying.Placed(a_drop);  // our copy of it, in its place, from the next look
			nextCopies = {};
			return;
		case DropRules::Offer::kLies:
			++counts.heard;
			unconfirmed.Heard(a_drop.dropId);
			lying.Placed(a_drop);
			entrusted.Heard(a_drop.dropId);
			givingBack.Heard(a_drop.dropId);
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
		entrusted.Gone(a_gone.dropId, a_gone.takerId, ourId);
		givingBack.Gone(a_gone.dropId, a_gone.takerId, ourId);
		const auto drop = lying.Find(a_gone.dropId);
		if (heard.toUs && drop && !grants.contains(a_gone.dropId) && !DropRules::AnswersClaim(heard)) {
			// Granted to us, but for no claim of this world (one made before a load, or the record's reconcile): not
			// picked up, not given back; our copy goes, and the record this world sent settles it.
			++staleGrants;
			logs::info("Drops: drop {} granted to us for no claim of this world (nonce {}, ours {}): not picked up ({} so far)", a_gone.dropId, a_gone.nonce, worldNonce, staleGrants);
		}
		if (heard.toUs && drop && !grants.contains(a_gone.dropId) && DropRules::AnswersClaim(heard)) {
			++counts.granted;
			const auto it = copies.find(a_gone.dropId);
			const auto copy = it != copies.end() ? Ref(it->second, drop->base) : nullptr;
			if (!copy || !InWorld(copy)) {
				// Granted, but our copy is gone (our player walked off, a load): it lies there again for anyone.
				GiveBack(*drop);
				RemoveCopy(a_gone.dropId);
				lying.Gone(a_gone.dropId);
				return;
			}
			const auto base = RE::TESForm::LookupByID<RE::TESBoundObject>(drop->base);
			grants[a_gone.dropId] = { .copy = copy->GetFormID(), .base = drop->base, .count = drop->count, .before = CountOf(base), .tries = 1, .lastTry = Clock::now(), .item = *drop };
			Pick(copy, drop->count);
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
			entrusted.Heard(drop.dropId);
			givingBack.Heard(drop.dropId);
		}
		if (a_list.last) {
			for (const auto id : lying.EndList()) {
				if (!grants.contains(id)) {
					RemoveCopy(id);
				}
			}
			logs::info("Drops: {} item(s) lie in the session", lying.Size());
			nextCopies = {};
			entrusted.Listed();
		}
	}

	void BeforeSave()
	{
		std::lock_guard guard{ stateLock };
		savedOut.clear();
		std::size_t taken = 0;
		// A lent item dropped by hand and not taken out of the world yet goes now (TendPending: buried, and named below with the rest):
		// the save would keep a copy of what the friend still has.
		bool lentQueued = false;
		{
			std::lock_guard queueGuard{ queueLock };
			lentQueued = std::ranges::any_of(dropQueue, [](const DropEvent& a_event) { return a_event.lent != 0; });
		}
		if (naming.SaveHoldsLent(lentQueued)) {
			TendPending(Clock::now(), true);
		}
		// Our takes not finished yet are finished now (DropRules::JudgeTakeAtSave): a grant left to the next frame had
		// the save hold the item (picked up, or the copy lying unblocked) with a record lacking the take, so a load of it
		// laid the item down in the session again while the save still had it. The pick-up is the engine's activation
		// of the copy (TESObjectREFR::ActivateRef, +2F11B0, ID 19796): the copy is out of the world once it is done.
		for (auto it = grants.begin(); it != grants.end();) {
			const auto dropId = it->first;
			const auto grant = it->second;
			const auto copy = Ref(grant.copy, grant.base);
			const bool inWorld = copy && InWorld(copy);
			if (DropRules::JudgeTakeAtSave({ .copyInWorld = inWorld }) == DropRules::SaveTake::kTook) {
				record.Took(dropId);
				++counts.took;
				logs::info("Save: drop {} picked up as the save is made; recorded taken", dropId);
			} else {
				Bury(grant.copy, grant.base);
				GiveBack(grant.item);
				logs::info("Save: drop {} still lay there as the save is made; taken out for the save and given back to the session", dropId);
			}
			copies.erase(dropId);
			it = grants.erase(it);
		}
		// A copy on its way to be our own again (we left, and no tick in the world came yet) is a copy still: the save keeps the
		// item (ToKeep), and it is placed anew after.
		for (auto& back : returns) {
			if (Ref(back.copy, back.item.base)) {
				Bury(back.copy, back.item.base);
				++taken;
			}
			back.copy = 0;
		}
		for (auto it = copies.begin(); it != copies.end();) {
			if (const auto base = BaseOf(it->second); base != 0) {
				Bury(it->second, base);
				++taken;
			}
			it = copies.erase(it);
		}
		// Each is disabled now, so none is in the world the save is made of; deleted later (Retire.h), and named in the
		// co-save so a load of this save removes any it kept.
		TendGraveyard(Clock::now(), true);
		for (const auto& out : graveyard) {
			savedOut.emplace_back(out.id, out.base);
		}
		if (taken > 0) {
			logs::info("Save: {} dropped item cop(ies) taken out of the world before the save; placed again after", taken);
		}
	}

	void AfterLoad()
	{
		std::lock_guard guard{ stateLock };
		// The world before the load is gone, its references with it: none of ours is touched again.
		copies.clear();
		graveyard.clear();
		grants.clear();  // the record decides: a take the save lacks lies there again
		claims.Clear();
		++worldNonce;  // a world of its own: a grant of a claim made before it is not ours
		if (worldNonce == 0) {
			worldNonce = 1;
		}
		pending.clear();
		reported.Clear();
		unconfirmed.Clear();
		returns.clear();
		entrusted.Clear();
		givingBack.Clear();
		devDrops.clear();
		naming.Clear();
		{
			std::lock_guard queueGuard{ queueLock };
			dropQueue.clear();
			callQueue.clear();
			activateQueue.clear();
		}
		for (const auto& [id, base] : loadedOut) {
			if (const auto ref = Ref(id, base); ref && FormIds::IsRuntime(id)) {
				Bury(id, base);
				++counts.swept;
			}
		}
		if (!loadedOut.empty()) {
			logs::info("Load: the save named {} dropped item cop(ies) taken out for it", loadedOut.size());
		}
		loadedOut.clear();
		if (loadedRecord && record.Load(*loadedRecord)) {
			logs::info("Load: this save's record of dropped items holds {} session(s)", record.Sessions());
		} else {
			if (loadedRecord) {
				logs::warn("Load: a dropped items record that can't be read; this world is taken to hold none of the session's drops");
			}
			record.Clear();
		}
		loadedRecord.reset();
		// The items of ours the save has out in a session: that session's to settle when we are in it, else back into our world
		// (TendReturns, before the record is sent).
		auto settled = DropRules::SettleLoaded(std::exchange(loadedKept, {}), ourId != 0 ? sessionId : 0);
		if (!settled.toWorld.empty() || !settled.toSession.empty()) {
			logs::info("Load: this save has {} item(s) of ours out in a session: {} go back into our world, {} are this session's", settled.toWorld.size() + settled.toSession.size(),
				settled.toWorld.size(), settled.toSession.size());
		}
		for (auto& kept : settled.toWorld) {
			returns.push_back({ .item = std::move(kept.item), .copy = 0, .session = kept.session, .saved = true });
		}
		for (auto& kept : settled.toSession) {
			entrusted.Add(std::move(kept));
		}
		if (ourId != 0) {
			record.Bind(sessionId);
			recordDue = true;
		}
	}

	void NewGame()
	{
		{
			std::lock_guard guard{ stateLock };
			loadedRecord.reset();
			loadedKept.clear();
			loadedOut.clear();
		}
		AfterLoad();
	}

	void Clear()
	{
		std::lock_guard guard{ stateLock };
		// Ours lying there, and ours the server had not confirmed: back to our world (the server withdrew them as we left),
		// each unmade in this session's entry once it is back (TendReturns, after the record is bound to none).
		const auto              left = record.Current();
		std::set<std::uint32_t> back;
		std::set<std::uint64_t> going;
		for (const auto& drop : lying.OwnedBy(ourId)) {
			const auto it = copies.find(drop.dropId);
			returns.push_back({ drop, it != copies.end() ? it->second : 0, left });
			back.insert(drop.dropId);
		}
		for (const auto& drop : unconfirmed.TakeAll()) {
			if (back.insert(drop.dropId).second) {
				const auto it = copies.find(drop.dropId);
				returns.push_back({ drop, it != copies.end() ? it->second : 0, left });
			}
		}
		// Those the session had not answered for yet: of the save our player loaded, and takes given back.
		for (const auto& ret : returns) {
			going.insert(ret.item.nonce);
		}
		for (auto* held : { &entrusted, &givingBack }) {
			for (auto& kept : held->TakeAll()) {
				if (going.insert(kept.item.nonce).second) {
					returns.push_back({ .item = std::move(kept.item), .copy = 0, .session = kept.session, .saved = true });
				}
			}
			held->Clear();
		}
		for (const auto id : back) {
			copies.erase(id);  // kept for the give-back, not removed
		}
		// A take not finished: its copy goes with the others (ForgetSession).
		ForgetSession();
		pending.clear();
		reported.Clear();
		outbox.clear();
		recordDue = false;
		ourId = 0;
		sessionId = 0;
		record.Bind(0);
		if (!returns.empty()) {
			logs::info("Drops: {} item(s) of ours go back to our world as we leave the session", returns.size());
		}
	}

	namespace
	{
		template <class T>
		void Put(SKSE::SerializationInterface* a_intf, const T& a_value)
		{
			a_intf->WriteRecordData(&a_value, sizeof(T));
		}
		template <class T>
		bool Get(SKSE::SerializationInterface* a_intf, T& a_value)
		{
			return a_intf->ReadRecordData(&a_value, sizeof(T)) == sizeof(T);
		}
	}

	void WriteCoSave(SKSE::SerializationInterface* a_intf)
	{
		std::lock_guard guard{ stateLock };
		// Our items out in a session, in a record of their own: 0.3.0 reads the one below as before and skips this.
		if (const auto kept = ToKeep(); !kept.empty()) {
			const auto bytes = DropRules::SaveKept(kept);
			if (a_intf->OpenRecord(COSAVE_KEPT, COSAVE_KEPT_VERSION) && a_intf->WriteRecordData(bytes.data(), static_cast<std::uint32_t>(bytes.size()))) {
				logs::info("Co-save: {} item(s) of ours out in a session kept ({} bytes)", kept.size(), bytes.size());
			} else {
				logs::warn("Co-save: could not write our {} item(s) out in a session", kept.size());
			}
		}
		if (record.Empty() && savedOut.empty()) {
			return;  // a world that never had a drop given
		}
		if (!a_intf->OpenRecord(COSAVE_DROPS, COSAVE_DROPS_VERSION)) {
			logs::warn("Co-save: could not open the dropped items record");
			return;
		}
		const auto bytes = record.Save();
		Put(a_intf, static_cast<std::uint32_t>(bytes.size()));
		a_intf->WriteRecordData(bytes.data(), static_cast<std::uint32_t>(bytes.size()));
		Put(a_intf, static_cast<std::uint32_t>(savedOut.size()));
		for (const auto& [id, base] : savedOut) {
			Put(a_intf, id);
			Put(a_intf, base);
		}
		logs::info("Co-save: dropped items record written ({} bytes, {} cop(ies) named)", bytes.size(), savedOut.size());
		savedOut.clear();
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
				break;
			}
			RE::FormID resolved = 0;
			if (a_intf->ResolveFormID(base, resolved)) {
				loadedOut.emplace_back(id, resolved);  // the copy's own ID is a runtime one: as it was
			}
		}
		loadedRecord = std::move(bytes);
	}

	void ReadKept(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		std::lock_guard guard{ stateLock };
		loadedKept.clear();
		constexpr std::uint32_t   MAX_BYTES = 1u << 20;
		std::vector<std::uint8_t> bytes(a_version == COSAVE_KEPT_VERSION && a_length <= MAX_BYTES ? a_length : 0);
		auto read = !bytes.empty() && a_intf->ReadRecordData(bytes.data(), a_length) == a_length ? DropRules::LoadKept(bytes) : std::nullopt;
		if (!read) {
			logs::warn("Co-save: our items out in a session can't be read (version {}, {} bytes)", a_version, a_length);
			return;
		}
		for (auto& kept : *read) {
			auto& item = kept.item;
			// The load order may have changed since. 0: its plugin is gone.
			const auto now = [&](RE::FormID a_saved) {
				RE::FormID id = 0;
				return a_saved != 0 && a_intf->ResolveFormID(a_saved, id) ? id : 0;
			};
			const auto was = item.base;
			item.base = now(was);
			if (item.base == 0 || !RE::TESForm::LookupByID<RE::TESBoundObject>(item.base)) {
				logs::warn("Co-save: {} x {:08X} of ours, out in a session when this save was made, is left out: its plugin is gone", item.count, was);
				continue;
			}
			item.enchantment = now(item.enchantment);
			// Also whom it was stolen from (Protocol::StolenFrom): gone, the item is our player's own, better clean
			// than lost.
			item.poison = now(item.poison);
			item.poisonCount = item.poison != 0 ? item.poisonCount : 0;
			item.cell = now(item.cell);
			item.worldspace = now(item.worldspace);
			loadedKept.push_back(std::move(kept));
		}
	}

	void RevertCoSave()
	{
		std::lock_guard guard{ stateLock };
		loadedRecord.reset();
		loadedKept.clear();
		loadedOut.clear();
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
				const auto copy = it != copies.end() ? Ref(it->second, drop.base) : nullptr;
				float      distance = -1.0f;
				if (player) {
					(void)SameSpace(drop, distance);
				}
				out += std::format(" | id={} owner={} base={:08X} count={} health={:.2f} ench={:08X} charge={:.0f} poison={:08X} poisonCount={} soul={} named={} copy={} blocked={} aimed={} dist={:.0f} stolenFrom={:08X}",
					id, drop.ownerId, drop.base, drop.count, drop.health, drop.enchantment, drop.charge, drop.poison, drop.poisonCount, drop.soul,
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
			devDropping = true;
			const auto handle = player->DropObject(item, StackOf(item, static_cast<std::uint32_t>(*n)), static_cast<std::int32_t>(*n), nullptr, nullptr);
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

		// What a loaded save does with an item whose place is no more.
		std::string BackCommand(const std::vector<std::string_view>& a_words)
		{
			const auto  itemId = a_words.size() == 4 ? FormsCommand::ParseHex(a_words[1]) : std::nullopt;
			const auto  n = a_words.size() == 4 ? DevLine::Number(a_words[2]) : std::nullopt;
			const auto  from = a_words.size() == 4 ? FormsCommand::ParseHex(a_words[3]) : std::nullopt;
			DroppedItem item;
			if (!itemId || !n || *n == 0 || *n > Protocol::MAX_DROP_COUNT || !from || !LocalPlayer::InWorld()) {
				return "error: usage: drops back <item hex> <count> <stolen from hex, or 0>, in the world";
			}
			item.base = *itemId;
			item.count = static_cast<std::uint32_t>(*n);
			item.poison = *from;  // Protocol::StolenFrom
			return GiveToPlayer(item) ? "given" : "error: this game lacks it";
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
			const auto copy = drop && it != copies.end() ? Ref(it->second, drop->base) : nullptr;
			const auto player = Player();
			if (!copy || !player || !InWorld(copy)) {
				return "error: no copy of that drop here";
			}
			logs::info("Drops: the developer channel has our player take drop {}", dropId);
			// As Take on it: the activation is blocked, and the event is our claim.
			copy->ActivateRef(player, 0, nullptr, 0, false);
			return "asked";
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
					selCount = pick->data.GetCount();
				}
			}
			return std::format("inventory={} selected={} selCount={} entries={} has={}", open ? 1 : 0, selected, selCount, entries, has ? 1 : 0);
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
			return std::format("installed={} us={} session={} lying={} copies={} pending={} reported={} unconfirmed={} claims={} grants={} graveyard={} returns={} entrusted={} putBack={} "
							   "made={} taken={} events={} reports={} pickedUp={} refused={} swapped={} kept={} forgotten={} heard={} gone={} placed={} removed={} "
							   "lost={} unplaceable={} claimsSent={} granted={} took={} unsure={} gaveBack={} returned={} swept={} eventsDropped={} judged={} offmain={} "
							   "hooked={} named={} naming={} calls={} callsForgotten={} namingFull={} world={} staleGrants={}",
				installed ? 1 : 0, ourId, sessionId != 0 ? 1 : 0, lying.Size(), copies.size(), pending.size(), reported.Size(), unconfirmed.Size(), claims.Size(),
				grants.size(), graveyard.size(), returns.size(), entrusted.All().size(), Counted(counts.putBack), mine.made.size(), mine.taken.size(), Counted(counts.events), Counted(counts.reports),
				Counted(counts.pickedUp), Counted(counts.refused), Counted(counts.swapped), Counted(counts.kept), Counted(counts.forgotten), Counted(counts.heard),
				Counted(counts.gone), Counted(counts.placed), Counted(counts.removed), Counted(counts.lost), Counted(counts.unplaceable), Counted(counts.claimsSent),
				Counted(counts.granted), Counted(counts.took), Counted(counts.unsure), Counted(counts.gaveBack), Counted(counts.returned), Counted(counts.swept),
				Counted(dropped), judged.empty() ? "-" : judged, Counted(MainThread::OffThread()), hooked ? 1 : 0, named.empty() ? "-" : named, naming.Waiting(),
				naming.Calls(), Counted(naming.Forgotten()), Counted(counts.namingFull), worldNonce, Counted(staleGrants));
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
		if (words[0] == "back") {
			return BackCommand(words);
		}
		if (words[0] == "take") {
			return TakeCommand(words);
		}
		if (words[0] == "count") {
			return CountCommand(words);
		}
		if (words[0] == "ref") {
			return RefCommand(words);
		}
		return "error: usage: drops [list | drop <item hex> <n> | back <item hex> <n> <from hex> | take <drop id> | count <item hex> | ref <ref hex> | menu [open | close | <item hex>]]";
	}
}
