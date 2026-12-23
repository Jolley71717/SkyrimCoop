#include "game/FaceHook.h"

#include "MainThread.h"
#include "game/Face.h"
#include "game/FaceHeads.h"
#include "game/FaceRules.h"
#include "game/HeadShape.h"
#include "game/HookTarget.h"

#include <Windows.h>

namespace FaceHook
{
	namespace
	{
		using FinishFn = void (*)(void*, RE::NiAVObject*, RE::BGSHeadPart*, RE::TESNPC*);

		FaceHeads::Copies<std::vector<Layer>> copies;
		FinishFn                              nextOf[2]{};  // what each call went to before: the game's function, or a plugin's code
		std::atomic_bool                      installed = false;
		std::atomic_uint64_t                  drawnMain = 0;     // faces handed to the composer on the main thread
		std::atomic_uint64_t                  drawnLoading = 0;  // and on another
		std::atomic_uint64_t                  noFace = 0;        // a copy's face part with no face material or blank texture
		std::atomic_bool                      canvasUsed = false;  // a friend's face went to the composer since the last Frame
		std::uint64_t                         canvasGivenBack = 0;
		std::atomic_uint64_t                  others = 0;        // one another plugin had put its own texture on: left alone

		std::string PaintName(const RE::TESNPC* a_copy)
		{
			return std::format("SkyrimCoop_FacePaint_{:08X}", a_copy->GetFormID());
		}

		// The blank texture the game just gave that part of a head (null: it has none).
		RE::NiSourceTexture* BlankOf(RE::NiAVObject* a_head, const RE::BGSHeadPart* a_part)
		{
			const auto object = a_head->GetObjectByName(a_part->formEditorID);
			const auto geometry = object ? object->AsGeometry() : nullptr;
			const auto property = geometry ? geometry->GetGeometryRuntimeData().shaderProperty.get() : nullptr;
			const auto lighting = property ? ::netimmerse_cast<RE::BSLightingShaderProperty*>(property) : nullptr;
			const auto material = lighting ? lighting->material : nullptr;
			if (!material || material->GetFeature() != RE::BSShaderMaterial::Feature::kFaceGen) {
				return nullptr;
			}
			return static_cast<RE::BSLightingShaderMaterialFacegen*>(material)->tintTexture.get();
		}

		// Queued under the composer's own lock, the masks read and their textures loaded before it returns; the renderer draws
		// the queue in order (+43C9D0) and copies each onto its texture (none: it stays on the canvas).
		void Compose(const RE::BSTArray<RE::TintMask*>& a_masks, RE::NiSourceTexture* a_texture)
		{
			using compose_t = bool(const RE::BSTArray<RE::TintMask*>*, RE::NiSourceTexture*);
			static REL::Relocation<compose_t> compose{ REL::RelocationID(26454, 27040) };  // +43C530; SE +3DB420
			compose(&a_masks, a_texture);
		}

		void Draw(RE::NiAVObject* a_head, const RE::BGSHeadPart* a_part, const RE::TESNPC* a_copy, const std::vector<Layer>& a_layers)
		{
			const auto blank = BlankOf(a_head, a_part);
			if (!blank) {
				++noFace;
				return;
			}
			// The game makes the blank one with no name (+17EED0, the empty string). One with a name is another plugin's.
			if (const char* name = blank->name.c_str(); name && *name) {
				++others;
				return;
			}
			blank->name = PaintName(a_copy);  // Face::Tint knows it by this and leaves it alone
			std::vector<RE::TintMask>   masks(a_layers.size());
			RE::BSTArray<RE::TintMask*> list;
			for (std::size_t i = 0; i < a_layers.size(); ++i) {
				masks[i].texture = a_layers[i].texture;
				masks[i].color = a_layers[i].color;
				masks[i].alpha = a_layers[i].alpha;
				masks[i].type = a_layers[i].type;
				list.push_back(&masks[i]);
			}
			// Ours lies over anything the game queued for the same texture (the player's own list, for an NPC with the byte +244 set).
			Compose(list, blank);
			canvasUsed = true;
			const bool main = MainThread::IsMain();
			if ((main ? drawnMain : drawnLoading)++ == 0) {
				logs::info("Face: a friend's face is drawn by the game from their own layers ({} of them, on {}; said once for each)", a_layers.size(),
					main ? "the main thread" : "a loading thread");
			}
		}

