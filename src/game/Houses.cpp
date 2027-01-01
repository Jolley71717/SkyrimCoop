#include "game/Houses.h"

#include "FormIds.h"
#include "game/ClaimRules.h"
#include "game/GameThread.h"
#include "game/HouseNews.h"
#include "game/HouseRules.h"
#include "game/LocalPlayer.h"
#include "game/QuestFlags.h"
#include "game/QuestSync.h"
#include "game/Scripts.h"

#include <array>
#include <format>
#include <map>
#include <mutex>
#include <vector>

#undef GetObject  // a macro of the Windows headers

namespace Houses
{
	namespace
	{
		using Clock = std::chrono::steady_clock;

		constexpr auto       READ_EVERY = std::chrono::seconds(3);
		constexpr RE::FormID PLAYER_BASE = 0x7;
		constexpr RE::FormID PLAYER_FACTION = 0xDB1;

		// A house is a place whose location, or one above it, has the game's keyword for a player's house (LocTypePlayerHouse).
		// That holds for every house of the game and the Creations, but for these: no keyword says what they are.
		struct Exception
		{
			const char*   plugin;
			std::uint32_t location;
			std::uint32_t house;  // of the same plugin
			const char*   why;
		};
		constexpr std::array EXCEPTIONS{
			Exception{ "HearthFires.esm", 0x00308A, 0x003092, "Lakeview Manor's yard: the house's location is under it, not over it" },
			Exception{ "HearthFires.esm", 0x005209, 0x00BE0A, "Windstad Manor's yard: the same" },
			Exception{ "HearthFires.esm", 0x00520A, 0x00BE1D, "Heljarchen Hall's yard: the same" },
			Exception{ "Dragonborn.esm", 0x019A20, 0x019A20, "Severin Manor has no such keyword" },
			Exception{ "ccvsvsse004-beafarmer.esl", 0x000D36, 0x000D37, "Goldenhills' yard has no such keyword" },
			Exception{ "ccvsvsse004-beafarmer.esl", 0x000D38, 0x000D37, "Goldenhills' bunkhouse: the same" },
		};

		// The homesteads: their cells never get an owner. The plot is bought, and the house begun, with stage 100 of the hold's quest.
		struct Homestead
		{
			const char*   quest;
			std::uint32_t house;  // HearthFires.esm
		};
		constexpr std::array HOMESTEADS{
			Homestead{ "BYOHHouseFalkreath", 0x003092 },
			Homestead{ "BYOHHouseHjaalmarch", 0x00BE0A },
			Homestead{ "BYOHHousePale", 0x00BE1D },
		};
		constexpr std::uint16_t HOMESTEAD_STAGE = 100;

		// The Creations' houses: the quest that keeps them (HearthFires.esm), its script, and how many it has room for.
		constexpr std::uint32_t CC_QUEST = 0x000DDB;
		constexpr const char*   CC_SCRIPT = "CCHouseQuestScript";
		constexpr int           CC_HOUSES = 20;

		std::mutex            lock;  // for all below: the engine asks of a chest on whichever thread activates it
		Known                 known;
		std::set<RE::FormID>  mine;
		bool                  mineRead = false;  // of this world
		HouseRules::Owned     owned;             // what mine is made of
		std::set<RE::FormID>  held;              // the containers in houses, or claimed, that our game's quests need
		ClaimRules::Book      claims;            // the containers our player claims
		RE::FormID            asked = 0;         // the container the menu may offer to claim
		bool                  askedHeld = false; // ... and a quest of ours needs it
		Clock::time_point     nextRead{};

		struct Forms
		{
			const RE::BGSKeyword*            keyword = nullptr;
			std::map<RE::FormID, RE::FormID> exceptions;
		};

		// The game's data, once it is loaded: nothing of it changes after that.
		const Forms& TheForms()
		{
			static const Forms forms = [] {
				Forms      out;
				const auto data = RE::TESDataHandler::GetSingleton();
				if (!data) {
					return out;
				}
				out.keyword = data->LookupForm<RE::BGSKeyword>(0x0FC1A3, "Skyrim.esm");
				for (const auto& one : EXCEPTIONS) {
					const auto location = data->LookupForm<RE::BGSLocation>(one.location, one.plugin);
					const auto house = data->LookupForm<RE::BGSLocation>(one.house, one.plugin);
					if (location && house) {
						out.exceptions.emplace(location->GetFormID(), house->GetFormID());
					}
				}
				return out;
			}();
			return forms;
		}

