#include "game/PathTo.h"

#include "ActionLog.h"
#include "Numbers.h"
#include "game/EngineDelete.h"
#include "game/PathPlan.h"
#include "net/Session.h"

#include <Windows.h>

// What the engine is asked to do, read from SkyrimSE.exe 1.7.104:
//
//  - The player is made AI-driven as Game.SetPlayerAIDriven makes it (its native, +A2AE50 id 55577, calls
//    PlayerCharacter::SetAIDriven, +7559F0 id 40586): its movement controller is switched to the AI's, and
//    PlayerCharacter+0xBEA bit 3 (aiControlledPackage) set. Only then does the player run packages at all: Actor's package
//    evaluation (+67F7B0 id 37401) leaves the player alone unless PlayerCharacter::IsAIControlled (+7517D0 id 40550:
//    0xBEA & 0xE) says yes.
//  - The package is made as the engine makes its own Travel to a reference (+681AF0 id 37418, for an actor; +749750
//    id 40486, the player's): TESPackage::CreatePackage(kTravel) (+496A80 id 29496), SetPackType (+497810 id 29525), the
//    flags as the player's own Travel sets them (bit 1 off, kMustComplete on) and the preferred speed as +681AF0 does
//    (kPreferredSpeed, maxSpeed at +0x26: +498870 id 29544), the procedure kExploreTravel; its location a PackageLocation
//    made on the stack (ctor +4A3370 id 29796, near a reference +4A36B0 id 29811, radius +4A3530 id 29801, an int, dtor
//    +4A3460 id 29798) and copied in by TESPackage::SetLocation (+497DD0 id 29526); the process's package start time
//    stamped (+6E8370 id 39116) and the package put on the player run-once (Actor::PutCreatedPackage, vtable 0xDF,
//    +691590 id 37570: temp sets AIProcess::SetRunOncePackage, +721F70 id 39849; created marks it the engine's to free).
//  - Let go as the engine lets an AI-driven player go (+725400 id 39923, +71DEC0 id 39762): the run-once package cleared
//    (SetRunOncePackage(null)) and SetAIDriven(false).
//  - A point is a reference too: an XMarker (0x3B) placed at our player (TESObjectREFR::PlaceObjectAtMe: TESDataHandler::
//    CreateReferenceAtLocation, +1BC1C0 id 13723) and moved there (TESObjectREFR::SetPosition, +2F0EF0 id 19790: it writes the
//    position and leaves the cell as it was, so a point is for somewhere in or near our player's own cell), disabled and
//    deleted after.
namespace PathTo
{
	namespace
	{
		using Clock = PathPlan::Clock;

		constexpr RE::FormID XMARKER = 0x3B;
		constexpr auto       LOG_EVERY = std::chrono::seconds(1);

		// PackageLocation (0x18 bytes) made on the stack, as +681AF0 makes one.
		struct alignas(8) LocationScratch
		{
			std::byte bytes[0x18];
		};
		static_assert(sizeof(LocationScratch) == sizeof(RE::PackageLocation));

		void LocationMake(LocationScratch* a_location)
		{
			using func_t = void(LocationScratch*);
			static REL::Relocation<func_t> func{ REL::RelocationID(28994, 29796) };  // +4A3370; SE +441130
			func(a_location);
		}

		void LocationNear(LocationScratch* a_location, RE::TESObjectREFR* a_ref)
		{
			using func_t = void(LocationScratch*, RE::TESObjectREFR*);
			static REL::Relocation<func_t> func{ REL::RelocationID(29005, 29811) };  // +4A36B0; SE +441450
			func(a_location, a_ref);
		}

		void LocationRadius(LocationScratch* a_location, std::uint32_t a_radius)
		{
			using func_t = void(LocationScratch*, std::uint32_t);
			static REL::Relocation<func_t> func{ REL::RelocationID(28999, 29801) };  // +4A3530; SE +4412E0
			func(a_location, a_radius);
		}

		void LocationDrop(LocationScratch* a_location)
		{
			using func_t = void(LocationScratch*);
			static REL::Relocation<func_t> func{ REL::RelocationID(28996, 29798) };  // +4A3460; SE +441220
			func(a_location);
		}

		void PackageLocationSet(RE::TESPackage* a_package, LocationScratch* a_location)
		{
			using func_t = void(RE::TESPackage*, LocationScratch*);
			static REL::Relocation<func_t> func{ REL::RelocationID(28752, 29526) };  // +497DD0; SE +4359C0
			func(a_package, a_location);
		}

