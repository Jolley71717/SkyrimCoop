#include "Test.h"

#include "steam/SteamLink.h"

// How a connection over Steam opens, stays and ends (src/steam/SteamLink.h), with the time passed in: above all a player
// who leaves and joins again at once, its old connection's messages still about.

namespace
{
	using namespace std::chrono_literals;
	using SteamLink::Clock;
	using Heard = SteamLink::Joiner::Heard;
	using Type = TransportEvent::Type;

	const Clock::time_point START{ std::chrono::hours(1) };
	constexpr SteamLink::SteamId PLAYER = 1001;  // made-up Steam IDs
	constexpr SteamLink::SteamId OTHER = 1002;
	constexpr std::uint32_t      OLD = 0x11111111u;
	constexpr std::uint32_t      NEW = 0x22222222u;

	std::vector<std::uint8_t> Open(std::uint32_t a_number) { return SteamLink::Encode(SteamLink::CONTROL_OPEN, a_number); }
	std::vector<std::uint8_t> Bye(std::uint32_t a_number) { return SteamLink::Encode(SteamLink::CONTROL_BYE, a_number); }
	std::vector<std::uint8_t> Accept(std::uint32_t a_number) { return SteamLink::Encode(SteamLink::CONTROL_ACCEPT, a_number); }
	const std::vector<std::uint8_t> KEEPALIVE{ SteamLink::CONTROL_KEEPALIVE };

	// The host's side, with what it said and asked for.
	struct HostSide
	{
		SteamLink::Host             host{ 8 };
		std::vector<TransportEvent> events;
		SteamLink::Out              out;

		void Control(SteamLink::SteamId a_from, const std::vector<std::uint8_t>& a_payload, Clock::time_point a_now = START)
		{
			host.OnControl(a_from, a_payload, a_now, events, out);
		}
		void Tick(Clock::time_point a_now)
		{
			host.Tick(a_now, events, out);
		}
		// The events since the last call, as "c1 d1" (connect 1, disconnect 1), and nothing kept.
		std::string Events()
		{
			std::string said;
			for (const auto& event : std::exchange(events, {})) {
				said += std::format("{}{}{}", said.empty() ? "" : " ", event.type == Type::kConnect ? "c" : event.type == Type::kDisconnect ? "d" : "p", event.peer);
			}
			return said;
		}
		// The ACCEPTs sent to the player since the last call (their numbers), and the controls kept from it.
		std::vector<std::uint32_t> Accepts()
		{
			std::vector<std::uint32_t> numbers;
			for (const auto& [to, control] : out.controls) {
				if (const auto number = SteamLink::NumberOf(control, SteamLink::CONTROL_ACCEPT); number && to == PLAYER) {
					numbers.push_back(*number);
				}
			}
			out.controls.clear();
			return numbers;
		}
	};

	// A player whose first connection is open: its OPEN taken, the ACCEPT answered.
	HostSide Joined()
	{
		HostSide side;
		side.Control(PLAYER, Open(OLD));
		side.Events();
		side.Accepts();
		return side;
	}
}

TEST("steam link: a control message's number goes and comes back, and 0 or another kind is none")
{
	CHECK(SteamLink::NumberOf(Open(0xA1B2C3D4u), SteamLink::CONTROL_OPEN) == 0xA1B2C3D4u);
	CHECK(SteamLink::NumberOf(Bye(7), SteamLink::CONTROL_BYE) == 7u);
	CHECK(!SteamLink::NumberOf(Open(7), SteamLink::CONTROL_BYE));
	CHECK(!SteamLink::NumberOf(Open(0), SteamLink::CONTROL_OPEN));
	CHECK(!SteamLink::NumberOf(KEEPALIVE, SteamLink::CONTROL_KEEPALIVE));
	CHECK(SteamLink::NewNumber() != 0u);
}

TEST("steam link: an OPEN opens a connection and is accepted with its number; data counts only after it")
{
	HostSide side;
	CHECK(!side.host.Data(PLAYER, START));
	side.Control(PLAYER, KEEPALIVE);  // a keepalive opens nothing (an older player's way, or an earlier connection's)
	CHECK(side.Events().empty());
	side.Control(PLAYER, Open(NEW));
	CHECK(side.Events() == "c1");
	CHECK((side.Accepts() == std::vector<std::uint32_t>{ NEW }));
	CHECK(side.host.Data(PLAYER, START) == PeerId{ 1 });
	CHECK(side.host.SendTo(1) == PLAYER);

	// Its OPEN again (sent before the ACCEPT came): answered again, no second connection.
	side.Control(PLAYER, Open(NEW));
	CHECK(side.Events().empty());
	CHECK((side.Accepts() == std::vector<std::uint32_t>{ NEW }));
	CHECK(side.host.Count() == 1u);
}

