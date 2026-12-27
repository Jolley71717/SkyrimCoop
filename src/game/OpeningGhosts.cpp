#include "game/OpeningGhosts.h"

#include "game/Face.h"
#include "game/FaceRules.h"
#include "game/Gear.h"
#include "game/GhostRules.h"
#include "game/LocalPlayer.h"
#include "game/NewGame.h"
#include "game/OutOfSight.h"
#include "game/PlayerActions.h"
#include "game/RemotePlayers.h"
#include "game/StandInRules.h"

#include <cmath>
#include <map>
#include <set>

namespace OpeningGhosts
{
	namespace
	{
		using Clock = GhostRules::Clock;
		using GhostRules::Vec;

		// The engine's attach of a reference's 3D to another's with an offset of the caller's (+304E80, ID 20312): both of its 3D
		// roots get a REFRSyncController, which puts them, and the reference's place, at target x offset each frame (+305230, ID
		// 20318). Actor::SetVehicle (+6ABC00, ID 37903) uses the same with no offset, and also names the vehicle on the actor, has
		// it sit and marks the cart as used by it: none of that is asked for here, so the ride never counts a figure.
		using AttachFn = bool (*)(RE::TESObjectREFR*, RE::TESObjectREFR*, RE::NiAVObject*, const RE::NiTransform*, bool);
		using DetachFn = void (*)(RE::TESObjectREFR*);

		// The pose our own player rides in: IdleCartPrisonerCIdle of Skyrim.esm, which the opening has them play.
		constexpr RE::FormID  RIDER_POSE = 0x000B8C4F;
		constexpr auto        POSE_AGAIN = 2s;    // asked again while it does not sit
		constexpr auto        SETTLES = 1500ms;   // seated this long before its hips are read: the pose blends in
		constexpr auto        PLACE_AGAIN = 5s;
		constexpr auto        TINT_EVERY = 1s;
		constexpr int         SOLID_MOST = 3;  // this many figures found solid: something here gives them bodies, and none is shown again

		constexpr auto        WALKS_AGAIN = 1s;  // one that walks, placed anew: another face, or back in our part of the opening
		constexpr auto        LOOKS_LOOK = 500ms;
		constexpr auto        FACE_LOOK = 1s;

		// How a figure is placed.
		enum class Way
		{
			kNone,
			kCart,
			kFoot,  // at its friend's own place
		};

		struct Figure
		{
			// What was heard
			std::optional<Protocol::PlayerState> state;
			std::uint8_t                         place = Protocol::OpeningPart::kOnFoot;
			std::optional<Clock::time_point>     heardAt;
			std::uint32_t                        race = 0;
			bool                                 female = false;
			bool                                 looksHeard = false;
			bool                                 faceHeard = false;
			Clock::time_point                    knownSince{};  // its looks first came
			// What stands here
			Way                                   way = Way::kNone;
			float                                 alpha = 1.0f;
			RE::ActorHandle                       actor;
			RE::FormID                            id = 0;
			RE::FormID                            base = 0;
			Clock::time_point                     placedAt{};
			Clock::time_point                     placeAfter{};
			GhostRules::Solid                     solid;
			const void*                           root = nullptr;      // the 3D that is attached and posed
			const void*                           cartRoot = nullptr;  // and the cart's, which it is attached to
			bool                                  dressed = false;
			bool                                  drawn = false;
			std::uint64_t                         drawnFrames = 0;
			Clock::time_point                     posedAt{};
			Clock::time_point                     tintAt{};
			std::optional<Clock::time_point>      sitsSince;
			std::optional<GhostRules::Seat>       seat;
			Vec                                   own{};  // our own place, as it was given one
			bool                                  full = false;  // the cart has no place for it
			float                                 off = 0.0f;    // its hips from where they should be, as last looked
		};
		std::map<std::uint32_t, Figure>       figures;
		std::map<std::uint32_t, std::uint8_t> farthest;  // the place last told of each (GhostRules::News); stays through a load
		Clock::time_point               nextSay{};
		Clock::time_point               nextLooks{};
		std::uint32_t                   sequence = 0;
		// What was said last of our own player, and when to say all of it again.
		std::uint8_t                              ourPlace = Protocol::OpeningPart::kOnFoot;
		GhostRules::Again                         again;
		std::optional<Protocol::PlayerLooks>      saidLooks;
		std::optional<Protocol::PlayerFace>       saidFace;
		FaceRules::Settle                         faceSettle;
		Clock::time_point                         lookAt{};  // our looks read next
		Clock::time_point                         faceAt{};
		bool                                      recording = false;
		bool                                      over = false;
		std::uint64_t                   solidBefore = 0, drawnBefore = 0, buildsBefore = 0, placed = 0;  // of figures that went
		int                             solidFigures = 0;

