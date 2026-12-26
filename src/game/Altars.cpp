#include "game/Altars.h"

#include "DevLine.h"
#include "FormIds.h"
#include "game/AltarRules.h"
#include "game/Keeps.h"
#include "game/LocalPlayer.h"
#include "game/RemotePlayers.h"
#include "game/WorldObjects.h"
#include "game/WorldRecord.h"

#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <mutex>
#include <set>
#include <unordered_map>
#include <utility>

namespace Altars
{
	namespace
	{
		using namespace std::chrono_literals;
		using Clock = std::chrono::steady_clock;
		using AltarRules::Held;
		using AltarRules::Laid;
		using Who = Laid::Who;

		constexpr RE::FormID  PLAYER_REF = 0x14;
		constexpr auto        LOOK_EVERY = 1s;
		constexpr auto        QUIET = 10s;    // no run of our own this long after a use, a call or a friend's word: the scripts wait for their animations
		constexpr auto        AGAIN = 15s;    // ... and after one of our own, until the next
		constexpr auto        LISTENS = 2min; // GetItemCount is looked up this long after a friend's use, or a run of our own
		constexpr std::size_t MAX_KNOWN = 64;

		std::mutex                                           lock;  // over everything below but the atomics
		AltarRules::Uses                                     uses;
		AltarRules::Passed                                   passed;
		Laid                                                 laid;
		Laid                                                 before;         // as it was when a load was begun
		Laid::Things                                         handBefore;
		std::vector<AltarRules::Uses::Going>                 going;          // runs the loaded save caught halfway, begun again once it is loaded
		std::vector<Place>                                   known;          // what our player used lately
		std::unordered_map<std::uint32_t, Clock::time_point> quiet;          // by altar: no run of our own until then
		std::set<std::uint32_t>                              undone;         // our last changes there, which a load took back: to be said
		Laid::Things                                         toHand;         // our player's own, that an altar gave in nobody's run: a form, or one thing by its reference
		Clock::time_point                                    nextLook{};
		std::uint32_t                                        ourId = 0;
		bool                                                 active = false;  // in a session and let in
		bool                                                 host = false;
		bool                                                 askDue = false;
		bool                                                 loaded = false;     // a load since the session last said all it has
		bool                                                 recordDue = false;  // the host's: once the session has said all it has

		std::atomic<bool>       inSession{ false };
		std::atomic<Clock::rep> listens{ 0 };

		struct Counts
		{
			std::uint64_t answered = 0;  // calls of friends' runs told of what the friend held
			std::uint64_t said = 0;
			std::uint64_t heard = 0;
			std::uint64_t runs = 0;      // our own, to bring an altar to the word
			std::uint64_t handed = 0;    // our player's own, handed back
			std::uint64_t owed = 0;      // taken out of an altar of ours by a friend's use, and owed back to it
		};
		Counts      counts;
		std::string last = "none";

		void Listen(Clock::time_point a_now) { listens.store((a_now + LISTENS).time_since_epoch().count(), std::memory_order_relaxed); }

		// Under the lock.
		void Hush(std::uint32_t a_altar, Clock::time_point a_until)
		{
			auto& until = quiet[a_altar];
			until = (std::max)(until, a_until);
		}

		constexpr std::size_t MAX_GOING = 64;
		constexpr std::size_t MAX_TOLD = 64;  // forms one of them is told of

		// A user is noted by number, and a stand-in's says nothing after a load: its run names none then.
		std::vector<AltarRules::Uses::Going> UnderWay(Clock::time_point a_now)  // under the lock
		{
			auto out = uses.UnderWay();
			std::erase_if(out, [&](const auto& a_g) {
				const auto it = quiet.find(a_g.altar);
				return it == quiet.end() || it->second <= a_now;  // long over
			});
			for (auto& one : out) {
				if (FormIds::IsRuntime(one.user)) {
					one.user = 0;
				}
			}
			if (out.size() > MAX_GOING) {
				out.resize(MAX_GOING);
			}
			return out;
		}

