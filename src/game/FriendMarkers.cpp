#include "game/FriendMarkers.h"

#include "game/CameraView.h"
#include "game/Chat.h"
#include "game/MarkerRules.h"
#include "game/Party.h"
#include "game/PingWheelHud.h"
#include "game/Pings.h"
#include "game/RemotePlayers.h"
#include "game/VtableHook.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <format>
#include <map>
#include <mutex>
#include <set>

namespace FriendMarkers
{
	namespace
	{
		using CameraView::Project;
		using Clock = std::chrono::steady_clock;
		using AdvanceFn = void (*)(RE::IMenu*, float, std::uint32_t);

		constexpr std::size_t ADVANCE_SLOT = 5;  // IMenu::AdvanceMovie

		// Our layers, each an empty clip on top of what it is made in (MarkerRules::LayerDepth).
		constexpr const char*  MARKS = "skcFriendMarks";
		constexpr const char*  NAMES = "skcFriendNames";

		constexpr float COMPASS_SIZE = 16.0f;  // a marker across, in the compass's units
		constexpr float MAP_SIZE = 16.0f;      // on the maps, in the map movie's
		constexpr float MARK_SIZE = 22.0f;     // a ping or a waypoint, on the HUD and the maps
		// The names' font, and what is tried where a movie lacks it.
		constexpr const char* NAME_FONTS[]{ "$EverywhereMediumFont", "$EverywhereBoldFont", "$EverywhereFont" };
		constexpr const char* COMPASS_NAME = "mark";  // the one name on the compass
		constexpr float COMPASS_NAME_BELOW = 20.0f;  // its top, from the strip's middle: under the frame and the game's own markers
		constexpr float ENGINE_NEAR = 12.0f;         // how far the game's marker of a friend may be from where we have them
		constexpr float COMPASS_LEVEL = 8.0f;  // and the one over or under their mark on the compass
		constexpr float NAME_WIDTH = 560.0f;
		constexpr float NAME_HEIGHT = 30.0f;
		constexpr float NAME_SIZE = 18.0f;  // the name's font size

		constexpr const char* HUD_BASE_PATH = "_root.HUDMovieBaseInstance";

		struct Shown
		{
			std::uint32_t       id = 0;
			MarkerRules::Look   look;
			MarkerRules::Friend place;
			bool                label = false;
			RE::NiPoint3        head;  // where the name is drawn over
			std::string         tag;   // the name with their health when hurt
			PingGestures::Level level = PingGestures::Level::kSame;  // above or below us
			std::uint32_t       standIn = 0;  // its stand-in's handle, when loaded and shown (the engine's compass marker)
		};

		// A ping or a friend's waypoint.
		struct Marked
		{
			std::uint32_t          player = 0;
			bool                   waypoint = false;
			PingGestures::Reading  reading = PingGestures::Reading::kLook;
			std::uint32_t          colour = 0;  // the player's own: a waypoint's flag, and their name
			MarkerRules::MarkPlace place;
			std::string            name;

			[[nodiscard]] std::string Field() const { return std::format("{}{}", waypoint ? "waypoint" : "ping", player); }
			// Apart from the friends' names, whose depths are their players' numbers.
			[[nodiscard]] std::int32_t Depth() const { return static_cast<std::int32_t>(player % 100000) + (waypoint ? 200000 : 100000); }
		};

		// What the menus draw, as Frame took it.
		struct Snapshot
		{
			bool               active = false;
			MarkerRules::Here  here;
			RE::NiPoint3       at;  // our player
			std::vector<Shown> friends;
			std::vector<Marked> marks;
		};

		// What a menu drew last, for `markers`.
		struct Drawn
		{
			std::string   how;  // what it drew on (the clip, the camera)
			std::string   spots;
			std::uint64_t frames = 0;
			std::string   shown = {};  // the compass: whether it can be seen (CompassShown)
			std::set<std::uint32_t> ours = {};  // the friends whose mark on it is ours
		};

		std::mutex lock;
		Snapshot   snapshot;                               // under lock
		float      compassHalf = MarkerRules::COMPASS_HALF;  // under lock: what the compass showed last
		Drawn      compassDrawn, namesDrawn, worldDrawn, localDrawn;  // under lock

		std::map<std::uint32_t, PingGestures::Level> levels;  // main thread: what each friend's arrow said last
		std::map<std::uint32_t, Clock::time_point> lookedAt;  // main thread: when the crosshair was last on each friend

		AdvanceFn originalHud = nullptr;
		AdvanceFn originalMap = nullptr;
		bool      hudHooked = false;
		bool      mapHooked = false;

		// The engine's own compass marker of each friend whose stand-in is loaded here. The HUD's update gathers the
		// compass's markers into one store each frame (+933180: the quest targets +93B0B0, the locations +93D1C0, the
		// enemies), then calls each HUD object's Update; the Compass's (vtable slot 1, +9385B0) adds the player's own
		// marker with the store's add (+93C540: the reference by its handle, a bearing, a size and a type, at most 48) and
		// hands the store to the compass's Flash (SetCompassMarkers). Ours are added the same way, before it: the game's
		// compass draws them as its own, whatever HUD is installed. The type is the compass's player-set marker's (the
		// types the compass movie gave, +9388C0: Quest, QuestDoor, PlayerSet, Enemy, Locations, Undiscovered).
		// SE (1.5.97): the Compass's Update (+882070) has the add and the hand-over in a function of their own (+8823F0),
		// called first; the store's add is +885FE0 (the same arguments, at most 48), the store +2F4CA00, the types
		// +2F4C950 in the same order (+8822A0).
		using CompassUpdateFn = void (*)(RE::Compass*);
		using AddMarkerFn = bool (*)(void* a_store, void* a_values, float* a_places, const std::uint32_t* a_handle, std::uint32_t a_type);
		constexpr std::size_t COMPASS_UPDATE_SLOT = 1;
		constexpr std::size_t PLAYER_SET_TYPE = 2;  // the third of the types

