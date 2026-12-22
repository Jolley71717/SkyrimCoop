#include "game/FacePictureRead.h"

#include "game/Face.h"
#include "game/FacePicture.h"

namespace FacePicture
{
	namespace
	{
		// The renderer's own lock (+27F0, what +1009CF0 and +1009D10 enter and leave): the engine draws and loads under it.
		class RendererLock
		{
		public:
			explicit RendererLock(RE::BSGraphics::Renderer* a_renderer) :
				section(&a_renderer->GetLock())
			{
				REX::W32::EnterCriticalSection(section);
			}
			~RendererLock() { REX::W32::LeaveCriticalSection(section); }
			RendererLock(const RendererLock&) = delete;
			RendererLock& operator=(const RendererLock&) = delete;

		private:
			REX::W32::CRITICAL_SECTION* section;
		};

		// A texture's pixels, through a copy the processor may read. Empty, with a_why, when there is none to read.
		Picture Read(const RE::NiSourceTexture* a_texture, std::string& a_why)
		{
			namespace W = REX::W32;
			const auto rendered = a_texture ? a_texture->rendererTexture : nullptr;
			if (!rendered || (!rendered->texture && !rendered->resourceView)) {
				a_why = a_texture ? "not drawn yet" : "no texture";
				return {};
			}
			const auto renderer = RE::BSGraphics::Renderer::GetSingleton();
			const auto device = RE::BSGraphics::Renderer::GetDevice();
			if (!renderer || !device) {
				a_why = "no renderer";
				return {};
			}
			RendererLock     guard{ renderer };
			W::ID3D11Texture2D* source = nullptr;
			// One with a view only shows the composer's canvas itself (+100DD60): read what the view shows.
			W::ID3D11Resource* shown = nullptr;
			if (rendered->texture) {
				shown = rendered->texture;
				shown->AddRef();
			} else {
				rendered->resourceView->GetResource(&shown);
			}
			const bool flat = shown && shown->QueryInterface(W::IID_ID3D11Texture2D, reinterpret_cast<void**>(&source)) >= 0 && source;
			if (shown) {
				shown->Release();
			}
			if (!flat) {
				a_why = "not a flat texture";
				return {};
			}
			W::D3D11_TEXTURE2D_DESC desc{};
			source->GetDesc(&desc);
			const bool bgr = desc.format == W::DXGI_FORMAT_B8G8R8A8_UNORM || desc.format == W::DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
			if (!bgr && desc.format != W::DXGI_FORMAT_R8G8B8A8_UNORM && desc.format != W::DXGI_FORMAT_R8G8B8A8_UNORM_SRGB) {
				a_why = std::format("a pixel format it does not read ({})", static_cast<int>(desc.format));
				source->Release();
				return {};
			}
			desc.usage = W::D3D11_USAGE_STAGING;
			desc.bindFlags = 0;
			desc.cpuAccessFlags = W::D3D11_CPU_ACCESS_READ;
			desc.miscFlags = 0;
			W::ID3D11Texture2D*     copy = nullptr;
			W::ID3D11DeviceContext* context = nullptr;
			device->GetImmediateContext(&context);
			Picture out;
			if (context && device->CreateTexture2D(&desc, nullptr, &copy) >= 0 && copy) {
				context->CopyResource(copy, source);
				W::D3D11_MAPPED_SUBRESOURCE mapped{};
				if (context->Map(copy, 0, W::D3D11_MAP_READ, 0, &mapped) >= 0) {
					out.width = desc.width;
					out.height = desc.height;
					out.rgb.resize(std::size_t{ out.width } * out.height * 3);
					for (std::uint32_t y = 0; y < out.height; ++y) {
						const auto row = static_cast<const std::uint8_t*>(mapped.data) + std::size_t{ y } * mapped.rowPitch;
						for (std::uint32_t x = 0; x < out.width; ++x) {
							const auto to = &out.rgb[(std::size_t{ y } * out.width + x) * 3];
							to[0] = row[x * 4 + (bgr ? 2 : 0)];
							to[1] = row[x * 4 + 1];
							to[2] = row[x * 4 + (bgr ? 0 : 2)];
						}
					}
					context->Unmap(copy, 0);
				} else {
					a_why = "the copy could not be read";
				}
			} else {
				a_why = "no copy could be made";
			}
			if (copy) {
				copy->Release();
			}
			if (context) {
				context->Release();
			}
			source->Release();
			return out;
		}

		Kept kept;  // main thread (the developer channel's commands)

		bool Save(const Picture& a_picture, std::string_view a_name)
		{
			const auto folder = SKSE::log::log_directory();
			const auto bytes = Bmp(a_picture);
			if (!folder || bytes.empty()) {
				return false;
			}
			std::ofstream file{ *folder / a_name, std::ios::binary | std::ios::trunc };
			file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
			return file.good();
		}
	}

