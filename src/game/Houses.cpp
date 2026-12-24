#include "game/Houses.h"

#include "game/HouseNews.h"

#include <format>
#include <vector>

namespace Houses
{
	namespace
	{
		Ours ours;  // main thread

		// The houses our player owns, as the game's data have them. Nothing: it can't be told now (no save is loaded).
		std::optional<std::vector<std::uint32_t>> Mine()
		{
			return std::nullopt;
		}
	}

	void Heard(const Protocol::HouseRights& a_rights)
	{
		ours.Heard(a_rights);
		logs::info("Houses: {}", Describe());
	}

	std::optional<std::string> ClosedBy(std::uint32_t a_house)
	{
		return ours.ClosedBy(a_house);
	}

	void Choose(std::uint32_t a_player, bool a_in)
	{
		ours.Choose(a_player, a_in);
	}

	bool Chosen(std::uint32_t a_player)
	{
		return ours.Chosen(a_player);
	}

	std::optional<Protocol::HouseClaim> News(Protocol::HouseRule a_rule)
	{
		// "None" would open our houses to everyone: said only when the game has told us so.
		auto mine = Mine();
		return mine ? ours.News(a_rule, std::move(*mine)) : std::nullopt;
	}

	void Joined()
	{
		ours.Joined();
	}

	void Clear()
	{
		ours = {};
	}

	std::string Describe()
	{
		const auto& rights = ours.Rights();
		return std::format("closed={} rule={} session={} chosen={}", rights.closed.size(), static_cast<unsigned>(rights.rule), static_cast<unsigned>(rights.session), rights.chosen.size());
	}
}