		template <std::size_t N>
		void Finish(void* a_manager, RE::NiAVObject* a_head, RE::BGSHeadPart* a_part, RE::TESNPC* a_npc)
		{
			nextOf[N](a_manager, a_head, a_part, a_npc);
			HeadShape::Finish(a_head, a_part, a_npc);  // every part's, after the sliders and what another plugin adds
			if (!a_head || !a_part || !a_npc || a_part->type != RE::BGSHeadPart::HeadPartType::kFace) {
				return;
			}
			if (const auto layers = copies.Find(a_npc, a_npc->GetFormID()); layers && !layers->empty()) {
				Draw(a_head, a_part, a_npc, *layers);
			}
		}

		std::uintptr_t TargetOf(std::uintptr_t a_site)
		{
			std::uint8_t code[5]{};
			std::memcpy(code, reinterpret_cast<const void*>(a_site), sizeof(code));
			return HookTarget::CallTarget(a_site, code);
		}

		FaceHeads::Site Look(std::uintptr_t a_site, std::uintptr_t a_expected)
		{
			const auto               target = TargetOf(a_site);
			MEMORY_BASIC_INFORMATION info{};
			const bool               queried = target != 0 && ::VirtualQuery(reinterpret_cast<void*>(target), &info, sizeof(info)) != 0;
			const bool               inGame = queried && info.AllocationBase == ::GetModuleHandleW(nullptr);
			const auto verdict = HookTarget::JudgeCall(target, a_expected, queried, queried ? info.State : 0, queried ? info.Protect : 0, inGame);
			return { .target = target, .good = verdict != HookTarget::CallVerdict::kNotTheCall };
		}
	}

	bool Install()
	{
		if (installed) {
			return true;
		}
		const bool se = REL::Module::IsSE();
		const auto finish = REL::RelocationID(26259, 26838).address();                                   // +433120; SE +3D2A60
		const auto everyPart = REL::RelocationID(26258, 26837).address() + (se ? 0x95 : 0x7D);           // +433050 + 7D; SE +3D2970 + 95
		const auto onePart = REL::RelocationID(26466, 27061).address() + (se ? 0xF7 : 0xFE);             // +43D490 + FE; SE +3DC1C0 + F7
		const std::uintptr_t                 at[2]{ everyPart, onePart };
		const std::array<FaceHeads::Site, 2> sites{ Look(everyPart, finish), Look(onePart, finish) };
		if (!FaceHeads::HookThem(sites)) {
			logs::warn("Face: the game's head building does not make the calls it should ({}, {}): not hooked, a friend's face gets their skin tone without paint or make-up",
				sites[0].good ? "the first is right" : "the first is not right", sites[1].good ? "the second is right" : "the second is not right");
			return false;
		}
		for (std::size_t i = 0; i < 2; ++i) {
			nextOf[i] = reinterpret_cast<FinishFn>(sites[i].target);
		}
		auto& trampoline = SKSE::GetTrampoline();
		trampoline.write_call<5>(at[0], &Finish<0>);
		trampoline.write_call<5>(at[1], &Finish<1>);
		installed = true;
		logs::info("Face: hooked the game's head building{}", sites[0].target != finish || sites[1].target != finish ? ", in front of another plugin's hook of the same calls" : "");
		return true;
	}

	bool Installed()
	{
		return installed;
	}

	void Give(const RE::TESNPC* a_copy, std::vector<Layer> a_layers)
	{
		if (a_copy) {
			copies.Set(a_copy, a_copy->GetFormID(), std::move(a_layers));
		}
	}

	void Forget()
	{
		copies.Clear();
	}

	void Frame()
	{
		if (!canvasUsed.exchange(false)) {
			return;
		}
		const auto player = RE::PlayerCharacter::GetSingleton();
		if (!player) {
			return;
		}
		auto& runtime = player->GetPlayerRuntimeData();
		for (const auto& face : Face::FacesShown(player)) {
			const auto rendered = face.texture ? face.texture->rendererTexture : nullptr;
			if (rendered && !rendered->texture) {  // a view of the canvas, no texture of its own (+100DD60)
				Compose(*FaceRules::DrawnTints(&runtime.tintMasks, runtime.overlayTintMasks), nullptr);
				++canvasGivenBack;
				return;
			}
		}
	}

	bool DrawnFor(const RE::NiSourceTexture* a_texture, const RE::TESNPC* a_copy)
	{
		const char* name = a_texture ? a_texture->name.c_str() : nullptr;
		return name && a_copy && PaintName(a_copy) == name;
	}

	std::string Describe()
	{
		return std::format("headHook={} drawnMain={} drawnLoading={} noFace={} othersTexture={} canvasGivenBack={} copiesPainted={}", installed ? 1 : 0, drawnMain.load(), drawnLoading.load(), noFace.load(),
			others.load(), canvasGivenBack, copies.Size());
	}
}
