#pragma once

#include "FormIds.h"
#include "Protocol.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

// Each game's edge between its own form IDs and the session's (FormIds.h, Protocol::PluginTable): every packet a game
// sends goes through Translate(kToSession) and every packet it gets through Translate(kToLocal), before anything reads
// it, so the rest of the game only ever sees its own IDs, and the server only the session's. A form is named on the
// wire by its plugin's place in the session's table, which is its plugin's file name: never by a game's load order.
// With the same plugins in the same places (the usual case) no ID changes, and a packet is written again only when it
// held a runtime form.
//
// What has no ID on the other side (a form of a plugin that game lacks) is skipped, never guessed, and the message it
// was in still goes, for every message carrying forms today:
// - a place (a player state's cell and worldspace, as a pair) becomes "nowhere this game has" (both 0), so the reader
//   shows no one there rather than someone in the wrong cell;
// - an entry of a list is left out: an NPC's worn item, a head part of a face; a player's worn item becomes 0 with the
//   slots it covers kept, so the stand-in wears something there (StandInRules::InsteadOf);
// - a detail becomes 0, which the message reads as none: a race (the stand-in takes the race that one has its face from, if this game has it, or one every game has), a
//   face's hair colour, complexion or skin (the stand-in keeps its preset's); a clock's worldspace and weather (a weather of a worldspace with none goes with it: nothing is forced from it);
// - the reference a door's state or a mechanism's use is about becomes 0, which no game applies and the server keeps
//   nothing of: a door of a plugin some game lacks is that game's own;
// - an entry of a quest batch whose quest has no ID is left out (a mod's quest some game lacks is that game's own); a
//   batch left with no entry is not sent at all (kDrop), as it could not be read;
// - a quest's run (kQuestRun, kRemoteQuestRun, a friend's kFriendRun; its answer too) whose quest has no ID is not sent (kDrop); a reference or a location one
//   of its aliases holds that has none becomes kUnknown (no form: that game keeps its own pick in that alias);
// - a move of loot the session passes on (kRemoteLoot) whose holder or item has no ID is left out (a mod's chest or
//   item some game lacks is that game's own), a batch left with none dropped; in a game's own moves going out (kLoot) and
//   in the answers to them (kLootAnswer) each becomes 0 instead, so every move is still answered once (the server
//   refuses a move of no holder);
// - a dropped item (kReportDrop, kDropPlaced, each of a kDropList) whose base, enchantment, made effect or poison has no ID on the
//   other side has its base made 0: going out, the server refuses it (the session can't name that item, so it stays its
//   dropper's own); coming in, this game places no copy of it (it would be another item), and still knows the drop, so
//   it hears who takes it. Its place is a place or nowhere (both 0), as a player's state's is: nowhere is placed by none;
// - an NPC the other side lacks is left out of the NPC messages' lists, and so is an NPC's state in a place it lacks.
// - a conversation's line (kLine, kRemoteLine) whose speaker or info has no ID becomes 0 there (with the info its response
//   number): the reader shows it by the speaker's name, as text; a talk with an NPC (kTalk) or its answer (kTalkAnswer)
//   whose NPC has none is not sent (kDrop): that NPC is that game's own.
// - an item lent with a mechanism's use (kActivate, kRemoteActivate) whose base has no ID is left out (the reader can't
//   lend what it lacks); what a use did (kUseEffects, kRemoteUseEffects, kPieceChanges): an effect whose reference has none is left out,
//   the mechanism becomes 0, and a batch left with no effect is not sent (kDrop).
// - a pickup (kPickups, kRemotePickups) whose reference or base has no ID on the other side is left out (a mod's item or
//   plant some game lacks is that game's own), and a batch left with none is not sent (kDrop).
// - a door's or a trap's cell (RefState::cell, Trap::cell) with no ID on the other side is none (0) there: the word stands.
// - a use's effect's cell and a kept piece's (UseEffect::cell, UseMark::cell) with none is none there too; a kept piece
//   (kHostMarks, kUseMarks, kPieceMarks) whose reference has none is left out, and a batch left with none is not sent.
// - a puzzle's group (kPuzzles, kPuzzleWords) with a thing that has none on the other side is not sent: half of one is wrong.
// - a door of the host's record (kHostRefs) whose reference has none is left out, and a batch left with none is not sent.
// - a trap (kTraps, kRemoteTraps, kHostTraps) whose reference or base has no ID on the other side is left out (a mod's trap some game
//   lacks is that game's own), and a batch left with none is not sent (kDrop).
// - a ping (kPing) at a thing with no ID on the other side is one at the spot it was at; a waypoint (kWaypoint) in a
//   worldspace with none is no waypoint there;
// - a quest's reward (kQuestReward, kRemoteQuestReward) whose quest or item has none is not sent (kDrop): that game's
//   players get nothing of it, never another item.
// - an encounter zone's level (kZoneLevels) or a levelled NPC's roll (kRolls, kSessionRolls) whose zone or reference has no
//   ID on the other side is left out; a roll whose pick or original has none keeps the reference with 0 there (that game
//   lacks the enemy the others met: its own roll stands).
// - a gift of a quest's object (kQuestGifts, kRemoteQuestGifts) whose quest, item or placed thing has none is left out, and
//   a message left with none is not sent; the object that gave it is a detail;
// - what a mod's quest looks like (kQuestPlan) whose quest has no ID on the other side is left out, and a message left with
//   none is not sent (kDrop).
// - a co-op rule (kQuestRules), or a mark of a story with two sides (kSideRows), whose quest has no ID on the other side is left out; a message left with none is not sent
//   (kDrop) unless it begins the set.
// - an NPC's form or hover (kNpcRace, kHover) whose NPC or new race has none is not sent (kDrop): it stays as it is there.
// - a raised body (kNpcUp) that has none is not sent (kDrop).
// - a scene (kScene) whose scene or quest has none is not sent (kDrop), and one of its cast that has none is left out; an NPC's
//   protection (kNpcGuard) whose NPC has none is not sent (kDrop).
// - what a player in their opening is like (kOpening) goes as the message it carries does.
// A runtime form (FF, FormIds::IsRuntime: made by one game as it ran) has no ID in any other game, so it is skipped the
// same way, both ways, whatever the two load orders; the sender sends the plugin form it was made from instead where it
// has one (FormIds::Shareable), and a receiver never looks one up.
// Result says what was skipped and which IDs had none; SkipLog names each plugin skipped once. Free of the game:
// tests/FormTranslateTests.cpp. Each new message type is put in CarriesForms (its switch names every type, so the
// compiler points at a type left out), and one that carries a form ID gets its case in Translate.
namespace FormTranslate
{
	enum class Way
	{
		kToSession,  // ours, going out
		kToLocal,    // the session's, coming in
	};

	struct Result
	{
		enum class Kind
		{
			kSame,     // send or read the packet as it is
			kChanged,  // send or read `packet` instead
			kDrop,     // nothing of it is the other side's: neither send nor read it
		};
		Kind                       kind = Kind::kSame;
		std::vector<std::uint8_t>  packet;
		std::uint32_t              entries = 0;      // list entries left out
		std::uint32_t              fields = 0;       // details set to none
		bool                       placeless = false;  // a place set to nowhere this game has
		std::vector<std::uint32_t> unmapped;         // the IDs that had none, in the numbering they came in (the first few)
		std::uint32_t              runtime = 0;      // of the IDs that had none, the runtime forms

		[[nodiscard]] bool Skipped() const { return entries != 0 || fields != 0 || placeless; }
	};

	inline constexpr std::size_t MAX_UNMAPPED_KEPT = 8;

	// Whether a message type carries form IDs: every type is named, so a new one left out is a compiler warning here.
	[[nodiscard]] constexpr bool CarriesForms(Protocol::MessageType a_type)
	{
		using MT = Protocol::MessageType;
		switch (a_type) {
		case MT::kPlayerState:
		case MT::kRemoteState:
		case MT::kPlayerLooks:
		case MT::kRemoteLooks:
		case MT::kRefState:
		case MT::kRemoteRefState:
		case MT::kActivate:
		case MT::kRemoteActivate:
		case MT::kRefRefused:
		case MT::kQuests:
		case MT::kQuestWorld:
		case MT::kRemoteQuests:
		case MT::kQuestAnswer:
		case MT::kClock:
		case MT::kRemoteClock:
		case MT::kLoot:
		case MT::kRemoteLoot:
		case MT::kLootAnswer:
		case MT::kHouses:
		case MT::kHouseChests:
		case MT::kHouseRights:
		case MT::kReportDrop:
		case MT::kDropPlaced:
		case MT::kDropList:
		case MT::kDropsLent:
		case MT::kDropYours:
		case MT::kNpcClaims:
		case MT::kNpcOwners:
		case MT::kNpcStates:
		case MT::kNpcActions:
		case MT::kNpcGear:
		case MT::kNpcHits:
		case MT::kNpcReactions:
		case MT::kSneakSeen:
		case MT::kNpcHitAnswers:
		case MT::kNpcHealths:
		case MT::kNpcDeaths:
		case MT::kPlayerFace:
		case MT::kRemoteFace:
		case MT::kRides:
		case MT::kShots:
		case MT::kSits:
		case MT::kPairs:
		case MT::kNpcEffects:
		case MT::kSlowTimes:
		case MT::kMadeEffects:
		case MT::kLooks:
		case MT::kHover:
		case MT::kNpcRace:
		case MT::kAllies:
		case MT::kFollowers:
		case MT::kHorses:
		case MT::kHorseOwners:
		case MT::kHorseAsk:
		case MT::kHorseAnswer:
		case MT::kFollowerOwners:
		case MT::kPlayerHits:
		case MT::kNpcMinds:
		case MT::kDragonAttacks:
		case MT::kDragonStandDown:
		case MT::kDragonsUp:
		case MT::kNpcChanged:
		case MT::kScene:
		case MT::kNpcGuard:
		case MT::kNpcUp:
		case MT::kNpcMades:
		case MT::kKnocks:
		case MT::kPlayerStatus:
		case MT::kRemoteStatus:
		case MT::kMapMarkers:
		case MT::kTrip:
		case MT::kBring:
		case MT::kGroupDown:
		case MT::kPing:
		case MT::kWaypoint:
		case MT::kObjectHolds:
		case MT::kObjectRests:
		case MT::kBodies:
		case MT::kWeatherAsk:
		case MT::kRemoteWeatherAsk:
		case MT::kQuestRun:
		case MT::kRemoteQuestRun:
		case MT::kLine:
		case MT::kRemoteLine:
		case MT::kTalk:
		case MT::kTalkAnswer:
		case MT::kUseEffects:
		case MT::kRemoteUseEffects:
		case MT::kPieceChanges:
		case MT::kPickups:
		case MT::kRemotePickups:
		case MT::kTraps:
		case MT::kRemoteTraps:
		case MT::kAltars:
		case MT::kRemoteAltars:
		case MT::kTriggersDone:
		case MT::kHostTriggers:
		case MT::kHostMarks:
		case MT::kUseMarks:
		case MT::kPieceMarks:
		case MT::kPuzzles:
		case MT::kPuzzleWords:
		case MT::kHostRefs:
		case MT::kHostTraps:
		case MT::kHostForgot:
		case MT::kQuestReward:
		case MT::kRemoteQuestReward:
		case MT::kCrimeNews:
		case MT::kRemoteCrimeNews:
		case MT::kZoneLevels:
		case MT::kRolls:
		case MT::kSessionRolls:
		case MT::kQuestGifts:
		case MT::kRemoteQuestGifts:
		case MT::kQuestPlan:
		case MT::kQuestRules:
		case MT::kSideRows:
		case MT::kFriendRun:
		case MT::kFriendRunAnswer:
		case MT::kOpening:  // in the message it carries
			return true;
		case MT::kOwnSides:  // stories by their number
		case MT::kSides:
		case MT::kSideAsk:
		case MT::kClaimDrop:  // drop numbers, no forms
		case MT::kChat:  // a player's words, and numbers
		case MT::kRemoteChat:
		case MT::kChatRefused:
		case MT::kDropGone:
		case MT::kDropBook:
		case MT::kDropsSaved:
		case MT::kDropRecord:
		case MT::kAskLoot:  // a ledger: numbers, no forms
		case MT::kLootCaughtUp:
		case MT::kHello:  // a load order is plugin names, not form IDs
		case MT::kWelcome:
		case MT::kReject:
		case MT::kPlayerJoined:
		case MT::kPlayerLeft:
		case MT::kHeartbeat:
		case MT::kHeartbeatAck:
		case MT::kPluginTable:
		case MT::kPlayerMods:
		case MT::kHostCommand:
		case MT::kHouseDefault:
		case MT::kRemoved:
		case MT::kHostInfo:
		case MT::kJoinRule:
		case MT::kJoinWait:
		case MT::kChallenge:
		case MT::kJoinRequests:
		case MT::kJoinAnswer:
		case MT::kRules:
		case MT::kBlowDamage:
		case MT::kSneakSelf:  // numbers alone
		case MT::kAskRefStates:
		case MT::kAskQuests:
		case MT::kQuestReset:
		case MT::kPlayerActions:  // a player's graph events: names, no form
		case MT::kRemoteActions:
		case MT::kNpcMadeAnswers:  // spawns alone (a maker's own ids, never translated) and a verdict
		case MT::kDowned:  // a player's down: a player id and a state
		case MT::kHelpUp:
		case MT::kSkillShare:  // an amount of XP
		case MT::kAskObjectRests:  // the type alone
		case MT::kAskPickups:
		case MT::kAskTraps:
		case MT::kAskAltars:
		case MT::kAskTriggers:
		case MT::kQuestResetSeen:
		case MT::kMyLevel:  // levels alone
		case MT::kSessionLevel:
		case MT::kModLook:  // names, no forms (common/ModLooks.h)
		case MT::kHealsRestored:  // heals by their numbers
		case MT::kRestAsk:  // hours, players and words: no form
		case MT::kRestAnswer:
		case MT::kRestSelf:
		case MT::kRestDo:
		case MT::kRestState:
		case MT::kPingWord:  // a player and a word
			return false;
		}
		return false;  // a type this version does not know
	}

