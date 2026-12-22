#include "game/RaceMenu.h"

#include <cmath>
#include <format>
#include <map>
#include <utility>

namespace RaceMenu
{
	namespace
	{
		// RaceMenu's interfaces as this plugin calls them: the order of each one's virtual functions, which is all a call
		// needs. Written from what RaceMenu 0.5.0.0 (skee64.dll, for the game 1.6 and later) answers with, its functions
		// checked slot by slot; those not called here are only counted. Each is used only at the version named with it.
		class Plugin
		{
		public:
			virtual ~Plugin() = default;                      // 0
			[[nodiscard]] virtual std::uint32_t Version() = 0;  // 1
			virtual void                        Slot2() = 0;
		};

		class Interfaces
		{
		public:
			virtual Plugin* Find(const char* a_name) = 0;  // 0
		};

		// SKSE's message that asks for them: RaceMenu fills in the pointer.
		constexpr std::uint32_t ASK_INTERFACES = 0x9E3779B9;
		struct Ask
		{
			Interfaces* interfaces = nullptr;
		};

		// The body's sliders. A value is set under a name of the setter's own (a key), and counts with the others'.
		constexpr auto          BODY_NAME = "BodyMorph";
		constexpr std::uint32_t BODY_VERSION = 5;
		class Body : public Plugin
		{
		public:
			class NameVisitor
			{
			public:
				virtual void Visit(RE::TESObjectREFR* a_ref, const char* a_name) = 0;
			};

			virtual void                Set(RE::TESObjectREFR* a_ref, const char* a_name, const char* a_key, float a_value) = 0;  // 3
			virtual void                Slot4() = 0;
			virtual void                Slot5() = 0;
			[[nodiscard]] virtual float Value(RE::TESObjectREFR* a_ref, const char* a_name) = 0;  // 6: of all keys
			virtual void                Slot7() = 0;
			virtual void                VisitNames(RE::TESObjectREFR* a_ref, NameVisitor& a_visitor) = 0;  // 8
			virtual void                Slot9() = 0;
			virtual void                Slot10() = 0;
			virtual void                ClearAll(RE::TESObjectREFR* a_ref) = 0;  // 11
			virtual void                Slot12() = 0;
			virtual void                Slot13() = 0;
			virtual void                Rebuild(RE::TESObjectREFR* a_ref, bool a_now) = 0;  // 14: the meshes it wears, with its sliders
		};

		constexpr auto OUR_KEY = "SkyrimCoop";

		std::string   answered = "none";  // what Connect found, for the log and the developer channel
		Body*         body = nullptr;
		std::uint64_t shown = 0;
		std::uint64_t heldBack = 0;  // of stand-ins, over all saves
		bool          saving = false;  // taken back for a save, not given again yet

		// What each stand-in was given, by its reference.
		struct Given
		{
			RE::ActorHandle               actor;
			std::vector<ModLooks::Slider> sliders;
		};
		std::map<RE::FormID, Given> given;

		std::vector<ModLooks::Slider> Read(RE::TESObjectREFR* a_ref)
		{
			// The names first, then the values: RaceMenu is not asked anything while it goes through its own list.
			struct Names : Body::NameVisitor
			{
				void Visit(RE::TESObjectREFR*, const char* a_name) override
				{
					if (a_name) {
						names.emplace_back(a_name);
					}
				}
				std::vector<std::string> names;
			} visitor;
			body->VisitNames(a_ref, visitor);
			std::vector<ModLooks::Slider> sliders;
			sliders.reserve(visitor.names.size());
			for (auto& name : visitor.names) {
				const float value = body->Value(a_ref, name.c_str());
				sliders.push_back({ std::move(name), value });
			}
			return sliders;
		}

		void Give(RE::Actor* a_actor, const std::vector<ModLooks::Slider>& a_sliders)
		{
			body->ClearAll(a_actor);
			for (const auto& slider : a_sliders) {
				body->Set(a_actor, slider.name.c_str(), OUR_KEY, slider.value);
			}
		}
	}