		void StampPackageStart(RE::AIProcess* a_process)
		{
			using func_t = void(RE::AIProcess*);
			static REL::Relocation<func_t> func{ REL::RelocationID(38158, 39116) };  // +6E8370; SE +642F50
			func(a_process);
		}

		RE::AIProcess* Process(RE::PlayerCharacter* a_player)
		{
			return a_player ? a_player->GetActorRuntimeData().currentProcess : nullptr;
		}

		struct Walking
		{
			PathPlan::Path        path;
			std::string           target;  // the target named as the line names it
			RE::FormID            ref = 0;
			RE::ObjectRefHandle   marker;  // a point's XMarker
			bool                  sessionAtStart = false;
			Clock::time_point     nextLog{};
		};

		std::optional<Walking>    walking;
		std::string               lastWalk = "none";
		RE::TESPackage*           ours = nullptr;  // the package we put on the player last (compared, never read)
		bool                      driven = false;  // we made the player AI-driven
		std::vector<PathPlan::WatchedKey> watchKeys;
		PathPlan::KeyEdges        edges;

		bool GameInFront()
		{
			DWORD      pid = 0;
			const auto window = ::GetForegroundWindow();
			if (window) {
				::GetWindowThreadProcessId(window, &pid);
			}
			return pid == ::GetCurrentProcessId();
		}

		// The game's gameplay keys, from its control map (the keyboard's and the mouse's).
		std::vector<PathPlan::WatchedKey> ReadKeys()
		{
			std::vector<PathPlan::Binding> bindings;
			const auto map = RE::ControlMap::GetSingleton();
			const auto context = map ? map->controlMap[RE::UserEvents::INPUT_CONTEXT_ID::kGameplay] : nullptr;
			if (!context) {
				return {};
			}
			const auto read = [&](RE::INPUT_DEVICE a_device, PathPlan::KeyDevice a_ours) {
				for (const auto& m : context->deviceMappings[a_device]) {
					if (m.inputKey != 0xFF && m.eventID.c_str()) {
						bindings.push_back({ m.eventID.c_str(), a_ours, static_cast<std::int32_t>(m.inputKey), m.userEventGroupFlag.underlying() });
					}
				}
			};
			read(RE::INPUT_DEVICE::kKeyboard, PathPlan::KeyDevice::kKeyboard);
			read(RE::INPUT_DEVICE::kMouse, PathPlan::KeyDevice::kMouse);
			return PathPlan::KeysToWatch(bindings);
		}

		// A watched key the person playing pressed, named ("" for none). Watched only while the game is in front with no
		// menu up: the rig's keys go into the game's own input queue, never Windows', so only a person's are seen here.
		std::string KeyPressed(bool a_watch)
		{
			if (!a_watch || !GameInFront()) {
				edges.Reset();
				return {};
			}
			std::vector<PathPlan::KeyEdges::State> states;
			states.reserve(watchKeys.size());
			std::vector<std::uint32_t> vks;
			for (const auto& w : watchKeys) {
				std::uint32_t vk = w.key.code;
				if (w.key.device == PathPlan::KeyDevice::kKeyboard) {
					vk = ::MapVirtualKeyW(PathPlan::ScanForWindows(w.key.code), MAPVK_VSC_TO_VK_EX);
				}
				vks.push_back(vk);
				states.push_back({ vk, vk != 0 && (::GetAsyncKeyState(static_cast<int>(vk)) & 0x8000) != 0 });
			}
			const auto pressed = edges.Poll(states);
			if (!pressed || *pressed == 0) {
				return {};
			}
			for (std::size_t i = 0; i < vks.size(); ++i) {
				if (vks[i] == *pressed) {
					return std::format("{} (key 0x{:02X})", watchKeys[i].userEvent, watchKeys[i].key.code);
				}
			}
			return "a key";
		}

		RE::TESObjectREFR* TargetRef(const Walking& a_walk)
		{
			if (a_walk.ref != 0) {
				const auto ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_walk.ref);
				return ref && !ref->IsDeleted() ? ref : nullptr;
			}
			return a_walk.marker.get().get();
		}