	namespace detail
	{
		struct Context
		{
			const FormIds::Mapper& mapper;
			Way                    way;
			Result&                out;
			bool                   changed = false;

			std::optional<std::uint32_t> Map(std::uint32_t a_id)
			{
				auto mapped = way == Way::kToSession ? mapper.ToSession(a_id) : mapper.ToLocal(a_id);
				if (!mapped && FormIds::IsRuntime(a_id)) {
					++out.runtime;
				}
				if (!mapped && out.unmapped.size() < MAX_UNMAPPED_KEPT && std::ranges::find(out.unmapped, a_id) == out.unmapped.end()) {
					out.unmapped.push_back(a_id);
				}
				return mapped;
			}

			// A form the message names (0 stays 0): false when it has no ID on the other side, a_id untouched then.
			bool Key(std::uint32_t& a_id)
			{
				if (a_id == 0) {
					return true;
				}
				const auto mapped = Map(a_id);
				if (!mapped) {
					return false;
				}
				changed = changed || *mapped != a_id;
				a_id = *mapped;
				return true;
			}

			// A detail: none (0) when it has no ID on the other side.
			void Detail(std::uint32_t& a_id)
			{
				if (!Key(a_id)) {
					a_id = 0;
					++out.fields;
					changed = true;
				}
			}

			// The IDs of a list that have one on the other side; the rest are left out.
			void Ids(std::vector<std::uint32_t>& a_list)
			{
				std::vector<std::uint32_t> kept;
				kept.reserve(a_list.size());
				for (auto id : a_list) {
					if (Key(id)) {
						kept.push_back(id);
					}
				}
				const auto left = a_list.size() - kept.size();
				out.entries += static_cast<std::uint32_t>(left);
				changed = changed || left != 0;
				a_list = std::move(kept);
			}

			// A cell and a worldspace, one place: both, or nowhere (both 0) when either has no ID on the other side.
			void Place(std::uint32_t& a_cell, std::uint32_t& a_worldspace)
			{
				auto cell = a_cell;
				auto worldspace = a_worldspace;
				if (Key(cell) && Key(worldspace)) {
					a_cell = cell;
					a_worldspace = worldspace;
					return;
				}
				a_cell = 0;
				a_worldspace = 0;
				out.placeless = true;
				changed = true;
			}

			// An NPC (Protocol::NpcKey): a load-order reference goes by its plugin, false when it has no ID on the other
			// side; a spawn's id is its spawner's game's own runtime reference, never translated (no other game has it).
			// One named with its owner (a player's own horse) may be of the load order: by its plugin too.
			bool Npc(Protocol::NpcKey& a_key)
			{
				return (a_key.IsSpawn() && FormIds::IsRuntime(a_key.id)) || (a_key.id != 0 && Key(a_key.id));
			}

			// A place that must be had whole (an NPC's): false when either half has no ID on the other side.
			bool WholePlace(std::uint32_t& a_cell, std::uint32_t& a_worldspace)
			{
				auto cell = a_cell;
				auto worldspace = a_worldspace;
				if (!Key(cell) || !Key(worldspace)) {
					return false;
				}
				a_cell = cell;
				a_worldspace = worldspace;
				return true;
			}

			// The entries of a list a_keep says have IDs on the other side (mapping them as it goes); the rest are left out.
			template <class T, class Keep>
			void Entries(std::vector<T>& a_list, Keep a_keep)
			{
				std::vector<T> kept;
				kept.reserve(a_list.size());
				for (auto& entry : a_list) {
					if (a_keep(entry)) {
						kept.push_back(std::move(entry));
					}
				}
				const auto left = a_list.size() - kept.size();
				a_list = std::move(kept);
				out.entries += static_cast<std::uint32_t>(left);
				changed = changed || left != 0;
			}
		};

		template <class T, class Decode, class MapFn>
		void Apply(std::span<const std::uint8_t> a_packet, Context& a_ctx, Decode a_decode, MapFn a_map)
		{
			auto msg = a_decode(a_packet);
			if (!msg) {
				return;  // as it is: the reader refuses it as it would have
			}
			T& value = *msg;
			a_map(value);
			if (a_ctx.changed) {
				a_ctx.out.kind = Result::Kind::kChanged;
				a_ctx.out.packet = Protocol::Encode(static_cast<const T&>(value));
			}
		}

		// Levelled NPCs' rolls: one the other side lacks (a mod's NPC) is left out; a pick or an original it lacks (a mod adds
		// an enemy to a list in one game alone) reads none: coming in, that game keeps its own roll, still hearing of the
		// life; going out, the server refuses it.
		inline void ApplyRolls(std::span<const std::uint8_t> a_packet, Context& a_ctx, Protocol::MessageType a_type)
		{
			auto msg = Protocol::DecodeRolls(a_packet);
			if (!msg) {
				return;
			}
			a_ctx.Entries(msg->rolls, [&](Protocol::Roll& a_roll) { return a_ctx.Key(a_roll.ref); });
			for (auto& roll : msg->rolls) {
				a_ctx.Detail(roll.original);
				a_ctx.Detail(roll.pick);
			}
			if (a_ctx.changed) {
				a_ctx.out.kind = Result::Kind::kChanged;
				a_ctx.out.packet = Protocol::Encode(*msg, a_type);
			}
		}

		// A message about one reference, written back with its own type (kRefState or kRemoteRefState, kActivate or
		// kRemoteActivate, kRefRefused): the reference, or 0 when it has none on the other side.
		template <class T, class Decode>
		void ApplyRef(std::span<const std::uint8_t> a_packet, Context& a_ctx, Protocol::MessageType a_type, Decode a_decode)
		{
			auto msg = a_decode(a_packet);
			if (!msg) {
				return;
			}
			a_ctx.Detail(msg->refId);
			if (a_ctx.changed) {
				a_ctx.out.kind = Result::Kind::kChanged;
				a_ctx.out.packet = Protocol::Encode(static_cast<const T&>(*msg), a_type);
			}
		}

		// A door's word: its reference as ApplyRef has it, and its cell, none when that has no ID on the other side.
		inline void ApplyRefState(std::span<const std::uint8_t> a_packet, Context& a_ctx, Protocol::MessageType a_type)
		{
			auto msg = Protocol::DecodeRefState(a_packet);
			if (!msg) {
				return;
			}
			a_ctx.Detail(msg->refId);
			a_ctx.Detail(msg->cell);
			if (a_ctx.changed) {
				a_ctx.out.kind = Result::Kind::kChanged;
				a_ctx.out.packet = Protocol::Encode(*msg, a_type);
			}
		}

		// The doors of the host's record: those whose reference has an ID on the other side (none left is kDrop).
		inline void ApplyHostRefs(std::span<const std::uint8_t> a_packet, Context& a_ctx)
		{
			auto msg = Protocol::DecodeHostRefs(a_packet);
			if (!msg) {
				return;
			}
			a_ctx.Entries(msg->states, [&](Protocol::RefState& a_state) {
				if (!a_ctx.Key(a_state.refId)) {
					return false;
				}
				a_ctx.Detail(a_state.cell);
				return true;
			});
			if (msg->states.empty()) {
				a_ctx.out.kind = Result::Kind::kDrop;
			} else if (a_ctx.changed) {
				a_ctx.out.kind = Result::Kind::kChanged;
				a_ctx.out.packet = Protocol::Encode(*msg);
			}
		}

		// How a puzzle stands: whole or not at all, so a group with a thing the other side lacks is not sent (kDrop).
		inline void ApplyPuzzles(std::span<const std::uint8_t> a_packet, Context& a_ctx, Protocol::MessageType a_type)
		{
			auto msg = Protocol::DecodePuzzles(a_packet);
			if (!msg) {
				return;
			}
			for (auto& part : msg->group.parts) {
				if (!a_ctx.Key(part.ref)) {
					a_ctx.out.kind = Result::Kind::kDrop;
					return;
				}
				a_ctx.Detail(part.cell);
			}
			if (a_ctx.changed) {
				a_ctx.out.kind = Result::Kind::kChanged;
				a_ctx.out.packet = Protocol::Encode(*msg, a_type);
			}
		}

