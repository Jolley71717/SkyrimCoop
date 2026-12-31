#include "game/Downed.h"

#include "ActionLog.h"
#include "Numbers.h"
#include "Text.h"
#include "game/Bring.h"
#include "game/Damage.h"
#include "game/DownRules.h"
#include "game/Duels.h"
#include "game/EngineAction.h"
#include "game/HostRules.h"
#include "game/KnockRules.h"
#include "game/LocalPlayer.h"
#include "game/RemotePlayers.h"
#include "game/SafeSpots.h"

namespace Downed
{
	namespace
	{
		using Clock = std::chrono::steady_clock;

		struct Friend
		{
			DownRules::Said         said = DownRules::Said::kUp;
			std::uint16_t           secondsLeft = 0;
			std::uint32_t           sentMs = 0;  // when their game last said it, on its clock
			DownRules::Helper       helper;
			DownRules::StandInKneel kneel;
			bool                    toldDown = false;     // our player was told they are down
			bool                    toldHelping = false;  // our player was told they are helping them up
		};

		std::uint32_t                            ourId = 0;
		DownRules::Self                          self;
		std::optional<std::uint32_t>             enabledAtDown;  // ControlMap's controls on as our player went down (LostOnUp)
		std::uint64_t                            storedFixed = 0, controlsBack = 0;
		bool                                     oursOn = false;  // our flag is on the player (we set it)
		// Which of the flags are ours. A quest's flag set before ours stays; a mark no quest answers for is taken off while a friend
		// is here (TakeMarks) and put back after (one set on the same flag while ours is on cannot be told apart).
		bool                                     baseOurs = false;
		bool                                     actorOurs = false;
		bool                                     noRecoveryOurs = false;  // kNoBleedoutRecovery set by us
		struct Taken
		{
			bool baseEssential = false;
			bool baseProtected = false;
			bool actorEssential = false;
			bool actorProtected = false;
			bool any() const { return baseEssential || baseProtected || actorEssential || actorProtected; }
		};
		Taken                                    taken;  // another's marks, off while ours stands in for them
		std::uint64_t                            marksTaken = 0;
		std::uint64_t                            recoveriesBack = 0;  // the engine's recovery, turned off by somebody else, on again
		std::unordered_map<std::uint32_t, Friend> friends;
		std::uint64_t                            downsHeard = 0;
		std::uint64_t                            helpsIn = 0;
		std::uint64_t                            helpsSent = 0;
		std::uint64_t                            kneels = 0;
		std::uint64_t                            kneelsTurnedAway = 0;
		SafeSpot::Starts                         starts;       // new starts of the group in a row
		std::optional<Protocol::GroupDown>       offered;      // this down's word on where to start again, as last said
		Clock::time_point                        lookedAt{};   // when its spot was last looked for
		std::uint64_t                            offersSent = 0;
		// The new start our player is being moved to: where, and its heading. Kept until they stand there or get up without.
		struct Goal
		{
			RE::NiPoint3    at;
			float           heading = 0.0f;
			SafeSpot::Place place;  // the interior or the worldspace: left by another way, the goal is none any more
		};
		constexpr float                          AT_GOAL = 256.0f;  // u: this near it is there (the engine sets them down on the spot itself)
		std::optional<Goal>                      goal;
		bool                                     bodyLies = false;  // a knock was ended for the move (EndKnock): their graph is still in it
		std::uint64_t                            bodiesUp = 0;
		thread_local bool                        gettingBodyUp = false;  // in BodyUp's action now
		bool                                     hudBack = false;   // the HUD was given back in this bleedout view
		std::uint64_t                            hudsBack = 0;
		DownRules::Said                          lastSaid = DownRules::Said::kUp;

		void Show(const std::string& a_text)
		{
			RE::SendHUDMessage::ShowHUDMessage(a_text.c_str());
		}

		// A text of several sentences, each on a line of its own (DownRules::Sentences). The last one first: the HUD puts each new
		// line above the ones before it.
		void ShowLines(const std::string& a_text)
		{
			const auto lines = DownRules::Sentences(a_text);
			for (auto line = lines.rbegin(); line != lines.rend(); ++line) {
				Show(*line);
			}
		}

		// The group's start: its last sentence alone, which says it all ("You start again together..."). Two lines come seconds
		// apart and read upside down (seen in a game).
		void ShowLast(const std::string& a_text)
		{
			if (const auto lines = DownRules::Sentences(a_text); !lines.empty()) {
				Show(lines.back());
			}
		}

		// The bleedout view hides the whole HUD: its begin (+8F3B90) puts the HUD in the mode "VATSPlayback", its end (+8F3CD0) takes
		// it off again. Messages run their few seconds unseen meanwhile, so nobody could read what to do while down. Taken off here as
		// its end does it; the end's own finds it gone and changes nothing.
		void HudBack()
		{
			using end_t = void(const char*);
			static REL::Relocation<end_t> endMode{ REL::RelocationID(50726, 51621) };  // +9350A0; SE +87F080
			endMode("VATSPlayback");
		}

		std::string NameOf(std::uint32_t a_player)
		{
			auto name = RemotePlayers::NameOf(a_player);
			return name.empty() ? std::format("player {}", a_player) : name;
		}