		// The cart our player rides (the handle Actor::SetVehicle keeps: actor +1F0, +1E8 on 1.5.97), none: they don't.
		RE::NiPointer<RE::TESObjectREFR> CartOf(RE::Actor* a_actor)
		{
			return a_actor ? RE::TESObjectREFR::LookupByHandle(a_actor->GetActorRuntimeData().unk1E8) : RE::NiPointer<RE::TESObjectREFR>{};
		}

		// Where an actor's hips are in the frame of a_frame: its own root's when none is given.
		std::optional<Vec> HipsOf(RE::Actor* a_actor, RE::NiAVObject* a_frame = nullptr)
		{
			const auto own = a_actor ? a_actor->Get3D() : nullptr;
			const auto hips = own ? own->GetObjectByName("NPC Pelvis [Pelv]") : nullptr;
			const auto root = a_frame ? a_frame : own;
			if (!hips || !(root->world.scale > 0.0f)) {
				return std::nullopt;
			}
			const auto  d = hips->world.translate - root->world.translate;
			const auto& m = root->world.rotate.entry;  // its columns are the root's axes: the way back is by them
			const float s = 1.0f / root->world.scale;
			const Vec   out{ (m[0][0] * d.x + m[1][0] * d.y + m[2][0] * d.z) * s, (m[0][1] * d.x + m[1][1] * d.y + m[2][1] * d.z) * s,
				(m[0][2] * d.x + m[1][2] * d.y + m[2][2] * d.z) * s };
			return std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z) ? std::optional{ out } : std::nullopt;
		}

		// The hips of all who ride that cart but our player, in the cart's frame: their roots are at the cart's own.
		std::vector<Vec> RidersOf(std::uint32_t a_cart)
		{
			std::vector<Vec> out;
			if (const auto lists = RE::ProcessLists::GetSingleton()) {
				for (const auto& handle : lists->highActorHandles) {
					const auto actor = handle.get();
					if (actor && !actor->IsPlayerRef() && actor->GetActorRuntimeData().unk1E8 == a_cart) {
						if (const auto hips = HipsOf(actor.get())) {
							out.push_back(*hips);
						}
					}
				}
			}
			return out;
		}

		// Its rigid bodies that are in the physics world and may meet another there. A filter with the engine's no-collision bit
		// meets nothing (+107C870).
		void CountOpen(RE::NiAVObject* a_node, std::uint32_t& a_open, int a_depth)
		{
			if (!a_node || a_depth > 32) {
				return;
			}
			if (const auto collision = a_node->collisionObject ? netimmerse_cast<RE::bhkNiCollisionObject*>(a_node->collisionObject.get()) : nullptr) {
				const auto body = collision->body ? netimmerse_cast<RE::bhkRigidBody*>(collision->body.get()) : nullptr;
				const auto hk = body ? body->GetRigidBody() : nullptr;
				if (hk && hk->world && (hk->collidable.broadPhaseHandle.collisionFilterInfo.filter & 0x4000u) == 0) {
					++a_open;
				}
			}
			if (const auto node = a_node->AsNode()) {
				for (const auto& child : node->GetChildren()) {
					CountOpen(child.get(), a_open, a_depth + 1);
				}
			}
		}

		GhostRules::Body BodyOf(RE::Actor* a_actor)
		{
			GhostRules::Body body{ .root = a_actor->Get3D(), .controller = a_actor->GetCharController() != nullptr };
			CountOpen(a_actor->Get3D(), body.open, 0);
			return body;
		}