	std::string Keep(std::string_view a_name)
	{
		std::string why;
		const auto  picture = Read(Face::TextureShown(RE::PlayerCharacter::GetSingleton()).get(), why);
		const auto  cells = CellsOf(picture);
		if (!cells) {
			return std::format("error: our own face's picture: {}", why);
		}
		if (!kept.Keep(a_name, *cells)) {
			return std::format("error: not kept: spread={:.1f} looksLike={} (it would tell nobody apart)", Spread(*cells), kept.Whose(*cells));
		}
		return std::format("kept={} spread={:.1f} all={}", a_name, Spread(*cells), kept.Size());
	}

	std::string Whose(const std::vector<std::pair<std::uint32_t, RE::NiPointer<RE::Actor>>>& a_standIns)
	{
		std::string                                          out;
		std::vector<std::pair<const void*, std::string>>     materials, textures;  // and the body each is on
		std::size_t                                          sharedMaterials = 0, sharedTextures = 0, live = 0, unread = 0, saved = 0;
		const auto look = [&](const std::string& a_who, RE::Actor* a_actor) {
			const auto  faces = Face::FacesShown(a_actor);
			std::string whose;
			for (std::size_t i = 0; i < faces.size(); ++i) {
				const auto texture = faces[i].texture.get();
				sharedMaterials += std::ranges::count(materials, static_cast<const void*>(faces[i].material), &std::pair<const void*, std::string>::first);
				materials.emplace_back(faces[i].material, a_who);
				if (texture) {
					sharedTextures += std::ranges::count(textures, static_cast<const void*>(texture), &std::pair<const void*, std::string>::first);
					textures.emplace_back(texture, a_who);
					live += texture->rendererTexture && !texture->rendererTexture->texture ? 1 : 0;
				}
				std::string why;
				const auto  picture = Read(texture, why);
				const auto  cells = CellsOf(picture);
				unread += cells ? 0 : 1;
				saved += Save(picture, i == 0 ? std::format("SkyrimCoop_face_{}.bmp", a_who) : std::format("SkyrimCoop_face_{}_{}.bmp", a_who, i)) ? 1 : 0;
				whose += (i == 0 ? "" : "+") + (cells ? kept.Whose(*cells) : std::string{ "unread" });
			}
			out += std::format("{}{}={}", out.empty() ? "" : " ", a_who, faces.empty() ? std::string{ "none" } : whose);
		};
		look("us", RE::PlayerCharacter::GetSingleton());
		auto standIns = a_standIns;
		std::ranges::sort(standIns, {}, &std::pair<std::uint32_t, RE::NiPointer<RE::Actor>>::first);
		for (const auto& [id, actor] : standIns) {
			look(std::format("p{}", id), actor.get());
		}
		return std::format("{} faces={} sharedMaterials={} sharedTextures={} live={} unread={} kept={} saved={}", out, materials.size(), sharedMaterials, sharedTextures, live, unread,
			kept.Size(), saved);
	}

	std::string Command(RE::Actor* a_standIn)
	{
		if (!a_standIn) {
			return "error: no stand-in here";
		}
		const auto  ourTexture = Face::TextureShown(RE::PlayerCharacter::GetSingleton());
		const auto  theirTexture = Face::TextureShown(a_standIn);
		std::string why;
		const auto  ours = Read(ourTexture.get(), why);
		if (!ours.Ok()) {
			return std::format("error: our own face's picture: {}", why);
		}
		const auto theirs = Read(theirTexture.get(), why);
		if (!theirs.Ok()) {
			return std::format("error: the friend's face's picture: {}", why);
		}
		const int  saved = (Save(ours, "SkyrimCoop_face_ours.bmp") ? 1 : 0) + (Save(theirs, "SkyrimCoop_face_friend.bmp") ? 1 : 0);
		const auto a = *CellsOf(ours);
		const auto b = *CellsOf(theirs);
		const auto off = Compare(a, b);
		const auto verdict = Judge(a, b);
		return std::format("same={} most={:.1f} mean={:.2f} cellsOff={}/{} ours={}x{} ourSpread={:.1f} friend={}x{} friendSpread={:.1f} shared={} saved={}{}", verdict == Verdict::kSame ? 1 : 0,
			off.most, off.mean, off.cellsOff, a.size(), ours.width, ours.height, Spread(a), theirs.width, theirs.height, Spread(b), ourTexture == theirTexture ? 1 : 0, saved,
			verdict == Verdict::kNothingShown ? " (our own face is one colour: it proves nothing)" : "");
	}
}
