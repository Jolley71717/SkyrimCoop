#include "SourceTree.h"
#include "Test.h"

#include "steam/SteamPath.h"

#include <algorithm>
#include <cctype>

// How each Steam interface is reached (src/steam/SteamPath.h): the flat exports of 1.7.104's steam_api64.dll, or the
// vtable of an interface asked of the Steam client on 1.5.97, whose old library has no flat exports for them.

namespace
{
	using SteamPath::Lookup;
	using SteamPath::Path;

	// Stand-ins for Steam's interfaces: real C++ classes, so the compiler lays out their vtables and returns their class
	// values the way Steam's own (MSVC-built) interfaces do.
	class FakeId
	{
	public:
		FakeId(std::uint64_t a_value) :
			value(a_value)
		{}
		FakeId(const FakeId&) = default;

		std::uint64_t value;
	};
	static_assert(sizeof(FakeId) == 8);

	class FakeInterface
	{
	public:
		virtual int          First() = 0;                                  // slot 0
		virtual FakeId       Id() = 0;                                     // slot 1: CSteamID GetSteamID()
		virtual FakeId       IdAt(FakeId a_lobby, int a_index) = 0;        // slot 2: GetLobbyMemberByIndex
		virtual bool         Fresh(float a_maxAge) = 0;                    // slot 3: CheckPingDataUpToDate
		virtual const char*  Data(FakeId a_lobby, const char* a_key) = 0;  // slot 4: GetLobbyData
		virtual std::int64_t Sum(int a_a, std::uint32_t a_b, bool a_c, void* a_d, std::uint32_t a_e, std::uint32_t* a_f, bool a_g, void* a_h, std::uint32_t a_i) = 0;
	};

	class Fake final : public FakeInterface
	{
	public:
		int    First() override { return 7; }
		FakeId Id() override { return FakeId{ 0x0110000100000042ull }; }
		FakeId IdAt(FakeId a_lobby, int a_index) override { return FakeId{ a_lobby.value + static_cast<std::uint64_t>(a_index) }; }
		bool   Fresh(float a_maxAge) override
		{
			maxAge = a_maxAge;
			return true;
		}
		const char*  Data(FakeId a_lobby, const char* a_key) override { return a_lobby.value == 5 ? a_key : "wrong"; }
		std::int64_t Sum(int a_a, std::uint32_t a_b, bool a_c, void* a_d, std::uint32_t a_e, std::uint32_t* a_f, bool a_g, void* a_h, std::uint32_t a_i) override
		{
			*a_f = 99;
			return a_a + a_b + (a_c ? 100 : 0) + (a_d == this ? 1000 : 0) + a_e + (a_g ? 10000 : 0) + (a_h == nullptr ? 100000 : 0) + a_i;
		}

		float maxAge = 0;
	};
}

TEST("steam path: an interface takes the flat path only with its accessor and every method, else the vtable, else none")
{
	CHECK(SteamPath::Choose(true, true, true) == Path::kFlat);
	CHECK(SteamPath::Choose(true, true, false) == Path::kFlat);
	// 1.5.97: no accessor (and its old unversioned flat functions are not ours to mix in).
	CHECK(SteamPath::Choose(false, false, true) == Path::kVtable);
	CHECK(SteamPath::Choose(false, true, true) == Path::kVtable);
	// An accessor but a method missing: the whole interface goes through the vtable.
	CHECK(SteamPath::Choose(true, false, true) == Path::kVtable);
	CHECK(SteamPath::Choose(false, false, false) == Path::kNone);
	CHECK(SteamPath::Choose(true, false, false) == Path::kNone);
	CHECK(SteamPath::Name(Path::kFlat) == "flat");
	CHECK(SteamPath::Name(Path::kVtable) == "vtable");
	CHECK(SteamPath::Name(Path::kNone) == "none");
}