		void Attach(RE::Actor* a_actor, RE::TESObjectREFR* a_cart, const GhostRules::Seat& a_seat)
		{
			static REL::Relocation<AttachFn> attach{ REL::RelocationID(19910, 20312) };  // +304E80; SE +2AACB0
			static REL::Relocation<DetachFn> detach{ REL::RelocationID(19911, 20313) };  // +304FD0; SE +2AAE00
			RE::NiTransform                  offset;
			const float                      c = std::cos(a_seat.turn), s = std::sin(a_seat.turn);
			offset.rotate.entry[0][0] = c;
			offset.rotate.entry[0][1] = -s;
			offset.rotate.entry[0][2] = 0.0f;
			offset.rotate.entry[1][0] = s;
			offset.rotate.entry[1][1] = c;
			offset.rotate.entry[1][2] = 0.0f;
			offset.rotate.entry[2][0] = 0.0f;
			offset.rotate.entry[2][1] = 0.0f;
			offset.rotate.entry[2][2] = 1.0f;
			offset.translate = { a_seat.offset.x, a_seat.offset.y, a_seat.offset.z };
			offset.scale = 1.0f;
			detach(a_actor);
			// As SetVehicle asks for it: the cart's own root, by its rigid body.
			if (const auto root = a_cart->Get3D(); root && !attach(a_actor, a_cart, root->AsNode(), &offset, true)) {
				logs::warn("Opening: figure {:08X} was not taken onto the cart {:08X}", a_actor->GetFormID(), a_cart->GetFormID());
			}
		}

		void PublishIds()
		{
			std::set<std::uint32_t> ids;
			for (const auto& [player, figure] : figures) {
				if (figure.id != 0) {
					ids.insert(figure.id);
				}
			}
			OutOfSight::KeepDrawn(ids);
		}

		// What stands here goes; what was heard stays.
		void Remove(std::uint32_t a_player, Figure& a_figure, std::string_view a_why)
		{
			if (a_figure.id == 0) {
				return;
			}
			const auto actor = a_figure.actor.get();
			if (actor && actor->GetFormID() == a_figure.id) {
				if (const auto root = actor->Get3D()) {
					root->SetAppCulled(true);
					static REL::Relocation<DetachFn> detach{ REL::RelocationID(19911, 20313) };  // +304FD0; SE +2AAE00
					detach(actor.get());
				}
			}
			logs::info("Opening: player {}'s figure {:08X} goes ({}): drawn for {} frames, solid in {}, its 3D new {} times", a_player, a_figure.id, a_why, a_figure.drawnFrames,
				a_figure.solid.SolidFrames(), a_figure.solid.Builds());
			RemotePlayers::GhostGoes(a_figure.id, actor.get(), a_figure.base, a_figure.placedAt);
			solidBefore += a_figure.solid.SolidFrames();
			buildsBefore += a_figure.solid.Builds();
			drawnBefore += a_figure.drawnFrames;
			Figure kept;
			kept.state = a_figure.state;
			kept.place = a_figure.place;
			kept.heardAt = a_figure.heardAt;
			kept.race = a_figure.race;
			kept.female = a_figure.female;
			kept.looksHeard = a_figure.looksHeard;
			kept.faceHeard = a_figure.faceHeard;
			kept.knownSince = a_figure.knownSince;
			kept.placeAfter = Clock::now() + (a_figure.way == Way::kFoot ? Clock::duration{ WALKS_AGAIN } : Clock::duration{ PLACE_AGAIN });
			a_figure = std::move(kept);
			PublishIds();
		}

		void Place(std::uint32_t a_player, Figure& a_figure, RE::Actor* a_ours, Way a_way)
		{
			const auto now = Clock::now();
			if (now < a_figure.placeAfter) {
				return;
			}
			a_figure.placeAfter = now + PLACE_AGAIN;
			const auto actor = a_way == Way::kFoot ? RemotePlayers::PlaceFigure(a_player, *a_figure.state) :
			                                         RemotePlayers::PlaceGhost(a_figure.race, a_figure.female, a_ours->GetPosition(), a_ours->GetAngleZ());
			if (!actor) {
				return;
			}
			a_figure.actor = actor->GetHandle();
			a_figure.id = actor->GetFormID();
			a_figure.base = actor->GetObjectReference() ? actor->GetObjectReference()->GetFormID() : 0;
			a_figure.placedAt = now;
			a_figure.way = a_way;
			a_figure.alpha = 1.0f;
			++placed;
			PublishIds();
			logs::info("Opening: player {} {} too: figure {:08X} placed", a_player, a_way == Way::kFoot ? "walks here" : "rides", a_figure.id);
		}

