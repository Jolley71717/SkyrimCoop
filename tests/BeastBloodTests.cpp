#include "Test.h"

#include "SourceTree.h"
#include "game/BeastBloodRules.h"
#include "game/LootRules.h"

#include <set>

using namespace BeastBloodRules;

namespace
{
	const auto T0 = std::chrono::steady_clock::time_point{} + 1h;
}

TEST("beast blood: who has it is told by the power and the race")
{
	CHECK(HasBlood(true, AELAS_RACE));
	CHECK(HasBlood(false, BEAST_RACE));  // the first night, before it has given the power
	CHECK(!HasBlood(false, AELAS_RACE));
}

TEST("beast blood: a friend's use of the font does not bar our vampire lord, our own does")
{
	CHECK(BarsOurLord(true, 0x0200E8D9, 0x0200E8D9));
	CHECK(!BarsOurLord(false, 0x0200E8D9, 0x0200E8D9));
	CHECK(!BarsOurLord(true, 0x000ED06C, 0x0200E8D9));  // another global is the story's
	CHECK(!BarsOurLord(true, 0, 0));                    // no Dawnguard
}

TEST("beast blood: the story's yes is taken back from a player who never drank, and none is ever written")
{
	Facts facts{ .past = true, .saysBlood = true, .saysWerewolf = true, .firstChange = true, .aela = AELAS_RACE };
	CHECK((ToMend(facts) == Mend{ .noBlood = true, .noWerewolf = true, .noFirstChange = true }));
	facts.blood = true;
	CHECK(!ToMend(facts).Any());
	facts.blood = false;
	facts.drank = true;  // had their own night: by a mod's power, or cured since
	CHECK(!ToMend(facts).Any());
	facts = { .past = true, .blood = true, .aela = AELAS_RACE };  // has it, and the story says no
	CHECK(!ToMend(facts).Any());
}

TEST("beast blood: who may still drink keeps their first change")
{
	const Facts joined{ .firstChange = true, .aela = BEAST_RACE, .gearPut = true };  // C03 20: Aela waits at the font as a werewolf
	CHECK(!ToMend(joined).Any());
	Facts friendDrank = joined;
	friendDrank.left = true;
	CHECK((ToMend(friendDrank) == Mend{ .aelasRace = true }));
	friendDrank.night = true;  // and then our player drank too: their own night does it all
	friendDrank.saysBlood = true;
	CHECK(!ToMend(friendDrank).Any());
}

TEST("beast blood: Aela is herself again where the night was left out, her race first and then her gear, once")
{
	Facts facts{ .past = true, .aela = BEAST_RACE, .gearPut = true };  // a game that only heard of it, after a join or a load
	CHECK((ToMend(facts) == Mend{ .aelasRace = true }));
	facts.aela = AELAS_RACE;
	CHECK((ToMend(facts) == Mend{ .aelasGear = true }));
	facts.gearPut = false;
	CHECK(!ToMend(facts).Any());
	facts = { .past = true, .aela = BEAST_RACE };  // a werewolf again, long after: her own doing
	CHECK(!ToMend(facts).Any());
	facts = { .past = true, .aela = 0, .gearPut = true };
	CHECK(!ToMend(facts).Any());
	facts = { .past = true, .aela = 0x00013740, .gearPut = true };  // a mod made her another race: not ours to judge
	CHECK(!ToMend(facts).Any());
}

TEST("beast blood: after a load the story itself still says that a friend drank")
{
	Facts facts{ .drunk = true, .aela = BEAST_RACE, .gearPut = true };  // nothing of ours is in the save, and C03 25 is not done
	CHECK((ToMend(facts) == Mend{ .aelasRace = true }));
	facts.drank = true;  // our player did: their own story brings her back
	CHECK(!ToMend(facts).Any());
	facts = { .aela = BEAST_RACE, .gearPut = true };  // nobody drank yet: she waits at the font as she is
	CHECK(!ToMend(facts).Any());
}

TEST("beast blood: a wrong state is put right once it has lasted, and not for ever")
{
	Patience   patience;
	const Mend wrong{ .noBlood = true };
	CHECK(!patience.Look(wrong, T0).Any());
	CHECK(!patience.Look(wrong, T0 + SETTLES - 1ms).Any());
	CHECK((patience.Look(wrong, T0 + SETTLES) == wrong));
	CHECK(!patience.Look(wrong, T0 + SETTLES + 1s).Any());
	CHECK(!patience.Look({}, T0 + SETTLES + 2s).Any());     // it took
	CHECK(!patience.Look(wrong, T0 + SETTLES + 3s).Any());  // a new one waits afresh

	patience.Clear();
	int asked = 0;
	for (auto now = T0; now < T0 + 10min; now += 1s) {
		asked += patience.Look(wrong, now).Any() ? 1 : 0;
	}
	CHECK(asked == TRIES);
	CHECK(patience.GaveUp());
	CHECK(!patience.Look({ .aelasRace = true }, T0 + 11min).Any());
	CHECK(patience.Look({ .aelasRace = true }, T0 + 12min).Any());  // another matter has its own tries
}

TEST("beast blood: what Aela carried is each game's own")
{
	CHECK(LootRules::IsStash(AELAS_GEAR, std::set<std::uint32_t>{}, std::set<std::uint32_t>{}));
}
