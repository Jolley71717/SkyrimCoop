#include "game/RemotePlayers.h"

#include "ActionLog.h"
#include "BodyShapes.h"
#include "FormIds.h"
#include "ModLooks.h"
#include "Protocol.h"
#include "game/Face.h"
#include "game/FaceRules.h"
#include "game/Gear.h"
#include "game/HeadShape.h"
#include "game/RaceMenu.h"
#include "game/RemotePlayersParts.h"
#include "game/RideRules.h"
#include "game/Riding.h"
#include "game/StandInRules.h"
#include "game/WornShapes.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <format>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

// What a stand-in looks like: its face, tint and looks from mods, what it wears and holds, and whether that is drawn. The main
// thread, but for what the hooks ask of the drawn ones (drawnLock).
namespace RemotePlayers
{
	inline namespace Parts
	{
		// What a stand-in holds is read back this often (Gear::Check), and dressed again when it is not what its friend
		// holds, no sooner than REDRESS_COOL after the last time (a hand the game will not fill is not asked every second).
		constexpr auto CHECK_EVERY = 1s;
		constexpr auto REDRESS_COOL = 5s;

		std::optional<StandInRules::Weapon> WeaponOf(RE::Actor* a_actor)
		{
			const auto state = a_actor ? a_actor->AsActorState() : nullptr;
			return state ? std::optional{ static_cast<StandInRules::Weapon>(std::to_underlying(state->GetWeaponState())) } : std::nullopt;
		}

		std::atomic<int>                heldOff{ 0 };
		std::mutex                      drawnLock;
		StandInRules::DrawnOut          drawnIds;  // stand-ins whose friend has the weapon, spells or fists out (HoldsOffSheathe)

		std::optional<EquipLoad> EquipLoadOf(RE::Actor* a_actor)
		{
			const auto process = a_actor ? a_actor->GetActorRuntimeData().currentProcess : nullptr;
			const auto data = process ? process->middleHigh : nullptr;
			if (!data) {
				return std::nullopt;
			}
			return EquipLoad{ data->unk1F8, data->unk1FA, data->unk304, data->unk306 };
		}

		// Faces (Face.h): stand-ins whose friend's face was given up for no head or for ours gone, the stand-ins given
		// their preset back as their base on the way out (so no save ever holds one standing on a copy), and our own
		// head asked back once, a while after a stand-in seemed to take it.
		std::uint64_t                    facesGivenUp = 0;
		std::uint64_t                    oursGivenUp = 0;
		std::optional<Clock::time_point> repairOursAt;
		bool                             oursRepaired = false;

		// Said in each update that shows a friend's state, of a stand-in and of a figure: whether they have it out. The engine tells
		// an actor with no fight to put its weapon away in every update of its process (+704C70, ID 39637, whichever update it gets
		// itself), and what turns that away (ActionHook, HoldsOffSheathe) asks this.
		void NoteDrawn(RE::Actor* a_actor, bool a_drawn)
		{
			std::scoped_lock held{ drawnLock };
			drawnIds.Shown(a_actor->GetFormID(), a_drawn);
		}

		// Whether its friend's face goes on a stand-in of the race it is shown with (FaceRules::Fits), and the face it should show
		// then (its hash; 0: the preset's). The wanted face leaves out a full copy book: a stand-in placed with its preset's
		// face for that reason is not placed again and again.
		FaceRules::Fit FitOf(const Remote& a_remote, const RE::TESNPC* a_preset, bool a_full)
		{
			return FaceRules::Fits(a_remote.face, a_remote.shownAs ? a_remote.shownAs->race : 0, a_preset && a_preset->IsFemale(), a_remote.faceGivenUp, a_full);
		}

		std::uint32_t WantedFace(const Remote& a_remote, const RE::TESNPC* a_preset)
		{
			return FitOf(a_remote, a_preset, false) == FaceRules::Fit::kOwn ? FaceRules::Hash(*a_remote.face) : 0;
		}

		// Whether an actor stands on that copy: a stand-in here, or one on its way out whose 3D may still be built from it.
		bool CopyInUse(const RE::TESNPC* a_copy)
		{
			const auto on = [&](const auto& a_entry) { return a_entry.second.copy == a_copy; };
			return std::ranges::any_of(players, on) || std::ranges::any_of(figures, on) ||
			       std::ranges::any_of(graveyard, [&](const Grave& a_grave) { return a_grave.copy == a_copy; });
		}

		// What it is placed from: its preset, or the copy of it with its friend's face.
		RE::TESNPC* BaseWithFace(std::uint32_t a_id, Remote& a_remote, RE::TESNPC* preset)
		{
			// Its friend's face, on a copy of the preset, when the face is for that preset's race and sex (FaceRules::Fits).
			auto fit = FitOf(a_remote, preset, Face::Full());
			RE::TESNPC* base = preset;
			if (fit == FaceRules::Fit::kOwn) {
				const auto copy = Face::CopyFor(a_id, preset, *a_remote.face, a_remote.looks->weight, CopyInUse);
				if (copy.base) {
					base = copy.base;
				} else if (copy.full) {
					fit = FaceRules::Fit::kFull;
				} else {
					fit = FaceRules::Fit::kGivenUp;  // the game made no copy: its preset's face (Face.cpp says it once)
				}
			} else if (IsBeast(a_remote)) {
				// A beast's body: its race and that race's skin on the copy, no face (its race draws none). The colour of its
				// body is its friend's as a person, as on their own player; middle grey changes nothing.
				Protocol::PlayerFace none{ .race = a_remote.shownAs->race, .female = a_remote.looks->female };
				const auto           race = RE::TESForm::LookupByID<RE::TESRace>(none.race);
				none.skin = race && race->skin ? race->skin->GetFormID() : 0;
				none.bodyTint = a_remote.face ? a_remote.face->bodyTint : 0x00808080;
				const auto copy = Face::CopyFor(a_id, preset, none, a_remote.looks->weight, CopyInUse);
				if (!copy.base) {
					a_remote.shownAs = StandInRules::Body{ NORD_RACE, NORD_RACE };  // said by Face.cpp; a person rather than nobody
				} else {
					base = copy.base;
				}
			}
			a_remote.fit = fit;
			a_remote.faceTried = WantedFace(a_remote, preset);
			if (base != preset && !IsBeast(a_remote)) {
				HeadShape::Give(base, a_remote.head.value_or(HeadShape::Shape{}));  // for its head from the first; none: a copy used again keeps no other's
			}
			return base;
		}

		// A stand-in's face tint, once its head is built and every TINT_EVERY after (its 3D may be built again): the
		// friend's skin tone on a copy that shows their face, the neutral grey on its preset's own face (FaceRules::
		// FaceTintColor). The engine gives a head built at run time no tint of its own (the dark face).
		// A head the game drew from the friend's own layers as it built it (FaceHook.h) is left as it is.
		constexpr auto                   TINT_EVERY = 1s;
		std::optional<Clock::time_point> rebuildAsked;  // dev faces rebuild first: when it was asked for
		void TintStep(std::uint32_t a_id, Remote& a_remote, RE::Actor* a_actor, Clock::time_point a_now)
		{
			// The time first: looking for the head goes through the whole 3D. A new stand-in's is due at once (Place), so its head
			// is looked for each frame only until it is there.
			if (a_now < a_remote.tintAt || !a_actor->Is3DLoaded() || !Face::HasHead(a_actor)) {
				return;
			}
			if (rebuildAsked && a_remote.placedAt > *rebuildAsked) {
				rebuildAsked.reset();
				logs::info("Face: player {}'s stand-in {:08X} asked for its 3D again on the first frame its head is there (dev faces rebuild first)", a_id, a_remote.standInId);
				Face::Rebuild(a_actor);
				return;
			}
			a_remote.tintAt = a_now + TINT_EVERY;
			const bool onCopy = a_remote.copy && a_remote.face && a_actor->GetActorBase() == a_remote.copy;
			a_remote.tintColor = onCopy ? FaceRules::FaceTintColor(*a_remote.face) : FaceRules::TINT_GREY;
			const auto tinted = Face::Tint(a_actor, a_remote.tintColor, onCopy ? a_remote.copy : nullptr);
			a_remote.tintsSet += tinted.set;
			if (tinted.set > 0) {
				logs::info("Face: player {}'s stand-in {:08X} given its face tint {:08X} ({}; {} of {} face material(s), which had {})", a_id, a_remote.standInId, a_remote.tintColor,
					onCopy ? "their skin tone" : "the neutral grey", tinted.set, tinted.materials, tinted.was);
				a_remote.tintSaid = true;
			} else if (!tinted.made && !a_remote.tintSaid) {
				logs::warn("Face: no face tint texture of colour {:08X} for player {}'s stand-in {:08X}; its face is drawn as the engine left it", a_remote.tintColor, a_id, a_remote.standInId);
				a_remote.tintSaid = true;
			}
		}

		// What looks mods add to a placed stand-in, given once and looked at again now and then.
		constexpr auto          MOD_LOOKS_EVERY = 2s;
		constexpr std::uint32_t MOD_LOOKS_AGAIN = 5;
		void ModLooksStep(std::uint32_t a_id, Remote& a_remote, RE::Actor* a_actor, Clock::time_point a_now)
		{
			if (a_now < a_remote.modLooksAt) {
				return;
			}
			a_remote.modLooksAt = a_now + MOD_LOOKS_EVERY;
			if (a_remote.overlays && !a_remote.overlaysShown) {
				a_remote.overlaysShown = true;
				if (const auto on = RaceMenu::ShowOverlays(a_actor, *a_remote.overlays)) {
					logs::info("RaceMenu: player {}'s stand-in {:08X}: {} of the {} pictures on their skin can be shown here (the others' textures or slots are not here)", a_id, a_remote.standInId, *on,
						a_remote.overlays->size());
				}
			}
			if (a_remote.bones && !a_remote.bonesShown) {
				a_remote.bonesShown = true;
				if (RaceMenu::ShowBones(a_actor, *a_remote.bones)) {
					logs::info("RaceMenu: player {}'s stand-in {:08X} given their {} changes of bones", a_id, a_remote.standInId, a_remote.bones->size());
				}
			}
			if (a_remote.skins && !a_remote.skinsShown) {
				a_remote.skinsShown = true;
				if (const auto again = RaceMenu::ShowSkins(a_actor, *a_remote.skins)) {
					logs::info("RaceMenu: player {}'s stand-in {:08X} given what their skin is drawn with, on {} sets of slots", a_id, a_remote.standInId, a_remote.skins->size());
					if (*again) {
						Face::Rebuild(a_actor);
					}
				}
			}
			if (RaceMenu::ShowDyes(a_actor, a_remote.dyes)) {
				logs::info("RaceMenu: the dyes of what player {}'s stand-in {:08X} wears changed: built again with them", a_id, a_remote.standInId);
				Face::Rebuild(a_actor);
			}
			// A head built from now on has it (the hook on the game's head building); one it has already is given it here.
			if (a_remote.head && !a_remote.headShown && a_remote.copy) {
				HeadShape::Give(a_remote.copy, *a_remote.head);
				if (const auto on = HeadShape::Show(a_actor, *a_remote.head)) {
					a_remote.headShown = true;
					logs::info("Face: player {}'s stand-in {:08X} has the shape of {} of their head's {} parts (the others' meshes are not here)", a_id, a_remote.standInId, *on,
						a_remote.head->size());
				}
			}
			if (!a_remote.sliders) {
				return;
			}
			if (!a_remote.slidersShown) {
				a_remote.slidersShown = true;
				if (RaceMenu::ShowSliders(a_actor, *a_remote.sliders)) {
					logs::info("RaceMenu: player {}'s stand-in {:08X} given their {} body sliders", a_id, a_remote.standInId, a_remote.sliders->size());
				}
			} else if (a_remote.slidersAgain < MOD_LOOKS_AGAIN && !RaceMenu::SlidersHold(a_actor)) {
				++a_remote.slidersAgain;
				logs::info("RaceMenu: something here changed the body of player {}'s stand-in {:08X}: given theirs again ({} of {})", a_id, a_remote.standInId, a_remote.slidersAgain,
					MOD_LOOKS_AGAIN);
				(void)RaceMenu::ShowSliders(a_actor, *a_remote.sliders);
			}
		}

		// Our own head asked back once, a while after a stand-in seemed to take it, if it is still gone then.
		void RepairOursIfGone(Clock::time_point a_now)
		{
			if (!repairOursAt || a_now < *repairOursAt) {
				return;
			}
			repairOursAt.reset();
			const auto ours = Face::OurHead();
			if (!oursRepaired && ours.loaded && ours.judged && !ours.head) {
				oursRepaired = Face::RepairOurs();  // never a beast form's, first person's or a face editor's 3D
			}
		}

		// ---- what a stand-in wears and holds ----
		// Another player's game named it: kept only where a player could have it (StandInRules::KeptInHand, KeptInQuiver,
		// KeptAsVoice; worn: playable armor, or a piece no player picks but a mod puts on them, if it is made for the
		// friend's race: no creature's skin is). Never a runtime form
		// (FF): that ID is another game's, and here names something else or nothing (FormTranslate drops them; this holds
		// for any that get through). What is not is left out (worn) or read as nothing held, and counted.
		const RE::TESObjectARMO* WearableArmor(RE::TESForm* a_form, RE::TESRace* a_race)
		{
			const auto armor = a_form ? a_form->As<RE::TESObjectARMO>() : nullptr;
			return armor && (armor->GetPlayable() || (a_race && armor->GetArmorAddon(a_race))) ? armor : nullptr;
		}

		// What a form is, as StandInRules' rules for hands, the quiver and the voice take it.
		StandInRules::Holdable HoldableOf(const RE::TESForm* a_form)
		{
			using K = StandInRules::Holdable::Kind;
			StandInRules::Holdable out;
			if (!a_form) {
				return out;
			}
			out.kind = K::kOther;
			if (a_form->GetFormType() == RE::FormType::Scroll) {
				out.kind = K::kScroll;  // a scroll is a SpellItem too: said first
			} else if (const auto weapon = a_form->As<RE::TESObjectWEAP>()) {
				out.kind = K::kWeapon;
				out.playable = weapon->GetPlayable();
				out.bound = weapon->IsBound();
			} else if (const auto spell = a_form->GetFormType() == RE::FormType::Spell ? a_form->As<RE::SpellItem>() : nullptr) {
				const auto type = spell->GetSpellType();
				using ST = RE::MagicSystem::SpellType;
				if (type == ST::kSpell) {
					out.kind = K::kSpell;
				} else if (type == ST::kPower || type == ST::kLesserPower || type == ST::kVoicePower) {
					out.kind = K::kPower;
				}
			} else if (a_form->Is(RE::FormType::Shout)) {
				out.kind = K::kShout;
			} else if (const auto light = a_form->As<RE::TESObjectLIGH>()) {
				out.kind = light->CanBeCarried() ? K::kTorch : K::kOther;
			} else if (const auto ammo = a_form->As<RE::TESAmmo>()) {
				out.kind = K::kAmmo;
				out.playable = ammo->GetPlayable();
			} else if (const auto armor = a_form->As<RE::TESObjectARMO>()) {
				out.kind = K::kShield;
				out.playable = armor->GetPlayable();
			}
			return out;
		}

		// a_instead: the pieces of the base game put in for ones this game lacks (StandInRules::InsteadOf).
		Protocol::PlayerLooks Allowed(const Protocol::PlayerLooks& a_looks, std::size_t& a_refused, std::size_t& a_instead)
		{
			const auto lookup = [](std::uint32_t a_id) { return a_id != 0 && !FormIds::IsRuntime(a_id) ? RE::TESForm::LookupByID(a_id) : nullptr; };
			auto       out = a_looks;
			const auto race = lookup(out.race);
			a_refused += std::erase_if(out.worn, [&](Protocol::Worn& a_piece) {
				if (a_piece.id == 0) {
					return false;
				}
				const auto armor = WearableArmor(lookup(a_piece.id), race ? race->As<RE::TESRace>() : nullptr);
				if (armor) {
					a_piece.slots = armor->GetSlotMask().underlying();  // as this game's own record says
				}
				return !armor;
			});
			const auto instead = StandInRules::InsteadOf(out.worn);
			std::erase_if(out.worn, [](const Protocol::Worn& a_piece) { return a_piece.id == 0; });
			for (const auto id : instead) {
				if (WearableArmor(lookup(id), nullptr)) {
					out.worn.emplace_back(id);
					++a_instead;
				}
			}
			const auto keep = [&](std::uint32_t& a_id, bool a_ok) {
				if (a_id != 0 && !FormIds::IsRuntime(a_id) && !a_ok) {
					a_id = 0;
					++a_refused;
				}
			};
			const auto right = HoldableOf(lookup(out.right));
			const auto left = HoldableOf(lookup(out.left));
			keep(out.right, StandInRules::KeptInHand(right));
			keep(out.left, StandInRules::KeptInHand(left));
			// A conjured weapon kept in a hand lets its own (non-playable) ammunition into the quiver.
			const bool boundInHand = (out.right != 0 && right.bound) || (out.left != 0 && left.bound);
			keep(out.ammo, StandInRules::KeptInQuiver(HoldableOf(lookup(out.ammo)), boundInHand));
			keep(out.voice, StandInRules::KeptAsVoice(HoldableOf(lookup(out.voice))));
			return out;
		}

		// A stand-in whose friend shoots all evening is never out of arrows (StandInRules::AmmoToAdd).
		void TopUpAmmo(Remote& a_remote, RE::Actor* a_actor)
		{
			const auto ammo = a_remote.gear.ammo != 0 && !FormIds::IsRuntime(a_remote.gear.ammo) ? RE::TESForm::LookupByID<RE::TESAmmo>(a_remote.gear.ammo) : nullptr;
			if (!ammo) {
				return;
			}
			if (const auto add = StandInRules::AmmoToAdd(Gear::CountOf(a_actor, ammo->GetFormID())); add > 0) {
				ActionLog::Did("give an item to", a_actor);
				a_actor->AddObjectToContainer(ammo, nullptr, add, nullptr);
				a_remote.ammoGiven += static_cast<std::uint64_t>(add);
			}
		}

		// Dressed in what its friend wears and holds (Gear::Dress, given what it lacks: it is this game's own and never
		// saved), its friend's voice ready, its quiver full.
		void Dress(std::uint32_t a_id, Remote& a_remote, RE::Actor* a_actor)
		{
			if (!a_actor->Is3DLoaded()) {
				return;
			}
			std::size_t refused = 0;
			std::size_t instead = 0;
			const auto  looks = Allowed(*a_remote.looks, refused, instead);
			a_remote.wornInstead = instead;
			a_remote.refusedForms = refused;
			a_remote.gear = StandInRules::GearFor(looks);
			const auto dressed = Gear::Dress(a_remote.gear, true, a_actor);
			a_remote.gearMissing = dressed.missing;
			TopUpAmmo(a_remote, a_actor);
			// Its friend's voice, or none when they have none ready; one their game could not name is left as it is.
			a_remote.voiceWanted = looks.voice;
			a_remote.voiceJudged = (looks.unnamed & Protocol::kVoiceUnnamed) == 0;
			if (a_remote.voiceJudged && Gear::SetVoice(a_actor, looks.voice, true)) {
				a_remote.voiceShown = looks.voice;
			}
			a_remote.dressed = true;
			a_remote.checked = false;
			a_remote.nextCheck = Clock::now() + 250ms;  // read back once the equips are done
			// Said when what it wears changed (a hand's change, many a fight, is counted only: dev `actions`).
			if (a_remote.wornLogged != a_remote.looks->worn || refused + dressed.skipped > 0) {
				a_remote.wornLogged = a_remote.looks->worn;
				logs::info("Players: player {}'s stand-in {:08X} dressed: {} put on, {} taken off, {} worn items named; {} unknown here, {} no player could have there, {} of the base game for ones of mods not here", a_id,
					a_remote.standInId, dressed.equipped, dressed.unequipped, a_remote.looks->worn.size(), dressed.skipped, refused, instead);
			}
		}

		// What it holds, read back: dressed again (no sooner than REDRESS_COOL) when it is not what its friend's looks say
		// (the game put the preset's outfit back, a hand it could not fill, an equip that did not take), its damage kept
		// nothing, its quiver full.
		void Check(std::uint32_t a_id, Remote& a_remote, RE::Actor* a_actor, Clock::time_point a_now)
		{
			a_remote.nextCheck = a_now + CHECK_EVERY;
			a_remote.held = Gear::Check(a_remote.gear, a_actor);
			a_remote.wornShown = a_remote.held.matched - (std::min)(a_remote.held.matched, a_remote.wornInstead);
			a_remote.checked = true;
			const auto voice = Gear::VoiceOf(a_actor);
			a_remote.voiceShown = voice ? voice->GetFormID() : 0;
			Neutralise(a_actor);
			TopUpAmmo(a_remote, a_actor);
			// A voice that did not take, or that the game cleared, is drift as a hand is.
			const bool voiceDrifted = StandInRules::VoiceDrifted(a_remote.voiceWanted, !a_remote.voiceJudged, a_remote.voiceShown);
			if ((!a_remote.held.Complete(a_remote.gearMissing) || voiceDrifted) && a_now >= a_remote.redressAfter) {
				a_remote.redressAfter = a_now + REDRESS_COOL;
				a_remote.dressed = false;
				if (a_remote.redressed++ == 0) {
					logs::info("Players: player {}'s stand-in {:08X} does not hold what its friend does ({} short, {} extra, voice {:08X} for {:08X}): dressed again", a_id,
						a_remote.standInId, a_remote.held.Short(), a_remote.held.extra, a_remote.voiceShown, a_remote.voiceWanted);
				}
			}
		}

		// Its weapon, spells or fists drawn or put away as its friend's are, the game's own way (StandInRules::DrawFix):
		// told the moment they part, once it holds what its friend holds, and again if the state went back.
		void FixDraw(std::uint32_t a_id, Remote& a_remote, RE::Actor* a_actor, const Protocol::PlayerState& a_state, Clock::time_point a_now)
		{
			const auto weapon = WeaponOf(a_actor);
			if (!weapon) {
				return;
			}
			const bool wanted = RideRules::ShowsDrawn((a_state.flags & Protocol::kWeaponDrawn) != 0, Riding::GettingOn(a_actor));
			const bool ready = a_remote.dressed && a_remote.checked && a_actor->Is3DLoaded();
			// An equip whose hands' models stay pending holds every draw back (StandInRules::EquipNudge): finished the
			// game's own way.
			const Own own;
			if (const auto load = EquipLoadOf(a_actor); ready && load && a_remote.equipNudge.Due(load->Pending(), a_now)) {
				a_actor->OnItemEquipped(false);
				const auto after = EquipLoadOf(a_actor);
				if (a_remote.equipNudge.nudges <= 3) {
					logs::info("Players: player {}'s stand-in {:08X} had an equip pending (hand loads {}), finished it: now {}; weapon state {}", a_id,
						a_remote.standInId, load->Line(), after ? after->Line() : std::string{ "none" }, std::to_underlying(*weapon));
				}
				return;  // its state read again on the next tick
			}
			using A = StandInRules::DrawFix::Ask;
			const auto ask = a_remote.drawFix.Due(wanted, *weapon, ready, a_now);
			if (ask == A::kNone) {
				return;
			}
			a_actor->DrawWeaponMagicHands(wanted);
			const auto now = WeaponOf(a_actor);
			if (ask == A::kFirst ? a_remote.drawFix.asks <= 2 : a_remote.drawFix.fixes <= 3) {
				logs::info("Players: player {}'s stand-in {:08X} told to {} ({}; its weapon state {} -> {}{})", a_id, a_remote.standInId,
					wanted ? "draw" : "put away", ask == A::kFirst ? "its friend did" : "the last time did not hold", std::to_underlying(*weapon),
					now ? static_cast<int>(std::to_underlying(*now)) : -1,
					ask == A::kAgain ? std::format("; {} times so far", a_remote.drawFix.fixes) : std::string{});
			}
		}
	}

