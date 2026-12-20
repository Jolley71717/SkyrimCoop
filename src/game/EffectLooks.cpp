#include "game/EffectLooks.h"

#include "DevLine.h"
#include "game/EffectLookRules.h"
#include "game/NpcSync.h"
#include "game/RemotePlayers.h"
#include "net/FormsCommand.h"

#include <algorithm>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <unordered_map>
#include <utility>

namespace EffectLooks
{
	namespace
	{
		using Clock = EffectLookRules::Clock;
		using Rider = EffectLookRules::Rider;
		using Where = EffectLookRules::Where;
		using Facts = EffectLookRules::Facts;
		using Flag = RE::EffectSetting::EffectSettingData::Flag;
		using Archetype = RE::EffectSetting::Archetype;
		using Result = RE::BSContainer::ForEachResult;

		bool              active = false;
		std::uint32_t     ourId = 0;
		Clock::time_point startedAt;
		Clock::time_point nextSay;
		Clock::time_point nextTend;
		Clock::time_point nextNative;

		EffectLookRules::Said             said;    // the sets of ours said
		EffectLookRules::Wanted           wanted;  // the sets heard
		std::vector<Protocol::EffectLook> outgoing;

		// One look of ours on an actor: the engine's temporary effects it is (their unique ids; 0: none of that part), alive
		// while the engine still has them.
		struct Applied
		{
			std::uint32_t     shaderId = 0;
			std::uint32_t     artId = 0;
			bool              needShader = false;
			bool              needArt = false;
			bool              shaderAlive = false;
			bool              artAlive = false;
			Clock::time_point at;
			[[nodiscard]] bool Alive() const { return (!needShader || shaderAlive) && (!needArt || artAlive); }
		};

		// The looks of ours on one actor here.
		struct OnActor
		{
			RE::ActorHandle                    handle;
			Rider                              rider;
			const void*                        root = nullptr;  // its 3D when they were put on: a new one drops them
			bool                               refracted = false;
			std::map<std::uint32_t, Applied>   looks;
		};
		std::map<RE::FormID, OnActor> shown;

		struct Counts
		{
			std::uint64_t watched = 0, said = 0, ended = 0, gone = 0;
			std::uint64_t heard = 0, applied = 0, again = 0, kept = 0, stopped = 0, native = 0, refracted = 0, failed = 0, dropped3D = 0;
			std::uint64_t nativeEnded = 0, savedOff = 0, released = 0;
		};
		Counts counts;

		std::string lastSaid = "none";
		std::string lastHeard = "none";
		std::string lastApplied = "none";
		std::string lastNative = "none";

		Facts FactsOf(RE::ActiveEffect* a_effect)
		{
			Facts      facts;
			const auto base = a_effect ? a_effect->GetBaseObject() : nullptr;
			if (!base) {
				return facts;
			}
			facts.effect = base->GetFormID();
			facts.runtime = (facts.effect >> 24) == 0xFF;
			facts.source = a_effect->spell ? a_effect->spell->GetFormID() : 0;
			facts.inactive = a_effect->flags.any(RE::ActiveEffect::Flag::kInactive);
			facts.dispelled = a_effect->flags.any(RE::ActiveEffect::Flag::kDispelled);
			facts.invisibility = base->GetArchetype() == Archetype::kInvisibility;
			facts.persist = base->data.flags.any(Flag::kFXPersist);
			facts.noHitEffect = base->data.flags.any(Flag::kNoHitEffect);
			facts.shader = base->data.effectShader != nullptr;
			facts.art = base->data.hitEffectArt != nullptr;
			facts.elapsed = a_effect->elapsedSeconds;
			facts.duration = a_effect->duration;
			return facts;
		}

		// Each active effect on a_actor.
		template <class Fn>
		void VisitEffects(RE::Actor* a_actor, Fn&& a_fn)
		{
			const auto target = a_actor ? a_actor->AsMagicTarget() : nullptr;
			if (!target) {
				return;
			}
			target->VisitActiveEffects([&](RE::ActiveEffect* a_effect) {
				if (a_effect) {
					a_fn(a_effect);
				}
				return Result::kContinue;
			});
		}

