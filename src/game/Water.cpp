#include "game/Water.h"

#include "DevLine.h"
#include "game/EngineAction.h"
#include "game/NpcSync.h"
#include "game/RemotePlayers.h"
#include "game/WaterRules.h"

#include <cmath>
#include <limits>
#include <memory>
#include <mutex>
#include <numbers>

#undef GetObject  // Windows' macro; the default objects' member is meant

namespace Water
{
	namespace
	{
		using Clock = std::chrono::steady_clock;

		std::mutex          heardLock;  // the hook's thread and the main thread
		WaterRules::Recent  recent;
		WaterRules::Watch   watch;  // main thread

		std::string Joined(const std::vector<std::string>& a_names)
		{
			std::string out;
			for (const auto& name : a_names) {
				out += (out.empty() ? "" : ",") + name;
			}
			return out.empty() ? "none" : out;
		}

		// The events our player's graph took around a change (none when it never changed).
		std::string HeardAround(const std::optional<Clock::time_point>& a_at)
		{
			if (!a_at) {
				return "none";
			}
			std::scoped_lock l{ heardLock };
			return Joined(recent.Near(*a_at, WaterRules::AROUND));
		}

		std::string Ours()
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			if (!player || !player->Is3DLoaded() || !player->GetParentCell()) {
				return "ours none";
			}
			const auto  state = player->AsActorState();
			const bool  swimming = state && state->IsSwimming();
			const auto& data = player->GetActorRuntimeData();
			const bool  engineUnder = data.boolFlags.all(RE::Actor::BOOL_FLAGS::kUnderwater);
			const auto  at = player->GetPosition();
			const auto  cell = player->GetParentCell();
			const float submerged = player->GetSubmergedLevel(at.z, cell);
			const auto  water = HeightAt(at, cell);
			std::string controller = "none";
			if (const auto charController = player->GetCharController()) {
				controller = std::format("{} surface={} shoulders={} controllerWater={:.0f}", std::to_underlying(charController->context.currentState),
					charController->flags.all(RE::CHARACTER_FLAGS::kSwimAtWaterSurface) ? 1 : 0, charController->flags.all(RE::CHARACTER_FLAGS::kShouldersUnderWater) ? 1 : 0,
					charController->waterHeight);
			}
			return std::format("ours swimming={} engineSwimming={} inWater={} under={} engineUnder={} submerged={:.2f} charState={} z={:.0f} water={} depth={} pitch={:.0f} body={} waterRef={}"
							   " entered={} left={} dived={} surfaced={} heardIn={} heardOut={} heardDive={} heardSurface={}",
				swimming ? 1 : 0, data.boolBits.all(RE::Actor::BOOL_BITS::kSwimming) ? 1 : 0, data.boolBits.all(RE::Actor::BOOL_BITS::kInWater) ? 1 : 0,
				Under(player, swimming) ? 1 : 0, engineUnder ? 1 : 0, std::isfinite(submerged) ? submerged : -1.0f, controller, at.z,
				water ? std::format("{:.0f}", *water) : "none", water ? std::format("{:.0f}", *water - at.z) : "none",
				-player->GetAngleX() * 180.0f / std::numbers::pi_v<float>, BodyRiseText(player), HeldByWater(player) ? 1 : 0, watch.entered, watch.left, watch.dived, watch.surfaced, HeardAround(watch.enteredAt),
				HeardAround(watch.leftAt), HeardAround(watch.divedAt), HeardAround(watch.surfacedAt));
		}