		RE::FormID HouseAt(const RE::BGSLocation* a_location)
		{
			const auto& forms = TheForms();
			int         depth = 0;
			for (auto at = a_location; at && depth < 16; at = at->parentLoc, ++depth) {
				if (const auto it = forms.exceptions.find(at->GetFormID()); it != forms.exceptions.end()) {
					return it->second;
				}
				if (forms.keyword && at->HasKeyword(forms.keyword)) {
					return at->GetFormID();
				}
			}
			return 0;
		}

		// The interiors that are a player's house (the outdoor cells of one never have an owner of their own).
		const std::vector<std::pair<RE::TESObjectCELL*, RE::FormID>>& Cells()
		{
			static const auto cells = [] {
				std::vector<std::pair<RE::TESObjectCELL*, RE::FormID>> out;
				if (const auto data = RE::TESDataHandler::GetSingleton()) {
					for (const auto cell : data->interiorCells) {
						if (const auto house = cell ? HouseAt(cell->GetLocation()) : 0) {
							out.emplace_back(cell, house);
						}
					}
				}
				logs::info("Houses: {} interiors of the game are a player's house", out.size());
				return out;
			}();
			return cells;
		}

		// The owner the save gave the cell itself: TESObjectCELL::GetOwner goes on to its encounter zone's, which is another matter.
		bool Bought(RE::TESObjectCELL* a_cell)
		{
			const auto extra = a_cell->extraList.GetByType<RE::ExtraOwnership>();
			const auto owner = extra ? extra->owner : nullptr;
			return owner && (owner->GetFormID() == PLAYER_BASE || owner->GetFormID() == PLAYER_FACTION);
		}

		// None: they can't be read now.
		std::optional<std::set<RE::FormID>> ReadCreations()
		{
			std::set<RE::FormID> out;
			using namespace RE::BSScript;
			const auto data = RE::TESDataHandler::GetSingleton();
			const auto quest = data ? data->LookupForm<RE::TESQuest>(CC_QUEST, "HearthFires.esm") : nullptr;
			if (!data || !quest) {
				return data ? std::optional{ out } : std::nullopt;
			}
			const auto object = Scripts::Of(quest, CC_SCRIPT);
			if (!object) {
				return std::nullopt;
			}
			const Object& script = *object;
			const auto    places = script.GetVariable("CCHouseInteriorLocs");
			const auto    list = places && places->IsArray() ? places->GetArray() : nullptr;
			if (!list) {
				// None yet is an array never made: no Creation has a house. Anything else is a script that isn't as we know it.
				return places && places->IsNoneArray() ? std::optional{ out } : std::nullopt;
			}
			for (int i = 0; i < CC_HOUSES && static_cast<std::uint32_t>(i) < list->size(); ++i) {
				const auto owns = script.GetVariable(RE::BSFixedString{ std::format("PlayerOwns_CCHouse{:02}", i + 1).c_str() });
				if (!owns || !owns->IsBool()) {
					return std::nullopt;
				}
				if (!owns->GetBool()) {
					continue;
				}
				const auto& entry = (*list)[static_cast<std::uint32_t>(i)];
				const auto  place = entry.IsObject() ? entry.GetObject() : nullptr;
				const auto  location = place ? static_cast<RE::BGSLocation*>(place->Resolve(static_cast<RE::VMTypeID>(RE::FormType::Location))) : nullptr;
				if (const auto house = HouseAt(location)) {
					out.insert(house);
				}
			}
			return out;
		}