		// The visible effects the engine has on a_actor (its own), and whether one is Invisibility.
		std::set<std::uint32_t> NativesOf(RE::Actor* a_actor, bool& a_invisible)
		{
			std::set<std::uint32_t> out;
			a_invisible = false;
			VisitEffects(a_actor, [&](RE::ActiveEffect* a_effect) {
				const auto facts = FactsOf(a_effect);
				if (EffectLookRules::Visible(facts)) {
					out.insert(facts.effect);
					a_invisible = a_invisible || facts.invisibility;
				}
			});
			return out;
		}

		std::string Hex(const std::set<std::uint32_t>& a_ids)
		{
			std::string out;
			for (const auto id : a_ids) {
				out += std::format("{}{:08X}", out.empty() ? "" : ",", id);
			}
			return out.empty() ? "none" : out;
		}

		std::string_view NameOf(Where a_where)
		{
			switch (a_where) {
			case Where::kOurs:
				return "ours";
			case Where::kStandIn:
				return "standin";
			case Where::kCopy:
				return "copy";
			default:
				return "none";
			}
		}

		// The actor that shows a rider here, and how.
		RE::NiPointer<RE::Actor> ActorFor(const Rider& a_rider, Where& a_where)
		{
			a_where = Where::kNone;
			RE::NiPointer<RE::Actor> actor;
			if (a_rider.player != 0) {
				if (a_rider.player == ourId) {
					a_where = Where::kOurs;
					return RE::NiPointer<RE::Actor>{ RE::PlayerCharacter::GetSingleton() };
				}
				actor = RemotePlayers::StandInOf(a_rider.player);
				a_where = Where::kStandIn;
			} else {
				actor = NpcSync::ActorOf(a_rider.npc);
				a_where = NpcSync::RunnerOf(a_rider.npc) == ourId ? Where::kOurs : Where::kCopy;
			}
			if (!actor || !actor->Is3DLoaded()) {
				a_where = Where::kNone;
				return nullptr;
			}
			return actor;
		}

		// ---- the engine's temporary effects of ours: alive, renewed, ended ----

		// Which of a_ids the engine still has (not finished).
		std::set<std::uint32_t> AliveOf(const std::set<std::uint32_t>& a_ids)
		{
			std::set<std::uint32_t> out;
			const auto              lists = RE::ProcessLists::GetSingleton();
			if (!lists || a_ids.empty()) {
				return out;
			}
			lists->ForEachShaderEffect([&](RE::ShaderReferenceEffect* a_effect) {
				if (a_effect && !a_effect->finished && a_ids.contains(a_effect->effectID)) {
					out.insert(a_effect->effectID);
				}
				return Result::kContinue;
			});
			lists->ForEachModelEffect([&](RE::ModelReferenceEffect* a_effect) {
				if (a_effect && !a_effect->finished && a_ids.contains(a_effect->effectID)) {
					out.insert(a_effect->effectID);
				}
				return Result::kContinue;
			});
			return out;
		}

		// The engine's temporary effects of a_renew are given another lease; those of a_end end now.
		void Touch(const std::set<std::uint32_t>& a_renew, const std::set<std::uint32_t>& a_end)
		{
			const auto lists = RE::ProcessLists::GetSingleton();
			if (!lists || (a_renew.empty() && a_end.empty())) {
				return;
			}
			const auto one = [&](RE::ReferenceEffect* a_effect) {
				if (!a_effect) {
					return Result::kContinue;
				}
				if (a_end.contains(a_effect->effectID)) {
					a_effect->finished = true;
					a_effect->lifetime = a_effect->age;
				} else if (a_renew.contains(a_effect->effectID)) {
					a_effect->lifetime = a_effect->age + EffectLookRules::LEASE;
				}
				return Result::kContinue;
			};
			lists->ForEachShaderEffect([&](RE::ShaderReferenceEffect* a_effect) { return one(a_effect); });
			lists->ForEachModelEffect([&](RE::ModelReferenceEffect* a_effect) { return one(a_effect); });
		}

		void IdsOf(const Applied& a_look, std::set<std::uint32_t>& a_out)
		{
			if (a_look.shaderId != 0) {
				a_out.insert(a_look.shaderId);
			}
			if (a_look.artId != 0) {
				a_out.insert(a_look.artId);
			}
		}

