#include "game/HouseChests.h"

#include "ActionLog.h"
#include "FormIds.h"
#include "Text.h"
#include "game/GameThread.h"
#include "game/HouseRules.h"
#include "game/Houses.h"
#include "game/LocalPlayer.h"
#include "game/LootSync.h"
#include "game/MarkedThings.h"

#include <format>
#include <mutex>
#include <vector>

namespace HouseChests
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		using LootEntry = Protocol::LootEntry;
		using HouseRules::Kind;
		using HouseRules::Stack;

		constexpr RE::FormID  PLAYER_REF = 0x14;
		constexpr auto        LOOK_EVERY = std::chrono::seconds(1);
		constexpr auto        SAY_AGAIN = std::chrono::seconds(30);  // the server may not have known the house for ours yet
		constexpr auto        READ_EVERY = std::chrono::seconds(5);  // an open house's chests, for what is gone from them
		constexpr std::size_t MAX_MOVED = 2048;
		constexpr std::size_t MAX_OWED = 1024;

		// What one side owes the other: a thing to our player that the book has no room for, or a refused take to its chest.
		struct Owed
		{
			RE::FormID chest = 0;
			Stack      stack;
		};

		HouseRules::PutBook   book;
		HouseRules::PutBook   lent;  // what our player made and put in others' houses, and the session was told of: in every game
		std::map<std::pair<RE::FormID, std::uint64_t>, std::uint32_t> lentTaken;  // by chest and Protocol::MarkKey: what our player took out of `lent`, till the session answers

		// A take of ours is answered: how many of it were out of `lent`, which are no longer looked for.
		std::uint32_t TakeAnswered(const LootEntry& a_move)
		{
			const auto it = a_move.kind == LootEntry::kTake && !a_move.marks.Plain() ? lentTaken.find({ a_move.holderId, Protocol::MarkKey(a_move.marks) }) : lentTaken.end();
			if (it == lentTaken.end()) {
				return 0;
			}
			const auto ours = (std::min)(it->second, a_move.count);
			if ((it->second -= ours) == 0) {
				lentTaken.erase(it);
			}
			return ours;
		}

		std::set<std::uint32_t> lentTags;  // the tags in `doubts` that are of such things
		HouseRules::HandWatch watch;
		bool                  touched = false;       // a move at the chest watched is not settled yet
		bool                  openedClosed = false;  // the menu came up on a chest of a house closed already: a script's doing, or a quest needs it
		bool                  openedHeld = false;    // ... a quest does
		bool                  shutAsked = false;     // it closed since, and its menu is told to go
		std::vector<Owed>     toPlayer;
		std::vector<Owed>     toChest;
		std::set<RE::FormID>  unplacedSaid;
		RE::FormID            lastOpened = 0;  // the container our player's menu was up on last, in this world: what Last is about
		bool                  fullSaid = false;
		Clock::time_point     nextLook{};
		Clock::time_point     nextRead{};

		HouseRules::Doubts    doubts;
		std::map<RE::FormID, Clock::time_point> cellsSaid;  // when the server was last told of a cell's chests, on this connection
		Clock::time_point     nextNews{};

		std::mutex            pressLock;
		HouseRules::LastPress lastPress;  // under pressLock

		std::atomic<bool> remembers{ false };  // the book holds something: moves from chest to chest matter
		thread_local bool givingBack = false;

		struct Move
		{
			RE::FormID    from = 0;
			RE::FormID    to = 0;
			RE::FormID    item = 0;
			std::uint32_t count = 0;
		};
		std::mutex        movedLock;
		std::vector<Move> moved;  // under movedLock

		struct Counts
		{
			std::uint64_t shut = 0;     // menus shut as the right went
			std::uint64_t remembered = 0;
			std::uint64_t handedBack = 0;
			std::uint64_t putBack = 0;
		};
		Counts                     counts;
		std::atomic<std::uint64_t> refusedPresses{ 0 };  // on whichever thread activates

		RE::TESObjectREFR* Chest(RE::FormID a_id)
		{
			const auto ref = a_id != 0 ? RE::TESForm::LookupByID<RE::TESObjectREFR>(a_id) : nullptr;
			const auto base = ref ? ref->GetBaseObject() : nullptr;
			return base && base->Is(RE::FormType::Container) ? ref : nullptr;
		}

		// The house a chest is in, 0 for one a game made as it ran (no other has it) and for anything but a container.
		RE::FormID HouseOf(RE::FormID a_chest)
		{
			return FormIds::IsRuntime(a_chest) ? 0 : Houses::Of(Chest(a_chest));
		}

		// Whose rule is asked there (Houses::Space). All here ask this one, so one that no rule is to be for is left out here, and nowhere else.
		RE::FormID SpaceOf(RE::FormID a_chest)
		{
			const auto chest = FormIds::IsRuntime(a_chest) ? nullptr : Chest(a_chest);
			return chest ? Houses::Space(a_chest, chest) : 0;
		}

		// Whether what our player puts there is to be remembered: a container that may close to them (HouseRules::Placed), and none in
		// their own house. One they claim elsewhere is: they may give it up, and another may claim it then.
		bool Remembering(RE::FormID a_chest)
		{
			const auto house = HouseOf(a_chest);
			return HouseRules::Placed({ .container = Chest(a_chest) != nullptr, .runtime = FormIds::IsRuntime(a_chest), .house = house != 0, .keepsOwn = house == 0 && LootSync::KeepsOwnThings(a_chest) }) &&
			       !Houses::Ours(house);
		}

		// Whether a menu there is watched, for what our player's hand moves that no event names whole (HandWatch): our own house's too.
		bool Watches(RE::FormID a_chest) { return HouseOf(a_chest) != 0 || Remembering(a_chest); }

		// Something a quest holds lies in our game's copy, which no session shares: read off what the container has, nothing rolled for it.
		bool HoldsQuestThing(RE::FormID a_chest)
		{
			const auto chest = Chest(a_chest);
			const auto extra = chest ? chest->extraList.GetByType<RE::ExtraContainerChanges>() : nullptr;
			if (!extra || !extra->changes || !extra->changes->entryList) {
				return false;
			}
			for (const auto entry : *extra->changes->entryList) {
				if (entry && entry->IsQuestObject()) {
					return true;
				}
			}
			return false;
		}

		// Whether a chest closed to our player is open all the same: a quest needs it, or, at one another player claimed, has a thing
		// of it in there. (A house had its owner before; a claim comes on a container that anybody's quest may have used.)
		bool NeededOpen(RE::FormID a_chest)
		{
			return Houses::Held(a_chest) || (SpaceOf(a_chest) == a_chest && HoldsQuestThing(a_chest));
		}

		// Whether a chest is closed to our player, and whose it is. One a quest needs is open, but what is moved there stays our game's
		// own as at any closed one (At), so its owner's copy keeps everything; the book gives ours back once it closes.
		std::optional<std::string> Closed(RE::FormID a_chest)
		{
			auto owner = Houses::ClosedBy(SpaceOf(a_chest));
			return owner && !NeededOpen(a_chest) ? std::move(owner) : std::nullopt;
		}

		bool Loaded(RE::TESObjectREFR* a_ref)
		{
			const auto cell = a_ref && !a_ref->IsDeleted() ? a_ref->GetParentCell() : nullptr;
			return cell && cell->IsAttached();
		}

		// A made spell's effects, for one with no form ID that lasts; else its ID.
		std::vector<std::uint32_t> Named(const RE::MagicItem* a_magic)
		{
			std::vector<std::uint32_t> out;
			if (!a_magic) {
				return out;
			}
			if (!FormIds::IsRuntime(a_magic->GetFormID())) {
				out.push_back(a_magic->GetFormID());
				return out;
			}
			out.push_back(0);
			for (const auto effect : a_magic->effects) {
				if (effect && effect->baseEffect) {
					out.push_back(effect->baseEffect->GetFormID());
					out.push_back(static_cast<std::uint32_t>(effect->effectItem.magnitude * 100.0f + 0.5f));
					out.push_back(effect->effectItem.area);
					out.push_back(effect->effectItem.duration);
				}
			}
			return out;
		}

		struct Real
		{
			RE::TESBoundObject* item = nullptr;
			RE::ExtraDataList*  list = nullptr;  // none: the stack without extras
			Stack               stack;
		};

		// What a_ref holds, each stack by itself. a_item: of that item alone.
		std::vector<Real> Holds(RE::TESObjectREFR* a_ref, RE::FormID a_item = 0)
		{
			std::vector<Real> out;
			(void)a_ref->GetInventoryChanges();  // its roll, as this game makes it when the place loads
			for (const auto& [object, value] : a_ref->GetInventory([&](RE::TESBoundObject& a_object) { return a_item == 0 || a_object.GetFormID() == a_item; })) {
				std::int64_t left = value.first;
				if (!object || left <= 0) {
					continue;
				}
				if (value.second && value.second->extraLists) {
					for (const auto list : *value.second->extraLists) {
						if (!list || left <= 0) {
							continue;
						}
						const auto n = (std::min)(left, static_cast<std::int64_t>((std::max)(list->GetCount(), 1)));
						out.push_back({ object, list, { { object->GetFormID(), MarkOf(list) }, static_cast<std::uint32_t>(n) } });
						left -= n;
					}
				}
				if (left > 0) {
					out.push_back({ object, nullptr, { { object->GetFormID(), 0 }, static_cast<std::uint32_t>(left) } });
				}
			}
			return out;
		}

		std::vector<Stack> Stacks(RE::TESObjectREFR* a_ref, RE::FormID a_item = 0)
		{
			std::vector<Stack> out;
			for (const auto& real : Holds(a_ref, a_item)) {
				out.push_back(real.stack);
			}
			return out;
		}

		std::uint64_t CountOf(RE::TESObjectREFR* a_ref, const Kind& a_kind)
		{
			std::uint64_t n = 0;
			for (const auto& stack : Stacks(a_ref, a_kind.item)) {
				n += stack.kind == a_kind ? stack.count : 0;
			}
			return n;
		}

		// a_stack from one side to the other, as far as it is there. How many went. The engine's own move, which keeps all that
		// tells the stack from others.
		std::uint32_t Give(RE::TESObjectREFR* a_from, RE::TESObjectREFR* a_to, const Stack& a_stack)
		{
			const auto before = CountOf(a_from, a_stack.kind);
			auto       left = static_cast<std::uint32_t>((std::min)(before, static_cast<std::uint64_t>(a_stack.count)));
			givingBack = true;
			for (int tries = 0; left != 0 && tries < 64; ++tries) {  // read anew for each: a stack moved whole frees its list here
				const auto holds = Holds(a_from, a_stack.kind.item);
				const auto it = std::ranges::find(holds, a_stack.kind, [](const Real& a_real) { return a_real.stack.kind; });
				if (it == holds.end()) {
					break;
				}
				const auto n = (std::min)(left, it->stack.count);
				ActionLog::Did("take an item from", a_from);
				a_from->RemoveItem(it->item, static_cast<std::int32_t>(n), RE::ITEM_REMOVE_REASON::kStoreInContainer, it->list, a_to);
				left -= n;
			}
			givingBack = false;
			const auto after = CountOf(a_from, a_stack.kind);
			return after < before ? static_cast<std::uint32_t>(before - after) : 0;
		}

		// The stack a move of ours was of, as it is in this game: what a player made is looked for where it is now.
		std::optional<Kind> RealKind(const LootEntry& a_move, RE::TESObjectREFR* a_side)
		{
			if (a_move.marks.Plain()) {
				return Kind{ a_move.itemId, HouseRules::Mark({ .stolenFrom = a_move.stolenFrom }) };
			}
			const auto stacks = MarkedThings::In(a_side, a_move);
			if (stacks.empty()) {
				logs::info("Houses: what our player made ({:08X}) and moved at {:08X} is not there any more: nothing is remembered of it", a_move.itemId, a_move.holderId);
				return std::nullopt;
			}
			return Kind{ stacks.front().item->GetFormID(), stacks.front().list ? MarkOf(stacks.front().list) : 0 };
		}

		// Whether it is in the book now.
		bool Remember(RE::FormID a_chest, const Stack& a_stack)
		{
			if (!book.Fits(a_chest, a_stack.kind, SpaceOf(a_chest) != 0)) {
				if (!std::exchange(fullSaid, true)) {
					logs::warn("Houses: {} kinds of our player's things are remembered: what they put into containers outside houses is not, from now", book.Size());
				}
				return false;
			}
			++counts.remembered;
			remembers = true;
			if (book.Put(a_chest, a_stack)) {
				return true;
			}
			if (toPlayer.size() < MAX_OWED) {
				toPlayer.push_back({ a_chest, a_stack });
			}
			return false;
		}

		// What went from chest to chest since the last look, by scripts.
		void Follow()
		{
			std::vector<Move> moves;
			{
				std::lock_guard guard{ movedLock };
				moves = std::exchange(moved, {});
			}
			for (const auto& move : moves) {
				if (const auto from = Chest(move.from)) {
					const auto there = Stacks(from, move.item);
					book.Followed(move.from, Chest(move.to) ? move.to : 0, move.item, move.count, there);
				}
			}
		}

		// The chest closed to our player as its menu is up: shut, once. What they moved until then is still told (Settle).
		void ShutMenu(RE::FormID a_open)
		{
			if (a_open != 0 && watch.Chest() == 0 && !LootSync::MenuUnread() && Watches(a_open)) {
				HouseChests::Opened(a_open);  // the open event named no chest, the menu does now: judged from the next frame
				return;
			}
			if (a_open == 0 || shutAsked) {
				return;
			}
			const HouseRules::MenuFacts facts{ .closedThen = openedClosed, .heldThen = openedHeld, .closedNow = Houses::ClosedBy(SpaceOf(a_open)).has_value(), .heldNow = NeededOpen(a_open),
				.unread = watch.Chest() != a_open || LootSync::MenuUnread() };
			if (!HouseRules::ShutsMenu(facts) || !LootSync::MenuOpenOn(a_open)) {
				return;
			}
			shutAsked = true;
			++counts.shut;
			logs::info("Houses: the chest {:08X} our player has open is closed to them now: its menu shut", a_open);
			LootSync::ShutMenuOn(a_open);  // and none of its rows can be pressed from now
		}

		// Both ways, whatever became of the right since: a_owed is cleared of what is done or can't be.
		void PayOwed(RE::FormID a_open)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto pay = [&](std::vector<Owed>& a_owed, bool a_toChest) {
				std::erase_if(a_owed, [&](const Owed& a_one) {
					const auto chest = Chest(a_one.chest);
					const bool never = !chest && (FormIds::IsRuntime(a_one.chest) || RE::TESForm::LookupByID(a_one.chest));
					const auto owing = HouseRules::OwingAt(chest != nullptr, never, chest && Loaded(chest), a_one.chest == a_open);
					if (owing != HouseRules::Owing::kPay) {
						return owing == HouseRules::Owing::kDrop;
					}
					const auto n = a_toChest ? Give(player, chest, a_one.stack) : Give(chest, player, a_one.stack);
					(a_toChest ? counts.putBack : counts.handedBack) += n;
					logs::info("Houses: {} of {} x {:08X} {} {:08X}", n, a_one.stack.count, a_one.stack.kind.item, a_toChest ? "put back into" : "handed back from", a_one.chest);
					return true;
				});
			};
			pay(toChest, true);
			pay(toPlayer, false);
		}

		// Our player's own things in containers that are in no house of theirs: handed back from a closed one, and in every one the book
		// kept to what is really there.
		void LookAtChests(RE::FormID a_open, bool a_readAll)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const bool awaited = LootSync::CatchingUp();  // what is in doubt the catch-up may have: it waits
			for (const auto id : book.Chests()) {
				const auto chest = Chest(id);
				if (!chest || id == a_open || !Loaded(chest)) {
					continue;
				}
				if (Houses::Ours(HouseOf(id))) {
					logs::info("Houses: {:08X} is our player's own chest now; nothing in it is to come back", id);
					book.Forget(id);
					continue;
				}
				const bool closed = Closed(id).has_value();
				if (!closed && !a_readAll) {
					continue;
				}
				auto       there = Stacks(chest);
				const auto unplaced = book.Read(id, there);
				if (unplaced != 0 && closed && unplacedSaid.insert(id).second) {
					logs::warn("Houses: {} thing(s) of our player's in {:08X} can't be told from others there; they stay remembered", unplaced, id);
				}
				if (!closed) {
					continue;
				}
				for (const auto& stack : (awaited ? doubts.Without(book) : book).HandBack(id, there)) {
					const auto n = Give(chest, player, stack);
					if (n != 0) {
						book.Took(id, { stack.kind, n });
						counts.handedBack += n;
						logs::info("Houses: {} x {:08X} of our player's handed back from {:08X}, a chest closed to them", n, stack.kind.item, id);
					}
				}
			}
			remembers = book.Size() != 0;
		}

		// What our player made and lent to a house closed to them now: back to them, and the session is told, so it goes from every
		// copy. Only in a session that has told us all it has: it may have gone out of the chest meanwhile.
		void LookAtLent(RE::FormID a_open, bool a_readAll)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			for (const auto id : lent.Chests()) {
				const auto chest = Chest(id);
				if (!chest || id == a_open || !Loaded(chest)) {
					continue;
				}
				const auto house = HouseOf(id);
				if (Houses::Ours(house)) {
					lent.Forget(id);
					continue;
				}
				const bool closed = Closed(id).has_value();
				if (!closed && !a_readAll) {
					continue;
				}
				const auto there = Stacks(chest);
				lent.Lower(id, there, false);
				if (!closed || !LootSync::MayTell(id)) {
					continue;
				}
				for (const auto& stack : lent.HandBack(id, there)) {
					const auto holds = Holds(chest, stack.kind.item);
					const auto it = std::ranges::find(holds, stack.kind, [](const Real& a_real) { return a_real.stack.kind; });
					const auto told = it != holds.end() ? MarkedThings::Read(it->item, it->list) : std::nullopt;
					if (!told) {
						logs::warn("Houses: {} x {:08X} our player made lie in {:08X}, closed to them, and can't be said: they stay there", stack.count, stack.kind.item, id);
						lent.Took(id, stack);
						Remember(id, stack);  // theirs all the same: handed back by this game alone
						continue;
					}
					LootEntry move{ .holderId = id, .itemId = told->item, .stolenFrom = it->list ? LootSync::StolenFrom(it->list) : 0, .house = house, .back = true, .kind = LootEntry::kTake };
					move.marks = told->marks;
					move.count = Give(chest, player, { stack.kind, (std::min)(stack.count, Protocol::MAX_LOOT_COUNT) });
					if (move.count != 0) {
						lent.Took(id, { stack.kind, move.count });
						counts.handedBack += move.count;
						LootSync::HandedBack(move);
						logs::info("Houses: {} x {:08X} our player made handed back from {:08X}, a chest closed to them; the session is told", move.count, stack.kind.item, id);
					}
				}
			}
		}

		bool LinksTo(const RE::TESObjectREFR* a_ref, const RE::TESObjectREFR* a_chest)
		{
			const auto links = a_ref ? a_ref->extraList.GetByType<RE::ExtraLinkedRef>() : nullptr;
			return links && std::ranges::any_of(links->linkedRefs, [&](const auto& a_link) { return a_link.refr == a_chest; });
		}

		// Whether our player's own press is what activates a_chest: it is under the crosshair, or what is there, or was as they
		// pressed it just now, opens it (a bookshelf: its script opens a container linked to it). A script's doing otherwise.
		bool Pressed(RE::TESObjectREFR* a_chest)
		{
			const auto pick = RE::CrosshairPickData::GetSingleton();
			const auto at = pick ? pick->target.get() : nullptr;
			if (at && (at.get() == a_chest || LinksTo(at.get(), a_chest))) {
				return true;
			}
			RE::FormID pressed = 0;
			{
				std::lock_guard guard{ pressLock };
				pressed = lastPress.Now(Clock::now());
			}
			return pressed != 0 && LinksTo(RE::TESForm::LookupByID<RE::TESObjectREFR>(pressed), a_chest);
		}

		// What our player presses: activated by them while it is under the crosshair (a script activates things for them too).
		class PressSink : public RE::BSTEventSink<RE::TESActivateEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::TESActivateEvent* a_event, RE::BSTEventSource<RE::TESActivateEvent>*) override
			{
				const auto by = a_event ? a_event->actionRef.get() : nullptr;
				const auto what = a_event ? a_event->objectActivated.get() : nullptr;
				if (by && what && by->GetFormID() == PLAYER_REF) {
					const auto pick = RE::CrosshairPickData::GetSingleton();
					if (const auto at = pick ? pick->target.get() : nullptr; at && at.get() == what) {
						std::lock_guard guard{ pressLock };
						lastPress.Pressed(what->GetFormID(), Clock::now());
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		PressSink pressSink;

		// TESObjectCONT::Activate (+281C10, ID 17887; 1.5.97 +22B6D0, ID 17485): false as for a container it won't open, which its
		// caller takes as nothing done. A fish tank activates itself a second time: refused then as well.
		struct ActivateHook
		{
			static bool Thunk(RE::TESObjectCONT* a_this, RE::TESObjectREFR* a_target, RE::TESObjectREFR* a_activator, std::uint8_t a_arg3, RE::TESBoundObject* a_object, std::int32_t a_count)
			{
				if (a_target && a_activator && a_activator->GetFormID() == PLAYER_REF) {
					if (const auto owner = Closed(a_target->GetFormID()); owner && Pressed(a_target)) {
						++refusedPresses;
						const auto key = SpaceOf(a_target->GetFormID()) == a_target->GetFormID() ? "notice.chest_closed" : "notice.house_closed";
						RE::SendHUDMessage::ShowHUDMessage(Text::Format(key, { { "name", *owner } }).c_str());
						return false;
					}
					if (Houses::ClosedBy(SpaceOf(a_target->GetFormID()))) {
						const bool opens = Original(a_this, a_target, a_activator, a_arg3, a_object, a_count);
						logs::info("Houses: the chest {:08X}, closed to our player, is used for them ({}): the game {}", a_target->GetFormID(),
							NeededOpen(a_target->GetFormID()) ? "a quest needs it" : "not their own press", opens ? "opens it" : "refuses");
						return opens;
					}
				}
				return Original(a_this, a_target, a_activator, a_arg3, a_object, a_count);
			}
			static inline REL::Relocation<decltype(Thunk)> Original;
		};
	}

	std::uint64_t MarkOf(RE::ExtraDataList* a_list)
	{
		HouseRules::Traits traits;
		if (const auto text = a_list->GetExtraTextDisplayData(); text && text->IsPlayerSet() && !text->displayName.empty()) {
			traits.name = text->displayName.c_str();
			if (text->customNameLength > 0 && text->customNameLength < traits.name.size()) {
				traits.name.resize(text->customNameLength);  // without the temper's word
			}
		}
		if (const auto health = a_list->GetByType<RE::ExtraHealth>()) {
			traits.health = health->health;
		}
		if (const auto enchantment = a_list->GetByType<RE::ExtraEnchantment>()) {
			traits.enchantment = Named(enchantment->enchantment);
		}
		if (const auto poison = a_list->GetByType<RE::ExtraPoison>()) {
			traits.poison = Named(poison->poison);
		}
		if (const auto soul = a_list->GetByType<RE::ExtraSoul>()) {
			traits.soul = static_cast<std::uint8_t>(soul->soul.underlying());
		}
		traits.stolenFrom = LootSync::StolenFrom(a_list);
		traits.quest = a_list->HasQuestObjectAlias();
		return HouseRules::Mark(traits);
	}

	bool Install()
	{
		static bool installed = false;
		if (!std::exchange(installed, true)) {
			REL::Relocation<std::uintptr_t> vtable{ RE::VTABLE_TESObjectCONT[0] };
			ActivateHook::Original = vtable.write_vfunc(0x37, ActivateHook::Thunk);
			if (const auto events = RE::ScriptEventSourceHolder::GetSingleton()) {
				events->AddEventSink<RE::TESActivateEvent>(&pressSink);
			}
			logs::info("Houses: a chest closed to our player doesn't open for them (TESObjectCONT::Activate)");
		}
		return true;
	}

	void Frame()
	{
		if (!LocalPlayer::InWorld()) {
			return;
		}
		Follow();
		const auto open = LootSync::MenuHolder();
		ShutMenu(open);
		const auto now = Clock::now();
		if (now < nextLook || watch.Chest() != 0 || LootSync::Unread()) {  // a take not read yet: lowered to the chest first, the book wouldn't know it for ours
			return;
		}
		nextLook = now + LOOK_EVERY;
		PayOwed(open);
		const bool readAll = now >= nextRead;
		if (readAll) {
			nextRead = now + READ_EVERY;
		}
		LookAtChests(open, readAll);
		LookAtLent(open, readAll);
	}

	void Opened(RE::FormID a_chest)
	{
		const auto chest = Chest(a_chest);
		openedClosed = Houses::ClosedBy(SpaceOf(a_chest)).has_value();
		openedHeld = openedClosed && NeededOpen(a_chest);
		if (openedClosed) {
			logs::info("Houses: the menu of {:08X} is up, closed to our player{}", a_chest, openedHeld ? ", for a quest needs it" : "");
		}
		if (chest && !FormIds::IsRuntime(a_chest) && !LootSync::KeepsOwnThings(a_chest)) {
			lastOpened = a_chest;
			Houses::AskOf(a_chest);
		}
		shutAsked = false;
		touched = false;
		if (chest && Watches(a_chest)) {
			watch.Opened(a_chest, Stacks(chest));
		} else {
			watch.Shut();
		}
	}

	void Touched(RE::FormID a_chest)
	{
		touched = touched || (a_chest != 0 && watch.Chest() == a_chest);
	}

	Where At(RE::TESObjectREFR* a_ref, bool a_byHand)
	{
		const auto id = a_ref ? a_ref->GetFormID() : 0;
		const auto space = SpaceOf(id);
		return { HouseOf(id), space == 0 || (a_byHand && !openedClosed) || !Houses::ClosedBy(space) };
	}

	void Reported(const LootEntry& a_move, const Kind& a_kind)
	{
		if (watch.Chest() == a_move.holderId && (a_move.kind == LootEntry::kPut || a_move.kind == LootEntry::kTake)) {
			watch.Reported({ a_kind, a_move.count }, a_move.kind == LootEntry::kTake);
		}
		if (a_move.marks.Plain() || !Remembering(a_move.holderId)) {
			return;
		}
		if (a_move.kind == LootEntry::kTake) {
			if (const auto ours = (std::min)(lent.Count(a_move.holderId, a_kind), a_move.count); ours != 0) {
				lentTaken[{ a_move.holderId, Protocol::MarkKey(a_move.marks) }] += ours;
			}
			lent.Took(a_move.holderId, { a_kind, a_move.count });
		} else if (a_move.kind == LootEntry::kPut) {
			(void)lent.Put(a_move.holderId, { a_kind, a_move.count });  // no room: it stays shared, and isn't handed back
		}
	}

	std::uint32_t OwnAt(RE::TESObjectREFR* a_ref, const Kind& a_kind, bool a_doubts)
	{
		const auto id = a_ref ? a_ref->GetFormID() : 0;
		if (!remembers || !Watches(id)) {
			return 0;
		}
		const auto own = std::int64_t{ book.Count(id, a_kind) } - (a_doubts ? 0 : doubts.Count(id, a_kind));
		return static_cast<std::uint32_t>((std::max)(own, std::int64_t{ 0 }));
	}

	std::uint32_t TookOwn(RE::TESObjectREFR* a_ref, const Kind& a_kind, std::uint32_t a_count)
	{
		const auto id = a_ref ? a_ref->GetFormID() : 0;
		if (!remembers || !Remembering(id)) {
			return 0;
		}
		const auto own = book.TookOwn(id, { a_kind, a_count }, static_cast<std::int64_t>(CountOf(a_ref, a_kind)));
		if (own != 0) {
			logs::info("Houses: {} of the {} x {:08X} our player took from {:08X} were their own there: the session is not told of them", own, a_count, a_kind.item, id);
		}
		return own;
	}

	void Settle()
	{
		const auto id = watch.Chest();
		if (id == 0) {
			return;
		}
		if (const auto chest = std::exchange(touched, false) ? Chest(id) : nullptr) {
			const bool remembered = Remembering(id);
			for (const auto& change : watch.Settle(Stacks(chest))) {
				if (change.take) {
					book.Took(id, change.stack);
				} else if (remembered) {
					Remember(id, change.stack);
				}
			}
			remembers = book.Size() != 0;
		}
		if (LootSync::MenuHolder() != id) {
			watch.Shut();
		}
	}

	bool Watching(RE::FormID a_chest)
	{
		return a_chest != 0 && watch.Chest() == a_chest;
	}

	bool MayBeMade(RE::TESObjectREFR* a_ref, const LootEntry& a_move, std::uint32_t a_ourId)
	{
		if ((a_move.kind != LootEntry::kTake && a_move.kind != LootEntry::kPick) || a_move.playerId == a_ourId) {
			return true;
		}
		const auto house = a_ref ? HouseOf(a_ref->GetFormID()) : 0;
		return HouseRules::MayBeMade(house, Houses::Ours(house), a_move.house, Houses::LetsIn(a_move.playerId, a_move.holderId));
	}

	void MarkedMade(RE::TESObjectREFR* a_ref, const LootEntry& a_move, bool a_ours)
	{
		const auto id = a_ref->GetFormID();
		if (!Remembering(id)) {
			return;
		}
		if (a_ours && a_move.kind == LootEntry::kPut) {
			if (const auto kind = RealKind(a_move, a_ref)) {
				(void)lent.Put(id, { *kind, a_move.count });
			}
		}
		lent.Lower(id, Stacks(a_ref), true);
	}

	HouseRules::ByOwner Kept(RE::TESObjectREFR* a_ref, RE::FormID a_item, const HouseRules::ByOwner& a_there, bool a_doubts)
	{
		HouseRules::ByOwner kept;
		const auto          id = a_ref ? a_ref->GetFormID() : 0;
		if (remembers && Watches(id)) {
			for (const auto& [from, there] : a_there) {
				kept[from] = OwnAt(a_ref, { a_item, HouseRules::Mark({ .stolenFrom = from }) }, a_doubts);
			}
		}
		return kept;
	}

	void PutUnwatched(RE::TESObjectREFR* a_ref, const Stack& a_stack)
	{
		const auto id = a_ref ? a_ref->GetFormID() : 0;
		if (a_stack.count != 0 && Remembering(id)) {
			logs::info("Houses: {} x {:08X} put into {:08X} by no hand in its menu: remembered as our player's", a_stack.count, a_stack.kind.item, id);
			Remember(id, a_stack);
			if (watch.Chest() == id) {
				watch.Reported(a_stack, false);  // the watch sees it in the chest as well
				touched = true;
			}
		}
	}

	void Unanswered(const std::vector<LootEntry>& a_moves)
	{
		std::size_t count = 0;
		for (const auto& move : a_moves) {
			// One in no house is known by the container itself; not in memory yet (a load), it may be one, and what is no container is left out later.
			const bool placed = move.house != 0 || (move.spawner == 0 && !FormIds::IsRuntime(move.holderId) && (Remembering(move.holderId) || !RE::TESForm::LookupByID(move.holderId)));
			if (move.kind != LootEntry::kPut || move.undo || !HouseRules::Remembers(placed, Houses::Ours(move.house), false)) {
				continue;
			}
			const auto kind = RealKind(move, Chest(move.holderId));
			if (!kind) {
				continue;
			}
			const Stack stack{ *kind, move.count };
			if (doubts.Add(move.tag, move.holderId, stack, [&] { return Remember(move.holderId, stack); })) {
				if (!move.marks.Plain()) {
					lent.Took(move.holderId, stack);
					lentTags.insert(move.tag);
				}
				++count;
			}
		}
		if (count != 0) {
			logs::info("Houses: {} put(s) of our player's the session never answered are remembered, in case no other game has them", count);
		}
	}

	void Arrived(std::uint32_t a_tag, const LootEntry& a_move)
	{
		(void)TakeAnswered(a_move);
		const auto put = lentTags.erase(a_tag) != 0 ? doubts.Find(a_tag) : std::nullopt;
		(void)doubts.Answered(a_tag, true, book);
		if (put) {
			(void)lent.Put(put->first, put->second);  // the others have it: lent, as if never in doubt
		}
		remembers = book.Size() != 0;
	}

	void Settled(const std::vector<LootEntry>& a_out)
	{
		if (doubts.Size() == 0) {
			return;
		}
		std::set<std::uint32_t> tags;
		for (const auto& move : a_out) {
			tags.insert(move.tag);
		}
		doubts.Settle(tags);
	}

	std::optional<Protocol::HouseChestList> News()
	{
		const auto now = Clock::now();
		if (now < nextNews) {
			return std::nullopt;
		}
		nextNews = now + LOOK_EVERY;
		const auto player = RE::PlayerCharacter::GetSingleton();
		const auto cell = player ? player->GetParentCell() : nullptr;
		const auto house = cell && cell->IsAttached() ? Houses::Of(player) : 0;
		if (!Houses::Ours(house) || !Houses::Said(house)) {
			return std::nullopt;
		}
		const auto [said, first] = cellsSaid.try_emplace(cell->GetFormID(), now);
		if (!first && now - said->second < SAY_AGAIN) {
			return std::nullopt;
		}
		said->second = now;
		std::size_t count = 0;
		Protocol::HouseChestList list{ .house = house };
		cell->ForEachReference([&](RE::TESObjectREFR* a_ref) {
			const auto base = a_ref ? a_ref->GetBaseObject() : nullptr;
			if (base && base->Is(RE::FormType::Container) && HouseOf(a_ref->GetFormID()) == house && ++count <= Protocol::MAX_HOUSE_CHESTS) {
				list.chests.push_back(a_ref->GetFormID());
			}
			return RE::BSContainer::ForEachResult::kContinue;
		});
		if (first && count > Protocol::MAX_HOUSE_CHESTS) {
			logs::warn("Houses: {} containers in the cell {:08X} of our player's house, and the session hears of {} at most", count, cell->GetFormID(), Protocol::MAX_HOUSE_CHESTS);
		}
		return list.chests.empty() ? std::nullopt : std::optional{ std::move(list) };
	}

	void Joined()
	{
		cellsSaid.clear();
	}

	void NotTaken(const LootEntry& a_move, std::uint8_t a_answer)
	{
		// In no house: a container somebody claimed just now, or one that may be claimed later (what it refused is this game's alone there).
		const bool placed = a_move.house != 0 || (a_move.spawner == 0 && Remembering(a_move.holderId));
		if ((!placed && a_answer != LootEntry::kClosed) || a_move.undo || (a_move.kind != LootEntry::kPut && a_move.kind != LootEntry::kTake)) {
			return;
		}
		const auto ours = TakeAnswered(a_move);
		if (doubts.Answered(a_move.tag, false, book)) {
			return;  // remembered already
		}
		const auto kind = RealKind(a_move, a_move.kind == LootEntry::kPut ? Chest(a_move.holderId) : RE::PlayerCharacter::GetSingleton());
		if (!kind) {
			return;
		}
		const Stack stack{ *kind, a_move.count };
		if (a_move.kind == LootEntry::kPut) {
			if (!a_move.marks.Plain()) {
				lent.Took(a_move.holderId, stack);
			}
			if (HouseRules::Remembers(placed, Houses::Ours(a_move.house), false)) {
				Remember(a_move.holderId, stack);
			}
		} else if (a_answer == LootEntry::kClosed && toChest.size() < MAX_OWED) {
			toChest.push_back({ a_move.holderId, stack });
			if (ours != 0) {
				(void)lent.Put(a_move.holderId, { stack.kind, ours });  // theirs still, once it is back there
			}
		}
	}

	bool GivingBack()
	{
		return givingBack;
	}

	ForMenu Last()
	{
		const auto chest = Chest(lastOpened);
		if (!chest) {
			return {};
		}
		const auto  house = HouseOf(lastOpened);
		const auto  claim = Houses::ClaimOf(lastOpened, house);
		// Ours: asked of the house, whose owner decides again once our player gives the claim up.
		const auto  closed = Houses::ClosedBy(claim.rule && !claim.ourHouse ? house : SpaceOf(lastOpened));
		const char* name = chest->GetDisplayFullName();
		ForMenu     out{ .name = name ? name : "", .ourHouse = claim.ourHouse };
		out.can = ClaimRules::MayClaim({ .there = !out.name.empty(), .shared = !LootSync::KeepsOwnThings(lastOpened), .ours = claim.rule.has_value(), .held = claim.held, .closed = closed.has_value(),
			.others = !claim.ourHouse && (claim.others || (claim.rule && closed)), .full = claim.full });
		out.chest = out.can != ClaimRules::Can::kNone ? lastOpened : 0;
		out.rule = claim.rule.value_or(claim.ourHouse ? ClaimRules::Rule::kSession : ClaimRules::Rule::kEveryone);
		out.owner = claim.others ? *claim.others : closed.value_or("");
		// A container's flag 2 is "respawns": the engine asks it of a reference in +2F3830 (SE +2991B0), as it fills one anew.
		// engine-direct: that function reads the same byte of the same record, and asks first whether the cell is the player's own.
		const auto base = chest->GetBaseObject()->As<RE::TESObjectCONT>();
		out.refills = base && base->data.flags.any(RE::CONT_DATA::Flag::kRespawn) && !claim.ourHouse;
		return out;
	}

	std::optional<Text::Note> Claim(RE::FormID a_chest, ClaimRules::Rule a_rule)
	{
		const auto last = Last();  // judged anew: the menu's page may be a moment old
		if (last.chest == 0 || last.chest != a_chest || (last.can != ClaimRules::Can::kYes && !(last.can == ClaimRules::Can::kBoth && a_rule != ClaimRules::Rule::kEveryone))) {
			return std::nullopt;
		}
		const bool first = last.rule == ClaimRules::Rule::kEveryone || last.rule == ClaimRules::Rule::kSession;
		if (!Houses::SetClaim(a_chest, HouseOf(a_chest), a_rule)) {
			return Text::Note{ "notice.chest_full", { { "item", last.name } } };
		}
		return first && last.refills ? std::optional{ Text::Note{ "notice.chest_refills", { { "item", last.name } } } } : std::nullopt;
	}

	Text::Note NotClaimed(const Protocol::HouseRights::Refused& a_refused)
	{
		const auto        chest = Chest(a_refused.chest);
		const char*       said = chest ? chest->GetDisplayFullName() : nullptr;
		const std::string name = said ? said : "";
		switch (a_refused.why) {
		case Protocol::HouseRights::Why::kTaken:
			return Text::Note{ "notice.chest_taken", { { "name", a_refused.owner }, { "item", name } } };
		case Protocol::HouseRights::Why::kHouse:
			return Text::Note{ "notice.chest_in_house", { { "name", a_refused.owner }, { "item", name } } };
		default:
			return Text::Note{ "notice.chest_full", { { "item", name } } };
		}
	}

	void Moved(RE::FormID a_from, RE::FormID a_to, RE::FormID a_item, std::uint32_t a_count)
	{
		if (!remembers) {
			return;
		}
		std::lock_guard guard{ movedLock };
		if (moved.size() < MAX_MOVED) {
			moved.push_back({ a_from, a_to, a_item, a_count });
		}
	}

	void WriteCoSave(SKSE::SerializationInterface* a_intf)
	{
		GameThread::Part("Houses: what is owed, into a save", [&] {
			if (toPlayer.empty() && toChest.empty()) {
				return;
			}
			HouseRules::PutBook player;
			HouseRules::PutBook chests;
			for (const auto& one : toPlayer) {
				(void)player.Put(one.chest, one.stack);
			}
			for (const auto& one : toChest) {
				(void)chests.Put(one.chest, one.stack);
			}
			const auto bytes = HouseRules::OwedBytes(player, chests);
			if (!a_intf->OpenRecord(COSAVE_OWED, COSAVE_OWED_VERSION) || !a_intf->WriteRecordData(bytes.data(), static_cast<std::uint32_t>(bytes.size()))) {
				logs::warn("Co-save: could not write what the chests of houses and our player owe each other");
				GameThread::SaveFailed();
			}
		});
		auto all = lent;
		for (const auto tag : lentTags) {  // the load puts them in doubt again (Unanswered)
			if (const auto put = doubts.Find(tag)) {
				(void)all.Put(put->first, put->second);
			}
		}
		if (all.Size() != 0) {
			const auto bytes = all.Bytes();
			if (!a_intf->OpenRecord(COSAVE_LENT, COSAVE_LENT_VERSION) || !a_intf->WriteRecordData(bytes.data(), static_cast<std::uint32_t>(bytes.size()))) {
				logs::warn("Co-save: could not write what our player made and lent to others' houses ({} kinds)", all.Size());
				GameThread::SaveFailed();
			}
		}
		const auto known = doubts.Without(book);
		if (known.Size() == 0) {
			return;
		}
		const auto bytes = known.Bytes();
		if (!a_intf->OpenRecord(COSAVE_CHESTS, COSAVE_CHESTS_VERSION) || !a_intf->WriteRecordData(bytes.data(), static_cast<std::uint32_t>(bytes.size()))) {
			logs::warn("Co-save: could not write what our player has in the chests of others' houses ({} kinds)", known.Size());
			GameThread::SaveFailed();
		}
	}

	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		std::vector<std::uint8_t> bytes;
		if (a_version == COSAVE_CHESTS_VERSION && a_length <= HouseRules::PutBook::MAX_BYTES) {
			bytes.resize(a_length);
			bytes.resize((std::min)(a_intf->ReadRecordData(bytes.data(), a_length), a_length));
		}
		const auto now = [&](std::uint32_t a_saved) {
			RE::FormID id = 0;
			return a_intf->ResolveFormID(a_saved, id) ? id : 0;
		};
		if (!book.Load(bytes, now)) {
			logs::warn("Co-save: the record of what our player has in the chests of others' houses can't be read (version {}, {} bytes): none of it comes back by itself", a_version, a_length);
		} else {
			logs::info("Co-save: {} kind(s) of our player's things in the chests of others' houses", book.Size());
		}
		remembers = book.Size() != 0;
	}

	void ReadLent(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		lent.Clear();
		std::vector<std::uint8_t> bytes;
		if (a_version == COSAVE_LENT_VERSION && a_length <= HouseRules::PutBook::MAX_BYTES) {
			bytes.resize(a_length);
			bytes.resize((std::min)(a_intf->ReadRecordData(bytes.data(), a_length), a_length));
		}
		if (!lent.Load(bytes, [&](std::uint32_t a_saved) {
				RE::FormID id = 0;
				return a_intf->ResolveFormID(a_saved, id) ? id : 0;
			})) {
			logs::warn("Co-save: the record of what our player made and lent to others' houses can't be read (version {}, {} bytes): it stays shared there", a_version, a_length);
		}
	}

	void ReadOwed(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		toPlayer.clear();  // what is owed is this save's alone, however the reset before it went
		toChest.clear();
		std::vector<std::uint8_t> bytes;
		if (a_version == COSAVE_OWED_VERSION && a_length <= sizeof(std::uint32_t) + 2 * HouseRules::PutBook::MAX_BYTES) {
			bytes.resize(a_length);
			bytes.resize((std::min)(a_intf->ReadRecordData(bytes.data(), a_length), a_length));
		}
		HouseRules::PutBook player;
		HouseRules::PutBook chests;
		if (!HouseRules::OwedFrom(bytes, [&](std::uint32_t a_saved) {
				RE::FormID id = 0;
				return a_intf->ResolveFormID(a_saved, id) ? id : 0;
			}, player, chests)) {
			logs::warn("Co-save: the record of what the chests of houses and our player owe each other can't be read to its end (version {}, {} bytes): what our player is owed is kept if it was whole", a_version, a_length);
		}
		const auto into = [](std::vector<Owed>& a_owed) {
			return [&a_owed](std::uint32_t a_chest, const Stack& a_stack) {
				if (a_owed.size() < MAX_OWED) {
					a_owed.push_back({ a_chest, a_stack });
				}
			};
		};
		player.ForEach(into(toPlayer));
		chests.ForEach(into(toChest));
		logs::info("Co-save: the chests of houses owe our player {} kind(s) of things, and are owed {}", toPlayer.size(), toChest.size());
	}

	void RevertCoSave()
	{
		book.Clear();
		lent.Clear();
		lentTags.clear();
		lentTaken.clear();
		doubts.Clear();
		cellsSaid.clear();
		watch.Shut();
		touched = openedClosed = openedHeld = shutAsked = false;
		toPlayer.clear();
		toChest.clear();
		unplacedSaid.clear();
		lastOpened = 0;
		fullSaid = false;
		remembers = false;
		std::lock_guard guard{ movedLock };
		moved.clear();
	}

	std::string Describe()
	{
		return std::format("{} | remembered={} chests={} doubts={} owed={}/{} refused={} shut={} put={} handedBack={} putBack={} last={:08X} lent={}", Houses::Describe(), book.Size(), book.Chests().size(), doubts.Size(), toPlayer.size(),
			toChest.size(), refusedPresses.load(), counts.shut, counts.remembered, counts.handedBack, counts.putBack, lastOpened, lent.Size());
	}
}
