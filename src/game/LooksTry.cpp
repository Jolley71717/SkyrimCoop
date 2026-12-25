#include "game/LooksTry.h"

#include "ActionLog.h"
#include "BodyShapes.h"
#include "game/Face.h"
#include "game/HeadShape.h"
#include "game/RaceMenu.h"
#include "game/RemotePlayers.h"
#include "game/WornShapes.h"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <format>
#include <map>
#include <optional>
#include <vector>

namespace LooksTry
{
	namespace
	{
		std::optional<float> Number(std::string_view a_word)
		{
			float value = 0.0f;
			const auto [end, error] = std::from_chars(a_word.data(), a_word.data() + a_word.size(), value);
			return error == std::errc{} && end == a_word.data() + a_word.size() && std::isfinite(value) ? std::optional{ value } : std::nullopt;
		}

		// One drawn shape: where its points are and what it is drawn with.
		struct Drawn
		{
			std::vector<BodyShapes::Point> points;
			std::string                    texture;
			std::array<float, 3>           tint{};
			std::array<float, 3>           glow{};
			float                          glowStrength = 0.0f;
			float                          alpha = 0.0f;
			bool                           clear = false;  // see-through by its file (an alpha property)
		};

		Drawn Look(RE::BSGeometry& a_geometry)
		{
			Drawn      out;
			auto&      data = a_geometry.GetGeometryRuntimeData();
			const auto skin = data.skinInstance.get();
			const auto partition = skin ? skin->skinPartition.get() : nullptr;
			if (partition && partition->numPartitions > 0 && partition->partitions[0].buffData && partition->partitions[0].buffData->rawVertexData && !a_geometry.AsDynamicTriShape()) {
				auto                 desc = partition->partitions[0].vertexDesc;
				BodyShapes::Vertices vertices;
				vertices.stride = desc.GetSize();
				vertices.bytes = { partition->partitions[0].buffData->rawVertexData, std::size_t{ desc.GetSize() } * partition->vertexCount };
				if (vertices.Ok()) {
					out.points = BodyShapes::PointsOf(vertices);
				}
			}
			out.clear = data.alphaProperty != nullptr;
			const auto lighting = data.shaderProperty ? ::netimmerse_cast<RE::BSLightingShaderProperty*>(data.shaderProperty.get()) : nullptr;
			if (!lighting || !lighting->material) {
				return out;
			}
			if (lighting->emissiveColor) {
				out.glow = { lighting->emissiveColor->red, lighting->emissiveColor->green, lighting->emissiveColor->blue };
			}
			out.glowStrength = lighting->emissiveMult;
			const auto material = static_cast<RE::BSLightingShaderMaterialBase*>(lighting->material);
			out.alpha = material->materialAlpha;
			if (material->diffuseTexture) {
				out.texture = material->diffuseTexture->name.c_str() ? material->diffuseTexture->name.c_str() : "";
			}
			const auto tint = [&](const RE::NiColor& a_color) { out.tint = { a_color.red, a_color.green, a_color.blue }; };
			switch (material->GetFeature()) {
			case RE::BSShaderMaterial::Feature::kFaceGenRGBTint:
				tint(static_cast<RE::BSLightingShaderMaterialFacegenTint*>(material)->tintColor);
				break;
			case RE::BSShaderMaterial::Feature::kHairTint:
				tint(static_cast<RE::BSLightingShaderMaterialHairTint*>(material)->tintColor);
				break;
			default:
				break;
			}
			return out;
		}