		// Our flag: the player's base (what the engine reads when it works out an actor's essential flag again) and the
		// actor's own (what it reads when a blow would kill), both, or neither.
		void SetOurs(RE::PlayerCharacter* a_player, bool a_on)
		{
			using BaseFlag = RE::ACTOR_BASE_DATA::Flag;
			if (const auto base = a_player->GetActorBase()) {
				auto& baseFlags = base->actorData.actorBaseFlags;
				if (a_on) {
					baseOurs = baseOurs || !baseFlags.all(BaseFlag::kEssential);
					baseFlags.set(BaseFlag::kEssential);
				} else if (baseOurs) {
					baseFlags.reset(BaseFlag::kEssential);
				}
			}
			auto& flags = a_player->GetActorRuntimeData().boolFlags;
			if (a_on) {
				actorOurs = actorOurs || !flags.all(RE::Actor::BOOL_FLAGS::kEssential);
				flags.set(RE::Actor::BOOL_FLAGS::kEssential);
			} else if (actorOurs) {
				flags.reset(RE::Actor::BOOL_FLAGS::kEssential);
			}
			if (!a_on) {
				baseOurs = actorOurs = false;
			}
			oursOn = a_on;
		}

		void SetNoRecovery(RE::PlayerCharacter* a_player, bool a_on)
		{
			auto& flags = a_player->GetActorRuntimeData().boolFlags;
			if (a_on) {
				flags.set(RE::Actor::BOOL_FLAGS::kNoBleedoutRecovery);
			} else {
				flags.reset(RE::Actor::BOOL_FLAGS::kNoBleedoutRecovery);
			}
			noRecoveryOurs = a_on;
		}

		// Whether an essential or protected alias of a running quest holds our player, as the engine asks it (+673F30, +1888B0).
		bool QuestHolds(RE::PlayerCharacter* a_player)
		{
			const auto held = a_player->extraList.GetByType<RE::ExtraAliasInstanceArray>();
			if (!held) {
				return false;
			}
			RE::BSReadLockGuard guard{ held->lock };
			return std::ranges::any_of(held->aliases, [](const auto* a_one) { return a_one && a_one->alias && (a_one->alias->IsEssential() || a_one->alias->IsProtected()); });
		}

		DownRules::Marks MarksOf(RE::PlayerCharacter* a_player)
		{
			const auto  base = a_player->GetActorBase();
			const auto& flags = a_player->GetActorRuntimeData().boolFlags;
			return DownRules::Marks{ .baseEssential = base && base->IsEssential(),
				.baseProtected = base && base->IsProtected(),
				.actorEssential = flags.all(RE::Actor::BOOL_FLAGS::kEssential),
				.actorProtected = flags.all(RE::Actor::BOOL_FLAGS::kProtected),
				.baseOurs = baseOurs,
				.actorOurs = actorOurs,
				.questHolds = QuestHolds(a_player) };
		}

		// Another's marks off (a_on false) or back on.
		void Mark(RE::PlayerCharacter* a_player, const Taken& a_marks, bool a_on)
		{
			using BaseFlag = RE::ACTOR_BASE_DATA::Flag;
			using ActorFlag = RE::Actor::BOOL_FLAGS;
			const auto put = [a_on](auto& a_flags, auto a_flag, bool a_of) {
				if (a_of && a_on) {
					a_flags.set(a_flag);
				} else if (a_of) {
					a_flags.reset(a_flag);
				}
			};
			if (const auto base = a_player->GetActorBase()) {
				put(base->actorData.actorBaseFlags, BaseFlag::kEssential, a_marks.baseEssential);
				put(base->actorData.actorBaseFlags, BaseFlag::kProtected, a_marks.baseProtected);
			}
			// engine-direct: the bits the engine itself works out and writes raw, +673F30; its SetEssential also marks the form changed for the save, which this must not, +34FEF0
			auto& flags = a_player->GetActorRuntimeData().boolFlags;
			put(flags, ActorFlag::kEssential, a_marks.actorEssential);
			put(flags, ActorFlag::kProtected, a_marks.actorProtected);
		}

		void DropCured(const DownRules::Marks& a_marks)
		{
			if (DownRules::Cured(a_marks) && (taken.baseEssential || taken.actorEssential)) {
				taken.baseEssential = taken.actorEssential = false;
				logs::info("Downed: the mark that kept our player from dying was taken off meanwhile: not given back");
			}
		}

		// Before our player's flags are read: what keeps a down from being ours, or from ever ending (DownRules::TakesMark).
		void TakeMarks(RE::PlayerCharacter* a_player, bool a_friends)
		{
			const auto marks = MarksOf(a_player);
			DropCured(marks);
			if (DownRules::TakesMark(a_friends, marks)) {
				const Taken now{ marks.baseEssential && !marks.baseOurs, marks.baseProtected, marks.actorEssential && !marks.actorOurs, marks.actorProtected };
				Mark(a_player, now, false);
				const bool first = !taken.any();
				++marksTaken;
				taken = Taken{ taken.baseEssential || now.baseEssential, taken.baseProtected || now.baseProtected, taken.actorEssential || now.actorEssential, taken.actorProtected || now.actorProtected };
				if (first) {
					logs::info("Downed: our player was unkillable by something that is neither ours nor a quest's (base essential={} protected={}, actor essential={} protected={}): ours stands in for it while a friend is here",
						now.baseEssential, now.baseProtected, now.actorEssential, now.actorProtected);
				}
			}
			if (DownRules::TakesNoRecovery(a_friends, a_player->GetActorRuntimeData().boolFlags.all(RE::Actor::BOOL_FLAGS::kNoBleedoutRecovery), noRecoveryOurs)) {
				// engine-direct: the bit SetNoRecovery writes; the game has a setter for scripts alone, +A0D8C0
				a_player->GetActorRuntimeData().boolFlags.reset(RE::Actor::BOOL_FLAGS::kNoBleedoutRecovery);
				if (recoveriesBack++ == 0) {
					logs::info("Downed: something had turned off our player's getting up from a down: on again");
				}
			}
		}