		// The pieces uses switched or moved: those whose reference has an ID on the other side (none left is kDrop).
		inline void ApplyUseMarks(std::span<const std::uint8_t> a_packet, Context& a_ctx, Protocol::MessageType a_type)
		{
			auto msg = Protocol::DecodeUseMarks(a_packet);
			if (!msg) {
				return;
			}
			a_ctx.Entries(msg->marks, [&](Protocol::UseMark& a_mark) {
				if (!a_ctx.Key(a_mark.ref)) {
					return false;
				}
				a_ctx.Detail(a_mark.cell);
				return true;
			});
			if (msg->marks.empty()) {
				a_ctx.out.kind = Result::Kind::kDrop;
			} else if (a_ctx.changed) {
				a_ctx.out.kind = Result::Kind::kChanged;
				a_ctx.out.packet = Protocol::Encode(*msg, a_type);
			}
		}

		// What the host's game put back: the references with an ID on the other side (none left is kDrop).
		inline void ApplyHostForgot(std::span<const std::uint8_t> a_packet, Context& a_ctx)
		{
			auto msg = Protocol::DecodeHostForgot(a_packet);
			if (!msg) {
				return;
			}
			a_ctx.Entries(msg->refs, [&](std::uint32_t& a_ref) { return a_ctx.Key(a_ref); });
			if (msg->refs.empty()) {
				a_ctx.out.kind = Result::Kind::kDrop;
			} else if (a_ctx.changed) {
				a_ctx.out.kind = Result::Kind::kChanged;
				a_ctx.out.packet = Protocol::Encode(*msg);
			}
		}

		// A quest's run, written back with its own type: its quest, or kDrop when the quest has no ID on the other side (a
		// mod's quest that game lacks is its own); each fill's reference or location, or kUnknown when it has none there
		// (that game's own pick stays in that alias).
		inline void ApplyQuestRun(std::span<const std::uint8_t> a_packet, Context& a_ctx, Protocol::MessageType a_type)
		{
			auto msg = Protocol::DecodeQuestRun(a_packet);
			if (!msg) {
				return;
			}
			if (!a_ctx.Key(msg->questId)) {
				a_ctx.out.kind = Result::Kind::kDrop;
				return;
			}
			for (auto& fill : msg->fills) {
				if (fill.kind != Protocol::AliasFill::kRef && fill.kind != Protocol::AliasFill::kLoc) {
					continue;
				}
				if (!a_ctx.Key(fill.refId)) {
					fill.refId = 0;
					fill.kind = Protocol::AliasFill::kUnknown;
					++a_ctx.out.fields;
					a_ctx.changed = true;
				}
			}
			if (a_ctx.changed) {
				a_ctx.out.kind = Result::Kind::kChanged;
				a_ctx.out.packet = Protocol::Encode(*msg, a_type);
			}
		}

		// A quest batch, written back with its own type: the entries whose quest has an ID on the other side; none left
		// is kDrop (an empty batch is no message).
		inline void ApplyQuests(std::span<const std::uint8_t> a_packet, Context& a_ctx, Protocol::MessageType a_type)
		{
			auto msg = Protocol::DecodeQuestBatch(a_packet);
			if (!msg) {
				return;
			}
			std::vector<Protocol::QuestEntry> kept;
			kept.reserve(msg->entries.size());
			for (auto entry : msg->entries) {
				if (a_ctx.Key(entry.questId)) {
					kept.push_back(entry);
				}
			}
			const auto left = msg->entries.size() - kept.size();
			a_ctx.out.entries += static_cast<std::uint32_t>(left);
			if (kept.empty()) {
				a_ctx.out.kind = Result::Kind::kDrop;
				return;
			}
			if (a_ctx.changed || left != 0) {
				msg->entries = std::move(kept);
				a_ctx.out.kind = Result::Kind::kChanged;
				a_ctx.out.packet = Protocol::Encode(*msg, a_type);
			}
		}

		// A clock, written back with its own type (kClock or kRemoteClock): its worldspace and its weather, each none (0)
		// when it has no ID on the other side. A weather is said only for a worldspace: with the worldspace gone, the
		// weather goes too (a mod's worldspace another game lacks says nothing of that game's skies).
		inline void ApplyClock(std::span<const std::uint8_t> a_packet, Context& a_ctx, Protocol::MessageType a_type)
		{
			auto msg = Protocol::DecodeClockState(a_packet);
			if (!msg) {
				return;
			}
			a_ctx.Detail(msg->worldspace);
			if (msg->worldspace == 0 && msg->weather != 0) {
				msg->weather = 0;
				++a_ctx.out.fields;
				a_ctx.changed = true;
			} else {
				a_ctx.Detail(msg->weather);
			}
			if (a_ctx.changed) {
				a_ctx.out.kind = Result::Kind::kChanged;
				a_ctx.out.packet = Protocol::Encode(*msg, a_type);
			}
		}

		// A player's trouble with the law, written back with its own type: its hold, or none (0) when it has no ID on the
		// other side (the notice leaves the place out).
		inline void ApplyCrimeNews(std::span<const std::uint8_t> a_packet, Context& a_ctx, Protocol::MessageType a_type)
		{
			auto msg = Protocol::DecodeCrimeNews(a_packet);
			if (!msg) {
				return;
			}
			a_ctx.Detail(msg->hold);
			if (a_ctx.changed) {
				a_ctx.out.kind = Result::Kind::kChanged;
				a_ctx.out.packet = Protocol::Encode(*msg, a_type);
			}
		}

		// A batch of loot moves, written back with its own type. kRemoteLoot: the moves whose holder and item (an emptied
		// marker has none) have IDs on the other side; none left is kDrop. kLoot and kLootAnswer: every move kept, a form
		// with no ID made 0, so each of a game's moves is answered once.
		// The forms of an item's marks, all or none: false, and nothing changed, when this side lacks one of them.
		[[nodiscard]] inline bool MapMarks(Context& a_ctx, Protocol::ItemMarks& a_marks)
		{
			auto       marks = a_marks;
			const auto known = [&](Protocol::MadePart& a_part) { return a_ctx.Key(a_part.effect); };
			if (!a_ctx.Key(marks.enchantment) || !a_ctx.Key(marks.poison) || !std::ranges::all_of(marks.made, known) || !std::ranges::all_of(marks.poisonMade, known)) {
				return false;
			}
			a_marks = std::move(marks);
			return true;
		}

		inline void ApplyLoot(std::span<const std::uint8_t> a_packet, Context& a_ctx, Protocol::MessageType a_type)
		{
			auto msg = Protocol::DecodeLootBatch(a_packet);
			if (!msg) {
				return;
			}
			if (a_type == Protocol::MessageType::kRemoteLoot) {
				std::vector<Protocol::LootEntry> kept;
				kept.reserve(msg->entries.size());
				for (auto entry : msg->entries) {
					// a spawn's body: its spawner's own id, never translated (as a spawn key's)
					if (((entry.spawner != 0 && FormIds::IsRuntime(entry.holderId)) || a_ctx.Key(entry.holderId)) && a_ctx.Key(entry.itemId) && MapMarks(a_ctx, entry.marks)) {
						a_ctx.Detail(entry.house);
						a_ctx.Detail(entry.stolenFrom);  // someone this game lacks: the item comes all the same, unmarked
						kept.push_back(entry);
					}
				}
				const auto left = msg->entries.size() - kept.size();
				a_ctx.out.entries += static_cast<std::uint32_t>(left);
				if (kept.empty()) {
					a_ctx.out.kind = Result::Kind::kDrop;
					return;
				}
				if (a_ctx.changed || left != 0) {
					msg->entries = std::move(kept);
					a_ctx.out.kind = Result::Kind::kChanged;
					a_ctx.out.packet = Protocol::Encode(*msg, a_type);
				}
				return;
			}
			for (auto& entry : msg->entries) {
				if (entry.spawner == 0 || !FormIds::IsRuntime(entry.holderId)) {
					a_ctx.Detail(entry.holderId);
				}
				a_ctx.Detail(entry.itemId);
				if (!MapMarks(a_ctx, entry.marks)) {
					// No plain one in its place: refused as a move of no item, and answered by its tag.
					entry.itemId = 0;
					entry.marks = {};
					entry.back = false;
					a_ctx.changed = true;
				}
				a_ctx.Detail(entry.stolenFrom);
				a_ctx.Detail(entry.house);
			}
			if (a_ctx.changed) {
				a_ctx.out.kind = Result::Kind::kChanged;
				a_ctx.out.packet = Protocol::Encode(*msg, a_type);
			}
		}

		// A dropped item's forms: its base, enchantment (each effect of a made one) and poison all, or its base 0 (this side lacks one of them: another
		// item); its place, or nowhere.
		inline void MapDrop(Context& a_ctx, Protocol::DroppedItem& a_drop)
		{
			auto base = a_drop.base;
			auto enchantment = a_drop.enchantment;
			auto poison = a_drop.poison;
			auto made = a_drop.made;
			if (a_ctx.Key(base) && a_ctx.Key(enchantment) && a_ctx.Key(poison) && std::ranges::all_of(made, [&](Protocol::MadePart& a_part) { return a_ctx.Key(a_part.effect); })) {
				a_drop.base = base;
				a_drop.enchantment = enchantment;
				a_drop.poison = poison;
				a_drop.made = std::move(made);
			} else if (a_drop.base != 0) {
				a_drop.base = 0;
				++a_ctx.out.fields;
				a_ctx.changed = true;
			}
			a_ctx.Place(a_drop.cell, a_drop.worldspace);
		}

		inline void ApplyDrop(std::span<const std::uint8_t> a_packet, Context& a_ctx, Protocol::MessageType a_type)
		{
			auto msg = Protocol::DecodeDroppedItem(a_packet);
			if (!msg) {
				return;
			}
			MapDrop(a_ctx, *msg);
			if (a_ctx.changed) {
				a_ctx.out.kind = Result::Kind::kChanged;
				a_ctx.out.packet = Protocol::Encode(*msg, a_type);
			}
		}

		// Every drop of a list is kept (a game removes its copies of the ones a list lacks), each mapped as one.
		inline void ApplyDropList(std::span<const std::uint8_t> a_packet, Context& a_ctx, Protocol::MessageType a_type)
		{
			auto msg = Protocol::DecodeDropList(a_packet);
			if (!msg) {
				return;
			}
			for (auto& drop : msg->drops) {
				MapDrop(a_ctx, drop);
			}
			if (a_ctx.changed) {
				a_ctx.out.kind = Result::Kind::kChanged;
				a_ctx.out.packet = Protocol::Encode(*msg, a_type);
			}
		}