		struct EngineDrawn
		{
			std::uint64_t frames = 0;
			std::uint64_t added = 0;    // markers of friends added, all frames
			std::uint64_t refused = 0;  // adds the store refused (full, or the reference gone)
			std::string   ids;          // the friends added last frame
			std::uint32_t targets = 0;  // the compass's markers last frame, all of them (its CompassTargetDataA / 4)
		};

		CompassUpdateFn         originalCompassUpdate = nullptr;
		bool                    compassHooked = false;
		EngineDrawn             engineDrawn;  // under lock
		std::set<std::uint32_t> engineShown;  // under lock: the friends the engine's compass showed last frame

		void CompassUpdate(RE::Compass* a_this)
		{
			std::vector<std::pair<std::uint32_t, std::uint32_t>> wanted;  // friend, stand-in handle
			{
				std::scoped_lock l{ lock };
				if (snapshot.active) {
					for (const auto& shown : snapshot.friends) {
						if (shown.standIn != 0) {
							wanted.emplace_back(shown.id, shown.standIn);
						}
					}
				}
			}
			std::string             ids;
			std::uint64_t           added = 0, refused = 0;
			std::set<std::uint32_t> shownNow;
			if (!wanted.empty()) {
				static REL::Relocation<AddMarkerFn> addMarker{ REL::RelocationID(50851, 51728) };  // +93C540; SE +885FE0
				const auto store = reinterpret_cast<void*>(REL::RelocationID(519611, 406154).address());  // +32567B0; SE +2F4CA00
				const auto types = reinterpret_cast<const std::uint32_t*>(REL::RelocationID(519587, 406118).address());  // +32566A8; SE +2F4C950
				for (const auto& [id, handle] : wanted) {
					if (addMarker(store, store, nullptr, &handle, types[PLAYER_SET_TYPE])) {
						++added;
						shownNow.insert(id);
						ids += std::format("{}{}", ids.empty() ? "" : ",", id);
					} else {
						++refused;
					}
				}
			}
			originalCompassUpdate(a_this);
			const auto       targets = a_this->compassTargetData.IsArray() ? a_this->compassTargetData.GetArraySize() / 4 : 0;
			std::scoped_lock l{ lock };
			engineDrawn.frames += 1;
			engineDrawn.added += added;
			engineDrawn.refused += refused;
			engineDrawn.ids = ids.empty() ? "-" : ids;
			engineDrawn.targets = targets;
			engineShown = std::move(shownNow);
		}

		// The map a worldspace is shown on: a walled city's own worldspace that uses its parent's map (Whiterun's, on
		// Tamriel's) is its parent's, in the same coordinates. 0: none.
		std::uint32_t MapWorldOf(const RE::TESWorldSpace* a_world)
		{
			auto world = a_world;
			for (int hops = 0; world && world->parentWorld && hops < 8 && world->parentUseFlags.any(RE::TESWorldSpace::ParentUseFlag::kUseMapData); ++hops) {
				world = world->parentWorld;
			}
			return world ? world->GetFormID() : 0;
		}

		// ---- drawing ------------------------------------------------------------------------------------------------

		// Our layer in a_parent (made the first time), emptied of what was drawn last. None: a_parent is no clip.
		std::optional<RE::GFxValue> Layer(RE::GFxValue& a_parent, const char* a_name, std::int32_t a_depth)
		{
			if (!a_parent.IsDisplayObject()) {
				return std::nullopt;
			}
			RE::GFxValue layer;
			if (!a_parent.GetMember(a_name, &layer) || !layer.IsDisplayObject()) {
				if (!a_parent.CreateEmptyMovieClip(&layer, a_name, a_depth) || !layer.IsDisplayObject()) {
					return std::nullopt;
				}
			}
			layer.Invoke("clear");
			layer.SetMember("_visible", RE::GFxValue{ true });
			return layer;
		}

		void HideLayer(RE::GFxValue& a_parent, const char* a_name)
		{
			RE::GFxValue layer;
			if (a_parent.IsDisplayObject() && a_parent.GetMember(a_name, &layer) && layer.IsDisplayObject()) {
				layer.Invoke("clear");
				layer.SetMember("_visible", RE::GFxValue{ false });
			}
		}

		double Number(const RE::GFxValue& a_object, const char* a_name)
		{
			RE::GFxValue value;
			return a_object.GetMember(a_name, &value) && value.IsNumber() ? value.GetNumber() : std::nan("");
		}

		// a_clip's bounds in a_space's units (AS2's getBounds). None: no clip, or nothing in it.
		std::optional<MarkerRules::Rect> Bounds(RE::GFxValue& a_clip, const RE::GFxValue& a_space)
		{
			if (!a_clip.IsDisplayObject()) {
				return std::nullopt;
			}
			RE::GFxValue                out;
			const std::array<RE::GFxValue, 1> args{ a_space };
			if (!a_clip.Invoke("getBounds", &out, args) || !out.IsObject()) {
				return std::nullopt;
			}
			const MarkerRules::Rect rect{ static_cast<float>(Number(out, "xMin")), static_cast<float>(Number(out, "yMin")), static_cast<float>(Number(out, "xMax")),
				static_cast<float>(Number(out, "yMax")) };
			if (!std::isfinite(rect.left) || !std::isfinite(rect.right) || !std::isfinite(rect.top) || !std::isfinite(rect.bottom) || rect.right <= rect.left ||
				std::fabs(rect.right - rect.left) > 1e6f) {
				return std::nullopt;
			}
			return rect;
		}

