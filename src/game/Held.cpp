#include "game/Held.h"

#include "ActionLog.h"
#include "DevLine.h"
#include "Text.h"
#include "game/Altars.h"
#include "game/HeldRules.h"
#include "game/Keeps.h"
#include "game/LocalPlayer.h"
#include "game/RemotePlayers.h"
#include "game/WorldObjects.h"
#include "game/WorldRecord.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <format>
#include <map>
#include <mutex>
#include <unordered_map>
#include <utility>

namespace Held
{
	namespace
	{
		using namespace std::chrono_literals;
		using HeldRules::Clock;
		using HeldRules::Each;
		using HeldRules::Who;

		constexpr RE::FormID  PLAYER_REF = 0x14;
		constexpr auto        LOOK_EVERY = 1s;
		constexpr auto        QUIET = 10s;      // no run of ours this long after a use or a friend's word: scripts wait for their animations
		constexpr auto        AGAIN = 15s;      // ... and after one of ours, until the next
		constexpr auto        LISTENS = 2min;   // GetItemCount is looked up this long after a friend's use, or a run of ours
		constexpr auto        LEAST_RUN = 1s;   // a stack begun just now may not be on the engine's lists yet
		constexpr auto        MOST_RUN = 2min;
		constexpr float       IN_DOORWAY = 150.0f;
		constexpr std::size_t MAX_KNOWN = 1024;
		constexpr std::size_t MAX_HAND = 64;

		struct Thing
		{
			std::uint32_t form = 0;  // a kind, or one thing by its reference
			std::uint32_t count = 0;
		};
		// One of ours. The call that begins a script makes its stack (+14BCB20), which has the next number of the engine's count: the
		// stack is one of those made between two looks at the count, and of those only ours is this thing's with our player as its user.
		struct Run
		{
			std::uint32_t      ref = 0;
			std::uint32_t      from = 0;  // the first number it may have
			std::uint32_t      to = 0;    // ... and the first it can't
			HeldRules::Run     told;
			HeldRules::Answers answers;
			bool               real = false;  // something of our player's was moved
			Clock::time_point  begun{};
		};

		std::mutex                                           lock;  // over everything below but the atomics
		Each                                                 each;
		Each                                                 before;  // as it was when a load was begun
		std::vector<Thing>                                   toHand, handBefore;
		std::map<std::uint32_t, Place>                       known;  // by reference, as last read
		std::unordered_map<std::uint32_t, Clock::time_point> quiet;
		std::vector<Run>                                     runs;
		Clock::time_point                                    nextLook{};
		std::uint32_t                                        ourId = 0;
		bool                                                 active = false;
		bool                                                 host = false;
		bool                                                 recordDue = false;
		std::vector<std::uint32_t>                           notOurs;  // who laid what our player just took out: said on the main thread

		std::atomic<Clock::rep> listens{ 0 };

		struct Counts
		{
			std::uint64_t uses = 0, friends = 0, said = 0, heard = 0, runs = 0, handed = 0, refused = 0;
		};
		Counts      counts;
		std::string last = "none";

		void Listen(Clock::time_point a_now) { listens.store((a_now + LISTENS).time_since_epoch().count(), std::memory_order_relaxed); }

		// Under the lock.
		void Hush(std::uint32_t a_ref, Clock::time_point a_until)
		{
			auto& until = quiet[a_ref];
			until = (std::max)(until, a_until);
		}
		void Know(Place a_place)
		{
			if (known.size() < MAX_KNOWN || known.contains(a_place.ref)) {
				known[a_place.ref] = std::move(a_place);
			}
		}
		Run* RunOf(std::uint32_t a_stack)
		{
			const auto it = std::ranges::find_if(runs, [&](const Run& a_r) { return a_stack >= a_r.from && a_stack < a_r.to; });
			return it != runs.end() ? &*it : nullptr;
		}
		void Hand(const Thing& a_thing)
		{
			if (toHand.size() < MAX_HAND) {
				toHand.push_back(a_thing);
			}
		}