		// Let go of the player: the run-once package cleared if it is still ours, AI-driven off if we turned it on.
		void Release()
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			if (const auto process = Process(player); process && ours && process->GetRunningPackage() == ours) {
				process->SetRunOncePackage(nullptr, player);
			}
			ours = nullptr;
			if (driven && player) {
				player->SetAIDriven(false);
			}
			driven = false;
		}

		bool Drive(RE::TESObjectREFR* a_target, const PathPlan::Command& a_command)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto process = Process(player);
			if (!player || !process || !a_target) {
				return false;
			}
			if (!driven || !player->GetPlayerFlags().aiControlledPackage) {
				player->SetAIDriven(true);
				driven = true;
			}
			const auto package = RE::TESPackage::CreatePackage(RE::PACKAGE_TYPE::kTravel);
			if (!package) {
				return false;
			}
			package->SetPackType(RE::PACKAGE_TYPE::kTravel);
			using Flag = RE::PACKAGE_DATA::GeneralFlag;
			auto& flags = package->packData.packFlags;
			flags = static_cast<Flag>((flags.underlying() & ~0x2u) | static_cast<std::uint32_t>(Flag::kMustComplete) | static_cast<std::uint32_t>(Flag::kPreferredSpeed));
			package->packData.maxSpeed = static_cast<RE::PACKAGE_DATA::PreferredSpeed>(PathPlan::Speed(a_command.speed));
			package->procedureType = RE::PACKAGE_PROCEDURE_TYPE::kExploreTravel;

			// The engine's package is done within its radius: a little inside ours, so ours is met first.
			LocationScratch location;
			LocationMake(&location);
			LocationNear(&location, a_target);
			LocationRadius(&location, static_cast<std::uint32_t>(std::max(16.0f, a_command.radius * 0.75f)));
			PackageLocationSet(package, &location);
			LocationDrop(&location);

			StampPackageStart(process);
			player->PutCreatedPackage(package, true, true, false);
			ours = package;
			return true;
		}

		void DropMarker(Walking& a_walk)
		{
			if (const auto marker = a_walk.marker.get()) {
				ActionLog::Did("disable", marker);
				// It has no 3D, and a plain reference's disable runs at once (+2F2D70), so both steps are taken now. The
				// walk's package, let go of before this, names it by its handle: that finds nothing from here on.
				marker->Disable();
				EngineDelete::Delete(marker.get(), EngineDelete::Kind::kMarker, false, false);
			}
			a_walk.marker.reset();
		}

		void End()
		{
			if (!walking) {
				return;
			}
			Release();
			const auto now = Clock::now();
			lastWalk = PathPlan::Describe(walking->path, walking->target, now);
			logs::info("PathTo: pathto {}", lastWalk);
			DropMarker(*walking);
			walking.reset();
			edges.Reset();
		}

		void Stop(std::string a_why)
		{
			if (!walking) {
				return;
			}
			walking->path.Stop(std::move(a_why));
			End();
		}

		// What a menu is up that the walk waits out ("" for none): one that pauses the game, or a conversation.
		std::string MenuUp(RE::UI* a_ui)
		{
			if (!a_ui) {
				return {};
			}
			for (const auto name : { RE::DialogueMenu::MENU_NAME, RE::Console::MENU_NAME, RE::MapMenu::MENU_NAME, RE::InventoryMenu::MENU_NAME,
					 RE::TweenMenu::MENU_NAME, RE::JournalMenu::MENU_NAME, RE::ContainerMenu::MENU_NAME, RE::BarterMenu::MENU_NAME }) {
				if (a_ui->IsMenuOpen(name)) {
					return std::string{ name };
				}
			}
			return a_ui->GameIsPaused() ? "a menu that pauses the game" : std::string{};
		}
	}

	std::string Command(std::string_view a_args)
	{
		auto parsed = PathPlan::Parse(a_args);
		if (const auto error = std::get_if<std::string>(&parsed)) {
			return *error;
		}
		const auto& command = std::get<PathPlan::Command>(parsed);
		using Kind = PathPlan::Command::Kind;
		if (command.kind == Kind::kStatus) {
			if (!walking) {
				return std::format("not walking; last: {}", lastWalk);
			}
			return PathPlan::Describe(walking->path, walking->target, Clock::now());
		}
		if (command.kind == Kind::kStop) {
			Stop("stop");
			return std::format("stopped; last: {}", lastWalk);
		}
		const auto player = RE::PlayerCharacter::GetSingleton();
		if (!player || !player->GetParentCell()) {
			return "error: not in game";
		}
		if (player->IsDead()) {
			return "error: our player is dead";
		}
		if (!Process(player)) {
			return "error: our player has no AI process";
		}

		Walking next{ PathPlan::Path{ Clock::now(), command }, {}, 0, {}, Session::Active(), {} };
		RE::NiPoint3 to;
		if (command.kind == Kind::kRef) {
			const auto ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(command.ref);
			if (!ref || ref->IsDeleted()) {
				return "error: no such reference";
			}
			if (ref == player) {
				return "error: that is our player";
			}
			next.ref = command.ref;
			next.target = std::format("{:08X}", command.ref);
			to = ref->GetPosition();
		} else {
			const auto base = RE::TESForm::LookupByID<RE::TESBoundObject>(XMARKER);
			ActionLog::Did("place a copy of", base);
			const auto placed = base ? player->PlaceObjectAtMe(base, false) : RE::NiPointer<RE::TESObjectREFR>{};
			if (!placed) {
				return "error: no marker could be placed for the point";
			}
			to = RE::NiPoint3{ command.x, command.y, command.z };
			ActionLog::Did("move", placed);
			placed->SetPosition(Numbers::Point(to, placed->GetPosition(), "a walk's end"));  // engine-direct: the game's own placing of a reference, +2F0EF0
			next.marker = placed->CreateRefHandle();
			next.target = std::format("({:.0f},{:.0f},{:.0f})", command.x, command.y, command.z);
		}
		if (walking) {
			Stop("replaced by a new pathto");
		}
		watchKeys = ReadKeys();
		edges.Reset();
		walking.emplace(std::move(next));
		const auto me = player->GetPosition();
		logs::info("PathTo: pathing to {} from ({:.0f},{:.0f},{:.0f}), speed {:.2f} (package speed {}), radius {:.0f}, timeout {} s, {} keys watched", walking->target,
			me.x, me.y, me.z, command.speed, PathPlan::Speed(command.speed), command.radius,
			std::chrono::duration_cast<std::chrono::seconds>(command.timeout).count(), watchKeys.size());
		return std::format("pathing to {} from ({:.0f},{:.0f}), {:.0f} away, speed {:.2f}, radius {:.0f}", walking->target, me.x, me.y,
			std::hypot(to.x - me.x, to.y - me.y), command.speed, command.radius);
	}

	void Frame()
	{
		if (!walking) {
			return;
		}
		const auto player = RE::PlayerCharacter::GetSingleton();
		const auto ui = RE::UI::GetSingleton();
		const auto now = Clock::now();

		PathPlan::Facts facts;
		facts.inGame = player && player->GetParentCell();
		facts.dead = player && player->IsDead();
		facts.loading = ui && ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME);
		facts.menu = MenuUp(ui);
		facts.sessionLeft = walking->sessionAtStart && !Session::Active();
		facts.key = KeyPressed(facts.inGame && !facts.loading && facts.menu.empty());
		const auto target = TargetRef(*walking);
		facts.targetHere = target != nullptr && !target->IsDisabled();
		if (player) {
			const auto me = player->GetPosition();
			facts.at = { me.x, me.y, me.z };
			if (target) {
				const auto to = target->GetPosition();
				facts.flat = std::hypot(to.x - me.x, to.y - me.y);
				facts.dz = to.z - me.z;
			}
		}
		const auto process = Process(player);
		facts.driven = driven && ours && process && process->GetRunningPackage() == ours && player->GetPlayerFlags().aiControlledPackage;

		const auto decision = walking->path.Step(now, facts);
		if (!decision.log.empty()) {
			logs::info("PathTo: {}", decision.log);
		}
		switch (decision.action) {
		case PathPlan::Action::kDrive:
			if (!Drive(target, walking->path.What())) {
				walking->path.Stop("the engine took no package");
				End();
				return;
			}
			break;
		case PathPlan::Action::kRelease:
			Release();
			edges.Reset();
			break;
		case PathPlan::Action::kEnd:
			End();
			return;
		case PathPlan::Action::kNone:
			break;
		}
		if (now >= walking->nextLog) {
			walking->nextLog = now + LOG_EVERY;
			const auto package = process ? process->GetRunningPackage() : nullptr;
			logs::info("PathTo: pathto {} driven={} running={}", PathPlan::Describe(walking->path, walking->target, now), facts.driven ? 1 : 0,
				package ? static_cast<int>(package->packData.packType.underlying()) : -1);
		}
	}

	void ForgetWorld(std::string_view a_why)
	{
		Stop(std::string{ a_why });
	}

	void BeforeSave()
	{
		if (!walking) {
			return;
		}
		Release();
		walking->path.HoldForSave(Clock::now());
		logs::info("PathTo: let go for the save");
	}
}