		// The houses our player owns in the world loaded now, as the game's data have them. Main thread, in the world.
		// Place by place, so what one can't say now stays as it was (HouseRules::Owned).
		void Read(Clock::time_point a_now)
		{
			std::set<RE::FormID> bought;
			for (const auto& [cell, house] : Cells()) {
				if (Bought(cell)) {
					bought.insert(house);
				}
			}
			std::size_t place = 0;
			owned.Read(place++, std::move(bought), a_now);
			const auto data = RE::TESDataHandler::GetSingleton();
			for (const auto& one : HOMESTEADS) {
				const auto stages = QuestSync::StagesHere(one.quest, HOMESTEAD_STAGE, HOMESTEAD_STAGE);
				const auto house = data ? data->LookupForm<RE::BGSLocation>(one.house, "HearthFires.esm") : nullptr;
				std::optional<std::set<RE::FormID>> begun;
				if (data && (!house || stages)) {
					begun.emplace();
					if (house && stages->first) {
						begun->insert(house->GetFormID());
					}
				}
				owned.Read(place++, std::move(begun), a_now);
			}
			owned.Read(place++, ReadCreations(), a_now);
		}

		// Whether our player's claim of a_chest stands. Under the lock.
		bool OurClaim(std::uint32_t a_chest) { return claims.Has(a_chest, mine); }

		// The containers in anybody's houses, or claimed, that a quest of our game needs (HouseRules::HoldsOpen). An alias a script fills is
		// seen as any other, in the game that filled it. a_askedHeld: whether one needs a_asked, wherever that is. Main thread, in the world.
		std::set<RE::FormID> ReadHeld(RE::FormID a_asked, bool& a_askedHeld)
		{
			std::set<RE::FormID> out;
			const auto           data = RE::TESDataHandler::GetSingleton();
			if (!data) {
				return out;
			}
			for (const auto quest : data->GetFormArray<RE::TESQuest>()) {
				if (!quest || !QuestFlags::Runs(*quest) || quest->IsCompleted()) {
					continue;
				}
				std::vector<RE::ObjectRefHandle> handles;
				{
					RE::BSReadLockGuard guard{ quest->aliasAccessLock };
					for (const auto alias : quest->aliases) {
						using Fill = RE::BGSBaseAlias::FILL_TYPE;
						if (!alias || alias->GetVMTypeID() != RE::BGSRefAlias::VMTYPEID ||
							!HouseRules::HoldsOpen({ .running = true, .exact = alias->fillType == Fill::kForced || alias->fillType == Fill::kUniqueActor })) {
							continue;
						}
						if (const auto it = quest->refAliasMap.find(alias->aliasID); it != quest->refAliasMap.end()) {
							handles.push_back(it->second);
						}
					}
				}
				for (const auto& handle : handles) {
					const auto ref = handle.get();
					const auto base = ref ? ref->GetBaseObject() : nullptr;
					if (!base || !base->Is(RE::FormType::Container) || FormIds::IsRuntime(ref->GetFormID())) {
						continue;
					}
					a_askedHeld = a_askedHeld || ref->GetFormID() == a_asked;
					if (Space(ref->GetFormID(), ref.get()) != 0 && out.size() < Protocol::MAX_HOUSE_HELD) {
						out.insert(ref->GetFormID());
					}
				}
			}
			return out;
		}

		std::string Hex(const auto& a_ids)
		{
			std::string out;
			for (const auto id : a_ids) {
				out += std::format("{}{:08X}", out.empty() ? "" : ",", id);
			}
			return out.empty() ? "none" : out;
		}

		std::string DescribeLocked()
		{
			const auto&                rights = known.Rights();
			std::vector<std::uint32_t> closed;
			for (const auto& one : rights.closed) {
				closed.push_back(one.house);
			}
			std::vector<std::uint32_t> own;
			for (const auto& [chest, claim] : claims.All()) {
				own.push_back(chest);
			}
			std::vector<std::uint32_t> others;
			for (const auto& one : rights.claimed) {
				if (known.Claimed(one.chest)) {
					others.push_back(one.chest);
				}
			}
			return std::format("interiors={} here={:08X} mine={} closed={} rule={} session={} chosen={} held={} heldByAny={} claims={} claimsGone={} claimed={}", Cells().size(), Of(RE::PlayerCharacter::GetSingleton()), mineRead ? Hex(mine) : "unread", Hex(closed), static_cast<unsigned>(rights.rule),
				static_cast<unsigned>(rights.session), rights.chosen.size(), Hex(held), Hex(rights.held), Hex(own), claims.Gone(), Hex(others));
		}
	}

	std::uint32_t Of(const RE::TESObjectREFR* a_ref)
	{
		const auto cell = a_ref ? a_ref->GetParentCell() : nullptr;
		return cell ? HouseAt(cell->GetLocation()) : 0;
	}

