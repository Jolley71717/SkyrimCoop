#include "game/WornShapes.h"

#include "ActionLog.h"
#include "Config.h"
#include "game/RaceMenu.h"

#include <algorithm>
#include <chrono>
#include <format>
#include <map>
#include <utility>

namespace WornShapes
{
	namespace
	{
		using namespace std::chrono_literals;
		using Clock = std::chrono::steady_clock;
		using BodyShapes::Point;

		constexpr auto        LOOK_EVERY = 100ms;
		constexpr auto        ASK_AGAIN = 30s;     // one not answered (they took the piece off, or the way was full)
		constexpr auto        ANSWER_AGAIN = 10s;  // the same shape to the same game
		constexpr std::size_t MOST_KEPT = 512;     // shapes kept; a body is about 100 KB, a large outfit's part half a megabyte
		constexpr auto        AT_ONCE = 4ms;       // of one frame, after which the next part waits for the next look

		// A drawn part of something worn, and where its vertices are.
		struct Part
		{
			RE::BSGeometry*           geometry = nullptr;
			RE::NiSkinInstance*       skin = nullptr;
			RE::NiSkinPartition*      partition = nullptr;
			RE::NiBinaryExtraData*    unshaped = nullptr;  // RaceMenu's copy from before its sliders, if they changed it
			BodyShapes::Vertices      vertices;            // that copy's, or the drawn ones
			std::uint64_t             who = 0;
		};

		// A part as it was last seen, so that its fingerprints are made once. It is held, so that no other can be taken for it.
		struct Seen
		{
			RE::NiPointer<RE::BSGeometry> geometry;
			const void*                   partition = nullptr;
			const void*                   unshaped = nullptr;
			BodyShapes::Print             print;
			std::uint64_t                 proof = 0;
			std::uint64_t                 refused = 0;  // a shape that can't be this mesh's

			[[nodiscard]] bool Is(const Part& a_part) const { return geometry.get() == a_part.geometry && partition == a_part.partition && unshaped == a_part.unshaped; }
		};

		struct StandIn
		{
			Clock::time_point lookAt{};
			std::vector<Seen> seen;
			bool              shaped = false;
		};

		struct Kept
		{
			std::vector<Point> points;
			std::uint64_t      becomes = 0;  // ShapeOf these: they came in 16 bits a side
			std::uint64_t      used = 0;
		};

		using MeshAndShape = std::pair<std::uint64_t, std::uint64_t>;

		std::vector<Seen>                                                              ours;
		std::map<RE::FormID, StandIn>                                                  standIns;
		std::map<MeshAndShape, Kept>                                                   kept;
		std::map<std::pair<std::uint32_t, MeshAndShape>, Clock::time_point>            asked;
		std::map<std::tuple<std::uint32_t, std::uint64_t, std::uint64_t>, Clock::time_point> answered;
		std::vector<Out>                                                               out;
		std::vector<RE::NiPointer<RE::NiSkinPartition>>                                made;  // held by us too, until nobody else does
		std::uint64_t                                                                  madeEver = 0;
		std::uint64_t                                                                  shapedEver = 0;
		std::uint64_t                                                                  askedEver = 0;
		std::uint64_t                                                                  cameEver = 0;
		std::uint64_t                                                                  sentEver = 0;
		std::uint64_t                                                                  refusedEver = 0;
		std::uint64_t                                                                  uses = 0;

		[[nodiscard]] std::uint32_t StrideOf(const RE::NiSkinPartition& a_partition)
		{
			auto desc = a_partition.partitions[0].vertexDesc;
			return desc.GetSize();
		}

		// RaceMenu's name for its copy of the vertices from before its sliders: it starts from it every time (skee64 +57C60).
		RE::NiBinaryExtraData* UnshapedOf(RE::BSGeometry& a_geometry, std::size_t a_size)
		{
			static const RE::BSFixedString NAME{ "SHAPEDATA" };
			const auto data = netimmerse_cast<RE::NiBinaryExtraData*>(a_geometry.GetExtraData(NAME));
			return data && data->data && data->size == a_size ? data : nullptr;
		}