		// A race the other side lacks reads 0 (a Nord there), a worn item it lacks is left out, and a held object (each
		// hand's, the ammunition, the voice) it lacks reads 0 with its unnamed bit set: the stand-in keeps what it has
		// there rather than show an empty hand.
		// A weather ask, written back with its own type: a release names no forms; an ask to set a weather needs both its
		// worldspace and its weather on the other side, else it is kDrop (nothing could be set from it).
		inline void ApplyWeatherAsk(std::span<const std::uint8_t> a_packet, Context& a_ctx, Protocol::MessageType a_type)
		{
			auto msg = Protocol::DecodeWeatherAsk(a_packet);
			if (!msg || msg->release) {
				return;
			}
			a_ctx.Detail(msg->worldspace);
			a_ctx.Detail(msg->weather);
			if (msg->worldspace == 0 || msg->weather == 0) {
				a_ctx.out.kind = Result::Kind::kDrop;
				return;
			}
			if (a_ctx.changed) {
				a_ctx.out.kind = Result::Kind::kChanged;
				a_ctx.out.packet = Protocol::Encode(*msg, a_type);
			}
		}

		// A conversation's line, written back with its own type: its speaker and its info, each 0 when it has no ID on the
		// other side (the reader shows the line by the speaker's name, and as text alone: a mod's NPC or line it lacks).
		inline void ApplyLine(std::span<const std::uint8_t> a_packet, Context& a_ctx, Protocol::MessageType a_type)
		{
			auto msg = Protocol::DecodeLine(a_packet);
			if (!msg) {
				return;
			}
			a_ctx.Detail(msg->speaker);
			if (!a_ctx.Key(msg->info)) {
				msg->info = 0;
				msg->response = 0;  // a response number names a response of that info alone
				++a_ctx.out.fields;
				a_ctx.changed = true;
			}
			if (a_ctx.changed) {
				a_ctx.out.kind = Result::Kind::kChanged;
				a_ctx.out.packet = Protocol::Encode(*msg, a_type);
			}
		}

		// A mechanism's use, written back with its own type: the mechanism, or 0 when it has none on the other side; each
		// lent item whose base has none there is left out.
		inline void ApplyActivation(std::span<const std::uint8_t> a_packet, Context& a_ctx, Protocol::MessageType a_type)
		{
			auto msg = Protocol::DecodeActivation(a_packet);
			if (!msg) {
				return;
			}
			a_ctx.Detail(msg->refId);
			std::vector<Protocol::LentItem> kept;
			kept.reserve(msg->lent.size());
			for (auto item : msg->lent) {
				if (a_ctx.Key(item.base)) {
					kept.push_back(item);
				}
			}
			const auto left = msg->lent.size() - kept.size();
			a_ctx.out.entries += static_cast<std::uint32_t>(left);
			if (a_ctx.changed || left != 0) {
				msg->lent = std::move(kept);
				a_ctx.out.kind = Result::Kind::kChanged;
				a_ctx.out.packet = Protocol::Encode(*msg, a_type);
			}
		}

		// What a use did, written back with its own type: the effects whose reference has an ID on the other side (none
		// left is kDrop: a batch with no effect can't be read); the mechanism, or 0.
		inline void ApplyUseEffects(std::span<const std::uint8_t> a_packet, Context& a_ctx, Protocol::MessageType a_type)
		{
			auto msg = Protocol::DecodeUseEffects(a_packet);
			if (!msg) {
				return;
			}
			a_ctx.Detail(msg->mechanism);
			std::vector<Protocol::UseEffect> kept;
			kept.reserve(msg->effects.size());
			for (auto& effect : msg->effects) {
				if (a_ctx.Key(effect.ref)) {
					a_ctx.Detail(effect.cell);
					kept.push_back(std::move(effect));
				}
			}
			const auto left = msg->effects.size() - kept.size();
			a_ctx.out.entries += static_cast<std::uint32_t>(left);
			if (kept.empty()) {
				a_ctx.out.kind = Result::Kind::kDrop;
				return;
			}
			if (a_ctx.changed || left != 0) {
				msg->effects = std::move(kept);
				a_ctx.out.kind = Result::Kind::kChanged;
				a_ctx.out.packet = Protocol::Encode(*msg, a_type);
			}
		}

		// Pickups, written back with their own type: the entries whose reference and base both have an ID on the other side
		// (none left is kDrop: a batch with no entry can't be read).
		inline void ApplyPickups(std::span<const std::uint8_t> a_packet, Context& a_ctx, Protocol::MessageType a_type)
		{
			auto msg = Protocol::DecodePickupBatch(a_packet);
			if (!msg) {
				return;
			}
			std::vector<Protocol::Pickup> kept;
			kept.reserve(msg->entries.size());
			for (auto entry : msg->entries) {
				if (a_ctx.Key(entry.ref) && a_ctx.Key(entry.base)) {
					kept.push_back(entry);
				}
			}
			const auto left = msg->entries.size() - kept.size();
			a_ctx.out.entries += static_cast<std::uint32_t>(left);
			if (kept.empty()) {
				a_ctx.out.kind = Result::Kind::kDrop;
				return;
			}
			if (a_ctx.changed || left != 0) {
				msg->entries = std::move(kept);
				a_ctx.out.kind = Result::Kind::kChanged;
				a_ctx.out.packet = Protocol::Encode(*msg, a_type);
			}
		}

		// What quests look like: those the other side has.
		inline void ApplyQuestPlan(std::span<const std::uint8_t> a_packet, Context& a_ctx)
		{
			auto msg = Protocol::DecodeQuestPlan(a_packet);
			if (!msg) {
				return;
			}
			std::vector<Protocol::QuestPrint> kept;
			kept.reserve(msg->entries.size());
			for (auto entry : msg->entries) {
				if (a_ctx.Key(entry.questId)) {
					kept.push_back(entry);
				}
			}
			const auto left = msg->entries.size() - kept.size();
			a_ctx.out.entries += static_cast<std::uint32_t>(left);
			if (kept.empty()) {
				a_ctx.out.kind = Result::Kind::kDrop;
				return;
			}
			if (a_ctx.changed || left != 0) {
				msg->entries = std::move(kept);
				a_ctx.out.kind = Result::Kind::kChanged;
				a_ctx.out.packet = Protocol::Encode(*msg);
			}
		}

		// Co-op rules: those whose quest the other side has.
		inline void ApplyQuestRules(std::span<const std::uint8_t> a_packet, Context& a_ctx)
		{
			auto msg = Protocol::DecodeQuestRules(a_packet);
			if (!msg) {
				return;
			}
			std::vector<Protocol::QuestRule> kept;
			kept.reserve(msg->rules.size());
			for (auto rule : msg->rules) {
				if (a_ctx.Key(rule.questId)) {
					kept.push_back(rule);
				}
			}
			const auto left = msg->rules.size() - kept.size();
			a_ctx.out.entries += static_cast<std::uint32_t>(left);
			if (kept.empty() && !msg->first) {
				a_ctx.out.kind = Result::Kind::kDrop;
				return;
			}
			if (a_ctx.changed || left != 0) {
				msg->rules = std::move(kept);
				a_ctx.out.kind = Result::Kind::kChanged;
				a_ctx.out.packet = Protocol::Encode(*msg);
			}
		}

		// The marks of the stories with two sides: those whose quest the other side has.
		inline void ApplySideRows(std::span<const std::uint8_t> a_packet, Context& a_ctx)
		{
			auto msg = Protocol::DecodeSideRows(a_packet);
			if (!msg) {
				return;
			}
			std::vector<Protocol::SideMark> kept;
			kept.reserve(msg->marks.size());
			for (auto mark : msg->marks) {
				if (a_ctx.Key(mark.questId)) {
					kept.push_back(mark);
				}
			}
			const auto left = msg->marks.size() - kept.size();
			a_ctx.out.entries += static_cast<std::uint32_t>(left);
			if (kept.empty() && !msg->first) {
				a_ctx.out.kind = Result::Kind::kDrop;
				return;
			}
			if (a_ctx.changed || left != 0) {
				msg->marks = std::move(kept);
				a_ctx.out.kind = Result::Kind::kChanged;
				a_ctx.out.packet = Protocol::Encode(*msg);
			}
		}

		inline void ApplyFriendRunAnswer(std::span<const std::uint8_t> a_packet, Context& a_ctx)
		{
			auto msg = Protocol::DecodeFriendRunAnswer(a_packet);
			if (!msg) {
				return;
			}
			if (!a_ctx.Key(msg->questId)) {
				a_ctx.out.kind = Result::Kind::kDrop;
			} else if (a_ctx.changed) {
				a_ctx.out.kind = Result::Kind::kChanged;
				a_ctx.out.packet = Protocol::Encode(*msg);
			}
		}

		// The trigger areas set off: the ones that have an ID on the other side (none left is kDrop).
		inline void ApplyTriggersDone(std::span<const std::uint8_t> a_packet, Context& a_ctx, Protocol::MessageType a_type)
		{
			auto msg = Protocol::DecodeTriggersDone(a_packet);
			if (!msg) {
				return;
			}
			std::vector<std::uint32_t> kept;
			kept.reserve(msg->refs.size());
			for (auto ref : msg->refs) {
				if (a_ctx.Key(ref)) {
					kept.push_back(ref);
				}
			}
			const auto left = msg->refs.size() - kept.size();
			msg->refs = std::move(kept);
			a_ctx.out.entries += static_cast<std::uint32_t>(left);
			if (msg->refs.empty()) {
				a_ctx.out.kind = Result::Kind::kDrop;
			} else if (a_ctx.changed || left != 0) {
				a_ctx.out.kind = Result::Kind::kChanged;
				a_ctx.out.packet = Protocol::Encode(*msg, a_type);
			}
		}

		// Traps, written back with their own type: the entries whose reference and base both have an ID on the other side
		// (none left is kDrop: a batch with no entry can't be read).
		inline void ApplyTraps(std::span<const std::uint8_t> a_packet, Context& a_ctx, Protocol::MessageType a_type)
		{
			auto msg = Protocol::DecodeTrapBatch(a_packet);
			if (!msg) {
				return;
			}
			std::vector<Protocol::Trap> kept;
			kept.reserve(msg->entries.size());
			for (auto entry : msg->entries) {
				if (a_ctx.Key(entry.ref) && a_ctx.Key(entry.base)) {
					a_ctx.Detail(entry.cell);
					kept.push_back(entry);
				}
			}
			const auto left = msg->entries.size() - kept.size();
			a_ctx.out.entries += static_cast<std::uint32_t>(left);
			if (kept.empty()) {
				a_ctx.out.kind = Result::Kind::kDrop;
				return;
			}
			if (a_ctx.changed || left != 0) {
				msg->entries = std::move(kept);
				a_ctx.out.kind = Result::Kind::kChanged;
				a_ctx.out.packet = Protocol::Encode(*msg, a_type);
			}
		}