		void DrawOutline(RE::GFxValue& a_layer, const std::vector<MarkerRules::Point>& a_outline, std::uint32_t a_colour, float a_x, float a_y, int a_alpha)
		{
			if (a_outline.empty()) {
				return;
			}
			a_layer.Invoke("lineStyle", std::array<RE::GFxValue, 3>{ RE::GFxValue{ 1.5 }, RE::GFxValue{ 0.0 }, RE::GFxValue{ static_cast<double>(a_alpha) } });
			a_layer.Invoke("beginFill", std::array<RE::GFxValue, 2>{ RE::GFxValue{ static_cast<double>(a_colour) }, RE::GFxValue{ static_cast<double>(a_alpha) } });
			const auto to = [&](const char* a_how, const MarkerRules::Point& a_p) {
				a_layer.Invoke(a_how, std::array<RE::GFxValue, 2>{ RE::GFxValue{ static_cast<double>(a_x + a_p.x) }, RE::GFxValue{ static_cast<double>(a_y + a_p.y) } });
			};
			to("moveTo", a_outline.front());
			for (std::size_t i = 1; i < a_outline.size(); ++i) {
				to("lineTo", a_outline[i]);
			}
			to("lineTo", a_outline.front());
			a_layer.Invoke("endFill");
		}

		void DrawShape(RE::GFxValue& a_layer, const MarkerRules::Look& a_look, float a_x, float a_y, float a_size, int a_alpha)
		{
			DrawOutline(a_layer, MarkerRules::Outline(a_look.shape, a_size), a_look.colour, a_x, a_y, a_alpha);
		}

		// What a ping means, or a waypoint's flag, its foot at a_x a_y.
		void DrawMark(RE::GFxValue& a_layer, const Marked& a_mark, float a_x, float a_y, float a_size, int a_alpha)
		{
			if (a_mark.waypoint) {
				DrawOutline(a_layer, MarkerRules::Flag(a_size), a_mark.colour, a_x, a_y, a_alpha);
				return;
			}
			for (const auto& outline : MarkerRules::PingOutlines(a_mark.reading, a_size)) {
				DrawOutline(a_layer, outline, MarkerRules::PingColour(a_mark.reading), a_x, a_y, a_alpha);
			}
		}

		const char* LevelName(PingGestures::Level a_level)
		{
			return a_level == PingGestures::Level::kAbove ? " above" : a_level == PingGestures::Level::kBelow ? " below" : "";
		}

		// A text field of a layer, made the first time (its name noted in a_made, for HideOthers).
		RE::GFxValue TextField(RE::GFxMovieView* a_movie, RE::GFxValue& a_layer, const std::string& a_name, std::int32_t a_depth, std::set<std::string>& a_made)
		{
			RE::GFxValue field;
			if (a_layer.GetMember(a_name.c_str(), &field) && field.IsDisplayObject()) {
				return field;
			}
			a_layer.Invoke("createTextField", nullptr,
				std::array<RE::GFxValue, 6>{ RE::GFxValue{ std::string_view{ a_name } }, RE::GFxValue{ static_cast<double>(a_depth) }, RE::GFxValue{ 0.0 }, RE::GFxValue{ 0.0 },
					RE::GFxValue{ static_cast<double>(NAME_WIDTH) }, RE::GFxValue{ static_cast<double>(NAME_HEIGHT) } });
			if (!a_layer.GetMember(a_name.c_str(), &field) || !field.IsDisplayObject()) {
				return {};
			}
			field.SetMember("embedFonts", RE::GFxValue{ true });
			field.SetMember("selectable", RE::GFxValue{ false });
			RE::GFxValue format;
			a_movie->CreateObject(&format, "TextFormat");
			format.SetMember("size", RE::GFxValue{ static_cast<double>(NAME_SIZE) });
			format.SetMember("color", RE::GFxValue{ static_cast<double>(0xFFFFFF) });
			format.SetMember("align", RE::GFxValue{ "center" });
			// A movie without the font shows nothing, and its text has no width (a UI mod's map, or another game version's): the
			// next one is tried, and the first is kept when none has any.
			bool found = false;
			for (const auto font : { NAME_FONTS[0], NAME_FONTS[1], NAME_FONTS[2], NAME_FONTS[0] }) {
				format.SetMember("font", RE::GFxValue{ font });
				field.Invoke("setNewTextFormat", nullptr, std::array<RE::GFxValue, 1>{ format });
				field.SetMember("text", RE::GFxValue{ "A" });
				RE::GFxValue width;
				found = field.GetMember("textWidth", &width) && width.IsNumber() && width.GetNumber() > 0.0;
				if (found) {
					break;
				}
			}
			if (!found) {
				static bool said = false;
				if (!std::exchange(said, true)) {
					logs::warn("Friend markers: a menu's movie has none of the fonts for the names: they may not show there");
				}
			}
			a_made.insert(a_name);
			return field;
		}

		// A name in its field, its middle at a_x and its top at a_y: how wide it is there. None: there is no field.
		std::optional<float> ShowName(RE::GFxMovieView* a_movie, RE::GFxValue& a_layer, const std::string& a_field, std::int32_t a_depth, std::string_view a_text, float a_x, float a_y,
			std::set<std::string>& a_made, std::uint32_t a_colour = 0xFFFFFF)
		{
			auto field = TextField(a_movie, a_layer, a_field, a_depth, a_made);
			if (!field.IsDisplayObject()) {
				return std::nullopt;
			}
			field.SetMember("text", RE::GFxValue{ a_text });
			field.SetMember("textColor", RE::GFxValue{ static_cast<double>(a_colour) });
			field.SetMember("_x", RE::GFxValue{ static_cast<double>(a_x - NAME_WIDTH / 2.0f) });
			field.SetMember("_y", RE::GFxValue{ static_cast<double>(a_y) });
			field.SetMember("_visible", RE::GFxValue{ true });
			const auto width = static_cast<float>(Number(field, "textWidth"));
			return std::isfinite(width) ? std::clamp(width, 0.0f, NAME_WIDTH) : 0.0f;
		}