		// Another's marks as they were: for a save, before a load, and once the friends are gone.
		void GiveMarksBack(RE::PlayerCharacter* a_player)
		{
			if (taken.any()) {
				Mark(a_player, taken, true);
				taken = {};
			}
		}

		// Every flag of ours off the player (and its base): before a save, and before a load or a new game (the base is a
		// form the load may not write again). Another's marks are as they were.
		void AllOff(RE::PlayerCharacter* a_player)
		{
			DropCured(MarksOf(a_player));  // a console's word and its save may come in one frame
			if (oursOn || baseOurs || actorOurs) {
				SetOurs(a_player, false);
			}
			if (noRecoveryOurs) {
				SetNoRecovery(a_player, false);
			}
			GiveMarksBack(a_player);
		}

		DownRules::Facts Read(RE::PlayerCharacter* a_player, std::size_t a_friends)
		{
			DownRules::Facts facts;
			facts.friends = a_friends > 0;
			facts.downFor = HostRules::DownFor();
			facts.duel = Duels::Fighting();
			const auto marks = MarksOf(a_player);
			facts.ours = oursOn && marks.actorEssential;
			// Essential or protected by anything but our flag: that one's down, never ours to begin or end. With a friend here that
			// is a quest's alone (TakeMarks came first).
			facts.elsewise = DownRules::HolderOf(marks) != DownRules::Holder::kNobody;
			const auto state = a_player->AsActorState();
			const auto life = state ? state->GetLifeState() : RE::ACTOR_LIFE_STATE::kAlive;
			facts.down = state && state->IsBleedingOut();
			facts.noRecovery = a_player->GetActorRuntimeData().boolFlags.all(RE::Actor::BOOL_FLAGS::kNoBleedoutRecovery);
			facts.dead = life == RE::ACTOR_LIFE_STATE::kDying || life == RE::ACTOR_LIFE_STATE::kDead || (!facts.down && a_player->IsDead());
			const auto ui = RE::UI::GetSingleton();
			facts.paused = ui && ui->GameIsPaused();
			const auto camera = RE::PlayerCamera::GetSingleton();
			facts.bleedCamera = camera && camera->IsInBleedoutMode();
			// In a knock (its state off normal, or its ragdoll still on): the bleedout view is the knock's (DownRules::Facts).
			facts.knocked = (state && state->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal) || a_player->IsInRagdollState();
			facts.moveWaits = SafeSpots::MoveWaits(a_player);
			const auto place = SafeSpots::PlaceOf(a_player);
			facts.elsewhere = goal && !facts.moveWaits && place && *place != goal->place;
			facts.bodyLies = bodyLies;
			facts.landed = !facts.moveWaits && !facts.elsewhere && (!goal || goal->at.GetDistance(a_player->GetPosition()) <= AT_GOAL);
			facts.offGround = state && KnockRules::PhaseOf(std::to_underlying(state->GetKnockState())) == KnockRules::Phase::kGettingUp && !a_player->IsInRagdollState();
			return facts;
		}

		void GiveHealth(RE::PlayerCharacter* a_player)
		{
			const auto values = a_player->AsActorValueOwner();
			if (!values) {
				return;
			}
			const float most = a_player->GetActorValueMax(RE::ActorValue::kHealth);
			const float now = values->GetActorValue(RE::ActorValue::kHealth);
			if (const float give = most * DownRules::HEALTH_ON_UP - now; give > 0.0f) {
				// Health of 1 and more ends an essential one's down at once (+6C68A0, ID 38492; 1.5.97 +6227A0, ID 37543), and
				// while its down timer runs the engine heals it whole with that (+693940). Every down's end sets the timer to 2 s
				// (+693200), and in a game a get-up three minutes later still gave our player all their health. Done here as
				// there, without the heal: their fight is over, the timer at 0.
				if (const auto process = a_player->GetActorRuntimeData().currentProcess; process && process->essentialDownTimer > 0.0f) {
					process->essentialDownTimer = 0.0f;
					a_player->StopCombat();
				}
				values->RestoreActorValue(RE::ActorValue::kHealth, Numbers::Or(give, 0.0f, "our player's health given"));
				logs::info("Downed: our player is given health: {:.0f} of {:.0f} now", values->GetActorValue(RE::ActorValue::kHealth), most);
			}
		}

		// The end of a knock, what the get-up's own end comes to (GetUpEndHandler, +7CEC80, through the engine's queue): the knock
		// state back to normal, the ragdoll let go, the camera's bleedout view ended. Main thread, as the engine's calls of it are
		// (a move of an actor, +677370, among them).
		void EndKnock(RE::PlayerCharacter* a_player)
		{
			if (const auto process = a_player->GetActorRuntimeData().currentProcess) {
				using end_t = void(RE::AIProcess*, RE::Actor*);
				static REL::Relocation<end_t> endKnock{ REL::RelocationID(38860, 39897) };  // +723FF0; SE +67DD70
				endKnock(process, a_player);
			}
		}

