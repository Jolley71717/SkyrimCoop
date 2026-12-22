#include "game/Face.h"

#include "DevLine.h"
#include "FormIds.h"
#include "game/FaceHook.h"
#include "game/FaceRules.h"
#include "game/HeadShape.h"

#include <map>

namespace Face
{
	namespace
	{
		using Clock = std::chrono::steady_clock;

		FaceRules::CopyBook                                book;
		std::unordered_map<const RE::TESNPC*, RE::TESNPC*> presets;  // copy -> the preset it was made from (until a load)
		// Every copy this game run made, with the id it was given: what CountRuntimePresets does not count as a save's.
		std::vector<std::pair<const RE::TESNPC*, RE::FormID>> everMade;
		// The race our player last had a face node in (OurHead): our head is judged only in it.
		RE::FormID                 ourHeadRace = 0;
		constexpr std::string_view FACE_NODE = "BSFaceGenNiNodeSkinned";
		// Hair colours made for friends whose colour this game has no form of (a face editor's own colour, or a mod's):
		// one per colour, kept for the game run (made by the factory, never given a form id, so no load frees them).
		std::unordered_map<std::uint32_t, RE::BGSColorForm*> colors;
		constexpr std::size_t                                MAX_COLORS = 64;

		std::uint64_t refused = 0;    // copies the game did not make
		std::uint64_t rebuilds = 0;   // stand-ins' 3D built again for a head that did not come
		std::uint64_t repairs = 0;    // our own head asked back
		std::uint64_t tintsLeft = 0;  // friends' tint layers no mask of this game's race has (put on no copy)
		std::uint64_t paintsLeft = 0;  // friends' paints of a texture this game has not (not drawn)
		std::uint64_t ourTintsLeft = 0;  // our drawn layers of no race mask that could not be sent as paints either
		std::size_t   ourPaintCut = 0;   // of our layers that draw, those over the limit of what is sent
		std::uint64_t facesSent = 0;
		std::uint32_t sentHash = 0;
		std::uint64_t repairsRefused = 0;  // our head asked back while it could not be judged: not done
		bool          toldRefused = false;

		// What `faces nudge` changed on our player, to put back.
		struct Nudged
		{
			float              morph = 0.0f;
			bool               morphed = false;   // a slider moved (a character with no FaceData has none to move)
			RE::BGSColorForm*  hair = nullptr;
			bool               madeHead = false;  // the HeadRelatedData the nudge gave a character that had none
		};
		std::optional<Nudged> nudged;

		std::uint32_t IdOf(const RE::TESForm* a_form)
		{
			return a_form ? a_form->GetFormID() : 0;
		}

		std::uint32_t Pack(const RE::Color& a_color)
		{
			return Protocol::PackColor(a_color.red, a_color.green, a_color.blue, a_color.alpha);
		}

		RE::Color Unpack(std::uint32_t a_color)
		{
			RE::Color color;
			color.red = static_cast<std::uint8_t>(a_color & 0xFF);
			color.green = static_cast<std::uint8_t>((a_color >> 8) & 0xFF);
			color.blue = static_cast<std::uint8_t>((a_color >> 16) & 0xFF);
			color.alpha = static_cast<std::uint8_t>((a_color >> 24) & 0xFF);
			return color;
		}

		RE::TESRace::FaceRelatedData* FaceDataOf(const RE::TESRace* a_race, bool a_female)
		{
			return a_race ? a_race->faceRelatedData[a_female ? RE::SEXES::kFemale : RE::SEXES::kMale] : nullptr;
		}

		// The race's tint masks for a sex, as FaceRules names them (index, texture path).
		std::vector<FaceRules::RaceTint> RaceTints(const RE::TESRace* a_race, bool a_female)
		{
			std::vector<FaceRules::RaceTint> out;
			const auto data = FaceDataOf(a_race, a_female);
			if (!data || !data->tintMasks) {
				return out;
			}
			for (const auto asset : *data->tintMasks) {
				if (asset) {
					out.push_back({ asset->texture.index, FaceRules::PathHash(asset->texture.file.textureName.c_str()) });
				}
			}
			return out;
		}

		const RE::TESRace::FaceRelatedData::TintAsset* RaceTint(const RE::TESRace* a_race, bool a_female, std::uint16_t a_index)
		{
			const auto data = FaceDataOf(a_race, a_female);
			if (!data || !data->tintMasks) {
				return nullptr;
			}
			for (const auto asset : *data->tintMasks) {
				if (asset && asset->texture.index == a_index) {
					return asset;
				}
			}
			return nullptr;
		}

		std::uint8_t TintType(const RE::TESRace::FaceRelatedData::TintAsset* a_asset)
		{
			const auto type = a_asset ? static_cast<std::uint32_t>(a_asset->texture.skinTone.underlying()) : 0u;
			return static_cast<std::uint8_t>(type < Protocol::TINT_TYPES ? type : 0u);
		}

		float Unset()
		{
			return std::bit_cast<float>(Protocol::FACE_UNSET);
		}

		// Those head parts as the face's own, in place of any it had.
		void ReadParts(RE::BGSHeadPart* const* a_parts, std::uint32_t a_count, Protocol::PlayerFace& a_face)
		{
			a_face.headParts.clear();
			a_face.partTypes = 0;
			for (std::uint32_t i = 0; a_parts && i < a_count; ++i) {
				const auto part = a_parts[i];
				if (!part || a_face.headParts.size() >= Protocol::MAX_FACE_HEAD_PARTS) {
					continue;
				}
				a_face.headParts.push_back(part->GetFormID());
				a_face.partTypes = static_cast<std::uint8_t>(a_face.partTypes | FaceRules::TypeBit(static_cast<std::uint8_t>(part->type.underlying())));
			}
		}