		// Every look of ours on an actor off (and its refraction): their ids to a_end.
		void TakeOff(OnActor& a_on, std::set<std::uint32_t>& a_end)
		{
			for (const auto& [effect, look] : a_on.looks) {
				IdsOf(look, a_end);
				++counts.stopped;
			}
			a_on.looks.clear();
			if (a_on.refracted) {
				a_on.refracted = false;
				if (const auto actor = a_on.handle.get()) {
					actor->SetRefraction(false, 0.0f);
				}
			}
		}

		// Puts the parts of a_effect's look a_look does not have alive on a_actor (its shader, its art): false when the
		// record is not here or nothing of it could be put on.
		bool PutOn(RE::Actor* a_actor, std::uint32_t a_effect, Applied& a_look, Clock::time_point a_now)
		{
			const auto base = RE::TESForm::LookupByID<RE::EffectSetting>(a_effect);
			if (!base) {
				return false;
			}
			a_look.needShader = base->data.effectShader != nullptr;
			a_look.needArt = base->data.hitEffectArt != nullptr;
			a_look.at = a_now;
			bool any = !a_look.needShader && !a_look.needArt;  // Invisibility alone: its refraction
			if (a_look.needShader && !a_look.shaderAlive) {
				if (const auto effect = a_actor->ApplyEffectShader(base->data.effectShader, EffectLookRules::LEASE)) {
					a_look.shaderId = effect->effectID;
					a_look.shaderAlive = true;
					any = true;
				}
			}
			if (a_look.needArt && !a_look.artAlive) {
				if (const auto effect = a_actor->ApplyArtObject(base->data.hitEffectArt, EffectLookRules::LEASE)) {
					a_look.artId = effect->effectID;
					a_look.artAlive = true;
					any = true;
				}
			}
			return any;
		}

		bool IsInvisibility(std::uint32_t a_effect)
		{
			const auto base = RE::TESForm::LookupByID<RE::EffectSetting>(a_effect);
			return base && base->GetArchetype() == Archetype::kInvisibility;
		}

		// ---- ours ----

		void SayOurs(Clock::time_point a_now)
		{
			std::vector<std::pair<Rider, RE::NiPointer<RE::Actor>>> actors;
			if (const auto player = RE::PlayerCharacter::GetSingleton()) {
				actors.emplace_back(Rider{ ourId, {} }, RE::NiPointer<RE::Actor>{ player });
			}
			for (auto& [key, actor] : NpcSync::RunActors()) {
				if (actor) {
					actors.emplace_back(Rider{ 0, key }, std::move(actor));
				}
			}
			std::set<Rider> seen;
			for (const auto& [rider, actor] : actors) {
				if (!actor->Is3DLoaded()) {
					continue;  // its end is said below (Gone)
				}
				seen.insert(rider);
				std::vector<Facts> facts;
				VisitEffects(actor.get(), [&](RE::ActiveEffect* a_effect) { facts.push_back(FactsOf(a_effect)); });
				auto effects = EffectLookRules::Pick(facts);
				if (!said.Due(rider, effects, a_now)) {
					continue;
				}
				said.Note(rider, effects, a_now);
				auto look = EffectLookRules::LookOf(rider, std::move(effects));
				if (!Protocol::EffectLookHolds(look)) {
					continue;
				}
				++(look.on ? counts.said : counts.ended);
				lastSaid = std::format("{} {}", EffectLookRules::RiderText(rider), look.on ? EffectLookRules::Text(look.effects) : "end");
				logs::info("EffectLooks: said {} ({:08X})", lastSaid, actor->GetFormID());
				outgoing.push_back(std::move(look));
			}
			counts.watched = seen.size();
			for (const auto& rider : said.Gone(seen)) {
				++counts.gone;
				outgoing.push_back(RideBook::EndOf<Protocol::EffectLook>(rider));
			}
		}

		// ---- theirs, shown here ----