		// The fields of a layer that show no name now.
		void HideOthers(RE::GFxValue& a_layer, const std::set<std::string>& a_made, const std::set<std::string>& a_shown)
		{
			for (const auto& name : a_made) {
				RE::GFxValue field;
				if (!a_shown.contains(name) && a_layer.GetMember(name.c_str(), &field) && field.IsDisplayObject()) {
					field.SetMember("_visible", RE::GFxValue{ false });
				}
			}
		}

		// A point in other units, by AS2's a_how: of the stage in a_clip's own (globalToLocal), or the other way
		// (localToGlobal). None: no clip.
		std::optional<MarkerRules::Point> Turned(RE::GFxMovieView* a_movie, RE::GFxValue& a_clip, MarkerRules::Point a_stage, const char* a_how)
		{
			if (!a_clip.IsDisplayObject()) {
				return std::nullopt;
			}
			RE::GFxValue point;
			a_movie->CreateObject(&point);
			point.SetMember("x", RE::GFxValue{ static_cast<double>(a_stage.x) });
			point.SetMember("y", RE::GFxValue{ static_cast<double>(a_stage.y) });
			a_clip.Invoke(a_how, nullptr, std::array<RE::GFxValue, 1>{ point });
			const MarkerRules::Point local{ static_cast<float>(Number(point, "x")), static_cast<float>(Number(point, "y")) };
			if (!std::isfinite(local.x) || !std::isfinite(local.y)) {
				return std::nullopt;
			}
			return local;
		}

		std::optional<MarkerRules::Point> ToClip(RE::GFxMovieView* a_movie, RE::GFxValue& a_clip, MarkerRules::Point a_stage)
		{
			return Turned(a_movie, a_clip, a_stage, "globalToLocal");
		}

		MarkerRules::Rect Stage(RE::GFxMovieView* a_movie)
		{
			const auto r = a_movie->GetVisibleFrameRect();
			return { r.left, r.top, r.right, r.bottom };
		}

		// ---- the HUD: the compass and the names ---------------------------------------------------------------------

		// The game's compass in the HUD movie. The Compass object's root is no compass: it is the object that called
		// RegisterHUDComponent (+9388C0, SE +8822A0), the HUD's base clip, whose members the engine writes and calls
		// (CompassTargetDataA, SetCompassMarkers, SetCompassAngle). The clip is the parent of its CompassRect, the strip of
		// directions, by that name wherever a HUD mod puts it; else the one at the game's own path in it.
		struct CompassParts
		{
			RE::GFxValue              base, clip;
			MarkerRules::CompassFrame frame;
			std::string               how = "no compass";
		};

		CompassParts CompassOf(RE::HUDMenu* a_hud)
		{
			CompassParts out;
			for (const auto object : a_hud->GetRuntimeData().objects) {
				if (object && *reinterpret_cast<const std::uintptr_t*>(object) == RE::VTABLE_Compass[0].address() && object->root.IsDisplayObject()) {
					out.base = object->root;
					break;
				}
			}
			if (!out.base.IsDisplayObject() && !(a_hud->uiMovie && a_hud->uiMovie->GetVariable(&out.base, HUD_BASE_PATH) && out.base.IsDisplayObject())) {
				return out;
			}
			RE::GFxValue strip, mask, holder;
			if (out.base.GetMember("CompassRect", &strip) && strip.IsDisplayObject() && strip.GetMember("_parent", &out.clip) && out.clip.IsDisplayObject()) {
				out.how = "compass";
			} else if (out.base.GetMember("CompassShoutMeterHolder", &holder) && holder.IsDisplayObject() && holder.GetMember("Compass", &out.clip) && out.clip.IsDisplayObject()) {
				out.how = "compass by path";
			} else {
				return out;
			}
			const auto number = [](const RE::GFxValue& a_of, const char* a_name) { return a_of.IsDisplayObject() ? static_cast<float>(Number(a_of, a_name)) : std::nanf(""); };
			out.clip.GetMember("CompassMask_mc", &mask);
			out.frame = MarkerRules::CompassFrameOf(number(mask, "_width"), number(out.base, "CompassZeroX"), number(out.base, "CompassThreeSixtyX"), number(strip, "_y"));
			if (!out.frame.read) {
				static bool said = false;
				if (!std::exchange(said, true)) {
					logs::warn("Friend markers: this HUD's compass doesn't say its measures: the game's own are taken");
				}
			}
			return out;
		}

		// Where the game's own markers of a set place are in the compass's clip now: our friends' are among them.
		std::vector<MarkerRules::Rect> EngineMarks(CompassParts& a_compass)
		{
			std::vector<MarkerRules::Rect> out;
			RE::GFxValue                   list;
			if (!a_compass.base.GetMember("CompassMarkerList", &list) || !list.IsArray()) {
				return out;
			}
			const auto type = Number(a_compass.base, "CompassMarkerPlayerSet");
			for (std::uint32_t i = 0; i < list.GetArraySize(); ++i) {
				RE::GFxValue entry, movie;
				if (list.GetElement(i, &entry) && entry.IsObject() && entry.GetMember("movie", &movie) && movie.IsDisplayObject() && Number(movie, "_currentframe") == type) {
					if (const auto rect = Bounds(movie, a_compass.clip)) {
						out.push_back(*rect);
					}
				}
			}
			return out;
		}