	void Connect()
	{
		const auto messaging = SKSE::GetMessagingInterface();
		Ask        ask;
		if (!messaging || !messaging->Dispatch(ASK_INTERFACES, &ask, sizeof(ask), nullptr) || !ask.interfaces) {
			logs::info("RaceMenu: not here; friends' body sliders are not shown");
			return;
		}
		const auto found = ask.interfaces->Find(BODY_NAME);
		const auto version = found ? found->Version() : 0;
		if (version == BODY_VERSION) {
			body = static_cast<Body*>(found);
		}
		answered = std::format("body={}{}", version, body ? "" : "(not used)");
		logs::info("RaceMenu: here; its body sliders' interface is version {}{}", version, body ? "" : ", one this mod does not know: not used");
	}

	std::optional<std::vector<ModLooks::Slider>> ReadSliders(RE::Actor* a_actor)
	{
		if (!body || !a_actor) {
			return std::nullopt;
		}
		return Read(a_actor);
	}

	bool ShowSliders(RE::Actor* a_actor, const std::vector<ModLooks::Slider>& a_sliders)
	{
		if (!body || !a_actor || a_actor->IsPlayerRef()) {
			return false;
		}
		Give(a_actor, a_sliders);
		given[a_actor->GetFormID()] = { a_actor->GetHandle(), a_sliders };
		++shown;
		if (a_actor->Is3DLoaded()) {
			body->Rebuild(a_actor, false);
		}
		return true;
	}

	bool SlidersHold(RE::Actor* a_actor)
	{
		const auto it = a_actor ? given.find(a_actor->GetFormID()) : given.end();
		if (!body || saving || it == given.end()) {
			return true;
		}
		std::size_t left = 0;
		return ModLooks::SameBody(ModLooks::Sendable(Read(a_actor), left), it->second.sliders);
	}

	void Forget(RE::Actor* a_actor)
	{
		if (a_actor && given.erase(a_actor->GetFormID()) != 0 && body) {
			body->ClearAll(a_actor);
		}
	}

	void BeforeSave()
	{
		if (!body || given.empty()) {
			return;
		}
		std::size_t left = 0;
		std::erase_if(given, [&](const auto& a_given) {
			const auto actor = a_given.second.actor.get();
			if (!actor || actor->GetFormID() != a_given.first) {
				return true;
			}
			body->ClearAll(actor.get());  // what RaceMenu holds, not the body as it is drawn
			left += Read(actor.get()).size();
			++heldBack;
			return false;
		});
		saving = true;
		logs::info("RaceMenu: {} stand-ins' looks taken back for the save ({} sliders left with it)", given.size(), left);
	}

	void AfterSave()
	{
		if (!std::exchange(saving, false)) {
			return;
		}
		for (const auto& [id, had] : given) {
			if (const auto actor = had.actor.get(); actor && actor->GetFormID() == id) {
				Give(actor.get(), had.sliders);  // its body is still drawn with them: not built again
			}
		}
	}

	void ForgetAll()
	{
		given.clear();
		saving = false;
	}

	std::string Describe()
	{
		std::string out = std::format("racemenu={} given={} shown={} heldBack={}", answered, given.size(), shown, heldBack);
		const auto  line = [&](std::string_view a_who, RE::Actor* a_actor) {
			if (const auto sliders = ReadSliders(a_actor)) {
				out += std::format(" | {} sliders={}", a_who, sliders->size());
				std::size_t said = 0;
				for (const auto& slider : *sliders) {
					if (++said > 8) {
						break;
					}
					out += std::format(" {}={:.3f}", slider.name, slider.value);
				}
			}
		};
		line("ours", RE::PlayerCharacter::GetSingleton());
		for (const auto& [id, had] : given) {
			line(std::format("{:08X}", id), had.actor.get().get());
		}
		return out;
	}
}