		void TendActor(RE::Actor* a_actor, const Rider& a_rider, Where a_where, Clock::time_point a_now, const std::set<std::uint32_t>& a_alive, std::set<std::uint32_t>& a_renew,
			std::set<std::uint32_t>& a_end)
		{
			auto& on = shown[a_actor->GetFormID()];
			if (on.handle.get().get() != a_actor || on.rider != a_rider) {
				TakeOff(on, a_end);
				on.handle = a_actor->GetHandle();
				on.rider = a_rider;
			}
			const void* root = a_actor->Get3D();
			if (on.root != root) {
				if (!on.looks.empty()) {
					++counts.dropped3D;  // a new 3D: the looks went with the old one
				}
				for (const auto& [effect, look] : on.looks) {
					IdsOf(look, a_end);
				}
				on.looks.clear();
				on.root = root;
			}
			for (auto& [effect, look] : on.looks) {
				look.shaderAlive = look.shaderId != 0 && a_alive.contains(look.shaderId);
				look.artAlive = look.artId != 0 && a_alive.contains(look.artId);
			}
			bool       nativeInvisible = false;
			const auto natives = NativesOf(a_actor, nativeInvisible);
			const auto wants = wanted.Of(a_rider, a_now);
			std::map<std::uint32_t, EffectLookRules::Shown> ours;
			for (const auto& [effect, look] : on.looks) {
				ours[effect] = EffectLookRules::Shown{ .alive = look.Alive(), .at = look.at };
			}
			const auto plan = EffectLookRules::Judge(a_where, wants, natives, ours, a_now);
			counts.native += plan.native.size();
			for (const auto effect : plan.stop) {
				IdsOf(on.looks[effect], a_end);
				on.looks.erase(effect);
				++counts.stopped;
			}
			for (const auto effect : plan.keep) {
				IdsOf(on.looks[effect], a_renew);
				++counts.kept;
			}
			for (const auto effect : plan.apply) {
				auto&      look = on.looks[effect];
				const bool again = look.at != Clock::time_point{};
				if (PutOn(a_actor, effect, look, a_now)) {
					++(again ? counts.again : counts.applied);
					lastApplied = std::format("{:08X} on {} ({:08X}, {}){}", effect, EffectLookRules::RiderText(a_rider), a_actor->GetFormID(), NameOf(a_where), again ? " again" : "");
					if (!again) {
						logs::info("EffectLooks: put on {}", lastApplied);
					}
				} else {
					++counts.failed;
				}
			}
			bool wantedInvisible = false;
			for (const auto& want : wants) {
				if (!natives.contains(want.effect) && IsInvisibility(want.effect)) {
					wantedInvisible = true;
				}
			}
			const bool refract = EffectLookRules::Refract(a_where, wantedInvisible, nativeInvisible);
			if (refract && !on.refracted) {
				a_actor->SetRefraction(true, EffectLookRules::INVISIBLE_REFRACTION);
				on.refracted = true;
				++counts.refracted;
			} else if (!refract && on.refracted) {
				on.refracted = false;
				if (!nativeInvisible) {
					a_actor->SetRefraction(false, 0.0f);  // the engine's own invisibility keeps its own
				}
			}
		}

		void Tend(Clock::time_point a_now)
		{
			std::set<std::uint32_t> ids;
			for (const auto& [id, on] : shown) {
				for (const auto& [effect, look] : on.looks) {
					IdsOf(look, ids);
				}
			}
			const auto              alive = AliveOf(ids);
			std::set<std::uint32_t> renew;
			std::set<std::uint32_t> end;
			std::set<RE::FormID>    tended;
			for (const auto& rider : wanted.Riders()) {
				Where      where = Where::kNone;
				const auto actor = ActorFor(rider, where);
				if (!actor || !EffectLookRules::Shows(where)) {
					continue;
				}
				TendActor(actor.get(), rider, where, a_now, alive, renew, end);
				tended.insert(actor->GetFormID());
			}
			// An actor no set is shown on any more (its set ended, it went, it is ours now): its looks off.
			for (auto it = shown.begin(); it != shown.end();) {
				if (!tended.contains(it->first)) {
					TakeOff(it->second, end);
					it = shown.erase(it);
				} else {
					++it;
				}
			}
			Touch(renew, end);
		}

		// ---- the stand-ins' and copies' own effects their runners lack ----