		void DrawCompass(RE::HUDMenu* a_hud, const Snapshot& a_snap, const std::set<std::uint32_t>& a_engine)
		{
			auto        compass = CompassOf(a_hud);
			auto        layer = Layer(compass.clip, MARKS, MarkerRules::kMarksDepth);
			const auto  frame = compass.frame;
			const auto  movie = a_hud->uiMovie.get();
			Drawn       drawn{ .how = compass.how };
			static std::set<std::string> fields;  // the text field made on it (the menus' thread)
			std::set<std::string>        shownFields;
			const auto                   camera = RE::Main::WorldRootCamera();
			if (layer && movie && camera && a_snap.active) {
				const auto& m = camera->world.rotate.entry;
				const float yaw = MarkerRules::Yaw(m[0][0], m[1][0]);
				const auto  stage = Stage(movie);
				// A mark's place on the whole screen, as the movie has it (1280 by 720 in the game's own), and whether it is on it.
				const auto  at = [&](float a_x, float a_y) {
                    const auto p = Turned(movie, *layer, { a_x, a_y }, "localToGlobal");
                    return !p ? std::string{ "off" } : std::format("({:.0f},{:.0f}){}", p->x, p->y, MarkerRules::Inside(*p, stage) ? "" : "off");
				};
				drawn.how += std::format("{} width={:.0f} yaw={:.0f} middle={}", frame.read ? "" : " guessed", frame.halfWidth * 2.0f, yaw * 180.0f / MarkerRules::PI, at(0.0f, frame.y));
				const auto         engineMarks = a_engine.empty() ? std::vector<MarkerRules::Rect>{} : EngineMarks(compass);
				std::vector<float> engineXs;
				for (const auto& rect : engineMarks) {
					engineXs.push_back((rect.left + rect.right) / 2.0f);
				}
				for (const auto& shown : a_snap.friends) {
					const auto spot = MarkerRules::Where(MarkerRules::View::kCompass, a_snap.here, shown.place);
					if (!spot) {
						continue;
					}
					const float rel = MarkerRules::Relative(spot->x - a_snap.at.x, spot->y - a_snap.at.y, yaw);
					const auto  on = MarkerRules::CompassAt(rel, frame.halfWidth, frame.half);
					// A friend the engine's compass shows (CompassUpdate) gets no second marker of ours; past an end it shows none.
					const bool byEngine = a_engine.contains(shown.id) && !on.pinned;
					drawn.spots += std::format(" player {} x={:.0f}{}{}{} at={}", shown.id, on.x, on.pinned ? " pinned" : "", spot->inside ? " wayIn" : "", byEngine ? " engine" : "",
						at(on.x, frame.y));
					MarkerRules::Rect mark{ on.x, frame.y - COMPASS_SIZE / 2.0f, on.x, frame.y + COMPASS_SIZE / 2.0f };
					if (!byEngine) {
						DrawShape(*layer, shown.look, on.x, frame.y, COMPASS_SIZE, MarkerRules::Alpha(on.pinned, spot->inside));
						drawn.ours.insert(shown.id);
					} else if (const auto nearest = MarkerRules::NearestMark(engineXs, on.x, ENGINE_NEAR)) {
						mark = engineMarks[*nearest];
						drawn.spots += std::format(" mark={}", at(engineXs[*nearest], (mark.top + mark.bottom) / 2.0f));
					} else {
						mark = { on.x, frame.y - MarkerRules::ENGINE_MARK_HALF, on.x, frame.y + MarkerRules::ENGINE_MARK_HALF };
					}
					if (shown.level != PingGestures::Level::kSame) {
						// Right over or under their own mark, clear of a friend's beside it too.
						const auto  clear = MarkerRules::ClearOf(mark, engineMarks, COMPASS_LEVEL);
						const float x = (mark.left + mark.right) / 2.0f, y = MarkerRules::LevelY(shown.level, clear.top, clear.bottom, COMPASS_LEVEL);
						DrawOutline(*layer, MarkerRules::LevelArrow(shown.level, COMPASS_LEVEL), 0xFFFFFF, x, y, MarkerRules::Alpha(on.pinned, false));
						drawn.spots += std::format("{} arrow={}", LevelName(shown.level), at(x, y));
					}
				}
				std::vector<float>         ways;
				std::vector<const Marked*> drawnMarks;
				for (const auto& mark : a_snap.marks) {
					const auto spot = MarkerRules::Where(MarkerRules::View::kCompass, a_snap.here, mark.place);
					if (!spot) {
						continue;
					}
					const float rel = MarkerRules::Relative(spot->x - a_snap.at.x, spot->y - a_snap.at.y, yaw);
					const auto  on = MarkerRules::CompassAt(rel, frame.halfWidth, frame.half);
					DrawMark(*layer, mark, on.x, frame.y + COMPASS_SIZE / 2.0f, COMPASS_SIZE, MarkerRules::Alpha(on.pinned, false));
					ways.push_back(rel);
					drawnMarks.push_back(&mark);
					drawn.spots += std::format(" {}:{} x={:.0f}{} at={}", mark.waypoint ? "waypoint" : "ping", mark.player, on.x, on.pinned ? " pinned" : "", at(on.x, frame.y));
				}
				if (const auto named = MarkerRules::NamedOnCompass(ways)) {
					const auto shown = ShowName(movie, *layer, COMPASS_NAME, 1, drawnMarks[*named]->name, MarkerRules::CompassAt(ways[*named], frame.halfWidth, frame.half).x,
						frame.y + COMPASS_NAME_BELOW, fields, drawnMarks[*named]->colour);
					if (shown) {
						shownFields.insert(COMPASS_NAME);
					}
					drawn.spots += std::format(" named={}:{}{}", drawnMarks[*named]->waypoint ? "waypoint" : "ping", drawnMarks[*named]->player, shown ? "" : " (no field)");
				}
			}
			if (layer) {
				HideOthers(*layer, fields, shownFields);
			}
			std::scoped_lock l{ lock };
			compassHalf = frame.half;
			drawn.frames = compassDrawn.frames + 1;
			compassDrawn = std::move(drawn);
		}