		// The forms a call names: a form, or each one of a list. None for a reference: that is one thing of its own, not one of a kind.
		std::vector<std::uint32_t> BasesOf(RE::TESForm* a_form)
		{
			std::vector<std::uint32_t> out;
			if (const auto list = a_form ? a_form->As<RE::BGSListForm>() : nullptr) {
				for (const auto* one : list->forms) {
					if (one && !one->As<RE::TESObjectREFR>()) {
						out.push_back(one->GetFormID());
					}
				}
			} else if (a_form && !a_form->As<RE::TESObjectREFR>()) {
				out.push_back(a_form->GetFormID());
			}
			return out;
		}

		// ... and those: a call's own reference, or a list's.
		std::vector<std::uint32_t> RefsOf(RE::TESForm* a_form)
		{
			std::vector<std::uint32_t> out;
			if (const auto list = a_form ? a_form->As<RE::BGSListForm>() : nullptr) {
				for (auto* one : list->forms) {
					if (one && one->As<RE::TESObjectREFR>()) {
						out.push_back(one->GetFormID());
					}
				}
			} else if (a_form && a_form->As<RE::TESObjectREFR>()) {
				out.push_back(a_form->GetFormID());
			}
			return out;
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

		std::string Listed(const Laid::Things& a_things)
		{
			std::string out;
			for (const auto& one : a_things) {
				out += std::format("{}{:08X}x{}", out.empty() ? "" : ",", one.base, one.count);
			}
			return out.empty() ? "-" : out;
		}

		std::vector<Protocol::AltarThing> Taken(const std::vector<Laid::Told>& a_things)
		{
			std::vector<Protocol::AltarThing> out;
			for (const auto& one : a_things) {
				out.push_back({ one.thing.base, one.thing.count, one.thing.via, one.by });
			}
			return out;
		}

		std::vector<Protocol::AltarThing> Named(const Laid::Things& a_things)
		{
			std::vector<Protocol::AltarThing> out;
			for (const auto& one : a_things) {
				out.push_back({ one.base, one.count, one.via });
			}
			return out;
		}

		// The altar's own script run once more, by nobody: its OnActivate sent to it alone, as SkyrimVM's sink of an activation sends
		// it (+9DB090; SE +925530), so nothing else hears that something was used, and no lock or blocked activation stands in the
		// way. The version of the script's current state is run, as the event's is: SendEvent (+14B3800; SE +125A700) and this call
		// (+14B3FF0; SE +125B000) both go on to the one that looks the function up by the object's state (+14B40E0; SE +125B0F0). Its
		// user is the pedestal that is used for it, or the altar itself. Main thread.
		bool Send(RE::TESObjectREFR* a_altar, RE::TESObjectREFR* a_user, const std::vector<std::string>& a_scripts)
		{
			using namespace RE::BSScript;
			const auto vm = Internal::VirtualMachine::GetSingleton();
			const auto policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			const auto handle = policy ? policy->GetHandleForObject(a_altar->GetFormType(), a_altar) : 0;
			if (!policy || handle == policy->EmptyHandle()) {
				return false;
			}
			bool sent = false;
			for (const auto& script : a_scripts) {
				RE::BSTSmartPointer<IStackCallbackFunctor> none;
				RE::TESObjectREFR* user = a_user;
				sent = vm->DispatchMethodCall2(handle, RE::BSFixedString{ script.c_str() }, "OnActivate", RE::MakeFunctionArguments(std::move(user)), none) || sent;
			}
			return sent;
		}

		bool Loaded(RE::TESObjectREFR* a_ref)
		{
			const auto cell = a_ref ? a_ref->GetParentCell() : nullptr;
			return cell && cell->IsAttached() && !a_ref->IsDeleted();
		}

		// What our player is owed, handed over; the altars that differ from the session's word, or are owed something, each brought
		// nearer by one run.
		void Settle(Clock::time_point a_now)
		{
			Laid::Things               hand;
			std::vector<std::uint32_t> open;
			{
				std::lock_guard guard{ lock };
				hand = std::exchange(toHand, {});
				if (a_now >= nextLook) {
					nextLook = a_now + LOOK_EVERY;
					open = laid.Open();
					std::erase_if(open, [&](std::uint32_t a_ref) {
						const auto it = quiet.find(a_ref);
						return it != quiet.end() && it->second > a_now;
					});
				}
			}
			for (const auto& one : hand) {
				const auto base = RE::TESForm::LookupByID(one.base);
				const auto thing = base ? base->As<RE::TESObjectREFR>() : nullptr;
				const bool done = !base || (thing ? Keeps::HandOver(thing) : Keeps::Hand(base, one.count, nullptr));
				std::lock_guard guard{ lock };
				if (!done) {
					toHand.push_back(one);  // the script engine took no call: again next tick
				} else if (base) {
					++counts.handed;
					logs::info("Altars: {:08X} x{} is our player's own: handed to them", one.base, one.count);
				}
			}
			const bool old = inSession.load() && WorldRecord::OldWorld();
			for (const auto ref : open) {
				const auto altar = RE::TESForm::LookupByID<RE::TESObjectREFR>(ref);
				if (old || !Loaded(altar)) {
					continue;
				}
				std::optional<Laid::Run> run;
				{
					std::lock_guard guard{ lock };
					for (const auto& one : laid.GivenUp(ref)) {
						logs::info("Altars: {:08X} does not take back {:08X} x{}, which a friend's use took out of it here: our player's then", ref, one.base, one.count);
						toHand.push_back(one);
					}
					run = laid.Owes(ref);
					if (!run) {
						continue;
					}
				}
				const auto user = run->via != 0 ? RE::TESForm::LookupByID<RE::TESObjectREFR>(run->via) : altar;
				const auto place = WorldObjects::AltarOf(altar);
				Keeps::BeforeUse();
				std::vector<Protocol::LentItem> held;
				auto                            named = place.named;
				for (const auto& one : run->held) {
					held.push_back({ one.base, static_cast<std::uint16_t>((std::min<std::uint32_t>)(one.count, 0xFFFF)) });
					named.push_back(one.base);
				}
				{
					std::lock_guard guard{ lock };
					laid.Tried(ref);
					quiet[ref] = a_now + AGAIN;
					if (!user || user->As<RE::Actor>() || place.scripts.empty()) {  // no one is ever said to have used it
						continue;  // not to be brought here, and not for ever
					}
					uses.Begin(ref, user->GetFormID(), named, held, true);
					passed.Begin(ref, user->GetFormID(), a_now);
					Listen(a_now);
					++counts.runs;
					last = std::format("run {:08X}", ref);
				}
				const bool sent = Send(altar, user, place.scripts);
				logs::info("Altars: {:08X} is run by nobody, to have on it what the session says (told of {}){}", ref, Listed(run->held), sent ? "" : ": the script engine took no call");
			}
		}

		void ForgetRuns()  // under the lock: a stack's number says nothing after a load
		{
			uses.Clear();
			passed.Clear();
			known.clear();
			quiet.clear();
			undone.clear();
			going.clear();
			listens.store(0, std::memory_order_relaxed);
		}
	}

