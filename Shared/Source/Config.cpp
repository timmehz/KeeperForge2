#include "Config.h"
#include "ConfigFile.h"
#include "DisplayUtils.h"
#include "Paths.h"
#include "StringUtils.h"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <optional>
#include <string_view>
#include <vector>
namespace KeeperForge2 {
	namespace {
		using Check = std::function<bool(const std::string&)>;

		// The whole text as a number, or nothing if it is not only digits.
		std::optional<std::uint32_t> WholeNumber(std::string_view text) {
			std::uint32_t number = 0;
			const auto* end = text.data() + text.size();
			const auto [parsed, error] = std::from_chars(text.data(), end, number);
			if (text.empty() || error != std::errc{} || parsed != end) { return std::nullopt; }
			return number;
		}
		// One of the given words (any case).
		Check OneOf(std::initializer_list<std::string_view> words) {
			std::vector<std::string> list(words.begin(), words.end());
			return [list](const std::string& value) { return std::ranges::contains(list, StringUtils::ToLower(value)); };
		}
		const Check onOff = OneOf({ "on", "off" });
		// A whole number from min to max, or one of the given words (any case).
		Check Number(std::uint32_t min, std::uint32_t max, std::initializer_list<std::string_view> words = {}) {
			Check word = OneOf(words);
			return [min, max, word](const std::string& value) {
				if (word(value)) { return true; }
				const auto number = WholeNumber(value);
				return number && *number >= min && *number <= max;
			};
		}
		constexpr std::uint32_t noMaximum = std::numeric_limits<std::uint32_t>::max();
		// auto, off or WIDTHxHEIGHT.
		bool ValidResolution(const std::string& value) {
			const auto lower = StringUtils::ToLower(value);
			std::uint32_t width = 0, height = 0;
			return lower == "auto" || lower == "off" || DisplayUtils::ParseResolution(lower, width, height);
		}
		// game, or six hex digits.
		bool ValidColor(const std::string& value) {
			if (StringUtils::ToLower(value) == "game") { return true; }
			return value.size() == 6 && std::ranges::all_of(value, [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; });
		}
		// auto, or x,y,width,height (whole numbers, x and y may be below 0).
		bool ValidWindowPlace(const std::string& value) {
			if (StringUtils::ToLower(value) == "auto") { return true; }
			std::size_t parts = 0;
			std::size_t start = 0;
			while (start <= value.size()) {
				const std::size_t comma = std::min(value.find(',', start), value.size());
				std::string_view part = std::string_view(value).substr(start, comma - start);
				if (!part.empty() && part.front() == '-' && parts < 2) { part.remove_prefix(1); }
				if (!WholeNumber(part) || ++parts > 4) { return false; }
				start = comma + 1;
			}
			return parts == 4;
		}
		// auto, off, or an IPv4 address (four numbers 0 to 255 joined with dots).
		bool ValidLanAddress(const std::string& value) {
			const std::string lower = StringUtils::ToLower(value);
			if (lower == "auto" || lower == "off") { return true; }
			std::size_t parts = 0;
			std::size_t start = 0;
			while (start <= value.size()) {
				const std::size_t dot = std::min(value.find('.', start), value.size());
				const auto part = WholeNumber(std::string_view(value).substr(start, dot - start));
				if (!part || *part > 255 || dot - start > 3 || ++parts > 4) { return false; }
				start = dot + 1;
			}
			return parts == 4;
		}
		// One or two room ids (up to three digits each) joined with +. Whether the ids are rooms is checked where they
		// are used.
		bool ValidRoomIds(const std::string& value) {
			std::size_t ids = 0;
			std::size_t digits = 0;
			for (const char c : value + "+") {
				if (c == '+') {
					if (digits == 0 || ++ids > 2) { return false; }
					digits = 0;
				}
				else if (std::isdigit(static_cast<unsigned char>(c))) {
					if (++digits > 3) { return false; }
				}
				else if (c != ' ' && c != '\t') { return false; }
			}
			return true;
		}

