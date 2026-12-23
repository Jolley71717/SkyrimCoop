#include "game/HeadShape.h"

#include "game/Face.h"
#include "game/FaceHeads.h"
#include "game/RaceMenu.h"

#include <atomic>
#include <cmath>
#include <cstring>

namespace HeadShape
{
	namespace
	{
		using Points = std::vector<ModLooks::Point>;

		FaceHeads::Copies<Shape> copies;
		std::atomic_uint64_t     shaped = 0;     // parts given a friend's points
		std::atomic_uint64_t     otherMesh = 0;  // parts of that name with another mesh here: left as they are
		std::atomic_uint64_t     ownMade = 0;    // points something else held too: the stand-in given its own

		constexpr std::size_t DRAWN_POINT = 16;  // a drawn point: x, y, z and one more (+1018B60 reads them so)

		template <class T>
		T* ExtraOf(RE::NiObjectNET* a_object, std::uintptr_t a_vtable)
		{
			for (std::uint16_t i = 0; i < a_object->GetExtraDataSize(); ++i) {
				const auto data = a_object->GetExtraDataAt(i);
				if (data && *reinterpret_cast<const std::uintptr_t*>(data) == a_vtable) {
					return static_cast<T*>(data);
				}
			}
			return nullptr;
		}

		// A mesh whose points the game moves itself, as many as it says it has; null for any other.
		RE::BSDynamicTriShape* DynamicOf(RE::NiAVObject* a_object)
		{
			const auto shape = a_object ? a_object->AsDynamicTriShape() : nullptr;
			if (!shape) {
				return nullptr;
			}
			const auto& data = shape->GetDynamicTrishapeRuntimeData();
			const auto  count = shape->GetTrishapeRuntimeData().vertexCount;
			return data.dynamicData && count > 0 && data.dataSize >= count * DRAWN_POINT ? shape : nullptr;
		}

		// One part of a built head: its drawn mesh, the points kept beside it, and the mesh it was made from.
		struct Part
		{
			std::string                      name;
			RE::BSDynamicTriShape*           drawn = nullptr;
			RE::BSFaceGenBaseMorphExtraData* kept = nullptr;
			Points                           model;
		};

		std::optional<Part> PartOf(RE::NiAVObject* a_object)
		{
			const auto drawn = DynamicOf(a_object);
			const auto kept = drawn ? ExtraOf<RE::BSFaceGenBaseMorphExtraData>(drawn, RE::VTABLE_BSFaceGenBaseMorphExtraData[0].address()) : nullptr;
			const auto from = drawn ? ExtraOf<RE::BSFaceGenModelExtraData>(drawn, RE::VTABLE_BSFaceGenModelExtraData[0].address()) : nullptr;
			const auto mesh = from && from->m_model && from->m_model->modelMeshData ? from->m_model->modelMeshData->faceShape.get() : nullptr;
			const auto model = DynamicOf(mesh);
			if (!kept || !kept->vertexData || !model) {
				return std::nullopt;
			}
			const auto count = drawn->GetTrishapeRuntimeData().vertexCount;
			if (kept->vertexCount != count || kept->modelVertexCount < count || model->GetTrishapeRuntimeData().vertexCount != count) {
				return std::nullopt;
			}
			Part part{ .name = drawn->name.c_str() ? drawn->name.c_str() : "", .drawn = drawn, .kept = kept };
			part.model.resize(count);
			auto&                      data = model->GetDynamicTrishapeRuntimeData();
			const RE::BSSpinLockGuard l{ data.lock };
			const auto                 bytes = static_cast<const std::uint8_t*>(data.dynamicData);
			for (std::size_t i = 0; i < count; ++i) {
				std::memcpy(&part.model[i], bytes + i * DRAWN_POINT, sizeof(ModLooks::Point));
			}
			return part;
		}

		static_assert(sizeof(ModLooks::Point) == sizeof(RE::NiPoint3));

		Points KeptOf(const Part& a_part)
		{
			Points points(a_part.model.size());
			std::memcpy(points.data(), a_part.kept->vertexData, points.size() * sizeof(ModLooks::Point));
			return points;
		}