	void OurUse(std::vector<Place> a_places)
	{
		std::lock_guard guard{ lock };
		const auto      now = Clock::now();
		for (auto& place : a_places) {
			if (place.via != 0) {
				passed.Ours(place.ref, place.via, now);
			}
			if (place.named.empty()) {
				continue;
			}
			laid.Placed(place.ref, place.cell);
			Hush(place.ref, now + QUIET);
			std::erase_if(known, [&](const Place& a_p) { return a_p.ref == place.ref && a_p.via == place.via; });
			if (known.size() >= MAX_KNOWN) {
				known.erase(known.begin());
			}
			known.push_back(std::move(place));
		}
	}

	void FriendsUse(const std::vector<Place>& a_places, std::uint32_t a_standIn, const std::vector<Protocol::LentItem>& a_held)
	{
		std::lock_guard guard{ lock };
		const auto      now = Clock::now();
		for (const auto& place : a_places) {
			const auto user = place.via != 0 ? place.via : a_standIn;
			if (place.via != 0) {
				passed.Begin(place.ref, place.via, now);
			}
			if (!place.named.empty()) {
				laid.Placed(place.ref, place.cell);
				uses.Begin(place.ref, user, place.named, a_held);
				Hush(place.ref, now + QUIET);
				Listen(now);
			}
		}
	}

