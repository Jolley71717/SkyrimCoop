#include "game/QuitContacts.h"

#include "RuntimeFeatures.h"

namespace QuitContacts
{
	void Forget()
	{
		if (RuntimeFeatures::Off("quit-contacts", REL::Module::IsSE())) {
			return;
		}
		const auto list = REL::RelocationID(0, 382152).address();   // +20B8BC0; SE: off, quit-contacts
		const auto count = REL::RelocationID(0, 382154).address();  // +20B93E8; SE: off, quit-contacts
		const auto waiting = reinterpret_cast<std::uint32_t*>(count);
		switch (Judge(list, count, *waiting)) {
		case What::kEmpty:
			break;
		case What::kForget:
			logs::info("Quit: {} ragdoll(s) still waited for their contact listeners: forgotten", *waiting);
			*waiting = 0;  // engine-direct: its release (+7DCFF0) would let go of them, into memory the shutdown gave back
			break;
		case What::kNotAsRead:
			logs::warn("Quit: the list of ragdolls that wait for their contact listeners is not as read: left alone");
			break;
		}
	}
}