		std::vector<Part> PartsOf(RE::NiAVObject* a_head)
		{
			std::vector<Part> parts;
			RE::BSVisit::TraverseScenegraphGeometries(a_head, [&](RE::BSGeometry* a_geometry) {
				if (auto part = PartOf(a_geometry)) {
					parts.push_back(std::move(*part));
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
			return parts;
		}

		// The points beside a part as its own: with something else holding them too, a copy of all of them (those past the
		// mesh's own as well, which its expressions reach for) takes their place on this part alone.
		RE::BSFaceGenBaseMorphExtraData* OwnKept(const Part& a_part)
		{
			if (a_part.kept->GetRefCount() <= 1) {
				return a_part.kept;
			}
			const auto bytes = std::size_t{ a_part.kept->modelVertexCount } * sizeof(RE::NiPoint3);
			const auto points = RE::malloc<RE::NiPoint3>(bytes);
			const auto own = points ? RE::NiExtraData::Create<RE::BSFaceGenBaseMorphExtraData>() : nullptr;
			if (!own) {
				RE::free(points);
				return nullptr;
			}
			std::memcpy(points, a_part.kept->vertexData, bytes);
			own->vertexData = points;
			own->modelVertexCount = a_part.kept->modelVertexCount;
			own->vertexCount = a_part.kept->vertexCount;
			own->SetName(a_part.kept->GetName());
			if (!a_part.drawn->RemoveExtraData(a_part.kept)) {
				own->DeleteThis();
				return nullptr;
			}
			a_part.drawn->AddExtraData(own);
			++ownMade;
			return own;
		}

		// a_shape's points of that part on it. False: the shape has none for it, or for another mesh.
		bool PutPoints(const Part& a_part, const Points& a_points);
		bool Put(const Part& a_part, const Shape& a_shape)
		{
			const auto found = std::ranges::find(a_shape, a_part.name, &ModLooks::HeadPart::name);
			if (found == a_shape.end()) {
				return false;
			}
			const auto points = ModLooks::PointsOf(*found, a_part.model);
			if (!points) {
				++otherMesh;
				return false;
			}
			return PutPoints(a_part, *points);
		}

		bool PutPoints(const Part& a_part, const Points& a_points)
		{
			const auto kept = OwnKept(a_part);
			if (!kept) {
				return false;
			}
			// engine-direct: the engine has no function that sets these points; its own sliders write them so too, +437520
			std::memcpy(kept->vertexData, a_points.data(), a_points.size() * sizeof(ModLooks::Point));
			// On the drawn mesh too, as the game does once a head is built (+43D080): its next update may be a while off.
			auto&                      data = a_part.drawn->GetDynamicTrishapeRuntimeData();
			const RE::BSSpinLockGuard l{ data.lock };
			const auto                 bytes = static_cast<std::uint8_t*>(data.dynamicData);
			for (std::size_t i = 0; i < a_points.size(); ++i) {
				std::memcpy(bytes + i * DRAWN_POINT, &a_points[i], sizeof(ModLooks::Point));
			}
			++shaped;
			return true;
		}

		// Its expression laid over the new points at its next update (+439970, the flag 0x100: every part, whatever the
		// distance; the update clears it).
		void AskExpression(RE::NiAVObject* a_head)
		{
			if (const auto face = ::netimmerse_cast<RE::BSFaceGenNiNode*>(a_head)) {
				face->GetRuntimeData().flags |= 0x100;
			}
		}
	}

	std::optional<Shape> Read(RE::Actor* a_actor, std::size_t& a_left)
	{
		a_left = 0;
		const auto head = RaceMenu::Here() ? Face::HeadNode(a_actor) : nullptr;
		if (!head) {
			return std::nullopt;
		}
		const auto parts = PartsOf(head);
		if (parts.empty()) {
			return std::nullopt;  // being built
		}
		Shape shape;
		for (const auto& part : parts) {
			if (auto made = ModLooks::HeadPartOf(part.name, part.model, KeptOf(part))) {
				shape.push_back(std::move(*made));
			} else {
				++a_left;
			}
		}
		a_left += ModLooks::FitHead(shape);
		return shape;
	}

	void Give(const RE::TESNPC* a_copy, Shape a_shape)
	{
		if (a_copy) {
			copies.Set(a_copy, a_copy->GetFormID(), std::move(a_shape));
		}
	}

	void Finish(RE::NiAVObject* a_head, const RE::BGSHeadPart* a_part, const RE::TESNPC* a_npc)
	{
		if (!a_head || !a_part || !a_npc) {
			return;
		}
		const auto shape = copies.Find(a_npc, a_npc->GetFormID());
		if (!shape || shape->empty()) {
			return;
		}
		if (const auto part = PartOf(a_head->GetObjectByName(a_part->formEditorID)); part && Put(*part, *shape)) {
			AskExpression(a_head);
		}
	}

	std::optional<std::size_t> Show(RE::Actor* a_actor, const Shape& a_shape)
	{
		const auto head = a_actor && !a_actor->IsPlayerRef() ? Face::HeadNode(a_actor) : nullptr;
		const auto parts = head ? PartsOf(head) : std::vector<Part>{};
		if (parts.empty()) {
			return std::nullopt;
		}
		std::size_t on = 0;
		for (const auto& part : parts) {
			on += Put(part, a_shape) ? 1 : 0;
		}
		if (on > 0) {
			AskExpression(head);
		}
		return on;
	}

	void Forget()
	{
		copies.Clear();
	}

	std::size_t TryOnOurs(float a_share)
	{
		const auto  head = Face::HeadNode(RE::PlayerCharacter::GetSingleton());
		std::size_t on = 0;
		for (const auto& part : head ? PartsOf(head) : std::vector<Part>{}) {
			auto points = KeptOf(part);
			for (auto& [x, y, z] : points) {
				x *= 1.0f + a_share;  // to the sides alone: nothing leaves the neck
			}
			on += PutPoints(part, points) ? 1 : 0;
		}
		if (on > 0) {
			AskExpression(head);
		}
		return on;
	}

	std::string Describe()
	{
		return std::format("headShapes={} headPartsShaped={} headPartsOtherMesh={} headPartsOwnMade={}", copies.Size(), shaped.load(), otherMesh.load(), ownMade.load());
	}

	std::string Compare(RE::Actor* a_actor, const Shape& a_shape)
	{
		const auto  head = Face::HeadNode(a_actor);
		std::size_t same = 0;
		std::size_t both = 0;
		float       most = 0.0f;
		for (const auto& part : head ? PartsOf(head) : std::vector<Part>{}) {
			const auto found = std::ranges::find(a_shape, part.name, &ModLooks::HeadPart::name);
			const auto want = found != a_shape.end() ? ModLooks::PointsOf(*found, part.model) : std::nullopt;
			if (!want) {
				continue;
			}
			++both;
			const auto off = ModLooks::Farthest(*want, KeptOf(part));
			most = (std::max)(most, off);
			same += off < 0.01f ? 1 : 0;
		}
		return std::format("headShape={}/{}of{} headOff={:.4f}", same, both, a_shape.size(), most);
	}
}