		// The body off the ground after such an end. The end lets the ragdoll go and tells the animation graph nothing: it stays
		// where the knock put it (ActionKnockdown, +7360D0) and the body lies on, wherever they walk (headUp=19 in a game). The
		// engine's own get-up comes before its end: it writes how (iGetUpType, 1: on dry ground) and does ActionGetUp (+735C20, ID
		// 40150; SE +68F3C0, ID 39085); the graph's own events then set the knock's last state (+7CEAD0) and end it
		// (+7CEC80). Those two steps here, not the whole of it: it also counts a fall from where they were thrown, and a lying
		// state, which the others would be told as a second throw.
		void BodyUp(RE::PlayerCharacter* a_player)
		{
			// engine-direct: the engine's own get-up writes the same variable the same way right before the action, +735C20
			a_player->SetGraphVariableInt("iGetUpType", 1);
			gettingBodyUp = true;  // the graph is told within the action, on this thread: not for the others (EventsStay)
			const bool taken = EngineAction::Do(a_player, RE::DEFAULT_OBJECT::kActionGetUp, RE::ActionInput::Priority::kTry);
			gettingBodyUp = false;
			bodiesUp += taken ? 1 : 0;
			logs::info("Downed: our player's body gets up off the ground after the move: {}", taken ? "taken" : "turned away by the game");
		}

		void MoveToGoal(RE::PlayerCharacter* a_player)
		{
			// Thrown or lying: the engine ends the knock of any actor it moves (+677370), but not in our player's own queued move
			// (+75ED50). The ragdoll then stays behind and takes them back to it (seen in a game).
			if (const auto state = a_player->AsActorState(); state && state->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal) {
				logs::info("Downed: our player is in a knock (state {}): ended before the move", std::to_underlying(state->GetKnockState()));
				EndKnock(a_player);
				bodyLies = state->GetKnockState() == RE::KNOCK_STATE_ENUM::kNormal;  // +723FF0 leaves one who is paralysed as they are
			}
			const auto cell = a_player->GetParentCell();
			const bool inside = cell && cell->IsInteriorCell();
			Bring::MoveOurs(a_player, inside ? cell : nullptr, inside ? nullptr : a_player->GetWorldspace(), goal->at, goal->heading);
		}

		void Apply(RE::PlayerCharacter* a_player, const DownRules::Step& a_step, Clock::time_point a_now)
		{
			if (a_step.moveAgain && goal) {
				const auto at = a_player->GetPosition();
				logs::warn("Downed: our player is at ({:.0f},{:.0f},{:.0f}) and not at the new start: moved again ({} so far)", at.x, at.y, at.z, self.counts.movesAgain);
				MoveToGoal(a_player);
			}
			if (a_step.moved) {
				// Now, not as the move was asked for: said before a move it was never seen (the pictures of a game).
				ShowLast(Text::Get(*a_step.moved ? "down.group" : "down.group_here"));
			}
			if (a_step.essential) {
				SetOurs(a_player, *a_step.essential);
			}
			if (a_step.noRecovery) {
				SetNoRecovery(a_player, true);
			}
			if (a_step.recovery) {
				SetNoRecovery(a_player, false);
			}
			if (a_step.health) {
				GiveHealth(a_player);
			}
			if (a_step.wentDown) {
				if (self.InDuel()) {
					logs::info("Downed: our player is down in a duel; up by themselves in {} s", DownRules::DUEL_DOWN.count());
				} else {
					logs::info("Downed: our player is down; waiting {} s for a friend's help", HostRules::DownFor().count());
				}
				// What took its health, blow by blow (Damage): the evidence of a down nobody expected.
				logs::info("Downed: our player's last losses (30 s): {}", Damage::OurLosses(std::chrono::seconds{ 30 }));
				ShowLines(self.InDuel() ? Text::Get("down.duel") : Text::Format("down.you", { { "n", static_cast<int>(HostRules::DownFor().count()) } }));
				// A stored set of controls left from before is what the engine's up puts back (DownRules::StoredOnDown).
				if (const auto map = RE::ControlMap::GetSingleton()) {
					std::uint32_t enabled = 0;
					std::uint32_t stored = 0;
					map->GetControlsState(enabled, stored);
					enabledAtDown = enabled;
					if (const auto fixed = DownRules::StoredOnDown(enabled, stored)) {
						++storedFixed;
						logs::warn("Downed: the controls the engine puts back at the up were stored before this down ({:08X}, on now {:08X}): {:08X} added", stored, enabled, *fixed);
						map->SetControlsState(enabled, *fixed);
					}
				}
			}
			if (a_step.ownUp) {
				logs::info("Downed: our player gets up by themselves: they went down in a duel ({} so far)", self.counts.ownUps);
			}
			if (a_step.remind != 0) {
				Show(Text::Format("down.left", { { "n", a_step.remind } }));
			}
			if (a_step.standUp) {
				// The engine's own get-up did not come: its end of the bleedout by hand, the last step of both of its own
				// (+6CF240 by time, +6CF330 by health): the life state back to alive, which also does the get-up's action
				// (ActionBleedoutStop) and ends the bleedout camera (+693200).
				if (a_step.flagless) {
					logs::warn("Downed: our player is down with no flag holding them (a save made while down, loaded?): stood up ({} so far)", self.counts.flagless);
				} else {
					logs::info("Downed: our player is helped but still down: stood up by hand ({} so far)", self.counts.standUps);
				}
				a_player->SetLifeState(RE::ACTOR_LIFE_STATE::kAlive);
			}
			if (a_step.kill) {
				// Our flag first (it is off by now), then the engine's kill: its death loads the save, as a death alone does.
				SetOurs(a_player, false);
				SetNoRecovery(a_player, false);
				enabledAtDown.reset();
				logs::info("Downed: no help came: our player dies ({} kill(s) asked)", self.counts.kills);
				if (self.counts.kills % 2 == 1) {
					ActionLog::Did("kill", a_player);
					a_player->KillImpl(nullptr, 0.0f, true, false);
				} else {
					ActionLog::Did("kill", a_player);
					a_player->KillImmediate();
				}
			}
			if (a_step.gotUp) {
				logs::info("Downed: our player is up again (phase {})", DownRules::PhaseName(self.Now()));
				if (const auto map = RE::ControlMap::GetSingleton(); map && enabledAtDown) {
					std::uint32_t enabled = 0;
					std::uint32_t stored = 0;
					map->GetControlsState(enabled, stored);
					if (const auto lost = DownRules::LostOnUp(*enabledAtDown, enabled); lost != 0) {
						++controlsBack;
						logs::warn("Downed: our player is up with controls off that were on as they went down ({:08X} of {:08X}): given back", lost, *enabledAtDown);
						map->SetControlsState(enabled | lost, stored);
					}
				}
				enabledAtDown.reset();
			}
			if (a_step.fixCamera) {
				logs::warn("Downed: the camera stayed in its bleedout view with nobody down: ended as the engine ends it ({} so far)", self.counts.cameraFixes);
				if (const auto camera = RE::PlayerCamera::GetSingleton()) {
					// The engine's own end of the bleedout camera (+8F9EB0), what SetLifeState (+693200) calls when the
					// player's bleedout ends: from the bleedout view it tweens back to the view it came from. Not
					// PlayerCamera::ForceThirdPerson (+8F8F40): that returns at once when the camera's state is third
					// person or above (its id above 8; bleedout is 11), so it never left this view and the warning came
					// every 2 s.
					using end_t = void(RE::PlayerCamera*, bool);
					static REL::Relocation<end_t> endBleedout{ REL::RelocationID(49891, 50824) };  // +8F9EB0; SE +84C280
					endBleedout(camera, false);
				}
			}
			if (a_step.bodyUp) {
				BodyUp(a_player);
			}
			if (a_step.gotUp || a_step.wentDown) {
				bodyLies = false;
			}
			if (a_step.endKnock) {
				logs::warn("Downed: our player went down lying on the ground and is still getting up off it: ended as the engine ends it ({} so far)", self.counts.knocksEnded);
				EndKnock(a_player);
			}
			if (a_step.knockStuck) {
				logs::warn("Downed: our player is still getting up off the ground after {} ends: left alone", DownRules::KNOCK_TRIES);
			}
			if (a_step.cameraStuck) {
				logs::warn("Downed: the camera is still in its bleedout view with nobody down after {} ends: left alone", DownRules::CAMERA_TRIES);
			}
			(void)a_now;
		}