		// Whether what DrawCompass drew can be seen, asked once all of ours on the HUD is drawn: our layer is still in the
		// movie (another clip put at its depth takes it out) and it and all it is in are shown. Where on the screen each mark
		// is, its at= says.
		constexpr const char* SHOWN = "1";

		std::string CompassShown(RE::HUDMenu* a_hud)
		{
			auto         compass = CompassOf(a_hud);
			RE::GFxValue clip;
			if (!compass.clip.IsDisplayObject()) {
				return "0:no-compass";
			}
			if (!compass.clip.GetMember(MARKS, &clip) || !clip.IsDisplayObject()) {
				return "0:gone";
			}
			for (int depth = 0; clip.IsDisplayObject() && depth < 16; ++depth) {
				RE::GFxValue visible, parent;
				if ((clip.GetMember("_visible", &visible) && visible.IsBool() && !visible.GetBool()) || Number(clip, "_alpha") <= 0.0) {
					return "0:hidden";
				}
				if (!clip.GetMember("_parent", &parent)) {
					break;
				}
				clip = parent;
			}
			return SHOWN;
		}

		void NoteShown(RE::HUDMenu* a_hud)
		{
			auto             shown = CompassShown(a_hud);
			std::scoped_lock l{ lock };
			compassDrawn.shown = std::move(shown);
		}

		std::set<std::string> hudFields, mapFields;  // the text fields made on each (the menus' thread)

		void DrawNames(RE::HUDMenu* a_hud, const Snapshot& a_snap)
		{
			const auto movie = a_hud->uiMovie.get();
			Drawn      drawn{ .how = "no HUD" };
			RE::GFxValue base;
			if (movie && movie->GetVariable(&base, HUD_BASE_PATH) && base.IsDisplayObject()) {
				drawn.how = "HUD";
				auto layer = Layer(base, NAMES, MarkerRules::kNamesDepth);
				std::set<std::string>   shownFields;
				const auto              camera = RE::Main::WorldRootCamera();
				const auto              ui = RE::UI::GetSingleton();
				const bool              paused = ui && ui->GameIsPaused();
				if (layer && camera && a_snap.active && !paused) {
					const auto stage = Stage(movie);
					for (const auto& shown : a_snap.friends) {
						if (!shown.label) {
							continue;
						}
						const auto view = Project(camera, shown.head);
						if (!view || !MarkerRules::InView(view->x, view->y)) {
							continue;
						}
						const auto local = ToClip(movie, *layer, MarkerRules::ToMovie(view->x, view->y, stage));
						const auto field = std::format("tag{}", shown.id);
						const auto width = local ? ShowName(movie, *layer, field, static_cast<std::int32_t>(shown.id), shown.tag, local->x, local->y - NAME_HEIGHT, hudFields) : std::nullopt;
						if (!width) {
							continue;
						}
						shownFields.insert(field);
						drawn.spots += std::format(" player {} at=({:.0f},{:.0f})", shown.id, local->x, local->y);
					}
					// What is pointed out, where it is; a waypoint is on the compass and the maps alone, as the game's own is.
					for (const auto& mark : a_snap.marks) {
						const auto spot = mark.waypoint ? std::nullopt : MarkerRules::Where(MarkerRules::View::kCompass, a_snap.here, mark.place);
						const auto view = spot ? Project(camera, RE::NiPoint3{ spot->x, spot->y, spot->z }) : std::nullopt;
						const auto local = view && MarkerRules::InView(view->x, view->y) ? ToClip(movie, *layer, MarkerRules::ToMovie(view->x, view->y, stage)) : std::nullopt;
						if (!local) {
							continue;
						}
						DrawMark(*layer, mark, local->x, local->y, MARK_SIZE, 100);
						if (ShowName(movie, *layer, mark.Field(), mark.Depth(), mark.name, local->x, local->y - MARK_SIZE - NAME_HEIGHT, hudFields, mark.colour)) {
							shownFields.insert(mark.Field());
						}
						drawn.spots += std::format(" ping:{} at=({:.0f},{:.0f})", mark.player, local->x, local->y);
					}
				}
				if (layer) {
					HideOthers(*layer, hudFields, shownFields);
				}
			}
			std::scoped_lock l{ lock };
			drawn.frames = namesDrawn.frames + 1;
			namesDrawn = std::move(drawn);
		}

		Snapshot Taken()
		{
			std::scoped_lock l{ lock };
			return snapshot;
		}

		// Whether there was anything to draw.
		bool DrawOnHud(RE::HUDMenu* hud)
		{
			static bool cleared = false;  // nothing of ours is left there: outside a session the HUD's movie is let be
			const auto snap = Taken();
			if (!snap.active && snap.friends.empty() && snap.marks.empty()) {
				if (std::exchange(cleared, true)) {
					return false;
				}
				auto compass = CompassOf(hud);
				HideLayer(compass.clip, MARKS);
				RE::GFxValue base;
				if (hud->uiMovie && hud->uiMovie->GetVariable(&base, HUD_BASE_PATH)) {
					HideLayer(base, NAMES);
					if (RE::GFxValue layer; base.IsDisplayObject() && base.GetMember(NAMES, &layer) && layer.IsDisplayObject()) {
						HideOthers(layer, hudFields, {});
					}
				}
				return false;
			}
			cleared = false;
			std::set<std::uint32_t> engine;
			{
				std::scoped_lock l{ lock };
				engine = engineShown;
			}
			DrawCompass(hud, snap, engine);
			DrawNames(hud, snap);
			return true;
		}

		// The one hook of the HUD menu's advance: ours to draw, then the chat's lines and the ping wheel.
		void HudAdvance(RE::IMenu* a_this, float a_interval, std::uint32_t a_time)
		{
			originalHud(a_this, a_interval, a_time);
			const bool drawn = DrawOnHud(static_cast<RE::HUDMenu*>(a_this));
			Chat::OnHud(*a_this);
			PingWheelHud::OnHud(*a_this);
			if (drawn) {
				NoteShown(static_cast<RE::HUDMenu*>(a_this));
			}
		}