TEST("steam link: a player who leaves and joins again at once: the goodbye, then the new connection, its hello on it")
{
	auto side = Joined();
	SteamLink::Joiner joiner{ NEW };

	// The host's keepalive to the old connection, still in the player's queue: not this connection's answer (the
	// 2026-12-17 run took it for one, said hello at once, and the hello was lost).
	CHECK(joiner.OnControl(KEEPALIVE) == Heard::kNothing);
	CHECK(joiner.OnControl(Accept(OLD)) == Heard::kNothing);
	CHECK(joiner.OnControl(Bye(OLD)) == Heard::kNothing);
	CHECK(!joiner.Accepted());

	// The old connection's goodbye, then the new OPEN, in one poll: the old one ends (its session closed), the new opens.
	side.Control(PLAYER, Bye(OLD));
	CHECK((side.out.closes == std::vector<SteamLink::SteamId>{ PLAYER }));
	const auto due = joiner.Due(START);
	REQUIRE(due.has_value());
	side.Control(PLAYER, *due);
	CHECK(side.Events() == "d1 c2");
	const auto accepts = side.Accepts();
	REQUIRE(accepts.size() == 1u);
	CHECK(joiner.OnControl(Accept(accepts[0])) == Heard::kAccepted);
	CHECK(joiner.Accepted());

	// Its hello, sent only now, is the new connection's.
	CHECK(side.host.Data(PLAYER, START) == PeerId{ 2 });
}

TEST("steam link: an OPEN while the old connection still stands (no goodbye yet) ends the old one first, its session kept")
{
	auto side = Joined();
	side.Control(PLAYER, Open(NEW));
	CHECK(side.Events() == "d1 c2");
	CHECK(side.out.closes.empty());  // the session is the new connection's
	CHECK((side.Accepts() == std::vector<std::uint32_t>{ NEW }));
	CHECK(side.host.Replaced() == 1u);
	CHECK(side.host.SendTo(1) == 0u);
	CHECK(side.host.SendTo(2) == PLAYER);

	// The old connection's goodbye comes late: it ends nothing.
	side.Control(PLAYER, Bye(OLD));
	CHECK(side.Events().empty());
	CHECK(side.out.closes.empty());
	CHECK(side.host.Data(PLAYER, START) == PeerId{ 2 });

	// The new one's goodbye ends it.
	side.Control(PLAYER, Bye(NEW));
	CHECK(side.Events() == "d2");
	CHECK((side.out.closes == std::vector<SteamLink::SteamId>{ PLAYER }));
	CHECK(!side.host.Data(PLAYER, START));
}

TEST("steam link: a connection the host is closing, opened again by its player before the close, is not closed under it")
{
	auto side = Joined();
	side.host.Disconnect(1, START, side.out);
	REQUIRE(side.out.controls.size() == 1u);
	CHECK(SteamLink::NumberOf(side.out.controls[0].second, SteamLink::CONTROL_BYE) == OLD);
	side.out.controls.clear();
	CHECK(side.host.SendTo(1) == 0u);  // closing: nothing more is sent
	CHECK(!side.host.Data(PLAYER, START));

	side.Control(PLAYER, Open(NEW), START + 500ms);
	CHECK(side.Events() == "c2");  // the closing one's kDisconnect is the Tick's
	side.Tick(START + 600ms);
	CHECK(side.Events() == "d1");
	side.Tick(START + SteamLink::CLOSE_DELAY + 1s);
	CHECK(side.out.closes.empty());
	CHECK(side.host.SendTo(2) == PLAYER);
}

