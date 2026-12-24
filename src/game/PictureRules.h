#pragma once

// When RaceMenu may be asked to lay pictures over a character's skin, and to take them off (RaceMenu.h). No game code.
//
// Asked to do it now, it goes through what the character wears (skee64 0.5.0.0, +15CC40) and uses the root of its 3D without a look
// whether there is one: to lay them at +194822, to take them off at +18B095. The game builds a character on another thread: its worn
// parts are there before our thread sees the root (+2EBCE0 answers only the building thread with it), and RaceMenu crashed in that
// time. So nothing is asked for a character without its 3D: laying waits, and taking off is asked for later instead. RaceMenu then
// strikes the character off its list at once, and its later step does nothing for one that is not on the list.
// One that is on the list and is built again needs nothing of us: RaceMenu lays the pictures on each part as the game puts it on.
namespace PictureRules
{
	class Pictures
	{
	public:
		// Lays them, or notes that they wait for the 3D. a_overlays: RaceMenu's, with Add and Erase(reference, now). True: laid.
		template <class Overlays, class Ref>
		bool Lay(Overlays& a_overlays, Ref* a_ref, bool a_has3D)
		{
			waits = !a_has3D;
			if (a_has3D) {
				a_overlays.Add(a_ref, true);
			}
			return a_has3D;
		}

		// For those that wait, every frame. True: laid now.
		template <class Overlays, class Ref>
		bool Tend(Overlays& a_overlays, Ref* a_ref, bool a_has3D)
		{
			return waits && a_has3D && Lay(a_overlays, a_ref, a_has3D);
		}

		template <class Overlays, class Ref>
		void TakeOff(Overlays& a_overlays, Ref* a_ref, bool a_has3D)
		{
			waits = false;
			a_overlays.Erase(a_ref, a_has3D);
		}

		[[nodiscard]] bool Waits() const { return waits; }

	private:
		bool waits = false;
	};
}