TEST("steam path: interfaces are asked of the client through FindOrCreate, else SteamClient's flat call, else its vtable")
{
	// 1.7.104's library.
	CHECK(SteamPath::ChooseLookup(true, true, true, true) == Lookup::kFindOrCreate);
	// 1.5.97's library: SteamClient, SteamAPI_GetHSteamUser/Pipe and SteamAPI_ISteamClient_GetISteamGenericInterface.
	CHECK(SteamPath::ChooseLookup(false, true, true, true) == Lookup::kClientFlat);
	CHECK(SteamPath::ChooseLookup(false, true, true, false) == Lookup::kClientVtable);
	// Nothing to ask with.
	CHECK(SteamPath::ChooseLookup(false, false, true, true) == Lookup::kNone);
	CHECK(SteamPath::ChooseLookup(true, false, true, true) == Lookup::kNone);
	CHECK(SteamPath::ChooseLookup(false, true, false, true) == Lookup::kNone);
	CHECK(SteamPath::Name(Lookup::kClientFlat) == "SteamAPI_ISteamClient_GetISteamGenericInterface");
}

TEST("steam path: the summary is one word, and a required interface with no path makes it none")
{
	using P = Path;
	std::array<P, SteamPath::kCount> all{};
	CHECK(SteamPath::Summary(all) == "none");
	all.fill(P::kFlat);
	CHECK(SteamPath::Summary(all) == "flat");
	all.fill(P::kVtable);
	CHECK(SteamPath::Summary(all) == "vtable");
	all[SteamPath::kUtils] = P::kFlat;
	CHECK(SteamPath::Summary(all) == "mixed");
	all.fill(P::kVtable);
	all[SteamPath::kUserStats] = P::kNone;  // optional
	CHECK(SteamPath::Summary(all) == "vtable");
	all[SteamPath::kMessages] = P::kNone;  // required
	CHECK(SteamPath::Summary(all) == "none");
}

TEST("steam path: the version table names each interface once, with the flat accessor of the same version")
{
	std::set<std::string_view> versions;
	std::set<std::string_view> accessors;
	for (const auto& spec : SteamPath::INTERFACES) {
		CHECK(versions.insert(spec.version).second);
		CHECK(accessors.insert(spec.flatAccessor).second);
		CHECK(spec.flatAccessor.starts_with("SteamAPI_Steam"));
		// The accessor's _vNNN is the version string's last three digits.
		CHECK(spec.version.size() >= 3 && spec.flatAccessor.ends_with(std::string{ "_v" } + std::string{ spec.version.substr(spec.version.size() - 3) }));
	}
	using namespace SteamPath;
	CHECK(INTERFACES[kUser].version == "SteamUser021");
	CHECK(INTERFACES[kFriends].version == "SteamFriends017");
	CHECK(INTERFACES[kMatchmaking].version == "SteamMatchMaking009");
	CHECK(INTERFACES[kMessages].version == "SteamNetworkingMessages002");
	CHECK(INTERFACES[kNetworkingUtils].version == "SteamNetworkingUtils004");
	CHECK(INTERFACES[kUserStats].version == "STEAMUSERSTATS_INTERFACE_VERSION012");
	CHECK(INTERFACES[kUtils].version == "SteamUtils010");
	CHECK(INTERFACES[kUser].required && INTERFACES[kFriends].required && INTERFACES[kMatchmaking].required && INTERFACES[kMessages].required &&
	      INTERFACES[kNetworkingUtils].required);
	CHECK(!INTERFACES[kUserStats].required && !INTERFACES[kUtils].required);
	// Only networking utils is asked for with no user first, as the SDK's own accessor does.
	for (std::size_t i = 0; i < kCount; ++i) {
		CHECK(INTERFACES[i].global == (i == kNetworkingUtils));
	}
}