		DownRules::StandInBody BodyOf(RE::Actor* a_actor)
		{
			DownRules::StandInBody                           body;
			RE::BSTSmartPointer<RE::BSAnimationGraphManager> graph;
			if (a_actor && a_actor->Get3D() && a_actor->GetAnimationGraphManager(graph) && graph) {
				body.graph = reinterpret_cast<std::uintptr_t>(graph.get());
				const auto cell = a_actor->GetParentCell();
				body.attached = cell && cell->IsAttached();
			}
			return body;
		}

		// Down and waiting: where we lie, and the last safe spot there, for the server's book of the whole group (GroupBook.h). Looked
		// for again every LOOK_AGAIN, as a gate may open or a beast walk off meanwhile. Nothing is said once there have been too many
		// new starts in a row, nor in a duel: the wait for help then goes on as it is.
		constexpr auto LOOK_AGAIN = std::chrono::seconds(2);
		void OfferStart(RE::PlayerCharacter* a_player, const SendFn& a_send, Clock::time_point a_now)
		{
			if (!self.WaitsForHelp()) {
				offered.reset();
				lookedAt = {};
				return;
			}
			if (!a_send || self.InDuel() || !HostRules::GroupUp() || !starts.Left(a_now) || a_now - lookedAt < LOOK_AGAIN) {
				return;
			}
			auto word = SafeSpots::Offer(a_player);
			if (!word) {
				return;  // the engine turned a ray away: on with it next frame
			}
			word->down = self.ThisDown();
			lookedAt = a_now;
			if (offered && *offered == *word) {
				return;
			}
			if (!offered || offered->spot != word->spot || offered->shut != word->shut) {
				logs::info("Downed: with everybody down our player would start again {}{}", word->spot ? std::format("at ({:.0f},{:.0f},{:.0f})", word->at.x, word->at.y, word->at.z) : std::string{ "where they lie" },
					word->shut ? ", on this side of what shut behind them" : "");
			}
			offered = word;
			++offersSent;
			a_send(Protocol::Encode(*word), true);
		}