		// Everything but the tints, which differ for the player (its own masks) and an NPC (its layers).
		Protocol::PlayerFace ReadCommon(const RE::TESNPC* a_npc, const RE::TESRace* a_race)
		{
			Protocol::PlayerFace face;
			face.race = IdOf(a_race);
			face.female = a_npc->GetSex() == RE::SEX::kFemale;
			ReadParts(a_npc->headParts, a_npc->numHeadParts > 0 ? static_cast<std::uint32_t>(a_npc->numHeadParts) : 0u, face);
			// The hair colour and complexion the engine builds the head with: the NPC's own, else its race's defaults for its
			// sex. A character never changed in the face editor (the game's default new character) has no HeadRelatedData
			// at all. The engine's hair colour getter (+3BF670) and its head part builder (+433120) both read
			// headRelatedData->hairColor / ->faceDetails and fall back to race->faceRelatedData[sex]->defaultHairColor (+B8)
			// and ->defaultFaceDetailsTextureSet (+A0). Sent as the default, so a copy of a preset (which has its own) wears
			// what this character shows.
			const auto head = a_npc->headRelatedData;
			const auto raceData = FaceDataOf(a_race, face.female);
			const RE::BGSColorForm* hair = head && head->hairColor ? head->hairColor : raceData ? raceData->defaultHairColor : nullptr;
			if (hair) {
				face.hairColor = hair->GetFormID();
				face.hairRgb = Pack(hair->color);
			}
			face.faceDetails = IdOf(head && head->faceDetails ? head->faceDetails : raceData ? raceData->defaultFaceDetailsTextureSet : nullptr);
			face.skin = IdOf(a_npc->skin);
			face.height = std::isfinite(a_npc->height) ? std::clamp(a_npc->height, 0.25f, 4.0f) : 1.0f;
			for (std::size_t i = 0; i < Protocol::FACE_MORPHS; ++i) {
				const float v = a_npc->faceData ? a_npc->faceData->morphs[i] : Unset();
				face.morphs[i] = std::isfinite(v) ? v : Unset();
			}
			for (std::size_t i = 0; i < Protocol::FACE_PRESETS; ++i) {
				const auto v = a_npc->faceData ? static_cast<std::uint32_t>(a_npc->faceData->parts[i]) : Protocol::FACE_UNSET;
				face.presets[i] = Protocol::FacePresetOk(v) ? v : Protocol::FACE_UNSET;
			}
			face.bodyTint = Pack(a_npc->bodyTintColor);
			return face;
		}

		// An NPC's tint layers (TESNPC's TINI/TINC/TINV), each named by its race's mask.
		void ReadLayers(const RE::TESNPC* a_npc, const RE::TESRace* a_race, Protocol::PlayerFace& a_face)
		{
			if (!a_npc->tintLayers) {
				return;
			}
			for (const auto layer : *a_npc->tintLayers) {
				if (!layer) {
					continue;
				}
				const auto asset = RaceTint(a_race, a_face.female, layer->tintIndex);
				if (!asset) {
					continue;
				}
				a_face.tints.push_back({ .index = layer->tintIndex,
					.path = FaceRules::PathHash(asset->texture.file.textureName.c_str()),
					.color = Pack(layer->tintColor),
					.value = static_cast<std::uint8_t>((std::min)(layer->interpolationValue, std::uint16_t{ 100 })),
					.type = TintType(asset) });
			}
			FaceRules::DrawnFirst(a_face.tints);
		}

		// A colour form of exactly that colour: the game's when it has one (the race's own hair colours), else one made.
		RE::BGSColorForm* ColorFor(std::uint32_t a_form, std::uint32_t a_rgb)
		{
			const auto form = a_form != 0 && !FormIds::IsRuntime(a_form) ? RE::TESForm::LookupByID<RE::BGSColorForm>(a_form) : nullptr;
			if (form && Pack(form->color) == a_rgb) {
				return form;
			}
			if (const auto it = colors.find(a_rgb); it != colors.end()) {
				return it->second;
			}
			if (colors.size() >= MAX_COLORS) {
				return form;  // the form's own colour, or none (the preset's)
			}
			const auto factory = RE::IFormFactory::GetConcreteFormFactoryByType<RE::BGSColorForm>();
			const auto made = factory ? factory->Create() : nullptr;
			if (!made) {
				return form;
			}
			made->color = Unpack(a_rgb);
			colors.emplace(a_rgb, made);
			return made;
		}

		// Of the race's presets for that tint mask, the one of this colour (0: none is; the layer's own colour is laid on).
		std::uint16_t PresetFor(const RE::TESRace* a_race, bool a_female, std::uint16_t a_index, std::uint32_t a_color)
		{
			const auto asset = RaceTint(a_race, a_female, a_index);
			if (!asset) {
				return 0;
			}
			const auto& colorsOf = asset->presets.colors;
			for (std::uint32_t i = 0; i < colorsOf.size(); ++i) {
				if (colorsOf[i] && (Pack(colorsOf[i]->color) & 0x00FFFFFF) == (a_color & 0x00FFFFFF)) {
					return static_cast<std::uint16_t>(i);
				}
			}
			return 0;
		}

		// A paint's texture as the composer takes it, which is by its path (+43C530 reads the name alone). Made once for each
		// path and never freed: a head may be built from it at any time. Null: this game has no such file. Main thread.
		RE::TESTexture* PaintTexture(const std::string& a_path)
		{
			static std::map<std::string, RE::TESTexture*, std::less<>> made;
			if (const auto it = made.find(a_path); it != made.end()) {
				return it->second;
			}
			if (!RE::BSResourceNiBinaryStream{ "textures\\" + a_path }.good()) {
				return nullptr;  // asked again next time: nothing is kept of a file that is not there
			}
			const auto texture = RE::calloc<RE::TESTexture>(1);
			if (texture) {
				SKSE::stl::emplace_vtable(texture);
				texture->textureName = a_path;
				made.emplace(a_path, texture);
			}
			return texture;
		}