		// Altars, written back with their own type: an altar goes whole or not at all. One of whose things the other side lacks would
		// be told of less than lies there, and hand it back. The last batch goes though none is left: it says that was all.
		inline void ApplyAltars(std::span<const std::uint8_t> a_packet, Context& a_ctx, Protocol::MessageType a_type)
		{
			auto msg = Protocol::DecodeAltarBatch(a_packet);
			if (!msg) {
				return;
			}
			const auto                   key = [&](std::uint32_t& a_id) { return a_id == 0 || a_ctx.Key(a_id); };
			std::vector<Protocol::Altar> kept;
			kept.reserve(msg->altars.size());
			for (auto& altar : msg->altars) {
				bool whole = a_ctx.Key(altar.ref) && key(altar.via);
				whole = whole && key(altar.cell);
				for (auto* list : { &altar.things, &altar.took }) {
					for (auto& thing : *list) {
						whole = whole && a_ctx.Key(thing.base) && key(thing.via);
					}
				}
				if (whole) {
					kept.push_back(std::move(altar));
				}
			}
			const auto handed = std::erase_if(msg->handed, [&](Protocol::AltarThing& a_t) { return !a_ctx.Key(a_t.base); });
			const auto left = msg->altars.size() - kept.size() + handed;
			msg->altars = std::move(kept);
			a_ctx.out.entries += static_cast<std::uint32_t>(left);
			if (msg->altars.empty() && !msg->last) {
				a_ctx.out.kind = Result::Kind::kDrop;
			} else if (a_ctx.changed || left != 0) {
				a_ctx.out.kind = Result::Kind::kChanged;
				a_ctx.out.packet = Protocol::Encode(*msg, a_type);
			}
		}

		// A talk with an NPC (kTalk) and its answer (kTalkAnswer): kDrop when the NPC has no ID on the other side. That NPC
		// is the game's own (a mod's some game lacks): nobody else can talk with it in their game, so no talk of it is
		// kept, and a game that hears no answer talks on.
		inline void ApplyTalk(std::span<const std::uint8_t> a_packet, Context& a_ctx, Protocol::MessageType a_type)
		{
			if (a_type == Protocol::MessageType::kTalk) {
				auto msg = Protocol::DecodeTalk(a_packet);
				if (!msg) {
					return;
				}
				if (!a_ctx.Key(msg->ref)) {
					a_ctx.out.kind = Result::Kind::kDrop;
					return;
				}
				if (a_ctx.changed) {
					a_ctx.out.kind = Result::Kind::kChanged;
					a_ctx.out.packet = Protocol::Encode(*msg);
				}
				return;
			}
			auto msg = Protocol::DecodeTalkAnswer(a_packet);
			if (!msg) {
				return;
			}
			if (!a_ctx.Key(msg->ref)) {
				a_ctx.out.kind = Result::Kind::kDrop;
				return;
			}
			if (a_ctx.changed) {
				a_ctx.out.kind = Result::Kind::kChanged;
				a_ctx.out.packet = Protocol::Encode(*msg);
			}
		}

		// A quest's reward, written back with its own type: kDrop when its quest or its item has no ID on the other side (a
		// mod's quest or item that game lacks: its players get nothing of it, rather than another item).
		inline void ApplyReward(std::span<const std::uint8_t> a_packet, Context& a_ctx, Protocol::MessageType a_type)
		{
			auto msg = Protocol::DecodeQuestReward(a_packet);
			if (!msg) {
				return;
			}
			if (!a_ctx.Key(msg->questId) || !a_ctx.Key(msg->itemId)) {
				a_ctx.out.kind = Result::Kind::kDrop;
				return;
			}
			if (a_ctx.changed) {
				a_ctx.out.kind = Result::Kind::kChanged;
				a_ctx.out.packet = Protocol::Encode(*msg, a_type);
			}
		}

		// Gifts: those whose quest and item the other side has, and the placed thing when there is one; who gave it is a detail.
		inline void ApplyGifts(std::span<const std::uint8_t> a_packet, Context& a_ctx, Protocol::MessageType a_type)
		{
			auto msg = Protocol::DecodeQuestGifts(a_packet);
			if (!msg) {
				return;
			}
			std::vector<Protocol::QuestGift> kept;
			for (auto gift : msg->gifts) {
				if (a_ctx.Key(gift.questId) && a_ctx.Key(gift.itemId) && a_ctx.Key(gift.placed)) {
					a_ctx.Detail(gift.giver);
					kept.push_back(gift);
				}
			}
			const auto left = msg->gifts.size() - kept.size();
			a_ctx.out.entries += static_cast<std::uint32_t>(left);
			if (kept.empty()) {
				a_ctx.out.kind = Result::Kind::kDrop;
				return;
			}
			if (a_ctx.changed || left != 0) {
				msg->gifts = std::move(kept);
				a_ctx.out.kind = Result::Kind::kChanged;
				a_ctx.out.packet = Protocol::Encode(*msg, a_type);
			}
		}

		inline void MapLooks(Context& a_ctx, Protocol::PlayerLooks& a_looks)
		{
			const bool raced = a_looks.race != 0;
			a_ctx.Detail(a_looks.race);
			if (!a_ctx.Key(a_looks.faceRace)) {
				a_looks.faceRace = 0;
				a_ctx.changed = true;
			}
			if (raced && a_looks.race == 0) {
				a_looks.race = a_looks.faceRace;
			}
			a_ctx.Entries(a_looks.worn, [&](Protocol::Worn& a_piece) {
				if (a_piece.id != 0 && !a_ctx.Key(a_piece.id)) {
					if (a_piece.slots == 0) {
						return false;
					}
					a_piece.id = 0;
					++a_ctx.out.entries;
					a_ctx.changed = true;
				}
				return a_piece.id != 0 || a_piece.slots != 0;
			});
			const auto held = [&](std::uint32_t& a_id, std::uint8_t a_bit) {
				const bool had = a_id != 0;
				a_ctx.Detail(a_id);
				if (had && a_id == 0) {
					a_looks.unnamed = static_cast<std::uint8_t>(a_looks.unnamed | a_bit);
				}
			};
			held(a_looks.right, Protocol::kRightUnnamed);
			held(a_looks.left, Protocol::kLeftUnnamed);
			held(a_looks.ammo, Protocol::kAmmoUnnamed);
			held(a_looks.voice, Protocol::kVoiceUnnamed);
		}

		// A face: a race the other side lacks reads 0 (the face is then put on no stand-in: it is for that race), a head
		// part it lacks is left out (partTypes still says the friend has one of that kind: the stand-in keeps its preset's
		// there), and a hair colour, complexion or skin it lacks reads 0 (the colour itself travels beside its form; the
		// preset's complexion and skin stay).
		inline void MapFace(Context& a_ctx, Protocol::PlayerFace& a_face)
		{
			a_ctx.Detail(a_face.race);
			a_ctx.Ids(a_face.headParts);
			a_ctx.Detail(a_face.hairColor);
			a_ctx.Detail(a_face.faceDetails);
			a_ctx.Detail(a_face.skin);
		}

		inline void MapStatus(Context& a_ctx, Protocol::PlayerStatus& a_status)
		{
			a_ctx.Detail(a_status.location);
			if (a_status.mapWorld != 0 && !a_ctx.Key(a_status.mapWorld)) {
				a_status.mapWorld = 0;
				a_status.mapX = a_status.mapY = a_status.mapZ = 0.0f;
				++a_ctx.out.fields;
				a_ctx.changed = true;
			}
		}
	}