		// ---- the maps -----------------------------------------------------------------------------------------------

		// The camera the world map is drawn with: the one under its map camera's root, or the world's own.
		RE::NiCamera* WorldMapCamera(RE::MapCamera& a_camera, std::string& a_how)
		{
			if (const auto root = a_camera.cameraRoot.get()) {
				for (const auto& child : root->GetChildren()) {
					if (const auto camera = child ? netimmerse_cast<RE::NiCamera*>(child.get()) : nullptr) {
						a_how = "map camera";
						return camera;
					}
				}
			}
			a_how = "world camera";
			return RE::Main::WorldRootCamera();
		}

		void MapAdvance(RE::IMenu* a_this, float a_interval, std::uint32_t a_time)
		{
			originalMap(a_this, a_interval, a_time);
			const auto map = static_cast<RE::MapMenu*>(a_this);
			const auto movie = map->uiMovie.get();
			RE::GFxValue root;
			if (!movie || !movie->GetVariable(&root, "_root")) {
				return;
			}
			const auto snap = Taken();
			auto       layer = Layer(root, MARKS, MarkerRules::kMarksDepth);
			if (!layer) {
				return;
			}
			if (snap.friends.empty() && snap.marks.empty()) {
				HideOthers(*layer, mapFields, {});
				return;
			}
			std::set<std::string> shownFields;
			const auto data = map->GetRuntimeData2();
			auto&      local = map->GetRuntimeData()->localMapMenu;
			const bool showingLocal = local.GetRuntimeData().showingMap;
			Drawn      drawn;
			MarkerRules::Here here;
			RE::NiCamera*     camera = nullptr;
			std::optional<MarkerRules::Rect> rect;
			MarkerRules::View view = MarkerRules::View::kWorldMap;
			if (showingLocal) {
				view = MarkerRules::View::kLocalMap;
				here = snap.here;
				const auto localCamera = local.localCullingProcess.GetLocalMapCamera();
				camera = localCamera ? localCamera->camera.get() : nullptr;
				auto clip = local.GetRuntimeData().localMapMovie;
				rect = Bounds(clip, root);
				drawn.how = std::format("local map camera={}", camera ? "yes" : "none");
			} else {
				here.mapWorld = MapWorldOf(data->worldSpace);
				camera = WorldMapCamera(data->camera, drawn.how);
				rect = Stage(movie);
				drawn.how += std::format(" map={:08X}", here.mapWorld);
			}
			if (rect) {
				drawn.how += std::format(" rect=({:.0f},{:.0f})-({:.0f},{:.0f})", rect->left, rect->top, rect->right, rect->bottom);
				for (const auto& shown : snap.friends) {
					const auto spot = MarkerRules::Where(view, here, shown.place);
					if (!spot) {
						continue;
					}
					const auto seen = Project(camera, RE::NiPoint3{ spot->x, spot->y, spot->z });
					if (!seen || !MarkerRules::InView(seen->x, seen->y)) {
						drawn.spots += std::format(" player {} off", shown.id);
						continue;
					}
					const auto at = MarkerRules::ToMovie(seen->x, seen->y, *rect);
					DrawShape(*layer, shown.look, at.x, at.y, MAP_SIZE, MarkerRules::Alpha(false, spot->inside));
					drawn.spots += std::format(" player {} at=({:.0f},{:.0f}){}", shown.id, at.x, at.y, spot->inside ? " wayIn" : "");
				}
				for (const auto& mark : snap.marks) {
					const auto spot = MarkerRules::Where(view, here, mark.place);
					const auto seen = spot ? Project(camera, RE::NiPoint3{ spot->x, spot->y, spot->z }) : std::nullopt;
					if (!spot) {
						continue;
					}
					drawn.spots += std::format(" {}:{}", mark.waypoint ? "waypoint" : "ping", mark.player);
					if (!seen || !MarkerRules::InView(seen->x, seen->y)) {
						drawn.spots += " off";
						continue;
					}
					const auto at = MarkerRules::ToMovie(seen->x, seen->y, *rect);
					DrawMark(*layer, mark, at.x, at.y, MARK_SIZE, 100);
					const auto named = ShowName(movie, *layer, mark.Field(), mark.Depth(), mark.name, at.x, at.y - MARK_SIZE - NAME_HEIGHT, mapFields, mark.colour);
					if (named) {
						shownFields.insert(mark.Field());
					}
					drawn.spots += std::format(" at=({:.0f},{:.0f}){}", at.x, at.y, named ? "" : " (no field)");
				}
			} else {
				drawn.how += " (no rect)";
			}
			HideOthers(*layer, mapFields, shownFields);
			std::scoped_lock l{ lock };
			auto&            kept = showingLocal ? localDrawn : worldDrawn;
			drawn.frames = kept.frames + 1;
			kept = std::move(drawn);
		}
	}

	bool Install()
	{
		hudHooked = VtableHook::Slot<AdvanceFn>(RE::VTABLE_HUDMenu[0].address(), ADVANCE_SLOT, &HudAdvance, originalHud, "Markers", "HUD menu's advance");
		mapHooked = VtableHook::Slot<AdvanceFn>(RE::VTABLE_MapMenu[0].address(), ADVANCE_SLOT, &MapAdvance, originalMap, "Markers", "map menu's advance");
		compassHooked = VtableHook::Slot<CompassUpdateFn>(RE::VTABLE_Compass[0].address(), COMPASS_UPDATE_SLOT, &CompassUpdate, originalCompassUpdate, "Markers",
			"compass's update");
		if (!hudHooked) {
			logs::warn("Markers: friends are not on the compass and their names are not over their heads (the HUD menu is not hooked)");
		}
		if (!compassHooked) {
			logs::warn("Markers: the game's compass shows no marker of a friend (its update is not hooked): only ours, drawn on it");
		}
		if (!mapHooked) {
			logs::warn("Markers: friends are not on the maps (the map menu is not hooked)");
		}
		return hudHooked;
	}