	// A part of what mods add to a friend's looks, kept with the rest known of them.
	void KeepModLook(Remote& remote, const Protocol::ModLookPart& a_part)
	{
		const auto whole = remote.modLooksIn[static_cast<std::size_t>(a_part.kind)].Add(a_part);
		if (!whole) {
			return;
		}
		switch (a_part.kind) {
		case Protocol::ModLookKind::kSliders:
			if (auto sliders = ModLooks::DecodeSliders(*whole)) {
				logs::info("RaceMenu: player {}'s body has {} sliders", a_part.player, sliders->size());
				remote.sliders = std::move(*sliders);
				remote.slidersShown = false;
				remote.slidersAgain = 0;
				remote.modLooksAt = {};
			}
			break;
		case Protocol::ModLookKind::kOverlays:
			if (auto overlays = ModLooks::DecodeOverlays(*whole)) {
				logs::info("RaceMenu: player {}'s skin has {} pictures laid over it", a_part.player, overlays->size());
				remote.overlays = std::move(*overlays);
				remote.overlaysShown = false;
				remote.modLooksAt = {};
			}
			break;
		case Protocol::ModLookKind::kHead:
			if (auto head = ModLooks::DecodeHead(*whole)) {
				logs::info("Face: player {}'s head has the shape of {} parts, {} bytes", a_part.player, head->size(), whole->size());
				remote.head = std::move(*head);
				remote.headShown = false;
				remote.modLooksAt = {};
			}
			break;
		case Protocol::ModLookKind::kBones:
			if (auto bones = ModLooks::DecodeBones(*whole)) {
				logs::info("RaceMenu: player {} has {} changes of bones", a_part.player, bones->size());
				remote.bones = std::move(*bones);
				remote.bonesShown = false;
				remote.modLooksAt = {};
			}
			break;
		case Protocol::ModLookKind::kSkin:
			if (auto skins = ModLooks::DecodeSkins(*whole)) {
				logs::info("RaceMenu: player {}'s skin is drawn with something else on {} sets of slots", a_part.player, skins->size());
				remote.skins = std::move(*skins);
				remote.skinsShown = false;
				remote.modLooksAt = {};
			}
			break;
		case Protocol::ModLookKind::kDyes:
			if (auto dyes = ModLooks::DecodeDyes(*whole)) {
				logs::info("RaceMenu: player {} wears {} dyed pieces", a_part.player, dyes->size());
				remote.dyes = std::move(*dyes);
				remote.modLooksAt = {};
			}
			break;
		case Protocol::ModLookKind::kShapes:
			if (auto shapes = BodyShapes::DecodePrints(*whole)) {
				remote.shapes = std::move(*shapes);
			}
			break;
		case Protocol::ModLookKind::kShapeWanted:
			if (const auto wanted = BodyShapes::DecodeWanted(*whole)) {
				WornShapes::Asked(a_part.player, *wanted);
			}
			break;
		case Protocol::ModLookKind::kShapePlaces:
			if (auto places = BodyShapes::DecodePlaces(*whole)) {
				WornShapes::Came(a_part.player, std::move(*places));
			}
			break;
		}
	}