		void EndNatives(Clock::time_point a_now)
		{
			std::vector<std::pair<Rider, RE::NiPointer<RE::Actor>>> actors;
			for (auto& [player, actor] : RemotePlayers::StandIns()) {
				if (actor) {
					actors.emplace_back(Rider{ player, {} }, std::move(actor));
				}
			}
			for (auto& [key, actor] : NpcSync::CopyActors()) {
				if (actor) {
					actors.emplace_back(Rider{ 0, key }, std::move(actor));
				}
			}
			for (const auto& [rider, actor] : actors) {
				if (!actor->Is3DLoaded() || actor->IsDead()) {
					continue;
				}
				const auto                     where = rider.player != 0 ? Where::kStandIn : Where::kCopy;
				const auto                     self = actor->GetHandle();
				std::vector<RE::ActiveEffect*> ends;
				VisitEffects(actor.get(), [&](RE::ActiveEffect* a_effect) {
					EffectLookRules::NativeFacts native{ .facts = FactsOf(a_effect), .selfCast = a_effect->caster == self };
					native.wanted = wanted.Has(rider, native.facts.effect, a_now);
					native.session = a_now - startedAt;
					if (EffectLookRules::EndNative(where, native)) {
						ends.push_back(a_effect);
					}
				});
				for (const auto effect : ends) {
					const auto base = effect->GetBaseObject();
					lastNative = std::format("{:08X} on {} ({:08X}, {})", base ? base->GetFormID() : 0, EffectLookRules::RiderText(rider), actor->GetFormID(), NameOf(where));
					logs::info("EffectLooks: ended {}: its runner's set lacks it", lastNative);
					effect->Dispel(true);
					++counts.nativeEnded;
				}
			}
		}

		// Every look of ours off (a save, the session's end).
		std::size_t TakeAllOff()
		{
			std::set<std::uint32_t> end;
			std::size_t             n = 0;
			for (auto& [id, on] : shown) {
				n += on.looks.size();
				TakeOff(on, end);
			}
			shown.clear();
			Touch({}, end);
			return n;
		}

		// ---- the developer channel ----

		std::string Report()
		{
			std::size_t looksNow = 0;
			std::size_t refractedNow = 0;
			for (const auto& [id, on] : shown) {
				looksNow += on.looks.size();
				refractedNow += on.refracted ? 1 : 0;
			}
			return std::format(
				"effects ours watched={} said={} ended={} gone={} saidNow={} | theirs heard={} sets={} actors={} looksNow={} applied={} again={} kept={} stopped={} native={} "
				"refracted={} refractedNow={} failed={} dropped3D={} | natives nativeEnded={} | savedOff={} released={}",
				counts.watched, counts.said, counts.ended, counts.gone, said.Count(), counts.heard, wanted.Count(), shown.size(), looksNow, counts.applied, counts.again, counts.kept,
				counts.stopped, counts.native, counts.refracted, refractedNow, counts.failed, counts.dropped3D, counts.nativeEnded, counts.savedOff, counts.released);
		}

		std::string List()
		{
			const auto  now = Clock::now();
			std::string out = std::format("sets={}", wanted.Count());
			for (const auto& rider : wanted.Riders()) {
				Where                   where = Where::kNone;
				const auto              actor = ActorFor(rider, where);
				std::set<std::uint32_t> ids;
				for (const auto& want : wanted.Of(rider, now)) {
					ids.insert(want.effect);
				}
				out += std::format(" | {} from={} where={} local={:08X} wanted={}", EffectLookRules::RiderText(rider), wanted.SenderOf(rider), NameOf(where), actor ? actor->GetFormID() : 0,
					Hex(ids));
			}
			return out;
		}