		// A figure on our cart. Whether it may be drawn for all but its body.
		bool TendCart(std::uint32_t a_player, Figure& a_figure, RE::Actor* a_actor, RE::TESObjectREFR* a_cart, std::uint32_t a_cartHandle, Clock::time_point a_now)
		{
			const auto root = a_actor->Get3D();
			if (root != a_figure.root) {  // new 3D has neither the attachment nor the pose
				a_figure.root = root;
				a_figure.sitsSince.reset();
				a_figure.posedAt = {};
				a_figure.cartRoot = nullptr;
			}
			if (a_cart->Get3D() != a_figure.cartRoot) {
				a_figure.cartRoot = a_cart->Get3D();
				Attach(a_actor, a_cart, a_figure.seat.value_or(GhostRules::Seat{}));
			}
			if (!a_figure.dressed) {
				// In what our own player wears there: the prisoner's clothes, whichever they are in this load order.
				if (auto looks = LocalPlayer::Looks()) {
					looks->right = looks->left = looks->ammo = looks->voice = 0;
					(void)Gear::Dress(StandInRules::GearFor(*looks), true, a_actor);
					a_figure.dressed = true;
				}
			}
			const auto hips = HipsOf(a_actor);
			if (!hips || !GhostRules::Sits(*hips)) {
				a_figure.sitsSince.reset();
				if (a_now - a_figure.posedAt >= POSE_AGAIN) {
					a_figure.posedAt = a_now;
					// Its conditions are the opening's, of our player, and not asked: the engine's own function with its fifth argument off
					// (+6F0A20, ID 39256; SE +64B140, ID 38290), as in Pairs.cpp.
					const auto pose = RE::TESForm::LookupByID<RE::TESIdleForm>(RIDER_POSE);
					const auto process = a_actor->GetActorRuntimeData().currentProcess;
					if (!pose || !process || !process->SetupSpecialIdle(a_actor, RE::DEFAULT_OBJECT::kActionIdle, pose, false, true, nullptr)) {
						logs::debug("Opening: figure {:08X} did not take the rider's pose yet", a_figure.id);
					}
				}
				return false;
			}
			a_figure.sitsSince = a_figure.sitsSince.value_or(a_now);
			if (a_now - *a_figure.sitsSince < SETTLES) {
				return false;
			}
			if (!a_figure.seat && !a_figure.full) {
				auto taken = RidersOf(a_cartHandle);
				const auto riders = taken.size();
				for (const auto& [player, other] : figures) {
					if (player != a_player && other.seat) {
						taken.push_back(other.seat->hips);
					}
				}
				// The cart's own size along its length, in its record: nobody sits past its ends.
				a_figure.seat = GhostRules::FreeSeat(*hips, taken, a_cart->GetBoundMin().y, a_cart->GetBoundMax().y);
				a_figure.full = !a_figure.seat;
				if (a_figure.full) {
					logs::info("Opening: no free place on the cart for player {} ({} others ride)", a_player, riders);
					return false;
				}
				a_figure.own = *hips;
				const auto& seat = *a_figure.seat;
				logs::info("Opening: player {}'s figure sits at ({:.0f},{:.0f},{:.0f}) of the cart, our own place ({:.0f},{:.0f},{:.0f}), {} others ride", a_player, seat.hips.x, seat.hips.y,
					seat.hips.z, hips->x, hips->y, hips->z, riders);
				for (const auto& at : taken) {
					logs::info("Opening: taken on the cart: ({:.0f},{:.0f},{:.0f})", at.x, at.y, at.z);
				}
				Attach(a_actor, a_cart, seat);
				return false;  // on its place from the next frame
			}
			if (!a_figure.seat) {
				return false;
			}
			// Where it really is in the cart, which drives on. One that is not carried along is not drawn.
			const auto at = HipsOf(a_actor, a_cart->Get3D());
			a_figure.off = at ? GhostRules::Flat(*at, a_figure.seat->hips) : GhostRules::OFF_SEAT;
			return a_figure.off < GhostRules::OFF_SEAT;
		}

		Vec AsVec(const RE::NiPoint3& a_at) { return { a_at.x, a_at.y, a_at.z }; }

		// Whether a friend on foot is to be shown by a figure here.
		bool Walks(const Figure& a_figure, const std::optional<Protocol::PlayerState>& a_ours, Clock::time_point a_now)
		{
			if (over) {
				return a_figure.way == Way::kFoot;  // it stands until its friend is seen (After)
			}
			return a_ours && a_figure.state && RemotePlayers::FiguresReady() && GhostRules::MayPlace(a_figure.looksHeard, a_figure.faceHeard, a_now - a_figure.knownSince) &&
			       GhostRules::WalksHere(ourPlace, a_figure.place, a_figure.state->cell == a_ours->cell && a_figure.state->worldspace == a_ours->worldspace,
					   { a_ours->x, a_ours->y, a_ours->z }, { a_figure.state->x, a_figure.state->y, a_figure.state->z }, a_figure.id != 0);
		}