		// A copy's own tint layers for the game to draw on its face (FaceHook.h). Not the engine's list of an NPC's layers
		// (+3C8870): it lays a race's defaults on for each layer the friend's game did not name.
		std::vector<FaceHook::Layer> LayersOf(const RE::TESNPC* a_copy, std::span<const std::uint8_t> a_tintOf, std::span<const Protocol::FacePaint> a_paints)
		{
			std::vector<FaceHook::Layer> out;
			const bool                         female = a_copy->GetSex() == RE::SEX::kFemale;
			std::vector<FaceHook::Layer>       all;
			std::vector<FaceRules::PaintLayer> what;
			const auto                         count = a_copy->tintLayers ? a_copy->tintLayers->size() : 0u;
			for (const auto& laid : FaceRules::Laid(a_tintOf, a_paints)) {
				if (laid.paint) {
					const auto& paint = a_paints[laid.at];
					if (const auto texture = PaintTexture(paint.path)) {
						all.push_back({ .texture = texture, .color = Unpack(paint.color), .alpha = static_cast<float>(paint.value) / 100.0f, .type = static_cast<RE::TintMask::Type>(paint.type) });
						what.push_back({ .value = paint.value, .type = paint.type });
					} else {
						++paintsLeft;
					}
					continue;
				}
				const auto layer = laid.at < count ? (*a_copy->tintLayers)[static_cast<std::uint32_t>(laid.at)] : nullptr;
				const auto asset = layer ? RaceTint(a_copy->race, female, layer->tintIndex) : nullptr;
				if (!asset) {
					continue;
				}
				const auto value = static_cast<std::uint8_t>((std::min)(layer->interpolationValue, std::uint16_t{ 100 }));
				all.push_back({ .texture = const_cast<RE::TESTexture*>(&asset->texture.file),
					.color = layer->tintColor,
					.alpha = static_cast<float>(value) / 100.0f,
					.type = static_cast<RE::TintMask::Type>(TintType(asset)) });
				what.push_back({ .value = value, .type = TintType(asset) });
			}
			for (const auto i : FaceRules::PaintedLayers(what)) {
				out.push_back(all[i]);
			}
			return out;
		}

		// a_face on the copy: what the engine builds a character's head and body from. The preset's own arrays are never
		// written to: the copy gets its own (a duplicate may share the preset's). Every field is set from the face or, where
		// it has none, from the preset, so a copy written again (CopyBook::Free) keeps nothing of the face it held. The
		// arrays of that earlier face are left as they were (a few hundred bytes a change, never freed: the engine may
		// still hold one of them from the stand-in that stood on it).
		void Apply(RE::TESNPC* a_copy, const RE::TESNPC* a_preset, const Protocol::PlayerFace& a_face, float a_weight)
		{
			// The friend's own race, which may have no preset (a vampire's: StandInRules::BodyOf; the face goes on only when it
			// is for the race the stand-in is shown with). An actor takes its race from its base when it is made (+158 of the
			// base), the head builder (+433120) and the tint reader (+3C8870) read it there, and the engine's own change of an
			// NPC's race (+3BE3C0) gives it the race's attacks with it.
			const auto own = RE::TESForm::LookupByID<RE::TESRace>(a_face.race);
			const auto race = own ? own : a_preset->race;
			a_copy->race = race;
			a_copy->attackDataMap = race ? race->attackDataMap : a_preset->attackDataMap;

			std::vector<FaceRules::Part> theirs;
			for (const auto id : a_face.headParts) {
				if (const auto part = id != 0 && !FormIds::IsRuntime(id) ? RE::TESForm::LookupByID<RE::BGSHeadPart>(id) : nullptr) {
					theirs.push_back({ id, static_cast<std::uint8_t>(part->type.underlying()) });
				}
			}
			std::vector<FaceRules::Part> its;
			for (std::int8_t i = 0; a_preset->headParts && i < a_preset->numHeadParts; ++i) {
				if (const auto part = a_preset->headParts[i]) {
					its.push_back({ part->GetFormID(), static_cast<std::uint8_t>(part->type.underlying()) });
				}
			}
			auto plan = FaceRules::PlanParts(theirs, a_face.partTypes, its);
			if (plan.ids.empty()) {
				for (const auto& part : its) {
					plan.ids.push_back(part.id);  // none came that this game has: the preset's head
				}
			}
			const auto parts = plan.ids.empty() ? nullptr : RE::calloc<RE::BGSHeadPart*>(plan.ids.size());
			if (parts) {
				for (std::size_t i = 0; i < plan.ids.size(); ++i) {
					parts[i] = RE::TESForm::LookupByID<RE::BGSHeadPart>(plan.ids[i]);
				}
				a_copy->headParts = parts;
				a_copy->numHeadParts = static_cast<std::int8_t>(plan.ids.size());
			} else {
				a_copy->headParts = a_preset->headParts;  // shared, never written to
				a_copy->numHeadParts = a_preset->numHeadParts;
			}

			if (const auto head = RE::calloc<RE::TESNPC::HeadRelatedData>(1)) {
				if (a_preset->headRelatedData) {
					*head = *a_preset->headRelatedData;
				}
				if (a_face.hairRgb != 0 || a_face.hairColor != 0) {
					if (const auto color = ColorFor(a_face.hairColor, a_face.hairRgb)) {
						head->hairColor = color;
					}
				}
				if (const auto details = a_face.faceDetails != 0 ? RE::TESForm::LookupByID<RE::BGSTextureSet>(a_face.faceDetails) : nullptr) {
					head->faceDetails = details;
				}
				a_copy->headRelatedData = head;
			} else {
				a_copy->headRelatedData = a_preset->headRelatedData;  // shared, never written to
			}

			const auto skin = a_face.skin != 0 ? RE::TESForm::LookupByID<RE::TESObjectARMO>(a_face.skin) : nullptr;
			a_copy->skin = skin ? skin : a_preset->skin;
			a_copy->height = a_face.height;
			a_copy->weight = std::isfinite(a_weight) ? std::clamp(a_weight, 0.0f, 100.0f) : a_preset->weight;

			if (const auto data = RE::calloc<RE::TESNPC::FaceData>(1)) {
				if (a_preset->faceData) {
					*data = *a_preset->faceData;
				}
				for (std::size_t i = 0; i < Protocol::FACE_MORPHS; ++i) {
					data->morphs[i] = a_face.morphs[i];
				}
				for (std::size_t i = 0; i < Protocol::FACE_PRESETS; ++i) {
					data->parts[i] = static_cast<std::int32_t>(a_face.presets[i]);
				}
				a_copy->faceData = data;
			} else {
				a_copy->faceData = a_preset->faceData;
			}

			const auto raceTints = RaceTints(race, a_face.female);
			const auto layers = new RE::BSTArray<RE::TESNPC::Layer*>();
			std::vector<std::uint8_t> tintOf;  // which of the face's tints each layer is
			for (const auto& tint : a_face.tints) {
				const auto index = FaceRules::TintIndexFor(tint, raceTints);
				const auto layer = index ? RE::calloc<RE::TESNPC::Layer>(1) : nullptr;
				if (!layer) {
					++tintsLeft;
					continue;
				}
				layer->tintColor = Unpack(tint.color);
				layer->tintIndex = *index;
				layer->preset = PresetFor(race, a_face.female, *index, tint.color);
				layer->interpolationValue = tint.value;
				layers->push_back(layer);
				tintOf.push_back(static_cast<std::uint8_t>(&tint - a_face.tints.data()));
			}
			a_copy->tintLayers = layers;
			FaceHook::Give(a_copy, LayersOf(a_copy, tintOf, a_face.paints));
			a_copy->bodyTintColor = Unpack(a_face.bodyTint);

			// Its own face, never another NPC's: no face template, and its traits its own.
			a_copy->faceNPC = nullptr;
			a_copy->actorData.templateUseFlags.reset(RE::ACTOR_BASE_DATA::TEMPLATE_USE_FLAG::kTraits);
			if (plan.fellBack != 0) {
				logs::info("Face: copy {:08X}: head parts of kinds {:#04x} came from a mod this game lacks; the preset's kept there", a_copy->GetFormID(), plan.fellBack);
			}
		}
	}