	// Actor::Update ends so (Skyrim SE 1.7.104): while the weapon state is kWantToDraw or kWantToSheathe it calls
	// DrawWeaponMagicHands again with that wish. UpdateNoAI, all a stand-in or a copy gets, does not. A stand-in is told its
	// friend's wish instead (StandInRules::FinishWish).
	bool FinishDraw(RE::Actor* a_actor, std::optional<bool> a_friendDrawn)
	{
		const Own own;
		const auto weapon = WeaponOf(a_actor);
		const auto again = weapon ? StandInRules::FinishWish(*weapon, a_friendDrawn) : std::nullopt;
		if (!again) {
			return false;
		}
		a_actor->DrawWeaponMagicHands(*again);
		return true;
	}

	std::optional<bool> FriendDrawn(RE::FormID a_id)
	{
		if (!IsStandInId(a_id)) {
			return std::nullopt;
		}
		std::scoped_lock l{ drawnLock };
		return drawnIds.Has(a_id);
	}

	bool HoldsOffSheathe(RE::TESObjectREFR* a_ref, const char* a_event)
	{
		if (!a_event || !a_ref || ownCalls > 0 || a_ref->GetFormID() < 0xFF000000 || !StandInRules::HoldsOffSheathe(a_event, false, true)) {
			return false;
		}
		std::scoped_lock l{ drawnLock };
		if (!drawnIds.Has(a_ref->GetFormID())) {
			return false;
		}
		if (heldOff.fetch_add(1, std::memory_order_relaxed) < 3) {
			logs::info("Players: stand-in {:08X}: the game's {} turned away, its friend has it out", a_ref->GetFormID(), a_event);
		}
		return true;
	}

	std::string RebuildFace(bool a_first)
	{
		if (a_first) {
			rebuildAsked = Clock::now();
			return "asked: the next stand-in placed has its 3D built again on the first frame its head is there";
		}
		std::size_t asked = 0;
		for (const auto& [id, actor] : StandIns()) {
			Face::Rebuild(actor.get());
			++asked;
		}
		return std::format("rebuilt={}", asked);
	}
}