		// A figure on its feet: seen through by how near it is and how long its friend was not heard. Whether it may be drawn.
		bool TendWalk(Figure& a_figure, RE::Actor* a_actor, RE::Actor* a_ours, Clock::time_point a_now)
		{
			const auto camera = RE::PlayerCamera::GetSingleton();
			const auto root = camera ? camera->cameraRoot.get() : nullptr;
			const auto us = AsVec(a_ours->GetPosition());
			const auto close = GhostRules::NearAlpha(GhostRules::NearestOf(AsVec(a_actor->GetPosition()), us, root ? AsVec(root->world.translate) : us));
			const auto alpha = (std::min)(close, GhostRules::QuietAlpha(a_now - *a_figure.heardAt));
			if (std::abs(alpha - a_figure.alpha) > 0.01f || (alpha != a_figure.alpha && (alpha == 0.0f || alpha == 1.0f))) {
				a_figure.alpha = alpha;
				RemotePlayers::Fade(a_actor, alpha);
			}
			return alpha > 0.0f;
		}

		void Tend(std::uint32_t a_player, Figure& a_figure, RE::Actor* a_ours, const std::optional<Protocol::PlayerState>& a_at, RE::TESObjectREFR* a_cart, Clock::time_point a_now)
		{
			const bool heard = a_figure.heardAt && a_now - *a_figure.heardAt < GhostRules::SILENT_AFTER;
			const auto way = !heard ? Way::kNone :
				a_figure.looksHeard && a_cart && a_cart->Is3DLoaded() && a_figure.place == Protocol::OpeningPart::kRiding ? Way::kCart :
				Walks(a_figure, a_at, a_now)                                                                              ? Way::kFoot :
																															Way::kNone;
			if (way == Way::kNone || (a_figure.id != 0 && a_figure.way != way)) {
				Remove(a_player, a_figure, !heard ? "no word of them" : a_figure.way == Way::kFoot ? "they are not near us in the opening any more" : !a_cart ? "our player rides no more" : "they ride no more");
				return;
			}
			if (a_figure.id == 0) {
				Place(a_player, a_figure, a_ours, way);
				return;
			}
			const auto actor = a_figure.actor.get();
			if (!actor || actor->GetFormID() != a_figure.id || actor->IsDeleted() || actor->IsDisabled() || actor->IsDead()) {
				Remove(a_player, a_figure, "the game has it no more");
				return;
			}
			if (way == Way::kFoot && !RemotePlayers::TendFigure(a_player, actor.get())) {
				Remove(a_player, a_figure, "they look otherwise now");
				return;
			}
			const auto root = actor->Get3D();
			const auto body = BodyOf(actor.get());
			const bool may = a_figure.solid.MayDraw(body);
			if (body.IsSolid()) {  // undrawn it would push all the same: it goes at once
				++solidFigures;
				logs::error("Opening: figure {:08X} is solid (controller={} open bodies={}): taken away{}", a_figure.id, body.controller ? 1 : 0, body.open,
					solidFigures >= SOLID_MOST ? ", and none is shown again" : "");
				Remove(a_player, a_figure, "it is solid");
				return;
			}
			if (!root) {
				a_figure.drawn = false;
				return;
			}
			// The engine gives a head built at run time no face tint, and it is drawn black: the neutral grey, as a stand-in on its
			// preset's own face has (RemotePlayers, TintStep), looked at again as its 3D may be made anew.
			if (way == Way::kCart && a_now >= a_figure.tintAt && Face::HasHead(actor.get())) {
				a_figure.tintAt = a_now + TINT_EVERY;
				(void)Face::Tint(actor.get(), FaceRules::TINT_GREY, nullptr);
			}
			const bool ready = way == Way::kFoot ? TendWalk(a_figure, actor.get(), a_ours, a_now) :
			                                       TendCart(a_player, a_figure, actor.get(), a_cart, a_ours->GetActorRuntimeData().unk1E8, a_now);
			a_figure.drawn = may && ready;
			if (!a_figure.drawn) {
				a_figure.solid.Undrawn();
			} else {
				++a_figure.drawnFrames;
			}
			if (root->GetAppCulled() == a_figure.drawn) {
				root->SetAppCulled(!a_figure.drawn);
			}
		}