TEST("steam path: the vtable slots are the Steamworks SDK 1.55 headers' declaration order")
{
	using namespace SteamPath::Slot;
	static_assert(CLIENT_GET_GENERIC_INTERFACE == 12);
	static_assert(USER_BLOGGEDON == 1 && USER_GET_STEAM_ID == 2);
	static_assert(USER_START_VOICE_RECORDING == 7 && USER_STOP_VOICE_RECORDING == 8 && USER_GET_AVAILABLE_VOICE == 9 && USER_GET_VOICE == 10 && USER_DECOMPRESS_VOICE == 11);
	static_assert(FRIENDS_GET_PERSONA_NAME == 0 && FRIENDS_GET_FRIEND_COUNT == 3 && FRIENDS_GET_FRIEND_BY_INDEX == 4 && FRIENDS_GET_FRIEND_RELATIONSHIP == 5);
	static_assert(FRIENDS_GET_FRIEND_PERSONA_STATE == 6 && FRIENDS_GET_FRIEND_PERSONA_NAME == 7 && FRIENDS_GET_FRIEND_GAME_PLAYED == 8);
	static_assert(FRIENDS_SET_IN_GAME_VOICE_SPEAKING == 27 && FRIENDS_ACTIVATE_GAME_OVERLAY_INVITE_DIALOG == 33 && FRIENDS_REQUEST_USER_INFORMATION == 37);
	static_assert(FRIENDS_SET_RICH_PRESENCE == 43 && FRIENDS_CLEAR_RICH_PRESENCE == 44 && FRIENDS_GET_FRIEND_RICH_PRESENCE == 45 && FRIENDS_REQUEST_FRIEND_RICH_PRESENCE == 48);
	static_assert(MATCHMAKING_CREATE_LOBBY == 13 && MATCHMAKING_JOIN_LOBBY == 14 && MATCHMAKING_LEAVE_LOBBY == 15);
	static_assert(MATCHMAKING_GET_NUM_LOBBY_MEMBERS == 17 && MATCHMAKING_GET_LOBBY_MEMBER_BY_INDEX == 18 && MATCHMAKING_GET_LOBBY_DATA == 19 && MATCHMAKING_SET_LOBBY_DATA == 20);
	static_assert(MATCHMAKING_GET_LOBBY_OWNER == 35);
	static_assert(MESSAGES_SEND_MESSAGE_TO_USER == 0 && MESSAGES_RECEIVE_MESSAGES_ON_CHANNEL == 1 && MESSAGES_ACCEPT_SESSION_WITH_USER == 2 && MESSAGES_CLOSE_SESSION_WITH_USER == 3);
	static_assert(NETWORKING_UTILS_GET_RELAY_NETWORK_STATUS == 1 && NETWORKING_UTILS_CHECK_PING_DATA_UP_TO_DATE == 7 && INIT_RELAY_MAX_AGE_SECONDS == 1e10f);
	static_assert(USER_STATS_GET_ACHIEVEMENT_AND_UNLOCK_TIME == 9);
	static_assert(UTILS_GET_APP_ID == 9 && UTILS_IS_OVERLAY_ENABLED == 17 && UTILS_IS_STEAM_RUNNING_ON_STEAM_DECK == 34);
	Test::Checked();  // by the compiler
}

TEST("steam path: a vtable call reaches the slot, passes floats and many arguments, and unwraps a returned class")
{
	Fake  fake;
	void* self = static_cast<FakeInterface*>(&fake);
	CHECK((SteamPath::Virtual<0, int>(self)) == 7);
	// A class returned by value from a member function (CSteamID), through the hidden pointer. That is MSVC's x64
	// convention, the one the game's Steam library uses; the Linux build of the tests (System V) returns such a class
	// in a register, so these two run only where the plugin runs.
#ifdef _WIN32
	CHECK(SteamPath::VirtualId<1>(self) == 0x0110000100000042ull);
	// A class passed by value goes as its 8 bytes.
	CHECK((SteamPath::VirtualId<2, std::uint64_t, int>(self, 40, 2)) == 42);
#endif
	CHECK((SteamPath::Virtual<3, bool, float>(self, 1e10f)));
	CHECK(fake.maxAge == 1e10f);
	const char* key = "key";
	CHECK((SteamPath::Virtual<4, const char*, std::uint64_t, const char*>(self, 5, key)) == key);
	std::uint32_t written = 0;
	const auto    sum = SteamPath::Virtual<5, std::int64_t, int, std::uint32_t, bool, void*, std::uint32_t, std::uint32_t*, bool, void*, std::uint32_t>(self, 1, 2, true, self, 3,
		   &written, true, nullptr, 4);
	CHECK(sum == 1 + 2 + 100 + 1000 + 3 + 10000 + 100000 + 4);
	CHECK(written == 99);
}

namespace
{
	// The body of each function of SteamApi.cpp's outer namespace: from its line (one tab, no more) to its closing brace.
	std::string BodyOf(const std::string& a_code, std::string_view a_head)
	{
		const auto at = a_code.find("\n\t" + std::string{ a_head } + "\n\t{\n");
		if (at == std::string::npos) {
			return {};
		}
		const auto from = at + 1 + 1 + a_head.size() + 1 + 3;
		const auto to = a_code.find("\n\t}\n", from);
		return to == std::string::npos ? std::string{} : a_code.substr(from, to - from);
	}
}