	namespace
	{
		// An actor's face node, from its third-person 3D (the player's first-person 3D has none): the node the engine
		// builds a head under, found by its name; else the engine's own reader, for any actor but our player in first
		// person (it reads the 3D of the view shown).
		RE::NiAVObject* FaceNodeOf(RE::Actor* a_actor)
		{
			const auto root = a_actor ? a_actor->Get3D(false) : nullptr;
			if (!root) {
				return nullptr;
			}
			static const RE::BSFixedString name{ FACE_NODE };
			if (const auto node = root->GetObjectByName(name)) {
				return node;
			}
			if (a_actor->IsPlayerRef()) {
				const auto camera = RE::PlayerCamera::GetSingleton();
				if (!camera || camera->IsInFirstPerson()) {
					return nullptr;
				}
			}
			return a_actor->GetFaceNodeSkinned();
		}

		bool FirstPerson()
		{
			const auto camera = RE::PlayerCamera::GetSingleton();
			return camera && camera->IsInFirstPerson();
		}
	}

	std::optional<Protocol::PlayerFace> Read()
	{
		const auto player = RE::PlayerCharacter::GetSingleton();
		const auto base = player ? player->GetActorBase() : nullptr;
		const auto race = player ? player->GetRace() : nullptr;
		if (!base || !race) {
			return std::nullopt;
		}
		auto face = ReadCommon(base, race);
		// The player's tints are its own masks (what character creation and a face editor set), not its base's layers;
		// each named by the race's mask of the same texture. A race that lays its own look over a face (a vampire's: TESNPC's
		// SetRace, +3BE3C0) leaves the player's masks and head parts as they were and keeps second lists beside them, which
		// the engine draws from while they are there (+73F650; +43D490 with +3C8C00): those then, or a friend who became a
		// vampire kept the skin and the head they had before.
		// The body's colour is the base's own (ReadCommon: bodyTintColor, +0x246), never worked out from a mask here: the
		// engine draws the body from it as it stands (+433120, +21EDF0) and writes it from a skin tone mask only in the race
		// menu (+96D6D0, +96A1E0) and as the race changes, so a character no race menu made has another than its mask says.
		if (base->HasOverlays()) {
			ReadParts(base->GetBaseOverlays(), base->GetNumBaseOverlays(), face);
		}
		auto&       runtime = player->GetPlayerRuntimeData();
		const auto& masks = *FaceRules::DrawnTints(&runtime.tintMasks, runtime.overlayTintMasks);
		if (masks.empty()) {
			ReadLayers(base, race, face);
			return face;
		}
		const auto  raceTints = RaceTints(race, face.female);
		std::size_t left = 0;
		for (const auto mask : masks) {
			if (!mask || !mask->texture) {
				continue;
			}
			const float alpha = std::isfinite(mask->alpha) ? std::clamp(mask->alpha, 0.0f, 1.0f) : 0.0f;
			const auto  value = static_cast<std::uint8_t>(std::lround(alpha * 100.0f));
			const auto  type = static_cast<std::uint32_t>(mask->type.underlying());
			const auto  path = FaceRules::PathHash(mask->texture->textureName.c_str());
			const auto  known = std::ranges::find(raceTints, path, &FaceRules::RaceTint::path);
			if (known == raceTints.end()) {
				// a mask the race does not list (a face editor's own): no other game could find it but by its texture's path
				left += FaceRules::AddPaint(face, mask->texture->textureName.c_str(), Pack(mask->color), value, static_cast<std::uint8_t>((std::min)(type, 0xFFu))) ? 0 : 1;
				continue;
			}
			face.tints.push_back({ .index = known->index,
				.path = path,
				.color = Pack(mask->color),
				.value = value,
				.type = static_cast<std::uint8_t>(type < Protocol::TINT_TYPES ? type : 0u) });
		}
		if (const auto cut = FaceRules::DrawnFirst(face); cut != ourPaintCut) {
			ourPaintCut = cut;
			if (cut > 0) {
				logs::warn("Face: our face wears {} tint layers more than a friend can be sent ({}): the last of them are not on their picture of us", cut, Protocol::MAX_FACE_TINTS);
			}
		}
		if (left != ourTintsLeft) {
			ourTintsLeft = left;
			if (left > 0) {
				logs::info("Face: {} of our paints can't be sent (a texture's path over {} characters or not a plain one, or more than {} paints)", left,
					Protocol::MAX_TEXTURE_PATH, Protocol::MAX_FACE_PAINTS);
			}
		}
		return face;
	}

	std::optional<Protocol::PlayerFace> ReadBase(const RE::TESNPC* a_npc)
	{
		const auto race = a_npc ? a_npc->race : nullptr;
		if (!race) {
			return std::nullopt;
		}
		auto face = ReadCommon(a_npc, race);
		ReadLayers(a_npc, race, face);
		return face;
	}