	std::uint32_t Space(std::uint32_t a_chest, const RE::TESObjectREFR* a_ref)
	{
		const auto      house = Of(a_ref);
		std::lock_guard guard{ lock };
		return ClaimRules::Space({ .chest = a_chest, .house = house, .ours = OurClaim(a_chest), .ourHouse = house != 0 && mine.contains(house), .claimed = known.Claimed(a_chest) != nullptr });
	}

	bool Ours(std::uint32_t a_space)
	{
		std::lock_guard guard{ lock };
		return a_space != 0 && (mine.contains(a_space) || OurClaim(a_space));
	}

	void Look()
	{
		const auto now = Clock::now();
		if (!LocalPlayer::InWorld() || now < nextRead) {
			return;
		}
		Read(now);
		auto            read = owned.All(now);
		bool            needsAsked = false;
		auto            needed = ReadHeld(asked, needsAsked);  // asked: the main thread's alone to write
		std::lock_guard guard{ lock };
		askedHeld = needsAsked;
		if (needed != held) {
			held = std::move(needed);
			logs::info("Houses: a quest of ours needs these containers in houses, or claimed: {}", Hex(held));
		}
		nextRead = now + (read ? READ_EVERY : std::chrono::seconds(1));
		if (read && (!mineRead || *read != mine)) {
			mine = std::move(*read);
			if (mine.size() > Protocol::MAX_HOUSES) {
				logs::warn("Houses: our player owns {} houses, and the session hears of {} at most: the chests of the others stay open to all", mine.size(), Protocol::MAX_HOUSES);
			}
			mineRead = true;
			logs::info("Houses: {}", DescribeLocked());
		}
	}

	std::vector<Protocol::HouseRights::Refused> Heard(const Protocol::HouseRights& a_rights)
	{
		std::lock_guard guard{ lock };
		known.Heard(a_rights);
		const auto before = claims.All();
		claims.Heard(a_rights);
		std::vector<Protocol::HouseRights::Refused> gone;
		for (const auto& one : a_rights.refused) {
			if (before.contains(one.chest) && !claims.All().contains(one.chest)) {
				gone.push_back(one);
			} else {
				logs::warn("Houses: the session does not take our player's claim of {:08X} ({}): it is open there as if nobody claimed it", one.chest, static_cast<unsigned>(one.why));
			}
		}
		logs::info("Houses: {}", DescribeLocked());
		return gone;
	}

	bool LetsIn(std::uint32_t a_player, std::uint32_t a_chest)
	{
		std::lock_guard guard{ lock };
		return known.LetsIn(a_player, OurClaim(a_chest) ? claims.RuleOf(a_chest) : std::nullopt);
	}

	bool Said(std::uint32_t a_house)
	{
		std::lock_guard guard{ lock };
		return known.Said(a_house);
	}

	bool Told()
	{
		std::lock_guard guard{ lock };
		return mineRead && known.Told({ mine.begin(), mine.end() }, claims.Said(mine));
	}

	bool Held(std::uint32_t a_chest)
	{
		std::lock_guard guard{ lock };
		return held.contains(a_chest) || known.Held(a_chest);
	}

	std::optional<std::string> ClosedBy(std::uint32_t a_space)
	{
		std::lock_guard guard{ lock };
		return OurClaim(a_space) ? std::nullopt : known.ClosedBy(a_space);  // our player's own, whatever the server knew when it last spoke
	}

	void AskOf(std::uint32_t a_chest)
	{
		std::lock_guard guard{ lock };
		if (a_chest != asked) {
			asked = a_chest;
			askedHeld = false;
			nextRead = {};
		}
	}

	Claim ClaimOf(std::uint32_t a_chest, std::uint32_t a_house)
	{
		std::lock_guard guard{ lock };
		Claim           out{ .rule = OurClaim(a_chest) ? claims.RuleOf(a_chest) : std::nullopt, .ourHouse = a_house != 0 && mine.contains(a_house), .full = claims.Size() >= ClaimRules::Book::MOST };
		if (const auto other = known.Claimed(a_chest)) {
			out.others = other->owner;
		}
		out.held = (a_chest == asked && askedHeld) || held.contains(a_chest) || known.Held(a_chest);
		return out;
	}