TEST("steam link: a closing connection's session is closed after the delay; a quiet one times out; keepalives go each second")
{
	auto side = Joined();
	side.Control(OTHER, Open(NEW));
	side.Events();
	side.out.controls.clear();

	side.Tick(START + 1s);
	CHECK(side.out.controls.size() == 2u);  // a keepalive to each
	side.out.controls.clear();

	side.host.Disconnect(1, START + 1s, side.out);
	side.Tick(START + 1s);
	CHECK(side.Events() == "d1");
	CHECK(side.out.closes.empty());
	side.Tick(START + 1s + SteamLink::CLOSE_DELAY);
	CHECK((side.out.closes == std::vector<SteamLink::SteamId>{ PLAYER }));
	side.out.closes.clear();

	// The other player keeps quiet past the timeout.
	side.Tick(START + SteamLink::TIMEOUT + 2s);
	CHECK(side.Events() == "d2");
	CHECK((side.out.closes == std::vector<SteamLink::SteamId>{ OTHER }));
	CHECK(side.host.Count() == 0u);
}

TEST("steam link: no more connections than the host holds")
{
	SteamLink::Host             host{ 1 };
	std::vector<TransportEvent> events;
	SteamLink::Out              out;
	host.OnControl(PLAYER, Open(OLD), START, events, out);
	host.OnControl(OTHER, Open(NEW), START, events, out);
	CHECK(events.size() == 1u);
	CHECK(host.Count() == 1u);
	// The same player again, a new connection: it takes its own old one's place.
	events.clear();
	host.OnControl(PLAYER, Open(NEW), START, events, out);
	CHECK(events.size() == 2u);
	CHECK(host.Count() == 1u);
}

TEST("steam link: the player's side sends OPEN until accepted, then a keepalive each second; a goodbye counts only for it")
{
	SteamLink::Joiner joiner{ NEW };
	auto              first = joiner.Due(START);
	REQUIRE(first.has_value());
	CHECK(SteamLink::NumberOf(*first, SteamLink::CONTROL_OPEN) == NEW);
	CHECK(!joiner.Due(START + 100ms));
	CHECK(joiner.Due(START + SteamLink::OPEN_INTERVAL).has_value());  // the OPEN again (one may be lost in a broken session)

	CHECK(joiner.OnControl(Accept(NEW)) == Heard::kAccepted);
	CHECK(joiner.OnControl(Accept(NEW)) == Heard::kAlive);  // the answer to an OPEN sent again
	const auto keep = joiner.Due(START + 1s);
	REQUIRE(keep.has_value());
	CHECK(*keep == KEEPALIVE);
	CHECK(!joiner.Due(START + 1500ms));
	CHECK(joiner.Due(START + 2s).has_value());

	CHECK(joiner.OnControl(KEEPALIVE) == Heard::kAlive);
	CHECK(joiner.OnControl(Bye(OLD)) == Heard::kNothing);
	CHECK(joiner.OnControl(Bye(NEW)) == Heard::kHostClosed);
	CHECK(SteamLink::NumberOf(joiner.Bye(), SteamLink::CONTROL_BYE) == NEW);
}

TEST("steam link: shutdown says goodbye to each open connection, with its number, and holds nothing")
{
	auto side = Joined();
	side.host.Close(side.out);
	REQUIRE(side.out.controls.size() == 1u);
	CHECK(SteamLink::NumberOf(side.out.controls[0].second, SteamLink::CONTROL_BYE) == OLD);
	CHECK(side.host.Count() == 0u);
}

TEST("steam link: only a goodbye ends a connection as one; a player who lost the host, one gone quiet and one replaced do not say it")
{
	const auto goodbye = [](HostSide& a_side) -> std::optional<bool> {
		for (const auto& event : std::exchange(a_side.events, {})) {
			if (event.type == Type::kDisconnect) {
				return event.goodbye;
			}
		}
		return std::nullopt;
	};
	const SteamLink::Joiner player{ OLD };
	auto left = Joined();
	left.Control(PLAYER, player.Bye());
	CHECK(goodbye(left) == true);
	auto lost = Joined();
	lost.Control(PLAYER, SteamLink::Joiner{ NEW }.Bye(true));
	CHECK(!goodbye(lost));  // another connection's
	lost.Control(PLAYER, player.Bye(true));
	CHECK(goodbye(lost) == false);
	CHECK((lost.out.closes == std::vector<SteamLink::SteamId>{ PLAYER }));
	CHECK(lost.host.Count() == 0u);
	auto quiet = Joined();
	quiet.Tick(START + SteamLink::TIMEOUT + 1s);
	CHECK(goodbye(quiet) == false);
	auto replaced = Joined();
	replaced.Control(PLAYER, Open(NEW));
	CHECK(goodbye(replaced) == false);
}