	Copy CopyFor(std::uint32_t a_player, RE::TESNPC* a_preset, const Protocol::PlayerFace& a_face, float a_weight, const std::function<bool(const RE::TESNPC*)>& a_inUse)
	{
		if (!a_preset) {
			return {};
		}
		const auto key = FaceRules::Hash(a_face) ^ (std::bit_cast<std::uint32_t>(a_weight) * 2654435761u);
		if (const auto found = book.Find(a_player, key)) {
			return { .base = reinterpret_cast<RE::TESNPC*>(*found) };
		}
		// A copy of this preset no actor stands on any more: written again with this face, not one more made.
		const auto inUse = [&](std::uintptr_t a_copy) { return a_inUse && a_inUse(reinterpret_cast<const RE::TESNPC*>(a_copy)); };
		if (const auto free = book.Free(reinterpret_cast<std::uintptr_t>(a_preset), inUse)) {
			const auto copy = reinterpret_cast<RE::TESNPC*>(*free);
			book.Rewritten(*free, a_player, key);
			Apply(copy, a_preset, a_face, a_weight);
			logs::info("Face: player {}'s face written into copy {:08X} of preset {:08X}, which no actor stood on ({} head parts, {} tints, face {:08X}; {} made, {} written again this run)",
				a_player, copy->GetFormID(), a_preset->GetFormID(), copy->numHeadParts, copy->tintLayers ? copy->tintLayers->size() : 0u, FaceRules::Hash(a_face), book.Made(),
				book.Rewrites());
			return { .base = copy, .rewritten = true };
		}
		if (!book.CanMake()) {
			return { .full = true };
		}
		const auto form = a_preset->CreateDuplicateForm(false, nullptr);
		const auto copy = form ? form->As<RE::TESNPC>() : nullptr;
		if (!copy) {
			++refused;
			if (!toldRefused) {
				toldRefused = true;
				logs::warn("Face: the game made no copy of preset {:08X}; friends get the preset's face", a_preset->GetFormID());
			}
			return {};
		}
		book.Made(a_player, key, reinterpret_cast<std::uintptr_t>(a_preset), reinterpret_cast<std::uintptr_t>(copy));
		presets[copy] = a_preset;
		everMade.emplace_back(copy, copy->GetFormID());
		Apply(copy, a_preset, a_face, a_weight);
		logs::info("Face: player {}'s face on copy {:08X} of preset {:08X} ({} head parts, {} tints, face {:08X}; {} copies made this run)", a_player, copy->GetFormID(),
			a_preset->GetFormID(), copy->numHeadParts, copy->tintLayers ? copy->tintLayers->size() : 0u, FaceRules::Hash(a_face), book.Made());
		return { .base = copy, .made = true };
	}

	bool Full()
	{
		return !book.CanMake();
	}

	RE::TESNPC* PresetOf(const RE::TESBoundObject* a_base)
	{
		const auto npc = a_base ? a_base->As<RE::TESNPC>() : nullptr;
		const auto it = npc ? presets.find(npc) : presets.end();
		return it != presets.end() ? it->second : nullptr;
	}

	void ForgetCopies()
	{
		if (book.Kept() > 0) {
			logs::info("Face: {} copies of presets not placed again after this load (new ones are made)", book.Kept());
		}
		book.Forget();
		presets.clear();
		FaceHook::Forget();
		HeadShape::Forget();
	}

	RE::NiAVObject* HeadNode(RE::Actor* a_actor)
	{
		return FaceNodeOf(a_actor);
	}

	bool HasHead(RE::Actor* a_actor)
	{
		return FaceNodeOf(a_actor) != nullptr;
	}

	bool Editing()
	{
		const auto ui = RE::UI::GetSingleton();
		return ui && (ui->IsMenuOpen(RE::RaceSexMenu::MENU_NAME) || ui->GameIsPaused());
	}

	bool FaceEditorOpen()
	{
		const auto ui = RE::UI::GetSingleton();
		return ui && ui->IsMenuOpen(RE::RaceSexMenu::MENU_NAME);
	}

	Ours OurHead()
	{
		Ours       out;
		const auto player = RE::PlayerCharacter::GetSingleton();
		if (!player || !player->Get3D(false)) {
			return out;
		}
		out.loaded = true;
		out.head = FaceNodeOf(player) != nullptr;
		const auto race = player->GetRace();
		const auto raceId = race ? race->GetFormID() : 0;
		if (out.head && raceId != 0) {
			ourHeadRace = raceId;
		}
		out.judged = raceId != 0 && raceId == ourHeadRace && !FirstPerson() && !Editing();
		return out;
	}