		// Every drawn part of the armour an actor wears, their skin with it, whose vertices are kept with it.
		std::vector<Part> PartsOf(RE::Actor& a_actor)
		{
			std::vector<Part> parts;
			const auto&       biped = a_actor.GetBiped(false);
			if (!biped) {
				return parts;
			}
			std::vector<const RE::NiAVObject*> been;  // a piece on several slots is there once for each
			for (const auto& object : biped->objects) {
				const auto armour = object.item ? object.item->As<RE::TESObjectARMO>() : nullptr;
				const auto root = object.partClone.get();
				if (!armour || !root || std::ranges::contains(been, root)) {
					continue;
				}
				been.push_back(root);
				const auto file = armour->IsDynamicForm() ? nullptr : armour->GetFile(0);
				if (!file) {
					continue;
				}
				const auto piece = ModLooks::PieceOf(file->GetFilename(), armour->GetLocalFormID());
				RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* a_geometry) {
					const auto skin = a_geometry->GetGeometryRuntimeData().skinInstance.get();
					const auto partition = skin ? skin->skinPartition.get() : nullptr;
					if (!partition || partition->numPartitions == 0 || partition->vertexCount == 0 || partition->vertexCount > BodyShapes::MAX_POINTS || a_geometry->AsDynamicTriShape()) {
						return RE::BSVisit::BSVisitControl::kContinue;
					}
					using V = RE::BSGraphics::Vertex;
					const auto& first = partition->partitions[0];
					const auto  size = std::size_t{ StrideOf(*partition) } * partition->vertexCount;
					const bool  whole = std::ranges::all_of(std::views::iota(0u, partition->numPartitions), [&](std::uint32_t i) {
						const auto& one = partition->partitions[i];
						return one.buffData && one.buffData->rawVertexData && one.buffData->vertexBuffer && one.triList;
					});
					if (!whole || !first.vertexDesc.HasFlag(V::VF_VERTEX) || !first.vertexDesc.HasFlag(V::VF_UV)) {
						return RE::BSVisit::BSVisitControl::kContinue;
					}
					Part part{ .geometry = a_geometry, .skin = skin, .partition = partition, .unshaped = UnshapedOf(*a_geometry, size) };
					part.vertices.bytes = { part.unshaped ? part.unshaped->data : first.buffData->rawVertexData, size };
					part.vertices.stride = StrideOf(*partition);
					if (first.vertexDesc.HasFlag(V::VF_NORMAL)) {
						part.vertices.normal = first.vertexDesc.GetAttributeOffset(V::VA_NORMAL);
						part.vertices.tangent = first.vertexDesc.HasFlag(V::VF_TANGENT) ? first.vertexDesc.GetAttributeOffset(V::VA_BINORMAL) : 0;
					}
					if (part.vertices.Ok()) {
						BodyShapes::Digest who{ piece };
						who.Add(std::string_view{ a_geometry->name.c_str() });
						part.who = who.Value();
						parts.push_back(part);
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				});
			}
			return parts;
		}

		std::vector<std::uint16_t> TrianglesOf(const RE::NiSkinPartition& a_partition)
		{
			std::vector<std::uint16_t> triangles;
			for (std::uint32_t i = 0; i < a_partition.numPartitions; ++i) {
				const auto& one = a_partition.partitions[i];
				triangles.insert(triangles.end(), one.triList, one.triList + std::size_t{ one.triangles } * 3);
			}
			return triangles;
		}

		Seen Look(const Part& a_part)
		{
			const auto                 triangles = TrianglesOf(*a_part.partition);
			const auto                 at = a_part.partition->partitions[0].vertexDesc.GetAttributeOffset(RE::BSGraphics::Vertex::VA_TEXCOORD0);
			std::vector<std::uint32_t> places(a_part.vertices.Count());
			for (std::size_t i = 0; i < places.size(); ++i) {
				std::memcpy(&places[i], a_part.vertices.bytes.data() + i * a_part.vertices.stride + at, sizeof(std::uint32_t));
			}
			Seen seen;
			seen.geometry = RE::NiPointer{ a_part.geometry };
			seen.partition = a_part.partition;
			seen.unshaped = a_part.unshaped;
			seen.print.who = a_part.who;
			seen.print.mesh = BodyShapes::MeshOf(BodyShapes::Which::kSaid, triangles, places);
			seen.print.shape = BodyShapes::ShapeOf(BodyShapes::PointsOf(a_part.vertices));
			seen.print.points = static_cast<std::uint16_t>(places.size());
			seen.proof = BodyShapes::MeshOf(BodyShapes::Which::kProof, triangles, places);
			return seen;
		}

