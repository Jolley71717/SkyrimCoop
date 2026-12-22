// ShootCam: a small test helper for taking pictures of a session. It is not part of SkyrimCoop, of its build or of any
// release. It puts the game's own free camera where a line of text says, hides the menus and HUD, and works the
// sliders of the character menu while that menu is open, so a new character can be given a face without a save.
//
// What it does not do: it hooks nothing, runs no console command, and loads or makes no save. It writes its own log and
// the token file, no other file. The one thing it can make the game write is a picture (shot), and it refuses that unless
// the game was started with SHOOTCAM_PICTURES=1 in its environment.
//
// It listens on 127.0.0.1:7795 only. A connection sends two lines, "auth <token>" and one command, and gets a line back
// for each ("ok", then the answer). The token is made new at each start and written to ShootCam.token beside SKSE's logs;
// it is never logged. The whole list of commands:
//   cam <x> <y> <z> <yaw deg> <pitch deg> [fov]   the free camera there (yaw 0 north, 90 east; pitch down is positive)
//   aim <x> <y> <z> <tx> <ty> <tz> [fov]          the free camera there, looking at that point
//   pos               where the camera is
//   off               back to the player's own camera
//   hud <0|1>         the menus and HUD shown
//   shot              the game's own screenshot, where that was allowed at the start
// and, only while the character menu is open:
//   races             its races, each with its number, and which is chosen
//   sliders           its sliders for this race and sex: place, what it calls, type, index, min, max, value, name
//   race <n>          chooses that race
//   sex <0|1>         chooses that sex
//   set <place> <v>   moves the slider at that place to that value, within its own limits
//   name <text>       the name at its end, which closes it: letters, blanks, - and ', 26 at most
#include "../../src/DevLine.h"

#include <array>
#include <future>

#include <WinSock2.h>
#include <WS2tcpip.h>
#include <bcrypt.h>

#ifndef SHOOTCAM_COMMIT
#	define SHOOTCAM_COMMIT "unknown"
#endif

namespace
{
	constexpr std::uint16_t PORT = 7795;
	constexpr float         DEG = 57.29577951f;
	constexpr auto          GAME_TIMEOUT = 5s;
	constexpr auto          LINE_TIMEOUT = 5s;  // for a whole line: a client that is slow or says nothing must not hold the door

	std::string token;
	bool        pictures = false;

	std::string Camera()
	{
		const auto cam = RE::PlayerCamera::GetSingleton();
		if (!cam || !cam->cameraRoot) {
			return "error: no camera";
		}
		const auto& at = cam->cameraRoot->world.translate;
		std::string out = std::format("free={} x={:.1f} y={:.1f} z={:.1f} fov={:.1f}", cam->IsInFreeCameraMode() ? 1 : 0, at.x, at.y, at.z, cam->worldFOV);
		if (cam->IsInFreeCameraMode()) {
			const auto free = static_cast<RE::FreeCameraState*>(cam->currentState.get());
			out += std::format(" yaw={:.2f} pitch={:.2f}", free->rotation.y * DEG, free->rotation.x * DEG);
		}
		return out;
	}

	std::string Place(RE::NiPoint3 a_at, float a_yaw, float a_pitch, std::optional<float> a_fov)
	{
		const auto cam = RE::PlayerCamera::GetSingleton();
		if (!cam) {
			return "error: no camera";
		}
		if (!cam->IsInFreeCameraMode()) {
			cam->ToggleFreeCameraMode(false);
		}
		if (!cam->IsInFreeCameraMode()) {
			return "error: the free camera did not come on";
		}
		const auto free = static_cast<RE::FreeCameraState*>(cam->currentState.get());
		free->translation = a_at;
		free->rotation.x = a_pitch;
		free->rotation.y = a_yaw;
		if (a_fov) {
			cam->worldFOV = *a_fov;
		}
		return std::format("placed x={:.1f} y={:.1f} z={:.1f} yaw={:.2f} pitch={:.2f}", a_at.x, a_at.y, a_at.z, a_yaw * DEG, a_pitch * DEG);
	}