	FaceRules::Head3D Shown3D(RE::Actor* a_actor, const RE::TESNPC* a_copy, const RE::TESNPC* a_preset, std::uint32_t a_hairRgb)
	{
		FaceRules::Head3D out;
		const auto        face = FaceNodeOf(a_actor);
		out.face = face != nullptr;
		if (!a_copy) {
			return out;
		}
		const auto found = [&](const RE::BGSHeadPart* a_part) {
			return face && !a_part->formEditorID.empty() && face->GetObjectByName(a_part->formEditorID) != nullptr;
		};
		// The copy's parts and each one's extra parts (a hairline, a mouth's teeth): all of its head.
		std::vector<const RE::BGSHeadPart*> ofCopy;
		const RE::BGSHeadPart*              hair = nullptr;
		for (std::int8_t i = 0; a_copy->headParts && i < a_copy->numHeadParts; ++i) {
			const auto part = a_copy->headParts[i];
			if (!part || part->formEditorID.empty()) {
				continue;  // no name to find it by
			}
			ofCopy.push_back(part);
			for (const auto extra : part->extraParts) {
				if (extra) {
					ofCopy.push_back(extra);
				}
			}
			++out.parts;
			out.partsFound += found(part) ? 1 : 0;
			if (part->type.get() == RE::BGSHeadPart::HeadPartType::kHair && !hair) {
				hair = part;
			}
		}
		for (std::int8_t i = 0; a_preset && a_preset->headParts && i < a_preset->numHeadParts; ++i) {
			const auto part = a_preset->headParts[i];
			if (!part || part->formEditorID.empty() || std::ranges::find(ofCopy, part) != ofCopy.end()) {
				continue;
			}
			++out.presetLeft;
			out.presetFound += found(part) ? 1 : 0;
		}
		// The face node's own children not named by any part of the copy: another face's (a copy written again that
		// still shows what it held), or a face editor's overlay. Said, for a person to read; not a failure by itself.
		if (const auto node = face ? face->AsNode() : nullptr) {
			for (const auto& child : node->GetChildren()) {
				if (!child || child->name.empty()) {
					continue;
				}
				const bool ours = std::ranges::any_of(ofCopy, [&](const RE::BGSHeadPart* a_part) { return a_part->formEditorID == child->name; });
				if (!ours) {
					++out.others;
					if (out.othersNames.size() < 120) {
						std::string named{ child->name.c_str() };
						std::ranges::replace(named, ' ', '_');  // one word on the developer channel
						out.othersNames += (out.othersNames.empty() ? "" : ",") + named;
					}
				}
			}
		}
		std::uint32_t want = a_hairRgb;
		if (want == 0 && a_copy->headRelatedData && a_copy->headRelatedData->hairColor) {
			want = Pack(a_copy->headRelatedData->hairColor->color);
		}
		out.hairWanted = hair != nullptr && (want & 0x00FFFFFF) != 0;
		out.hairWant = want;
		if (out.hairWanted && face) {
			if (const auto node = face->GetObjectByName(hair->formEditorID)) {
				RE::BSVisit::TraverseScenegraphGeometries(node, [&](RE::BSGeometry* a_geometry) -> RE::BSVisit::BSVisitControl {
					const auto property = a_geometry->GetGeometryRuntimeData().shaderProperty.get();
					const auto lighting = property ? ::netimmerse_cast<RE::BSLightingShaderProperty*>(property) : nullptr;
					const auto material = lighting ? lighting->material : nullptr;
					if (!material || material->GetFeature() != RE::BSShaderMaterial::Feature::kHairTint) {
						return RE::BSVisit::BSVisitControl::kContinue;
					}
					const auto tint = static_cast<RE::BSLightingShaderMaterialHairTint*>(material)->tintColor;
					out.hairSeen = true;
					out.hairGot[0] = tint.red;
					out.hairGot[1] = tint.green;
					out.hairGot[2] = tint.blue;
					out.hairSame = FaceRules::HairTintSame(want, tint.red, tint.green, tint.blue);
					return RE::BSVisit::BSVisitControl::kStop;
				});
			}
		}
		return out;
	}

	RuntimePresets CountRuntimePresets()
	{
		RuntimePresets out;
		const auto [map, mapLock] = RE::TESForm::GetAllForms();
		if (!map) {
			return out;
		}
		RE::BSReadLockGuard guard{ mapLock };
		for (const auto& [id, form] : *map) {
			if (!form || !FormIds::IsRuntime(id) || form->GetFormType() != RE::FormType::NPC) {
				continue;
			}
			const auto npc = static_cast<const RE::TESNPC*>(form);
			if (!npc->IsPreset()) {
				continue;
			}
			++out.all;
			const bool ours = std::ranges::any_of(everMade, [&](const auto& a_made) { return a_made.first == npc && a_made.second == id; });
			out.notOurs += ours ? 0 : 1;
		}
		return out;
	}

	namespace
	{
		// The face tint textures made for stand-ins (FaceRules::FaceTintColor): one a colour, kept for the game run (a few
		// bytes of video memory each; never given back, as the engine keeps its own default textures). The pixels stay with
		// it too.
		struct TintTexture
		{
			RE::NiPointer<RE::NiSourceTexture>              texture;
			std::array<std::uint32_t, 16>                   pixels{};
		};
		std::unordered_map<std::uint32_t, std::unique_ptr<TintTexture>> tintTextures;
		constexpr std::size_t                                          MAX_TINT_TEXTURES = 64;
		constexpr int                                                  TINT_SIZE = 4;           // 4 x 4 pixels, one colour
		constexpr int                                                  TINT_FORMAT = 0x1C;      // DXGI_FORMAT_R8G8B8A8_UNORM, as the engine's own default textures
		std::uint64_t                                                  tintsRefused = 0;        // a texture the renderer did not make
		std::uint64_t                                                  tintsSet = 0;            // face materials given ours
		std::string                                                    tintWas;                 // what the last one had before (its name; none: no texture)

		// A texture of one colour, made the way the engine makes its own default textures (+101D750: DefaultGreyMap,
		// BSShader_DefFacegenDetail): a NiSourceTexture by name (+EF3B40, id 70717), its renderer texture from pixels
		// (+100DE60, id 77303: the renderer at +3331F40, id 411393; width, height, pixels, usage 0, format, no flag) put in its
		// rendererTexture (+0x48). Null when the game made none. SE (1.5.97) the same: its default textures (+D7C4E0) make
		// theirs by +C68D20 and +D6DF00 on the renderer at +3028490, with the same arguments.
		RE::NiSourceTexture* TintTextureOf(std::uint32_t a_color)
		{
			if (const auto it = tintTextures.find(a_color); it != tintTextures.end()) {
				return it->second->texture.get();
			}
			if (tintTextures.size() >= MAX_TINT_TEXTURES) {
				return nullptr;
			}
			using create_t = RE::NiSourceTexture*(const RE::BSFixedString*);
			static REL::Relocation<create_t> create{ REL::RelocationID(69335, 70717) };  // +EF3B40; SE +C68D20
			using make_t = RE::BSGraphics::Texture*(void*, int, int, const void*, int, int, bool);
			static REL::Relocation<make_t>        make{ REL::RelocationID(75511, 77303) };      // +100DE60; SE +D6DF00
			static REL::Relocation<std::uintptr_t> renderer{ REL::RelocationID(524907, 411393) };  // +3331F40; SE +3028490
			auto made = std::make_unique<TintTexture>();
			made->pixels.fill(a_color);
			const RE::BSFixedString name{ std::format("SkyrimCoop_FaceTint_{:08X}", a_color) };
			const auto              texture = create(&name);
			if (!texture) {
				++tintsRefused;
				return nullptr;
			}
			made->texture.reset(texture);
			const auto rendered = make(reinterpret_cast<void*>(renderer.address()), TINT_SIZE, TINT_SIZE, made->pixels.data(), 0, TINT_FORMAT, false);
			if (!rendered) {
				++tintsRefused;
				return nullptr;  // the source texture goes with made
			}
			texture->rendererTexture = rendered;
			const auto out = texture;
			tintTextures.emplace(a_color, std::move(made));
			logs::info("Face: a face tint texture of colour {:08X} made ({} so far)", a_color, tintTextures.size());
			return out;
		}

