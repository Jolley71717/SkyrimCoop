#include "game/VirtualKeys.h"

#include "MainThread.h"
#include "Config.h"
#include "game/GameThread.h"
#include "game/KeysPlan.h"

#include <Windows.h>

namespace VirtualKeys
{
	namespace
	{
		using KeysPlan::Clock;
		using KeysPlan::Device;

		constexpr std::size_t POLL_SLOT = 2;  // BSIInputDevice::Poll

		using PollFn = void (*)(RE::BSInputDevice*, float);
		PollFn realKeyboardPoll = nullptr;
		PollFn realMousePoll = nullptr;

		std::mutex     lock;  // the polls' thread is not proven to be the dev commands' (threadTold says which it is)
		KeysPlan::Keys keys;

		std::atomic<std::uint64_t> polls[2]{};  // keyboard, mouse
		std::atomic<std::uint64_t> sent{ 0 };   // events added to the game's queue
		std::atomic<bool>          threadTold{ false };

		std::size_t Room(std::uint32_t a_used, std::size_t a_most)
		{
			return a_used < a_most ? a_most - a_used : 0;
		}

		// The game's queue as the devices' own polls left it. Only the mouse's poll moves the mouse, and only the
		// keyboard's adds the characters; held buttons of both kinds are told by their own device, which keeps their time.
		void AddOurs(RE::BSInputDevice* a_device, Device a_kind, float a_delta)
		{
			++polls[a_kind == Device::kMouse ? 1 : 0];
			if (!threadTold.exchange(true)) {
				logs::info("Keys: the game polls its input on the main thread: {}", MainThread::IsMain() ? "yes" : "NO");
			}
			const auto queue = RE::BSInputEventQueue::GetSingleton();
			if (!queue) {
				return;
			}
			std::scoped_lock l{ lock };
			if (keys.Idle()) {
				return;
			}
			const auto now = Clock::now();
			const auto room = [&] { return Room(queue->buttonEventCount, RE::BSInputEventQueue::MAX_BUTTON_EVENTS); };
			// The game's own function for a button's change: it keeps the time held and adds the event.
			for (const auto& edge : keys.Buttons(a_kind, now, room())) {
				a_device->SetButtonState(edge.key.id, a_delta, edge.was, edge.is);
				++sent;
			}
			if (a_kind == Device::kMouse) {
				if (const auto notch = keys.Notch(room())) {
					a_device->SetButtonState(notch->id, a_delta, false, true);
					a_device->SetButtonState(notch->id, a_delta, true, false);
					sent += 2;
				}
				if (Room(queue->mouseEventCount, RE::BSInputEventQueue::MAX_MOUSE_EVENTS) > 0) {  // else the real mouse moved: next poll
					if (const auto step = keys.Moved(now)) {
						queue->AddMouseMoveEvent(step->first, step->second);
						++sent;
					}
				}
			} else if (const auto typed = keys.Typed(Room(queue->charEventCount, RE::BSInputEventQueue::MAX_CHAR_EVENTS))) {
				queue->AddCharEvent(static_cast<std::uint32_t>(*typed));
				++sent;
			}
		}

		// An exception must never escape into the game's input code.
		void Safely(RE::BSInputDevice* a_device, Device a_kind, float a_delta)
		{
			try {
				AddOurs(a_device, a_kind, a_delta);
			} catch (...) {
				static std::atomic<bool> told{ false };
				if (!told.exchange(true)) {
					logs::error("Keys: adding to the game's input failed");
				}
			}
		}

		void KeyboardPoll(RE::BSInputDevice* a_device, float a_delta)
		{
			MainThread::Saw(MainThread::Hook::kInputPoll);
			realKeyboardPoll(a_device, a_delta);
			Safely(a_device, Device::kKeyboard, a_delta);
		}

		void MousePoll(RE::BSInputDevice* a_device, float a_delta)
		{
			MainThread::Saw(MainThread::Hook::kInputPoll);
			realMousePoll(a_device, a_delta);
			Safely(a_device, Device::kMouse, a_delta);
		}

		// Hooks the device class's poll when the slot holds the game's own function and the live device is of that class.
		void Hook(const RE::BSIInputDevice* a_device, std::uintptr_t a_vtable, PollFn a_hook, PollFn& a_original, std::string_view a_what)
		{
			if (!a_device) {
				logs::warn("Keys: the game has no {}; the scripted one is off", a_what);
				return;
			}
			const auto live = *reinterpret_cast<const std::uintptr_t*>(a_device);
			const auto slot = a_vtable + sizeof(void*) * POLL_SLOT;
			const auto current = *reinterpret_cast<const std::uintptr_t*>(slot);
			const auto image = reinterpret_cast<std::uintptr_t>(REX::W32::GetModuleHandleW(nullptr));

			MEMORY_BASIC_INFORMATION info{};
			const bool own = ::VirtualQuery(reinterpret_cast<void*>(current), &info, sizeof(info)) && reinterpret_cast<std::uintptr_t>(info.AllocationBase) == image;
			if (live != a_vtable || !own) {
				logs::warn("Keys: the {} is not the game's own (its class {:#x}, expected {:#x}; its poll {:#x}); the scripted one is off", a_what, live, a_vtable, current);
				return;
			}
			a_original = reinterpret_cast<PollFn>(current);
			REL::safe_write(slot, reinterpret_cast<std::uintptr_t>(a_hook));
			logs::info("Keys: hooked the {}'s poll (game+{:X}) for the developer channel's scripted input", a_what, current - image);
		}

		bool CursorIsWindows()
		{
			const auto input = RE::BSInputDeviceManager::GetSingleton();
			return input && input->IsMouseBackground();
		}