		constexpr const char* configHeader = "# KeeperForge2 configuration\n";
		// Every setting config.yml holds, in the order it is written. Missing ones are added with their default, ones
		// no longer listed here are removed, and values the setting's check turns down go back to the default; the
		// other values already set are kept. Settings whose words are read in more than one way (renderer,
		// anti_aliasing, the keys) are left to the code that reads them.
		const std::vector<ConfigSetting> settings = {
			{ "log_level", "info",
				"Log detail: trace, debug, info, warning, error or critical.",
				OneOf({ "trace", "debug", "info", "warning", "error", "critical" }) },
			{ "logs_kept", "10",
				"Most log files kept in KeeperForge2\\Logs; the oldest are deleted (0 = keep all).",
				Number(0, noMaximum) },
			{ "screenshots_cleared", "on",
				"on: delete the old screenshots in KeeperForge2\\SCRSHOTS every time the game starts.", onOff },
			{ "resolution", "auto",
				"auto (desktop size), WIDTHxHEIGHT such as 1920x1080, or off (the game's 4:3 list).", ValidResolution },
			{ "gui_layout", "anchored",
				"Wide-screen menus and panels: anchored (kept in shape, at the edges) or stretched.",
				OneOf({ "anchored", "stretched" }) },
			{ "widescreen_menus", "on",
				"Main menu at the game's resolution (off = 640x480).", onOff },
			{ "menu_height", "480",
				"Height the main menu is drawn at before scaling. Higher is sharper, but text and videos get smaller.",
				Number(480, noMaximum) },
			{ "fullscreen_videos", "stretch",
				"Videos: stretch (fill the screen), bars (keep their shape) or off.",
				OneOf({ "stretch", "bars", "off" }) },
			{ "memory_4gb", "on",
				"Let the game use 4 GB (runs a patched copy, KeeperForge2-DKII-DX.exe). Experimental; off if it crashes.", onOff },
			{ "field_of_view", "100",
				"3D view width in percent (100 = original). Higher shows more but stretches the edges.",
				Number(50, 300) },
			{ "renderer", "vulkan",
				"dx11, dx12 or vulkan. If it cannot start, the others are tried." },
			{ "window_mode", "borderless",
				"borderless (a window filling the screen), fullscreen (minimized when you switch away), or windowed (a window you\n"
				"can move and resize, which keeps its place; edge scrolling is off, from Flame).",
				OneOf({ "borderless", "fullscreen", "windowed" }) },
			{ "window_place", "auto",
				"With window_mode windowed: where the window opens, x,y,width,height (kept up to date as you move it), or auto.",
				ValidWindowPlace },
			{ "anti_aliasing", "smaa x4",
				"off, or fxaa, smaa or msaa with x2, x4 or x8 (such as smaa x4). msaa is sharpest but slowest." },
			{ "bump_mapping", "all",
				"The game's own bump mapping: all, water (water and the Temple's pool, see bump_temple), lava, or off.",
				// on and luminance are the old words; the runtime turns them into all (and bump_luminance on).
				OneOf({ "all", "water", "lava", "off", "on", "luminance" }) },
			{ "bump_temple", "on",
				"Bump mapping of the Temple's pool too, when water is bump mapped: on or off.", onOff },
			{ "bump_luminance", "off",
				"Bump mapping also makes the liquid lighter and darker: on or off.", onOff },
			{ "model_detail", "auto",
				"Creatures and objects: auto (whole up close, the game's own detail when zoomed out, which is faster), full (every "
				"model whole at any distance) or game (the game's own: fewer triangles far away).",
				OneOf({ "auto", "full", "game" }) },
			{ "texture_filtering", "anisotropic x16",
				"Textures far away and at an angle: anisotropic x2, x4, x8 or x16 (sharpest), trilinear, or off (the game's own, "
				"which shimmers in the distance).",
				OneOf({ "off", "trilinear", "anisotropic x2", "anisotropic x4", "anisotropic x8", "anisotropic x16" }) },
			{ "renderer_process", "auto",
				"Draw through KeeperForge2Renderer.exe, a 64-bit program, so graphics memory stops sharing the game's 4 GB: "
				"on, auto (when KeeperForge2Renderer.exe is beside KeeperForge2.dll) or off.", OneOf({ "off", "on", "auto" }) },
			{ "texture_upscale", "x2",
				"The world's textures made sharper up close, as they are (an edge-keeping filter, nothing redrawn): x2, x4 (more memory) or off.",
				OneOf({ "off", "x2", "x4" }) },
			{ "model_smoothing", "medium",
				"Creatures and objects drawn rounder with more triangles: low, medium, high or off.",
				OneOf({ "off", "low", "medium", "high" }) },
			{ "wall_smoothing", "on",
				"Walls drawn rounder too, with model_smoothing's detail (floors and wall tops stay flat): on or off.", onOff },
			{ "fog_smoothing", "on",
				"Fog of war drawn softer (rounded banks, low lumps, an even dark lid), with model_smoothing's detail: on or off.", onOff },
			{ "rock_smoothing", "on",
				"Seen rock, gold and gems shaped like the fog of war (rounded edges, low lumps), with model_smoothing's detail: on or off.", onOff },
			{ "highlight_bulge", "medium",
				"Highlights and selections follow the rounded models and walls and stand a little outside them: small, medium, large or off.",
				OneOf({ "off", "small", "medium", "large" }) },
			{ "panel_text_cache", "on",
				"Redraw panel text only when it changes (off = every frame, for finding drawing problems).", onOff },
			{ "gpu_blits", "on",
				"Draw menus and panels on the graphics card: on, clears (clears only) or off (in memory, slower).",
				OneOf({ "on", "clears", "off" }) },
			{ "ray_tracing", "off",
				"Ray traced lighting with KeeperForge2's own tracer (any card with compute shaders, every renderer): on or off; "
				"its parts are ray_tracing_occlusion, ray_tracing_shadows, ray_tracing_reflections and ray_tracing_bounce.",
				onOff },
			{ "ray_tracing_hardware", "on",
				"With ray_tracing on and Vulkan in the renderer process: use the graphics card's ray tracing hardware (RTX and others) when it has it: "
				"on, or off (KeeperForge2's own compute-shader tracer, as on cards without it).", onOff },
			{ "ray_tracing_occlusion", "on",
				"With ray_tracing on: ray traced ambient occlusion (corners and things nearby shade each other): on or off.", onOff },
			{ "ray_tracing_shadows", "on",
				"With ray_tracing on: ray traced shadows from the level's lights (torches, rooms, the Heart): on or off.", onOff },
			{ "ray_tracing_reflections", "on",
				"With ray_tracing on: water and lava reflect what is around them: on or off.", onOff },
			{ "ray_tracing_bounce", "on",
				"With ray_tracing on: light bounces off nearby surfaces (lava reddens the floor near it): on or off.", onOff },
			{ "ray_tracing_quality", "medium",
				"With ray_tracing on: high (traced at half the screen's size), medium (a third) or low (a quarter, fastest).",
				OneOf({ "high", "medium", "low" }) },
			{ "ray_tracing_rate", "30",
				"With ray_tracing on: how many times a second the lighting is traced (5 to 240; 0 every frame). Frames in between "
				"show the last result. Lower is lighter on the computer.",
				Number(5, 240, { "0" }) },
			{ "frame_rate", "60",
				"Frames per second: a number, 0 for no limit, or vsync. Game speed does not change.",
				Number(15, 1000, { "vsync", "0" }) },
			{ "cpu_threads", "4",
				"CPU threads the game may use: a number, all, or game (1). Experimental; game if it crashes.",
				Number(1, noMaximum, { "all", "game" }) },
			{ "run_in_background", "on",
				"Keep running when minimized or unfocused (muted, 1 fps outside multiplayer). off = pause.", onOff },
			{ "wasd_camera", "on",
				"WASD moves the view like the arrow keys (the ally window moves from A to Y).", onOff },
			{ "wheel_zoom", "on",
				"Mouse wheel zooms the view.", onOff },
			{ "middle_click_camera_reset", "on",
				"Middle mouse button puts the view's zoom and rotation back to the game's default (it stays where it is).", onOff },
			{ "windows_mouse", "on",
				"Mouse from Windows instead of DirectInput: Windows' pointer speed and acceleration, no lag, same speed at any "
				"resolution (from Flame, on there too). Needs dx11, dx12 or vulkan. off = the game's own mouse.", onOff },
			{ "title_screen_ms", "600",
				"How long the title screen shows at start, in milliseconds (the game's own: 10000). A key or click skips it.",
				Number(0, 10000) },
			{ "wide_zoom", "on",
				"Zoom the view further out and a little closer than the game allows.", onOff },
			{ "autosave", "5",
				"Save the game every this many minutes of play (single player only; menus and pauses do not count), or off.",
				Number(1, 600, { "off" }) },
			{ "autosave_keep", "3",
				"How many autosaves to keep (autosave-*.SAV in the saves folder); the oldest go first.", Number(1, 100) },
			{ "panel_key_creatures", "1",
				"Keys for the side panel tabs: a letter, a number, F1-F12, numpad0-numpad9, or off. Shift keeps the panel open." },
			{ "panel_key_rooms", "2", "" },
			{ "panel_key_spells", "3", "" },
			{ "panel_key_workshop", "4", "" },
			{ "sell_key", "grave",
				"Key that toggles Sell (grave = the ` ~ key), or off." },
			{ "options_key", "escape",
				"Key that opens and closes the options menu, or off." },
			{ "editor_outline_color", "80C0FF",
				"Editor action point outline color: six hex digits, or game.", ValidColor },
			{ "keeper_color_red", "game",
				"Keeper colors (the skirmish screen's Keeper Color button sets them): six hex digits (RRGGBB), or game for the\n"
				"game's own. Each is named by the keeper's own color: red, blue, green, yellow, purple.", ValidColor },
			{ "keeper_color_blue", "game", "", ValidColor },
			{ "keeper_color_green", "game", "", ValidColor },
			{ "keeper_color_yellow", "game", "", ValidColor },
			{ "keeper_color_purple", "game", "", ValidColor },
			{ "editor_dark_windows", "on",
				"Editor windows (creature properties) and the color picker in dark colors. off = Windows' own colors.", onOff },
			{ "editor_check_maps", "off",
				"on: check every editor map once at the next start and copy them to KeeperForge2\\maps (then turns off).", onOff },
			{ "steam_multiplayer", "on",
				"Online play through Steam (needs steam_api.dll and Steam running). TCP/IP games go through Steam.\n"
				"This and steam_player_name start on when steam_api.dll is in the game or KeeperForge2 folder, else off.", onOff },
			{ "steam_start_wait", "60",
				"When Steam is not running, the launcher starts it (where Steam's registry entry says it is) and waits until\n"
				"Steam has signed in, at most this many seconds (5 to 300), before starting the game.", Number(5, 300) },
			{ "steam_lobby", "public",
				"public: every hosted game gets its own Steam lobby and shows in everyone's TCP/IP session list,\n"
				"no need to be friends (refreshed every 15 s, F5 there for at once). friends: only friends you invite.",
				OneOf({ "public", "friends" }) },
			{ "steam_lobby_password", "",
				"Lobby password: only players with the same password share a Steam lobby and can see and join its games.\n"
				"Empty = no password. Use quotes if it has a # in it. Everyone in a lobby must type the same one." },
			{ "steam_player_name", "on",
				"Use your Steam name in multiplayer (first 16 characters). off = the name you type.", onOff },
			{ "wireframe_key", "off",
				"For developers (from Flame): f1 to f12 switches the 3D world between filled and wireframe, or off.",
				OneOf({ "off", "f1", "f2", "f3", "f4", "f5", "f6", "f7", "f8", "f9", "f10", "f11", "f12" }) },
			{ "debug_heap", "off",
				"For finding crashes (from Flame): zero (the game's memory from a heap of its own, zeroed, stopping at a bad free)\n"
				"or guard (also every block ends at memory nothing may touch, so an overrun crashes where it happens; uses much\n"
				"more memory). off for playing.", OneOf({ "off", "zero", "guard" }) },
			{ "game_registry_file", "on",
				"on: the game's own settings (what it kept in the Windows registry) are kept in KeeperForge2\\game-registry-config.yml,\n"
				"copied from the registry the first time (from Flame). off = the registry, as the original game.", onOff },
			{ "lan_address", "auto",
				"LAN games (steam_multiplayer off) on a computer with several network adapters: auto gives each player the\n"
				"host's address on that player's network (from Flame); or this computer's address to use, such as 192.168.1.5;\n"
				"off = the game's own choice (its first address).", ValidLanAddress },
			{ "mercenary-portal-spawns", "mercenary",
				"Mercenary Portal: mercenary (heroes and the game's mercenaries), normal (heroes only) or off.\n"
				"In multiplayer every player uses the host's mercenary-portal settings.",
				OneOf({ "mercenary", "normal", "off" }) },
			{ "mercenary-portal-stone-knights", "on",
				"Stone Knights can come through the portal.", onOff },
			{ "mercenary-portal-royals", "on",
				"Each keeper gets one royal per game.", onOff },
			{ "mercenary-portal-wizard-room-ids", "6",
				"Rooms each hero needs: one or two ids joined with + (the first room's size sets how often it comes).\n"
				"Treasury 1, Lair 2, Portal 3, Hatchery 4, Heart 5, Library 6, Training 7, Wooden Bridge 8, Guard Room 9,\n"
				"Workshop 10, Prison 11, Torture 12, Temple 13, Graveyard 14, Casino 15, Combat Pit 16, Stone Bridge 17.",
				ValidRoomIds },
			{ "mercenary-portal-guard-room-ids", "7", "", ValidRoomIds },
			{ "mercenary-portal-giant-room-ids", "10", "", ValidRoomIds },
			{ "mercenary-portal-thief-room-ids", "15", "", ValidRoomIds },
			{ "mercenary-portal-knight-room-ids", "16", "", ValidRoomIds },
			{ "mercenary-portal-elven-archer-room-ids", "9", "", ValidRoomIds },
			{ "mercenary-portal-monk-room-ids", "14", "", ValidRoomIds },
			{ "mercenary-portal-fairy-room-ids", "13", "", ValidRoomIds },
			{ "mercenary-portal-royal-guard-room-ids", "12 + 7", "", ValidRoomIds },
			{ "mercenary-portal-stone-knight-room-ids", "12 + 16", "", ValidRoomIds },
			{ "mercenary-portal-royal-room-ids", "2 + 4", "", ValidRoomIds },
			{ "flame_packs", "all",
				"Flame resource packs (flame\\resources\\<pack>\\data) used for game files: all, off, or pack names joined by ;\n"
				"(the first named wins). Mods' own data folders (KeeperForge2\\mods\\<mod>\\data) always come first." },
			{ "keeper-dwarf-workers", "off",
				"Keepers get Dwarfs instead of Imps (the host's setting in multiplayer).", onOff },
			{ "create-imp-price-rises", "on",
				"Create Imp (and Create Dwarf) costs more for each worker the keeper has; off keeps it at its base price\n"
				"(the host's setting in multiplayer).", onOff },
			{ "room_limit", "100",
				"Rooms each keeper may have: 96 (the game's) to 252 (from Flame, experimental there); 100 by default. The host's setting in\n"
				"multiplayer. Load a game saved with a higher limit with that limit set again.", Number(96, 252) },
			{ "melee-bonus-damage", "on",
				"Melee hits from behind or the side do up to 51% more damage; off = no bonus (from Flame; the host's setting\n"
				"in multiplayer).", onOff },
			{ "creature_spell_limit", "100",
				"Most spells a creature can have when mods give it more: 3 (the game's) to 100. The host's setting in multiplayer.", Number(3, 100) },
		};
		ConfigFile file;
	}
	bool Config::Load() {
		Paths::CreateFolders();
		// The Steam settings are on by default only when there is a steam_api.dll where the runtime looks for one (the
		// game folder, which is the working directory, or the KeeperForge2 folder). Only defaults: a value already in
		// config.yml is kept.
		std::error_code error;
		const bool steamApi = std::filesystem::is_regular_file("steam_api.dll", error)
			|| std::filesystem::is_regular_file(Paths::Root() / "steam_api.dll", error);
		auto chosen = settings;
		for (auto& setting : chosen) {
			if (setting.key == "steam_multiplayer" || setting.key == "steam_player_name") setting.defaultValue = steamApi ? "on" : "off";
		}
		return file.Load(Paths::Config(), chosen, configHeader);
	}
	std::vector<std::string> Config::LoadChanges() {
		std::vector<std::string> lines;
		for (const auto& change : file.Removed()) {
			lines.push_back("config.yml: removed '" + change.key + ": " + change.value + "', it is not a setting.");
		}
		for (const auto& change : file.Reset()) {
			lines.push_back("config.yml: '" + change.key + ": " + change.value + "' is not a value it can take, set back to the default.");
		}
		return lines;
	}
	std::string Config::GetString(const std::string& key, const std::string& defaultValue) { return file.Get(key, defaultValue); }
	bool Config::SetString(const std::string& key, const std::string& value) { return file.Set(key, value); }
}