		// Every shape an actor is drawn with in third person, but what it holds, by its name and which of that name it is.
		std::map<std::string, Drawn> All(RE::Actor& a_actor)
		{
			std::map<std::string, Drawn> all;
			std::vector<const RE::NiAVObject*> held;
			if (const auto& biped = a_actor.GetBiped(false)) {
				for (const auto& object : biped->objects) {
					if (object.partClone && !(object.item && object.item->As<RE::TESObjectARMO>())) {
						held.push_back(object.partClone.get());
					}
				}
			}
			const auto isHeld = [&](const RE::NiAVObject* a_object) {
				for (; a_object; a_object = a_object->parent) {
					if (std::ranges::find(held, a_object) != held.end()) {
						return true;
					}
				}
				return false;
			};
			if (const auto root = a_actor.Get3D(false)) {
				RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* a_geometry) {
					if (isHeld(a_geometry)) {
						return RE::BSVisit::BSVisitControl::kContinue;
					}
					const std::string name = a_geometry->name.c_str() ? a_geometry->name.c_str() : "";
					int               n = 0;
					while (!all.try_emplace(std::format("{}#{}", name, n)).second) {
						++n;
					}
					all[std::format("{}#{}", name, n)] = Look(*a_geometry);
					return RE::BSVisit::BSVisitControl::kContinue;
				});
			}
			return all;
		}

		// The shapes RaceMenu made for pictures on the skin that are really on each body ("Body [Ovl0]"), and those with a picture of
		// their own. What RaceMenu keeps in its lists says nothing of that: without its files it makes no shape, and says nothing.
		// `listed`: the actor is on RaceMenu's list of those with pictures.
		std::string PictureShapes()
		{
			const auto of = [](RE::Actor& a_actor) {
				std::size_t count = 0;
				std::string drawn;
				for (const auto& [name, shape] : All(a_actor)) {
					if (!name.contains("[Ovl") && !name.contains("[SOvl")) {
						continue;
					}
					++count;
					constexpr std::string_view EMPTY = "default.dds";  // what a slot is drawn with until a picture is chosen
					const auto&                path = shape.texture;
					if (!path.empty() && (path.size() < EMPTY.size() || _stricmp(path.c_str() + path.size() - EMPTY.size(), EMPTY.data()) != 0)) {
						drawn += std::format(" [{} {} alpha={:.2f}]", name, path, shape.alpha);
					}
				}
				return std::format("{}{}{}", count, RaceMenu::HasPictures(&a_actor) ? " listed" : "", drawn);
			};
			const auto  player = RE::PlayerCharacter::GetSingleton();
			std::string out = std::format("shapes ours={}", player ? of(*player) : "0");
			for (const auto& [id, actor] : RemotePlayers::StandIns()) {
				out += std::format(" | p{}={}", id, of(*actor));
			}
			return out;
		}

		std::map<std::string, float> Sizes(RE::Actor& a_actor)
		{
			std::map<std::string, float> sizes;
			if (const auto root = a_actor.Get3D(false)) {
				RE::BSVisit::TraverseScenegraphObjects(root, [&](RE::NiAVObject* a_object) {
					if (a_object->AsNode() && a_object != root && a_object->name.c_str() && *a_object->name.c_str()) {
						sizes.try_emplace(a_object->name.c_str(), a_object->local.scale);
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				});
			}
			return sizes;
		}

		bool Close(const std::array<float, 3>& a_one, const std::array<float, 3>& a_other)
		{
			return std::ranges::equal(a_one, a_other, [](float a, float b) { return std::fabs(a - b) < 0.01f; });
		}

		// Why two shapes are not drawn alike; empty: they are.
		std::string Differs(const Drawn& a_ours, const Drawn& a_theirs)
		{
			std::string why;
			if (a_ours.points.size() != a_theirs.points.size()) {
				why += std::format("points:{}/{},", a_ours.points.size(), a_theirs.points.size());
			} else {
				float most = 0.0f;
				for (std::size_t i = 0; i < a_ours.points.size(); ++i) {
					for (std::size_t axis = 0; axis < 3; ++axis) {
						most = (std::max)(most, std::fabs(a_ours.points[i][axis] - a_theirs.points[i][axis]));
					}
				}
				if (most > 0.05f) {
					why += std::format("shape:{:.2f},", most);
				}
			}
			why += _stricmp(a_ours.texture.c_str(), a_theirs.texture.c_str()) != 0 ? std::format("texture:{}/{},", a_ours.texture, a_theirs.texture) : "";
			why += !Close(a_ours.tint, a_theirs.tint) ? "tint," : "";
			why += !Close(a_ours.glow, a_theirs.glow) || std::fabs(a_ours.glowStrength - a_theirs.glowStrength) > 0.01f ? "glow," : "";
			why += std::fabs(a_ours.alpha - a_theirs.alpha) > 0.01f ? "alpha," : "";
			why += a_ours.clear != a_theirs.clear ? "clear," : "";
			return why;
		}

		std::string Compare()
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto standIns = RemotePlayers::StandIns();
			if (!player || !player->Get3D(false) || standIns.empty()) {
				return "error: our player's body and a friend's stand-in are wanted";
			}
			const auto  ours = All(*player);
			const auto  ourSizes = Sizes(*player);
			std::string out;
			for (const auto& [id, actor] : standIns) {
				const auto  theirs = All(*actor);
				const auto  theirSizes = Sizes(*actor);
				std::size_t same = 0, other = 0, lacks = 0, extra = 0, sizesSame = 0, sizesOther = 0, moved = 0;
				std::string names;
				const auto  say = [&](const std::string& a_name, const std::string& a_why) {
					if (names.size() < 700) {
						names += std::format(" [{} {}]", a_name, a_why);
					}
				};
				for (const auto& [name, drawn] : ours) {
					const auto it = theirs.find(name);
					if (it == theirs.end()) {
						++lacks;
						say(name, "not there");
						continue;
					}
					moved += drawn.points.empty() ? 0 : 1;
					const auto why = Differs(drawn, it->second);
					++(why.empty() ? same : other);
					if (!why.empty()) {
						say(name, why);
					}
				}
				for (const auto& [name, drawn] : theirs) {
					if (!ours.contains(name)) {
						++extra;
						say(name, "only there");
					}
				}
				for (const auto& [name, size] : ourSizes) {
					if (const auto it = theirSizes.find(name); it != theirSizes.end()) {
						const bool alike = std::fabs(it->second - size) < 0.002f;
						++(alike ? sizesSame : sizesOther);
						if (!alike) {
							say(name, std::format("size:{:.3f}/{:.3f}", size, it->second));
						}
					}
				}
				std::size_t left = 0;
				const auto  head = HeadShape::Read(player, left);
				out += std::format("{}p{} drawnSame={} drawnOther={} lacks={} extra={} withPoints={} bonesSame={} bonesOther={} {}{}", out.empty() ? "" : " | ", id, same, other, lacks, extra, moved, sizesSame,
					sizesOther, head ? HeadShape::Compare(actor.get(), *head) : "headShape=none", names);
			}
			return out;
		}

		// Every armour of a plugin given to our player and put on: an outfit in as many pieces as a body has slots.
		std::string Wear(RE::PlayerCharacter& a_player, std::string_view a_plugin)
		{
			const auto  data = RE::TESDataHandler::GetSingleton();
			const auto  file = data ? data->LookupModByName(a_plugin) : nullptr;
			const auto  manager = RE::ActorEquipManager::GetSingleton();
			std::size_t on = 0;
			if (!file || !manager) {
				return "error: no such plugin loaded";
			}
			for (const auto armour : data->GetFormArray<RE::TESObjectARMO>()) {
				if (armour && armour->GetFile(0) == file && armour->GetPlayable()) {
					ActionLog::Did("give an item to", a_player);
					a_player.AddObjectToContainer(armour, nullptr, 1, nullptr);
					ActionLog::Did("equip", a_player);
					manager->EquipObject(&a_player, armour);
					++on;
				}
			}
			return std::format("wears={}", on);
		}

		// A head part, by its editor's name, on our player in place of theirs of its kind.
		std::string Part(RE::PlayerCharacter& a_player, std::string_view a_name)
		{
			const auto data = RE::TESDataHandler::GetSingleton();
			const auto base = a_player.GetActorBase();
			if (data && base) {
				for (const auto part : data->GetFormArray<RE::BGSHeadPart>()) {
					if (part && part->formEditorID.c_str() && a_name == part->formEditorID.c_str()) {
						base->ChangeHeadPart(part);
						ActionLog::Did("rebuild the 3D of", a_player);
						a_player.DoReset3D(true);
						return std::format("part={:08X} type={}", part->GetFormID(), part->type.underlying());
					}
				}
			}
			return "error: no such head part";
		}

		// Everyone near but our player, each with a fingerprint of all they are drawn with but the pose.
		std::map<RE::FormID, std::uint64_t> Prints()
		{
			std::map<RE::FormID, std::uint64_t> prints;
			const auto                          lists = RE::ProcessLists::GetSingleton();
			if (!lists) {
				return prints;
			}
			for (const auto& handle : lists->highActorHandles) {
				const auto actor = handle.get();
				if (!actor || actor->IsPlayerRef() || !actor->Get3D(false)) {
					continue;
				}
				BodyShapes::Digest digest{ 1 };
				for (const auto& [name, drawn] : All(*actor)) {
					digest.Add(std::string_view{ name });
					digest.Add(static_cast<std::uint32_t>(BodyShapes::ShapeOf(drawn.points)));
					digest.Add(std::string_view{ drawn.texture });
					for (const float value : { drawn.tint[0], drawn.tint[1], drawn.tint[2] }) {
						digest.Add(std::bit_cast<std::uint32_t>(value));
					}
				}
				std::size_t left = 0;
				if (const auto head = HeadShape::Read(actor.get(), left)) {
					for (const auto byte : ModLooks::EncodeHead(*head)) {
						digest.Add(static_cast<std::uint32_t>(byte));
					}
				}
				prints[actor->GetFormID()] = digest.Value();
			}
			return prints;
		}

		std::map<RE::FormID, std::uint64_t> watched;

		std::string Watched()
		{
			const auto  now = Prints();
			std::size_t same = 0, changed = 0, standIns = 0;
			std::string names;
			for (const auto& [id, print] : watched) {
				const auto it = now.find(id);
				if (it == now.end()) {
					continue;
				}
				standIns += std::ranges::any_of(RemotePlayers::StandIns(), [&](const auto& a_one) { return a_one.second->GetFormID() == id; }) ? 1 : 0;
				++(it->second == print ? same : changed);
				if (it->second != print) {
					names += std::format(" {:08X}", id);
				}
			}
			return std::format("watched={} same={} changed={} standIns={}{}", watched.size(), same, changed, standIns, names);
		}
	}

	std::string Command(std::span<const std::string_view> a_words)
	{
		const auto what = a_words.front();
		if (what == "compare" && a_words.size() == 1) {
			return Compare();
		}
		if (what == "shapes" && a_words.size() == 1) {
			return PictureShapes();
		}
		if (what == "watch" && a_words.size() == 1) {
			watched = Prints();
			return std::format("watching={}", watched.size());
		}
		if (what == "watched" && a_words.size() == 1) {
			return Watched();
		}
		const auto player = RE::PlayerCharacter::GetSingleton();
		if (!player || !player->Is3DLoaded()) {
			return "error: our player is not there";
		}
		if (what == "wear" && a_words.size() == 2) {
			return Wear(*player, a_words[1]);
		}
		if (what == "part" && a_words.size() == 2) {
			return Part(*player, a_words[1]);
		}
		if (what == "head" || what == "swell") {
			const auto amount = a_words.size() == 2 ? Number(a_words[1]) : std::nullopt;
			if (!amount || std::fabs(*amount) > 0.5f) {
				return "error: usage: modlooks head | swell <a share, -0.5 to 0.5>";
			}
			return what == "head" ? std::format("parts={}", HeadShape::TryOnOurs(*amount)) : std::format("meshes={}", WornShapes::TryOnOurs(*amount));
		}
		return RaceMenu::TryOnOurs(a_words);
	}
}