		// Each face-generated material under an actor's face node (BSLightingShaderMaterialFacegen, feature 4: the one
		// +3C34C0 gives a FaceTint file), and a_visit on it.
		template <class F>
		void ForEachFaceMaterialUnder(RE::NiAVObject* a_root, F&& a_visit)
		{
			if (!a_root) {
				return;
			}
			RE::BSVisit::TraverseScenegraphGeometries(a_root, [&](RE::BSGeometry* a_geometry) -> RE::BSVisit::BSVisitControl {
				const auto property = a_geometry->GetGeometryRuntimeData().shaderProperty.get();
				const auto lighting = property ? ::netimmerse_cast<RE::BSLightingShaderProperty*>(property) : nullptr;
				const auto material = lighting ? lighting->material : nullptr;
				if (material && material->GetFeature() == RE::BSShaderMaterial::Feature::kFaceGen) {
					a_visit(static_cast<RE::BSLightingShaderMaterialFacegen*>(material));
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
		}

		template <class F>
		void ForEachFaceMaterial(RE::Actor* a_actor, F&& a_visit)
		{
			ForEachFaceMaterialUnder(FaceNodeOf(a_actor), std::forward<F>(a_visit));
		}

		std::string NameOf(const RE::NiSourceTexture* a_texture)
		{
			if (!a_texture) {
				return "none";
			}
			const char* name = a_texture->name.c_str();
			return name && *name ? std::string{ name } : std::string{ "unnamed" };
		}
	}

	Tinted Tint(RE::Actor* a_actor, std::uint32_t a_color, const RE::TESNPC* a_copy)
	{
		Tinted                   out;
		RE::NiSourceTexture*     texture = nullptr;
		std::vector<const void*> players;
		ForEachFaceMaterial(RE::PlayerCharacter::GetSingleton(), [&](RE::BSLightingShaderMaterialFacegen* a_material) { players.push_back(a_material); });
		ForEachFaceMaterial(a_actor, [&](RE::BSLightingShaderMaterialFacegen* a_material) {
			++out.materials;
			if (FaceHook::DrawnFor(a_material->tintTexture.get(), a_copy)) {
				out.painted = true;  // the game drew it as the head was built (or is about to)
				out.made = true;
				return;
			}
			if (std::ranges::find(players, a_material) != players.end()) {
				// Never on our own player's face: the game draws our paint again into whatever texture that has (+75CF20), and a
				// texture of ours shows on every stand-in of its colour.
				out.ours = true;
				return;
			}
			texture = TintTextureOf(a_color);
			out.made = out.made || texture;
			if (!texture || a_material->tintTexture.get() == texture) {
				return;
			}
			// In place, as the engine sets a FaceTint file on the face's material (+3C34C0, material +0xA0); the shader binds it
			// at each draw (+1548820, the facegen case).
			out.was = NameOf(a_material->tintTexture.get());
			a_material->tintTexture.reset(texture);
			++out.set;
		});
		if (out.set > 0) {
			tintsSet += out.set;
			tintWas = out.was;
		}
		return out;
	}

	Tinted TintShown(RE::Actor* a_actor, std::uint32_t a_color, const RE::TESNPC* a_copy)
	{
		Tinted                   out;
		const auto               it = tintTextures.find(a_color);
		const auto               flat = it != tintTextures.end() ? it->second->texture.get() : nullptr;
		std::vector<const void*> players;
		out.made = flat != nullptr;
		ForEachFaceMaterial(RE::PlayerCharacter::GetSingleton(), [&](RE::BSLightingShaderMaterialFacegen* a_material) { players.push_back(a_material); });
		ForEachFaceMaterial(a_actor, [&](RE::BSLightingShaderMaterialFacegen* a_material) {
			++out.materials;
			out.ours = out.ours || std::ranges::find(players, a_material) != players.end();
			const auto texture = a_material->tintTexture.get();
			if (FaceHook::DrawnFor(texture, a_copy)) {
				out.painted = std::atomic_ref(texture->rendererTexture).load() != nullptr;
				++out.set;
			} else if (flat && texture == flat) {
				++out.set;
			} else {
				out.was = NameOf(texture);
			}
		});
		return out;
	}

	RE::NiPointer<RE::NiSourceTexture> TextureShown(RE::Actor* a_actor)
	{
		RE::NiPointer<RE::NiSourceTexture> out;
		ForEachFaceMaterial(a_actor, [&](RE::BSLightingShaderMaterialFacegen* a_material) {
			if (!out) {
				out = a_material->tintTexture;
			}
		});
		return out;
	}

	std::vector<FaceShown> FacesShown(RE::Actor* a_actor)
	{
		std::vector<FaceShown> out;
		ForEachFaceMaterialUnder(a_actor ? a_actor->Get3D(false) : nullptr,
			[&](RE::BSLightingShaderMaterialFacegen* a_material) { out.push_back({ .material = a_material, .texture = a_material->tintTexture }); });
		return out;
	}

	std::string DescribeTints()
	{
		return std::format("tintTextures={} tintsRefused={} tintsSet={} tintWas={} {}", tintTextures.size(), tintsRefused, tintsSet, tintWas.empty() ? "-" : tintWas, FaceHook::Describe());
	}

	void Rebuild(RE::Actor* a_actor)
	{
		if (!a_actor) {
			return;
		}
		++rebuilds;
		// Built again on the engine's next update of it, head included (a script's QueueNiNodeUpdate).
		a_actor->DoReset3D(false);
	}

	bool RepairOurs()
	{
		const auto player = RE::PlayerCharacter::GetSingleton();
		if (!player) {
			return false;
		}
		if (!OurHead().judged) {
			++repairsRefused;  // a beast form, first person or a face editor: its 3D is not ours to build again
			logs::info("Face: our own head not asked back: it can't be judged now (another race than the one it had a head in, first person, or a face editor open)");
			return false;
		}
		++repairs;
		logs::warn("Face: our own player's head is still gone after the stand-in that seemed to take it went; asked the engine for it again");
		player->DoReset3D(false);
		return true;
	}

	void Sent(const Protocol::PlayerFace& a_face)
	{
		++facesSent;
		sentHash = FaceRules::Hash(a_face);
		logs::info("Session: sent our face {:08X} ({} head parts, {} tints)", sentHash, a_face.headParts.size(), a_face.tints.size());
	}

	std::string Describe(const std::function<std::uint32_t(const Protocol::PlayerFace&)>& a_sessionHash)
	{
		const auto face = Read();
		std::string out;
		if (!face) {
			out = "read=0";
		} else {
			const auto set = std::ranges::count_if(face->morphs, [](float a_v) { return std::bit_cast<std::uint32_t>(a_v) != Protocol::FACE_UNSET; });
			const auto tone = std::ranges::find(face->tints, static_cast<std::uint8_t>(std::to_underlying(RE::TintMask::Type::kSkinTone)), &Protocol::FaceTint::type);
			const auto rgb = [](std::uint32_t a_packed) { const auto c = Unpack(a_packed); return std::format("{:02X}{:02X}{:02X}", c.red, c.green, c.blue); };
			out = std::format("read=1 hash={:08X} sessionHash={:08X} race={:08X} female={} parts={} types={:#04x} hair={:08X}/{:08X} details={:08X} skin={:08X} height={:.3f} morphsSet={} tints={} body={:08X} bodyRgb={} skinTone={}",
				FaceRules::Hash(*face), a_sessionHash ? a_sessionHash(*face) : 0u, face->race, face->female ? 1 : 0, face->headParts.size(), face->partTypes, face->hairColor, face->hairRgb, face->faceDetails, face->skin,
				face->height, set, face->tints.size(), face->bodyTint, rgb(face->bodyTint),
				tone == face->tints.end() ? std::string{ "none" } : std::format("{}:{}", rgb(tone->color), tone->value));
		}
		const auto ours = OurHead();
		const auto runtime = CountRuntimePresets();
		out += std::format(
			" ourTintsLeft={} sent={} sentHash={:08X} nudged={} copiesMade={} copiesKept={} copiesRewritten={} full={} refused={} colors={} tintsLeft={} paintsLeft={} rebuilds={} repairs={}"
			" repairsRefused={} firstPerson={} editing={} ourHead={} ourHeadJudged={} ourHeadRace={:08X} runtimePresets={} savedCopies={}",
			ourTintsLeft, facesSent, sentHash, nudged ? 1 : 0, book.Made(), book.Kept(), book.Rewrites(), book.CanMake() ? 0 : 1, refused, colors.size(), tintsLeft, paintsLeft, rebuilds, repairs,
			repairsRefused, FirstPerson() ? 1 : 0, Editing() ? 1 : 0, ours.head ? 1 : 0, ours.judged ? 1 : 0, ourHeadRace, runtime.all, runtime.notOurs);
		return out;
	}

	std::string Nudge(std::string_view a_args)
	{
		const auto player = RE::PlayerCharacter::GetSingleton();
		const auto base = player ? player->GetActorBase() : nullptr;
		const auto race = player ? player->GetRace() : nullptr;
		if (!base || !race) {
			return "error: our player has no face to change (no base or race)";
		}
		const auto words = DevLine::Words(a_args);
		if (!words.empty() && words[0] == "undo") {
			if (!nudged) {
				return "error: nothing nudged";
			}
			if (nudged->morphed && base->faceData) {
				base->faceData->morphs[0] = nudged->morph;
			}
			if (nudged->madeHead) {
				base->headRelatedData = nullptr;  // as it was: the race's defaults again (its 16 bytes never freed)
			} else if (base->headRelatedData) {
				base->headRelatedData->hairColor = nudged->hair;
			}
			nudged.reset();
		} else if (!words.empty()) {
			return "error: usage: faces nudge [undo]";
		} else {
			if (nudged) {
				return "error: already nudged (faces nudge undo first)";
			}
			// Another of the race's hair colours than the one worn, and the nose slider moved half its range. A character
			// never changed in the face editor (the game's default new character) has no HeadRelatedData and no FaceData:
			// the engine shows its race's default hair colour then (+3BF670), and there is no slider to move.
			const auto        data = FaceDataOf(race, base->GetSex() == RE::SEX::kFemale);
			const auto        own = base->headRelatedData ? base->headRelatedData->hairColor : nullptr;
			const auto        worn = own ? own : data ? data->defaultHairColor : nullptr;
			RE::BGSColorForm* other = nullptr;
			if (data && data->availableHairColors) {
				for (const auto color : *data->availableHairColors) {
					if (color && color != worn && (!worn || Pack(color->color) != Pack(worn->color))) {
						other = color;
						break;
					}
				}
			}
			if (!other) {
				return "error: our race offers no other hair colour";
			}
			Nudged was{ .hair = own, .madeHead = base->headRelatedData == nullptr };
			if (base->faceData) {
				was.morph = base->faceData->morphs[0];
				was.morphed = true;
				const float v = was.morph;
				base->faceData->morphs[0] = std::isfinite(v) && std::bit_cast<std::uint32_t>(v) != Protocol::FACE_UNSET && v >= 0.0f ? v - 0.5f : 0.5f;
			}
			base->SetHairColor(other);  // the library's: gives a character without HeadRelatedData one
			nudged = was;
		}
		player->UpdateHairColor();
		player->DoReset3D(false);
		const auto face = Read();
		logs::info("Face: our face {} for the rig (dev faces nudge)", nudged ? "changed" : "put back");
		return std::format("{} hash={:08X}", nudged ? "nudged" : "undone", face ? FaceRules::Hash(*face) : 0u);
	}
}
