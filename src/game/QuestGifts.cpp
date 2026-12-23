#include "game/QuestGifts.h"

#include "FormIds.h"
#include "game/Keeps.h"
#include "game/LocalPlayer.h"
#include "game/LootSync.h"
#include "game/QuestSync.h"
#include "game/RewardRules.h"

#include <array>
#include <mutex>
#include <set>

namespace QuestGifts
{
	namespace
	{
		using GiftRules::Clock;
		using GiftRules::From;
		using GiftRules::Had;
		using Protocol::QuestGift;

		std::mutex                                       lock;  // over everything below
		GiftRules::Stacks                                stacks;
		GiftRules::Book                                  book;
		std::vector<QuestGift>                           toSay;   // our player's own, not said yet
		std::set<std::pair<std::uint32_t, std::uint16_t>> stages;  // done, or left out for good, here since the world was loaded

		struct Counts
		{
			std::uint64_t ours = 0;      // gifts of an object our player used
			std::uint64_t said = 0;
			std::uint64_t heard = 0;
			std::uint64_t given = 0;
			std::uint64_t owed = 0;      // ... of a stage left out here
			std::uint64_t placed = 0;    // ... put in the world
			std::uint64_t dropped = 0;   // never ours from the session
			std::uint64_t refused = 0;   // an object's second of what a friend's use gave
			std::uint64_t full = 0;
		};
		Counts      counts;
		std::string last = "none";

		constexpr std::size_t MAX_TO_SAY = 256;

		// Put in the world for them to take, not given.
		bool InWorld(const QuestGift& a_gift) { return a_gift.placed != 0 && (a_gift.flags & QuestGift::kItself) == 0; }

		// Under the lock.
		void Took(const QuestGift& a_gift)
		{
			if (!book.Ours(a_gift)) {
				return;
			}
			++counts.ours;
			last = std::format("ours {:08X} {} {:08X}", a_gift.questId, a_gift.stage, a_gift.itemId);
			logs::info("Gifts: an object ({:08X}) {} {:08X} x{} {} our player as it set stage {} of quest {:08X}", a_gift.giver, InWorld(a_gift) ? "put" : "gave", a_gift.itemId,
				a_gift.count, InWorld(a_gift) ? "in the world for" : "to", a_gift.stage, a_gift.questId);
			if (toSay.size() < MAX_TO_SAY) {
				toSay.push_back(a_gift);
			}
		}

		std::uint32_t Named(std::uint32_t a_id) { return FormIds::IsRuntime(a_id) ? 0 : a_id; }

		// A thing a player can carry, or a list one is drawn from; no key, as with every reward.
		bool Sharable(const RE::TESForm* a_form)
		{
			return a_form && !FormIds::IsRuntime(a_form->GetFormID()) &&
			       (a_form->GetFormType() == RE::FormType::LeveledItem || RewardRules::KindShared(LootSync::KindOf(a_form)));
		}

		// The reference one of the quest's aliases holds, of that base: this game's own.
		RE::TESObjectREFR* AliasThing(std::uint32_t a_quest, const RE::TESForm* a_base)
		{
			const auto quest = RE::TESForm::LookupByID<RE::TESQuest>(a_quest);
			if (!quest) {
				return nullptr;
			}
			std::vector<std::uint32_t> ids;
			{
				RE::BSReadLockGuard guard{ quest->aliasAccessLock };
				for (const auto* alias : quest->aliases) {
					if (alias) {
						ids.push_back(alias->aliasID);
					}
				}
			}
			for (const auto id : ids) {
				const auto ref = quest->GetAliasedRef(id).get();
				if (ref && ref->GetBaseObject() == a_base && !ref->IsDeleted() && (ref->GetFormFlags() & RE::TESForm::RecordFlags::kTemporary) == 0) {
					return ref.get();
				}
			}
			return nullptr;
		}