		// a_seen made what a_parts are, in their order: those that changed looked at anew, those gone let go.
		void LookAgain(std::vector<Seen>& a_seen, const std::vector<Part>& a_parts)
		{
			std::vector<Seen> now;
			now.reserve(a_parts.size());
			for (const auto& part : a_parts) {
				const auto had = std::ranges::find_if(a_seen, [&](const Seen& a_one) { return a_one.Is(part); });
				now.push_back(had != a_seen.end() ? *had : Look(part));
			}
			a_seen = std::move(now);
		}

		// A mesh's vertices as they are now in memory given to the graphics card, in the buffer that this mesh alone has. As
		// RaceMenu does it for its sliders (skee64 +5E210), under the renderer's lock.
		bool ToCard(REX::W32::ID3D11DeviceContext* a_context, REX::W32::ID3D11Buffer* a_buffer, std::span<const std::uint8_t> a_bytes)
		{
			namespace W = REX::W32;
			W::D3D11_BUFFER_DESC desc{};
			a_buffer->GetDesc(&desc);
			if (desc.byteWidth < a_bytes.size()) {
				return false;
			}
			if (desc.usage == W::D3D11_USAGE_DEFAULT) {
				a_context->UpdateSubresource(a_buffer, 0, nullptr, a_bytes.data(), static_cast<std::uint32_t>(a_bytes.size()), 0);
				return true;
			}
			W::D3D11_MAPPED_SUBRESOURCE mapped{};
			if (desc.usage != W::D3D11_USAGE_DYNAMIC || a_context->Map(a_buffer, 0, W::D3D11_MAP_WRITE_DISCARD, 0, &mapped) < 0) {
				return false;
			}
			std::memcpy(mapped.data, a_bytes.data(), a_bytes.size());
			a_context->Unmap(a_buffer, 0);
			return true;
		}

		class Locked
		{
		public:
			explicit Locked(REX::W32::CRITICAL_SECTION& a_section) :
				section(&a_section)
			{
				REX::W32::EnterCriticalSection(section);
			}
			~Locked() { REX::W32::LeaveCriticalSection(section); }
			Locked(const Locked&) = delete;
			Locked& operator=(const Locked&) = delete;

		private:
			REX::W32::CRITICAL_SECTION* section;
		};

		// The part drawn with a mesh of its own, a copy of the one it shares, with a_points. The shared one is not touched.
		bool GiveOwn(const Part& a_part, std::span<const Point> a_points)
		{
			const auto renderer = RE::BSGraphics::Renderer::GetSingleton();
			const auto window = renderer ? renderer->GetRuntimeData().context : nullptr;
			if (!window) {
				return false;
			}
			RE::NiPointer<RE::NiObject> copied;
			a_part.partition->CreateDeepCopy(copied);
			const auto own = netimmerse_cast<RE::NiSkinPartition*>(copied.get());
			if (!own || own == a_part.partition || own->numPartitions != a_part.partition->numPartitions || own->vertexCount != a_part.partition->vertexCount) {
				return false;
			}
			for (std::uint32_t i = 0; i < own->numPartitions; ++i) {
				const auto  mine = own->partitions[i].buffData;
				const auto  shared = a_part.partition->partitions[i].buffData;
				if (!mine || !mine->rawVertexData || !mine->vertexBuffer || mine == shared || mine->rawVertexData == shared->rawVertexData || mine->vertexBuffer == shared->vertexBuffer) {
					return false;  // not a copy of its own: nothing is written
				}
			}
			auto vertices = a_part.vertices;
			vertices.bytes = { own->partitions[0].buffData->rawVertexData, vertices.bytes.size() };
			BodyShapes::Reshape(vertices, TrianglesOf(*own), a_points);

			const Locked drawing{ renderer->GetLock() };
			const Locked skinning{ a_part.skin->lock };
			for (std::uint32_t i = 0; i < own->numPartitions; ++i) {
				const auto data = own->partitions[i].buffData;
				if (data->rawVertexData != vertices.bytes.data()) {
					// engine-direct: this stand-in's own copy, made above; the game fills a partition's vertices only from a file, +F06BD0
					std::memcpy(data->rawVertexData, vertices.bytes.data(), vertices.bytes.size());
				}
				if (!ToCard(window, data->vertexBuffer, vertices.bytes)) {
					return false;
				}
			}
			a_part.skin->skinPartition = RE::NiPointer{ own };
			made.emplace_back(own);
			++madeEver;
			return true;
		}