		// A friend who waits: our player near them helps them up (DownRules::Helper); their stand-in kneels while they are on
		// the ground (DownRules::StandInKneel).
		void Friends(RE::PlayerCharacter* a_player, const DownRules::Facts& a_ours, const SendFn& a_send, Clock::time_point a_now)
		{
			const bool able = !a_ours.down && !a_ours.dead && !a_ours.paused && LocalPlayer::InWorld();
			// Where our player is, as a state says it (LocalPlayer::Read, which is not called here: it keeps the speed it sends).
			std::uint32_t ourCell = 0;
			std::uint32_t ourWorld = 0;
			if (const auto cell = a_player->GetParentCell()) {
				if (cell->IsInteriorCell()) {
					ourCell = cell->GetFormID();
				} else if (const auto world = a_player->GetWorldspace()) {
					ourWorld = world->GetFormID();
				} else {
					ourCell = cell->GetFormID();
				}
			}
			const auto ourAt = a_player->GetPosition();
			const auto friendsNow = RemotePlayers::Friends();
			const auto StateOf = [&](std::uint32_t a_id) -> std::optional<Protocol::PlayerState> {
				for (const auto& one : friendsNow) {
					if (one.id == a_id) {
						return one.state;
					}
				}
				return std::nullopt;
			};
			for (auto& [id, f] : friends) {
				const auto standIn = RemotePlayers::StandInOf(id);
				switch (const auto what = f.kneel.Frame(f.said, standIn ? standIn->GetFormID() : 0, BodyOf(standIn.get()), a_now)) {
				case DownRules::Kneel::kStart:
				case DownRules::Kneel::kStop:
					{
						const bool start = what == DownRules::Kneel::kStart;
						// As SetLifeState (+693200; SE +5EDEF0) does it: imperative, whatever the actor is doing.
						const bool taken = EngineAction::Do(standIn.get(), start ? RE::DEFAULT_OBJECT::kActionBleedoutStart : RE::DEFAULT_OBJECT::kActionBleedoutStop,
							RE::ActionInput::Priority::kImperative);
						f.kneel.Took(taken);
						++kneels;
						kneelsTurnedAway += taken ? 0 : 1;
						if (!taken) {
							logs::info("Downed: player {}'s stand-in {:08X} turned the bleedout's {} away", id, standIn->GetFormID(), start ? "start" : "end");
						}
					}
					break;
				case DownRules::Kneel::kNothing:
					break;
				}
				// From where they lie: their stand-in here, or their own newest state where we are (the stand-in may be taken
				// away and placed again meanwhile, or stand off from where they are), the nearer of the two.
				std::optional<float> distance;
				std::optional<float> toStandIn;
				std::optional<float> toState;
				if (standIn) {
					toStandIn = a_player->GetPosition().GetDistance(standIn->GetPosition());
				}
				if (const auto at = StateOf(id); at && (ourCell != 0 || ourWorld != 0) && at->cell == ourCell && at->worldspace == ourWorld) {
					toState = std::hypot(at->x - ourAt.x, at->y - ourAt.y, at->z - ourAt.z);
				}
				if (toStandIn && toState) {
					distance = std::min(*toStandIn, *toState);
				} else {
					distance = toStandIn ? toStandIn : toState;
				}
				const bool waits = f.said == DownRules::Said::kWaiting;
				if (f.helper.Frame(waits, able, distance, a_now) && a_send) {
					a_send(Protocol::Encode(Protocol::HelpUp{ id }), true);
					++helpsSent;
					logs::info("Downed: our player helps player {} up ({:.0f} u from them)", id, distance.value_or(-1.0f));
					Show(Text::Format("down.helped_them", { { "player", NameOf(id) } }));
				}
				if (const auto off = f.helper.TakeEnded(); off != DownRules::Helper::Off::kNone) {
					logs::info("Downed: our player's help of player {} stopped before it was sent ({}): {:.0f} u from its stand-in {:08X}, {:.0f} u from their state, "
							   "down={} dead={} paused={} inWorld={}",
						id, DownRules::Helper::OffName(off), toStandIn.value_or(-1.0f), standIn ? standIn->GetFormID() : 0, toState.value_or(-1.0f), a_ours.down ? 1 : 0,
						a_ours.dead ? 1 : 0, a_ours.paused ? 1 : 0, LocalPlayer::InWorld() ? 1 : 0);
				}
				if (waits && f.helper.Helping() && !f.toldHelping) {
					f.toldHelping = true;
					Show(Text::Format("down.helping", { { "player", NameOf(id) } }));
				} else if (!f.helper.Helping()) {
					f.toldHelping = false;
				}
			}
		}
	}

	bool EventsStay()
	{
		return gettingBodyUp;
	}

	bool OursIsDown()
	{
		return self.Now() != DownRules::Phase::kUp;
	}

	void Started(std::uint32_t a_ourId)
	{
		ourId = a_ourId;
		friends.clear();
		lastSaid = DownRules::Said::kUp;
	}

