#pragma once

#include <chrono>
#include <cstdint>
#include <optional>

// The Companions' beast blood, which each player takes or leaves for themselves (docs/DESIGN.md, "A friend's choice stays
// theirs"). A friend who drinks at the font in the Underforge begins their first night as a werewolf (C03Rampage) in their own
// game alone; ours leaves that quest out (QuestRules::CHANGES_ITS_PLAYER). What the story then says of our player for everybody
// (C03 25 and 30, C04's start), and what only that night would have put right, is put right here. Free of the game.
namespace BeastBloodRules
{
	using namespace std::chrono_literals;

	inline constexpr std::uint32_t COMPANIONS = 0x0004B2D9;       // C00
	inline constexpr std::uint32_t BLOODS_HONOR = 0x0001CEF4;     // C03
	inline constexpr std::uint32_t BEAST_POWER = 0x00092C48;      // WerewolfChange; not the ring of Hircine's own (000F8306)
	inline constexpr std::uint32_t BEAST_RACE = 0x000CDD84;       // WerewolfBeastRace
	inline constexpr std::uint32_t IS_WEREWOLF = 0x000ED06C;      // the global C00 keeps beside its own variable
	inline constexpr std::uint32_t LORD_BARRED = 0x0000E8D9;      // DLC1VampireLordDisallow, of Dawnguard.esm: 1 bars the vampire lord's form
	inline constexpr std::uint32_t AELA = 0x0001A697;
	inline constexpr std::uint32_t AELAS_RACE = 0x00013746;       // NordRace
	inline constexpr std::uint32_t AELAS_OUTFIT = 0x000EA537;
	inline constexpr std::uint32_t AELAS_GEAR = 0x000A6F8C;       // where C03 15 puts what she carries
	inline constexpr auto          SETTLES = 5s;   // a wrong state must last this long: a fragment may be halfway
	inline constexpr int           TRIES = 6;

	// Whether our player has it: the power, or the race before the first night has given the power.
	[[nodiscard]] constexpr bool HasBlood(bool a_power, std::uint32_t a_race) { return a_power || a_race == BEAST_RACE; }

	// Whether a script's write to a global is left out: the font's, which bars our vampire lord for a night that a friend has. Only
	// that night's end lifts it.
	[[nodiscard]] constexpr bool BarsOurLord(bool a_friendsUse, std::uint32_t a_global, std::uint32_t a_lordBarred)
	{
		return a_friendsUse && a_global != 0 && a_global == a_lordBarred;
	}

	struct Facts
	{
		bool          night = false;       // C03Rampage runs here: our player's own, which does all this itself
		bool          drank = false;       // ... or ever ran: what the story says of them is true, or was their own doing
		bool          left = false;        // it was left out here for a friend's use
		bool          drunk = false;       // C03's script says somebody drank and Aela is to be met: the font's own use says so in the save
		bool          past = false;        // C03 25 or 30 is done here: nobody can drink any more
		bool          blood = false;       // HasBlood
		bool          saysBlood = false;   // C00's PlayerHasBeastBlood
		bool          saysWerewolf = false;  // the global
		bool          firstChange = false;   // C00's PlayerIsWerewolfVirgin
		std::uint32_t aela = 0;            // her race; 0: not here
		bool          gearPut = false;     // something lies where C03 15 put her gear
		friend bool operator==(const Facts&, const Facts&) = default;
	};

	struct Mend
	{
		bool noBlood = false;       // say no more that our player has it: C00's variable
		bool noWerewolf = false;    // ... the global
		bool noFirstChange = false;  // a later gift of Aela's is no first night
		bool aelasRace = false;
		bool aelasGear = false;  // with her outfit
		friend bool operator==(const Mend&, const Mend&) = default;
		[[nodiscard]] bool Any() const { return *this != Mend{}; }
	};

	// A yes is only ever taken back, never written.
	[[nodiscard]] constexpr Mend ToMend(const Facts& a_facts)
	{
		if (a_facts.night) {
			return {};
		}
		const bool over = a_facts.left || a_facts.past || (a_facts.drunk && !a_facts.drank);
		const bool never = !a_facts.blood && !a_facts.drank;  // the power alone may be another in a modded game
		return {
			.noBlood = never && a_facts.saysBlood,
			.noWerewolf = never && a_facts.saysWerewolf,
			.noFirstChange = never && a_facts.past && a_facts.firstChange,
			.aelasRace = over && a_facts.aela == BEAST_RACE && a_facts.gearPut,  // else she is one by her own story, later on
			.aelasGear = over && a_facts.aela == AELAS_RACE && a_facts.gearPut,
		};
	}

	// Asked for once the same thing is wrong for SETTLES, again after as long, and TRIES times at most.
	class Patience
	{
	public:
		[[nodiscard]] Mend Look(const Mend& a_mend, std::chrono::steady_clock::time_point a_now)
		{
			if (!since || a_mend != wrong) {
				wrong = a_mend;
				since = a_now;
				tries = 0;
				return {};
			}
			if (!wrong.Any() || GaveUp() || a_now - *since < SETTLES) {
				return {};
			}
			since = a_now;
			++tries;
			return wrong;
		}
		[[nodiscard]] bool GaveUp() const { return tries >= TRIES; }
		void Clear() { *this = {}; }

	private:
		Mend                                                 wrong{};
		std::optional<std::chrono::steady_clock::time_point> since;
		int                                                  tries = 0;
	};
}