	std::string CameraCommand(const std::string& a_verb, std::istringstream& a_in)
	{
		std::vector<float> n;
		for (float v; a_in >> v;) {
			n.push_back(v);
		}
		const auto fov = [&n](std::size_t a_at) { return n.size() > a_at ? std::optional{ n[a_at] } : std::nullopt; };
		if (a_verb == "cam" && (n.size() == 5 || n.size() == 6)) {
			return Place({ n[0], n[1], n[2] }, n[3] / DEG, n[4] / DEG, fov(5));
		}
		if (a_verb == "aim" && (n.size() == 6 || n.size() == 7)) {
			const float dx = n[3] - n[0], dy = n[4] - n[1], dz = n[5] - n[2];
			return Place({ n[0], n[1], n[2] }, std::atan2(dx, dy), -std::atan2(dz, std::sqrt(dx * dx + dy * dy)), fov(6));
		}
		if (a_verb == "pos") {
			return Camera();
		}
		if (a_verb == "off") {
			if (const auto cam = RE::PlayerCamera::GetSingleton(); cam && cam->IsInFreeCameraMode()) {
				cam->ToggleFreeCameraMode(false);
			}
			return Camera();
		}
		if (a_verb == "hud" && n.size() == 1) {
			const auto ui = RE::UI::GetSingleton();
			if (!ui) {
				return "error: no ui";
			}
			ui->ShowMenus(n[0] != 0.0f);
			return std::format("hud={}", n[0] != 0.0f ? 1 : 0);
		}
		if (a_verb == "shot") {
			const auto controls = RE::MenuControls::GetSingleton();
			if (!pictures) {
				return "error: pictures are not allowed in this game";
			}
			if (!controls || !controls->screenshotHandler) {
				return "error: no screenshot handler";
			}
			controls->screenshotHandler->screenshotQueued = true;
			return "asked";
		}
		return "error: wrong numbers for " + a_verb;
	}

	// The character menu's own callbacks, called as its movie calls them: its answer's number first, then the arguments.
	std::string FaceCommand(const std::string& a_verb, std::istringstream& a_in)
	{
		const auto ui = RE::UI::GetSingleton();
		const auto menu = ui ? ui->GetMenu<RE::RaceSexMenu>() : nullptr;
		if (!menu || !menu->uiMovie || !menu->fxDelegate) {
			return "error: the character menu is not open";
		}
		auto&      data = menu->GetRuntimeData();
		const auto sex = std::to_underlying(data.sex.get());
		if (sex > 1 || data.raceIndex >= data.sliderData[sex].size()) {
			return "error: the character menu has no sliders yet";
		}
		const auto& races = data.sliderData[sex];
		const auto& sliders = races[data.raceIndex].sliders;
		std::string out = std::format("sex={} race={}", sex, data.raceIndex);
		if (a_verb == "races") {
			for (std::uint32_t i = 0; i < races.size(); ++i) {
				const char* id = races[i].race ? races[i].race->GetFormEditorID() : nullptr;
				out += std::format(" | {} {}", i, id && *id ? id : "-");
			}
			return out;
		}
		if (a_verb == "sliders") {
			for (std::uint32_t i = 0; i < sliders.size(); ++i) {
				const auto& one = sliders[i];
				out += std::format(" | {} {} type={} index={} {:g}..{:g} now={:g} \"{}\"", i, one.callback, one.type, one.index, one.min, one.max, one.value, one.name ? one.name : "");
			}
			return out;
		}
		const auto call = [&menu](const char* a_what, std::initializer_list<RE::GFxValue> a_args) {
			std::vector<RE::GFxValue> args{ RE::GFxValue{ 0.0 } };
			args.insert(args.end(), a_args);
			menu->fxDelegate->Callback(menu->uiMovie.get(), a_what, args.data(), static_cast<std::uint32_t>(args.size()));
			return std::string{ "done" };
		};
		if (a_verb == "name") {
			std::string text;
			std::getline(a_in >> std::ws, text);
			if (text.empty() || text.size() > 26 || !std::ranges::all_of(text, [](unsigned char c) { return std::isalpha(c) || c == ' ' || c == '-' || c == '\''; })) {
				return "error: name <letters, blanks, - and ', 26 at most>";
			}
			return call("ChangeName", { RE::GFxValue{ text.c_str() } });
		}
		std::uint32_t which = 0;
		if (!(a_in >> which)) {
			return "error: wrong numbers for " + a_verb;
		}
		if (a_verb == "race") {
			return which < races.size() ? call("ChangeRace", { RE::GFxValue{ static_cast<double>(which) }, RE::GFxValue{ 0.0 } }) : "error: no such race";
		}
		if (a_verb == "sex") {
			return which <= 1 ? call("ChangeSex", { RE::GFxValue{ static_cast<double>(which) } }) : "error: sex <0|1>";
		}
		// set
		double value = 0;
		if (!(a_in >> value)) {
			return "error: wrong numbers for " + a_verb;
		}
		if (which >= sliders.size() || value < sliders[which].min || value > sliders[which].max) {
			return "error: no such slider, or a value past its limits";
		}
		const std::string what{ sliders[which].callback };  // a copy: the call may build the sliders anew
		return call(what.c_str(), { RE::GFxValue{ value }, RE::GFxValue{ static_cast<double>(which) } });
	}

	using Command = std::string (*)(const std::string&, std::istringstream&);

	Command Find(std::string_view a_verb)
	{
		static constexpr std::array CAMERA{ "cam"sv, "aim"sv, "pos"sv, "off"sv, "hud"sv, "shot"sv };
		static constexpr std::array FACE{ "races"sv, "sliders"sv, "race"sv, "sex"sv, "set"sv, "name"sv };
		return std::ranges::contains(CAMERA, a_verb) ? CameraCommand : std::ranges::contains(FACE, a_verb) ? FaceCommand : nullptr;
	}