	void Frame(std::size_t a_friends, const SendFn& a_send)
	{
		const auto player = RE::PlayerCharacter::GetSingleton();
		if (!player || !LocalPlayer::InWorld()) {
			return;  // a load or the main menu: nothing of the down changes meanwhile
		}
		const auto now = Clock::now();
		TakeMarks(player, a_friends > 0);
		const auto facts = Read(player, a_friends);
		if (self.TakeHelpPending()) {
			// Helped: the health to get up with, and the engine let stand our player up on its own (its get-up).
			GiveHealth(player);
			SetNoRecovery(player, false);
		}
		const auto step = self.Frame(facts, now);
		Apply(player, step, now);
		if (a_friends == 0 && !oursOn && self.Now() == DownRules::Phase::kUp) {
			GiveMarksBack(player);
		}
		if (self.Now() != DownRules::Phase::kMoving) {
			goal.reset();
		}
		if (!facts.bleedCamera) {
			hudBack = false;
		} else if (facts.down && !facts.dead && self.Now() != DownRules::Phase::kUp && !std::exchange(hudBack, true)) {
			++hudsBack;
			HudBack();
		}
		if (a_send && (step.say || self.Says() != lastSaid)) {
			lastSaid = self.Says();
			a_send(Protocol::Encode(Protocol::Downed{ .state = static_cast<std::uint8_t>(lastSaid), .secondsLeft = static_cast<std::uint16_t>(self.SecondsLeft(now)), .sentMs = Protocol::SentMs(now) }), true);
		}
		const bool up = self.Now() == DownRules::Phase::kUp;
		if ((up || self.WaitsForHelp()) && a_friends > 0 && HostRules::GroupUp()) {
			SafeSpots::Walk(player, now, up);
		}
		OfferStart(player, a_send, now);  // after the down is said: an up drops what the server has of it
		Friends(player, facts, a_send, now);
	}

	void StartAgain(const Protocol::GroupDown& a_msg)
	{
		const auto player = RE::PlayerCharacter::GetSingleton();
		const auto now = Clock::now();
		if (!player || !LocalPlayer::InWorld()) {
			offered.reset();  // the server's word is used up: ours is said again once our player is back, if they still lie there
			lookedAt = {};
			return;
		}
		const auto place = SafeSpots::PlaceOf(player);
		const bool moves = a_msg.spot && place && place->cell == a_msg.cell && place->world == a_msg.world;
		if (!self.StartAgain(a_msg.down, moves, now)) {
			logs::info("Downed: the group starts again from down {}, but our player is {} (down {}): nothing to do", a_msg.down, DownRules::PhaseName(self.Now()), self.ThisDown());
			return;
		}
		starts.Began(now);
		if (moves) {
			logs::info("Downed: everybody is down: our player starts again at ({:.0f},{:.0f},{:.0f}) ({} in a row)", a_msg.at.x, a_msg.at.y, a_msg.at.z, starts.Row());
			SafeSpots::Clear();  // the way begins anew at the spot: no walk leads there from here
			goal = Goal{ { a_msg.at.x, a_msg.at.y, a_msg.at.z }, a_msg.heading, *place };
			MoveToGoal(player);
		} else {
			logs::info("Downed: everybody is down: our player gets up where they lie ({} in a row)", starts.Row());
			ShowLast(Text::Get("down.group_here"));
		}
	}

	void Heard(const Protocol::Downed& a_msg)
	{
		if (a_msg.player == 0 || a_msg.player == ourId || a_msg.state >= DownRules::SAID_COUNT) {
			return;
		}
		auto&      f = friends[a_msg.player];
		if (Protocol::SentAfter(f.sentMs, a_msg.sentMs)) {
			return;  // older than what we know
		}
		f.sentMs = a_msg.sentMs;
		const auto said = static_cast<DownRules::Said>(a_msg.state);
		if (said != f.said) {
			++downsHeard;
			logs::info("Downed: player {} is {}", a_msg.player, DownRules::SaidName(said));
			if (said == DownRules::Said::kWaiting && !f.toldDown) {
				Show(Text::Format("down.friend", { { "player", NameOf(a_msg.player) } }));
			}
			f.toldDown = said != DownRules::Said::kUp;
		}
		f.said = said;
		f.secondsLeft = a_msg.secondsLeft;
	}

	void HelpedBy(std::uint32_t a_helper)
	{
		++helpsIn;
		if (self.Help(Clock::now())) {
			logs::info("Downed: player {} helped our player up", a_helper);
			Show(Text::Format("down.helped_you", { { "player", NameOf(a_helper) } }));
		} else {
			logs::info("Downed: player {}'s help came while our player is {}: nothing to do", a_helper, DownRules::PhaseName(self.Now()));
		}
	}

	void Left(std::uint32_t a_playerId)
	{
		friends.erase(a_playerId);
	}

	void Clear()
	{
		friends.clear();
		offered.reset();
		starts.Clear();
		ourId = 0;
		lastSaid = DownRules::Said::kUp;
	}

	void BeforeSave()
	{
		// Every flag of ours (essential, no recovery) off, so no save keeps them: the next frame puts them back while our
		// player is still down. The save still holds the engine's bleedout; loaded, that is a down no flag holds, and it is
		// stood up (DownRules::Self). SKSE's kSaveGame comes before every save the game writes: ours, an autosave, the
		// console's, another mod's.
		if (oursOn || baseOurs || actorOurs || noRecoveryOurs || taken.any()) {
			if (const auto player = RE::PlayerCharacter::GetSingleton()) {
				AllOff(player);
				logs::info("Downed: our flags off for the save (back next frame while a friend is here; phase {})", DownRules::PhaseName(self.Now()));
			}
		}
	}

	void ForgetWorld()
	{
		// Before a load or a new game (one after quitting to the main menu while down too): every flag of ours off the
		// player first, its base above all (a form the load may not write again), so no world begins with them.
		if (oursOn || baseOurs || actorOurs || noRecoveryOurs || taken.any()) {
			if (const auto player = RE::PlayerCharacter::GetSingleton()) {
				AllOff(player);
				logs::info("Downed: our flags off before the load");
			}
		}
		self.Forget();
		goal.reset();
		bodyLies = false;
		hudBack = false;
		SafeSpots::Clear();
		offered.reset();
		starts.Clear();
		for (auto& [id, f] : friends) {
			f.kneel = {};
			f.helper = {};
		}
	}

