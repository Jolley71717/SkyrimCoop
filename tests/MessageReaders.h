#pragma once

// What a game does with a message another player's game had a hand in, as far as that runs without the game: the edge that
// numbers its forms (FormTranslate.h), and many of the rules that take what a decoder let through. Read() puts one packet
// through them, for the hostile tests (HostileTests.cpp) and the fuzzers (tools/fuzz): whatever a packet holds, none of this
// may crash, hang or read past what is there. A rule that begins to read a message belongs in here.

#include "PuzzleBook.h"
#include "BodyShapes.h"
#include "ChatText.h"
#include "FormTranslate.h"
#include "ModLooks.h"
#include "Name.h"
#include "Protocol.h"
#include "game/BodyRules.h"
#include "game/ClockRules.h"
#include "game/DragonRules.h"
#include "game/DropRules.h"
#include "game/DuelRules.h"
#include "game/FaceRules.h"
#include "game/KnockRules.h"
#include "game/LootRules.h"
#include "game/MindRules.h"
#include "game/NpcRules.h"
#include "game/ObjectRules.h"
#include "game/OldWords.h"
#include "game/PairRules.h"
#include "game/PingRules.h"
#include "game/PlanRules.h"
#include "game/ReactionRules.h"
#include "game/RideRules.h"
#include "game/RollRules.h"
#include "game/ShotRules.h"
#include "game/SideRows.h"
#include "game/SitRules.h"
#include "game/SneakRules.h"
#include "game/StateBuffer.h"
#include "game/TravelRules.h"
#include "game/UseRules.h"
#include "net/ModDiff.h"

