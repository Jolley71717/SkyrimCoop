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
			if (!rendered || !rendered->texture) {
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
			if (rendered->texture->QueryInterface(W::IID_ID3D11Texture2D, reinterpret_cast<void**>(&source)) < 0 || !source) {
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