	std::string MarkAsLeft()
	{
		const auto player = RE::PlayerCharacter::GetSingleton();
		if (!player || !LocalPlayer::InWorld()) {
			return "not in the world";
		}
		Mark(player, Taken{ .baseEssential = true, .actorEssential = true }, true);
		// engine-direct: a test's own mark, on the bit SetNoRecovery writes; the game has a setter for scripts alone, +A0D8C0
		player->GetActorRuntimeData().boolFlags.set(RE::Actor::BOOL_FLAGS::kNoBleedoutRecovery);
		return "marked";
	}

	std::string Describe()
	{
		const auto player = RE::PlayerCharacter::GetSingleton();
		const auto state = player ? player->AsActorState() : nullptr;
		const auto now = Clock::now();
		const auto& c = self.counts;
		std::string out = std::format("phase={} said={} secondsLeft={} oursOn={} essential={} noRecovery={} lifeState={} downs={} helped={} helpsRefused={} ownUps={} gotUp={} upElsewise={} flagless={} standUps={} bledOut={}"
									  " neverUp={} kills={} cameraFixes={} camerasStuck={} knocksEnded={} knocksStuck={} helpsIn={} helpsSent={} downsHeard={} kneels={} kneelsTurnedAway={}",
			DownRules::PhaseName(self.Now()), DownRules::SaidName(self.Says()), self.SecondsLeft(now), oursOn ? 1 : 0,
			player && player->GetActorRuntimeData().boolFlags.all(RE::Actor::BOOL_FLAGS::kEssential) ? 1 : 0, player && player->GetActorRuntimeData().boolFlags.all(RE::Actor::BOOL_FLAGS::kNoBleedoutRecovery) ? 1 : 0, state ? std::to_underlying(state->GetLifeState()) : 0u,
			c.downs, c.helped, c.helpsRefused, c.ownUps, c.gotUp, c.upElsewise, c.flagless, c.standUps, c.bledOut, c.neverUp, c.kills, c.cameraFixes, c.camerasStuck, c.knocksEnded, c.knocksStuck, helpsIn, helpsSent, downsHeard, kneels,
			kneelsTurnedAway);
		const auto camera = RE::PlayerCamera::GetSingleton();
		const auto controls = RE::ControlMap::GetSingleton();
		out += std::format(" marksTaken={} marksHeld={} recoveriesBack={}", marksTaken, taken.any() ? 1 : 0, recoveriesBack);
		out += std::format(" together={} moveLost={} offersSent={} inARow={} {} view={} moves={}", c.together, c.moveLost, offersSent, starts.Row(), SafeSpots::Describe(),
			camera && camera->currentState ? static_cast<int>(camera->currentState->id) : -1, controls && controls->IsMovementControlsEnabled() ? 1 : 0);
		// Our player's health now, and its most: a down read beside what took it (`damage ours`).
		if (const auto values = player ? player->AsActorValueOwner() : nullptr) {
			out += std::format(" health={:.1f} max={:.1f}", values->GetActorValue(RE::ActorValue::kHealth), player->GetActorValueMax(RE::ActorValue::kHealth));
		}
		// What lets our player move after a down (the rig's pad moved a helped player 0 u): the game's movement controls
		// (ControlMap), its AI drive (a package of ours or a scene's), and the engine's own bleedout flag.
		if (player) {
			const auto map = RE::ControlMap::GetSingleton();
			out += std::format(" movement={} fighting={} aiDriven={} bleeding={}", map ? (map->IsMovementControlsEnabled() ? 1 : 0) : -1,
				map ? (map->IsFightingControlsEnabled() ? 1 : 0) : -1, player->GetPlayerFlags().aiControlledToPos || player->GetPlayerFlags().aiControlledPackage ? 1 : 0,
				state && state->IsBleedingOut() ? 1 : 0);
			std::uint32_t enabled = 0;
			std::uint32_t stored = 0;
			if (map) {
				map->GetControlsState(enabled, stored);
			}
			out += std::format(" knock={} ragdoll={}", state ? std::to_underlying(state->GetKnockState()) : 0u, player->IsInRagdollState() ? 1 : 0);
			out += std::format(" looking={} controls={:08X} stored={:08X} storedFixed={} controlsBack={} hudsBack={} movesAgain={} bodiesUp={}", map ? (map->IsLookingControlsEnabled() ? 1 : 0) : -1, enabled, stored, storedFixed,
				controlsBack, hudsBack, self.counts.movesAgain, bodiesUp);
		}
		for (const auto& [id, f] : friends) {
			out += std::format(" | friend player={} said={} secondsLeft={} kneeling={} approaches={} helpsSent={} kneelTurnedAway={}"
							   " endedFar={} endedNoStandIn={} endedUnable={} endedNotWaiting={}",
				id, DownRules::SaidName(f.said), f.secondsLeft, f.kneel.Kneeling() ? 1 : 0, f.helper.approaches, f.helper.sent, f.kneel.turnedAway,
				f.helper.EndedBy(DownRules::Helper::Off::kFar), f.helper.EndedBy(DownRules::Helper::Off::kNoStandIn), f.helper.EndedBy(DownRules::Helper::Off::kUnable),
				f.helper.EndedBy(DownRules::Helper::Off::kNotWaiting));
		}
		return out;
	}
}