		std::string Find(const std::vector<std::string_view>& a_words)
		{
			float radius = 4096.0f;
			if (a_words.size() > 2) {
				return "error: usage: swim find [radius]";
			}
			if (a_words.size() == 2) {
				const auto number = DevLine::Number(a_words[1]);
				if (!number || *number == 0 || *number > static_cast<std::uint64_t>(WaterRules::MAX_RADIUS)) {
					return std::format("error: a radius is 1 to {:.0f} units", WaterRules::MAX_RADIUS);
				}
				radius = static_cast<float>(*number);
			}
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto tes = RE::TES::GetSingleton();
			const auto here = player ? player->GetParentCell() : nullptr;
			if (!player || !tes || !here) {
				return "error: our player is not in the world";
			}
			if (here->IsInteriorCell()) {
				return "error: our player is inside: the search reads the land, which only the outside has";
			}
			const auto at = player->GetPosition();
			const auto depthAt = [&](float a_x, float a_y) -> std::optional<float> {
				RE::NiPoint3 point{ a_x, a_y, at.z };
				float        land = 0.0f;
				if (!tes->GetLandHeight(point, land) || !std::isfinite(land)) {
					return std::nullopt;
				}
				point.z = land + 1.0f;
				const auto water = HeightAt(point, tes->GetCell(point));
				return water ? std::optional{ *water - land } : std::nullopt;
			};
			std::size_t looked = 0;
			const auto  spot = WaterRules::FindSpot(at.x, at.y, radius, depthAt, &looked);
			if (!spot) {
				return std::format("none radius={:.0f} looked={} from=({:.0f},{:.0f})", radius, looked, at.x, at.y);
			}
			RE::NiPoint3 there{ spot->x, spot->y, at.z };
			const auto   surface = HeightAt(there, tes->GetCell(there));
			return std::format("spot=({:.0f},{:.0f}) depth={:.0f} dist={:.0f} radius={:.0f} looked={} from=({:.0f},{:.0f}) water={}", spot->x, spot->y, spot->depth,
				spot->distance, radius, looked, at.x, at.y, surface ? std::format("{:.0f}", *surface) : "none");
		}
	}

	namespace
	{
		// The swim's start or stop action alone, as SetSwimming performs it for an actor that is not the player (+6AE890:
		// ActionSwimStateChange, tried): its idles read the swimming bit and pick the graph's SwimStart or SwimStop.
		// Performed or not, and which idle it picked (animObjIdle, +0x48: written with the event by +3B9040; SE +359760, ID
		// 24104) says whether the data has a swim for this creature at all.
		WaterRules::SwimAnswer SwimAction(RE::Actor* a_actor)
		{
			using enum WaterRules::SwimAnswer;
			const auto objects = RE::BGSDefaultObjectManager::GetSingleton();
			const auto action = objects ? objects->GetObject<RE::BGSAction>(RE::DEFAULT_OBJECT::kActionSwimStateChange) : nullptr;
			const std::unique_ptr<RE::TESActionData> data{ action ? RE::TESActionData::Create() : nullptr };
			if (!data) {
				return kRefused;
			}
			data->source.reset(a_actor);
			data->action = action;
			data->priority = RE::ActionInput::Priority::kTry;
			const bool taken = data->Process();
			bool       asksSwim = false;
			const auto look = [&asksSwim](const RE::TESForm* a_idle) {
				for (auto condition = static_cast<const RE::TESIdleForm*>(a_idle)->conditions.head; condition; condition = condition->next) {
					asksSwim |= condition->data.functionData.function == RE::FUNCTION_DATA::FunctionID::kIsSwimming;
				}
			};
			for (const RE::TESIdleForm* idle = data->animObjIdle; idle; idle = idle->parentIdle) {
				look(idle);
				// those tried before it, in the order +3B78D0 goes through them
				if (const auto siblings = idle->parentIdle ? idle->parentIdle->childIdles : nullptr) {
					const auto all = siblings->begin();
					for (std::uint32_t i = 0; i < siblings->capacity() && all[i] != idle; ++i) {
						if (all[i]) {
							look(all[i]);
						}
					}
				}
			}
			const bool listed = taken || data->animObjIdle || !EngineAction::EventsOf(a_actor, RE::DEFAULT_OBJECT::kActionSwimStateChange).empty();
			return WaterRules::SwimAnswerFor(taken, listed, data->animObjIdle != nullptr, asksSwim);
		}
	}

	std::optional<float> BodyRise(RE::Actor* a_actor)
	{
		const auto root = a_actor ? a_actor->Get3D(false) : nullptr;
		if (!root) {
			return std::nullopt;
		}
		static const RE::BSFixedString pelvisName{ "NPC Pelvis [Pelv]" };
		static const RE::BSFixedString headName{ "NPC Head [Head]" };
		const auto pelvis = root->GetObjectByName(pelvisName);
		const auto head = root->GetObjectByName(headName);
		if (!pelvis || !head) {
			return std::nullopt;
		}
		const auto& p = pelvis->world.translate;
		const auto& h = head->world.translate;
		return WaterRules::BodyRise(p.x, p.y, p.z, h.x, h.y, h.z);
	}

	std::string BodyRiseText(RE::Actor* a_actor)
	{
		const auto rise = BodyRise(a_actor);
		if (!rise) {
			return "none";
		}
		return a_actor->Get3D(false)->GetFlags().any(RE::NiAVObject::Flag::kNotVisible) ? "unseen" : std::format("{:.0f}", *rise);
	}

	std::optional<float> HeightAt(const RE::NiPoint3& a_at, RE::TESObjectCELL* a_cell)
	{
		const auto tes = RE::TES::GetSingleton();
		if (!tes || !a_cell) {
			return std::nullopt;
		}
		const float height = tes->GetWaterHeight(a_at, a_cell);
		// Heights in Skyrim's worlds lie well within this; the engine's "no water" is far outside it.
		if (!std::isfinite(height) || std::abs(height) > 1.0e6f) {
			return std::nullopt;
		}
		return height;
	}

	bool HeldByWater(RE::TESObjectREFR* a_ref)
	{
		using func_t = bool (*)(RE::TESObjectREFR*);
		static REL::Relocation<func_t> isInWater{ RELOCATION_ID(19414, 19842) };  // +2F5930; SE +29B260
		return a_ref && a_ref->Is3DLoaded() && isInWater(a_ref);
	}

	SwimDone SwimPlaced(RE::Actor* a_actor, bool a_ownerSwims, WaterRules::SwimTold& a_told)
	{
		SwimDone   done;
		const auto state = a_actor ? a_actor->AsActorState() : nullptr;
		const auto cell = a_actor ? a_actor->GetParentCell() : nullptr;
		if (!state || !cell || !cell->IsAttached() || !a_actor->Get3D()) {
			return done;
		}
		RE::BSTSmartPointer<RE::BSAnimationGraphManager> graph;
		if (!a_actor->GetAnimationGraphManager(graph) || !graph) {
			return done;
		}
		const auto now = Clock::now();
		const auto controller = a_actor->GetCharController();
		const bool swimming = state->IsSwimming();
		a_told.See(a_actor->GetFormID(), graph.get(), swimming);
		// Actor::Update's own reading (SE +5E1510, ID 36452; AE +685C30, ID 37448)
		const float submerged = a_actor->GetSubmergedLevel(a_actor->GetPositionZ(), cell);
		const auto  current = controller ? static_cast<std::int32_t>(std::to_underlying(controller->context.currentState)) : WaterRules::STATE_ON_GROUND;
		const bool  support = controller && (controller->flags.underlying() & WaterRules::FLAG_SUPPORT) != 0;
		const auto  step = WaterRules::SwimFor(submerged, swimming, current, support, a_ownerSwims, a_actor->GetHeight());
		bool        held = true;
		if (step.ask != WaterRules::SwimAsk::kNothing) {
			using func_t = bool (*)(RE::Actor*, bool);
			static REL::Relocation<func_t> setSwimming{ RELOCATION_ID(36921, 37946) };  // +6AE890; SE +6083F0
			const bool start = step.ask == WaterRules::SwimAsk::kStart;
			held = setSwimming(a_actor, start);
			done.started = start && !swimming;
			done.stopped = !start && swimming;
			if (done.started || done.stopped) {
				// Not performed: SetSwimming does not say why, so it is asked once more by us, which does.
				const auto answer = held ? WaterRules::SwimAnswer::kTaken : SwimAction(a_actor);
				done.refused = answer == WaterRules::SwimAnswer::kRefused;
				done.none = answer == WaterRules::SwimAnswer::kNoSwim;
				a_told.Asked(start, answer, now);
			}
		}
		if (const bool is = state->IsSwimming(); !done.started && !done.stopped && a_told.Due(is, now)) {
			done.again = true;
			const auto answer = SwimAction(a_actor);
			done.refused = answer == WaterRules::SwimAnswer::kRefused;
			done.none = answer == WaterRules::SwimAnswer::kNoSwim;
			a_told.Asked(is, answer, now);
		}
		if (controller) {
			static_assert(offsetof(RE::bhkCharacterController, wantState) == 0x21C);
			static_assert(offsetof(RE::bhkCharacterController, fallStartHeight) == 0x240);
			if (step.want >= 0 && (step.ask != WaterRules::SwimAsk::kStop || held)) {
				controller->wantState = static_cast<RE::hkpCharacterStateType>(step.want);
			}
			if (step.fallReset) {
				controller->fallStartHeight = 0.0f;
			}
		}
		return done;
	}

	bool Under(RE::Actor* a_actor, bool a_swimming)
	{
		if (!a_actor || !a_swimming) {
			return false;
		}
		const bool engine = a_actor->GetActorRuntimeData().boolFlags.all(RE::Actor::BOOL_FLAGS::kUnderwater);
		float      submerged = std::numeric_limits<float>::quiet_NaN();
		if (!engine) {
			if (const auto cell = a_actor->GetParentCell()) {
				submerged = a_actor->GetSubmergedLevel(a_actor->GetPositionZ(), cell);
			}
		}
		return WaterRules::Under(a_swimming, engine, submerged);
	}

	void Sample()
	{
		const auto player = RE::PlayerCharacter::GetSingleton();
		if (!player || !player->Is3DLoaded() || !player->GetParentCell()) {
			watch.Forget();
			return;
		}
		const auto state = player->AsActorState();
		const bool swimming = state && state->IsSwimming();
		watch.Feed(swimming, Under(player, swimming), Clock::now());
	}

	void Heard(std::string_view a_event, Clock::time_point a_at)
	{
		std::scoped_lock l{ heardLock };
		recent.Push(std::string{ a_event }, a_at);
	}

	std::string Command(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		if (!words.empty() && words[0] == "find") {
			return Find(words);
		}
		if (!words.empty()) {
			return "error: usage: swim [find [radius]]";
		}
		return Ours() + RemotePlayers::Swim() + NpcSync::Swim();
	}
}