// bSteam = false means that nothing of Steam is touched. The bug report asked for Steam every tick without a look at the
// setting, and the game was on Steam 6 s after it had said "Steam: left alone". No caller is trusted to ask first: the
// library is reached in one file, and what reaches it there is shut before anything else.
TEST("steam off: the library has one door, and it is shut with bSteam = false whoever asks")
{
	const auto root = SourceTree::Root();
	CHECK(root.has_value());
	if (!root) {
		return;
	}
	constexpr std::string_view DOOR = "src/steam/SteamApi.cpp";
	constexpr std::string_view SWITCH = "\t\tif (!Config::Get().steam) {\n\t\t\treturn ";
	std::string                door;
	int                        asked = 0;
	int                        marks = 0;
	for (const auto& [name, code] : SourceTree::Code(*root, "src")) {
		for (auto at = code.find("SkyrimCoop.SteamGame"); at != std::string::npos; at = code.find("SkyrimCoop.SteamGame", at + 1)) {
			++marks;
		}
		if (name == DOOR) {
			door = code;
			continue;
		}
		// The names of Steam's functions stand in SteamPath.h too, as data for the door; nobody else has them. Windows finds
		// a library by any spelling of its name.
		auto lower = code;
		std::ranges::transform(lower, lower.begin(), [](unsigned char a_c) { return static_cast<char>(std::tolower(a_c)); });
		for (const std::string_view way : { "\"steam_api", "\"steaminternal_", "\"steamapi_", "\"steamclient64", "\"steamclient.", "\"steamclient\"" }) {
			if (name != "src/steam/SteamPath.h" && lower.find(way) != std::string::npos) {
				CHECK(name + " reaches Steam's library past the door" == "");
			}
		}
		for (auto at = code.find("SteamApi::Get("); at != std::string::npos; at = code.find("SteamApi::Get(", at + 1)) {
			++asked;
			if (name != "src/steam/Steam.cpp") {
				CHECK(name + " opens Steam itself, not through Steam::Available" == "");
			}
		}
	}
	CHECK(asked == 1);  // Steam.cpp's SetUp
	CHECK(marks == 1);  // the mark that keeps a second game from Steam: Steam.cpp alone, behind the switch (the next test)
	CHECK(BodyOf(door, "const Api* Get()").starts_with(SWITCH));
	CHECK(BodyOf(door, "std::string Unavailable()").starts_with(SWITCH));  // it asks the library whether Steam runs

	// The library's handle is asked for behind the switch only, and so is each function in it outside the resolving.
	const auto count = [](const std::string& a_in, std::string_view a_what) {
		int n = 0;
		for (auto at = a_in.find(a_what); at != std::string::npos; at = a_in.find(a_what, at + 1)) {
			++n;
		}
		return n;
	};
	CHECK(count(door, "GetModuleHandle") == 1);
	CHECK(count(BodyOf(door, "const Api* Get()"), "GetModuleHandle") == 1);
	CHECK(count(door, "LoadLibrary") == 0);
	CHECK(count(door, "loaded = &api;") == 1);  // what Loaded() gives away comes from there alone
	CHECK(count(BodyOf(door, "const Api* Get()"), "loaded = &api;") == 1);
}

// The mark "a game of this PC uses Steam" is taken by the first that asks. One with Steam off uses none, so it must not
// take it: the next game, with Steam on, would be turned away from it.
TEST("steam off: a game that leaves Steam alone doesn't lock another game of this PC out of it")
{
	const auto root = SourceTree::Root();
	CHECK(root.has_value());
	if (!root) {
		return;
	}
	const auto code = SourceTree::WithoutComments(SourceTree::Read(*root / "src/steam/Steam.cpp"));
	const auto at = code.find("bool SecondGameHere()");
	const auto off = code.find("if (!Config::Get().steam) {", at);
	const auto mark = code.find("CreateMutexW", at);
	CHECK(at != std::string::npos);
	CHECK(mark != std::string::npos);
	CHECK(off < mark);
}
