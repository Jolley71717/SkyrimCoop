#include "game/QuestGifts.h"

#include "TaughtRows.h"

#include "FormIds.h"
#include "game/GameThread.h"
#include "game/Keeps.h"
#include "game/LocalPlayer.h"
#include "game/LootSync.h"
#include "game/QuestSync.h"
#include "game/RewardRules.h"
#include "net/FormsCommand.h"

#include <array>
#include <map>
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
		GiftRules::ToSay                                 toSay;   // our player's own, not said yet
		std::set<std::pair<std::uint32_t, std::uint16_t>> stages;  // done, or left out for good, here since the world was loaded
		std::set<std::pair<std::uint32_t, std::uint16_t>> passed;  // ... and those our world went past another way
		bool                                             recordLost = false;  // the save's record of all this could not be read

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
			std::uint64_t taught = 0;    // words and spells a talk of ours taught, with a stage
			std::uint64_t learned = 0;   // ... of a friend's talk, here
		};
		Counts      counts;
		std::string last = "none";

		// Put in the world for them to take, not given.
		bool InWorld(const QuestGift& a_gift) { return a_gift.placed != 0 && (a_gift.flags & QuestGift::kItself) == 0; }

		// Under the lock.
		void Took(const QuestGift& a_gift, Clock::time_point a_sayAt)
		{
			if (!book.Ours(a_gift)) {
				return;
			}
			++counts.ours;
			last = std::format("ours {:08X} {} {:08X}", a_gift.questId, a_gift.stage, a_gift.itemId);
			logs::info("Gifts: an object ({:08X}) {} {:08X} x{} {} our player as it set stage {} of quest {:08X}", a_gift.giver, InWorld(a_gift) ? "put" : "gave", a_gift.itemId,
				a_gift.count, InWorld(a_gift) ? "in the world for" : "to", a_gift.stage, a_gift.questId);
			toSay.Add(a_gift, a_sayAt);
		}

		// Whether that quest teaches it (TaughtRows).
		bool TaughtBy(std::uint32_t a_quest, const RE::TESForm* a_form)
		{
			const auto quest = RE::TESForm::LookupByID<RE::TESQuest>(a_quest);
			const auto of = quest ? quest->GetFile(0) : nullptr;
			const auto from = a_form ? a_form->GetFile(0) : nullptr;
			return of && from && TaughtRows::Teaches(of->GetFilename(), quest->GetLocalFormID(), from->GetFilename(), a_form->GetLocalFormID());
		}

		// Under the lock: the same of what a talk taught them.
		void Learned(const QuestGift& a_gift, Clock::time_point a_sayAt)
		{
			if (!TaughtBy(a_gift.questId, RE::TESForm::LookupByID(a_gift.itemId)) || !book.Ours(a_gift)) {
				return;
			}
			++counts.taught;
			last = std::format("taught {:08X} {} {:08X}", a_gift.questId, a_gift.stage, a_gift.itemId);
			logs::info("Gifts: a talk taught our player {:08X} (level {}) as it set stage {} of quest {:08X}", a_gift.itemId, a_gift.count, a_gift.stage, a_gift.questId);
			toSay.Add(a_gift, a_sayAt);
		}

		bool Teaches(const RE::TESForm* a_form) { return a_form && (a_form->GetFormType() == RE::FormType::WordOfPower || a_form->GetFormType() == RE::FormType::Spell); }

		constexpr auto                             SPELL_AGAIN = 5s;
		std::map<std::uint32_t, Clock::time_point> spellsAsked;  // the tick's alone

		// What a friend was taught, taught our player. True: they know it. The script engine takes its time over it, so it is
		// asked for again until the game says so.
		bool Learn(RE::TESForm* a_form, const QuestGift& a_gift)
		{
			if (const auto word = a_form->As<RE::TESWordOfPower>()) {
				return QuestSync::TeachWord(word, a_gift.count >= GiftRules::WORD_UNLOCKED, a_gift.questId, a_gift.stage);
			}
			const auto spell = a_form->As<RE::SpellItem>();
			const auto player = RE::PlayerCharacter::GetSingleton();
			if (!spell || (player && player->HasSpell(spell))) {
				return true;
			}
			const auto now = Clock::now();
			if (const auto it = spellsAsked.find(a_gift.itemId); (it == spellsAsked.end() || now - it->second >= SPELL_AGAIN) && Keeps::AddSpell(spell)) {
				spellsAsked[a_gift.itemId] = now;
			}
			return false;
		}

		std::uint32_t Named(std::uint32_t a_id) { return FormIds::IsRuntime(a_id) ? 0 : a_id; }

		// A thing a player can carry, or a list one is drawn from; no key, as with every reward.
		bool Sharable(const RE::TESForm* a_form)
		{
			return a_form && !FormIds::IsRuntime(a_form->GetFormID()) &&
			       (a_form->GetFormType() == RE::FormType::LeveledItem || RewardRules::KindShared(LootSync::KindOf(a_form)));
		}

		// The references of that base the quest's aliases hold, this game's own, a_most at most.
		std::vector<RE::NiPointer<RE::TESObjectREFR>> AliasThings(std::uint32_t a_quest, const RE::TESForm* a_base, std::size_t a_most)
		{
			std::vector<RE::NiPointer<RE::TESObjectREFR>> out;
			const auto                                    quest = RE::TESForm::LookupByID<RE::TESQuest>(a_quest);
			if (!quest) {
				return out;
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
				if (ref && ref->GetBaseObject() == a_base && !ref->IsDeleted() && (ref->GetFormFlags() & RE::TESForm::RecordFlags::kTemporary) == 0 && out.size() < a_most &&
					std::ranges::find(out, ref) == out.end()) {
					out.push_back(ref);
				}
			}
			return out;
		}

		// Whether our player carries a_form, or one of what a list draws from.
		bool Carries(const RE::TESForm* a_form)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			if (!player || !a_form) {
				return false;
			}
			std::set<const RE::TESForm*> wanted{ a_form };
			std::vector<const RE::TESForm*> open{ a_form };
			while (!open.empty()) {
				const auto form = open.back();
				open.pop_back();
				if (const auto list = form->As<RE::TESLevItem>()) {
					for (const auto& entry : list->entries) {
						if (entry.form && wanted.size() < 256 && wanted.insert(entry.form).second) {
							open.push_back(entry.form);
						}
					}
				}
			}
			const auto held = player->GetInventoryCounts([&](RE::TESBoundObject& a_object) { return wanted.contains(&a_object); });
			return std::ranges::any_of(held, [](const auto& a_one) { return a_one.second > 0; });
		}

		// False: the script engine took no call; asked again next tick.
		bool Give(const Had& a_had)
		{
			const auto& gift = a_had.gift;
			const auto  base = RE::TESForm::LookupByID(gift.itemId);
			if (!base) {
				return true;  // not in this game: nothing to give, ever
			}
			if (Teaches(base)) {
				return Learn(base, gift);
			}
			if (gift.placed != 0) {
				if (const auto ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(gift.placed); ref && !ref->IsDeleted()) {
					return !InWorld(gift) ? Keeps::HandOver(ref) : !ref->IsDisabled() || Keeps::Enable(ref);
				}
			}
			std::uint32_t handed = 0;
			if ((gift.flags & QuestGift::kFromAlias) != 0) {
				for (const auto& ref : AliasThings(gift.questId, base, gift.count)) {
					if (!Keeps::HandOver(ref.get())) {
						break;
					}
					++handed;
				}
				if (handed == gift.count) {
					return true;
				}
			}
			// what is left of it as one of the kind; once a part was given the rest is not asked for again
			return Keeps::Hand(base, gift.count - handed, a_had.instead ? RE::TESForm::LookupByID(a_had.instead) : nullptr) || handed != 0;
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
		const auto      now = Clock::now();
		if (const auto whole = stacks.Gave(a_stack, gift, now)) {
			Took(*whole, now + GiftRules::MORE_WAIT);
		}
	}

	void Placed(std::uint32_t a_stack, std::uint32_t a_giver, std::uint32_t a_placed, std::uint32_t a_item)
	{
		if (FormIds::IsRuntime(a_placed) || !Sharable(RE::TESForm::LookupByID(a_item))) {
			return;
		}
		std::lock_guard guard{ lock };
		const auto      now = Clock::now();
		if (const auto whole = stacks.Gave(a_stack, { .itemId = a_item, .giver = Named(a_giver), .placed = a_placed }, now)) {
			Took(*whole, now);
		}
	}

	void TookAway(std::uint32_t a_stack, std::uint32_t a_placed)
	{
		std::lock_guard guard{ lock };
		if (stacks.TookAway(a_stack, a_placed)) {
			logs::info("Gifts: {:08X} was put in the world and taken out again before its stage: only shown, no gift", a_placed);
		}
	}

	void Set(std::uint32_t a_stack, std::uint32_t a_quest, std::uint16_t a_stage)
	{
		std::lock_guard guard{ lock };
		const auto      now = Clock::now();
		for (const auto& gift : stacks.Set(a_stack, a_quest, a_stage, now)) {
			if (Teaches(RE::TESForm::LookupByID(gift.itemId))) {
				Learned(gift, now + GiftRules::MORE_WAIT);  // a word may be unlocked after the stage
			} else {
				Took(gift, now);
			}
		}
	}

	void Taught(std::uint32_t a_stack, std::uint32_t a_form, std::uint32_t a_level)
	{
		const auto form = RE::TESForm::LookupByID(a_form);
		if (!Teaches(form) || FormIds::IsRuntime(a_form)) {
			return;
		}
		std::lock_guard guard{ lock };
		const auto      now = Clock::now();
		if (const auto whole = stacks.Gave(a_stack, { .itemId = a_form, .count = a_level }, now, GiftRules::More::kLevel)) {
			Learned(*whole, now + GiftRules::MORE_WAIT);
		}
	}

	void OursAlone(std::uint32_t a_stack)
	{
		std::lock_guard guard{ lock };
		for (const auto& gift : stacks.OursAlone(a_stack, Clock::now())) {
			book.TakeBack(gift);
			toSay.Drop(gift);
			logs::info("Gifts: {:08X}, taught in a talk with stage {} of quest {:08X}, is our player's alone: they paid for it, or it goes with what they became", gift.itemId, gift.stage, gift.questId);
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
		passed.erase({ a_quest, a_stage });
		book.StageHad(a_quest, a_stage);
	}

	void StagePassed(std::uint32_t a_quest, std::uint16_t a_stage)
	{
		std::lock_guard guard{ lock };
		if (stages.contains({ a_quest, a_stage })) {
			return;  // done or left out here before our world went on
		}
		passed.emplace(a_quest, a_stage);
		if (const auto n = book.StagePassed(a_quest, a_stage); n != 0) {
			counts.dropped += n;
			logs::info("Gifts: {} of stage {} of quest {:08X} not given here: our world went past that stage another way", n, a_stage, a_quest);
		}
	}

	void BeforeStage(std::uint32_t a_quest, std::uint16_t a_stage)
	{
		std::vector<Had> waiting;
		{
			std::lock_guard guard{ lock };
			waiting = book.Waiting();
		}
		const auto here = waiting.empty() ? GiftRules::StageHere{} : QuestSync::StageHere(a_quest, a_stage);
		std::erase_if(waiting, [&](const Had& a_h) { return !GiftRules::GoesBefore(a_h, a_quest, a_stage, here); });
		if (waiting.empty() || !CanGive()) {
			return;
		}
		for (const auto& had : waiting) {
			const auto base = RE::TESForm::LookupByID(had.gift.itemId);
			if (!base || AliasThings(a_quest, base, 1).empty() || !Give(had)) {
				continue;  // given once the stage is made, one of its kind
			}
			std::lock_guard guard{ lock };
			book.Given(had.gift);
			++counts.given;
			last = std::format("given {:08X} {} {:08X}", a_quest, a_stage, had.gift.itemId);
			logs::info("Gifts: {:08X} x{} given to our player for stage {} of quest {:08X}, which a friend set at the object that gives it: the quest's own, before the stage is made here", had.gift.itemId,
				had.gift.count, a_stage, a_quest);
		}
	}

	void Owe(std::uint32_t a_quest, std::uint16_t a_stage, std::uint32_t a_item, std::uint32_t a_count, std::uint32_t a_instead)
	{
		const bool      has = Carries(RE::TESForm::LookupByID(a_item));
		std::lock_guard guard{ lock };
		switch (book.Owe({ .questId = a_quest, .stage = a_stage, .itemId = a_item, .count = a_count }, a_instead, has, recordLost)) {
		case GiftRules::Owing::kOwed:
			logs::info("Gifts: stage {} of quest {:08X} was left out here and gives {:08X} x{}: owed to our player", a_stage, a_quest, a_item, a_count);
			break;
		case GiftRules::Owing::kHas:
			logs::info("Gifts: stage {} of quest {:08X} was left out here and gives {:08X} x{}: our player carries one, so nothing is owed", a_stage, a_quest, a_item, a_count);
			break;
		case GiftRules::Owing::kLost:
			logs::warn("Gifts: stage {} of quest {:08X} was left out here and gives {:08X} x{}: not given, as this save's record of what our player had could not be read and it could be their second",
				a_stage, a_quest, a_item, a_count);
			break;
		case GiftRules::Owing::kKnown:
			break;
		}
	}

	void SayWorld(const SendFn& a_send)
	{
		std::vector<QuestGift> world;
		{
			std::lock_guard guard{ lock };
			world = book.World();
			toSay.Clear();  // in it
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
			say = toSay.Take(Clock::now());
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
			if (Teaches(RE::TESForm::LookupByID(gift.itemId))) {
				++counts.learned;
				last = std::format("learned {:08X} {} {:08X}", gift.questId, gift.stage, gift.itemId);
				logs::info("Gifts: our player knows {:08X}, which a friend was taught in a talk as it set stage {} of quest {:08X}", gift.itemId, gift.stage, gift.questId);
				continue;
			}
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
			if (const auto form = RE::TESForm::LookupByID(gift.itemId); Teaches(form) && (gift.placed != 0 || !TaughtBy(gift.questId, form))) {
				++counts.dropped;
				continue;  // only what the quest itself gives is given
			}
			kept.push_back(gift);
		}
		std::lock_guard guard{ lock };
		for (const auto& gift : kept) {
			++counts.heard;
			if (passed.contains({ gift.questId, gift.stage })) {
				++counts.dropped;  // the stage's own word came first
				logs::info("Gifts: 1 of stage {} of quest {:08X} not given here: our world went past that stage another way", gift.stage, gift.questId);
				continue;
			}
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
		toSay.Clear();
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
			GameThread::SaveFailed();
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
		{
			std::lock_guard guard{ lock };
			recordLost = true;  // until it is read to its end
		}
		if (a_version != COSAVE_GIFTS_VERSION || a_length < sizeof(count) || a_intf->ReadRecordData(&count, sizeof(count)) != sizeof(count) || count > GiftRules::MAX_HAD ||
			a_length != sizeof(count) + count * ENTRY) {
			logs::warn("Co-save: a quest gifts record that can't be read (version {}, {} bytes)", a_version, a_length);
			return;
		}
		std::vector<Had> had;
		bool             whole = true;
		for (std::uint32_t i = 0; i < count; ++i) {
			std::array<std::uint32_t, 6> forms{};
			std::array<std::uint16_t, 2> narrow{};
			if (a_intf->ReadRecordData(forms.data(), sizeof(forms)) != sizeof(forms) || a_intf->ReadRecordData(narrow.data(), sizeof(narrow)) != sizeof(narrow)) {
				logs::warn("Co-save: the quest gifts record ended early");
				whole = false;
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
		recordLost = !whole;
	}

	void RevertCoSave()
	{
		std::lock_guard guard{ lock };
		spellsAsked.clear();
		book.Clear();
		stacks.Clear();
		stages.clear();
		passed.clear();
		recordLost = false;
		toSay.Clear();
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
		if (a_args.starts_with("word ")) {  // whether our player knows a word of power
			const auto id = FormsCommand::ParseHex(a_args.substr(5));
			const auto word = id ? RE::TESForm::LookupByID<RE::TESWordOfPower>(*id) : nullptr;
			return word ? std::format("word={:08X} known={}", word->GetFormID(), word->GetKnown() ? 1 : 0) : "error: no such word"s;
		}
		if (!a_args.empty()) {
			return "error: usage: gifts [list | word <hex id>]";
		}
		return std::format("known={} waiting={} ours={} said={} heard={} given={} owed={} placed={} dropped={} refused={} full={} taught={} learned={} last=\"{}\"", book.All().size(), book.Waiting().size(), counts.ours,
			counts.said, counts.heard, counts.given, counts.owed, counts.placed, counts.dropped, counts.refused, counts.full, counts.taught, counts.learned, last);
	}
}