		// False: the script engine took no call; asked again next tick.
		bool Give(const Had& a_had)
		{
			const auto& gift = a_had.gift;
			const auto  base = RE::TESForm::LookupByID(gift.itemId);
			if (!base) {
				return true;  // not in this game: nothing to give, ever
			}
			if (gift.placed != 0) {
				if (const auto ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(gift.placed); ref && !ref->IsDeleted()) {
					return !InWorld(gift) ? Keeps::HandOver(ref) : !ref->IsDisabled() || Keeps::Enable(ref);
				}
			}
			if ((gift.flags & QuestGift::kFromAlias) != 0) {
				if (const auto ref = AliasThing(gift.questId, base)) {
					return Keeps::HandOver(ref);
				}
			}
			return Keeps::Hand(base, gift.count, a_had.instead ? RE::TESForm::LookupByID(a_had.instead) : nullptr);
		}

		bool CanGive()
		{
			const auto ui = RE::UI::GetSingleton();
			// in a talk it would be taken for the talk's own reward and said to the others (QuestRewards)
			return LocalPlayer::InWorld() && ui && !ui->IsMenuOpen(RE::DialogueMenu::MENU_NAME);
		}
	}

	void Gave(std::uint32_t a_stack, std::uint32_t a_giver, std::uint32_t a_item, std::uint32_t a_count, std::uint32_t a_ref)
	{
		if (!Sharable(RE::TESForm::LookupByID(a_item)) || a_count == 0) {
			return;
		}
		const QuestGift gift{ .itemId = a_item, .count = (std::min)(a_count, Protocol::MAX_REWARD_COUNT), .giver = Named(a_giver),
			.placed = Named(a_ref),
			.flags = a_ref == 0 ? std::uint8_t{ 0 } : Named(a_ref) == 0 ? std::uint8_t{ QuestGift::kFromAlias } : std::uint8_t{ QuestGift::kItself } };
		std::lock_guard guard{ lock };
		if (const auto whole = stacks.Gave(a_stack, gift, Clock::now())) {
			Took(*whole);
		}
	}

	void Placed(std::uint32_t a_stack, std::uint32_t a_giver, std::uint32_t a_placed, std::uint32_t a_item)
	{
		if (FormIds::IsRuntime(a_placed) || !Sharable(RE::TESForm::LookupByID(a_item))) {
			return;
		}
		std::lock_guard guard{ lock };
		if (const auto whole = stacks.Gave(a_stack, { .itemId = a_item, .giver = Named(a_giver), .placed = a_placed }, Clock::now())) {
			Took(*whole);
		}
	}

	void Set(std::uint32_t a_stack, std::uint32_t a_quest, std::uint16_t a_stage)
	{
		std::lock_guard guard{ lock };
		for (const auto& gift : stacks.Set(a_stack, a_quest, a_stage, Clock::now())) {
			Took(gift);
		}
	}

	bool GaveFor(std::uint32_t a_giver, std::uint32_t a_item)
	{
		std::lock_guard guard{ lock };
		return book.GaveFor(Named(a_giver), a_item);
	}

	void Refused()
	{
		std::lock_guard guard{ lock };
		++counts.refused;
	}

	void StageHad(std::uint32_t a_quest, std::uint16_t a_stage)
	{
		std::lock_guard guard{ lock };
		stages.emplace(a_quest, a_stage);
		book.StageHad(a_quest, a_stage);
	}

	void Owe(std::uint32_t a_quest, std::uint16_t a_stage, std::uint32_t a_item, std::uint32_t a_count, std::uint32_t a_instead)
	{
		std::lock_guard guard{ lock };
		if (book.Owe({ .questId = a_quest, .stage = a_stage, .itemId = a_item, .count = a_count }, a_instead)) {
			logs::info("Gifts: stage {} of quest {:08X} was left out here and gives {:08X} x{}: owed to our player", a_stage, a_quest, a_item, a_count);
		}
	}

	void SayWorld(const SendFn& a_send)
	{
		std::vector<QuestGift> world;
		{
			std::lock_guard guard{ lock };
			world = book.World();
			toSay.clear();  // in it
		}
		std::erase_if(world, [](const QuestGift& a_g) { return !QuestSync::SharesOnce(a_g.questId); });
		for (auto& packet : Protocol::GiftBatches(world, Protocol::MessageType::kQuestGifts, 0, true)) {
			a_send(std::move(packet));
		}
		logs::info("Gifts: said {} gifts of quests' objects in this world to the session as the host's", world.size());
	}