	bool NotOurs(std::uint32_t a_object, std::uint32_t a_user)
	{
		std::lock_guard guard{ lock };
		return passed.Friends(a_object, a_user, Clock::now());
	}

	bool Answers() { return Clock::now().time_since_epoch().count() < listens.load(std::memory_order_relaxed); }

	bool Nobodys(std::uint32_t a_stack, std::uint32_t a_object, std::uint32_t a_user)
	{
		std::lock_guard guard{ lock };
		return uses.Runs(a_stack, a_object, a_user) && uses.Nobody(a_stack).value_or(false);
	}

	std::optional<Verdict> Judge(const Call& a_call)
	{
		const auto on = a_call.on ? a_call.on->GetFormID() : 0;
		const auto bases = BasesOf(a_call.form);
		const auto now = Clock::now();
		const auto count = static_cast<std::uint32_t>((std::max)(a_call.count, 0));
		if (!a_call.friends) {
			if (on != PLAYER_REF || a_call.act == Act::kCount || count == 0) {
				return std::nullopt;
			}
			std::vector<Held> things;
			for (const auto base : bases) {
				things.push_back({ base, a_call.act == Act::kTake ? (std::min)(count, HeldByPlayer(base)) : count });
			}
			std::lock_guard guard{ lock };
			const auto      place = std::ranges::find_if(known, [&](const Place& a_p) { return a_p.ref == a_call.object && a_call.user == (a_p.via != 0 ? a_p.via : PLAYER_REF); });
			if (place == known.end()) {
				return std::nullopt;
			}
			Verdict out;
			for (auto& thing : things) {
				if (std::ranges::find(place->named, thing.base) == place->named.end()) {
					continue;
				}
				thing.via = place->via;
				if (a_call.act == Act::kTake) {
					laid.Took(place->ref, thing, Who::kOurs);
				} else {
					out.laid = laid.Gave(place->ref, thing, Who::kOurs).laid || out.laid;
				}
				last = std::format("ours {:08X} {} {:08X}", place->ref, a_call.act == Act::kTake ? "took" : "gave", thing.base);
			}
			Hush(place->ref, now + QUIET);
			return out;
		}

		std::lock_guard guard{ lock };
		if (!uses.Runs(a_call.stack, a_call.object, a_call.user)) {
			return std::nullopt;
		}
		const bool nobody = uses.Nobody(a_call.stack).value_or(false);
		if (on != PLAYER_REF && on != a_call.user && !(nobody && on == a_call.object)) {
			return std::nullopt;  // a chest beside it, say: each game's own
		}
		const auto    who = nobody ? Who::kNobody : Who::kFriend;
		const auto    via = passed.Friends(a_call.object, a_call.user, now) && a_call.user != 0 && a_call.user != a_call.object ? a_call.user : 0;
		bool          answered = nobody;
		std::uint64_t total = 0;
		for (const auto base : bases) {
			const auto say = a_call.act == Act::kCount ? uses.Asked(a_call.stack, base) :
			                 a_call.act == Act::kTake  ? uses.Taken(a_call.stack, base, count) :
			                                             uses.Given(a_call.stack, base, count);
			if (say.take == AltarRules::Take::kGame) {
				continue;
			}
			answered = true;
			total += say.count;
			if (a_call.act == Act::kTake) {
				laid.Took(a_call.object, { base, say.count, via }, who);
			} else if (a_call.act == Act::kGive) {
				const Held thing{ base, count, via };
				const auto gives = laid.Gave(a_call.object, thing, who);
				if (gives.goes == Laid::Goes::kOurs) {
					toHand.push_back(thing);
				}
				counts.owed += gives.owed ? 1 : 0;
			}
		}
		if (nobody && a_call.act == Act::kGive) {
			for (const auto ref : RefsOf(a_call.form)) {
				toHand.push_back({ ref, 1 });  // one thing there is once: our player's, whoever the run is for
			}
		}
		if (!answered) {
			return std::nullopt;
		}
		++counts.answered;
		Listen(now);
		Hush(a_call.object, now + QUIET);
		constexpr std::array WORDS{ "asks for", "takes", "gives" };
		logs::info("Altars: {:08X}, used by {}, {} {:08X}: answered {}, and nothing of our player's is touched", a_call.object, nobody ? "nobody" : "a friend",
			WORDS[static_cast<std::size_t>(a_call.act)], a_call.form ? a_call.form->GetFormID() : 0, total);
		return Verdict{ .made = false, .answer = static_cast<std::int32_t>((std::min<std::uint64_t>)(total, 0x7FFFFFFF)) };
	}

