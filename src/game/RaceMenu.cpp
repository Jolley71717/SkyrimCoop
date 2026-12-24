#include "game/RaceMenu.h"

#include "game/FaceRules.h"
#include "game/PictureRules.h"

#include <algorithm>
#include <charconv>
#include <chrono>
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

		// The pictures laid over the skin: which actors have the shapes they are drawn on, and how many each place has.
		constexpr auto          OVERLAY_NAME = "Overlay";
		constexpr std::uint32_t OVERLAY_VERSION = 2;
		class Overlays : public Plugin
		{
		public:
			[[nodiscard]] virtual bool          Has(RE::TESObjectREFR* a_ref) = 0;  // 3: whether it is on the list, which goes into the save
			virtual void                        Add(RE::TESObjectREFR* a_ref, bool a_now) = 0;  // 4: false is a task for later
			virtual void                        Slot5() = 0;
			virtual void                        Slot6() = 0;
			virtual void                        Slot7() = 0;
			virtual void                        Erase(RE::TESObjectREFR* a_ref, bool a_now) = 0;  // 8: emptied, and forgotten
			virtual void                        Slot9() = 0;
			virtual void                        Slot10() = 0;
			[[nodiscard]] virtual std::uint32_t Count(std::int32_t a_row, std::int32_t a_place) = 0;   // 11: row 0, or 1 for magic's looks
			[[nodiscard]] virtual const char*   Format(std::int32_t a_row, std::int32_t a_place) = 0;  // 12: their shapes' names, "...%d..." or "...{}..."
		};

		// The bones' changes (a_first: of the first-person bones; a_female: of a woman's).
		constexpr auto          BONES_NAME = "NiTransform";
		constexpr std::uint32_t BONES_VERSION = 3;
		class Bones : public Plugin
		{
		public:
			struct Three
			{
				float v[3]{};
			};
			class Visitor
			{
			public:
				virtual bool Place(const char* a_node, const char* a_maker, Three& a_place) = 0;
				virtual bool Turn(const char* a_node, const char* a_maker, Three& a_turn) = 0;
				virtual bool Size(const char* a_node, const char* a_maker, float a_size) = 0;
				virtual bool SizeMode(const char* a_node, const char* a_maker, std::uint32_t a_mode) = 0;
			};

			virtual void Slot3() = 0;
			virtual void Slot4() = 0;
			virtual void Slot5() = 0;
			virtual void Slot6() = 0;
			virtual void AddPlace(RE::TESObjectREFR* a_ref, bool a_first, bool a_female, const char* a_node, const char* a_maker, Three& a_place) = 0;           // 7
			virtual void AddTurn(RE::TESObjectREFR* a_ref, bool a_first, bool a_female, const char* a_node, const char* a_maker, Three& a_turn) = 0;             // 8: writes to a_turn
			virtual void AddSize(RE::TESObjectREFR* a_ref, bool a_first, bool a_female, const char* a_node, const char* a_maker, float a_size) = 0;              // 9
			virtual void AddSizeMode(RE::TESObjectREFR* a_ref, bool a_first, bool a_female, const char* a_node, const char* a_maker, std::uint32_t a_mode) = 0;  // 10
			virtual void Slot11() = 0;
			virtual void Slot12() = 0;
			virtual void Slot13() = 0;
			virtual void Slot14() = 0;
			virtual void Slot15() = 0;
			virtual void Slot16() = 0;
			virtual void Slot17() = 0;
			virtual void Slot18() = 0;
			virtual bool Remove(RE::TESObjectREFR* a_ref, bool a_first, bool a_female, const char* a_node, const char* a_maker) = 0;  // 19: the bone's name stays with it
			virtual void RemoveAll(RE::TESObjectREFR* a_ref) = 0;  // 20: every bone's of that actor, the names too
			virtual void Slot21() = 0;
			virtual void Apply(RE::TESObjectREFR* a_ref) = 0;                                              // 22: every bone's
			virtual void Visit(RE::TESObjectREFR* a_ref, bool a_first, bool a_female, Visitor& a_visitor) = 0;  // 23
		};

		// The dyes: what an item (one, not all of its kind) has set for the layers of its textures, by RaceMenu's number for it.
		constexpr auto          DYES_NAME = "ItemData";
		constexpr std::uint32_t DYES_VERSION = 3;
		class Dyes : public Plugin
		{
		public:
			// Which item is meant.
			struct Which
			{
				static constexpr std::uint16_t THIS_ONE = 0x10;  // the two pointers below, nothing else

				std::uint16_t       by = THIS_ONE;
				std::uint16_t       id = 0;
				std::uint32_t       owner = 0;
				std::uint32_t       weaponSlot = 0;
				std::uint32_t       slots = 0;
				std::uint32_t       number = 0;
				std::uint32_t       pad14 = 0;
				RE::TESForm*        form = nullptr;
				RE::ExtraDataList*  extra = nullptr;
			};
			static_assert(sizeof(Which) == 0x28);
			class Reader
			{
			public:
				virtual void Text(const char* a_text) = 0;
			};

			[[nodiscard]] virtual std::uint32_t Number(RE::TESObjectREFR* a_ref, Which& a_which, bool a_make) = 0;  // 3: 0 for none; made: an entry is kept, and saved
			virtual void                        SetColour(std::uint32_t a_item, std::int32_t a_texture, std::int32_t a_layer, std::uint32_t a_colour) = 0;  // 4
			virtual void                        SetType(std::uint32_t a_item, std::int32_t a_texture, std::int32_t a_layer, std::uint32_t a_type) = 0;      // 5
			virtual void                        SetBlend(std::uint32_t a_item, std::int32_t a_texture, std::int32_t a_layer, const char* a_name) = 0;       // 6
			virtual void                        SetTexture(std::uint32_t a_item, std::int32_t a_texture, std::int32_t a_layer, const char* a_path) = 0;     // 7
			[[nodiscard]] virtual std::uint32_t Colour(std::uint32_t a_item, std::int32_t a_texture, std::int32_t a_layer) = 0;                             // 8: 0 for none
			[[nodiscard]] virtual std::uint32_t Type(std::uint32_t a_item, std::int32_t a_texture, std::int32_t a_layer) = 0;                               // 9: 0 for none
			virtual bool                        Blend(std::uint32_t a_item, std::int32_t a_texture, std::int32_t a_layer, Reader& a_reader) = 0;            // 10
			virtual bool                        Texture(std::uint32_t a_item, std::int32_t a_texture, std::int32_t a_layer, Reader& a_reader) = 0;          // 11
			virtual void                        Slot12() = 0;
			virtual void                        Slot13() = 0;
			virtual void                        Slot14() = 0;
			virtual void                        Slot15() = 0;
			virtual void                        Clear(std::uint32_t a_item, std::int32_t a_texture) = 0;  // 16: all layers of that texture
		};

		// What a shape by its name is drawn with, in place of what its file says.
		constexpr auto          OVERRIDE_NAME = "Override";
		constexpr std::uint32_t OVERRIDE_VERSION = 2;
		class Overrides : public Plugin
		{
		public:
			class Reader
			{
			public:
				virtual void Int(std::int32_t) {}
				virtual void Float(float) {}
				virtual void String(const char*) {}
				virtual void Bool(bool) {}
				virtual void Set(const RE::BGSTextureSet*) {}
			};
			class Value
			{
			public:
				virtual std::int32_t        Type() = 0;  // 1 int, 2 float, 3 string
				virtual std::int32_t        Int() { return 0; }
				virtual float               Float() { return 0.0f; }
				virtual const char*         String() { return nullptr; }
				virtual bool                Bool() { return false; }
				virtual RE::BGSTextureSet*  Set() { return nullptr; }
			};

			virtual void Slot3() = 0;
			virtual void Slot4() = 0;
			virtual void Slot5() = 0;
			virtual void Slot6() = 0;
			virtual void Slot7() = 0;
			virtual void Slot8() = 0;
			virtual void Slot9() = 0;
			virtual void Slot10() = 0;
			virtual void Slot11() = 0;
			virtual void Slot12() = 0;
			virtual void Slot13() = 0;
			virtual void Slot14() = 0;
			virtual void Slot15() = 0;
			virtual void Slot16() = 0;
			virtual void Slot17() = 0;
			virtual void AddOnNode(RE::TESObjectREFR* a_ref, bool a_female, const char* a_node, std::uint16_t a_key, std::uint8_t a_index, Value& a_value) = 0;    // 18
			virtual bool GetOnNode(RE::TESObjectREFR* a_ref, bool a_female, const char* a_node, std::uint16_t a_key, std::uint8_t a_index, Reader& a_reader) = 0;  // 19
			virtual void Slot20() = 0;
			virtual void ApplyNodes(RE::TESObjectREFR* a_ref, bool a_now) = 0;  // 21
			virtual void Slot22() = 0;
			virtual void Slot23() = 0;
			virtual void Slot24() = 0;
			virtual void Slot25() = 0;
			virtual void RemoveNodes(RE::TESObjectREFR* a_ref) = 0;  // 26: every node's of that actor
			virtual void Slot27() = 0;
			virtual void Slot28() = 0;
			virtual void AddOnSkin(RE::TESObjectREFR* a_ref, bool a_female, bool a_first, std::uint32_t a_slots, std::uint16_t a_key, std::uint8_t a_index, Value& a_value) = 0;    // 29
			virtual bool GetOnSkin(RE::TESObjectREFR* a_ref, bool a_female, bool a_first, std::uint32_t a_slots, std::uint16_t a_key, std::uint8_t a_index, Reader& a_reader) = 0;  // 30
			virtual void Slot31() = 0;
			virtual void ApplySkins(RE::TESObjectREFR* a_ref, bool a_now) = 0;  // 32
			virtual void Slot33() = 0;
			virtual void Slot34() = 0;
			virtual void Slot35() = 0;
			virtual void Slot36() = 0;
			virtual void RemoveSkins(RE::TESObjectREFR* a_ref) = 0;  // 37: all of that actor
		};

		// What an override is of.
		enum Key : std::uint16_t
		{
			kGlow = 0,
			kGlowStrength = 1,
			kGloss = 2,
			kSpecular = 3,
			kSoft = 4,
			kRim = 5,
			kSet = 6,  // a texture set of the game's data, all its textures at once
			kTint = 7,
			kAlpha = 8,
			kTexture = 9,  // of the index given; every other key's index is ANY
		};
		constexpr std::uint8_t ANY = 0xFF;

		// What every slot is drawn with until a picture is chosen.
		constexpr std::string_view EMPTY_PICTURE = "\\default.dds";

		constexpr auto OUR_KEY = "SkyrimCoop";

		std::string   answered = "none";  // what Connect found, for the log and the developer channel
		Body*         body = nullptr;
		Overlays*     overlays = nullptr;   // both or neither
		Overrides*    overrides = nullptr;
		Bones*        bones = nullptr;
		Dyes*         dyes = nullptr;
		std::uint64_t shown = 0;
		std::uint64_t heldBack = 0;  // of stand-ins, over all saves
		bool          saving = false;  // taken back for a save, not given again yet

		// What each stand-in was given, by its reference.
		struct Given
		{
			RE::ActorHandle               actor;
			std::optional<std::vector<ModLooks::Slider>>  sliders;
			std::optional<std::vector<ModLooks::Overlay>> overlays;
			PictureRules::Pictures                        pictures;
			std::optional<std::vector<ModLooks::Bone>>    bones;
			std::optional<std::vector<ModLooks::Skin>>    skins;
			// The items dyed now, and what RaceMenu knows each by: its number, and the game's id of the item with its owner.
			struct Dyed
			{
				ModLooks::Dye dye;
				RE::FormID    item = 0;
				std::uint32_t number = 0;
				RE::FormID    owner = 0;
				std::uint16_t id = 0;
			};
			std::vector<ModLooks::Dye> dyes;
			std::vector<Dyed>          dyed;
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

		[[nodiscard]] bool Female(RE::Actor* a_actor)
		{
			const auto base = a_actor->GetActorBase();
			return base && base->IsFemale();
		}

		struct Got : Overrides::Reader
		{
			void Int(std::int32_t a_value) override { number = a_value; }
			void Float(float a_value) override { real = a_value; }
			void String(const char* a_value) override { text = a_value ? a_value : ""; }
			void Set(const RE::BGSTextureSet* a_value) override { set = a_value; }
			std::optional<std::int32_t> number;
			std::optional<float>        real;
			std::string                 text;
			const RE::BGSTextureSet*    set = nullptr;
		};

		struct Put : Overrides::Value
		{
			explicit Put(std::uint32_t a_value) : type(1), number(static_cast<std::int32_t>(a_value)) {}
			explicit Put(float a_value) : type(2), real(a_value) {}
			explicit Put(const std::string& a_value) : type(3), text(a_value.c_str()) {}
			std::int32_t Type() override { return type; }
			std::int32_t Int() override { return number; }
			float        Float() override { return real; }
			const char*  String() override { return text; }
			std::int32_t type;
			std::int32_t number = 0;
			float        real = 0.0f;
			const char*  text = nullptr;
		};

		// The shape's name of a place's slot, by RaceMenu's own pattern; empty, and said once, for one this mod cannot read.
		std::string NodeOf(std::uint8_t a_place, bool a_magic, std::uint32_t a_slot)
		{
			const auto  format = overlays->Format(a_magic ? 1 : 0, a_place);
			auto        name = ModLooks::OverlayShape(format ? format : "", a_slot);
			static bool said = false;
			if (name.empty() && !std::exchange(said, true)) {
				logs::warn("RaceMenu: its name for a picture on the skin, \"{}\" (place {}, slot {}), is not one this mod can read; such pictures are left out",
					format ? format : "", a_place, a_slot);
			}
			return name;
		}

		[[nodiscard]] bool HasTexture(const std::string& a_path)
		{
			RE::BSResourceNiBinaryStream stream{ "textures\\" + a_path };
			return stream.good();
		}

		// What is set of a shape, from what a_get(key, index) finds of it.
		template <class Get>
		void TakeDrawn(ModLooks::Drawn& a_into, const Get& a_get)
		{
			using D = ModLooks::Drawn;
			const auto colour = [&](Key a_key, std::uint32_t& a_value, std::uint8_t a_bit) {
				if (const auto got = a_get(a_key, ANY); got.number) {
					a_value = static_cast<std::uint32_t>(*got.number);
					a_into.has |= a_bit;
				}
			};
			const auto number = [&](Key a_key, float& a_value, std::uint8_t a_bit, float a_most) {
				if (const auto got = a_get(a_key, ANY); got.real && std::isfinite(*got.real)) {
					a_value = std::clamp(*got.real, 0.0f, a_most);
					a_into.has |= a_bit;
				}
			};
			colour(kGlow, a_into.glow, D::kGlow);
			number(kGlowStrength, a_into.glowStrength, D::kGlowStrength, ModLooks::MAX_DRAWN_VALUE);
			number(kGloss, a_into.gloss, D::kGloss, ModLooks::MAX_DRAWN_VALUE);
			number(kSpecular, a_into.specular, D::kSpecular, ModLooks::MAX_DRAWN_VALUE);
			colour(kTint, a_into.tint, D::kTint);
			number(kAlpha, a_into.alpha, D::kAlpha, 1.0f);
			number(kSoft, a_into.soft, D::kSoft, ModLooks::MAX_DRAWN_VALUE);
			number(kRim, a_into.rim, D::kRim, ModLooks::MAX_DRAWN_VALUE);
			const auto set = a_get(kSet, ANY).set;
			for (std::uint8_t index = 0; index < ModLooks::DRAWN_TEXTURES; ++index) {
				auto path = FaceRules::TexturePath(a_get(kTexture, index).text);
				if (path.empty() && set && index < std::size(set->textures)) {
					path = FaceRules::TexturePath(set->textures[index].textureName.c_str());
				}
				if (Protocol::TexturePathOk(path)) {
					a_into.textures.push_back({ index, std::move(path) });
				}
			}
		}

		// The same given with a_put(key, index, value), without the textures that are not here.
		template <class To>
		void PutDrawn(const ModLooks::Drawn& a_drawn, const To& a_put)
		{
			using D = ModLooks::Drawn;
			const auto one = [&](std::uint8_t a_bit, Key a_key, auto a_value) {
				if (a_drawn.has & a_bit) {
					a_put(a_key, ANY, Put{ a_value });
				}
			};
			for (const auto& texture : a_drawn.textures) {
				if (HasTexture(texture.path)) {
					a_put(kTexture, texture.index, Put{ texture.path });
				}
			}
			one(D::kGlow, kGlow, a_drawn.glow);
			one(D::kGlowStrength, kGlowStrength, a_drawn.glowStrength);
			one(D::kGloss, kGloss, a_drawn.gloss);
			one(D::kSpecular, kSpecular, a_drawn.specular);
			one(D::kTint, kTint, a_drawn.tint);
			one(D::kAlpha, kAlpha, a_drawn.alpha);
			one(D::kSoft, kSoft, a_drawn.soft);
			one(D::kRim, kRim, a_drawn.rim);
		}

		// The sets of slots an actor's skin may be kept by: RaceMenu lists none, so these are asked for one by one. A piece's skin
		// is found by the slots that the piece and its part both have; scripts name mostly a single slot.
		std::vector<std::uint32_t> SkinSlots(RE::Actor* a_actor)
		{
			std::vector<std::uint32_t> slots;
			for (std::uint32_t slot = 0; slot < 32; ++slot) {
				slots.push_back(1u << slot);
			}
			if (const auto& biped = a_actor->GetBiped(false)) {
				for (const auto& object : biped->objects) {
					const auto armour = object.item ? object.item->As<RE::TESObjectARMO>() : nullptr;
					if (armour && object.addon) {
						slots.push_back(armour->GetSlotMask().underlying() & object.addon->GetSlotMask().underlying());
					}
				}
			}
			std::ranges::sort(slots);
			const auto twice = std::ranges::unique(slots);
			slots.erase(twice.begin(), twice.end());
			std::erase(slots, 0u);
			return slots;
		}

		void Give(RE::Actor* a_actor, const std::vector<ModLooks::Skin>& a_skins)
		{
			const bool female = Female(a_actor);
			overrides->RemoveSkins(a_actor);
			for (const auto& skin : a_skins) {
				PutDrawn(skin, [&](Key a_key, std::uint8_t a_index, Put a_value) { overrides->AddOnSkin(a_actor, female, false, skin.slots, a_key, a_index, a_value); });
			}
		}

		// After its pictures were laid: what they are drawn with, on those shapes already there. RaceMenu makes every slot's shape anew,
		// each from its file, on this thread: the log says how long that took. That a shape came of it, it doesn't tell.
		void Laid(RE::Actor* a_actor, std::chrono::steady_clock::time_point a_since)
		{
			const std::chrono::duration<double, std::milli> took = std::chrono::steady_clock::now() - a_since;
			overrides->ApplyNodes(a_actor, false);
			logs::info("RaceMenu: the shapes for the pictures of stand-in {:08X} asked for ({:.1f} ms)", a_actor->GetFormID(), took.count());
		}

		// What the pictures are drawn with, and the shapes made for them, or noted to be made once its 3D is there. How many are here.
		std::size_t Give(RE::Actor* a_actor, const std::vector<ModLooks::Overlay>& a_overlays, PictureRules::Pictures& a_pictures)
		{
			const bool female = Female(a_actor);
			overrides->RemoveNodes(a_actor);
			std::size_t on = 0;
			for (const auto& overlay : a_overlays) {
				const auto node = overlay.slot < overlays->Count(overlay.magic ? 1 : 0, overlay.place) ? NodeOf(overlay.place, overlay.magic, overlay.slot) : std::string{};
				if (node.empty() || !HasTexture(overlay.textures.front().path)) {
					continue;
				}
				PutDrawn(overlay, [&](Key a_key, std::uint8_t a_index, Put a_value) { overrides->AddOnNode(a_actor, female, node.c_str(), a_key, a_index, a_value); });
				++on;
			}
			const auto since = std::chrono::steady_clock::now();
			if (on > 0 && a_pictures.Lay(*overlays, a_actor, a_actor->Is3DLoaded())) {  // built with what was put above, now and with every body it puts on
				Laid(a_actor, since);
			}
			return on;
		}

		std::vector<ModLooks::Bone> ReadAllBones(RE::Actor* a_actor)
		{
			// Every change whole by its bone and maker: they come one thing at a time, and more than once.
			struct Seen : Bones::Visitor
			{
				ModLooks::Bone& Of(const char* a_node, const char* a_maker, ModLooks::Bone::Has a_has)
				{
					const std::string node = a_node ? a_node : "";
					const std::string maker = a_maker ? a_maker : "";
					auto&             bone = all[{ node, maker }];
					bone.node = node;
					bone.maker = maker;
					bone.has |= a_has;
					return bone;
				}
				bool Place(const char* a_node, const char* a_maker, Bones::Three& a_place) override
				{
					std::ranges::copy(a_place.v, Of(a_node, a_maker, ModLooks::Bone::kPlace).place.begin());
					return false;
				}
				bool Turn(const char* a_node, const char* a_maker, Bones::Three& a_turn) override
				{
					std::ranges::copy(a_turn.v, Of(a_node, a_maker, ModLooks::Bone::kTurn).turn.begin());
					return false;
				}
				bool Size(const char* a_node, const char* a_maker, float a_size) override
				{
					Of(a_node, a_maker, ModLooks::Bone::kSize).size = a_size;
					return false;
				}
				bool SizeMode(const char* a_node, const char* a_maker, std::uint32_t a_mode) override
				{
					Of(a_node, a_maker, ModLooks::Bone::kSizeMode).sizeMode = static_cast<std::uint8_t>((std::min)(a_mode, 0xFFu));
					return false;
				}
				std::map<std::pair<std::string, std::string>, ModLooks::Bone> all;
			} seen;
			bones->Visit(a_actor, false, Female(a_actor), seen);
			std::vector<ModLooks::Bone> read;
			for (auto& [by, bone] : seen.all) {
				read.push_back(std::move(bone));
			}
			return read;
		}

		void Remove(RE::Actor* a_actor, const std::vector<ModLooks::Bone>& a_bones)
		{
			const bool female = Female(a_actor);
			for (const auto& bone : a_bones) {
				(void)bones->Remove(a_actor, false, female, bone.node.c_str(), bone.maker.c_str());
			}
		}

		void Give(RE::Actor* a_actor, const std::vector<ModLooks::Bone>& a_bones)
		{
			const bool female = Female(a_actor);
			const auto three = [](const std::array<float, 3>& a_values) { return Bones::Three{ { a_values[0], a_values[1], a_values[2] } }; };
			for (const auto& bone : a_bones) {
				const auto node = bone.node.c_str();
				const auto maker = bone.maker.c_str();
				if (bone.has & ModLooks::Bone::kPlace) {
					auto place = three(bone.place);
					bones->AddPlace(a_actor, false, female, node, maker, place);
				}
				if (bone.has & ModLooks::Bone::kTurn) {
					auto turn = three(bone.turn);
					bones->AddTurn(a_actor, false, female, node, maker, turn);
				}
				if (bone.has & ModLooks::Bone::kSize) {
					bones->AddSize(a_actor, false, female, node, maker, bone.size);
				}
				if (bone.has & ModLooks::Bone::kSizeMode) {
					bones->AddSizeMode(a_actor, false, female, node, maker, bone.sizeMode);
				}
			}
		}

		// Every worn piece of armour, with the data that is this one's.
		template <class Each>
		void ForWorn(RE::Actor* a_actor, const Each& a_each)
		{
			const auto changes = a_actor->GetInventoryChanges();
			if (!changes || !changes->entryList) {
				return;
			}
			for (const auto entry : *changes->entryList) {
				const auto armour = entry && entry->object ? entry->object->As<RE::TESObjectARMO>() : nullptr;
				if (!armour || !entry->extraLists) {
					continue;
				}
				for (const auto extra : *entry->extraLists) {
					if (extra && (extra->HasType(RE::ExtraDataType::kWorn) || extra->HasType(RE::ExtraDataType::kWornLeft))) {
						a_each(*armour, *extra);
					}
				}
			}
		}

		// ModLooks::PieceOf; 0 for one made in this game, which no other has.
		std::uint64_t PieceOf(const RE::TESObjectARMO& a_armour)
		{
			const auto file = a_armour.IsDynamicForm() ? nullptr : a_armour.GetFile(0);
			return file ? ModLooks::PieceOf(file->GetFilename(), a_armour.GetLocalFormID()) : 0;
		}

		// RaceMenu keeps an entry for every item it was asked to dye, saves it, and drops it when the game says that the item's
		// id is no more (its sink of that event, skee64 +10CF50). It has no call to drop one, so the same is said here, as the
		// game says it: TESUniqueIDChangeEvent, 1.5.97 +1ECC60 (ID 15907, AE 16147).
		void Undye(const Given::Dyed& a_dyed)
		{
			if (a_dyed.id == 0) {
				return;
			}
			const RE::TESUniqueIDChangeEvent gone{ .oldBaseID = a_dyed.owner, .newBaseID = 0, .objectID = a_dyed.item, .oldUniqueID = a_dyed.id, .newUniqueID = 0 };
			if (const auto events = RE::ScriptEventSourceHolder::GetSingleton()) {
				events->SendEvent(&gone);
			}
		}

		// a_given's dyes on what the actor wears now; whether anything changed.
		bool Dye(RE::Actor* a_actor, Given& a_given)
		{
			std::vector<Given::Dyed> now;
			bool                     changed = false;
			ForWorn(a_actor, [&](RE::TESObjectARMO& a_armour, RE::ExtraDataList& a_extra) {
				const auto piece = PieceOf(a_armour);
				const auto want = std::ranges::find(a_given.dyes, piece, &ModLooks::Dye::piece);
				if (piece == 0 || want == a_given.dyes.end()) {
					return;
				}
				Dyes::Which which;
				which.form = &a_armour;
				which.extra = &a_extra;
				auto       number = dyes->Number(a_actor, which, false);
				const auto had = std::ranges::find_if(a_given.dyed, [&](const Given::Dyed& a_dyed) { return a_dyed.number == number && a_dyed.item == a_armour.GetFormID(); });
				if (number != 0 && had != a_given.dyed.end() && had->dye == *want) {
					now.push_back(std::move(*had));
					a_given.dyed.erase(had);
					return;
				}
				if (number == 0) {
					number = dyes->Number(a_actor, which, true);
				}
				if (number == 0) {
					return;
				}
				for (std::int32_t texture = 0; texture < ModLooks::DYE_TEXTURES; ++texture) {
					dyes->Clear(number, texture);
				}
				for (const auto& layer : want->layers) {
					if (layer.colour != 0) {
						dyes->SetColour(number, layer.texture, layer.layer, layer.colour);
					}
					if (layer.type != 0) {
						dyes->SetType(number, layer.texture, layer.layer, layer.type);
					}
					if (!layer.blend.empty()) {
						dyes->SetBlend(number, layer.texture, layer.layer, layer.blend.c_str());
					}
					if (!layer.path.empty() && HasTexture(layer.path)) {
						dyes->SetTexture(number, layer.texture, layer.layer, ("textures\\" + layer.path).c_str());
					}
				}
				const auto unique = a_extra.GetByType<RE::ExtraUniqueID>();
				now.push_back({ .dye = *want, .item = a_armour.GetFormID(), .number = number, .owner = unique ? unique->baseID : 0, .id = unique ? unique->uniqueID : std::uint16_t{ 0 } });
				std::erase_if(a_given.dyed, [&](const Given::Dyed& a_dyed) { return a_dyed.number == number; });
				changed = true;
			});
			for (const auto& gone : a_given.dyed) {
				Undye(gone);
				changed = true;
			}
			a_given.dyed = std::move(now);
			return changed;
		}

		// All of a stand-in's, back from RaceMenu.
		void TakeBack(RE::Actor* a_actor, Given& a_given)
		{
			if (a_given.sliders) {
				body->ClearAll(a_actor);
			}
			if (a_given.overlays) {
				overrides->RemoveNodes(a_actor);
				a_given.pictures.TakeOff(*overlays, a_actor, a_actor->Is3DLoaded());
			}
			if (a_given.skins) {
				overrides->RemoveSkins(a_actor);
			}
			for (const auto& dyed : std::exchange(a_given.dyed, {})) {
				Undye(dyed);
			}
			if (a_given.bones) {
				Remove(a_actor, *a_given.bones);
			}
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
		answered.clear();
		const auto find = [&]<class T>(T*& a_into, const char* a_name, std::uint32_t a_known) {
			const auto found = ask.interfaces->Find(a_name);
			const auto version = found ? found->Version() : 0;
			if (version == a_known) {
				a_into = static_cast<T*>(found);
			}
			answered += std::format("{}{}:{}{}", answered.empty() ? "" : ",", a_name, version, a_into ? "" : "(not used)");
		};
		find(body, BODY_NAME, BODY_VERSION);
		find(overlays, OVERLAY_NAME, OVERLAY_VERSION);
		find(overrides, OVERRIDE_NAME, OVERRIDE_VERSION);
		find(bones, BONES_NAME, BONES_VERSION);
		find(dyes, DYES_NAME, DYES_VERSION);
		if (!overlays || !overrides) {
			overlays = nullptr;
			overrides = nullptr;
		}
		logs::info("RaceMenu: here, its interfaces {} (a version this mod does not know is not used)", answered);
	}

	bool Here()
	{
		return body || overlays || bones || dyes;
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
		auto& mine = given[a_actor->GetFormID()];
		mine.actor = a_actor->GetHandle();
		mine.sliders = a_sliders;
		++shown;
		if (a_actor->Is3DLoaded()) {
			body->Rebuild(a_actor, false);
		}
		return true;
	}

	bool SlidersHold(RE::Actor* a_actor)
	{
		const auto it = a_actor ? given.find(a_actor->GetFormID()) : given.end();
		if (!body || saving || it == given.end() || !it->second.sliders) {
			return true;
		}
		std::size_t left = 0;
		return ModLooks::SameBody(ModLooks::Sendable(Read(a_actor), left), *it->second.sliders);
	}

	std::optional<std::vector<ModLooks::Overlay>> ReadOverlays(RE::Actor* a_actor, std::size_t& a_left)
	{
		a_left = 0;
		if (!overlays || !a_actor) {
			return std::nullopt;
		}
		const bool                     female = Female(a_actor);
		std::vector<ModLooks::Overlay> read;
		for (std::uint8_t place = 0; place < ModLooks::OVERLAY_PLACES; ++place) {
			for (const bool magic : { false, true }) {
				const auto count = (std::min)(overlays->Count(magic ? 1 : 0, place), 256u);
				for (std::uint32_t slot = 0; slot < count; ++slot) {
					const auto node = NodeOf(place, magic, slot);
					const auto get = [&](Key a_key, std::uint8_t a_index) {
						Got got;
						if (!overrides->GetOnNode(a_actor, female, node.c_str(), a_key, a_index, got)) {
							got = {};
						}
						return got;
					};
					if (node.empty()) {
						continue;
					}
					ModLooks::Overlay overlay;
					overlay.place = place;
					overlay.slot = static_cast<std::uint8_t>(slot);
					overlay.magic = magic;
					TakeDrawn(overlay, get);
					if (overlay.textures.empty() || overlay.textures.front().index != 0 || overlay.textures.front().path.ends_with(EMPTY_PICTURE) ||
						((overlay.has & ModLooks::Drawn::kAlpha) && overlay.alpha == 0.0f)) {
						continue;  // none there, or not to be seen
					}
					if (ModLooks::OverlayOk(overlay)) {
						read.push_back(std::move(overlay));
					} else {
						++a_left;
					}
				}
			}
		}
		std::ranges::sort(read, {}, [](const ModLooks::Overlay& a_overlay) { return ModLooks::PlaceOf(a_overlay); });
		return read;
	}

	std::optional<std::size_t> ShowOverlays(RE::Actor* a_actor, const std::vector<ModLooks::Overlay>& a_overlays)
	{
		if (!overlays || !a_actor || a_actor->IsPlayerRef()) {
			return std::nullopt;
		}
		auto&      mine = given[a_actor->GetFormID()];
		const bool had = mine.overlays && !mine.overlays->empty();
		const auto on = Give(a_actor, a_overlays, mine.pictures);
		if (on == 0 && had) {
			mine.pictures.TakeOff(*overlays, a_actor, a_actor->Is3DLoaded());
		}
		if (mine.pictures.Waits()) {
			logs::info("RaceMenu: the pictures of stand-in {:08X} wait for its 3D", a_actor->GetFormID());
		}
		mine.actor = a_actor->GetHandle();
		mine.overlays = a_overlays;
		return on;
	}

	std::optional<std::vector<ModLooks::Skin>> ReadSkins(RE::Actor* a_actor, std::size_t& a_left)
	{
		a_left = 0;
		if (!overrides || !a_actor) {
			return std::nullopt;
		}
		const bool                  female = Female(a_actor);
		std::vector<ModLooks::Skin> read;
		for (const auto slots : SkinSlots(a_actor)) {
			ModLooks::Skin skin;
			skin.slots = slots;
			TakeDrawn(skin, [&](Key a_key, std::uint8_t a_index) {
				Got got;
				if (!overrides->GetOnSkin(a_actor, female, false, slots, a_key, a_index, got)) {
					got = {};
				}
				return got;
			});
			if (skin.has == 0 && skin.textures.empty()) {
				continue;
			}
			if (ModLooks::SkinOk(skin)) {
				read.push_back(std::move(skin));
			} else {
				++a_left;
			}
		}
		return read;
	}

	std::optional<bool> ShowSkins(RE::Actor* a_actor, const std::vector<ModLooks::Skin>& a_skins)
	{
		if (!overrides || !a_actor || a_actor->IsPlayerRef()) {
			return std::nullopt;
		}
		auto&      mine = given[a_actor->GetFormID()];
		const bool less = mine.skins && !mine.skins->empty() && *mine.skins != a_skins;
		Give(a_actor, a_skins);
		mine.actor = a_actor->GetHandle();
		mine.skins = a_skins;
		if (!less && !a_skins.empty() && a_actor->Is3DLoaded()) {
			overrides->ApplySkins(a_actor, false);
		}
		return less;
	}

	std::optional<std::vector<ModLooks::Dye>> ReadDyes(RE::Actor* a_actor, std::size_t& a_left)
	{
		a_left = 0;
		if (!dyes || !a_actor) {
			return std::nullopt;
		}
		struct Said : Dyes::Reader
		{
			void Text(const char* a_text) override { text = a_text ? a_text : ""; }
			std::string text;
		};
		std::vector<ModLooks::Dye> read;
		ForWorn(a_actor, [&](RE::TESObjectARMO& a_armour, RE::ExtraDataList& a_extra) {
			Dyes::Which which;
			which.form = &a_armour;
			which.extra = &a_extra;
			const auto number = dyes->Number(a_actor, which, false);
			if (number == 0) {
				return;  // never dyed, as nearly all
			}
			ModLooks::Dye dye{ .piece = PieceOf(a_armour) };
			for (std::uint8_t texture = 0; texture < ModLooks::DYE_TEXTURES; ++texture) {
				for (std::uint8_t at = 0; at < ModLooks::DYE_LAYERS; ++at) {
					ModLooks::Dye::Layer layer{ .texture = texture, .layer = at, .colour = dyes->Colour(number, texture, at), .type = dyes->Type(number, texture, at) };
					Said                 got;
					if (dyes->Blend(number, texture, at, got)) {
						layer.blend = std::exchange(got.text, {});
					}
					if (dyes->Texture(number, texture, at, got)) {
						layer.path = FaceRules::TexturePath(got.text);
					}
					if (ModLooks::LayerOk(layer)) {
						dye.layers.push_back(std::move(layer));
					} else if (layer.colour != 0 || layer.type != 0 || !layer.blend.empty() || !layer.path.empty()) {
						++a_left;
					}
				}
			}
			if (dye.piece != 0 && !dye.layers.empty()) {
				read.push_back(std::move(dye));
			}
		});
		std::ranges::sort(read, {}, &ModLooks::Dye::piece);
		const auto twice = std::ranges::unique(read, {}, &ModLooks::Dye::piece);
		read.erase(twice.begin(), twice.end());
		if (read.size() > ModLooks::MAX_DYES) {
			read.resize(ModLooks::MAX_DYES);
		}
		return read;
	}

	bool ShowDyes(RE::Actor* a_actor, const std::vector<ModLooks::Dye>& a_dyes)
	{
		if (!dyes || !a_actor || a_actor->IsPlayerRef()) {
			return false;
		}
		const auto had = given.find(a_actor->GetFormID());
		if (a_dyes.empty() && (had == given.end() || had->second.dyed.empty())) {
			return false;
		}
		auto& mine = given[a_actor->GetFormID()];
		mine.actor = a_actor->GetHandle();
		mine.dyes = a_dyes;
		return Dye(a_actor, mine);
	}

	void Reshape(RE::Actor* a_actor)
	{
		if (body && a_actor) {
			body->Rebuild(a_actor, false);
		}
	}

	std::optional<std::vector<ModLooks::Bone>> ReadBones(RE::Actor* a_actor)
	{
		return bones && a_actor ? std::optional{ ReadAllBones(a_actor) } : std::nullopt;
	}

	bool ShowBones(RE::Actor* a_actor, const std::vector<ModLooks::Bone>& a_bones)
	{
		if (!bones || !a_actor || a_actor->IsPlayerRef()) {
			return false;
		}
		auto& mine = given[a_actor->GetFormID()];
		if (mine.bones) {
			Remove(a_actor, *mine.bones);
		}
		Give(a_actor, a_bones);
		mine.actor = a_actor->GetHandle();
		mine.bones = a_bones;
		if (a_actor->Is3DLoaded()) {
			bones->Apply(a_actor);
		}
		return true;
	}

	void Forget(RE::Actor* a_actor)
	{
		if (!a_actor || a_actor->IsPlayerRef()) {
			return;
		}
		if (const auto it = given.find(a_actor->GetFormID()); it != given.end()) {
			TakeBack(a_actor, it->second);
			given.erase(it);
		}
		// And what is left with it, a bone's bare name or what another mod or its armour set. RaceMenu 0.5.0.0 crashes as the
		// process ends (skee64+2EF0BA) when it still keeps a name for any actor: its table of names goes before those lists.
		if (body) {
			body->ClearAll(a_actor);
		}
		if (overrides) {
			overrides->RemoveNodes(a_actor);
			overrides->RemoveSkins(a_actor);
		}
		if (bones) {
			bones->RemoveAll(a_actor);
		}
	}

	void AtQuit(std::span<const std::pair<std::uint32_t, RE::NiPointer<RE::Actor>>> a_standIns)
	{
		if (!Here()) {
			return;
		}
		const auto held = [&] {
			std::size_t count = 0;
			for (const auto& [player, actor] : a_standIns) {
				std::size_t left = 0;
				const auto  pictures = ReadOverlays(actor.get(), left);
				count += (body ? Read(actor.get()).size() : 0) + (pictures ? pictures->size() : 0) + left + (bones ? ReadAllBones(actor.get()).size() : 0);
			}
			return count;
		};
		const auto before = held();
		for (const auto& [player, actor] : a_standIns) {
			Forget(actor.get());
		}
		logs::info("Quit: RaceMenu kept {} looks of {} stand-ins, {} after they were taken back", before, a_standIns.size(), held());
	}

	bool HasPictures(RE::Actor* a_actor)
	{
		return overlays && a_actor && overlays->Has(a_actor);
	}

	void BeforeSave()
	{
		if (given.empty()) {
			return;
		}
		std::size_t left = 0;
		std::size_t without3D = 0;
		std::erase_if(given, [&](auto& a_given) {
			const auto actor = a_given.second.actor.get();
			if (!actor || actor->GetFormID() != a_given.first) {
				return true;
			}
			TakeBack(actor.get(), a_given.second);
			without3D += actor->Is3DLoaded() ? 0 : 1;
			left += (body ? Read(actor.get()).size() : 0) + (HasPictures(actor.get()) ? 1 : 0);
			std::size_t unsendable = 0;
			if (const auto still = ReadOverlays(actor.get(), unsendable)) {
				left += still->size() + unsendable;
			}
			if (const auto still = ReadDyes(actor.get(), unsendable)) {
				left += still->size() + unsendable;
			}
			if (const auto still = ReadSkins(actor.get(), unsendable)) {
				left += still->size() + unsendable;
			}
			if (const auto still = ReadBones(actor.get())) {
				left += std::ranges::count_if(*still, [](const ModLooks::Bone& a_bone) { return !ModLooks::SameText(a_bone.maker, ModLooks::ARMOUR_MAKER); });
			}
			++heldBack;
			return false;
		});
		saving = true;
		logs::info("RaceMenu: {} stand-ins' looks taken back for the save ({} left with it), {} of them without their 3D", given.size(), left, without3D);
	}

	void AfterSave()
	{
		if (!std::exchange(saving, false)) {
			return;
		}
		for (auto& [id, had] : given) {
			if (const auto actor = had.actor.get(); actor && actor->GetFormID() == id) {
				if (had.sliders) {
					Give(actor.get(), *had.sliders);  // its body is still drawn with them: not built again
				}
				if (had.overlays) {
					(void)Give(actor.get(), *had.overlays, had.pictures);
				}
				if (had.skins) {
					Give(actor.get(), *had.skins);
				}
				if (!had.dyes.empty()) {
					(void)Dye(actor.get(), had);  // still drawn with them
				}
				if (had.bones) {
					Give(actor.get(), *had.bones);  // its bones are as they were: RaceMenu only forgot why
				}
			}
		}
	}

	void Tend()
	{
		if (saving || !overlays) {
			return;
		}
		for (auto& [id, had] : given) {
			if (!had.pictures.Waits()) {
				continue;
			}
			const auto actor = had.actor.get();
			const auto since = std::chrono::steady_clock::now();
			if (actor && actor->GetFormID() == id && had.pictures.Tend(*overlays, actor.get(), actor->Is3DLoaded())) {
				logs::info("RaceMenu: the pictures of stand-in {:08X} waited for its 3D, which is there now", id);
				Laid(actor.get(), since);
			}
		}
	}

	void ForgetAll()
	{
		given.clear();
		saving = false;
	}

	std::string TryOnOurs(std::span<const std::string_view> a_words)
	{
		constexpr auto MAKER = "SkyrimCoopTry";
		const auto     player = RE::PlayerCharacter::GetSingleton();
		const bool     female = Female(player);
		const auto     what = a_words.front();
		const auto     count = a_words.size();
		const auto     word = [&](std::size_t a_at) { return std::string{ a_words[a_at] }; };
		bool           read = true;
		const auto     whole = [&]<class T>(std::size_t a_at, T a_into, int a_base) {
			const auto text = a_words[a_at];
			const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), a_into, a_base);
			read = read && error == std::errc{} && end == text.data() + text.size();
			return a_into;
		};
		const auto real = [&](std::size_t a_at) {
			float      value = 0.0f;
			const auto text = a_words[a_at];
			const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
			read = read && error == std::errc{} && end == text.data() + text.size() && std::isfinite(value);
			return value;
		};
		if (what == "slider" && count == 3 && body) {
			const auto value = real(2);
			if (read) {
				body->Set(player, word(1).c_str(), MAKER, value);
				body->Rebuild(player, false);
				return std::format("slider={} value={:.3f}", a_words[1], body->Value(player, word(1).c_str()));
			}
		} else if (what == "overlay" && count == 6 && overlays) {
			const auto place = whole(1, std::uint8_t{}, 10);
			const auto slot = whole(2, std::uint32_t{}, 10);
			const auto tint = whole(4, std::uint32_t{}, 16);
			const auto alpha = real(5);
			if (read && place < ModLooks::OVERLAY_PLACES && slot < overlays->Count(0, place)) {
				const auto path = word(3);
				if (!HasTexture(path)) {
					return "error: no such texture";
				}
				const auto node = NodeOf(place, false, slot);
				if (node.empty()) {
					return "error: no name for that picture's shape";
				}
				const auto put = [&](Key a_key, std::uint8_t a_index, Put a_value) { overrides->AddOnNode(player, female, node.c_str(), a_key, a_index, a_value); };
				put(kTexture, 0, Put{ path });
				put(kTint, ANY, Put{ tint });
				put(kAlpha, ANY, Put{ alpha });
				put(kGlow, ANY, Put{ tint });
				put(kGlowStrength, ANY, Put{ 0.5f });
				overlays->Add(player, true);
				overrides->ApplyNodes(player, false);
				return std::format("overlay={}", node);
			}
		} else if (what == "skin" && count == 4 && overrides) {
			const auto slots = whole(1, std::uint32_t{}, 16);
			const auto path = word(2);
			const auto tint = a_words[3] == "-" ? 0u : whole(3, std::uint32_t{}, 16);
			if (read && slots != 0) {
				if (path != "-") {
					if (!HasTexture(path)) {
						return "error: no such texture";
					}
					Put value{ path };
					overrides->AddOnSkin(player, female, false, slots, kTexture, 0, value);
				}
				if (a_words[3] != "-") {
					Put value{ tint };
					overrides->AddOnSkin(player, female, false, slots, kTint, ANY, value);
				}
				overrides->ApplySkins(player, false);
				return std::format("skin={:08X}", slots);
			}
		} else if (what == "bone" && count >= 3 && bones) {
			std::string node = word(1);  // a bone's name has blanks in it
			for (std::size_t i = 2; i + 1 < count; ++i) {
				node += " " + word(i);
			}
			const auto size = real(count - 1);
			if (read && size > 0.0f) {
				bones->AddSize(player, false, female, node.c_str(), MAKER, size);
				bones->Apply(player);
				return std::format("bone={} size={:.3f}", node, size);
			}
		} else if (what == "dye" && count == 4 && dyes) {
			const auto  slots = whole(1, std::uint32_t{}, 16);
			const auto  layer = whole(2, std::int32_t{}, 10);
			const auto  colour = whole(3, std::uint32_t{}, 16);
			std::size_t on = 0;
			if (read) {
				ForWorn(player, [&](RE::TESObjectARMO& a_armour, RE::ExtraDataList& a_extra) {
					Dyes::Which which;
					which.form = &a_armour;
					which.extra = &a_extra;
					if ((a_armour.GetSlotMask().underlying() & slots) != 0) {
						if (const auto number = dyes->Number(player, which, true)) {
							dyes->SetColour(number, 0, layer, colour);
							++on;
						}
					}
				});
				return std::format("dyed={}", on);
			}
		}
		return "error: usage: modlooks slider <name> <value> | overlay <place> <slot> <texture> <rgb> <alpha> | skin <slots> <texture or -> <rgb or -> | bone <node> <size> | dye <slots> <layer> <argb> | "
			   "head <share> | swell <share> | wear <plugin> | part <name> | compare | watch | watched (each wants RaceMenu's interface for it)";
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
			std::size_t left = 0;
			if (const auto read = ReadOverlays(a_actor, left)) {
				out += std::format(" overlays={}+{}", read->size(), left);
				for (std::size_t i = 0; i < read->size() && i < 8; ++i) {
					const auto& overlay = (*read)[i];
					out += std::format(" {}:{}={}", overlay.place, overlay.slot, overlay.textures.front().path);
				}
			}
			if (const auto read = ReadSkins(a_actor, left)) {
				out += std::format(" skins={}", read->size());
				for (std::size_t i = 0; i < read->size() && i < 8; ++i) {
					out += std::format(" {:08X}:{:02X}:{}", (*read)[i].slots, (*read)[i].has, (*read)[i].textures.empty() ? std::string{ "-" } : (*read)[i].textures.front().path);
				}
			}
			if (const auto read = ReadDyes(a_actor, left)) {
				out += std::format(" dyes={}", read->size());
				for (const auto& dye : *read) {
					out += std::format(" {:016X}:{}:{:08X}", dye.piece, dye.layers.size(), dye.layers.front().colour);
				}
			}
			if (const auto read = ReadBones(a_actor)) {
				out += std::format(" bones={}", read->size());
				for (std::size_t i = 0; i < read->size() && i < 8; ++i) {
					const auto& bone = (*read)[i];
					out += std::format(" [{}|{}]={:.3f},{:.3f},{:.3f}/{:.1f},{:.1f},{:.1f}/{:.3f}", bone.node, bone.maker, bone.place[0], bone.place[1], bone.place[2], bone.turn[0], bone.turn[1],
						bone.turn[2], bone.size);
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