	void Frame(const SendFn& a_send)
	{
		std::vector<QuestGift> say;
		std::vector<Had>       waiting;
		{
			std::lock_guard guard{ lock };
			say = std::exchange(toSay, {});
			waiting = book.Waiting();
		}
		std::erase_if(say, [](const QuestGift& a_g) { return !QuestSync::SharesOnce(a_g.questId); });  // a radiant job's thing is whoever's found it
		for (auto& packet : Protocol::GiftBatches(say, Protocol::MessageType::kQuestGifts, 0, false)) {
			a_send(std::move(packet));
		}
		if (!say.empty()) {
			std::lock_guard guard{ lock };
			counts.said += say.size();
		}
		if (waiting.empty() || !CanGive()) {
			return;
		}
		for (const auto& had : waiting) {
			const auto& gift = had.gift;
			const auto  next = GiftRules::Judge(had, QuestSync::StageHere(gift.questId, gift.stage));
			if (next == GiftRules::Next::kWait || (next == GiftRules::Next::kGive && !Give(had))) {
				continue;
			}
			const bool      given = next == GiftRules::Next::kGive;
			std::lock_guard guard{ lock };
			if (!given) {
				book.Drop(gift);
				++counts.dropped;
				logs::info("Gifts: {:08X} of stage {} of quest {:08X} is not given here: our world did that stage before, or a story the session had finished", gift.itemId, gift.stage, gift.questId);
				continue;
			}
			book.Given(gift);
			++(had.from == From::kOwed ? counts.owed : InWorld(gift) ? counts.placed : counts.given);
			last = std::format("given {:08X} {} {:08X}", gift.questId, gift.stage, gift.itemId);
			logs::info("Gifts: {:08X} x{} {} for stage {} of quest {:08X}, which {}", gift.itemId, gift.count, InWorld(gift) ? "put in our world" : "given to our player", gift.stage, gift.questId,
				had.from == From::kOwed ? "was left out here" : "a friend set at the object that gives it");
		}
	}

	void Heard(const Protocol::QuestGifts& a_gifts)
	{
		std::vector<QuestGift> kept;
		for (const auto& gift : a_gifts.gifts) {
			// a story the session had finished before our player came gives only what the story needs (KeepRules)
			if (a_gifts.past && QuestSync::StageHere(gift.questId, gift.stage).withheld) {
				continue;
			}
			kept.push_back(gift);
		}
		std::lock_guard guard{ lock };
		for (const auto& gift : kept) {
			++counts.heard;
			if (book.Heard(gift)) {
				if (stages.contains({ gift.questId, gift.stage })) {
					book.StageHad(gift.questId, gift.stage);
				}
			} else if (book.All().size() >= GiftRules::MAX_HAD) {
				++counts.full;
			}
		}
	}

	void Clear()
	{
		std::lock_guard guard{ lock };
		book.LeaveSession();
		toSay.clear();
	}