	std::string Answer(const std::string& a_line)
	{
		std::istringstream in{ a_line };
		std::string        verb;
		in >> verb;
		const auto command = Find(verb);
		if (!command) {
			return "error: cam|aim|pos|off|hud|shot|races|sliders|race|sex|set|name";
		}
		const auto told = std::make_shared<std::promise<std::string>>();
		const auto dropped = std::make_shared<std::atomic<bool>>(false);  // a caller that gave up does not want it done later
		auto       later = told->get_future();
		const auto run = [told, dropped, command, verb, rest = std::make_shared<std::istringstream>(std::move(in))] {
			told->set_value(dropped->load() ? std::string{} : command(verb, *rest));
		};
		// an open menu holds the world's own tasks: what is asked of it goes by the menus' queue
		if (command == FaceCommand) {
			SKSE::GetTaskInterface()->AddUITask(run);
		} else {
			SKSE::GetTaskInterface()->AddTask(run);
		}
		if (later.wait_for(GAME_TIMEOUT) != std::future_status::ready) {
			dropped->store(true);
			return "error: the game did not answer in 5 s";
		}
		return later.get();
	}

	// One line, or nothing when it did not end in time, was too long or the client left.
	std::string ReadLine(SOCKET a_from)
	{
		const auto  until = std::chrono::steady_clock::now() + LINE_TIMEOUT;
		std::string line;
		while (line.size() < 500) {
			const auto left = std::chrono::duration_cast<std::chrono::microseconds>(until - std::chrono::steady_clock::now()).count();
			if (left <= 0) {
				return {};
			}
			fd_set ready{};
			FD_SET(a_from, &ready);
			const timeval wait{ static_cast<long>(left / 1000000), static_cast<long>(left % 1000000) };
			char          c = 0;
			if (select(0, &ready, nullptr, nullptr, &wait) != 1 || recv(a_from, &c, 1, 0) != 1) {
				return {};
			}
			if (c == '\n') {
				return line;
			}
			if (c != '\r') {
				line += c;
			}
		}
		return {};
	}

	void Send(SOCKET a_to, std::string a_reply)
	{
		std::ranges::replace(a_reply, '\n', ' ');
		a_reply += '\n';
		for (std::size_t sent = 0; sent < a_reply.size();) {
			const int n = send(a_to, a_reply.data() + sent, static_cast<int>(a_reply.size() - sent), 0);
			if (n <= 0) {
				return;
			}
			sent += static_cast<std::size_t>(n);
		}
	}

	bool MakeToken()
	{
		std::array<std::uint8_t, 32> bytes{};
		const auto                   folder = SKSE::log::log_directory();
		if (!folder || BCryptGenRandom(nullptr, bytes.data(), static_cast<ULONG>(bytes.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0) {
			return false;
		}
		for (const auto b : bytes) {
			token += std::format("{:02x}", b);
		}
		std::ofstream file{ *folder / "ShootCam.token", std::ios::trunc | std::ios::binary };
		file << token;
		file.close();
		return !file.fail();
	}

	void Serve()
	{
		WSADATA data{};
		if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
			return;
		}
		const SOCKET door = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		sockaddr_in  at{};
		at.sin_family = AF_INET;
		at.sin_port = htons(PORT);
		at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		if (door == INVALID_SOCKET || bind(door, reinterpret_cast<sockaddr*>(&at), sizeof(at)) != 0 || listen(door, 4) != 0) {
			logs::error("port {} is taken: not started", PORT);
			return;
		}
		logs::info("listening on 127.0.0.1:{}, pictures {}", PORT, pictures ? "allowed" : "refused");
		for (;;) {
			const SOCKET one = accept(door, nullptr, nullptr);
			if (one == INVALID_SOCKET) {
				std::this_thread::sleep_for(100ms);
				continue;
			}
			const DWORD slow = 5000;  // nor one that does not take its answer
			setsockopt(one, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&slow), sizeof(slow));
			if (DevLine::Authorises(ReadLine(one), token)) {
				Send(one, "ok");
				if (const auto line = ReadLine(one); !line.empty()) {
					Send(one, Answer(line));
				}
			} else {
				logs::warn("refused a connection that did not give the token");
				Send(one, "error: not authorized");
			}
			closesocket(one);
		}
	}
}

SKSEPluginInfo(.Version = { 0, 2, 0, 0 }, .Name = "ShootCam", .RuntimeCompatibility = SKSE::VersionIndependence::AddressLibrary)

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse);
	logs::info("ShootCam, commit " SHOOTCAM_COMMIT);
	char allowed[4]{};
	pictures = GetEnvironmentVariableA("SHOOTCAM_PICTURES", allowed, sizeof(allowed)) == 1 && allowed[0] == '1';
	if (!MakeToken()) {
		logs::error("could not write the token file: not started");
		return true;
	}
	std::thread{ Serve }.detach();
	return true;
}