		std::uint32_t HeldByPlayer(std::uint32_t a_base)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto base = RE::TESForm::LookupByID<RE::TESBoundObject>(a_base);
			if (!player || !base) {
				return 0;
			}
			const auto all = player->GetInventoryCounts([&](RE::TESBoundObject& a_object) { return &a_object == base; });
			const auto it = all.find(base);
			return it != all.end() && it->second > 0 ? static_cast<std::uint32_t>(it->second) : 0;
		}

		// What a call names, of what the thing may hold.
		struct Named
		{
			std::vector<std::uint32_t> bases;
			std::uint32_t              ref = 0;  // one certain thing
			bool                       list = false;
		};
		Named NamedBy(RE::TESForm* a_form, const Place& a_place)
		{
			Named      out;
			const auto add = [&](RE::TESForm* a_one) {
				const auto ref = a_one ? a_one->As<RE::TESObjectREFR>() : nullptr;
				const auto base = ref ? ref->GetBaseObject() : a_one;
				if (base && std::ranges::find(a_place.bases, base->GetFormID()) != a_place.bases.end()) {
					out.ref = ref && out.ref == 0 ? ref->GetFormID() : out.ref;
					if (std::ranges::find(out.bases, base->GetFormID()) == out.bases.end()) {
						out.bases.push_back(base->GetFormID());
					}
				}
			};
			if (const auto list = a_form ? a_form->As<RE::BGSListForm>() : nullptr) {
				out.list = true;
				for (auto* one : list->forms) {
					add(one);
				}
			} else {
				add(a_form);
			}
			return out;
		}

		bool Loaded(RE::TESObjectREFR* a_ref)
		{
			const auto cell = a_ref ? a_ref->GetParentCell() : nullptr;
			return cell && cell->IsAttached() && a_ref->Is3DLoaded() && !a_ref->IsDisabled() && !a_ref->IsDeleted();
		}