	std::uint32_t MapWorldOf(std::uint32_t a_worldId)
	{
		return a_worldId == 0 ? 0 : MapWorldOf(RE::TESForm::LookupByID<RE::TESWorldSpace>(a_worldId));
	}

	MarkerRules::Here HereNow()
	{
		const auto player = RE::PlayerCharacter::GetSingleton();
		const auto cell = player ? player->GetParentCell() : nullptr;
		if (!cell) {
			return {};
		}
		return cell->IsInteriorCell() ? MarkerRules::Here{ .cell = cell->GetFormID() } : MarkerRules::Here{ .mapWorld = MapWorldOf(player->GetWorldspace()) };
	}

	void Frame()
	{
		Snapshot   next;
		const auto player = RE::PlayerCharacter::GetSingleton();
		const auto cell = player ? player->GetParentCell() : nullptr;
		const auto now = Clock::now();
		std::set<std::uint32_t> ids;
		if (player) {
			const auto camera = RE::Main::WorldRootCamera();
			const auto pick = RE::CrosshairPickData::GetSingleton();
			const auto aimed = pick ? pick->GetActiveTarget().get() : RE::NiPointer<RE::TESObjectREFR>{};
			if (cell) {
				next.active = true;
				next.here = HereNow();
				next.at = player->GetPosition();
			}
			const auto eye = camera ? camera->world.translate : next.at;
			for (const auto& f : RemotePlayers::Friends()) {
				ids.insert(f.id);
				Shown shown{ .id = f.id, .look = MarkerRules::LookOf(f.id) };
				shown.place.state = f.state;
				if (f.state && f.state->worldspace != 0) {
					shown.place.stateMapWorld = MapWorldOf(f.state->worldspace);
				}
				shown.place.status = Party::StatusOf(f.id);
				if (shown.place.status && shown.place.status->mapWorld != 0) {
					shown.place.statusMapWorld = MapWorldOf(shown.place.status->mapWorld);
				}
				auto& level = levels[f.id];
				level = PingGestures::LevelOf(level, MarkerRules::Higher(MarkerRules::Where(MarkerRules::View::kCompass, next.here, shown.place), next.at.z));
				shown.level = level;
				const auto actor = f.standIn.get();
				if (actor && actor->Is3DLoaded() && !actor->IsDisabled()) {
					shown.standIn = f.standIn.native_handle();
					const bool looked = aimed && aimed.get() == actor.get();
					if (looked) {
						lookedAt[f.id] = now;
					}
					const auto it = lookedAt.find(f.id);
					auto       head = actor->GetPosition();
					head.z += actor->GetHeight() + MarkerRules::LABEL_ABOVE;
					const auto since = it == lookedAt.end() ? std::nullopt : std::optional<Clock::duration>{ now - it->second };
					if (MarkerRules::LabelShown(looked, since, eye.GetDistance(head))) {
						shown.label = true;
						shown.head = head;
						shown.tag = Party::Tag(f.id, f.name);
					}
				}
				next.friends.push_back(std::move(shown));
			}
			for (auto& mark : Pings::Marks()) {
				next.marks.push_back({ mark.player, mark.waypoint, mark.reading, MarkerRules::LookOf(mark.player).colour, { mark.cell, MapWorldOf(mark.worldspace), mark.x, mark.y, mark.z },
					std::move(mark.name) });
			}
		}
		std::erase_if(levels, [&](const auto& a_entry) { return !ids.contains(a_entry.first); });
		std::erase_if(lookedAt, [&](const auto& a_entry) { return !ids.contains(a_entry.first); });
		std::scoped_lock l{ lock };
		snapshot = std::move(next);
	}

	void Clear()
	{
		levels.clear();
		lookedAt.clear();
		std::scoped_lock l{ lock };
		snapshot = {};
	}

	bool EngineShows(std::uint32_t a_player)
	{
		std::scoped_lock l{ lock };
		return engineShown.contains(a_player);
	}

	std::optional<bool> OursShows(std::uint32_t a_player)
	{
		std::scoped_lock l{ lock };
		return compassDrawn.frames == 0 ? std::nullopt : std::optional{ compassDrawn.shown == SHOWN && compassDrawn.ours.contains(a_player) };
	}

	std::string Command()
	{
		std::scoped_lock l{ lock };
		const auto       line = [](std::string_view a_what, const Drawn& a_drawn) {
            return std::format(" | {} frames={} {}{}{}{}", a_what, a_drawn.frames, a_drawn.how, a_drawn.shown.empty() ? "" : " shown=", a_drawn.shown, a_drawn.spots);
		};
		std::string out = std::format("hooks hud={} map={} friends={} here=(cell {:08X} map {:08X}) span={:.0f} marks={}", hudHooked ? 1 : 0, mapHooked ? 1 : 0,
			snapshot.friends.size(), snapshot.here.cell, snapshot.here.mapWorld, compassHalf * 360.0f / MarkerRules::PI, snapshot.marks.size());
		out += line("compass", compassDrawn);
		out += std::format(" | engine hooked={} frames={} added={} refused={} friends={} targets={}", compassHooked ? 1 : 0, engineDrawn.frames, engineDrawn.added,
			engineDrawn.refused, engineDrawn.ids.empty() ? "-" : engineDrawn.ids, engineDrawn.targets);
		out += line("names", namesDrawn);
		out += line("world", worldDrawn);
		out += line("local", localDrawn);
		return out;
	}
}