		void Drop()
		{
			std::erase_if(made, [](const auto& a_one) { return a_one->GetRefCount() <= 1; });
		}

		void Send(std::uint32_t a_player, ModLooks::Kind a_kind, ModLooks::Bytes&& a_bytes)
		{
			out.push_back({ a_player, a_kind, std::make_shared<const ModLooks::Bytes>(std::move(a_bytes)) });
		}

		[[nodiscard]] bool On() { return Config::Get().shareBodyShapes; }
	}

	std::vector<BodyShapes::Print> Ours()
	{
		const auto player = RE::PlayerCharacter::GetSingleton();
		if (!On() || !player || !player->Is3DLoaded()) {
			ours.clear();
			return {};
		}
		LookAgain(ours, PartsOf(*player));
		std::vector<BodyShapes::Print> prints;
		for (const auto& seen : ours) {
			prints.push_back(seen.print);
		}
		std::ranges::sort(prints, {}, &BodyShapes::Print::who);
		const auto twice = std::ranges::unique(prints, {}, &BodyShapes::Print::who);
		prints.erase(twice.begin(), twice.end());
		if (prints.size() > BodyShapes::MAX_PRINTS) {
			prints.resize(BodyShapes::MAX_PRINTS);
		}
		return prints;
	}

	void Step(std::uint32_t a_player, RE::Actor* a_standIn, const std::vector<BodyShapes::Print>& a_theirs)
	{
		if (!a_standIn || a_standIn->IsPlayerRef() || !a_standIn->Is3DLoaded()) {
			return;
		}
		auto&      mine = standIns[a_standIn->GetFormID()];
		const auto now = Clock::now();
		if (now < mine.lookAt) {
			return;
		}
		mine.lookAt = now + LOOK_EVERY;
		Drop();
		if (!On() || a_theirs.empty()) {
			mine.seen.clear();
			if (std::exchange(mine.shaped, false)) {
				ActionLog::Did("rebuild the 3D of", a_standIn);
				a_standIn->DoReset3D(false);  // as this game's files have it again
			}
			return;
		}
		const auto parts = PartsOf(*a_standIn);
		LookAgain(mine.seen, parts);
		bool sliders = false;
		const auto until = now + AT_ONCE;
		for (std::size_t i = 0; i < parts.size(); ++i) {
			auto&      seen = mine.seen[i];
			const auto theirs = std::ranges::lower_bound(a_theirs, seen.print.who, {}, &BodyShapes::Print::who);
			if (theirs == a_theirs.end() || theirs->who != seen.print.who || theirs->mesh != seen.print.mesh || theirs->points != seen.print.points ||
				theirs->shape == seen.print.shape || theirs->shape == seen.refused) {
				continue;  // another mesh, or theirs already
			}
			const MeshAndShape key{ theirs->mesh, theirs->shape };
			const auto         have = kept.find(key);
			if (have == kept.end()) {
				auto& at = asked[{ a_player, key }];
				if (now >= at) {
					at = now + ASK_AGAIN;
					Send(a_player, ModLooks::Kind::kShapeWanted, BodyShapes::EncodeWanted({ .who = theirs->who, .shape = theirs->shape, .proof = seen.proof }));
					++askedEver;
				}
				continue;
			}
			have->second.used = ++uses;
			if (have->second.becomes == seen.print.shape) {
				continue;
			}
			const auto& points = have->second.points;
			bool        given = false;
			if (Clock::now() > until) {
				break;
			}
			if (BodyShapes::Fits(BodyShapes::PointsOf(parts[i].vertices), points)) {
				if (parts[i].unshaped) {
					// What RaceMenu starts from, on this part alone: it puts the friend's sliders on top, once.
					BodyShapes::Reshape(parts[i].vertices, TrianglesOf(*parts[i].partition), points);
					given = sliders = true;
				} else {
					given = GiveOwn(parts[i], points);
				}
			}
			if (given) {
				++shapedEver;
				mine.shaped = true;
				seen.geometry = nullptr;  // looked at anew
			} else {
				++refusedEver;
				seen.refused = theirs->shape;
			}
		}
		if (sliders) {
			RaceMenu::Reshape(a_standIn);
		}
	}

	void Asked(std::uint32_t a_player, const BodyShapes::Wanted& a_wanted)
	{
		const auto player = RE::PlayerCharacter::GetSingleton();
		if (!On() || !player || !player->Is3DLoaded()) {
			return;
		}
		const auto now = Clock::now();
		std::erase_if(answered, [&](const auto& a_one) { return now >= a_one.second; });
		const auto parts = PartsOf(*player);
		LookAgain(ours, parts);
		for (std::size_t i = 0; i < parts.size(); ++i) {
			const auto& seen = ours[i];
			if (seen.print.who != a_wanted.who || seen.print.shape != a_wanted.shape || seen.proof != a_wanted.proof) {
				continue;  // taken off since, or its game hasn't the same mesh
			}
			if (answered.try_emplace({ a_player, seen.print.mesh, seen.print.shape }, now + ANSWER_AGAIN).second) {
				BodyShapes::Places places{ .mesh = seen.print.mesh, .shape = seen.print.shape, .points = BodyShapes::PointsOf(parts[i].vertices) };
				if (BodyShapes::PointsOk(places.points)) {
					Send(a_player, ModLooks::Kind::kShapePlaces, BodyShapes::EncodePlaces(places));
					++sentEver;
				}
			}
			return;
		}
	}

	void Came(std::uint32_t a_player, BodyShapes::Places&& a_places)
	{
		const MeshAndShape key{ a_places.mesh, a_places.shape };
		if (!On() || asked.erase({ a_player, key }) == 0) {
			return;  // never asked for
		}
		++cameEver;
		if (kept.size() >= MOST_KEPT) {
			kept.erase(std::ranges::min_element(kept, {}, [](const auto& a_one) { return a_one.second.used; }));
		}
		const auto becomes = BodyShapes::ShapeOf(a_places.points);
		kept.insert_or_assign(key, Kept{ std::move(a_places.points), becomes, ++uses });
	}

	std::vector<Out> TakeOut()
	{
		return std::exchange(out, {});
	}

	void Gone(RE::Actor* a_standIn)
	{
		if (a_standIn) {
			standIns.erase(a_standIn->GetFormID());
		}
	}

	void Forget()
	{
		ours.clear();
		standIns.clear();
		kept.clear();
		asked.clear();
		answered.clear();
		out.clear();
		Drop();
	}

	std::size_t TryOnOurs(float a_share)
	{
		const auto  player = RE::PlayerCharacter::GetSingleton();
		std::size_t on = 0;
		bool        sliders = false;
		for (const auto& part : PartsOf(*player)) {
			auto points = BodyShapes::PointsOf(part.vertices);
			for (auto& [x, y, z] : points) {
				x *= 1.0f + a_share;
				y *= 1.0f + a_share;
			}
			if (part.unshaped) {
				BodyShapes::Reshape(part.vertices, TrianglesOf(*part.partition), points);
				sliders = true;
				++on;
			} else {
				on += GiveOwn(part, points) ? 1 : 0;
			}
		}
		if (sliders) {
			RaceMenu::Reshape(player);
		}
		ours.clear();  // looked at anew
		return on;
	}

	std::string Describe()
	{
		Drop();
		std::size_t bytes = 0;
		for (const auto& [key, one] : kept) {
			bytes += one.points.size() * sizeof(Point);
		}
		return std::format("shapesMade={} shapesThere={} shaped={} asked={} came={} sent={} refused={} kept={} keptKB={}", madeEver, made.size(), shapedEver, askedEver, cameEver, sentEver, refusedEver,
			kept.size(), bytes / 1024);
	}
}