#include <chrono>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace MessageReaders
{
	using MT = Protocol::MessageType;
	using Data = std::span<const std::uint8_t>;

	// A text from the wire on its way to the screen. Empty: nothing wrong. What a cleaned line must be is what lets a server
	// pass it on, so the two rules are held against each other.
	[[nodiscard]] inline std::string Text(std::string_view a_text)
	{
		const auto line = ChatText::Clean(a_text);
		if (!line.empty() && !ChatText::Passes(line)) {
			return "a cleaned chat line is not one that may be passed on";
		}
		if (!Name::ValidUtf8(line) || !Name::ValidUtf8(Name::Sanitize(a_text))) {
			return "a cleaned text is not UTF-8";
		}
		static_cast<void>(ChatText::Clean(a_text, true));
		static_cast<void>(ChatText::Literal(a_text));
		return ChatText::ShownName(a_text, 2).empty() ? "a player shown with no name" : "";
	}

	inline void State(const Protocol::PlayerState& a_state)
	{
		using namespace std::chrono_literals;
		StateBuffer::Buffer buffer;
		const auto          now = StateBuffer::Clock::time_point{ 1h };
		auto                before = a_state;
		before.sequence -= 1;
		before.sentMs -= 50;
		before.x = 0.0f;
		buffer.Push(before, now);
		buffer.Push(a_state, now + 50ms);
		for (const auto at : { 0ms, 100ms, 150ms, 200ms, 1000ms, 10000ms }) {
			static_cast<void>(buffer.Sample(now + at));
			static_cast<void>(buffer.PathVelocity(now + at));
		}
		buffer.Frame(now + 1s);
	}

	inline void Looks(const Protocol::ModLookPart& a_part)
	{
		ModLooks::Assembler parts;
		const auto          run = parts.Add(a_part);
		// Read as it says it is, and as every other kind: the bytes are the same stranger's.
		for (std::uint8_t kind = 0; kind < Protocol::MOD_LOOK_KINDS; ++kind) {
			static_cast<void>(ModLooks::Valid(static_cast<Protocol::ModLookKind>(kind), a_part.bytes));
		}
		if (const auto head = run ? ModLooks::DecodeHead(*run) : std::nullopt) {
			for (auto part : *head) {
				const std::vector<ModLooks::Point> mesh(part.points);
				part.mesh = ModLooks::FingerprintOf(mesh);  // the same mesh, or none of it is laid on
				static_cast<void>(ModLooks::PointsOf(part, mesh));
			}
		}
		if (const auto places = run ? BodyShapes::DecodePlaces(*run) : std::nullopt) {
			static_cast<void>(BodyShapes::ShapeOf(places->points));
			static_cast<void>(BodyShapes::Fits(std::vector<BodyShapes::Point>(places->points.size()), places->points));
		}
	}

	inline void Face(const Protocol::PlayerFace& a_face)
	{
		static_cast<void>(FaceRules::Hash(a_face));
		static_cast<void>(FaceRules::FaceTintColor(a_face));
		std::vector<std::uint8_t> layers;
		for (const auto& tint : a_face.tints) {
			const FaceRules::RaceTint mask{ tint.index, tint.path };
			if (FaceRules::TintIndexFor(tint, { &mask, 1 })) {
				layers.push_back(static_cast<std::uint8_t>(layers.size()));
			}
		}
		static_cast<void>(FaceRules::Laid(layers, a_face.paints));
	}

	// The rules that take the message a_data is, if its decoder lets it through. What is wrong, or empty.
	[[nodiscard]] inline std::string Rules(Data a_data)
	{
		using namespace std::chrono_literals;
		using Clock = std::chrono::steady_clock;
		const Clock::time_point now{ 1h };
		const auto              type = Protocol::PeekType(a_data);
		if (!type) {
			return {};
		}
		std::string wrong;
		const auto  text = [&](std::string_view a_text) { wrong = wrong.empty() ? Text(a_text) : wrong; };
		switch (*type) {
		case MT::kHello:
			if (const auto msg = Protocol::DecodeHello(a_data)) {
				text(msg->name);
				const std::vector<std::string> ours = Protocol::ComparedLoadOrder({ "Skyrim.esm" }, { "L.esl" });
				auto                           table = ours;
				FormIds::Extend(table, msg->plugins);
				if (!Protocol::PluginsFit(table)) {
					wrong = "a session's plugin table no longer goes in one message";
				}
				static_cast<void>(FormIds::Mapper(msg->plugins, table).ToSession(0x01000800));
				static_cast<void>(ModDiff::Compare(ours, msg->plugins));
				static_cast<void>(Protocol::LoadOrderHash(msg->plugins));
			}
			break;
		case MT::kPluginTable:
			if (const auto msg = Protocol::DecodePluginTable(a_data)) {
				const FormIds::Mapper edge(Protocol::ComparedLoadOrder({ "Skyrim.esm", "A.esp" }, { "L.esl" }), msg->plugins);
				static_cast<void>(edge.ToLocal(0x01000800));
				static_cast<void>(edge.ToSession(0xFE000800));
				static_cast<void>(edge.SessionPlugin(0xFE000800));
			}
			break;
		case MT::kPlayerJoined:
		case MT::kName:
			if (const auto msg = Protocol::DecodePlayerJoined(a_data)) {
				text(msg->name);
			}
			break;
		case MT::kReject:
			if (const auto msg = Protocol::DecodeReject(a_data)) {
				text(msg->reason);
			}
			break;
		case MT::kJoinRequests:
			if (const auto msg = Protocol::DecodeJoinRequests(a_data)) {
				for (const auto& request : msg->requests) {
					text(request.name);
					text(request.account);
				}
			}
			break;
		case MT::kChat:
			if (const auto msg = Protocol::DecodeChatSay(a_data)) {
				text(msg->text);
			}
			break;
		case MT::kRemoteChat:
			if (const auto msg = Protocol::DecodeChatLine(a_data)) {
				text(msg->text);
			}
			break;
		case MT::kLine:
		case MT::kRemoteLine:
			if (const auto msg = Protocol::DecodeLine(a_data)) {
				text(msg->name);
				text(msg->text);
			}
			break;
		case MT::kRoom:
			if (const auto msg = Protocol::DecodeRoom(a_data)) {
				for (const auto& member : msg->members) {
					text(member.name);
				}
			}
			break;
		case MT::kPlayerState:
			if (const auto msg = Protocol::DecodePlayerState(a_data)) {
				State(*msg);
			}
			break;
		case MT::kRemoteState:
			if (const auto msg = Protocol::DecodeRemoteState(a_data)) {
				State(msg->state);
			}
			break;
		case MT::kNpcStates:
			if (const auto msg = Protocol::DecodeNpcStates(a_data)) {
				for (const auto& npc : msg->npcs) {
					State(npc.state);
				}
			}
			break;
		case MT::kPlayerFace:
			if (const auto msg = Protocol::DecodePlayerFace(a_data)) {
				Face(*msg);
			}
			break;
		case MT::kRemoteFace:
			if (const auto msg = Protocol::DecodeRemoteFace(a_data)) {
				Face(msg->face);
			}
			break;
		case MT::kModLook:
			if (const auto msg = Protocol::DecodeModLookPart(a_data)) {
				Looks(*msg);
			}
			break;
		case MT::kPlayerMods:
			if (const auto msg = Protocol::DecodePlayerMods(a_data)) {
				static_cast<void>(ModDiff::Compare({ "Skyrim.esm", "A.esp" }, msg->plugins));
			}
			break;
		case MT::kClock:
		case MT::kRemoteClock:
			if (const auto msg = Protocol::DecodeClockState(a_data)) {
				ClockRules::Follower clock;
				static_cast<void>(clock.Follow(*msg, 23.5f, 3.98));
				for (int tick = 0; tick < 4 && clock.Moving(); ++tick) {
					static_cast<void>(clock.Advance(0.5f));
				}
				static_cast<void>(clock.Ahead(*msg, 0.5f, 4.0, 8.0));
				static_cast<void>(clock.Follow(*msg, 0.5f, 4.0));
			}
			break;
		case MT::kRemoteLoot:
			if (const auto msg = Protocol::DecodeLootBatch(a_data)) {
				// As the answer to the first ask of a world that holds two of everything.
				LootRules::Ledger ledger;
				ledger.Begin();
				static_cast<void>(ledger.AskDue());
				static_cast<void>(ledger.CatchUp(msg->entries, { 1, 0x1234, 1, 1000 }, 2, [](const Protocol::LootEntry&) { return std::optional<std::uint32_t>{ 2 }; }));
				static_cast<void>(ledger.TakeBack());
				for (const auto& move : msg->entries) {
					static_cast<void>(ledger.Take(move, 0, 2));
				}
				static_cast<void>(ledger.TakeBack());
			}
			break;
		case MT::kBodies:
			if (const auto msg = Protocol::DecodeBodies(a_data)) {
				for (const auto& body : msg->bodies) {
					static_cast<void>(BodyRules::Whole(body.bones));
					static_cast<void>(BodyRules::LaysWhole(body.bones, body.bones));
					static_cast<void>(BodyRules::NeedsLaying({ { 1 }, { 2 } }, body.bones));
				}
			}
			break;
		case MT::kObjectHolds:
			if (const auto msg = Protocol::DecodeObjectHolds(a_data)) {
				for (const auto& hold : msg->holds) {
					const auto pose = ObjectRules::FromHolder(hold, { 1.0f, 2.0f, 3.0f }, 1.0f);
					static_cast<void>(ObjectRules::Writable(ObjectRules::Ease({}, pose, 0.02f), {}));
				}
			}
			break;
		case MT::kObjectRests:
			if (const auto msg = Protocol::DecodeObjectRests(a_data)) {
				for (const auto& rest : msg->rests) {
					static_cast<void>(ObjectRules::NeedsPut({}, ObjectRules::PoseOf(rest)));
					static_cast<void>(ObjectRules::PartsAlike({ 1, 2 }, rest.parts));
					static_cast<void>(ObjectRules::PartsNeedPut({ { 1, {} }, { 2, {} } }, rest.parts));
				}
			}
			break;
		case MT::kRefState:
		case MT::kRemoteRefState:
			if (const auto msg = Protocol::DecodeRefState(a_data)) {
				OldWords::Doors doors;
				static_cast<void>(doors.Heard(*msg, 2, false));
				static_cast<void>(doors.Heard(*msg, 3, true));
			}
			break;
		case MT::kQuestPlan:
			if (const auto msg = Protocol::DecodeQuestPlan(a_data)) {
				PlanRules::Plan plan;
				plan.SetOurs(0x00012347, 1);
				static_cast<void>(plan.Heard(msg->entries));
			}
			break;
		case MT::kSideRows:
			if (const auto msg = Protocol::DecodeSideRows(a_data)) {
				SideRules::SideWatch watch;
				watch.Rows(*msg);
				static_cast<void>(watch.Step([](std::uint32_t, std::uint16_t a_stage) { return a_stage % 2 == 0; }, now));
				static_cast<void>(watch.ApartQuests());
			}
			break;
		case MT::kSides:
			if (const auto msg = Protocol::DecodeSides(a_data)) {
				SideRules::SideWatch watch;
				watch.Rows({ true, { { 0, Protocol::SideMark::kBringA, 200, 1 }, { 1, Protocol::SideMark::kNotice, 10, 2 } } });
				static_cast<void>(watch.Step([](std::uint32_t, std::uint16_t) { return false; }, now));
				auto sides = *msg;
				sides.turn = 1;  // the answer to that word
				static_cast<void>(watch.Heard(sides, now));
				static_cast<void>(watch.Settles(1, now));
				static_cast<void>(watch.WhoseIs(2));
				static_cast<void>(watch.Together(2));
				static_cast<void>(watch.ApartQuests());
				static_cast<void>(watch.Brings(1));
				static_cast<void>(watch.Asks(2, 10));
			}
			break;
		case MT::kSneakSelf:
			if (const auto msg = Protocol::DecodeSneakSelf(a_data)) {
				static_cast<void>(SneakRules::Theirs(*msg, {}));
			}
			break;
		case MT::kSneakSeen:
			if (const auto msg = Protocol::DecodeSneakSeen(a_data)) {
				SneakRules::Words words;
				words.Heard(*msg, {});
				static_cast<void>(words.Live({}, true, [&](const Protocol::NpcKey&) { return msg->player; }));
			}
			break;
		case MT::kNpcReactions:
			if (const auto msg = Protocol::DecodeNpcReactions(a_data)) {
				for (const auto& reaction : msg->reactions) {
					static_cast<void>(ReactionRules::ActionOf(reaction.event, {}));
					static_cast<void>(ReactionRules::Unpack(reaction.stagger.value_or(Protocol::Stagger{})));
				}
			}
			break;
		case MT::kNpcMinds:
			if (const auto msg = Protocol::DecodeNpcMinds(a_data)) {
				MindRules::Npc npc;
				for (const auto& mind : msg->npcs) {
					npc.Heard(mind, msg->runner, msg->last, false, now);
					npc.Heard(mind, msg->runner, true, true, now + 1s);
					npc.Looked(now + 1min);
					static_cast<void>(npc.Word(now + 1h));
				}
			}
			break;
		case MT::kDragonsUp:
			if (const auto msg = Protocol::DecodeDragonsUp(a_data)) {
				DragonRules::Up up;
				for (const auto& dragon : msg->dragons) {
					up.Heard(dragon, now);
				}
				static_cast<void>(up.Asked(now + 1s));
			}
			break;
		case MT::kDuelNews:
			if (const auto msg = Protocol::DecodeDuelNews(a_data)) {
				DuelRules::Ours duel;
				static_cast<void>(duel.Heard(*msg, 2, now));
				static_cast<void>(duel.Heard(*msg, 3, now + 1s));
			}
			break;
		case MT::kShots:
			if (const auto msg = Protocol::DecodeShots(a_data)) {
				for (const auto& shot : msg->shots) {
					static_cast<void>(ShotRules::StreamOf(shot));
				}
			}
			break;
		case MT::kTrip:
			if (const auto msg = Protocol::DecodeTrip(a_data)) {
				static_cast<void>(TravelRules::Near(*msg, msg->fromCell, msg->fromWorld, 1.0f, 2.0f, 3.0f));
			}
			break;
		case MT::kPing:
			if (const auto msg = Protocol::DecodePing(a_data)) {
				auto ping = PingRules::ForOthers(*msg);
				PingRules::Follow(ping, 0, msg->worldspace, { 1.0f, 2.0f, 3.0f });
				PingRules::Board board;
				board.Add(ping, now);
				board.Expire(now + 1h);
			}
			break;
		case MT::kPingWord:
			if (const auto msg = Protocol::DecodePingWord(a_data)) {
				PingRules::Board board;
				board.Add({ .playerId = msg->about != 0 ? msg->about : msg->playerId, .worldspace = 0x3C }, now);
				board.Hear(*msg, now);
				(void)board.ToAnswer(1, now);
			}
			break;
		case MT::kWaypoint:
			if (const auto msg = Protocol::DecodeWaypoint(a_data)) {
				PingRules::Waypoints points;
				points.Hear(*msg, 1);
			}
			break;
		case MT::kKnocks:
			if (const auto msg = Protocol::DecodeKnocks(a_data)) {
				KnockRules::Inbox inbox;
				KnockRules::Asked asked;
				for (const auto& knock : msg->knocks) {
					inbox.Push(knock, 2, std::nullopt, now);
					inbox.Push(knock, 3, now + 1h, now);
					static_cast<void>(asked.Ask(knock.actor.npc, 2, now));
					static_cast<void>(KnockRules::AskUpOf(knock, 1));
					static_cast<void>(asked.Up(knock.actor.npc, 2));
				}
				static_cast<void>(inbox.Take(now));
				static_cast<void>(inbox.Take(now + 2h));
			}
			break;
		case MT::kRemoteUseEffects:
			if (const auto msg = Protocol::DecodeUseEffects(a_data)) {
				UseRules::Mirror mirror;
				mirror.Heard(*msg, now);  // of a use not heard of, and then of one that was
				mirror.UseHeard(msg->playerId, msg->seq, now, true);
				mirror.Heard(*msg, now + 1s);
				for (const auto& effect : msg->effects) {
					static_cast<void>(mirror.Own(effect.ref, effect.event, now + 1s));
				}
				static_cast<void>(mirror.Due(now + 2s));
				static_cast<void>(mirror.Due(now + 2h));
				static_cast<void>(mirror.TakeMatched());
			}
			break;
		case MT::kPuzzleWords:
			if (const auto msg = Protocol::DecodePuzzles(a_data)) {
				PuzzleBook            book;
				Protocol::PuzzleGroup whole;
				static_cast<void>(book.Add(msg->group, whole));
				static_cast<void>(book.Add(whole, whole));
			}
			break;
		case MT::kUseMarks:
		case MT::kPieceMarks:
			if (const auto msg = Protocol::DecodeUseMarks(a_data)) {
				UseRules::PieceWatch pieces;
				pieces.Begin();
				for (const auto& mark : msg->marks) {
					static_cast<void>(pieces.Read(mark.ref, true, mark.on, now));
					pieces.Made(mark, now);
				}
				pieces.End();
			}
			break;
		case MT::kSits:
			if (const auto msg = Protocol::DecodeSits(a_data)) {
				for (const auto& sit : msg->sits) {
					const SitRules::Candidate near[]{ { sit.furniture, sit.base, sit.x, sit.y, sit.z, false }, { 0x0001F00D, sit.base, 1000.0f, -2000.0f, 100.0f, true } };
					static_cast<void>(SitRules::Pick(sit, near));
				}
			}
			break;
		case MT::kRides:
			if (const auto msg = Protocol::DecodeRides(a_data)) {
				for (const auto& ride : msg->rides) {
					static_cast<void>(RideRules::Believed(ride, msg->sender, 2));
				}
			}
			break;
		case MT::kPairs:
			if (const auto msg = Protocol::DecodePairs(a_data)) {
				PairRules::Inbox  inbox;
				PairRules::Outbox outbox;
				for (const auto& pair : msg->pairs) {
					inbox.Push(pair, 2, now + 1h, now);
					static_cast<void>(outbox.Say(pair, now));
					static_cast<void>(outbox.VictimLately(pair.victim, now + 1s));
				}
				static_cast<void>(inbox.Take(now));
				static_cast<void>(inbox.Take(now + 2h));
				static_cast<void>(outbox.Take());
			}
			break;
		case MT::kNpcGear:
			if (const auto msg = Protocol::DecodeNpcGear(a_data)) {
				const NpcRules::Wearing wearing{ .armor = { { 0x00012346, 0x00012346, 4 }, { 0x00012345, 0, 0x80 } }, .right = 0x00012346, .left = 0x00012345 };
				const auto              plan = NpcRules::PlanGear(*msg, wearing, { { 0x00012346, 1 }, { 0x00012345, 0 } }, true);
				static_cast<void>(NpcRules::StepsOf(plan, wearing, *msg, [](std::uint32_t a_id) { return a_id == 0x00012345; }));
				static_cast<void>(NpcRules::CheckGear(*msg, wearing));
			}
			break;
		case MT::kSessionRolls:
			if (const auto msg = Protocol::DecodeRolls(a_data)) {
				RollRules::Book rolls;
				rolls.Start(1);
				for (const auto& roll : msg->rolls) {
					static_cast<void>(rolls.Said(roll));
					static_cast<void>(rolls.Said(roll));
				}
			}
			break;
		case MT::kZoneLevels:
			if (const auto msg = Protocol::DecodeZoneLevels(a_data)) {
				RollRules::Book rolls;
				rolls.Start(1);
				rolls.Zones(*msg);
			}
			break;
		case MT::kDropPlaced:
		case MT::kDropYours:
			if (const auto msg = Protocol::DecodeDroppedItem(a_data)) {
				DropRules::Lying   lying;
				DropRules::Reports reports;
				DropRules::Pledges pledges;
				lying.Placed(*msg);
				static_cast<void>(reports.Sent(0xFF000900, *msg, now));
				static_cast<void>(DropRules::SameItem(*msg, *msg));
				pledges.GivenBack(*msg);
				pledges.Listed({ true, { *msg } });
				static_cast<void>(lying.Gone(msg->dropId));
			}
			break;
		case MT::kDropList:
		case MT::kDropsLent:
			if (const auto msg = Protocol::DecodeDropList(a_data)) {
				DropRules::Lying   lying;
				DropRules::Pledges pledges;
				lying.BeginList();
				for (const auto& drop : msg->drops) {
					lying.Listed(drop);
				}
				static_cast<void>(lying.EndList());
				static_cast<void>(lying.OwnedBy(2));
				pledges.Listed(*msg);
				pledges.FromLoad();
			}
			break;
		default:
			break;
		}
		return wrong;
	}

	// One packet through a game's edge, both ways, and then its rules: as it came, and as the edge numbered it. Two load
	// orders with the same plugins in other places, each with one the other lacks.
	[[nodiscard]] inline std::string Read(Data a_data)
	{
		static const std::vector<FormIds::Mapper> edges = [] {
			const auto               ours = Protocol::ComparedLoadOrder({ "Skyrim.esm", "B.esp", "Update.esm", "A.esp" }, { "L2.esl", "L.esl" });
			std::vector<std::string> session = Protocol::ComparedLoadOrder({ "Skyrim.esm", "Update.esm", "A.esp", "C.esp" }, { "L.esl", "L3.esl" });
			return std::vector<FormIds::Mapper>{ FormIds::Mapper(), FormIds::Mapper(ours, session) };
		}();
		for (const auto& edge : edges) {
			for (const auto way : { FormTranslate::Way::kToSession, FormTranslate::Way::kToLocal }) {
				const auto result = FormTranslate::Translate(edge, way, a_data);
				if (result.kind == FormTranslate::Result::Kind::kChanged) {
					if (auto wrong = Rules(result.packet); !wrong.empty()) {
						return wrong;
					}
				}
			}
		}
		return Rules(a_data);
	}
}
