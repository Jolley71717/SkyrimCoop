#include "game/Trade.h"

#include "ActionLog.h"
#include "DevLine.h"
#include "Numbers.h"
#include "Text.h"
#include "game/Downed.h"
#include "game/DropSync.h"
#include "game/LocalPlayer.h"
#include "game/Pairs.h"
#include "game/PeaceRules.h"
#include "game/RemotePlayers.h"
#include "game/TradeRules.h"

#include <array>
#include <atomic>
#include <cmath>
#include <format>
#include <string>
#include <vector>

#undef GetObject

namespace Trade
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		using Menu = RE::ContainerMenu;

		// How far below our player the container stands: under the floor, and out of reach of a look.
		constexpr float BELOW = 1500.0f;
		// How far above the friend's feet their things come into the world: they fall from there.
		constexpr float ABOVE = 24.0f;

		bool                       installed = false;
		std::atomic<std::uint32_t> pressed{ 0 };  // the stand-in our player pressed (the sink's, on the game's thread of events)
		PeaceRules::IdSet<16>      offered;       // the stand-ins a press would open the window on

		TradeRules::Window window;
		RE::FormID         box = 0;
		RE::FormID         boxBase = 0;
		std::uint32_t      friendId = 0;
		std::string        friendName;  // as the window opened: one who left since has no name any more
		TradeRules::Budget budget;
		RE::TESObjectCONT* plainBase = nullptr;
		bool               baseLooked = false;

		std::atomic<std::uint32_t> prompts{ 0 };
		std::uint32_t windows = 0;
		std::uint32_t given = 0;
		std::uint32_t keptBack = 0;

		class PressSink : public RE::BSTEventSink<RE::TESActivateEvent>
		{
		public:
			// The engine says a press before it asks whether the reference is blocked (+2F11B0), as every stand-in is.
			RE::BSEventNotifyControl ProcessEvent(const RE::TESActivateEvent* a_event, RE::BSTEventSource<RE::TESActivateEvent>*) override
			{
				if (a_event && a_event->objectActivated && a_event->actionRef && a_event->actionRef->IsPlayerRef() && RemotePlayers::IsStandInId(a_event->objectActivated->GetFormID())) {
					pressed = a_event->objectActivated->GetFormID();
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		PressSink sink;

		RE::TESObjectREFR* Box()
		{
			const auto ref = box != 0 ? RE::TESForm::LookupByID<RE::TESObjectREFR>(box) : nullptr;
			return ref && ref->GetBaseObject() && ref->GetBaseObject()->GetFormID() == boxBase && !ref->IsDeleted() ? ref : nullptr;
		}

		bool Shown(const RE::TESObjectREFR* a_box)
		{
			const auto ui = RE::UI::GetSingleton();
			return ui && a_box && ui->IsMenuOpen(Menu::MENU_NAME) && RE::TESObjectREFR::LookupByHandle(Menu::GetTargetRefHandle()).get() == a_box;
		}

		// A container that holds nothing of its own and is never filled again: the one with the lowest ID in the load order, so no
		// list of ours names it. Skyrim.esm has 58, and the lowest is a plain wardrobe with no script. (CommonLib's HasVMAD can't be
		// asked for one: it is true of every form.)
		RE::TESObjectCONT* PlainBase()
		{
			if (!std::exchange(baseLooked, true)) {
				if (const auto data = RE::TESDataHandler::GetSingleton()) {
					for (const auto one : data->GetFormArray<RE::TESObjectCONT>()) {
						if (one && one->numContainerObjects == 0 && !one->data.flags.any(RE::CONT_DATA::Flag::kRespawn) && (!plainBase || one->GetFormID() < plainBase->GetFormID())) {
							plainBase = one;
						}
					}
				}
				if (plainBase) {
					logs::info("Trade: the window's container is made of {:08X}", plainBase->GetFormID());
				} else {
					logs::warn("Trade: no plain empty container in this load order: nothing can be given by hand");
				}
			}
			return plainBase;
		}

		bool OnFeet(const RE::Actor* a_actor)
		{
			const auto state = a_actor ? a_actor->AsActorState() : nullptr;
			return state && !a_actor->IsDisabled() && a_actor->GetParentCell() && state->GetLifeState() == RE::ACTOR_LIFE_STATE::kAlive && state->GetKnockState() == RE::KNOCK_STATE_ENUM::kNormal;
		}

		TradeRules::Person Us()
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			if (!player || !LocalPlayer::InWorld()) {
				return {};
			}
			const auto state = player->AsActorState();
			return { .stands = OnFeet(player) && !Downed::OursIsDown(),
				.busy = player->IsOnMount() || player->IsInCombat() || player->GetCurrentScene() || player->IsInKillMove() || Pairs::Held(player) ||
				        (state && state->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal) };
		}

		bool SamePlace(const RE::TESObjectREFR* a_one, const RE::TESObjectREFR* a_other)
		{
			const auto one = a_one->GetParentCell();
			const auto other = a_other->GetParentCell();
			if (!one || !other || one->IsInteriorCell() != other->IsInteriorCell()) {
				return false;
			}
			return one->IsInteriorCell() ? one == other : a_one->GetWorldspace() == a_other->GetWorldspace();
		}

		void Say(std::string_view a_key)
		{
			RE::SendHUDMessage::ShowHUDMessage(Text::Format(a_key, { { "name", friendName } }).c_str());
		}

		// Everything left in the container, back to our player: the engine's own move, which keeps all that tells a stack from
		// others. How many stacks.
		std::uint32_t Back(RE::TESObjectREFR& a_box)
		{
			const auto    player = RE::PlayerCharacter::GetSingleton();
			std::uint32_t moved = 0;
			for (int tries = 0; player && tries < 1024; ++tries) {  // read anew for each: a stack moved whole frees its list here
				RE::TESBoundObject* item = nullptr;
				RE::ExtraDataList*  list = nullptr;
				std::int32_t        count = 0;
				for (const auto& [object, held] : a_box.GetInventory()) {
					if (!object || held.first <= 0) {
						continue;
					}
					item = object;
					count = held.first;
					if (const auto lists = held.second ? held.second->extraLists : nullptr) {
						for (const auto one : *lists) {
							if (one) {
								list = one;
								count = (std::min)(count, (std::max)(1, static_cast<std::int32_t>(one->GetCount())));
								break;
							}
						}
					}
					break;
				}
				if (!item) {
					return moved;
				}
				ActionLog::Did("take an item from", &a_box);
				a_box.RemoveItem(item, count, RE::ITEM_REMOVE_REASON::kStoreInContainer, list, player);
				++moved;
			}
			logs::error("Trade: the window's container {:08X} did not empty: it is left in the world", a_box.GetFormID());
			return moved;
		}

		// The container goes, if nothing is in it.
		void End(RE::TESObjectREFR* a_box)
		{
			if (a_box) {
				bool empty = true;
				for (const auto& [object, held] : a_box->GetInventory()) {
					empty = empty && held.first <= 0;
				}
				if (empty) {
					DropSync::TakeOut(*a_box);
				}
			}
			box = 0;
			friendId = 0;
			window.Over();
		}

		void Settle(bool a_session)
		{
			const auto ref = Box();
			if (!ref) {
				End(nullptr);
				return;
			}
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto to = RemotePlayers::StandInOf(friendId);
			const bool same = player && to && to->GetParentCell() && SamePlace(player, to.get());
			const bool goes = TradeRules::Goes(a_session, Us().stands, OnFeet(to.get()) && RemotePlayers::IsSeen(friendId), same,
				same ? player->GetPosition().GetDistance(to->GetPosition()) : -1.0f);
			std::uint32_t went = 0;
			if (goes) {
				auto at = to->GetPosition();
				at.z += ABOVE;
				const auto now = Clock::now();
				went = DropSync::Hand(*ref, friendId, at, budget.Left(now));
				budget.Spent(went, now);
			}
			const auto back = Back(*ref);
			given += went;
			keptBack += back;
			if (went != 0 || back != 0) {
				logs::info("Trade: {} stack(s) to player {}, {} back in our player's pack", went, friendId, back);
			}
			if (back != 0) {
				Say(goes ? "trade.kept" : "trade.gone");
			}
			End(ref);
		}

		std::string Open(std::uint32_t a_friend)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto data = RE::TESDataHandler::GetSingleton();
			const auto base = PlainBase();
			const auto cell = player ? player->GetParentCell() : nullptr;
			if (!data || !base || !cell || window.Out()) {
				return "error: not now";
			}
			auto at = player->GetPosition();
			at.z -= BELOW;
			if (!Numbers::Good("a trade window's place", at.x, at.y, at.z, 0.0f)) {
				return "error: no place";
			}
			const auto placed = data->CreateReferenceAtLocation(base, at, RE::NiPoint3{ 0.0f, 0.0f, Numbers::Angle(0.0f, 0.0f, "a trade window's heading") }, cell, cell->IsInteriorCell() ? nullptr : player->GetWorldspace(), nullptr, nullptr,
				RE::ObjectRefHandle(), false, true)
			                        .get();
			const auto ref = placed.get();
			if (!ref) {
				return "error: no container";
			}
			box = ref->GetFormID();
			boxBase = base->GetFormID();
			friendId = a_friend;
			friendName = RemotePlayers::NameOf(a_friend);
			// Our player's own: without an owner it is the place's, and what is moved in someone's house would be theft (+911FB0
			// asks +300CF0, which goes on to the cell's owner).
			ref->extraList.SetOwner(player->GetActorBase());
			ref->SetDisplayName(friendName, true);
			window.Asked(Clock::now());
			++windows;
			// The window itself (+911FB0, ID 51140; SE ID 50211): it keeps the reference's handle and shows the menu, and asks
			// nothing of its 3D or its distance.
			Menu::OpenMenu(ref, Menu::ContainerMode::kLoot);
			logs::info("Trade: our player gives something to player {} ({:08X})", a_friend, box);
			return std::format("opening box={:08X}", box);
		}

		// Shut by us, its rows left without a use first (LootSync's ShutMenu says why).
		// One asked for and not up yet is shut too: this message is handled after the one that shows it.
		void Shut(const RE::TESObjectREFR* a_box)
		{
			const auto ui = RE::UI::GetSingleton();
			const auto queue = RE::UIMessageQueue::GetSingleton();
			if (!window.Out() || !ui || !queue) {
				return;
			}
			if (const auto menu = Shown(a_box) ? ui->GetMenu<Menu>() : nullptr; menu && menu->GetRuntimeData().itemList) {
				menu->GetRuntimeData().itemList->updatePending = true;
			}
			queue->AddMessage(Menu::MENU_NAME, RE::UI_MESSAGE_TYPE::kHide, nullptr);
		}
	}

	bool Install()
	{
		const auto events = RE::ScriptEventSourceHolder::GetSingleton();
		if (!events) {
			return false;
		}
		events->AddEventSink<RE::TESActivateEvent>(&sink);
		installed = true;
		return true;
	}

	void Frame(bool a_session)
	{
		if (!installed) {
			return;
		}
		const auto us = Us();
		std::vector<std::uint32_t> now;
		if (a_session && us.stands && !us.busy && !window.Out() && PlainBase()) {
			for (const auto& [id, standIn] : RemotePlayers::StandIns()) {
				if (standIn && TradeRules::Offers(a_session, window.Out(), us, { .stands = OnFeet(standIn.get()) && RemotePlayers::IsSeen(id) })) {
					now.push_back(standIn->GetFormID());
				}
			}
		}
		(void)offered.Assign(now);
		const auto press = pressed.exchange(0);
		if (press != 0 && offered.Contains(press)) {
			if (const auto who = RemotePlayers::PlayerOf(RE::TESForm::LookupByID<RE::Actor>(press)); who != 0) {
				(void)Open(who);
			}
		}
		if (window.Look(Shown(Box()), Clock::now()) == TradeRules::Window::Step::kSettle && (LocalPlayer::InWorld() || !Box())) {
			Settle(a_session);
		}
	}

	void BeforeSave()
	{
		if (const auto ref = Box()) {
			Shut(ref);
			const auto back = Back(*ref);
			keptBack += back;
			logs::info("Trade: {} stack(s) back in our player's pack before a save", back);
			End(ref);
		}
	}

	void AfterLoad(bool a_worked)
	{
		if (a_worked) {
			box = 0;  // it went with its world, and our player's pack is the save's
			End(nullptr);
			pressed = 0;
		}
	}

	bool Offers(const RE::TESObjectREFR* a_ref) { return a_ref && offered.Contains(a_ref->GetFormID()); }

	std::string Prompt(RE::TESObjectREFR* a_ref)
	{
		if (!Offers(a_ref)) {
			return {};
		}
		prompts.fetch_add(1, std::memory_order_relaxed);
		const auto name = a_ref->GetDisplayFullName();
		return std::format("{}\n{}", Text::Get("trade.prompt"), name ? name : "");
	}

	std::string Command(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		if (words.size() == 2 && words[0] == "open") {
			const auto id = DevLine::Number(words[1]);
			const auto standIn = id ? RemotePlayers::StandInOf(static_cast<std::uint32_t>(*id)) : nullptr;
			if (!standIn || !Offers(standIn.get())) {
				return "error: that friend can't be given anything now";
			}
			return Open(static_cast<std::uint32_t>(*id));
		}
		if (words.size() == 2 && words[0] == "hold" && window.Out()) {
			const auto seconds = DevLine::Number(words[1]);
			if (!seconds || *seconds > 60) {
				return "error: usage: trade hold <seconds, 60 at most>";
			}
			window.Hold(std::chrono::seconds(*seconds));
			return "held";
		}
		if (words.size() == 1 && words[0] == "close") {
			Shut(Box());
			return "closing";
		}
		if (!words.empty()) {
			return "error: usage: trade [open <player id> | hold <seconds> | close], hold with a window up";
		}
		const auto ref = Box();
		std::size_t offers = 0;
		for (const auto& [id, standIn] : RemotePlayers::StandIns()) {
			offers += Offers(standIn.get()) ? 1 : 0;
		}
		return std::format("box={:08X} shown={} friend={} offers={} prompts={} windows={} given={} back={}", ref ? box : 0, Shown(ref) ? 1 : 0, friendId, offers, prompts.load(std::memory_order_relaxed), windows, given, keptBack);
	}
}