		// Our player is in one of the thing's own load doors (a portal its gem opens), about to walk through it, or still at its far
		// side in the same world: emptied now, it would close, and the way back with it.
		bool AtItsDoor(RE::TESObjectREFR* a_ref)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto links = a_ref->extraList.GetByType<RE::ExtraLinkedRef>();
			if (!player || !links) {
				return false;
			}
			const auto at = player->GetPosition();
			for (const auto& link : links->linkedRefs) {
				const auto leads = link.refr && !link.refr->IsDisabled() ? link.refr->extraList.GetByType<RE::ExtraTeleport>() : nullptr;
				if (!leads) {
					continue;
				}
				const auto here = link.refr->GetPosition().GetDistance(at);
				if (here < IN_DOORWAY) {
					return true;
				}
				const auto other = leads->teleportData ? leads->teleportData->linkedDoor.get() : RE::NiPointer<RE::TESObjectREFR>{};
				const auto world = other ? other->GetWorldspace() : nullptr;
				if (world && world == player->GetWorldspace() && other->GetPosition().GetDistance(at) < here) {
					return true;
				}
			}
			return false;
		}

		std::uint32_t NextStack()
		{
			const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			if (!vm) {
				return 0;
			}
			RE::BSSpinLockGuard guard{ vm->runningStacksLock };
			return vm->nextStackID;
		}

		bool Runs(std::uint32_t a_from, std::uint32_t a_to)
		{
			const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			if (!vm) {
				return false;
			}
			RE::BSSpinLockGuard guard{ vm->runningStacksLock };
			for (auto id = a_from; id < a_to; ++id) {
				if (vm->allRunningStacks.contains(id) || vm->waitingLatentReturns.contains(id)) {
					return true;
				}
			}
			return false;
		}

		// The runs that are over: one told of nothing that moved nothing found the thing empty.
		void EndRuns(Clock::time_point a_now)
		{
			std::vector<Run> all;
			{
				std::lock_guard guard{ lock };
				all = runs;
			}
			for (const auto& run : all) {
				const auto lasted = a_now - run.begun;
				if (lasted < LEAST_RUN || (lasted < MOST_RUN && Runs(run.from, run.to))) {
					continue;
				}
				std::lock_guard guard{ lock };
				const auto      it = std::ranges::find_if(runs, [&](const Run& a_r) { return a_r.from == run.from && a_r.ref == run.ref; });
				if (it != runs.end()) {
					each.Ran(it->ref, it->told, it->answers.Moved());
					runs.erase(it);
				}
			}
		}

		// Brings one thing nearer to the session's word.
		void Begin(std::uint32_t a_ref, Clock::time_point a_now)
		{
			const auto ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_ref);
			if (!Loaded(ref) || AtItsDoor(ref)) {
				return;
			}
			auto place = WorldObjects::HeldAt(ref);
			if (place && std::ranges::any_of(place->bases, [](std::uint32_t a_base) { return WorldObjects::LentToUs(a_base); })) {
				return;  // a friend's, on loan to our player for a moment: it is not to be laid as theirs
			}
			Keeps::BeforeUse();
			const auto from = NextStack();
			HeldRules::Run told;
			{
				std::lock_guard guard{ lock };
				const auto      owes = each.Owes(a_ref);
				if (!owes) {
					return;
				}
				each.Tried(a_ref);
				Hush(a_ref, a_now + AGAIN);
				if (!place) {
					return;  // not to be brought here, and not for ever
				}
				told = *owes;
				Know(*place);
				runs.push_back({ .ref = a_ref, .from = from, .to = 0xFFFFFFFF, .told = told, .answers = HeldRules::Answers{ told }, .begun = a_now });
				Listen(a_now);
				++counts.runs;
				last = std::format("run {:08X}", a_ref);
			}
			ActionLog::Did("run the script of", ref);
			const bool sent = Altars::SendUse(ref, RE::PlayerCharacter::GetSingleton(), place->scripts);
			const auto to = NextStack();
			{
				std::lock_guard guard{ lock };
				if (const auto it = std::ranges::find_if(runs, [&](const Run& a_r) { return a_r.ref == a_ref && a_r.from == from; }); it != runs.end()) {
					it->to = to;
				}
			}
			logs::info("Held: {:08X} is run once more for the session's word: {}{}", a_ref, told.count != 0 ? std::format("{:08X} lies in it", told.base) : "it is empty",
				sent ? "" : " (the script engine took no call)");
		}

		void Settle(Clock::time_point a_now)
		{
			EndRuns(a_now);
			std::vector<Thing>         hand;
			std::vector<std::uint32_t> open, theirs;
			{
				std::lock_guard guard{ lock };
				hand = std::exchange(toHand, {});
				theirs = std::exchange(notOurs, {});
				if (a_now >= nextLook) {
					nextLook = a_now + LOOK_EVERY;
					std::erase_if(quiet, [&](const auto& a_q) { return a_q.second <= a_now; });
					open = each.Open();
					std::erase_if(open, [&](std::uint32_t a_ref) { return quiet.contains(a_ref) || std::ranges::find(runs, a_ref, &Run::ref) != runs.end(); });
				}
			}
			for (const auto by : theirs) {
				const auto name = by != 0 ? RemotePlayers::NameOf(by) : std::string{};
				RE::SendHUDMessage::ShowHUDMessage(Text::Format("held.theirs", { { "player", name.empty() ? Text::Get("talk.another") : name } }).c_str());
			}
			for (const auto& one : hand) {
				const auto form = RE::TESForm::LookupByID(one.form);
				const auto thing = form ? form->As<RE::TESObjectREFR>() : nullptr;
				const bool done = !form || (thing ? Keeps::HandOver(thing) : Keeps::Hand(form, one.count, nullptr));
				std::lock_guard guard{ lock };
				if (!done) {
					Hand(one);  // the script engine took no call: again next tick
				} else if (form) {
					++counts.handed;
					logs::info("Held: {:08X} came out for a friend, and is our player's own: handed to them", one.form);
				}
			}
			if (!WorldRecord::OldWorld()) {
				for (const auto ref : open) {
					Begin(ref, a_now);
				}
			}
		}

		void ForgetRuns()  // under the lock: a stack's number says nothing after a load
		{
			runs.clear();
			known.clear();
			quiet.clear();
			notOurs.clear();
			listens.store(0, std::memory_order_relaxed);
		}

		// A friend's stand-in is the user. It holds what the friend held, on loan; of our player's nothing is counted, taken or given:
		// the session's word brings the rest, by a run of ours.
		std::optional<Verdict> JudgeFriends(const Call& a_call, const Place& a_place, const Named& a_named, std::uint32_t a_on)  // under the lock
		{
			if (a_named.bases.empty() || (a_on != PLAYER_REF && a_on != a_call.user)) {
				return std::nullopt;
			}
			const auto base = a_place.certain ? a_place.bases.front() : a_named.bases.front();
			switch (a_call.act) {
			case Act::kCount:
				return a_on == PLAYER_REF ? std::optional{ Verdict{ .made = false } } : std::nullopt;
			case Act::kTake:
				if (a_on == PLAYER_REF) {
					return Verdict{ .made = false };
				}
				each.Moved(a_place.ref, base, a_place.cell, true, false, Who::kNobody, Clock::now());
				return Verdict{};
			case Act::kGive:
				if (each.GivesUs(a_place.ref, a_place.certain)) {
					Hand({ a_named.ref != 0 ? a_named.ref : a_named.bases.front(), 1 });
				}
				each.Moved(a_place.ref, base, a_place.cell, false, false, Who::kNobody, Clock::now());
				return Verdict{ .made = false };
			}
			return std::nullopt;
		}

		std::optional<Verdict> JudgeOwn(Run& a_run, const Call& a_call, const Place& a_place, const Named& a_named, std::uint32_t a_has)  // under the lock
		{
			using Do = HeldRules::Answers::Do;
			const bool laid = a_run.told.count == 0 ? !a_named.bases.empty() :
			                                          !a_named.bases.empty() && (a_place.certain || std::ranges::find(a_named.bases, a_run.told.base) != a_named.bases.end());
			const auto base = a_place.certain ? a_place.bases.front() : a_named.bases.empty() ? 0 : laid && a_run.told.count != 0 ? a_run.told.base : a_named.bases.front();
			switch (a_call.act) {
			case Act::kCount:
				{
					const auto say = a_run.answers.Count(laid, a_named.ref != 0 && !a_named.list, a_has);
					return say.does == Do::kGame ? Verdict{} : Verdict{ .made = false, .answer = static_cast<std::int32_t>(say.count) };
				}
			case Act::kTake:
				{
					const auto say = a_run.answers.Take(laid, a_has);
					if (say.count != 0) {
						const bool own = say.does == Do::kGame;
						a_run.real = a_run.real || own;
						each.Moved(a_place.ref, base, a_place.cell, true, own, Who::kNobody, Clock::now());
					}
					return Verdict{ .made = say.does == Do::kGame };
				}
			case Act::kGive:
				{
					const bool any = !a_named.bases.empty();
					const auto say = a_run.answers.Give(any, each.GivesUs(a_place.ref, a_place.certain));
					if (say.count != 0) {
						a_run.real = a_run.real || say.does == Do::kGame;
						each.Moved(a_place.ref, a_place.certain ? a_place.bases.front() : a_named.bases.front(), a_place.cell, false, false, Who::kNobody, Clock::now());
					}
					return Verdict{ .made = say.does == Do::kGame };
				}
			}
			return std::nullopt;
		}

		std::optional<Verdict> JudgeOurs(const Call& a_call, const Place& a_place, const Named& a_named, std::uint32_t a_has)  // under the lock
		{
			if (a_named.bases.empty() || a_call.act == Act::kCount) {
				return std::nullopt;
			}
			const auto now = Clock::now();
			const auto base = a_place.certain ? a_place.bases.front() : a_named.bases.front();
			Hush(a_place.ref, now + QUIET);
			++counts.uses;
			if (a_call.act == Act::kTake) {
				each.Moved(a_place.ref, base, a_place.cell, true, a_has != 0, Who::kOurs, now);
				last = std::format("ours {:08X} took {:08X}", a_place.ref, base);
				return Verdict{};
			}
			const bool ours = each.GivesUs(a_place.ref, a_place.certain);
			if (!ours) {
				++counts.refused;
				notOurs.push_back(each.LaidBy(a_place.ref));
				logs::info("Held: our player took {:08X} out of {:08X}, which a friend had laid: it is back in their own game, and not given here", base, a_place.ref);
			}
			each.Moved(a_place.ref, base, a_place.cell, false, false, Who::kOurs, now);
			last = std::format("ours {:08X} {} {:08X}", a_place.ref, ours ? "gave" : "gave back to a friend", base);
			return Verdict{ .made = ours };
		}
	}

	void OurUse(Place a_place)
	{
		std::lock_guard guard{ lock };
		Hush(a_place.ref, Clock::now() + QUIET);
		Know(std::move(a_place));
	}

	void FriendsUse(Place a_place)
	{
		std::lock_guard guard{ lock };
		const auto      now = Clock::now();
		Hush(a_place.ref, now + QUIET);
		Know(std::move(a_place));
		Listen(now);
		++counts.friends;
	}

	bool Answers() { return Clock::now().time_since_epoch().count() < listens.load(std::memory_order_relaxed); }

	bool Own(std::uint32_t a_stack, std::uint32_t a_object, std::uint32_t a_user)
	{
		if (!Answers() || a_user != PLAYER_REF) {
			return false;
		}
		std::lock_guard guard{ lock };
		const auto      run = RunOf(a_stack);
		return run && run->ref == a_object;
	}

	bool Shows(std::uint32_t a_stack, bool a_box)
	{
		std::lock_guard guard{ lock };
		const auto      run = RunOf(a_stack);
		return !run || (!a_box && run->real);
	}

	std::optional<Verdict> Judge(const Call& a_call)
	{
		const auto on = a_call.on ? a_call.on->GetFormID() : 0;
		if (a_call.object == 0 || (on != PLAYER_REF && !a_call.friends)) {
			return std::nullopt;
		}
		const bool           own = !a_call.friends && Own(a_call.stack, a_call.object, a_call.user);
		std::optional<Place> place;
		bool                 stands = false;
		{
			std::lock_guard guard{ lock };
			if (const auto it = known.find(a_call.object); it != known.end()) {
				place = it->second;
			}
			stands = each.Knows(a_call.object);
		}
		if (!own && !a_call.friends && a_call.user != PLAYER_REF) {
			return std::nullopt;
		}
		if (!place && stands) {  // a script a save caught halfway goes on: nobody used the thing in this world yet
			place = WorldObjects::HeldAt(RE::TESForm::LookupByID<RE::TESObjectREFR>(a_call.object));
		}
		if (!place || place->bases.empty()) {
			return std::nullopt;
		}
		const auto    named = NamedBy(a_call.form, *place);
		std::uint32_t has = 0;
		if (!a_call.friends) {
			for (const auto base : place->certain ? place->bases : named.bases) {
				has += HeldByPlayer(base);
			}
		}
		std::lock_guard guard{ lock };
		if (a_call.friends) {
			return JudgeFriends(a_call, *place, named, on);
		}
		if (own) {
			const auto run = RunOf(a_call.stack);
			return run ? JudgeOwn(*run, a_call, *place, named, has) : std::nullopt;
		}
		return JudgeOurs(a_call, *place, named, has);
	}

	void Welcomed(std::uint32_t a_playerId, bool a_host)
	{
		std::lock_guard guard{ lock };
		ourId = a_playerId;
		active = true;
		host = a_host;
		recordDue = false;
		each.Session(true);
	}

	void Heard(const Protocol::AltarBatch& a_batch)
	{
		std::lock_guard guard{ lock };
		if (!active) {
			return;
		}
		const auto now = Clock::now();
		for (const auto& word : a_batch.altars) {
			if (!word.each) {
				continue;
			}
			++counts.heard;
			each.Heard(word, word.playerId == ourId, a_batch.all, now);
			if (!a_batch.all && word.playerId != ourId) {
				Hush(word.ref, now + QUIET);  // the friend's use may still be on its way to being made here by their stand-in
			}
			logs::info("Held: the session has {:08X} {}", word.ref, word.things.empty() ? "empty" : std::format("full, of {:08X}", word.things.front().base));
		}
		recordDue = recordDue || (a_batch.last && host);
	}

	void HostWorldNew()
	{
		std::lock_guard guard{ lock };
		each.Session(active);
	}

	void Clear()
	{
		std::lock_guard guard{ lock };
		each.Session(false);
		active = false;
		host = false;
		recordDue = false;
		ourId = 0;
	}

	void Frame(const SendFn& a_send)
	{
		if (!LocalPlayer::InWorld()) {
			return;
		}
		const auto now = Clock::now();
		if (!WorldRecord::OldWorld()) {
			std::vector<Protocol::Altar> news, record;
			{
				std::lock_guard guard{ lock };
				news = each.Say(now);
				if (std::exchange(recordDue, false)) {
					record = each.Record();
				}
				counts.said += news.size() + record.size();
			}
			for (const auto& one : news) {
				logs::info("Held: our player {} {:08X}: the session is told", one.things.empty() ? "emptied" : "filled", one.ref);
			}
			for (auto& packet : Protocol::AltarBatches(news, Protocol::MessageType::kAltars)) {
				a_send(std::move(packet));
			}
			for (auto& packet : Protocol::AltarBatches(record, Protocol::MessageType::kAltars, true)) {
				a_send(std::move(packet));
			}
		}
		Settle(now);
	}

	void Alone()
	{
		if (!LocalPlayer::InWorld()) {
			return;
		}
		const auto now = Clock::now();
		{
			std::lock_guard guard{ lock };
			(void)each.Say(now);  // told to nobody: a use is over all the same
		}
		Settle(now);
	}

	void BeforeLoad()
	{
		std::lock_guard guard{ lock };
		before = each;
		handBefore = toHand;
	}

	void AfterLoad(bool a_worked)
	{
		std::lock_guard guard{ lock };
		if (!a_worked) {
			each = before;  // SKSE's revert came, and no save after it
			toHand = handBefore;
		}
		before.Clear();
		handBefore.clear();
		recordDue = false;
		each.Session(active);  // the session's words are asked for again (Altars)
		ForgetRuns();
	}

	void WriteCoSave(SKSE::SerializationInterface* a_intf)
	{
		std::vector<std::uint8_t> bytes;
		{
			std::lock_guard guard{ lock };
			if (each.Size() == 0 && toHand.empty()) {
				return;
			}
			const auto put = [&](std::uint32_t a_n) {
				for (int i = 0; i < 4; ++i) {
					bytes.push_back(static_cast<std::uint8_t>(a_n >> (8 * i)));
				}
			};
			put(static_cast<std::uint32_t>(toHand.size()));
			for (const auto& one : toHand) {
				put(one.form);
				put(one.count);
			}
			const auto rest = each.Save();
			bytes.insert(bytes.end(), rest.begin(), rest.end());
		}
		if (!a_intf->OpenRecord(COSAVE_HELD, COSAVE_HELD_VERSION) || !a_intf->WriteRecordData(bytes.data(), static_cast<std::uint32_t>(bytes.size()))) {
			logs::warn("Co-save: could not write how the things that hold an item stand");
		}
	}

	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		constexpr std::size_t     MOST = Each::MAX_BYTES + 4 + 8 * MAX_HAND;
		std::vector<std::uint8_t> bytes;
		if (a_version == COSAVE_HELD_VERSION && a_length <= MOST) {
			bytes.resize(a_length);
			bytes.resize((std::min)(a_intf->ReadRecordData(bytes.data(), a_length), a_length));
		}
		const auto now = [&](std::uint32_t a_saved) -> std::uint32_t {
			RE::FormID id = 0;
			return a_intf->ResolveFormID(a_saved, id) ? id : 0;
		};
		std::size_t at = 0;
		const auto  get = [&]() -> std::uint32_t {
            if (bytes.size() - at < 4) {
                at = bytes.size();
                return 0;
            }
            std::uint32_t n = 0;
            for (int i = 0; i < 4; ++i) {
                n |= static_cast<std::uint32_t>(bytes[at++]) << (8 * i);
            }
            return n;
		};
		std::vector<Thing> hand;
		const auto         count = get();
		for (std::uint32_t i = 0; i < count && at < bytes.size(); ++i) {
			const auto form = get();
			const auto many = get();
			if (const auto id = form != 0 ? now(form) : 0; id != 0 && many != 0 && hand.size() < MAX_HAND) {
				hand.push_back({ id, many });
			}
		}
		std::lock_guard guard{ lock };
		if (!each.Load({ bytes.begin() + static_cast<std::ptrdiff_t>(at), bytes.end() }, now)) {
			logs::warn("Co-save: the record of the things that hold an item can't be read (version {}, {} bytes): it starts empty", a_version, a_length);
		} else {
			logs::info("Co-save: {} thing(s) that hold an item, {} to hand to our player", each.Size(), hand.size());
		}
		toHand = std::move(hand);
	}

	void RevertCoSave()
	{
		std::lock_guard guard{ lock };
		each.Clear();
		toHand.clear();
		ForgetRuns();
	}

	std::string Command(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		const auto describe = [](const Place& a_place) {
			std::string bases, scripts;
			for (const auto base : a_place.bases) {
				bases += std::format("{}{:08X}", bases.empty() ? "" : ",", base);
			}
			for (const auto& script : a_place.scripts) {
				scripts += (scripts.empty() ? "" : ",") + script;
			}
			return std::format("held={:08X} holds={} certain={} scripts={}", a_place.ref, bases, a_place.certain ? 1 : 0, scripts);
		};
		if (words.empty()) {
			std::lock_guard guard{ lock };
			return std::format("things={} uses={} friends={} said={} heard={} runs={} running={} handed={} notGiven={} toHand={} last={}", each.Size(), counts.uses, counts.friends,
				counts.said, counts.heard, counts.runs, runs.size(), counts.handed, counts.refused, toHand.size(), last);
		}
		if (words.size() == 1 && words[0] == "all") {
			const auto all = WorldObjects::HeldThings();
			for (const auto& one : all) {
				logs::info("Held: {}", describe(one));
			}
			return std::format("things={} (each is in the log)", all.size());
		}
		std::uint32_t id = 0;
		if (words.size() == 1) {
			const auto [end, error] = std::from_chars(words[0].data(), words[0].data() + words[0].size(), id, 16);
			id = error == std::errc{} && end == words[0].data() + words[0].size() ? id : 0;
		}
		const auto ref = id != 0 ? RE::TESForm::LookupByID<RE::TESObjectREFR>(id) : nullptr;
		if (!ref) {
			return "error: usage: held [all | <ref hex>]";
		}
		const auto place = WorldObjects::HeldAt(ref);
		if (!place) {
			return "held=none";
		}
		const auto      said = [](std::optional<bool> a_full) { return !a_full ? "unknown" : *a_full ? "full" : "empty"; };
		std::lock_guard guard{ lock };
		return std::format("{} here={} own={} session={} by={} owes={}", describe(*place), said(each.Full(id)), each.Full(id) == true && each.GivesUs(id, false) ? 1 : 0, said(each.WordOf(id)),
			each.LaidBy(id), each.Owes(id) ? 1 : 0);
	}
}