	void Welcomed(std::uint32_t a_playerId, bool a_host)
	{
		std::lock_guard guard{ lock };
		laid.LeaveSession();  // words of the last one, if any are left
		ourId = a_playerId;
		host = a_host;
		active = true;
		inSession = true;
		undone.clear();
		// The server sends all it has by itself. To the host it may be of another world: asked for again once it heard which it is in.
		askDue = a_host;
		recordDue = a_host;
	}

	void Heard(const Protocol::AltarBatch& a_batch)
	{
		if (WorldRecord::OldWorld()) {
			return;  // of the world before; asked for again
		}
		std::lock_guard guard{ lock };
		if (!active) {
			return;
		}
		const auto now = Clock::now();
		for (const auto& altar : a_batch.altars) {
			++counts.heard;
			std::vector<Laid::Told> word;
			Laid::Things            things;
			for (const auto& one : altar.things) {
				things.push_back({ one.base, one.count, one.via });
				word.push_back({ things.back(), one.playerId == ourId ? 0 : one.playerId });
			}
			laid.Heard(altar.ref, altar.via, std::move(word));
			logs::info("Altars: the session has {} on {:08X}", Listed(things), altar.ref);
			if (a_batch.all && loaded && altar.playerId == ourId && laid.Undone(altar.ref)) {
				undone.insert(altar.ref);
				Hush(altar.ref, now + QUIET);
				logs::info("Altars: this load took back what our player did last at {:08X}: the session is told", altar.ref);
			}
			if (!a_batch.all) {
				Hush(altar.ref, now + QUIET);  // the friend's use may still be on its way to being made here by their stand-in
			}
		}
		if (a_batch.last) {
			loaded = false;
			recordDue = recordDue || (host && !askDue);
		}
	}

	void HostWorldNew()
	{
		std::lock_guard guard{ lock };
		laid.LeaveSession();
		askDue = active;
	}

	void Clear()
	{
		std::lock_guard guard{ lock };
		laid.LeaveSession();
		active = host = askDue = recordDue = false;
		inSession = false;
		ourId = 0;
		undone.clear();
	}