		std::string State(std::string_view a_word)
		{
			const auto id = FormsCommand::ParseHex(a_word);
			const auto actor = id ? RE::TESForm::LookupByID<RE::Actor>(*id) : nullptr;
			if (!actor) {
				return "usage: effects state <local id> (hex, an actor)";
			}
			std::optional<Rider> rider;
			if (actor->IsPlayerRef()) {
				rider = Rider{ ourId, {} };
			} else if (const auto player = RemotePlayers::PlayerOf(actor); player != 0) {
				rider = Rider{ player, {} };
			} else if (const auto key = NpcSync::KeyOf(actor)) {
				rider = Rider{ 0, *key };
			}
			std::set<std::uint32_t> wantedIds;
			if (rider) {
				for (const auto& want : wanted.Of(*rider, Clock::now())) {
					wantedIds.insert(want.effect);
				}
			}
			bool                    nativeInvisible = false;
			const auto              natives = NativesOf(actor, nativeInvisible);
			std::set<std::uint32_t> ours;
			std::set<std::uint32_t> ids;
			bool                    refracted = false;
			if (const auto it = shown.find(actor->GetFormID()); it != shown.end()) {
				for (const auto& [effect, look] : it->second.looks) {
					ours.insert(effect);
					IdsOf(look, ids);
				}
				refracted = it->second.refracted;
			}
			const auto alive = AliveOf(ids);
			int        shaders = 0;
			int        arts = 0;
			if (const auto it = shown.find(actor->GetFormID()); it != shown.end()) {
				for (const auto& [effect, look] : it->second.looks) {
					shaders += look.shaderId != 0 && alive.contains(look.shaderId) ? 1 : 0;
					arts += look.artId != 0 && alive.contains(look.artId) ? 1 : 0;
				}
			}
			return std::format("state id={:08X} rider={} wanted={} ours={} natives={} shader={} art={} refracted={} nativeInvisible={} loaded={} dead={}", actor->GetFormID(),
				rider ? EffectLookRules::RiderText(*rider) : "none", Hex(wantedIds), Hex(ours), Hex(natives), shaders, arts, refracted ? 1 : 0, nativeInvisible ? 1 : 0,
				actor->Is3DLoaded() ? 1 : 0, actor->IsDead() ? 1 : 0);
		}

		// Whether a spell's effect is of a kind `effects find` looks for.
		bool OfKind(std::string_view a_kind, const RE::Effect& a_effect)
		{
			const auto base = a_effect.baseEffect;
			if (!base || base->IsHostile() || base->IsDetrimental() || a_effect.GetDuration() == 0) {
				return false;
			}
			Facts facts;
			facts.effect = base->GetFormID();
			facts.invisibility = base->GetArchetype() == Archetype::kInvisibility;
			facts.persist = base->data.flags.any(Flag::kFXPersist);
			facts.noHitEffect = base->data.flags.any(Flag::kNoHitEffect);
			facts.shader = base->data.effectShader != nullptr;
			facts.art = base->data.hitEffectArt != nullptr;
			facts.duration = static_cast<float>(a_effect.GetDuration());
			const bool visible = EffectLookRules::Visible(facts);
			if (a_kind == "flesh") {
				return visible && base->GetArchetype() == Archetype::kValueModifier && base->data.primaryAV == RE::ActorValue::kDamageResist;
			}
			if (a_kind == "invisibility") {
				return facts.invisibility;
			}
			if (a_kind == "cloak") {
				return visible && base->GetArchetype() == Archetype::kCloak;
			}
			return false;
		}

		std::string Find(std::string_view a_kind)
		{
			if (a_kind != "flesh" && a_kind != "invisibility" && a_kind != "cloak" && a_kind != "plain") {
				return "usage: effects find <flesh|invisibility|cloak|plain>";
			}
			const auto data = RE::TESDataHandler::GetSingleton();
			if (!data) {
				return "none: no data";
			}
			RE::SpellItem* best = nullptr;
			std::uint32_t  bestEffect = 0;
			for (const auto spell : data->GetFormArray<RE::SpellItem>()) {
				if (!spell || (spell->GetFormID() >> 24) == 0xFF || spell->GetSpellType() != RE::MagicSystem::SpellType::kSpell ||
					spell->GetDelivery() != RE::MagicSystem::Delivery::kSelf || spell->GetCastingType() != RE::MagicSystem::CastingType::kFireAndForget) {
					continue;
				}
				std::uint32_t found = 0;
				if (a_kind == "plain") {
					// A lasting self spell that shows nothing: every effect of it unseen, one a value modifier that lasts.
					bool any = false;
					bool seen = false;
					for (const auto effect : spell->effects) {
						if (!effect || !effect->baseEffect) {
							continue;
						}
						const auto base = effect->baseEffect;
						if (OfKind("flesh", *effect) || OfKind("invisibility", *effect) || OfKind("cloak", *effect) ||
							(base->data.flags.any(Flag::kFXPersist) && (base->data.effectShader || base->data.hitEffectArt))) {
							seen = true;
						}
						if (!any && !base->IsHostile() && !base->IsDetrimental() && base->GetArchetype() == Archetype::kValueModifier && effect->GetDuration() > 0) {
							any = true;
							found = base->GetFormID();
						}
					}
					if (seen || !any) {
						found = 0;
					}
				} else {
					for (const auto effect : spell->effects) {
						if (effect && OfKind(a_kind, *effect)) {
							found = effect->baseEffect->GetFormID();
							break;
						}
					}
				}
				if (found != 0 && (!best || spell->GetFormID() < best->GetFormID())) {
					best = spell;
					bestEffect = found;
				}
			}
			if (!best) {
				return std::format("none: no {} self spell", a_kind);
			}
			return std::format("found kind={} spell={:08X} effect={:08X} name={}", a_kind, best->GetFormID(), bestEffect, best->GetName() ? best->GetName() : "");
		}
	}