		bool CursorShown()
		{
			const auto ui = RE::UI::GetSingleton();
			return ui && ui->IsMenuOpen(RE::CursorMenu::MENU_NAME);
		}

		// What the game would do with our input now, read before a command answers.
		struct Ignoring
		{
			bool mapped = false;  // a gamepad is in use: mapped keys and the mouse are dropped
			bool text = false;    // a text box is open: mapped keys are dropped, characters are taken
		};
		Ignoring Read()
		{
			const auto map = RE::ControlMap::GetSingleton();
			if (!map) {
				return {};
			}
			const auto& data = map->GetRuntimeData();
			return { data.ignoreKeyboardMouse, data.textEntryCount > 0 };
		}

		std::string Status()
		{
			const auto       ignoring = Read();
			std::scoped_lock l{ lock };
			return std::format("keyboard={} mouse={} polls=[{},{}] sent={} {} ignored={} textbox={} cursor={}", realKeyboardPoll ? "hooked" : "off", realMousePoll ? "hooked" : "off",
				polls[0].load(), polls[1].load(), sent.load(), keys.Describe(), ignoring.mapped ? 1 : 0, ignoring.text ? 1 : 0,
				!CursorShown() ? "none" : CursorIsWindows() ? "windows" : "game");
		}
	}

	void Install()
	{
		if (!Config::Get().devChannel) {
			return;
		}
		static bool done = false;
		if (done) {
			return;
		}
		done = true;
		const auto input = RE::BSInputDeviceManager::GetSingleton();
		if (!input) {
			logs::warn("Keys: the game has no input devices yet; the scripted keyboard and mouse are off");
			return;
		}
		Hook(input->GetKeyboard(), REL::Relocation<std::uintptr_t>{ RE::VTABLE_BSWin32KeyboardDevice[0] }.address(), &KeyboardPoll, realKeyboardPoll, "keyboard");
		Hook(input->GetMouse(), REL::Relocation<std::uintptr_t>{ RE::VTABLE_BSWin32MouseDevice[0] }.address(), &MousePoll, realMousePoll, "mouse");
	}

	std::string Command(std::string_view a_args)
	{
		auto parsed = KeysPlan::Parse(a_args);
		if (const auto error = std::get_if<std::string>(&parsed)) {
			return *error;
		}
		const auto& command = std::get<KeysPlan::Command>(parsed);
		using Kind = KeysPlan::Command::Kind;
		if (command.kind == Kind::kStatus) {
			return Status();
		}
		const bool mouse = command.kind == Kind::kMove || command.kind == Kind::kWheel || std::ranges::any_of(command.keys, [](auto a_key) { return a_key.device == Device::kMouse; });
		const bool keyboard = command.kind == Kind::kType || std::ranges::any_of(command.keys, [](auto a_key) { return a_key.device == Device::kKeyboard; });
		if ((mouse && !realMousePoll) || (keyboard && !realKeyboardPoll)) {
			return "error: the game's keyboard or mouse isn't hooked (see the log)";
		}
		const auto ignoring = Read();
		if (command.kind == Kind::kMove && ignoring.mapped) {
			return "error: the game ignores the mouse while it sees a gamepad: pad unplug first";
		}
		if (command.kind == Kind::kMove && CursorShown() && CursorIsWindows()) {
			return "error: this game's menu cursor follows Windows' own (bBackgroundMouse=1), which is never moved; use the pad's left stick";
		}
		if (command.kind == Kind::kType && !ignoring.text) {
			return "error: no text box is open";
		}

		const auto  now = Clock::now();
		std::string what;
		{
			std::scoped_lock l{ lock };
			switch (command.kind) {
			case Kind::kStatus:
				break;
			case Kind::kOff:
				keys.Off(now);
				what = "let go of everything";
				break;
			case Kind::kPress:
				if (!keys.HasRoomFor(command.keys)) {
					return std::format("error: at most {} keys are held at once; {}", KeysPlan::MAX_KEYS, keys.Describe());
				}
				for (const auto key : command.keys) {
					keys.Press(key, now + command.hold.value_or(KeysPlan::TAP));
					what += (what.empty() ? "" : "+") + KeysPlan::Name(key);
				}
				what = std::format("press {} for {} ms", what, command.hold.value_or(KeysPlan::TAP).count());
				break;
			case Kind::kUp:
				for (const auto key : command.keys) {
					keys.Up(key, now);
					what += (what.empty() ? "up " : "+") + KeysPlan::Name(key);
				}
				break;
			case Kind::kMove:
				keys.Move(command.x, command.y, now, command.hold.value_or(std::chrono::milliseconds{ 0 }));
				what = std::format("move {} {} over {} ms", command.x, command.y, command.hold.value_or(std::chrono::milliseconds{ 0 }).count());
				break;
			case Kind::kWheel:
				keys.Wheel(command.notches);
				what = std::format("wheel {}", command.notches);
				break;
			case Kind::kType:
				keys.Type(command.text);
				what = std::format("type {} characters", command.text.size());  // never the text: it may be a name or a password
				break;
			}
		}
		logs::info("Keys: {}", what);
		// The button still goes out (a menu of ours may read its number), but the game's own controls won't take it.
		const bool pressed = command.kind == Kind::kPress || command.kind == Kind::kWheel;
		const auto warning = !pressed            ? "" :
		                     ignoring.mapped     ? " WARNING: the game sees a gamepad and ignores mapped keys and the mouse (pad unplug first)" :
		                     ignoring.text && keyboard ? " WARNING: a text box is open, so the game ignores mapped keys" :
		                                           "";
		return what + " " + Status() + warning;
	}
}