	void Frame(const SendFn& a_send)
	{
		if (!LocalPlayer::InWorld()) {
			return;
		}
		if (!WorldRecord::OldWorld()) {
			std::vector<Protocol::Altar> news;
			std::vector<Protocol::Altar> record;
			bool                         ask = false;
			{
				std::lock_guard guard{ lock };
				ask = std::exchange(askDue, false);
				if (ask) {
					recordDue = false;  // once all the session has came back
				}
				for (const auto ref : std::exchange(undone, {})) {
					news.push_back({ .ref = ref, .undone = true });  // where it stands is not known to a save older than its first use
				}
				for (const auto ref : laid.Untold()) {
					if (const auto change = laid.Tell(ref)) {
						news.push_back({ .ref = ref, .via = change->via, .things = Named(change->laid), .cell = change->cell, .took = Taken(change->took) });
						logs::info("Altars: our player laid {} on {:08X} and took {} thing(s) off it: the session is told", Listed(change->laid), ref, change->took.size());
					}
				}
				if (host && std::exchange(recordDue, false)) {
					for (const auto ref : laid.Unsaid()) {
						record.push_back({ .ref = ref, .via = laid.Via(ref), .things = Named(laid.Here(ref)), .cell = laid.Cell(ref) });
					}
				}
				counts.said += news.size() + record.size();
			}
			for (auto& packet : Protocol::AltarBatches(news, Protocol::MessageType::kAltars)) {
				a_send(std::move(packet));
			}
			for (auto& packet : Protocol::AltarBatches(record, Protocol::MessageType::kAltars, true)) {
				a_send(std::move(packet));
			}
			if (ask) {
				a_send(Protocol::Writer{ Protocol::MessageType::kAskAltars }.Data());
			}
			if (!record.empty()) {
				logs::info("Altars: told the session of {} altar(s) of this world with something on them", record.size());
			}
		}
		Settle(Clock::now());
	}

	void Alone()
	{
		if (LocalPlayer::InWorld()) {
			Settle(Clock::now());
		}
	}

	void BeforeLoad()
	{
		std::lock_guard guard{ lock };
		before = laid;
		handBefore = toHand;
	}

	void AfterLoad(bool a_worked)
	{
		std::lock_guard guard{ lock };
		if (!a_worked) {
			laid = before;  // SKSE's revert came, and no save after it
			toHand = handBefore;
			going.clear();
		}
		before.Clear();
		handBefore.clear();
		laid.LeaveSession();
		auto caught = std::exchange(going, {});
		ForgetRuns();
		// The scripts a save caught halfway go on now, told what they were told, and nothing of our player's is in them.
		const auto now = Clock::now();
		for (const auto& one : caught) {
			std::vector<std::uint32_t>      named;
			std::vector<Protocol::LentItem> held;
			for (const auto& thing : one.held) {
				named.push_back(thing.base);
				held.push_back({ thing.base, static_cast<std::uint16_t>((std::min<std::uint32_t>)(thing.count, 0xFFFF)) });
			}
			uses.Begin(one.altar, one.user, named, held, true);
			passed.Begin(one.altar, one.user, now);
			Hush(one.altar, now + QUIET);
			Listen(now);
		}
		askDue = active;
		loaded = true;
	}