	bool SetClaim(std::uint32_t a_chest, std::uint32_t a_house, Protocol::HouseRule a_rule)
	{
		std::lock_guard guard{ lock };
		const bool      set = claims.Set(a_chest, a_house, a_house != 0 && mine.contains(a_house), a_rule, known.Hears());
		logs::info("Houses: our player says who may use {:08X}: rule {}{}; {} claimed", a_chest, static_cast<unsigned>(a_rule), set ? "" : ", but there is no room", claims.Size());
		return set;
	}

	bool ClaimsForChosen()
	{
		std::lock_guard guard{ lock };
		return claims.Chosen();
	}

	void WriteCoSave(SKSE::SerializationInterface* a_intf)
	{
		static_assert(COSAVE_CLAIMS_VERSION == ClaimRules::Book::VERSION);
		std::lock_guard guard{ lock };
		if (claims.Size() + claims.Gone() == 0) {
			return;
		}
		const auto data = RE::TESDataHandler::GetSingleton();
		const auto bytes = claims.Bytes([&](std::uint32_t a_form) {
			const auto place = FormIds::PlaceOf(a_form);
			const auto file = !data || !place ? nullptr : place->light ? data->LookupLoadedLightModByIndex(place->index) : data->LookupLoadedModByIndex(static_cast<std::uint8_t>(place->index));
			return std::pair{ file ? std::string{ file->GetFilename() } : std::string{}, FormIds::LocalPart(a_form) };
		});
		if (!a_intf->OpenRecord(COSAVE_CLAIMS, COSAVE_CLAIMS_VERSION) || !a_intf->WriteRecordData(bytes.data(), static_cast<std::uint32_t>(bytes.size()))) {
			logs::warn("Co-save: could not write the {} container(s) our player claims", claims.Size());
			GameThread::SaveFailed();
		}
	}

	void ReadCoSave(SKSE::SerializationInterface* a_intf, std::uint32_t a_version, std::uint32_t a_length)
	{
		std::vector<std::uint8_t> bytes;
		if (a_length <= ClaimRules::Book::MAX_BYTES) {
			bytes.resize(a_length);
			bytes.resize((std::min)(a_intf->ReadRecordData(bytes.data(), a_length), a_length));
		}
		const auto      data = RE::TESDataHandler::GetSingleton();
		std::lock_guard guard{ lock };
		if (!claims.Load(a_version, bytes, [&](const std::string& a_plugin, std::uint32_t a_number) { return data ? data->LookupFormID(a_number, a_plugin) : 0; })) {
			logs::warn("Co-save: the record of the containers our player claims can't be read to its end (version {}, {} bytes): {} of them stand", a_version, a_length, claims.Size());
		} else {
			logs::info("Co-save: our player claims {} container(s), and {} of plugins that are not loaded", claims.Size(), claims.Gone());
		}
	}

	void RevertCoSave()
	{
		std::lock_guard guard{ lock };
		claims.Clear();
		asked = 0;
		askedHeld = false;
	}

	void Choose(std::uint32_t a_player, bool a_in)
	{
		std::lock_guard guard{ lock };
		known.Choose(a_player, a_in);
	}

	bool Chosen(std::uint32_t a_player)
	{
		std::lock_guard guard{ lock };
		return known.Chosen(a_player);
	}

	std::optional<Protocol::HouseClaim> News(Protocol::HouseRule a_rule)
	{
		std::lock_guard guard{ lock };
		// "None" would open our houses to everyone: said only when the game has told us so.
		return mineRead ? known.News(a_rule, { mine.begin(), mine.end() }, { held.begin(), held.end() }, claims.Said(mine)) : std::nullopt;
	}

	void Joined()
	{
		std::lock_guard guard{ lock };
		known.Joined();
	}

	void ForgetWorld()
	{
		std::lock_guard guard{ lock };
		mine.clear();
		held.clear();
		mineRead = false;
		owned.Clear();
		nextRead = {};
	}

	void Clear()
	{
		std::lock_guard guard{ lock };
		known = {};
		claims.Over();
	}

	std::string Describe()
	{
		std::lock_guard guard{ lock };
		return DescribeLocked();
	}
}