	// Each entry field by field: quest, item, count, giver, placed, instead (each a form but the count), then the stage, the
	// flags, whose it is and whether it waits (1) and is due (2).
	void WriteCoSave(SKSE::SerializationInterface* a_intf)
	{
		std::vector<Had> had;
		{
			std::lock_guard guard{ lock };
			had = book.All();
		}
		if (had.empty()) {
			return;
		}
		if (!a_intf->OpenRecord(COSAVE_GIFTS, COSAVE_GIFTS_VERSION)) {
			logs::warn("Co-save: could not open the quest gifts record");
			return;
		}
		const auto count = static_cast<std::uint32_t>(had.size());
		a_intf->WriteRecordData(&count, sizeof(count));
		for (const auto& h : had) {
			const std::array<std::uint32_t, 6> forms{ h.gift.questId, h.gift.itemId, h.gift.count, h.gift.giver, h.gift.placed, h.instead };
			const std::array<std::uint16_t, 2> narrow{ h.gift.stage,
				static_cast<std::uint16_t>(h.gift.flags | (static_cast<std::uint32_t>(h.from) << 8) | (h.waits ? 1u << 12 : 0u) | (h.due ? 1u << 13 : 0u)) };
			a_intf->WriteRecordData(forms.data(), sizeof(forms));
			a_intf->WriteRecordData(narrow.data(), sizeof(narrow));
		}
		logs::info("Co-save: quest gifts record written ({} gifts)", had.size());
	}

	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		constexpr std::uint32_t ENTRY = 6 * sizeof(std::uint32_t) + 2 * sizeof(std::uint16_t);
		std::uint32_t           count = 0;
		if (a_version != COSAVE_GIFTS_VERSION || a_length < sizeof(count) || a_intf->ReadRecordData(&count, sizeof(count)) != sizeof(count) || count > GiftRules::MAX_HAD ||
			a_length != sizeof(count) + count * ENTRY) {
			logs::warn("Co-save: a quest gifts record that can't be read (version {}, {} bytes)", a_version, a_length);
			return;
		}
		std::vector<Had> had;
		for (std::uint32_t i = 0; i < count; ++i) {
			std::array<std::uint32_t, 6> forms{};
			std::array<std::uint16_t, 2> narrow{};
			if (a_intf->ReadRecordData(forms.data(), sizeof(forms)) != sizeof(forms) || a_intf->ReadRecordData(narrow.data(), sizeof(narrow)) != sizeof(narrow)) {
				logs::warn("Co-save: the quest gifts record ended early");
				break;
			}
			const auto now = [&](std::uint32_t a_id) {
				RE::FormID resolved = 0;
				return a_id != 0 && a_intf->ResolveFormID(a_id, resolved) ? resolved : 0u;
			};
			Had h;
			h.gift = { .questId = now(forms[0]), .stage = narrow[0], .itemId = now(forms[1]), .count = forms[2], .giver = now(forms[3]), .placed = now(forms[4]),
				.flags = static_cast<std::uint8_t>(narrow[1] & QuestGift::kKnownFlags) };
			h.instead = now(forms[5]);
			const auto from = (narrow[1] >> 8) & 0xF;
			if (h.gift.questId == 0 || h.gift.itemId == 0 || h.gift.count == 0 || h.gift.count > Protocol::MAX_REWARD_COUNT || from > GiftRules::FROM_MAX) {
				continue;  // of a plugin this load order lacks
			}
			h.from = static_cast<From>(from);
			h.waits = (narrow[1] & (1u << 12)) != 0;
			h.due = (narrow[1] & (1u << 13)) != 0;
			had.push_back(h);
		}
		logs::info("Co-save: quest gifts record read ({} gifts)", had.size());
		std::lock_guard guard{ lock };
		book.Load(std::move(had));
	}

	void RevertCoSave()
	{
		std::lock_guard guard{ lock };
		book.Clear();
		stacks.Clear();
		stages.clear();
		toSay.clear();
	}

	std::string Command(std::string_view a_args)
	{
		std::lock_guard guard{ lock };
		if (a_args == "list") {
			std::string out;
			for (const auto& h : book.All()) {
				out += std::format("{}{:08X}:{}:{:08X}:{}:{}", out.empty() ? "" : " ", h.gift.questId, h.gift.stage, h.gift.itemId,
					h.from == From::kOurs ? "ours" : h.from == From::kSession ? "session" : "owed", h.waits ? h.due ? "due" : "waits" : "had");
			}
			return "gifts=" + (out.empty() ? "none"s : out);
		}
		if (!a_args.empty()) {
			return "error: usage: gifts [list]";
		}
		return std::format("known={} waiting={} ours={} said={} heard={} given={} owed={} placed={} dropped={} refused={} full={} last=\"{}\"", book.All().size(), book.Waiting().size(), counts.ours,
			counts.said, counts.heard, counts.given, counts.owed, counts.placed, counts.dropped, counts.refused, counts.full, last);
	}
}