	void Started(std::uint32_t a_ourId)
	{
		ourId = a_ourId;
		startedAt = Clock::now();
		nextSay = nextTend = nextNative = startedAt;
		active = true;
	}

	void Frame(const SendFn& a_send)
	{
		if (!active) {
			return;
		}
		const auto now = Clock::now();
		if (now >= nextSay) {
			nextSay = now + EffectLookRules::SAY_EVERY;
			SayOurs(now);
		}
		if (now >= nextTend) {
			nextTend = now + EffectLookRules::TEND_EVERY;
			Tend(now);
		}
		if (now >= nextNative) {
			nextNative = now + EffectLookRules::NATIVE_EVERY;
			EndNatives(now);
		}
		if (!outgoing.empty()) {
			for (auto& msg : EffectLookRules::Batch(std::move(outgoing))) {
				a_send(Protocol::Encode(msg), true);
			}
			outgoing.clear();
		}
	}

	void Heard(const Protocol::EffectLooks& a_msg)
	{
		if (!active) {
			return;
		}
		++counts.heard;
		wanted.Heard(a_msg, Clock::now());
		if (!a_msg.looks.empty()) {
			const auto& look = a_msg.looks.back();
			lastHeard = std::format("{} {} from={}{}", EffectLookRules::RiderText(RideBook::RiderOf(look)), look.on ? EffectLookRules::Text(look.effects) : "end", a_msg.sender,
				a_msg.full ? " full" : "");
		}
	}

	void Left(std::uint32_t a_playerId)
	{
		wanted.Left(a_playerId);  // the next tend takes their looks off
	}

	void Clear()
	{
		TakeAllOff();
		wanted.Clear();
		said.Clear();
		outgoing.clear();
		active = false;
		ourId = 0;
	}

	void ForgetWorld()
	{
		shown.clear();  // their actors went with the world
		// What we said of the old world's actors ends (the new one's are said afresh).
		for (const auto& rider : said.Gone({})) {
			outgoing.push_back(RideBook::EndOf<Protocol::EffectLook>(rider));
		}
	}

	void BeforeSave()
	{
		const auto n = TakeAllOff();
		counts.savedOff += n;
		if (n != 0) {
			logs::info("EffectLooks: {} looks taken off for the save (put on again after)", n);
		}
	}

	void Release(RE::Actor* a_actor)
	{
		if (!a_actor) {
			return;
		}
		const auto it = shown.find(a_actor->GetFormID());
		if (it == shown.end()) {
			return;
		}
		std::set<std::uint32_t> end;
		TakeOff(it->second, end);
		shown.erase(it);
		Touch({}, end);
		++counts.released;
	}

	std::string Command(std::string_view a_args)
	{
		const auto words = DevLine::Words(a_args);
		if (words.empty()) {
			return Report();
		}
		if (words[0] == "last") {
			return std::format("said {} | heard {} | applied {} | native {}", lastSaid, lastHeard, lastApplied, lastNative);
		}
		if (words[0] == "list") {
			return List();
		}
		if (words[0] == "state" && words.size() == 2) {
			return State(words[1]);
		}
		if (words[0] == "find" && words.size() == 2) {
			return Find(words[1]);
		}
		return "usage: effects [last | list | state <local id> | find <flesh|invisibility|cloak|plain>]";
	}
}