		void Say(const SendFn& a_send, std::uint8_t a_place, bool a_reliable, std::vector<std::uint8_t> a_said)
		{
			a_send(Protocol::Encode(Protocol::OpeningPart{ 0, a_place, std::move(a_said) }), a_reliable);
		}
	}

	namespace
	{
		void Record(bool a_on)
		{
			if (std::exchange(recording, a_on) != a_on) {
				PlayerActions::Recording(a_on);
			}
		}

		// Who our player is, for a figure of them: on a change, and all of it when asked for again.
		void SayWho(const SendFn& a_send, const ModLooksFn& a_modLooks, std::uint8_t a_place, bool a_again, Clock::time_point a_now)
		{
			if (a_again) {
				saidLooks.reset();
				saidFace.reset();
				faceSettle.Reset();
				lookAt = faceAt = {};
			}
			if (a_now >= lookAt) {
				lookAt = a_now + LOOKS_LOOK;
				if (const auto looks = LocalPlayer::Looks(); looks && (looks != saidLooks || a_now >= nextLooks)) {
					nextLooks = a_now + GhostRules::LOOKS_EVERY;
					saidLooks = looks;
					Say(a_send, a_place, true, Protocol::Encode(*looks));
				}
			}
			if (a_now >= faceAt) {
				faceAt = a_now + FACE_LOOK;
				if (const auto read = LocalPlayer::HasFace() ? Face::Read() : std::nullopt) {
					if (const auto face = faceSettle.Next(*read, saidFace, Face::Editing())) {
						saidFace = face;
						Say(a_send, a_place, true, Protocol::Encode(*face));
					}
				}
			}
			a_modLooks(a_again, [&](std::vector<std::uint8_t> a_said) { Say(a_send, a_place, true, std::move(a_said)); });
		}
	}

	void Frame(const SendFn& a_send, const ModLooksFn& a_modLooks)
	{
		over = false;
		const auto now = Clock::now();
		const auto ours = RE::PlayerCharacter::GetSingleton();
		const bool inWorld = ours && LocalPlayer::InWorld();
		if (!inWorld || !NewGame::InOpening()) {
			// Over, and the server has not answered yet: those on foot stay as After has them. What was heard of each is kept, as
			// a save from inside the opening may still be loaded.
			over = inWorld;
			Record(false);
			for (auto& [player, figure] : figures) {
				if (figure.id != 0 && GhostRules::StaysPastEnd(figure.way == Way::kFoot, inWorld, false, now - *figure.heardAt)) {
					Tend(player, figure, ours, std::nullopt, nullptr, now);
				} else {
					Remove(player, figure, "our player is not in the opening");
				}
			}
			return;
		}
		const auto cart = CartOf(ours);
		const auto place = GhostRules::PlaceAt(cart != nullptr, NewGame::Stage());
		if (std::exchange(ourPlace, place) != place) {
			again.Moved();
			nextSay = {};
		}
		SayWho(a_send, a_modLooks, place, again.Due(now), now);
		auto at = LocalPlayer::Read();
		if (now >= nextSay) {
			// From the time the last was due, as in the shared world (Session): 20 a second, not 15.
			const auto every = GhostRules::StatesEvery(place);
			nextSay = now - nextSay < every ? nextSay + every : now + every;
			if (at) {
				at->sequence = ++sequence;
				at->sentMs = Protocol::SentMs(now);
				Say(a_send, place, false, Protocol::Encode(*at));
			}
		}
		Record(GhostRules::WalksAt(place));
		for (auto actions = PlayerActions::Take(); !actions.empty(); actions = PlayerActions::Take()) {
			std::erase_if(actions, [](const Protocol::PlayerAction& a_act) { return !GhostRules::Plays(a_act.event, a_act.stagger.has_value()); });
			if (!actions.empty()) {
				Say(a_send, place, true, Protocol::Encode(Protocol::PlayerActions{ std::move(actions) }));
			}
		}
		if (!RemotePlayers::GhostsReady() || !OutOfSight::Ready() || solidFigures >= SOLID_MOST) {
			return;  // what keeps a figure from touching anything is missing (said at the start): none is shown
		}
		for (auto& [player, figure] : figures) {
			Tend(player, figure, ours, at, cart.get(), now);
		}
	}

	std::string_view Heard(const Protocol::OpeningPart& a_part)
	{
		using MT = Protocol::MessageType;
		const auto type = Protocol::PeekType(a_part.said);
		if (type == MT::kPlayerState) {
			if (auto state = Protocol::DecodePlayerState(a_part.said)) {
				auto& figure = figures[a_part.playerId];
				// The channel can reorder: an older one says nothing.
				if (figure.state && static_cast<std::int32_t>(state->sequence - figure.state->sequence) <= 0 && figure.heardAt && Clock::now() - *figure.heardAt < GhostRules::SILENT_AFTER) {
					return {};
				}
				figure.state = *state;
				figure.place = a_part.place;
				figure.heardAt = Clock::now();
				again.Heard(a_part.playerId, a_part.place, ourPlace);
				if (GhostRules::WalksAt(a_part.place)) {
					RemotePlayers::FigureMoved(a_part.playerId, *state);
				}
				if (const auto news = GhostRules::News(a_part.place, farthest[a_part.playerId]); !news.empty()) {
					logs::info("Opening: player {} has come to place {} ({})", a_part.playerId, a_part.place, news);
					return news;
				}
			}
		} else if (type == MT::kPlayerLooks) {
			if (const auto looks = Protocol::DecodePlayerLooks(a_part.said)) {
				auto&      figure = figures[a_part.playerId];
				const auto race = looks->race != 0 ? looks->race : looks->faceRace;
				if (figure.looksHeard && (figure.race != race || figure.female != looks->female)) {
					Remove(a_part.playerId, figure, "they are of another race or sex now");
				}
				figure.race = race;
				figure.female = looks->female;
				figure.knownSince = figure.looksHeard ? figure.knownSince : Clock::now();
				figure.looksHeard = true;
				if (!RemotePlayers::FigureLooked(a_part.playerId, *looks)) {
					Remove(a_part.playerId, figure, "they are of another race or sex now");
				}
			}
		} else if (type == MT::kPlayerFace) {
			if (const auto face = Protocol::DecodePlayerFace(a_part.said)) {
				figures[a_part.playerId].faceHeard = true;
				RemotePlayers::FigureFaced(a_part.playerId, *face);
			}
		} else if (type == MT::kPlayerActions) {
			if (const auto acts = Protocol::DecodePlayerActions(a_part.said); acts && GhostRules::WalksAt(a_part.place)) {
				RemotePlayers::FigureActed(a_part.playerId, acts->actions);
			}
		} else if (type == MT::kModLook) {
			if (auto part = Protocol::DecodeModLookPart(a_part.said)) {
				part->player = a_part.playerId;  // the server's word on whose it is, not the message's own
				RemotePlayers::FigureModLooked(a_part.playerId, *part);
			}
		}
		return {};
	}

	namespace
	{
		// Nothing is said of our player any more, and what was is owed again.
		void Silent()
		{
			Record(false);
			farthest.clear();
			again = {};
			saidLooks.reset();
			saidFace.reset();
			faceSettle.Reset();
			ourPlace = Protocol::OpeningPart::kOnFoot;
			nextSay = nextLooks = lookAt = faceAt = {};
		}
	}

	void Left(std::uint32_t a_playerId)
	{
		again.Left(a_playerId);
		farthest.erase(a_playerId);
		if (const auto it = figures.find(a_playerId); it != figures.end() && !(over && it->second.way == Way::kFoot)) {
			Remove(it->first, it->second, "they are out of their opening");
			figures.erase(it);
			RemotePlayers::ForgetFigure(a_playerId);
		}
	}

	void Clear()
	{
		for (auto& [player, figure] : figures) {
			Remove(player, figure, "the session is over");
			RemotePlayers::ForgetFigure(player);
		}
		figures.clear();
		Silent();
		over = false;
	}

	void Over()
	{
		over = true;
		for (auto it = figures.begin(); it != figures.end();) {
			if (it->second.id != 0 && it->second.way == Way::kFoot && it->second.heardAt) {
				++it;
				continue;
			}
			Remove(it->first, it->second, "our own opening is over");
			RemotePlayers::ForgetFigure(it->first);
			it = figures.erase(it);
		}
		Silent();
	}

	void After()
	{
		if (!over || figures.empty()) {
			return;
		}
		const auto now = Clock::now();
		const auto ours = RE::PlayerCharacter::GetSingleton();
		const bool inWorld = ours && LocalPlayer::InWorld();  // not behind a loading screen, nor at the main menu
		for (auto it = figures.begin(); it != figures.end();) {
			auto& [player, figure] = *it;
			const bool seen = RemotePlayers::IsSeen(player);
			if (figure.id != 0 && GhostRules::StaysPastEnd(figure.way == Way::kFoot, inWorld, seen, now - *figure.heardAt)) {
				Tend(player, figure, ours, std::nullopt, nullptr, now);
				++it;
				continue;
			}
			Remove(player, figure, seen ? "its friend stands here now" : inWorld ? "no word of them" : "our player is out of the world");
			RemotePlayers::ForgetFigure(player);
			it = figures.erase(it);
		}
	}

	void ForgetWorld()
	{
		for (auto& [player, figure] : figures) {
			solidBefore += figure.solid.SolidFrames();
			buildsBefore += figure.solid.Builds();
			drawnBefore += figure.drawnFrames;
		}
		// What was heard of each stays: who they are is not said again for our load.
		for (auto& [player, figure] : figures) {
			Figure kept;
			kept.place = figure.place;
			kept.race = figure.race;
			kept.female = figure.female;
			kept.looksHeard = figure.looksHeard;
			kept.faceHeard = figure.faceHeard;
			kept.knownSince = figure.knownSince;
			figure = std::move(kept);
		}
		Record(false);  // what was done in the world that goes is not said in the next
		nextSay = nextLooks = {};
		PublishIds();
	}

	// A far point for `lookat`, that way in the cart's frame. Told from our player's position, as lookat turns by it: that is the
	// cart's own, not their seat.
	static std::string FarPoint(const Vec& a_way)
	{
		const auto player = RE::PlayerCharacter::GetSingleton();
		const auto cart = CartOf(player);
		const auto root = cart ? cart->Get3D() : nullptr;
		if (!root) {
			return "none";
		}
		const auto& m = root->world.rotate.entry;
		const float out = 4096.0f / (std::max)(std::hypot(a_way.x, a_way.y), 1.0f);
		const auto  at = player->GetPosition();
		return std::format("{:.0f} {:.0f}", at.x + (m[0][0] * a_way.x + m[0][1] * a_way.y) * out, at.y + (m[1][0] * a_way.x + m[1][1] * a_way.y) * out);
	}

	std::string Describe()
	{
		std::uint64_t solid = solidBefore, drawn = drawnBefore, builds = buildsBefore;
		std::size_t   shown = 0, bodies = 0;
		std::string   out;
		for (const auto& [player, figure] : figures) {
			solid += figure.solid.SolidFrames();
			builds += figure.solid.Builds();
			drawn += figure.drawnFrames;
			shown += figure.drawn ? 1 : 0;
			bodies += figure.id != 0 ? 1 : 0;
			const auto seat = figure.seat.value_or(GhostRules::Seat{});
			out += std::format(" | friend player={} id={:08X} place={} drawn={} full={} seat=({:.0f},{:.0f},{:.0f}) turn={:.2f} off={:.1f} solid={}", player, figure.id, figure.place,
				figure.drawn ? 1 : 0, figure.full ? 1 : 0, seat.hips.x, seat.hips.y, seat.hips.z, seat.turn, figure.off, figure.solid.SolidFrames());
			if (const auto actor = figure.actor.get(); actor && actor->Is3DLoaded()) {
				const auto tint = Face::TintShown(actor.get(), FaceRules::TINT_GREY, nullptr);
				out += std::format(" tintShown={}/{}", tint.set, tint.materials);
			}
			if (figure.way == Way::kFoot) {
				out += std::format(" foot=1 alpha={:.2f} {}", figure.alpha, RemotePlayers::DescribeWalk(player, figure.actor.get().get()));
			}
			if (figure.seat) {
				out += std::format(" toward=[{}] ahead=[{}]", FarPoint({ seat.hips.x - figure.own.x, seat.hips.y - figure.own.y, 0.0f }), FarPoint({ 0.0f, 1.0f, 0.0f }));
			}
		}
		return std::format("ready={} heard={} figures={} shown={} placed={} drawnFrames={} solidFrames={} builds={} physicsRefused={}",
				   RemotePlayers::GhostsReady() && OutOfSight::Ready() ? 1 : 0, figures.size(), bodies, shown, placed, drawn, solid, builds, RemotePlayers::PhysicsRefused()) +
		       out;
	}
}