	void WriteCoSave(SKSE::SerializationInterface* a_intf)
	{
		std::vector<std::uint8_t> bytes;
		{
			std::lock_guard guard{ lock };
			const auto way = UnderWay(Clock::now());
			if (laid.Size() == 0 && toHand.empty() && way.empty()) {
				return;
			}
			// What is to be handed over goes first: a count, then each form and how many. Then the runs under way: a count, then
			// each: the altar, its user, how many things it is told are held, each form and how many.
			const auto put = [&](std::uint32_t a_n) {
				for (int i = 0; i < 4; ++i) {
					bytes.push_back(static_cast<std::uint8_t>(a_n >> (8 * i)));
				}
			};
			const auto owed = (std::min)(toHand.size(), AltarRules::MAX_ALTARS);
			put(static_cast<std::uint32_t>(owed));
			for (std::size_t i = 0; i < owed; ++i) {
				put(toHand[i].base);
				put(toHand[i].count);
			}
			put(static_cast<std::uint32_t>(way.size()));
			for (const auto& one : way) {
				const auto held = (std::min)(one.held.size(), MAX_TOLD);
				put(one.altar);
				put(one.user);
				put(static_cast<std::uint32_t>(held));
				for (std::size_t i = 0; i < held; ++i) {
					put(one.held[i].base);
					put(one.held[i].count);
				}
			}
			const auto rest = laid.Save();
			bytes.insert(bytes.end(), rest.begin(), rest.end());
		}
		if (!a_intf->OpenRecord(COSAVE_ALTARS, COSAVE_ALTARS_VERSION) || !a_intf->WriteRecordData(bytes.data(), static_cast<std::uint32_t>(bytes.size()))) {
			logs::warn("Co-save: could not write what lies on altars");
		}
	}

	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		constexpr std::size_t MOST = Laid::MAX_BYTES + 4 + 8 * AltarRules::MAX_ALTARS + 4 + MAX_GOING * (12 + 8 * MAX_TOLD);
		std::vector<std::uint8_t> bytes;
		if (a_version == COSAVE_ALTARS_VERSION && a_length <= MOST) {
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
		Laid::Things hand;
		const auto   count = get();
		for (std::uint32_t i = 0; i < count && at < bytes.size(); ++i) {
			const auto base = get();
			const auto many = get();
			if (const auto id = base != 0 ? now(base) : 0; id != 0 && many != 0) {
				hand.push_back({ id, many });
			}
		}
		std::vector<AltarRules::Uses::Going> way;
		const auto                           ways = get();
		for (std::uint32_t i = 0; i < ways && at < bytes.size(); ++i) {
			const auto altar = get();
			const auto user = get();
			const auto told = get();
			AltarRules::Uses::Going one{ .altar = altar != 0 ? now(altar) : 0, .user = user != 0 ? now(user) : 0 };
			for (std::uint32_t k = 0; k < told && at < bytes.size(); ++k) {
				const auto base = get();
				const auto many = get();
				if (const auto id = base != 0 ? now(base) : 0; id != 0) {
					one.held.push_back({ id, many });
				}
			}
			if (one.altar != 0 && (user == 0 || one.user != 0) && way.size() < MAX_GOING) {
				way.push_back(std::move(one));
			}
		}
		std::lock_guard guard{ lock };
		going = std::move(way);
		if (!laid.Load({ bytes.begin() + static_cast<std::ptrdiff_t>(at), bytes.end() }, now)) {
			logs::warn("Co-save: the record of what lies on altars can't be read (version {}, {} bytes): it starts empty", a_version, a_length);
		} else {
			logs::info("Co-save: {} altar(s) with something on them, {} thing(s) to hand to our player", laid.Size(), hand.size());
		}
		toHand = std::move(hand);
	}

	void RevertCoSave()
	{
		std::lock_guard guard{ lock };
		laid.Clear();
		toHand.clear();
		ForgetRuns();
	}

	std::string Command(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		const auto hex = [](std::string_view a_text) {
			std::uint32_t id = 0;
			const auto [end, error] = std::from_chars(a_text.data(), a_text.data() + a_text.size(), id, 16);
			return error == std::errc{} && end == a_text.data() + a_text.size() ? id : 0;
		};
		if (words.empty()) {
			std::lock_guard guard{ lock };
			return std::format("altars={} answered={} said={} heard={} runs={} handed={} owed={} toHand={} last={}", laid.Size(), counts.answered, counts.said, counts.heard, counts.runs,
				counts.handed, counts.owed, toHand.size(), last);
		}
		if (words.size() == 2 && words[0] == "of") {
			const auto ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(hex(words[1]));
			if (!ref) {
				return "error: no such reference";
			}
			std::string out;
			for (const auto& place : WorldObjects::AltarsOf(ref)) {
				Laid::Things named;
				for (const auto base : place.named) {
					named.push_back({ base, 1 });
				}
				out += std::format("{}altar={:08X} via={:08X} takes={}", out.empty() ? "" : " | ", place.ref, place.via, Listed(named));
			}
			return out.empty() ? "altar=none" : out;
		}
		const auto id = words.size() == 1 ? hex(words[0]) : 0;
		if (id == 0) {
			return "error: usage: altars [<ref hex> | of <ref hex>]";
		}
		std::lock_guard guard{ lock };
		const auto      owes = laid.Owes(id);
		return std::format("altar={:08X} here={} owes={}", id, Listed(laid.Here(id)), owes ? "told:" + Listed(owes->held) : "none");
	}
}