	// a_packet as the other side numbers its forms. A packet that can't be read is left as it is (its reader refuses
	// it as before), and so is every message that names no form. The identity mapper still reads each message that
	// carries forms, for the runtime forms in it (small messages: a state, a looks).
	[[nodiscard]] inline Result Translate(const FormIds::Mapper& a_mapper, Way a_way, std::span<const std::uint8_t> a_packet)
	{
		Result out;
		const auto type = Protocol::PeekType(a_packet);
		if (!type || !CarriesForms(*type)) {
			return out;
		}
		using MT = Protocol::MessageType;
		detail::Context ctx{ a_mapper, a_way, out };
		switch (*type) {
		case MT::kPlayerState:
			detail::Apply<Protocol::PlayerState>(a_packet, ctx, Protocol::DecodePlayerState, [&](Protocol::PlayerState& a_state) { ctx.Place(a_state.cell, a_state.worldspace); });
			break;
		case MT::kRemoteState:
			detail::Apply<Protocol::RemoteState>(a_packet, ctx, Protocol::DecodeRemoteState, [&](Protocol::RemoteState& a_msg) { ctx.Place(a_msg.state.cell, a_msg.state.worldspace); });
			break;
		case MT::kPlayerLooks:
			detail::Apply<Protocol::PlayerLooks>(a_packet, ctx, Protocol::DecodePlayerLooks, [&](Protocol::PlayerLooks& a_looks) { detail::MapLooks(ctx, a_looks); });
			break;
		case MT::kRemoteLooks:
			detail::Apply<Protocol::RemoteLooks>(a_packet, ctx, Protocol::DecodeRemoteLooks, [&](Protocol::RemoteLooks& a_msg) { detail::MapLooks(ctx, a_msg.looks); });
			break;
		case MT::kRefState:
		case MT::kRemoteRefState:
			detail::ApplyRefState(a_packet, ctx, *type);
			break;
		case MT::kHostRefs:
			detail::ApplyHostRefs(a_packet, ctx);
			break;
		case MT::kHostMarks:
		case MT::kUseMarks:
		case MT::kPieceMarks:
			detail::ApplyUseMarks(a_packet, ctx, *type);
			break;
		case MT::kPuzzles:
		case MT::kPuzzleWords:
			detail::ApplyPuzzles(a_packet, ctx, *type);
			break;
		case MT::kHostForgot:
			detail::ApplyHostForgot(a_packet, ctx);
			break;
		case MT::kActivate:
		case MT::kRemoteActivate:
			detail::ApplyActivation(a_packet, ctx, *type);
			break;
		case MT::kRefRefused:
			detail::ApplyRef<Protocol::RefRefusal>(a_packet, ctx, *type, Protocol::DecodeRefRefusal);
			break;
		case MT::kQuests:
		case MT::kQuestWorld:
		case MT::kRemoteQuests:
		case MT::kQuestAnswer:
			detail::ApplyQuests(a_packet, ctx, *type);
			break;
		case MT::kClock:
		case MT::kRemoteClock:
			detail::ApplyClock(a_packet, ctx, *type);
			break;
		case MT::kLoot:
		case MT::kRemoteLoot:
		case MT::kLootAnswer:
			detail::ApplyLoot(a_packet, ctx, *type);
			break;
		case MT::kCrimeNews:
		case MT::kRemoteCrimeNews:
			detail::ApplyCrimeNews(a_packet, ctx, *type);
			break;
		case MT::kReportDrop:
		case MT::kDropPlaced:
		case MT::kDropYours:
			detail::ApplyDrop(a_packet, ctx, *type);
			break;
		case MT::kDropList:
		case MT::kDropsLent:
			detail::ApplyDropList(a_packet, ctx, *type);
			break;
		case MT::kPlayerFace:
			detail::Apply<Protocol::PlayerFace>(a_packet, ctx, Protocol::DecodePlayerFace, [&](Protocol::PlayerFace& a_face) { detail::MapFace(ctx, a_face); });
			break;
		case MT::kRemoteFace:
			detail::Apply<Protocol::RemoteFace>(a_packet, ctx, Protocol::DecodeRemoteFace, [&](Protocol::RemoteFace& a_msg) { detail::MapFace(ctx, a_msg.face); });
			break;
		// NPCs: one the other side lacks (a mod's) is left out of every list; a state somewhere the other side lacks is
		// left out too (no copy can stand there); a base it lacks reads 0 (a spawn of it can't be placed); gear of an NPC it
		// lacks names no NPC (id 0, which the reader skips), and worn items or held objects it lacks are left out or 0.
		case MT::kNpcClaims:
			detail::Apply<Protocol::NpcClaims>(a_packet, ctx, Protocol::DecodeNpcClaims, [&](Protocol::NpcClaims& a_msg) {
				ctx.Entries(a_msg.claims, [&](Protocol::NpcClaim& a_claim) { return ctx.Npc(a_claim.key); });
			});
			break;
		case MT::kNpcOwners:
			detail::Apply<Protocol::NpcOwners>(a_packet, ctx, Protocol::DecodeNpcOwners, [&](Protocol::NpcOwners& a_msg) {
				ctx.Entries(a_msg.owners, [&](Protocol::NpcOwner& a_owner) { return ctx.Npc(a_owner.key); });
			});
			break;
		case MT::kNpcStates:
			detail::Apply<Protocol::NpcStates>(a_packet, ctx, Protocol::DecodeNpcStates, [&](Protocol::NpcStates& a_msg) {
				ctx.Entries(a_msg.npcs, [&](Protocol::NpcState& a_npc) {
					if (!ctx.Npc(a_npc.key) || !ctx.WholePlace(a_npc.state.cell, a_npc.state.worldspace)) {
						return false;
					}
					ctx.Detail(a_npc.base);
					return true;
				});
			});
			break;
		case MT::kNpcActions:
			detail::Apply<Protocol::NpcActions>(a_packet, ctx, Protocol::DecodeNpcActions, [&](Protocol::NpcActions& a_msg) {
				ctx.Entries(a_msg.actions, [&](Protocol::NpcAction& a_action) { return ctx.Npc(a_action.key); });
			});
			break;
		case MT::kNpcGear:
			detail::Apply<Protocol::NpcGear>(a_packet, ctx, Protocol::DecodeNpcGear, [&](Protocol::NpcGear& a_msg) {
				if (!ctx.Npc(a_msg.key)) {
					a_msg.key = {};
					++ctx.out.fields;
					ctx.changed = true;
				}
				// A worn item with no ID on the other side is left out, its body slots said (the copy keeps its own
				// there); a held one is 0, the hand said to hold something unnamed (not an empty hand).
				std::vector<Protocol::WornItem> kept;
				kept.reserve(a_msg.worn.size());
				for (auto item : a_msg.worn) {
					if (ctx.Key(item.id)) {
						kept.push_back(item);
					} else {
						a_msg.unnamedSlots |= item.slots;
						++ctx.out.entries;
						ctx.changed = true;
					}
				}
				a_msg.worn = std::move(kept);
				const auto held = [&](std::uint32_t& a_id, std::uint8_t a_bit) {
					const bool had = a_id != 0;
					ctx.Detail(a_id);
					if (had && a_id == 0) {
						a_msg.unnamed |= a_bit;
					}
				};
				held(a_msg.right, Protocol::kRightUnnamed);
				held(a_msg.left, Protocol::kLeftUnnamed);
				held(a_msg.ammo, Protocol::kAmmoUnnamed);
				held(a_msg.voice, Protocol::kVoiceUnnamed);
			});
			break;
		// NPC health and deaths: an NPC the other side lacks is left out of each list (it has no copy to hurt or kill).
		case MT::kNpcHits:
			detail::Apply<Protocol::NpcHits>(a_packet, ctx, Protocol::DecodeNpcHits, [&](Protocol::NpcHits& a_msg) {
				ctx.Entries(a_msg.hits, [&](Protocol::NpcHit& a_hit) { return ctx.Npc(a_hit.key); });
			});
			break;
		case MT::kNpcReactions:
			detail::Apply<Protocol::NpcReactions>(a_packet, ctx, Protocol::DecodeNpcReactions, [&](Protocol::NpcReactions& a_msg) {
				ctx.Entries(a_msg.reactions, [&](Protocol::NpcReaction& a_reaction) { return ctx.Npc(a_reaction.key); });
			});
			break;
		case MT::kSneakSeen:
			detail::Apply<Protocol::SneakSeen>(a_packet, ctx, Protocol::DecodeSneakSeen, [&](Protocol::SneakSeen& a_msg) {
				ctx.Entries(a_msg.npcs, [&](Protocol::SneakSight& a_npc) { return ctx.Npc(a_npc.key); });
			});
			break;
		case MT::kNpcHitAnswers:
			detail::Apply<Protocol::NpcHitAnswers>(a_packet, ctx, Protocol::DecodeNpcHitAnswers, [&](Protocol::NpcHitAnswers& a_msg) {
				ctx.Entries(a_msg.answers, [&](Protocol::NpcHitAnswer& a_answer) { return ctx.Npc(a_answer.key); });
			});
			break;
		case MT::kNpcHealths:
			detail::Apply<Protocol::NpcHealths>(a_packet, ctx, Protocol::DecodeNpcHealths, [&](Protocol::NpcHealths& a_msg) {
				ctx.Entries(a_msg.npcs, [&](Protocol::NpcHealth& a_npc) { return ctx.Npc(a_npc.key); });
			});
			break;
		case MT::kNpcDeaths:
			detail::Apply<Protocol::NpcDeaths>(a_packet, ctx, Protocol::DecodeNpcDeaths, [&](Protocol::NpcDeaths& a_msg) {
				ctx.Entries(a_msg.deaths, [&](Protocol::NpcDeath& a_death) { return ctx.Npc(a_death.key); });
			});
			break;
		// Rides: an NPC rider the other side lacks is left out (it has no copy to seat); a mount it lacks becomes none (id
		// 0), the ride kept, so the rider is shown on foot rather than not at all.
		case MT::kRides:
			detail::Apply<Protocol::Rides>(a_packet, ctx, Protocol::DecodeRides, [&](Protocol::Rides& a_msg) {
				ctx.Entries(a_msg.rides, [&](Protocol::Ride& a_ride) { return a_ride.player != 0 || ctx.Npc(a_ride.rider); });
				for (auto& ride : a_msg.rides) {
					if (ride.mount.id != 0 && !ctx.Npc(ride.mount)) {
						ride.mount = {};
						++ctx.out.fields;
						ctx.changed = true;
					}
				}
			});
			break;
		// Shots: one whose record or NPC the other side lacks is left out (nothing to launch, or no copy to launch it
		// from); a source it lacks (a mod's bow, a player-made poison) becomes none, and the shot still flies.
		case MT::kShots:
			detail::Apply<Protocol::Shots>(a_packet, ctx, Protocol::DecodeShots, [&](Protocol::Shots& a_msg) {
				ctx.Entries(a_msg.shots, [&](Protocol::Shot& a_shot) { return (a_shot.player != 0 || ctx.Npc(a_shot.npc)) && ctx.Key(a_shot.projectile); });
				for (auto& shot : a_msg.shots) {
					for (auto* id : { &shot.weapon, &shot.ammo, &shot.spell, &shot.enchant, &shot.poison }) {
						ctx.Detail(*id);
					}
				}
			});
			break;
		// Furniture: an NPC the other side lacks is left out (it has no copy to sit down); a reference it lacks (a mod's,
		// or one made as the game ran) becomes none and its base, if it has that, finds it by place (SitRules::Pick); a
		// base it lacks becomes none too, and the friend is shown standing beside it.
		case MT::kSits:
			detail::Apply<Protocol::Sits>(a_packet, ctx, Protocol::DecodeSits, [&](Protocol::Sits& a_msg) {
				ctx.Entries(a_msg.sits, [&](Protocol::Sit& a_sit) { return a_sit.player != 0 || ctx.Npc(a_sit.rider); });
				for (auto& sit : a_msg.sits) {
					ctx.Detail(sit.furniture);
					ctx.Detail(sit.base);
				}
			});
			break;
		// Paired animations: one whose attacker or victim is an NPC the other side lacks is left out (no copy to play it
		// on); an idle record it lacks (a mod's kill move) becomes none, and the reader finds the idle by its event.
		case MT::kPairs:
			detail::Apply<Protocol::Pairs>(a_packet, ctx, Protocol::DecodePairs, [&](Protocol::Pairs& a_msg) {
				const auto side = [&](Protocol::PairSide& a_side) { return a_side.player != 0 || ctx.Npc(a_side.npc); };
				ctx.Entries(a_msg.pairs, [&](Protocol::Pair& a_pair) { return side(a_pair.attacker) && side(a_pair.victim); });
				for (auto& pair : a_msg.pairs) {
					ctx.Detail(pair.idle);
				}
			});
			break;
		// Magic on NPCs other games run: an effect on an NPC the other side lacks, or of a magic item it lacks (a mod's spell,
		// a potion or an enchantment the player made: runtime forms), is left out; a source it lacks (the weapon an
		// enchantment is on) becomes none.
		case MT::kNpcEffects:
			detail::Apply<Protocol::NpcEffects>(a_packet, ctx, Protocol::DecodeNpcEffects, [&](Protocol::NpcEffects& a_msg) {
				ctx.Entries(a_msg.effects, [&](Protocol::NpcEffect& a_effect) { return ctx.Npc(a_effect.key) && ctx.Key(a_effect.item); });
				for (auto& effect : a_msg.effects) {
					ctx.Detail(effect.source);
				}
			});
			break;
		// Slow Time: a magic item the other side lacks reads none, which its reader refuses (nothing to put on its player).
		case MT::kSlowTimes:
			detail::Apply<Protocol::SlowTime>(a_packet, ctx, Protocol::DecodeSlowTime, [&](Protocol::SlowTime& a_msg) { ctx.Detail(a_msg.item); });
			break;
		// What a player's own enchantment or poison does, and the look of an effect: one on an NPC the other side lacks, or
		// of a magic effect it lacks (a mod's), is left out; a source it lacks is none.
		case MT::kMadeEffects:
			detail::Apply<Protocol::MadeEffects>(a_packet, ctx, Protocol::DecodeMadeEffects, [&](Protocol::MadeEffects& a_msg) {
				ctx.Entries(a_msg.effects, [&](Protocol::MadeEffect& a_effect) { return ctx.Npc(a_effect.key) && ctx.Key(a_effect.base); });
				for (auto& effect : a_msg.effects) {
					ctx.Detail(effect.source);
				}
			});
			break;
		case MT::kLooks:
			detail::Apply<Protocol::Looks>(a_packet, ctx, Protocol::DecodeLooks, [&](Protocol::Looks& a_msg) {
				ctx.Entries(a_msg.looks, [&](Protocol::Look& a_look) { return (a_look.player != 0 || ctx.Npc(a_look.key)) && ctx.Key(a_look.base); });
			});
			break;
		// Beast forms: dropped whole for an NPC the other side lacks (none would read as the sender's player), or a new race it
		// lacks (0 would be its own again): that NPC stays as it is there.
		case MT::kHover:
		case MT::kNpcRace:
			{
				bool       had = true;
				const auto mine = [&](auto& a_msg) {
					had = a_msg.key.id == 0 || ctx.Npc(a_msg.key);
					if constexpr (requires { a_msg.race; }) {
						had = had && ctx.Key(a_msg.race);
					}
				};
				if (Protocol::PeekType(a_packet) == MT::kHover) {
					detail::Apply<Protocol::Hover>(a_packet, ctx, Protocol::DecodeHover, mine);
				} else {
					detail::Apply<Protocol::NpcRace>(a_packet, ctx, Protocol::DecodeNpcRace, mine);
				}
				if (!had) {
					ctx.out.kind = Result::Kind::kDrop;
				}
			}
			break;
		// A raised body the other side lacks is that game's own: not sent (kDrop). A word of no NPC (kReads) always goes.
		case MT::kNpcUp:
			{
				bool had = true;
				detail::Apply<Protocol::NpcUp>(a_packet, ctx, Protocol::DecodeNpcUp, [&](Protocol::NpcUp& a_msg) { had = a_msg.key.id == 0 || ctx.Npc(a_msg.key); });
				if (!had) {
					ctx.out.kind = Result::Kind::kDrop;
				}
			}
			break;
		// A changed NPC the other side lacks is that game's own: not sent (kDrop).
		case MT::kNpcChanged:
			{
				bool had = true;
				detail::Apply<Protocol::NpcChanged>(a_packet, ctx, Protocol::DecodeNpcChanged, [&](Protocol::NpcChanged& a_msg) { had = ctx.Npc(a_msg.key); });
				if (!had) {
					ctx.out.kind = Result::Kind::kDrop;
				}
			}
			break;
		// A scene of a quest the other side lacks does not play there: not sent (kDrop). One of its cast it lacks is left out.
		case MT::kScene:
			{
				bool had = true;
				detail::Apply<Protocol::Scene>(a_packet, ctx, Protocol::DecodeScene, [&](Protocol::Scene& a_msg) {
					had = ctx.Key(a_msg.scene) && ctx.Key(a_msg.quest);
					ctx.Entries(a_msg.cast, [&](Protocol::NpcKey& a_npc) { return ctx.Npc(a_npc); });
				});
				if (!had) {
					ctx.out.kind = Result::Kind::kDrop;
				}
			}
			break;
		// An NPC the other side lacks has no protection to take off there: not sent (kDrop).
		case MT::kNpcGuard:
			{
				bool had = true;
				detail::Apply<Protocol::NpcGuard>(a_packet, ctx, Protocol::DecodeNpcGuard, [&](Protocol::NpcGuard& a_msg) { had = ctx.Npc(a_msg.key); });
				if (!had) {
					ctx.out.kind = Result::Kind::kDrop;
				}
			}
			break;
		// Friends' companions: one the other side lacks is not there to be spared.
		case MT::kAllies:
			detail::Apply<Protocol::Allies>(a_packet, ctx, Protocol::DecodeAllies,
				[&](Protocol::Allies& a_msg) { ctx.Entries(a_msg.npcs, [&](Protocol::NpcKey& a_npc) { return ctx.Npc(a_npc); }); });
			break;
		// What is on NPCs' minds: an NPC the other side lacks is left out, and so is an effect of a magic item or a magic
		// effect it lacks (a mod's; its NPC goes on without that one, marked so: the reader's silence on it is no end of it).
		case MT::kNpcMinds:
			detail::Apply<Protocol::NpcMinds>(a_packet, ctx, Protocol::DecodeNpcMinds, [&](Protocol::NpcMinds& a_msg) {
				ctx.Entries(a_msg.npcs, [&](Protocol::NpcMind& a_npc) { return ctx.Npc(a_npc.key); });
				for (auto& npc : a_msg.npcs) {
					const auto had = npc.effects.size();
					ctx.Entries(npc.effects, [&](Protocol::MindEffect& a_effect) { return (a_effect.item == 0 || ctx.Key(a_effect.item)) && ctx.Key(a_effect.base); });
					npc.leftOut = npc.leftOut || npc.effects.size() != had;
				}
			});
			break;
		// Dragon attacks: one whose dragon is a placed one the other side lacks (a mod's) is left out; a quest or a land it
		// lacks reads none (it holds no place there).
		case MT::kDragonAttacks:
			detail::Apply<Protocol::DragonAttacks>(a_packet, ctx, Protocol::DecodeDragonAttacks, [&](Protocol::DragonAttacks& a_msg) {
				ctx.Entries(a_msg.attacks, [&](Protocol::DragonAttack& a_attack) {
					ctx.Detail(a_attack.quest);
					ctx.Detail(a_attack.world);
					return ctx.Npc(a_attack.key);
				});
			});
			break;
		case MT::kDragonStandDown:
			detail::Apply<Protocol::DragonStandDown>(a_packet, ctx, Protocol::DecodeDragonStandDown, [&](Protocol::DragonStandDown& a_msg) {
				ctx.Detail(a_msg.quest);
				(void)ctx.Npc(a_msg.key);  // the reader's own: its game has it
			});
			break;
		case MT::kDragonsUp:
			detail::Apply<Protocol::DragonsUp>(a_packet, ctx, Protocol::DecodeDragonsUp,
				[&](Protocol::DragonsUp& a_msg) { ctx.Entries(a_msg.dragons, [&](Protocol::DragonUp& a_up) { return ctx.Npc(a_up.key); }); });
			break;
		// Followers: one of a plugin the other side lacks is that game's own.
		case MT::kFollowers:
			detail::Apply<Protocol::Followers>(a_packet, ctx, Protocol::DecodeFollowers,
				[&](Protocol::Followers& a_msg) { ctx.Entries(a_msg.ids, [&](std::uint32_t& a_id) { return ctx.Key(a_id); }); });
			break;
		// Horses: one of a plugin the other side lacks is left out; one made as its owner's game ran is named with them alone.
		// One of a plugin the server lacks can't be asked for: the packet goes, and the asker is told nothing (HorseRules::Loan).
		case MT::kHorseAsk:
			{
				bool had = true;
				detail::Apply<Protocol::HorseAsk>(a_packet, ctx, Protocol::DecodeHorseAsk,
					[&](Protocol::HorseAsk& a_msg) { had = a_msg.GivesBack() || FormIds::IsRuntime(a_msg.id) || ctx.Key(a_msg.id); });
				if (!had) {
					ctx.out.kind = Result::Kind::kDrop;
				}
				break;
			}
		case MT::kHorseAnswer:
			{
				bool had = true;
				detail::Apply<Protocol::HorseAnswer>(a_packet, ctx, Protocol::DecodeHorseAnswer,
					[&](Protocol::HorseAnswer& a_msg) { had = FormIds::IsRuntime(a_msg.id) || ctx.Key(a_msg.id); });
				if (!had) {
					ctx.out.kind = Result::Kind::kDrop;
				}
				break;
			}
		case MT::kHorses:
			detail::Apply<Protocol::Horses>(a_packet, ctx, Protocol::DecodeHorses,
				[&](Protocol::Horses& a_msg) { ctx.Entries(a_msg.ids, [&](std::uint32_t& a_id) { return FormIds::IsRuntime(a_id) || ctx.Key(a_id); }); });
			break;
		case MT::kHorseOwners:
			detail::Apply<Protocol::HorseOwners>(a_packet, ctx, Protocol::DecodeHorseOwners,
				[&](Protocol::HorseOwners& a_msg) { ctx.Entries(a_msg.horses, [&](Protocol::HorseOwner& a_one) { return FormIds::IsRuntime(a_one.id) || ctx.Key(a_one.id); }); });
			break;
		case MT::kFollowerOwners:
			detail::Apply<Protocol::FollowerOwners>(a_packet, ctx, Protocol::DecodeFollowerOwners,
				[&](Protocol::FollowerOwners& a_msg) { ctx.Entries(a_msg.owners, [&](Protocol::FollowerOwner& a_one) { return ctx.Key(a_one.id); }); });
			break;
		// What an NPC did to a player, or the sender itself (no NPC to translate): one by an NPC the other side lacks, or of a magic item it lacks (a mod's spell), is left
		// out; a source it lacks becomes none.
		case MT::kPlayerHits:
			detail::Apply<Protocol::PlayerHits>(a_packet, ctx, Protocol::DecodePlayerHits, [&](Protocol::PlayerHits& a_msg) {
				ctx.Entries(a_msg.hits, [&](Protocol::PlayerHit& a_hit) { return (Protocol::FromSender(a_hit) || ctx.Npc(a_hit.attacker)) && ctx.Key(a_hit.item); });
				for (auto& hit : a_msg.hits) {
					ctx.Detail(hit.source);
				}
			});
			break;
		// Run-time NPCs: each is a spawn (its maker's own id, never translated). What made it: a quest, a made form, a pick
		// or a race the other side lacks reads 0 (a quest of 0 is no alias match: MadeBook::Twins; a pick of 0 can't be
		// placed), and a place it lacks is nowhere (no match by place either).
		case MT::kNpcMades:
			detail::Apply<Protocol::NpcMades>(a_packet, ctx, Protocol::DecodeNpcMades, [&](Protocol::NpcMades& a_msg) {
				for (auto& made : a_msg.mades) {
					auto& s = made.source;
					ctx.Detail(s.quest);
					ctx.Detail(s.made);
					ctx.Detail(s.pick);
					ctx.Detail(s.body);
					ctx.Place(s.cell, s.worldspace);
				}
			});
			break;
		// Knockdowns: one of an NPC the other side lacks is left out (no copy to knock); a player's is kept.
		case MT::kKnocks:
			detail::Apply<Protocol::Knocks>(a_packet, ctx, Protocol::DecodeKnocks, [&](Protocol::Knocks& a_msg) {
				ctx.Entries(a_msg.knocks, [&](Protocol::Knock& a_knock) { return a_knock.actor.player != 0 || ctx.Npc(a_knock.actor.npc); });
			});
			break;
		// A status: a place it lacks (a mod's town) reads none, and a map world it lacks takes the map spot with it (none:
		// the friend is not drawn on a map this game has).
		case MT::kPlayerStatus:
			detail::Apply<Protocol::PlayerStatus>(a_packet, ctx, Protocol::DecodePlayerStatus, [&](Protocol::PlayerStatus& a_status) { detail::MapStatus(ctx, a_status); });
			break;
		case MT::kRemoteStatus:
			detail::Apply<Protocol::RemoteStatus>(a_packet, ctx, Protocol::DecodeRemoteStatus, [&](Protocol::RemoteStatus& a_msg) { detail::MapStatus(ctx, a_msg.status); });
			break;
		// Map markers: one the other side lacks (a mod's place) is left out.
		case MT::kMapMarkers:
			detail::Apply<Protocol::MapMarkers>(a_packet, ctx, Protocol::DecodeMapMarkers, [&](Protocol::MapMarkers& a_msg) {
				ctx.Entries(a_msg.markers, [&](Protocol::MapMarker& a_marker) { return ctx.Key(a_marker.ref); });
			});
			break;
		// A trip: a destination the reader lacks reads none, which the reader refuses (nowhere to follow to); a place it
		// lacks reads nowhere (no one there is near).
		case MT::kTrip:
			detail::Apply<Protocol::Trip>(a_packet, ctx, Protocol::DecodeTrip, [&](Protocol::Trip& a_trip) {
				ctx.Detail(a_trip.destination);
				ctx.Place(a_trip.fromCell, a_trip.fromWorld);
			});
			break;
		// Houses: one of a plugin the other side lacks is nowhere there.
		case MT::kHouses:
			detail::Apply<Protocol::HouseClaim>(a_packet, ctx, Protocol::DecodeHouseClaim,
				[&](Protocol::HouseClaim& a_msg) {
					ctx.Entries(a_msg.houses, [&](std::uint32_t& a_id) { return ctx.Key(a_id); });
					ctx.Entries(a_msg.held, [&](std::uint32_t& a_id) { return ctx.Key(a_id); });
					ctx.Entries(a_msg.claims, [&](Protocol::ChestClaim& a_one) {
						ctx.Detail(a_one.house);
						return ctx.Key(a_one.chest);
					});
				});
			break;
		case MT::kHouseChests:
			detail::Apply<Protocol::HouseChestList>(a_packet, ctx, Protocol::DecodeHouseChestList, [&](Protocol::HouseChestList& a_msg) {
				if (!ctx.Key(a_msg.house)) {
					a_msg.house = 0;
				}
				ctx.Entries(a_msg.chests, [&](std::uint32_t& a_id) { return ctx.Key(a_id); });
			});
			break;
		case MT::kHouseRights:
			detail::Apply<Protocol::HouseRights>(a_packet, ctx, Protocol::DecodeHouseRights,
				[&](Protocol::HouseRights& a_msg) {
					ctx.Entries(a_msg.closed, [&](Protocol::HouseRights::Closed& a_one) { return ctx.Key(a_one.house); });
					ctx.Entries(a_msg.held, [&](std::uint32_t& a_id) { return ctx.Key(a_id); });
					ctx.Entries(a_msg.claimed, [&](Protocol::HouseRights::Claimed& a_one) { return ctx.Key(a_one.chest); });
					ctx.Entries(a_msg.refused, [&](Protocol::HouseRights::Refused& a_one) { return ctx.Key(a_one.chest); });
				});
			break;
		// Bring my friends: an asker's place the reader lacks reads nowhere (both 0), which the friend refuses.
		case MT::kBring:
			detail::Apply<Protocol::Bring>(a_packet, ctx, Protocol::DecodeBring, [&](Protocol::Bring& a_msg) { ctx.Place(a_msg.cell, a_msg.world); });
			break;
		// The whole group down: a place the reader lacks reads nowhere: nobody else is there, and one told so gets up where
		// they lie.
		case MT::kGroupDown:
			detail::Apply<Protocol::GroupDown>(a_packet, ctx, Protocol::DecodeGroupDown, [&](Protocol::GroupDown& a_msg) { ctx.Place(a_msg.cell, a_msg.world); });
			break;
		// A ping: a thing the other side lacks (a mod's, one made as the game ran) is the spot it was at; a place it lacks reads
		// nowhere (told, never drawn). A player's number is no form.
		case MT::kPing:
			detail::Apply<Protocol::Ping>(a_packet, ctx, Protocol::DecodePing, [&](Protocol::Ping& a_ping) {
				if (a_ping.kind == Protocol::PingKind::kThing) {
					ctx.Detail(a_ping.target);
					a_ping.kind = a_ping.target == 0 ? Protocol::PingKind::kSpot : a_ping.kind;
				}
				ctx.Place(a_ping.cell, a_ping.worldspace);
			});
			break;
		// A waypoint in a worldspace the other side lacks is none there; it still goes, as the one before it is gone too.
		case MT::kWaypoint:
			detail::Apply<Protocol::Waypoint>(a_packet, ctx, Protocol::DecodeWaypoint, [&](Protocol::Waypoint& a_point) {
				ctx.Detail(a_point.worldspace);
				if (a_point.worldspace == 0) {
					a_point = { .playerId = a_point.playerId };
				}
			});
			break;
		// Loose objects: an object the other side lacks (a mod's it does not have; a runtime reference never maps) is left
		// out, and so is a rest in a cell or worldspace it lacks. A drop's id is the session's own, never a form.
		case MT::kObjectHolds:
			detail::Apply<Protocol::ObjectHolds>(a_packet, ctx, Protocol::DecodeObjectHolds, [&](Protocol::ObjectHolds& a_msg) {
				ctx.Entries(a_msg.holds, [&](Protocol::ObjectHold& a_hold) { return a_hold.key.kind != Protocol::ObjectKind::kRef || ctx.Key(a_hold.key.id); });
			});
			break;
		case MT::kObjectRests:
			detail::Apply<Protocol::ObjectRests>(a_packet, ctx, Protocol::DecodeObjectRests, [&](Protocol::ObjectRests& a_msg) {
				ctx.Entries(a_msg.rests, [&](Protocol::ObjectRest& a_rest) {
					return (a_rest.key.kind != Protocol::ObjectKind::kRef || ctx.Key(a_rest.key.id)) && ctx.WholePlace(a_rest.cell, a_rest.worldspace);
				});
			});
			break;
		// Bodies: an NPC, cell or worldspace the other side lacks leaves the body out (bones are names, no form).
		case MT::kBodies:
			detail::Apply<Protocol::Bodies>(a_packet, ctx, Protocol::DecodeBodies, [&](Protocol::Bodies& a_msg) {
				ctx.Entries(a_msg.bodies, [&](Protocol::Body& a_body) { return ctx.Npc(a_body.key) && ctx.WholePlace(a_body.cell, a_body.worldspace); });
			});
			break;
		case MT::kWeatherAsk:
		case MT::kRemoteWeatherAsk:
			detail::ApplyWeatherAsk(a_packet, ctx, *type);
			break;
		case MT::kQuestRun:
		case MT::kRemoteQuestRun:
		case MT::kFriendRun:
			detail::ApplyQuestRun(a_packet, ctx, *type);
			break;
		case MT::kLine:
		case MT::kRemoteLine:
			detail::ApplyLine(a_packet, ctx, *type);
			break;
		case MT::kTalk:
		case MT::kTalkAnswer:
			detail::ApplyTalk(a_packet, ctx, *type);
			break;
		case MT::kUseEffects:
		case MT::kRemoteUseEffects:
		case MT::kPieceChanges:
			detail::ApplyUseEffects(a_packet, ctx, *type);
			break;
		case MT::kPickups:
		case MT::kRemotePickups:
			detail::ApplyPickups(a_packet, ctx, *type);
			break;
		case MT::kTraps:
		case MT::kRemoteTraps:
		case MT::kHostTraps:
			detail::ApplyTraps(a_packet, ctx, *type);
			break;
		case MT::kAltars:
		case MT::kRemoteAltars:
			detail::ApplyAltars(a_packet, ctx, *type);
			break;
		case MT::kTriggersDone:
		case MT::kHostTriggers:
			detail::ApplyTriggersDone(a_packet, ctx, *type);
			break;
		case MT::kQuestReward:
		case MT::kRemoteQuestReward:
			detail::ApplyReward(a_packet, ctx, *type);
			break;
		// Encounter zones' levels: one the other side lacks (a mod's) is left out.
		case MT::kZoneLevels:
			detail::Apply<Protocol::ZoneLevels>(a_packet, ctx, Protocol::DecodeZoneLevels, [&](Protocol::ZoneLevels& a_msg) {
				ctx.Entries(a_msg.zones, [&](Protocol::ZoneLevel& a_zone) { return ctx.Key(a_zone.zone); });
			});
			break;
		case MT::kRolls:
		case MT::kSessionRolls:
			detail::ApplyRolls(a_packet, ctx, *type);
			break;

		case MT::kQuestGifts:
		case MT::kRemoteQuestGifts:
			detail::ApplyGifts(a_packet, ctx, *type);
			break;
		case MT::kQuestPlan:
			detail::ApplyQuestPlan(a_packet, ctx);
			break;
		case MT::kQuestRules:
			detail::ApplyQuestRules(a_packet, ctx);
			break;
		case MT::kSideRows:
			detail::ApplySideRows(a_packet, ctx);
			break;
		case MT::kFriendRunAnswer:
			detail::ApplyFriendRunAnswer(a_packet, ctx);
			break;
		// The message it carries, as that one alone would be (one in another is not read, so this goes one deep).
		case MT::kOpening:
			if (auto part = Protocol::DecodeOpeningPart(a_packet)) {
				out = Translate(a_mapper, a_way, part->said);
				if (out.kind == Result::Kind::kChanged) {
					part->said = std::move(out.packet);
					out.packet = Protocol::Encode(*part);
				}
			}
			break;
		default:
			break;
		}
		return out;
	}

	// The plugins whose forms a session's translations skipped, each named once (a log line per plugin, not per
	// packet: a friend in a mod's cell sends 20 states a second).
	class SkipLog
	{
	public:
		// The plugins a_result skipped forms of that were not named before: by file name, from our own table (kToSession:
		// IDs of ours) or the session's (kToLocal). An ID whose place names no plugin in that table (a table that grew
		// after it was sent, or a peer's mistake) is named as "". Runtime forms are no plugin's: FreshRuntime says them.
		[[nodiscard]] std::vector<std::string> Fresh(const FormIds::Mapper& a_mapper, Way a_way, const Result& a_result)
		{
			std::vector<std::string> out;
			for (const auto id : a_result.unmapped) {
				if (FormIds::IsRuntime(id)) {
					continue;
				}
				auto name = a_way == Way::kToSession ? a_mapper.LocalPlugin(id) : a_mapper.SessionPlugin(id);
				if (named.insert(Protocol::LowerPluginName(name)).second) {
					out.push_back(std::move(name));
				}
			}
			return out;
		}

		// Whether a_result is the first this session to skip a runtime form (said once in the log, as a plugin is).
		[[nodiscard]] bool FreshRuntime(const Result& a_result)
		{
			if (a_result.runtime == 0 || runtimeSaid) {
				return false;
			}
			runtimeSaid = true;
			return true;
		}

		void Clear()
		{
			named.clear();
			runtimeSaid = false;
		}
		[[nodiscard]] std::size_t Count() const { return named.size(); }

	private:
		std::unordered_set<std::string> named;  // lower case
		bool                            runtimeSaid = false;
	};
}
