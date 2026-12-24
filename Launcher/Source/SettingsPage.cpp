#include "SettingsPage.h"
#include "Config.h"
#include "ConfigFile.h"
#include "ConsolePipe.h"
#include "ConsoleServer.h"
#include "KeyNames.h"
#include "Paths.h"
#include "StringUtils.h"
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <cwctype>
#include <filesystem>
#include <functional>
#include <set>
#include <thread>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>
#include <CommCtrl.h>
#include <Uxtheme.h>
#include <commdlg.h>

namespace KeeperForge2 {
	namespace {
		constexpr const wchar_t* PageClass = L"KeeperForge2SettingsPage";
		constexpr const wchar_t* RowsClass = L"KeeperForge2SettingsRows";
		constexpr const wchar_t* TipClass = L"KeeperForge2SettingsTip";
		constexpr const wchar_t* NoticeClass = L"KeeperForge2SettingsNotice";
		constexpr int SaveId = 201;
		constexpr int ApplyId = 202;
		constexpr int UndoId = 203;
		constexpr int DefaultsId = 204;
		constexpr int RestartId = 205;
		constexpr int SearchBoxId = 206;
		constexpr int SearchToggleId = 207;
		constexpr int NoticeOkId = 208;
		// A row's controls: FirstControlId + row * 2 (+ 1 for a slider's value).
		constexpr int FirstControlId = 1000;

		constexpr COLORREF Background = RGB(24, 24, 24);
		constexpr COLORREF BarBackground = RGB(32, 32, 32);
		constexpr COLORREF NameColor = RGB(240, 240, 240);
		constexpr COLORREF KeyColor = RGB(130, 130, 130);
		constexpr COLORREF DescriptionColor = RGB(175, 175, 175);
		constexpr COLORREF RestartColor = RGB(240, 165, 60);
		constexpr COLORREF ChangedColor = RGB(97, 214, 214);
		constexpr COLORREF InvalidColor = RGB(231, 72, 86);
		constexpr COLORREF SectionColor = RGB(250, 215, 140);
		constexpr COLORREF InputBackground = RGB(40, 40, 40);
		constexpr COLORREF InputText = RGB(235, 235, 235);
		constexpr COLORREF ToggleOn = RGB(60, 150, 90);
		constexpr COLORREF ToggleOff = RGB(70, 70, 70);
		// The row the search found: a green band, with a brighter stripe at its left.
		constexpr COLORREF FoundBackground = RGB(26, 72, 40);
		constexpr COLORREF FoundStripe = RGB(70, 200, 110);
		constexpr COLORREF FoundText = RGB(120, 220, 150);

		// Settings the page leaves out: the launcher's own, set by using its window.
		constexpr std::string_view HiddenKeys[] = { "launcher_maximized" };
		// A heading before the setting with this key.
		struct Section {
			const char* firstKey;
			const wchar_t* title;
		};
		constexpr Section Sections[] = {
			{ "log_level", L"General" },
			{ "resolution", L"Screen and window" },
			{ "anti_aliasing", L"Graphics" },
			{ "ray_tracing", L"Ray tracing" },
			{ "frame_rate", L"Performance" },
			{ "wasd_camera", L"Controls" },
			{ "autosave", L"Autosave" },
			{ "editor_outline_color", L"Level editor" },
			{ "keeper_color_red", L"Keeper colors" },
			{ "steam_multiplayer", L"Multiplayer" },
			{ "wireframe_key", L"For developers" },
			{ "mercenary-portal-spawns", L"Mercenary Portal" },
			{ "flame_packs", L"Game rules" },
		};
		// One entry of a list: the value written to config.yml and what the list shows.
		struct Choice {
			std::string value;
			std::wstring label;
		};
		// [user, 2026-12-17] Nothing is typed (but the lobby password): on/off is a check box, a number a slider (its words,
		// such as off or vsync, at its ends), a color a swatch with Windows' color picker, anything else a list to pick from.
		enum class Kind { Section, Toggle, Choice, Slider, Color, Text };
		struct Row {
			Kind kind = Kind::Text;
			ConfigOption option;
			std::wstring section;
			// Choice: the list.
			std::vector<Choice> choices;
			// Slider: words at its left end, the numbers low to high, words at its right end.
			std::vector<Choice> before;
			std::vector<Choice> after;
			std::uint32_t low = 0;
			std::uint32_t high = 0;
			HWND control = nullptr;
			// A slider's value, shown beside it.
			HWND number = nullptr;
			// [user, 2026-12-18] The name, key and description are read-only edit boxes (no border, the page's colors), so
			// they can be selected and copied the usual Windows way (drag, double click, Ctrl+C, right click > Copy).
			HWND nameText = nullptr;
			HWND keyText = nullptr;
			HWND descriptionText = nullptr;
			// What nameText shows now (a dot first while changed).
			std::wstring shownName;
			int nameWidth = 0;
			int keyWidth = 0;
			int descriptionHeight = 0;
			bool on = false;
			std::string color;
			// The value config.yml holds (quotes removed).
			std::string fileValue;
			bool invalid = false;
			// Hidden while the setting it belongs to is off (see Parents).
			bool hidden = false;
			// A mod's own setting: its place in modFiles (-1: one of config.yml's). Its text box (a "Range:" too wide for a
			// slider) takes only a whole number from textLow to textHigh.
			int mod = -1;
			bool digitsOnly = false;
			std::uint64_t textLow = 0;
			std::uint64_t textHigh = 0;
			// In the rows' own space (before scrolling).
			int top = 0;
			int height = 0;
			int textHeight = 0;
		};
		std::vector<Row> rows;
		// [2026-12-19] Mods' own settings: each KeeperForge2\mods\<Mod>\config.yml, a section of its own after config.yml's.
		struct ModFile {
			std::filesystem::path path;
			std::wstring title;
		};
		std::vector<ModFile> modFiles;

		HWND page = nullptr;
		HWND rowsWindow = nullptr;
		HWND saveButton = nullptr;
		HWND applyButton = nullptr;
		HWND undoButton = nullptr;
		HWND defaultsButton = nullptr;
		HWND restartButton = nullptr;
		bool (*isGameRunning)() = nullptr;
		void (*restartGame)() = nullptr;
		int dpi = 96;
		int scroll = 0;
		int contentHeight = 0;
		int rowsWidth = 0;
		int rowsHeight = 0;
		int barHeight = 0;
		// Set while the page itself fills the controls, so their change notices are not taken as the player's.
		bool filling = false;
		std::wstring status;
		COLORREF statusColor = DescriptionColor;
		// [user, 2026-12-18] A status too long for the bar ends in "..."; with the mouse over it, the whole of it shows in a
		// box drawn over the page (a child window, not one of its own), gone when the mouse leaves.
		bool statusCut = false;
		RECT statusBox{};
		HWND tipWindow = nullptr;
		// [user, 2026-12-19] Settings that get in each other's way: a box inside the page says which one is used.
		HWND noticeWindow = nullptr;
		HWND noticeOk = nullptr;
		std::wstring noticeText;
		std::vector<std::string> knownClashes;
		bool trackingMouse = false;
		HFONT sectionFont = nullptr;
		HFONT nameFont = nullptr;
		HFONT keyFont = nullptr;
		HFONT descriptionFont = nullptr;
		HFONT controlFont = nullptr;
		HFONT buttonFont = nullptr;
		HBRUSH backgroundBrush = nullptr;
		HBRUSH barBrush = nullptr;
		HBRUSH inputBrush = nullptr;
		HBRUSH foundBrush = nullptr;
		// ---- The search bar at the top ([user, 2026-12-18]): a box to type in and a check box to search the categories
		// (the headings) instead of the settings. What is typed jumps to the first match and marks it green; Enter goes to
		// the next, Escape empties the box. Ctrl+F anywhere on the page goes to the box.
		HWND searchBox = nullptr;
		HWND searchToggle = nullptr;
		bool searchCategories = false;
		int searchBarHeight = 0;
		// The row marked green (an index into rows), or none.
		std::ptrdiff_t found = -1;
		std::vector<std::size_t> matches;
		std::size_t matchAt = 0;
		std::wstring searchResult;
		COLORREF searchResultColor = DescriptionColor;
		// Each text box's row and part (0 name, 1 key, 2 description).
		std::unordered_map<HWND, std::pair<std::size_t, int>> textOwner;

		int Scale(int value) { return MulDiv(value, dpi, 96); }
		HFONT MakeFont(int tenthsOfPoints, int weight) {
			return CreateFontW(-MulDiv(tenthsOfPoints, dpi, 720), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
				CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
		}
		int FontHeight(HFONT font) {
			const HDC dc = GetDC(nullptr);
			const HGDIOBJ old = SelectObject(dc, font);
			TEXTMETRICW metrics{};
			GetTextMetricsW(dc, &metrics);
			SelectObject(dc, old);
			ReleaseDC(nullptr, dc);
			return metrics.tmHeight;
		}
		std::wstring Wide(std::string_view text) {
			if (text.empty()) return {};
			const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
			std::wstring wide(static_cast<std::size_t>(length > 0 ? length : 0), L'\0');
			if (length > 0) MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), length);
			return wide;
		}
		std::string Narrow(std::wstring_view wide) {
			if (wide.empty()) return {};
			const int length = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
			std::string text(static_cast<std::size_t>(length > 0 ? length : 0), '\0');
			if (length > 0) WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), text.data(), length, nullptr, nullptr);
			return text;
		}
		std::wstring WindowText(HWND window) {
			const int length = GetWindowTextLengthW(window);
			std::wstring text(static_cast<std::size_t>(length) + 1, L'\0');
			GetWindowTextW(window, text.data(), length + 1);
			text.resize(static_cast<std::size_t>(length));
			return text;
		}
		std::string Trimmed(std::string text) {
			const auto first = text.find_first_not_of(" \t");
			if (first == std::string::npos) return {};
			const auto last = text.find_last_not_of(" \t");
			return text.substr(first, last - first + 1);
		}
		// "ambient_occlusion_strength" as "Ambient Occlusion Strength": every
		// word starts with a capital. Short forms (crt_effect as "CRT Effect")
		// are all capitals.
		std::wstring NameOf(const std::string& key) {
			static constexpr std::string_view Capitals[] = { "crt", "gpu", "cpu", "lan", "wasd", "gui", "ui" };
			std::string name;
			std::size_t start = 0;
			while (start <= key.size()) {
				std::size_t end = key.find_first_of("_-", start);
				if (end == std::string::npos) end = key.size();
				std::string word = key.substr(start, end - start);
				if (std::ranges::contains(Capitals, std::string_view(word))) {
					for (auto& c : word) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
				}
				else if (!word.empty()) word[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(word[0])));
				name += (name.empty() ? "" : " ") + word;
				start = end + 1;
			}
			return Wide(name);
		}
		bool IsOnOff(const std::vector<std::string>& words) {
			return words.size() == 2 && std::ranges::contains(words, std::string("on")) && std::ranges::contains(words, std::string("off"));
		}
		// Words compare in any case; text as it is.
		bool SameValue(const Row& row, const std::string& a, const std::string& b) {
			if (row.kind == Kind::Text) return a == b;
			return StringUtils::ToLower(a) == StringUtils::ToLower(b);
		}

		// ---- What each setting offers.
		std::wstring Upper(std::string text) {
			for (auto& c : text) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
			return Wide(text);
		}
		std::wstring WordLabel(const std::string& key, const std::string& word) {
			const auto lower = StringUtils::ToLower(word);
			if (key.ends_with("_key") || key.starts_with("panel_key")) {
				if (lower == "off") return L"Off";
				for (const auto& entry : KeyNameList) {
					if (entry.name == lower) return std::wstring(entry.label);
				}
				return Upper(lower);
			}
			if (key == "frame_rate" && lower == "vsync") return L"VSync (the game's own)";
			if (key == "frame_rate" && lower == "0") return L"No limit";
			if (key == "ray_tracing_rate" && lower == "0") return L"Every frame";
			if (key == "cpu_threads" && lower == "game") return L"The game's own (1)";
			if (key == "cpu_threads" && lower == "all") return L"All";
			if (key == "logs_kept" && lower == "0") return L"Keep all";
			if (lower == "off") return L"Off";
			if (lower == "on") return L"On";
			if (lower == "auto") return L"Auto";
			std::wstring label = Wide(word);
			if (!label.empty() && label[0] >= L'a' && label[0] <= L'z') label[0] = static_cast<wchar_t>(label[0] - L'a' + L'A');
			return label;
		}
		// The screen sizes offered: the screen's own modes and the usual ones, largest first.
		void AddResolutions(std::vector<Choice>& list) {
			std::set<std::pair<DWORD, DWORD>> screen;
			DEVMODEW mode{};
			mode.dmSize = sizeof(mode);
			for (DWORD i = 0; EnumDisplaySettingsW(nullptr, i, &mode); ++i) {
				if (mode.dmPelsWidth >= 640 && mode.dmPelsHeight >= 480) screen.insert({ mode.dmPelsWidth, mode.dmPelsHeight });
			}
			std::pair<DWORD, DWORD> desktop{ 0, 0 };
			if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode)) desktop = { mode.dmPelsWidth, mode.dmPelsHeight };
			std::set<std::pair<DWORD, DWORD>> all = screen;
			static const std::pair<DWORD, DWORD> usual[] = { { 7680, 4320 }, { 5120, 2880 }, { 5120, 2160 }, { 5120, 1440 }, { 3840, 2400 }, { 3840, 2160 },
				{ 3840, 1600 }, { 3840, 1080 }, { 3440, 1440 }, { 3200, 1800 }, { 2880, 1800 }, { 2560, 1600 }, { 2560, 1440 }, { 2560, 1080 },
				{ 2048, 1536 }, { 1920, 1440 }, { 1920, 1200 }, { 1920, 1080 }, { 1680, 1050 }, { 1600, 1200 }, { 1600, 900 }, { 1440, 900 },
				{ 1366, 768 }, { 1360, 768 }, { 1280, 1024 }, { 1280, 960 }, { 1280, 800 }, { 1280, 720 }, { 1152, 864 }, { 1024, 768 }, { 800, 600 } };
			for (const auto& size : usual) all.insert(size);
			std::vector<std::pair<DWORD, DWORD>> sorted(all.begin(), all.end());
			std::ranges::sort(sorted, [](const auto& a, const auto& b) {
				return static_cast<std::uint64_t>(a.first) * a.second != static_cast<std::uint64_t>(b.first) * b.second
					? static_cast<std::uint64_t>(a.first) * a.second > static_cast<std::uint64_t>(b.first) * b.second : a.first > b.first;
			});
			for (const auto& [width, height] : sorted) {
				std::wstring label = std::to_wstring(width) + L" x " + std::to_wstring(height);
				if (std::pair{ width, height } == desktop) label += L"  (your desktop)";
				else if (screen.contains({ width, height })) label += L"  (your screen has it)";
				list.push_back({ std::to_string(width) + "x" + std::to_string(height), label });
			}
		}
		std::vector<Choice> ChoicesFor(const ConfigOption& option) {
			const std::string& key = option.key;
			std::vector<Choice> list;
			const auto add = [&list](std::string value, std::wstring label) { list.push_back({ std::move(value), std::move(label) }); };
			if (key == "renderer") {
				add("vulkan", L"Vulkan");
				add("dx11", L"DirectX 11");
				add("dx12", L"DirectX 12");
			}
			else if (key == "anti_aliasing") {
				add("off", L"Off");
				for (const char* mode : { "fxaa", "smaa", "msaa" }) {
					for (const int level : { 2, 4, 8 }) {
						const std::wstring quality = std::string(mode) == "msaa" ? std::to_wstring(level) + L" samples a pixel" : level == 2 ? L"low" : level == 4 ? L"high" : L"ultra";
						add(std::string(mode) + " x" + std::to_string(level), Upper(mode) + L" x" + std::to_wstring(level) + L" (" + quality + L")");
					}
				}
			}
			else if (key == "resolution") {
				add("auto", L"Auto (your desktop's size)");
				add("off", L"Off (the game's own 4:3 list)");
				AddResolutions(list);
			}
			else if (key == "window_place") add("auto", L"Auto");
			else if (key == "lan_address") {
				add("auto", L"Auto (each player gets the address on their network)");
				add("off", L"Off (the game's own choice)");
			}
			else if (key == "flame_packs") {
				add("all", L"All");
				add("off", L"Off");
				std::error_code error;
				for (const auto& entry : std::filesystem::directory_iterator(std::filesystem::path("flame") / "resources", error)) {
					if (entry.is_directory(error)) add(entry.path().filename().string(), L"Only " + entry.path().filename().wstring());
				}
			}
			else {
				for (const auto& word : option.words) {
					// bump_mapping's old words (on, luminance), which the game turns into all: not offered.
					if (key == "bump_mapping" && (word == "on" || word == "luminance")) continue;
					add(word, WordLabel(key, word));
				}
			}
			return list;
		}
		bool IsColorKey(const std::string& key) { return key == "editor_outline_color" || key.starts_with("keeper_color_"); }

		// [user, 2026-12-18] A setting that only does something while another is on is hidden while that one is off, so the
		// page shows only what matters. Its value is kept (and saved) as it is.
		bool IsOn(const std::string& value) { return value == "on"; }
		bool NotOff(const std::string& value) { return value != "off"; }
		bool IsOff(const std::string& value) { return value == "off"; }
		bool IsWindowed(const std::string& value) { return value == "windowed"; }
		bool IsMercenary(const std::string& value) { return value == "mercenary"; }
		// Not MSAA, which never smooths the panels.
		bool SmoothsFrame(const std::string& value) { return value.starts_with("fxaa") || value.starts_with("smaa"); }
		bool WaterBumped(const std::string& value) { return value == "all" || value == "water" || value == "on" || value == "luminance"; }
		struct Parent {
			std::string_view key;
			std::string_view parent;
			// Given the parent's value in lower case: true when the setting is shown.
			bool (*shown)(const std::string&);
		};
		constexpr Parent Parents[] = {
			{ "window_place", "window_mode", &IsWindowed },
			{ "mercenary-portal-look", "mercenary-portal-spawns", &IsMercenary },
			{ "menu_height", "widescreen_menus", &IsOn },
			{ "ui_anti_aliasing", "anti_aliasing", &SmoothsFrame },
			{ "crt_scanlines", "crt_effect", &IsOn },
			{ "crt_grille", "crt_effect", &IsOn },
			{ "crt_curvature", "crt_effect", &IsOn },
			{ "ambient_occlusion_strength", "ambient_occlusion", &NotOff },
			{ "ambient_occlusion_radius", "ambient_occlusion", &NotOff },
			{ "bloom_strength", "bloom", &IsOn },
			{ "bloom_threshold", "bloom", &IsOn },
			{ "bloom_size", "bloom", &IsOn },
			{ "bump_temple", "bump_mapping", &WaterBumped },
			{ "bump_luminance", "bump_mapping", &NotOff },
			{ "wall_smoothing", "model_smoothing", &NotOff },
			{ "fog_smoothing", "model_smoothing", &NotOff },
			{ "rock_smoothing", "model_smoothing", &NotOff },
			{ "ray_tracing_hardware", "ray_tracing", &IsOn },
			{ "ray_tracing_occlusion", "ray_tracing", &IsOn },
			{ "ray_tracing_shadows", "ray_tracing", &IsOn },
			{ "ray_tracing_reflections", "ray_tracing", &IsOn },
			{ "ray_tracing_bounce", "ray_tracing", &IsOn },
			{ "ray_tracing_quality", "ray_tracing", &IsOn },
			{ "ray_tracing_rate", "ray_tracing", &IsOn },
			{ "autosave_keep", "autosave", &NotOff },
			{ "steam_start_wait", "steam_multiplayer", &IsOn },
			{ "steam_lobby", "steam_multiplayer", &IsOn },
			{ "steam_lobby_password", "steam_multiplayer", &IsOn },
			{ "steam_player_name", "steam_multiplayer", &IsOn },
			// LAN games are the ones without Steam.
			{ "lan_address", "steam_multiplayer", &IsOff },
		};

		// [user, 2026-12-19] Settings that get in each other's way. When a change makes one of these true, a notice in the
		// page says which setting is used. Each is checked against the runtime: ambient_occlusion is skipped while ray traced
		// occlusion draws (DirectDrawLayer, RayTracingActive() && rayOcclusion); the graphics card's ray tracing is only used
		// by Vulkan in the renderer process (BackendVulkan through RemoteBackend); x8 upscaling's graphics memory shares the
		// game's 4 GB without the renderer process.
		using Lookup = std::function<std::string(std::string_view)>;
		struct Clash {
			std::string_view id;
			// Given a setting's value (lower case, as the controls hold it now): true while the two get in each other's way.
			bool (*active)(const Lookup& value);
			const wchar_t* text;
		};
		const Clash Clashes[] = {
			{ "ambient_occlusion",
				[](const Lookup& value) { return value("ambient_occlusion") != "off" && value("ray_tracing") == "on" && value("ray_tracing_occlusion") == "on"; },
				L"Ambient Occlusion and Ray Tracing Occlusion both shade corners. While ray tracing is on with its occlusion, "
				L"the ray traced occlusion is used and Ambient Occlusion is skipped. Turn Ray Tracing Occlusion off to use Ambient Occlusion." },
			{ "ray_tracing_hardware",
				[](const Lookup& value) {
					return value("ray_tracing") == "on" && value("ray_tracing_hardware") == "on" && (value("renderer") != "vulkan" || value("renderer_process") == "off");
				},
				L"Ray Tracing Hardware is only used with Renderer set to vulkan and Renderer Process on or auto. With these settings "
				L"KeeperForge2's own compute-shader tracer is used instead." },
			{ "texture_upscale",
				[](const Lookup& value) { return value("texture_upscale") == "x8" && value("renderer_process") == "off"; },
				L"Texture Upscale x8 needs a lot of graphics memory. With Renderer Process off it shares the game's 4 GB and can run "
				L"out. Set Renderer Process to on or auto, or use x4." },
		};

		// ---- Sliders: positions to values and back.
		int PositionCount(const Row& row) { return static_cast<int>(row.before.size() + (row.high - row.low + 1) + row.after.size()); }
		std::string SliderValue(const Row& row, int position) {
			const int count = PositionCount(row);
			position = std::clamp(position, 0, count - 1);
			if (position < static_cast<int>(row.before.size())) return row.before[static_cast<std::size_t>(position)].value;
			const int afterStart = count - static_cast<int>(row.after.size());
			if (position >= afterStart) return row.after[static_cast<std::size_t>(position - afterStart)].value;
			return std::to_string(row.low + static_cast<std::uint32_t>(position - static_cast<int>(row.before.size())));
		}
		std::wstring SliderLabel(const Row& row, int position) {
			const int count = PositionCount(row);
			position = std::clamp(position, 0, count - 1);
			if (position < static_cast<int>(row.before.size())) return row.before[static_cast<std::size_t>(position)].label;
			const int afterStart = count - static_cast<int>(row.after.size());
			if (position >= afterStart) return row.after[static_cast<std::size_t>(position - afterStart)].label;
			const std::string& key = row.option.key;
			const std::wstring unit = key == "title_screen_ms" ? L" ms" : key == "field_of_view" ? L"%" : key == "steam_start_wait" ? L" s"
				: key == "autosave" ? L" min" : key == "frame_rate" ? L" fps" : key == "ray_tracing_rate" ? L" a second" : key == "menu_height" ? L" lines"
				: key == "cpu_threads" ? L" threads" : L"";
			return Wide(SliderValue(row, position)) + unit;
		}
		int SliderPosition(const Row& row, const std::string& value) {
			const auto lower = StringUtils::ToLower(value);
			for (std::size_t i = 0; i < row.before.size(); ++i) {
				if (StringUtils::ToLower(row.before[i].value) == lower) return static_cast<int>(i);
			}
			for (std::size_t i = 0; i < row.after.size(); ++i) {
				if (StringUtils::ToLower(row.after[i].value) == lower) return PositionCount(row) - static_cast<int>(row.after.size()) + static_cast<int>(i);
			}
			try {
				const auto number = static_cast<std::uint32_t>(std::clamp(std::stoll(value), static_cast<long long>(row.low), static_cast<long long>(row.high)));
				return static_cast<int>(row.before.size() + (number - row.low));
			}
			catch (...) { return 0; }
		}
		void SetSliderRange(Row& row) {
			const int count = PositionCount(row);
			SendMessageW(row.control, TBM_SETRANGEMIN, FALSE, 0);
			SendMessageW(row.control, TBM_SETRANGEMAX, TRUE, count - 1);
			SendMessageW(row.control, TBM_SETPAGESIZE, 0, (std::max)(1, count / 10));
		}
		void ShowSliderValue(Row& row) {
			const auto position = static_cast<int>(SendMessageW(row.control, TBM_GETPOS, 0, 0));
			SetWindowTextW(row.number, SliderLabel(row, position).c_str());
		}

		// ---- Values in and out of the controls.
		std::string CurrentValue(const Row& row) {
			switch (row.kind) {
				case Kind::Toggle:
					return row.on ? "on" : "off";
				case Kind::Choice: {
					const auto index = static_cast<int>(SendMessageW(row.control, CB_GETCURSEL, 0, 0));
					return index >= 0 && index < static_cast<int>(row.choices.size()) ? row.choices[static_cast<std::size_t>(index)].value : row.fileValue;
				}
				case Kind::Slider:
					return SliderValue(row, static_cast<int>(SendMessageW(row.control, TBM_GETPOS, 0, 0)));
				case Kind::Color:
					return row.color;
				case Kind::Text:
					return Trimmed(Narrow(WindowText(row.control)));
				default:
					return {};
			}
		}
		bool Changed(const Row& row) { return row.kind != Kind::Section && !SameValue(row, CurrentValue(row), row.fileValue); }
		// Each row hidden or shown by what its parent's control holds now (saved or not). True when one changed.
		bool UpdateHidden() {
			std::unordered_map<std::string, const Row*> byKey;
			for (const auto& row : rows) {
				if (row.kind != Kind::Section && row.mod < 0) byKey[row.option.key] = &row;
			}
			const auto shown = [&](const auto& self, const std::string& key, int depth) -> bool {
				if (depth > 8) return true;
				for (const auto& link : Parents) {
					if (link.key != key) continue;
					const auto found = byKey.find(std::string(link.parent));
					if (found == byKey.end()) return true;
					return link.shown(StringUtils::ToLower(CurrentValue(*found->second))) && self(self, found->second->option.key, depth + 1);
				}
				return true;
			};
			bool changed = false;
			for (auto& row : rows) {
				if (row.kind == Kind::Section || row.mod >= 0) continue;
				const bool hidden = !shown(shown, row.option.key, 0);
				changed |= hidden != row.hidden;
				row.hidden = hidden;
			}
			// A heading with nothing shown under it is hidden too.
			for (std::size_t i = 0; i < rows.size(); ++i) {
				if (rows[i].kind != Kind::Section) continue;
				bool any = false;
				for (std::size_t j = i + 1; j < rows.size() && rows[j].kind != Kind::Section; ++j) any |= !rows[j].hidden;
				changed |= rows[i].hidden != !any;
				rows[i].hidden = !any;
			}
			return changed;
		}
		void FillControl(Row& row) {
			const std::string& value = row.fileValue;
			switch (row.kind) {
				case Kind::Toggle:
					row.on = StringUtils::ToLower(value) == "on";
					InvalidateRect(row.control, nullptr, FALSE);
					break;
				case Kind::Choice: {
					int index = -1;
					for (std::size_t i = 0; i < row.choices.size(); ++i) {
						if (StringUtils::ToLower(row.choices[i].value) == StringUtils::ToLower(value)) index = static_cast<int>(i);
					}
					if (index < 0) {
						// A value config.yml has that the list does not offer (written by the game, or by hand): offered too.
						std::wstring label = row.option.key == "window_place" ? L"Where the window was left (" + Wide(value) + L")"
							: Wide(value) + L"  (as config.yml has it)";
						row.choices.push_back({ value, label });
						SendMessageW(row.control, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
						index = static_cast<int>(row.choices.size()) - 1;
					}
					SendMessageW(row.control, CB_SETCURSEL, index, 0);
					break;
				}
				case Kind::Slider: {
					// A number past the slider's end (set by hand) widens it.
					try {
						const long long number = std::stoll(value);
						if (number > static_cast<long long>(row.high) && number <= 100000) {
							row.high = static_cast<std::uint32_t>(number);
							SetSliderRange(row);
						}
					}
					catch (...) {}
					SendMessageW(row.control, TBM_SETPOS, TRUE, SliderPosition(row, value));
					ShowSliderValue(row);
					break;
				}
				case Kind::Color:
					row.color = value;
					InvalidateRect(row.control, nullptr, FALSE);
					break;
				case Kind::Text:
					SetWindowTextW(row.control, Wide(value).c_str());
					break;
				default:
					break;
			}
			row.invalid = false;
		}
		void Relayout();
		// config.yml read again, and every control set to it.
		std::vector<std::string> ActiveClashes();
		int TextHeight(HDC dc, const std::wstring& text, int width);
		void LoadValues() {
			Config::Load();
			const auto values = Config::Values();
			// Each mod's file as it is now (read only: with no settings listed, ConfigFile leaves the file alone).
			std::vector<std::unordered_map<std::string, std::string>> modValues;
			for (const auto& file : modFiles) {
				ConfigFile read;
				read.Load(file.path, {}, "");
				modValues.push_back(read.Values());
			}
			filling = true;
			for (auto& row : rows) {
				if (row.kind == Kind::Section) continue;
				const auto& from = row.mod >= 0 ? modValues[static_cast<std::size_t>(row.mod)] : values;
				const auto found = from.find(row.option.key);
				row.fileValue = found != from.end() ? found->second : row.option.defaultValue;
				FillControl(row);
			}
			filling = false;
			UpdateHidden();
			Relayout();
			// What config.yml already holds is not news: only changes that make a new clash show the notice.
			knownClashes = ActiveClashes();
		}

		// ---- Mods' own settings. A mod's config.yml has no list of what each setting can take, so its comment says it, in a
		// line of its own that the page reads and does not show (docs/api/mods.md, "A mod's config.yml"):
		//   "Values: a, b, c"      a list to pick from (on and off alone: a check box);
		//   "Range: 2 to 4"        a slider; a range wider than a slider can show (a seed), a box that takes only digits.
		// Without either line: a check box for on or off, else a text box.
		struct ModEntry {
			std::string key;
			std::string value;
			std::string comment;
			std::vector<std::string> words;
			bool ranged = false;
			std::uint64_t low = 0;
			std::uint64_t high = 0;
		};
		std::vector<ModEntry> ReadModEntries(const std::filesystem::path& path) {
			std::vector<ModEntry> entries;
			FILE* file = nullptr;
			if (_wfopen_s(&file, path.c_str(), L"rb") != 0 || file == nullptr) return entries;
			std::string text;
			char buffer[4096];
			for (std::size_t read; (read = std::fread(buffer, 1, sizeof(buffer), file)) > 0;) text.append(buffer, read);
			std::fclose(file);
			std::vector<std::string> comment;
			std::vector<std::string> words;
			bool ranged = false, inHeader = false, seenFirst = false;
			std::uint64_t low = 0, high = 0;
			std::size_t start = 0;
			while (start < text.size()) {
				auto end = text.find('\n', start);
				if (end == std::string::npos) end = text.size();
				std::string line = text.substr(start, end - start);
				start = end + 1;
				if (!line.empty() && line.back() == '\r') line.pop_back();
				const auto trimmed = Trimmed(line);
				// The header block at the top (author, description) is not a setting's comment.
				if (!seenFirst && trimmed == ConfigFile::HeaderStart) {
					inHeader = true;
					seenFirst = true;
					continue;
				}
				if (!trimmed.empty()) seenFirst = true;
				if (inHeader) {
					if (trimmed == ConfigFile::HeaderEnd) inHeader = false;
					continue;
				}
				if (trimmed.empty()) {
					comment.clear();
					words.clear();
					ranged = false;
					continue;
				}
				if (trimmed.front() == '#') {
					auto content = Trimmed(trimmed.substr(1));
					const auto lower = StringUtils::ToLower(content);
					if (lower.starts_with("values:")) {
						words.clear();
						std::size_t from = 7;
						while (from <= content.size()) {
							auto comma = content.find(',', from);
							if (comma == std::string::npos) comma = content.size();
							if (auto word = Trimmed(content.substr(from, comma - from)); !word.empty()) words.push_back(std::move(word));
							from = comma + 1;
						}
						continue;
					}
					if (lower.starts_with("range:")) {
						unsigned long long first = 0, last = 0;
						if (sscanf_s(content.c_str() + 6, " %llu to %llu", &first, &last) == 2 && first <= last) {
							ranged = true;
							low = first;
							high = last;
						}
						continue;
					}
					comment.push_back(std::move(content));
					continue;
				}
				// "key: value", a comment after the value taken off.
				const auto colon = trimmed.find(':');
				if (colon == std::string::npos) continue;
				ModEntry entry;
				entry.key = Trimmed(trimmed.substr(0, colon));
				std::string value = trimmed.substr(colon + 1);
				for (std::size_t i = 0; i < value.size(); ++i) {
					if (value[i] == '#' && (i == 0 || value[i - 1] == ' ' || value[i - 1] == '\t')) {
						value = value.substr(0, i);
						break;
					}
				}
				value = Trimmed(value);
				if (value.size() >= 2 && (value.front() == '"' || value.front() == '\'') && value.back() == value.front()) value = value.substr(1, value.size() - 2);
				entry.value = value;
				for (const auto& part : comment) entry.comment += (entry.comment.empty() ? "" : "\n") + part;
				entry.words = words;
				entry.ranged = ranged;
				entry.low = low;
				entry.high = high;
				if (!entry.key.empty()) entries.push_back(std::move(entry));
				comment.clear();
				words.clear();
				ranged = false;
			}
			return entries;
		}
		// Every mod folder with a config.yml, in name order (as the runtime loads them), each a section.
		void AddModRows() {
			modFiles.clear();
			std::error_code error;
			std::vector<std::filesystem::path> folders;
			for (const auto& entry : std::filesystem::directory_iterator(Paths::Mods(), error)) {
				if (entry.is_directory(error) && std::filesystem::is_regular_file(entry.path() / "config.yml", error)) folders.push_back(entry.path());
			}
			std::ranges::sort(folders);
			for (const auto& folder : folders) {
				const auto entries = ReadModEntries(folder / "config.yml");
				if (entries.empty()) continue;
				const int index = static_cast<int>(modFiles.size());
				modFiles.push_back({ folder / "config.yml", L"Mod: " + folder.filename().wstring() });
				Row heading;
				heading.kind = Kind::Section;
				heading.section = modFiles.back().title;
				heading.mod = index;
				rows.push_back(std::move(heading));
				for (const auto& entry : entries) {
					Row row;
					row.mod = index;
					row.option.key = entry.key;
					row.option.defaultValue = entry.value;
					row.option.comment = entry.comment;
					row.option.words = entry.words;
					row.option.live = false;
					const bool onOff = IsOnOff(entry.words) || (entry.words.empty() && !entry.ranged
						&& (StringUtils::ToLower(entry.value) == "on" || StringUtils::ToLower(entry.value) == "off"));
					if (onOff) row.kind = Kind::Toggle;
					else if (entry.ranged && entry.high - entry.low <= 1000) {
						row.kind = Kind::Slider;
						row.low = static_cast<std::uint32_t>(entry.low);
						row.high = static_cast<std::uint32_t>(entry.high);
					}
					else if (entry.ranged) {
						// Typed, as the lobby password is: a number too wide for a slider (a seed). Digits only.
						row.kind = Kind::Text;
						row.digitsOnly = true;
						row.textLow = entry.low;
						row.textHigh = entry.high;
					}
					else if (!entry.words.empty()) {
						row.kind = Kind::Choice;
						for (const auto& word : entry.words) row.choices.push_back({ word, WordLabel(entry.key, word) });
					}
					else row.kind = Kind::Text;
					rows.push_back(std::move(row));
				}
			}
		}
		// Whether a mod's setting can take a value (config.yml's are checked by Config::IsValid).
		bool ModValueValid(const Row& row, const std::string& value) {
			if (row.digitsOnly) {
				if (value.empty() || value.size() > 20 || !std::ranges::all_of(value, [](char c) { return c >= '0' && c <= '9'; })) return false;
				try {
					const auto number = std::stoull(value);
					return number >= row.textLow && number <= row.textHigh;
				}
				catch (...) { return false; }
			}
			if (row.kind == Kind::Choice) {
				return std::ranges::any_of(row.option.words, [&](const std::string& word) { return StringUtils::ToLower(word) == StringUtils::ToLower(value); });
			}
			return true;
		}

		// ---- The rows.
		void MakeRows() {
			rows.clear();
			for (auto& option : Config::Options()) {
				if (std::ranges::contains(HiddenKeys, std::string_view(option.key))) continue;
				for (const auto& section : Sections) {
					if (option.key == section.firstKey) {
						Row heading;
						heading.kind = Kind::Section;
						heading.section = section.title;
						rows.push_back(std::move(heading));
					}
				}
				Row row;
				const std::string& key = option.key;
				if (IsColorKey(key)) row.kind = Kind::Color;
				// A password is the one thing that must be typed.
				else if (key == "steam_lobby_password") row.kind = Kind::Text;
				else if (IsOnOff(option.words) && !option.number) row.kind = Kind::Toggle;
				else if (option.number) {
					row.kind = Kind::Slider;
					row.low = option.minimum;
					row.high = option.maximum;
					// Settings with no top: a sensible one (a larger value set by hand widens the slider).
					if (key == "logs_kept") row.high = 100;
					else if (key == "menu_height") row.high = 2160;
					else if (key == "cpu_threads") row.high = (std::max)(2u, std::thread::hardware_concurrency());
					else if (row.high - row.low > 20000) row.high = row.low + 1000;
					for (const auto& word : option.words) {
						// More threads at the right end, the game's own at the left.
						(key == "cpu_threads" && word == "all" ? row.after : row.before).push_back({ word, WordLabel(key, word) });
					}
				}
				else {
					row.kind = Kind::Choice;
					row.choices = ChoicesFor(option);
				}
				row.option = std::move(option);
				rows.push_back(std::move(row));
			}
			AddModRows();
		}
		std::wstring NameText(const Row& row) { return (Changed(row) ? L"\u25CF " : L"") + NameOf(row.option.key); }
		// An edit box wants \r\n between lines.
		std::wstring EditText(const std::wstring& text) {
			std::wstring out;
			for (const wchar_t c : text) {
				if (c == L'\n') out += L"\r\n";
				else out += c;
			}
			return out;
		}
		HWND MakeText(HINSTANCE instance, const std::wstring& text, HFONT font, bool lines, std::size_t row, int part) {
			const DWORD style = WS_CHILD | ES_READONLY | (lines ? ES_MULTILINE : ES_AUTOHSCROLL);
			const HWND made = CreateWindowExW(0, L"EDIT", EditText(text).c_str(), style, 0, 0, 0, 0, rowsWindow, nullptr, instance, nullptr);
			SendMessageW(made, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
			SendMessageW(made, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
			textOwner[made] = { row, part };
			return made;
		}
		void MakeControls() {
			const HINSTANCE instance = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(rowsWindow, GWLP_HINSTANCE));
			for (std::size_t i = 0; i < rows.size(); ++i) {
				Row& row = rows[i];
				if (row.kind != Kind::Section) {
					row.shownName = NameOf(row.option.key);
					row.nameText = MakeText(instance, row.shownName, nameFont, false, i, 0);
					row.keyText = MakeText(instance, L"(" + Wide(row.option.key) + L")", keyFont, false, i, 1);
					if (!row.option.comment.empty()) row.descriptionText = MakeText(instance, Wide(row.option.comment), descriptionFont, true, i, 2);
				}
				const auto id = reinterpret_cast<HMENU>(static_cast<INT_PTR>(FirstControlId + static_cast<int>(i) * 2));
				const auto numberId = reinterpret_cast<HMENU>(static_cast<INT_PTR>(FirstControlId + static_cast<int>(i) * 2 + 1));
				const DWORD child = WS_CHILD | WS_VISIBLE | WS_TABSTOP;
				switch (row.kind) {
					case Kind::Section:
						continue;
					case Kind::Toggle:
					case Kind::Color:
						row.control = CreateWindowExW(0, L"BUTTON", L"", child | BS_OWNERDRAW, 0, 0, 0, 0, rowsWindow, id, instance, nullptr);
						break;
					case Kind::Choice:
						// Pick only: nothing typed.
						row.control = CreateWindowExW(0, L"COMBOBOX", L"", child | WS_VSCROLL | CBS_DROPDOWNLIST, 0, 0, 0, 0, rowsWindow, id, instance, nullptr);
						for (const auto& choice : row.choices) SendMessageW(row.control, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(choice.label.c_str()));
						SetWindowTheme(row.control, L"DarkMode_CFD", nullptr);
						// Its open list's scroll bar dark too, as the pages' are ([user, 2026-12-18]: it was white).
						if (COMBOBOXINFO info{ sizeof(info) }; GetComboBoxInfo(row.control, &info) && info.hwndList != nullptr) {
							SetWindowTheme(info.hwndList, L"DarkMode_Explorer", nullptr);
						}
						break;
					case Kind::Slider:
						row.control = CreateWindowExW(0, TRACKBAR_CLASSW, L"", child | TBS_HORZ | TBS_NOTICKS, 0, 0, 0, 0, rowsWindow, id, instance, nullptr);
						SetSliderRange(row);
						// The value, shown only (the slider sets it).
						row.number = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_CENTER | SS_CENTERIMAGE | SS_NOPREFIX, 0, 0, 0, 0, rowsWindow, numberId, instance, nullptr);
						SendMessageW(row.number, WM_SETFONT, reinterpret_cast<WPARAM>(controlFont), FALSE);
						break;
					case Kind::Text:
						row.control = CreateWindowExW(0, L"EDIT", L"", child | WS_BORDER | ES_AUTOHSCROLL | (row.digitsOnly ? ES_NUMBER : 0), 0, 0, 0, 0, rowsWindow, id, instance, nullptr);
						break;
				}
				SendMessageW(row.control, WM_SETFONT, reinterpret_cast<WPARAM>(controlFont), FALSE);
			}
		}

		// ---- Sizes and places.
		int ControlWidth() { return std::clamp(rowsWidth * 34 / 100, Scale(240), Scale(520)); }
		int ControlHeight() { return FontHeight(controlFont) + Scale(14); }
		int Margin() { return Scale(20); }
		RECT TextArea(const Row& row) {
			const int left = Margin();
			const int right = row.kind == Kind::Section ? rowsWidth - Margin() : rowsWidth - ControlWidth() - 2 * Margin();
			return { left, row.top - scroll, (std::max)(left + Scale(100), right), row.top - scroll + row.height };
		}
		// The legend at the top of the rows.
		const wchar_t* Legend() {
			return L"Change a setting, then Save. \"Save and apply\" also gives a running game the new settings: those marked "
				L"\"needs a restart\" take effect the next time the game starts, the others at once.";
		}
		// Measured by Measure (painting asks for it often).
		int legendHeight = 0;
		int MeasureLegend() {
			const HDC dc = GetDC(rowsWindow);
			const HGDIOBJ old = SelectObject(dc, descriptionFont);
			RECT box{ 0, 0, (std::max)(Scale(200), rowsWidth - 2 * Margin()), 0 };
			DrawTextW(dc, Legend(), -1, &box, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
			SelectObject(dc, old);
			ReleaseDC(rowsWindow, dc);
			return box.bottom + Scale(12);
		}
		void Measure() {
			const HDC dc = GetDC(rowsWindow);
			const int nameHeight = FontHeight(nameFont);
			const int controlHeight = ControlHeight();
			legendHeight = MeasureLegend();
			int y = Margin() + legendHeight;
			for (auto& row : rows) {
				if (row.hidden) {
					row.top = y;
					row.height = 0;
					continue;
				}
				if (row.kind == Kind::Section) {
					row.top = y + Scale(10);
					row.height = FontHeight(sectionFont) + Scale(14);
					y = row.top + row.height + Scale(4);
					continue;
				}
				row.top = y;
				const RECT area = TextArea(row);
				const auto width = [dc](HFONT font, const std::wstring& text) {
					const HGDIOBJ before = SelectObject(dc, font);
					RECT box{ 0, 0, 0, 0 };
					DrawTextW(dc, text.c_str(), -1, &box, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
					SelectObject(dc, before);
					return static_cast<int>(box.right);
				};
				// Room for the dot a change puts first, so the key does not move.
				row.nameWidth = width(nameFont, L"\u25CF " + NameOf(row.option.key)) + Scale(4);
				row.keyWidth = width(keyFont, L"(" + Wide(row.option.key) + L")") + Scale(4);
				RECT box{ 0, 0, area.right - area.left, 0 };
				const HGDIOBJ old = SelectObject(dc, descriptionFont);
				const auto description = EditText(Wide(row.option.comment));
				int descriptionHeight = 0;
				row.descriptionHeight = 0;
				if (!description.empty()) {
					// Wrapped as an edit box wraps.
					DrawTextW(dc, description.c_str(), -1, &box, DT_CALCRECT | DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX);
					row.descriptionHeight = box.bottom + Scale(2);
					descriptionHeight = row.descriptionHeight + Scale(4);
				}
				SelectObject(dc, old);
				row.textHeight = nameHeight + Scale(4) + descriptionHeight;
				row.height = (std::max)(row.textHeight, controlHeight) + Scale(18);
				y += row.height;
			}
			contentHeight = y + Margin();
			ReleaseDC(rowsWindow, dc);
		}
		void UpdateScrollBar() {
			scroll = std::clamp(scroll, 0, (std::max)(0, contentHeight - rowsHeight));
			SCROLLINFO info{ sizeof(info), SIF_RANGE | SIF_PAGE | SIF_POS };
			info.nMin = 0;
			info.nMax = (std::max)(0, contentHeight - 1);
			info.nPage = static_cast<UINT>((std::max)(0, rowsHeight));
			info.nPos = scroll;
			SetScrollInfo(rowsWindow, SB_VERT, &info, TRUE);
		}
		// Every control put in its place for the scroll. scrolled: called at each scroll step (ScrollTo): only the controls
		// in sight (or going out of it) are moved, none redrawn by the move (the page is redrawn whole after it), and the
		// combo boxes' heights are left alone, as touching every control at each step made the scrolling choppy.
		void PlaceControls(bool scrolled = false) {
			const int controlWidth = ControlWidth(), controlHeight = ControlHeight();
			const int left = rowsWidth - controlWidth - Margin();
			HDWP positions = BeginDeferWindowPos(static_cast<int>(rows.size()) * 5);
			const auto place = [&](HWND control, int x, int y, int width, int height, bool seen) {
				if (scrolled) {
					const bool shown = (GetWindowLongW(control, GWL_STYLE) & WS_VISIBLE) != 0;
					// Out of sight and hidden: where it is does not matter until it comes into sight.
					if (!seen && !shown) return;
					if (seen && shown) {
						RECT now{};
						GetWindowRect(control, &now);
						MapWindowPoints(nullptr, rowsWindow, reinterpret_cast<POINT*>(&now), 2);
						// A combo box's window is its closed box; its height is not compared.
						if (now.left == x && now.top == y && now.right - now.left == width) return;
					}
				}
				const UINT show = SWP_NOZORDER | SWP_NOACTIVATE | (seen ? SWP_SHOWWINDOW : SWP_HIDEWINDOW) | (scrolled ? SWP_NOREDRAW | SWP_NOCOPYBITS : 0);
				positions = DeferWindowPos(positions, control, nullptr, x, y, width, height, show);
			};
			const int nameHeight = FontHeight(nameFont), keyHeight = FontHeight(keyFont);
			for (const auto& row : rows) {
				if (row.kind == Kind::Section || row.nameText == nullptr) continue;
				const RECT area = TextArea(row);
				const int top = area.top + (row.height - row.textHeight) / 2;
				const auto inSight = [&](int y, int height) { return !row.hidden && y + height > 0 && y < rowsHeight; };
				place(row.nameText, area.left, top, row.nameWidth, nameHeight, inSight(top, nameHeight));
				// The key on the name's baseline.
				const int keyTop = top + nameHeight - keyHeight - Scale(1);
				place(row.keyText, area.left + row.nameWidth + Scale(4), keyTop, row.keyWidth, keyHeight, inSight(keyTop, keyHeight));
				if (row.descriptionText) {
					const int descriptionTop = top + nameHeight + Scale(4);
					place(row.descriptionText, area.left, descriptionTop, area.right - area.left, row.descriptionHeight, inSight(descriptionTop, row.descriptionHeight));
				}
			}
			for (const auto& row : rows) {
				if (row.kind == Kind::Section || row.control == nullptr) continue;
				const int y = row.top - scroll + (row.height - controlHeight) / 2;
				// Out of sight: hidden (fewer windows to draw).
				const bool seen = !row.hidden && y + controlHeight > 0 && y < rowsHeight;
				switch (row.kind) {
					case Kind::Choice:
						// A combo box's height is its list's when open.
						place(row.control, left, y, controlWidth, controlHeight * 12, seen);
						break;
					case Kind::Slider: {
						const int numberWidth = (std::min)(Scale(190), controlWidth / 2);
						place(row.control, left, y, controlWidth - numberWidth - Scale(10), controlHeight, seen);
						place(row.number, left + controlWidth - numberWidth, y, numberWidth, controlHeight, seen);
						break;
					}
					default:
						place(row.control, left, y, controlWidth, controlHeight, seen);
						break;
				}
			}
			if (positions) EndDeferWindowPos(positions);
			if (scrolled) return;
			// A combo box's own height (its closed box) follows its font; set it to the rows' height (only when the page is
			// laid out, not at each scroll).
			for (const auto& row : rows) {
				if (row.kind == Kind::Choice) SendMessageW(row.control, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), controlHeight - Scale(8));
			}
		}
		// The page moved by the difference: the controls in sight are moved without drawing, then the page, text and
		// controls together, is drawn once (the rows window is WS_EX_COMPOSITED: off screen, shown in one go), so nothing
		// is seen half drawn. [user, 2026-12-18] Sliding the page with ScrollWindowEx left each control to paint itself
		// after, which flashed.
		void ScrollTo(int position) {
			const int old = scroll;
			scroll = position;
			UpdateScrollBar();
			if (scroll == old) return;
			PlaceControls(true);
			RedrawWindow(rowsWindow, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
		}

		// The rows and every control on them drawn again (the text boxes are controls: the rows' own invalidating does not
		// reach them).
		void RedrawRows() {
			if (rowsWindow) RedrawWindow(rowsWindow, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
		}
		// The names' text as the values stand (a dot first while changed).
		void RefreshNames() {
			for (auto& row : rows) {
				if (row.nameText == nullptr) continue;
				auto text = NameText(row);
				if (text == row.shownName) continue;
				row.shownName = std::move(text);
				SetWindowTextW(row.nameText, row.shownName.c_str());
			}
		}
		// The rows measured and placed again (a setting was hidden or shown).
		void Relayout() {
			RefreshNames();
			if (rowsWindow == nullptr || rowsWidth <= 0) return;
			Measure();
			UpdateScrollBar();
			PlaceControls();
			RedrawRows();
		}

		// ---- Status and buttons.
		std::size_t ChangeCount() {
			std::size_t count = 0;
			for (const auto& row : rows) count += Changed(row) ? 1 : 0;
			return count;
		}
		void HideTip() {
			if (tipWindow && IsWindowVisible(tipWindow)) ShowWindow(tipWindow, SW_HIDE);
		}
		void SetStatus(std::wstring text, COLORREF color) {
			status = std::move(text);
			statusColor = color;
			HideTip();
			RECT bar{};
			GetClientRect(page, &bar);
			bar.top = bar.bottom - barHeight;
			InvalidateRect(page, &bar, FALSE);
		}
		std::vector<std::string> ActiveClashes() {
			const auto value = [](std::string_view key) {
				for (const auto& row : rows) {
					if (row.kind != Kind::Section && row.mod < 0 && row.option.key == key) return StringUtils::ToLower(CurrentValue(row));
				}
				return std::string();
			};
			const Lookup lookup = value;
			std::vector<std::string> active;
			for (const auto& clash : Clashes) {
				if (clash.active(lookup)) active.emplace_back(clash.id);
			}
			return active;
		}
		void HideNotice() {
			if (noticeWindow && IsWindowVisible(noticeWindow)) ShowWindow(noticeWindow, SW_HIDE);
		}
		void PlaceNotice() {
			if (noticeWindow == nullptr || !IsWindowVisible(noticeWindow)) return;
			RECT client{};
			GetClientRect(page, &client);
			const int padding = Scale(20);
			const int width = (std::min)(static_cast<int>(client.right) - 2 * Scale(14), Scale(760));
			const HDC dc = GetDC(page);
			HGDIOBJ old = SelectObject(dc, nameFont);
			const int title = TextHeight(dc, L"Settings that clash", width - 2 * padding);
			SelectObject(dc, descriptionFont);
			const int body = TextHeight(dc, noticeText, width - 2 * padding);
			SelectObject(dc, old);
			ReleaseDC(page, dc);
			const int buttonHeight = Scale(44);
			const int height = padding + title + Scale(10) + body + Scale(16) + buttonHeight + padding;
			const int x = (static_cast<int>(client.right) - width) / 2;
			const int y = (std::max)(0, (static_cast<int>(client.bottom) - height) / 2);
			SetWindowPos(noticeWindow, HWND_TOP, x, y, width, height, SWP_NOACTIVATE);
			MoveWindow(noticeOk, width - padding - Scale(140), height - padding - buttonHeight, Scale(140), buttonHeight, TRUE);
			InvalidateRect(noticeWindow, nullptr, FALSE);
		}
		void ShowNotice(std::wstring text) {
			if (noticeWindow == nullptr) return;
			noticeText = std::move(text);
			ShowWindow(noticeWindow, SW_SHOW);
			PlaceNotice();
			SetFocus(noticeOk);
		}
		void ChangesNoticed() {
			if (filling) return;
			if (UpdateHidden()) Relayout();
			// A clash the change has just made: say which setting is used.
			const auto clashes = ActiveClashes();
			std::wstring news;
			for (const auto& clash : Clashes) {
				const std::string id(clash.id);
				if (std::ranges::contains(clashes, id) && !std::ranges::contains(knownClashes, id)) news += (news.empty() ? L"" : L"\n\n") + std::wstring(clash.text);
			}
			knownClashes = clashes;
			if (!news.empty()) ShowNotice(std::move(news));
			const std::size_t count = ChangeCount();
			if (count == 0) SetStatus(L"No changes.", DescriptionColor);
			else SetStatus(std::to_wstring(count) + (count == 1 ? L" change" : L" changes") + L" not saved yet.", ChangedColor);
			RefreshNames();
			RedrawRows();
		}
		std::wstring Joined(const std::vector<std::string>& keys) {
			std::wstring text;
			for (const auto& key : keys) text += (text.empty() ? L"" : L", ") + NameOf(key);
			return text;
		}

		// Drawing off screen: what is drawn on dc (in the same places as on target) reaches the screen in one copy when it
		// goes, so nothing is seen half drawn (the page flashed as a value changed: its background, then its text).
		struct OffScreen {
			HDC target;
			RECT area;
			HDC dc = nullptr;
			HBITMAP bitmap = nullptr;
			HGDIOBJ old = nullptr;
			OffScreen(HDC to, const RECT& part) : target(to), area(part) {
				dc = CreateCompatibleDC(target);
				bitmap = CreateCompatibleBitmap(target, (std::max)(1L, area.right - area.left), (std::max)(1L, area.bottom - area.top));
				old = SelectObject(dc, bitmap);
				SetViewportOrgEx(dc, -area.left, -area.top, nullptr);
			}
			~OffScreen() {
				BitBlt(target, area.left, area.top, area.right - area.left, area.bottom - area.top, dc, area.left, area.top, SRCCOPY);
				SelectObject(dc, old);
				DeleteObject(bitmap);
				DeleteDC(dc);
			}
		};

		// ---- Painting the rows' text (the controls draw themselves).
		void PaintRows(HWND window) {
			PAINTSTRUCT paint{};
			const HDC target = BeginPaint(window, &paint);
			// In a block, so the copy is made before EndPaint.
			{
			OffScreen buffer(target, paint.rcPaint);
			const HDC dc = buffer.dc;
			RECT client{};
			GetClientRect(window, &client);
			FillRect(dc, &paint.rcPaint, backgroundBrush);
			SetBkMode(dc, TRANSPARENT);
			// The legend.
			{
				SelectObject(dc, descriptionFont);
				SetTextColor(dc, DescriptionColor);
				RECT legend{ Margin(), Margin() - scroll, rowsWidth - Margin(), Margin() - scroll + legendHeight };
				DrawTextW(dc, Legend(), -1, &legend, DT_WORDBREAK | DT_NOPREFIX);
			}
			const int nameHeight = FontHeight(nameFont);
			for (std::size_t index = 0; index < rows.size(); ++index) {
				const Row& row = rows[index];
				if (row.hidden) continue;
				const RECT area = TextArea(row);
				if (area.bottom < paint.rcPaint.top || area.top > paint.rcPaint.bottom) continue;
				if (static_cast<std::ptrdiff_t>(index) == found) {
					RECT band{ 0, area.top, rowsWidth, area.bottom };
					FillRect(dc, &band, foundBrush);
					RECT stripe{ 0, area.top, Scale(6), area.bottom };
					const HBRUSH stripeBrush = CreateSolidBrush(FoundStripe);
					FillRect(dc, &stripe, stripeBrush);
					DeleteObject(stripeBrush);
				}
				if (row.kind == Kind::Section) {
					SelectObject(dc, sectionFont);
					SetTextColor(dc, SectionColor);
					RECT title = area;
					DrawTextW(dc, row.section.c_str(), -1, &title, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
					RECT line{ area.left, area.bottom - Scale(4), area.right, area.bottom };
					const HBRUSH lineBrush = CreateSolidBrush(RGB(90, 80, 60));
					FillRect(dc, &line, lineBrush);
					DeleteObject(lineBrush);
					continue;
				}
				// The name, key and description are text boxes of their own; after them, the notice.
				const int top = area.top + (row.height - row.textHeight) / 2;
				const int x = area.left + row.nameWidth + Scale(4) + row.keyWidth + Scale(10);
				SelectObject(dc, keyFont);
				const wchar_t* notice = row.invalid ? L"not a value it can take" : row.option.live ? nullptr : L"needs a restart";
				if (notice != nullptr && x < area.right) {
					SetTextColor(dc, row.invalid ? InvalidColor : RestartColor);
					RECT noticeBox{ x, top, area.right, top + nameHeight - Scale(1) };
					DrawTextW(dc, notice, -1, &noticeBox, DT_SINGLELINE | DT_BOTTOM | DT_NOPREFIX | DT_END_ELLIPSIS);
				}
			}
			}
			EndPaint(window, &paint);
		}
		// A check box drawn large: a box with a tick, and text beside it, on background.
		void DrawCheck(const DRAWITEMSTRUCT& item, bool on, const wchar_t* text, HBRUSH background);
		void DrawToggle(const DRAWITEMSTRUCT& item, const Row& row) {
			const bool isFound = found >= 0 && &rows[static_cast<std::size_t>(found)] == &row;
			DrawCheck(item, row.on, row.on ? L"On" : L"Off", isFound ? foundBrush : backgroundBrush);
		}
		void DrawCheck(const DRAWITEMSTRUCT& item, bool on, const wchar_t* label, HBRUSH background) {
			const HDC dc = item.hDC;
			RECT area = item.rcItem;
			FillRect(dc, &area, background);
			const int side = area.bottom - area.top - Scale(4);
			RECT box{ area.left + Scale(2), area.top + Scale(2), area.left + Scale(2) + side, area.top + Scale(2) + side };
			const HBRUSH fill = CreateSolidBrush(on ? ToggleOn : ToggleOff);
			FillRect(dc, &box, fill);
			DeleteObject(fill);
			const bool focused = (item.itemState & ODS_FOCUS) != 0;
			const HPEN border = CreatePen(PS_SOLID, Scale(2), focused ? RGB(200, 200, 200) : RGB(120, 120, 120));
			const HGDIOBJ oldPen = SelectObject(dc, border);
			const HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
			Rectangle(dc, box.left, box.top, box.right, box.bottom);
			if (on) {
				const HPEN tick = CreatePen(PS_SOLID, (std::max)(2, side / 7), RGB(255, 255, 255));
				SelectObject(dc, tick);
				const POINT points[3] = {
					{ box.left + side * 22 / 100, box.top + side * 52 / 100 },
					{ box.left + side * 42 / 100, box.top + side * 72 / 100 },
					{ box.left + side * 78 / 100, box.top + side * 30 / 100 },
				};
				Polyline(dc, points, 3);
				SelectObject(dc, border);
				DeleteObject(tick);
			}
			SelectObject(dc, oldBrush);
			SelectObject(dc, oldPen);
			DeleteObject(border);
			SetBkMode(dc, TRANSPARENT);
			SetTextColor(dc, NameColor);
			const HGDIOBJ oldFont = SelectObject(dc, controlFont);
			RECT text{ box.right + Scale(12), area.top, area.right, area.bottom };
			DrawTextW(dc, label, -1, &text, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
			SelectObject(dc, oldFont);
		}

		// A color: its swatch (the game's own grey with a question mark) and its name, with an arrow for the menu a click opens.
		COLORREF ColorOf(const std::string& value, bool& known) {
			known = true;
			unsigned red = 0, green = 0, blue = 0;
			if (value.size() == 6 && std::sscanf(value.c_str(), "%2x%2x%2x", &red, &green, &blue) == 3) return RGB(red, green, blue);
			known = false;
			return RGB(90, 90, 90);
		}
		std::wstring ColorName(const std::string& value) {
			const auto lower = StringUtils::ToLower(value);
			if (lower == "game") return L"The game's own";
			return L"#" + Upper(value);
		}
		void DrawColor(const DRAWITEMSTRUCT& item, const Row& row) {
			const HDC dc = item.hDC;
			RECT area = item.rcItem;
			const HBRUSH back = CreateSolidBrush(InputBackground);
			FillRect(dc, &area, back);
			DeleteObject(back);
			const int side = area.bottom - area.top - Scale(10);
			RECT swatch{ area.left + Scale(5), area.top + Scale(5), area.left + Scale(5) + side * 2, area.top + Scale(5) + side };
			bool known = false;
			const HBRUSH brush = CreateSolidBrush(ColorOf(row.color, known));
			FillRect(dc, &swatch, brush);
			DeleteObject(brush);
			if (!known) {
				SetBkMode(dc, TRANSPARENT);
				SetTextColor(dc, RGB(220, 220, 220));
				const HGDIOBJ old = SelectObject(dc, controlFont);
				DrawTextW(dc, L"?", -1, &swatch, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
				SelectObject(dc, old);
			}
			FrameRect(dc, &swatch, static_cast<HBRUSH>(GetStockObject(GRAY_BRUSH)));
			SetBkMode(dc, TRANSPARENT);
			SetTextColor(dc, (item.itemState & ODS_FOCUS) ? RGB(255, 255, 255) : InputText);
			const HGDIOBJ old = SelectObject(dc, controlFont);
			RECT text{ swatch.right + Scale(12), area.top, area.right - Scale(30), area.bottom };
			const auto name = ColorName(row.color);
			DrawTextW(dc, name.c_str(), -1, &text, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
			RECT arrow{ area.right - Scale(30), area.top, area.right - Scale(6), area.bottom };
			DrawTextW(dc, L"\u25BE", -1, &arrow, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
			SelectObject(dc, old);
			FrameRect(dc, &area, static_cast<HBRUSH>(GetStockObject(DKGRAY_BRUSH)));
		}
		// The color's menu: Windows' color picker or the game's own. True when the color changed. [user, 2026-12-18] Your
		// multiplayer color offered the ranks' rainbow, gold and dark red too; they are gone.
		bool PickColor(Row& row, HWND owner) {
			const HMENU menu = CreatePopupMenu();
			AppendMenuW(menu, MF_STRING, 1, L"Choose a color...");
			AppendMenuW(menu, MF_STRING, 2, L"The game's own");
			RECT place{};
			GetWindowRect(row.control, &place);
			const int picked = static_cast<int>(TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_NONOTIFY, place.left, place.bottom, 0, owner, nullptr));
			DestroyMenu(menu);
			std::string chosen;
			if (picked == 1) {
				static COLORREF custom[16]{};
				bool known = false;
				CHOOSECOLORW dialog{ sizeof(dialog) };
				dialog.hwndOwner = owner;
				dialog.rgbResult = ColorOf(row.color, known);
				dialog.lpCustColors = custom;
				dialog.Flags = CC_FULLOPEN | CC_RGBINIT;
				if (!ChooseColorW(&dialog)) return false;
				char hex[8];
				std::snprintf(hex, sizeof(hex), "%02X%02X%02X", GetRValue(dialog.rgbResult), GetGValue(dialog.rgbResult), GetBValue(dialog.rgbResult));
				chosen = hex;
			}
			else if (picked == 2) chosen = "game";
			else return false;
			if (chosen == row.color) return false;
			row.color = chosen;
			InvalidateRect(row.control, nullptr, FALSE);
			return true;
		}

		Row* RowOfControl(int id) {
			if (id < FirstControlId) return nullptr;
			const auto index = static_cast<std::size_t>((id - FirstControlId) / 2);
			return index < rows.size() ? &rows[index] : nullptr;
		}

		LRESULT CALLBACK RowsProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
			switch (message) {
				case WM_SIZE:
					rowsWidth = LOWORD(lParam);
					rowsHeight = HIWORD(lParam);
					Measure();
					UpdateScrollBar();
					PlaceControls();
					InvalidateRect(window, nullptr, TRUE);
					return 0;
				case WM_VSCROLL: {
					const int line = Scale(48);
					int position = scroll;
					switch (LOWORD(wParam)) {
						case SB_LINEUP: position -= line; break;
						case SB_LINEDOWN: position += line; break;
						case SB_PAGEUP: position -= rowsHeight - line; break;
						case SB_PAGEDOWN: position += rowsHeight - line; break;
						case SB_TOP: position = 0; break;
						case SB_BOTTOM: position = contentHeight; break;
						case SB_THUMBTRACK:
						case SB_THUMBPOSITION: {
							SCROLLINFO info{ sizeof(info), SIF_TRACKPOS };
							GetScrollInfo(window, SB_VERT, &info);
							position = info.nTrackPos;
							break;
						}
					}
					ScrollTo(position);
					return 0;
				}
				case WM_MOUSEWHEEL:
					ScrollTo(scroll - GET_WHEEL_DELTA_WPARAM(wParam) * Scale(64) / WHEEL_DELTA);
					return 0;
				case WM_LBUTTONDOWN:
					SetFocus(window);
					return 0;
				case WM_PAINT:
					PaintRows(window);
					return 0;
				case WM_ERASEBKGND:
					return 1;
				case WM_DRAWITEM: {
					// Drawn off screen too, so a check box or color does not flash as it changes.
					DRAWITEMSTRUCT item = *reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
					const Row* found = RowOfControl(static_cast<int>(item.CtlID));
					if (found == nullptr || (found->kind != Kind::Toggle && found->kind != Kind::Color)) break;
					OffScreen buffer(item.hDC, item.rcItem);
					item.hDC = buffer.dc;
					if (const Row* row = found; row->kind == Kind::Toggle) {
						DrawToggle(item, *row);
						return TRUE;
					}
					else if (row && row->kind == Kind::Color) {
						DrawColor(item, *row);
						return TRUE;
					}
					break;
				}
				case WM_COMMAND: {
					Row* row = RowOfControl(LOWORD(wParam));
					if (row == nullptr) break;
					const int code = HIWORD(wParam);
					switch (row->kind) {
						case Kind::Toggle:
							if (code != BN_CLICKED) return 0;
							row->on = !row->on;
							InvalidateRect(row->control, nullptr, FALSE);
							break;
						case Kind::Color:
							if (code != BN_CLICKED || !PickColor(*row, window)) return 0;
							break;
						case Kind::Choice:
							// Closed: the focus goes back to the page, so the list does not stay highlighted.
							if (code == CBN_CLOSEUP) {
								SetFocus(window);
								return 0;
							}
							if (code != CBN_SELCHANGE) return 0;
							break;
						case Kind::Text:
							if (code != EN_CHANGE) return 0;
							break;
						default:
							return 0;
					}
					row->invalid = false;
					ChangesNoticed();
					return 0;
				}
				case WM_HSCROLL: {
					const auto control = reinterpret_cast<HWND>(lParam);
					for (auto& row : rows) {
						if (row.kind != Kind::Slider || row.control != control) continue;
						ShowSliderValue(row);
						row.invalid = false;
						ChangesNoticed();
					}
					return 0;
				}
				case WM_CTLCOLOREDIT:
				case WM_CTLCOLORLISTBOX: {
					const HDC dc = reinterpret_cast<HDC>(wParam);
					SetTextColor(dc, InputText);
					SetBkColor(dc, InputBackground);
					return reinterpret_cast<LRESULT>(inputBrush);
				}
				case WM_CTLCOLORSTATIC:
				case WM_CTLCOLORBTN: {
					// The text boxes (read-only edits ask here), the sliders' and values' backgrounds: the page's, or the
					// found row's green.
					const HDC dc = reinterpret_cast<HDC>(wParam);
					const auto control = reinterpret_cast<HWND>(lParam);
					std::ptrdiff_t index = -1;
					COLORREF text = NameColor;
					if (const auto owner = textOwner.find(control); owner != textOwner.end()) {
						index = static_cast<std::ptrdiff_t>(owner->second.first);
						const Row& row = rows[owner->second.first];
						const bool isFound = index == found;
						switch (owner->second.second) {
							case 0: text = row.invalid ? InvalidColor : Changed(row) ? ChangedColor : isFound ? FoundText : NameColor; break;
							case 1: text = KeyColor; break;
							default: text = DescriptionColor; break;
						}
					}
					else if (const Row* row = RowOfControl(GetDlgCtrlID(control))) index = row - rows.data();
					const bool isFound = index >= 0 && index == found;
					SetTextColor(dc, text);
					SetBkColor(dc, isFound ? FoundBackground : Background);
					return reinterpret_cast<LRESULT>(isFound ? foundBrush : backgroundBrush);
				}
			}
			return DefWindowProcW(window, message, wParam, lParam);
		}

		// "Reset to defaults": after a warning, every setting on the page (all of config.yml but the launcher's own) is written
		// back to its default and saved.
		void ResetToDefaults(HWND owner) {
			if (MessageBoxW(owner, L"Are you sure? Every setting goes back to its default value: graphics, keys, keeper colors, "
				L"multiplayer, everything in config.yml. Your own settings are lost; this cannot be undone.",
				L"Reset all settings to their defaults", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) {
				return;
			}
			std::vector<std::pair<std::string, std::string>> defaults;
			for (const auto& option : Config::Options()) {
				if (std::ranges::contains(HiddenKeys, std::string_view(option.key))) continue;
				defaults.emplace_back(option.key, Config::Quoted(option.defaultValue));
			}
			if (!Config::SetStrings(defaults)) {
				SetStatus(L"config.yml could not be written (is it open somewhere, or read-only?). Nothing was reset.", InvalidColor);
				return;
			}
			LoadValues();
			SetStatus(L"Every setting is back to its default and saved. Restart the game to use them all.", RGB(120, 210, 140));
		}
		// "Restart the game": the game is closed and started again by the launcher, so the settings that need a restart are
		// used. Changes not saved yet are offered to be saved first.
		void RestartTheGame(HWND owner) {
			if (restartGame == nullptr) return;
			if (SettingsPage::HasChanges()) {
				const int answer = MessageBoxW(owner, L"Some settings are changed but not saved. Save them before restarting?",
					L"Restart the game", MB_YESNOCANCEL | MB_ICONQUESTION);
				if (answer == IDCANCEL) return;
				if (answer == IDYES && !SettingsPage::Save(false)) return;
			}
			const bool running = isGameRunning && isGameRunning();
			if (running && MessageBoxW(owner, L"Restart the game now? It closes straight away, so anything not saved in the game is lost, "
				L"and starts again with the settings in config.yml.", L"Restart the game", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) {
				return;
			}
			restartGame();
			SetStatus(running ? L"Restarting the game..." : L"Starting the game...", DescriptionColor);
		}

		int TextHeight(HDC dc, const std::wstring& text, int width) {
			RECT box{ 0, 0, width, 0 };
			DrawTextW(dc, text.c_str(), -1, &box, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
			return box.bottom;
		}
		// The status as it fits the bar: whole, or cut at a word with "..." at its end (cut set).
		std::wstring FittedStatus(HDC dc, int width, int height, bool& cut) {
			cut = false;
			if (width <= 0 || TextHeight(dc, status, width) <= height) return status;
			cut = true;
			std::vector<std::size_t> ends;
			for (std::size_t i = 1; i < status.size(); ++i) {
				if (status[i] == L' ' && status[i - 1] != L' ') ends.push_back(i);
			}
			// The most words that fit, found by halving.
			std::size_t low = 0, high = ends.size();
			while (low < high) {
				const std::size_t middle = (low + high + 1) / 2;
				if (TextHeight(dc, status.substr(0, ends[middle - 1]) + L"...", width) <= height) low = middle;
				else high = middle - 1;
			}
			return low == 0 ? L"..." : status.substr(0, ends[low - 1]) + L"...";
		}
		// The whole status in a box over the page, above the bar.
		void ShowTip() {
			if (tipWindow == nullptr || IsWindowVisible(tipWindow)) return;
			RECT client{};
			GetClientRect(page, &client);
			const int padding = Scale(12);
			const int width = (std::min)(static_cast<int>(client.right) - 2 * Scale(14), (std::max)(Scale(560), static_cast<int>(statusBox.right - statusBox.left) + 2 * padding));
			const HDC dc = GetDC(page);
			const HGDIOBJ old = SelectObject(dc, descriptionFont);
			const int height = TextHeight(dc, status, width - 2 * padding) + 2 * padding;
			SelectObject(dc, old);
			ReleaseDC(page, dc);
			const int x = std::clamp(static_cast<int>(statusBox.left) - padding, static_cast<int>(Scale(14)), (std::max)(Scale(14), static_cast<int>(client.right) - Scale(14) - width));
			const int y = (std::max)(0, static_cast<int>(client.bottom) - barHeight - Scale(6) - height);
			SetWindowPos(tipWindow, HWND_TOP, x, y, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
			InvalidateRect(tipWindow, nullptr, FALSE);
		}
		LRESULT CALLBACK TipProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
			switch (message) {
				case WM_NCHITTEST:
					// The mouse goes through it, so it never takes the hover from the bar.
					return HTTRANSPARENT;
				case WM_ERASEBKGND:
					return 1;
				case WM_PAINT: {
					PAINTSTRUCT paint{};
					const HDC target = BeginPaint(window, &paint);
					RECT client{};
					GetClientRect(window, &client);
					{
						OffScreen buffer(target, client);
						const HDC dc = buffer.dc;
						const HBRUSH back = CreateSolidBrush(RGB(44, 44, 44));
						FillRect(dc, &client, back);
						DeleteObject(back);
						const HBRUSH edge = CreateSolidBrush(RGB(120, 120, 120));
						FrameRect(dc, &client, edge);
						DeleteObject(edge);
						SetBkMode(dc, TRANSPARENT);
						SetTextColor(dc, statusColor);
						const HGDIOBJ old = SelectObject(dc, descriptionFont);
						const int padding = Scale(12);
						RECT text{ padding, padding, client.right - padding, client.bottom - padding };
						DrawTextW(dc, status.c_str(), -1, &text, DT_WORDBREAK | DT_NOPREFIX);
						SelectObject(dc, old);
					}
					EndPaint(window, &paint);
					return 0;
				}
			}
			return DefWindowProcW(window, message, wParam, lParam);
		}

		LRESULT CALLBACK NoticeProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
			switch (message) {
				case WM_ERASEBKGND:
					return 1;
				case WM_PAINT: {
					PAINTSTRUCT paint{};
					const HDC target = BeginPaint(window, &paint);
					RECT client{};
					GetClientRect(window, &client);
					{
						OffScreen buffer(target, client);
						const HDC dc = buffer.dc;
						const HBRUSH back = CreateSolidBrush(RGB(40, 36, 30));
						FillRect(dc, &client, back);
						DeleteObject(back);
						const HBRUSH edge = CreateSolidBrush(RestartColor);
						for (int i = 0; i < Scale(2); ++i) {
							RECT frame{ client.left + i, client.top + i, client.right - i, client.bottom - i };
							FrameRect(dc, &frame, edge);
						}
						DeleteObject(edge);
						SetBkMode(dc, TRANSPARENT);
						const int padding = Scale(20);
						RECT text{ padding, padding, client.right - padding, client.bottom - padding };
						HGDIOBJ old = SelectObject(dc, nameFont);
						SetTextColor(dc, RestartColor);
						const int title = TextHeight(dc, L"Settings that clash", text.right - text.left);
						DrawTextW(dc, L"Settings that clash", -1, &text, DT_WORDBREAK | DT_NOPREFIX);
						text.top += title + Scale(10);
						SelectObject(dc, descriptionFont);
						SetTextColor(dc, RGB(225, 225, 225));
						DrawTextW(dc, noticeText.c_str(), -1, &text, DT_WORDBREAK | DT_NOPREFIX);
						SelectObject(dc, old);
					}
					EndPaint(window, &paint);
					return 0;
				}
				case WM_COMMAND:
					if (LOWORD(wParam) == NoticeOkId && HIWORD(wParam) == BN_CLICKED) {
						HideNotice();
						SetFocus(rowsWindow);
						return 0;
					}
					break;
			}
			return DefWindowProcW(window, message, wParam, lParam);
		}

		// ---- Searching.
		std::wstring LowerWide(std::wstring text) {
			for (auto& c : text) c = static_cast<wchar_t>(towlower(c));
			return text;
		}
		// Whether a row is what the search asks for (the text in lower case).
		bool Matches(const Row& row, const std::wstring& query) {
			if (searchCategories) return row.kind == Kind::Section && LowerWide(row.section).find(query) != std::wstring::npos;
			if (row.kind == Kind::Section) return false;
			return LowerWide(NameOf(row.option.key)).find(query) != std::wstring::npos || LowerWide(Wide(row.option.key)).find(query) != std::wstring::npos;
		}
		void InvalidateSearchBar() {
			RECT bar{};
			GetClientRect(page, &bar);
			bar.bottom = searchBarHeight;
			InvalidateRect(page, &bar, FALSE);
		}
		// The search run again on what is typed: next goes on to the next match (Enter) instead of the first.
		void Search(bool next) {
			const std::wstring query = LowerWide(searchBox ? WindowText(searchBox) : std::wstring());
			const auto first = query.find_first_not_of(L' ');
			const std::wstring trimmed = first == std::wstring::npos ? L"" : query.substr(first, query.find_last_not_of(L' ') - first + 1);
			const std::ptrdiff_t before = found;
			matches.clear();
			if (trimmed.empty()) {
				found = -1;
				searchResult.clear();
			}
			else {
				for (std::size_t i = 0; i < rows.size(); ++i) {
					if (!rows[i].hidden && Matches(rows[i], trimmed)) matches.push_back(i);
				}
				if (matches.empty()) {
					found = -1;
					searchResult = searchCategories ? L"No category has that in its name." : L"No setting has that in its name.";
					searchResultColor = InvalidColor;
					// One that is there but hidden: say what shows it.
					if (!searchCategories) {
						for (const auto& row : rows) {
							if (!row.hidden || !Matches(row, trimmed)) continue;
							for (const auto& link : Parents) {
								if (link.key != row.option.key) continue;
								searchResult = NameOf(row.option.key) + L" is hidden until " + NameOf(std::string(link.parent)) + L" is set to use it.";
								searchResultColor = RestartColor;
								break;
							}
							break;
						}
					}
				}
				else {
					matchAt = next && before >= 0 ? (matchAt + 1) % matches.size() : 0;
					found = static_cast<std::ptrdiff_t>(matches[matchAt]);
					searchResult = std::to_wstring(matchAt + 1) + L" of " + std::to_wstring(matches.size()) + (matches.size() > 1 ? L" (Enter: next)" : L"");
					searchResultColor = FoundText;
					ScrollTo(rows[static_cast<std::size_t>(found)].top - Scale(12));
				}
			}
			InvalidateSearchBar();
			if (found != before || next) RedrawRows();
		}
		// The search box: Enter goes to the next match, Escape empties it (neither beeps).
		LRESULT CALLBACK SearchBoxProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR) {
			if (message == WM_KEYDOWN && wParam == VK_RETURN) {
				Search(true);
				return 0;
			}
			if (message == WM_KEYDOWN && wParam == VK_ESCAPE) {
				SetWindowTextW(window, L"");
				return 0;
			}
			if (message == WM_CHAR && (wParam == L'\r' || wParam == 27)) return 0;
			return DefSubclassProc(window, message, wParam, lParam);
		}

		void LayoutPage() {
			RECT client{};
			GetClientRect(page, &client);
			const int margin = Scale(14);
			const int buttonHeight = FontHeight(buttonFont) + Scale(20);
			barHeight = buttonHeight + 2 * margin;
			const int width = client.right, height = client.bottom;
			// The search bar at the top: the box, then the check box, then what was found (painted).
			const int searchHeight = FontHeight(controlFont) + Scale(14);
			searchBarHeight = searchHeight + 2 * Scale(10);
			const int boxWidth = std::clamp(width * 35 / 100, Scale(260), Scale(560));
			MoveWindow(searchBox, margin, Scale(10), boxWidth, searchHeight, TRUE);
			MoveWindow(searchToggle, margin + boxWidth + Scale(16), Scale(10), Scale(300), searchHeight, TRUE);
			MoveWindow(rowsWindow, 0, searchBarHeight, width, (std::max)(Scale(80), height - barHeight - searchBarHeight), TRUE);
			const int applyWidth = Scale(300), saveWidth = Scale(140), undoWidth = Scale(200);
			int x = width - margin - applyWidth;
			const int y = height - barHeight + margin;
			MoveWindow(applyButton, x, y, applyWidth, buttonHeight, TRUE);
			x -= Scale(12) + saveWidth;
			MoveWindow(saveButton, x, y, saveWidth, buttonHeight, TRUE);
			x -= Scale(12) + undoWidth;
			MoveWindow(undoButton, x, y, undoWidth, buttonHeight, TRUE);
			// On the left: the two that change more than the page.
			const int defaultsWidth = Scale(230), restartWidth = Scale(230);
			MoveWindow(defaultsButton, margin, y, defaultsWidth, buttonHeight, TRUE);
			MoveWindow(restartButton, margin + defaultsWidth + Scale(12), y, restartWidth, buttonHeight, TRUE);
			InvalidateRect(page, nullptr, TRUE);
		}
		LRESULT CALLBACK PageProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
			switch (message) {
				case WM_SIZE:
					HideTip();
					LayoutPage();
					PlaceNotice();
					return 0;
				case WM_MOUSEMOVE: {
					if (!trackingMouse) {
						TRACKMOUSEEVENT track{ sizeof(track), TME_LEAVE, window, 0 };
						trackingMouse = TrackMouseEvent(&track) != FALSE;
					}
					const POINT point{ static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
					if (statusCut && PtInRect(&statusBox, point)) ShowTip();
					else HideTip();
					return 0;
				}
				case WM_MOUSELEAVE:
					trackingMouse = false;
					HideTip();
					return 0;
				case WM_ERASEBKGND:
					// The bar is painted whole below; the rest is covered by the rows.
					return 1;
				case WM_PAINT: {
					PAINTSTRUCT paint{};
					const HDC target = BeginPaint(window, &paint);
					RECT client{};
					GetClientRect(window, &client);
					RECT top{ 0, 0, client.right, searchBarHeight };
					{
						OffScreen buffer(target, top);
						const HDC dc = buffer.dc;
						FillRect(dc, &top, barBrush);
						RECT toggle{};
						GetWindowRect(searchToggle, &toggle);
						MapWindowPoints(nullptr, window, reinterpret_cast<POINT*>(&toggle), 2);
						RECT text{ toggle.right + Scale(16), 0, client.right - Scale(14), searchBarHeight };
						SetBkMode(dc, TRANSPARENT);
						SetTextColor(dc, searchResultColor);
						const HGDIOBJ old = SelectObject(dc, descriptionFont);
						DrawTextW(dc, searchResult.c_str(), -1, &text, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
						SelectObject(dc, old);
					}
					RECT bar{ 0, client.bottom - barHeight, client.right, client.bottom };
					{
					OffScreen buffer(target, bar);
					const HDC dc = buffer.dc;
					FillRect(dc, &bar, barBrush);
					RECT undo{};
					GetWindowRect(undoButton, &undo);
					MapWindowPoints(nullptr, window, reinterpret_cast<POINT*>(&undo), 2);
					RECT restart{};
					GetWindowRect(restartButton, &restart);
					MapWindowPoints(nullptr, window, reinterpret_cast<POINT*>(&restart), 2);
					RECT text{ restart.right + Scale(16), bar.top + Scale(6), undo.left - Scale(16), bar.bottom - Scale(6) };
					SetBkMode(dc, TRANSPARENT);
					SetTextColor(dc, statusColor);
					const HGDIOBJ old = SelectObject(dc, descriptionFont);
					const std::wstring shown = FittedStatus(dc, text.right - text.left, text.bottom - text.top, statusCut);
					// Centred in the bar.
					RECT measured{ 0, 0, text.right - text.left, 0 };
					DrawTextW(dc, shown.c_str(), -1, &measured, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
					if (measured.bottom < text.bottom - text.top) text.top += (text.bottom - text.top - measured.bottom) / 2;
					statusBox = { text.left, text.top, text.left + measured.right, text.top + measured.bottom };
					DrawTextW(dc, shown.c_str(), -1, &text, DT_WORDBREAK | DT_NOPREFIX);
					SelectObject(dc, old);
					}
					EndPaint(window, &paint);
					return 0;
				}
				case WM_CTLCOLOREDIT: {
					// The search box.
					const HDC dc = reinterpret_cast<HDC>(wParam);
					SetTextColor(dc, InputText);
					SetBkColor(dc, InputBackground);
					return reinterpret_cast<LRESULT>(inputBrush);
				}
				case WM_DRAWITEM: {
					DRAWITEMSTRUCT item = *reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
					if (item.CtlID != SearchToggleId) break;
					OffScreen buffer(item.hDC, item.rcItem);
					item.hDC = buffer.dc;
					DrawCheck(item, searchCategories, L"Search categories", barBrush);
					return TRUE;
				}
				case WM_COMMAND:
					if (LOWORD(wParam) == SearchBoxId && HIWORD(wParam) == EN_CHANGE) {
						Search(false);
						return 0;
					}
					if (LOWORD(wParam) == SearchToggleId && HIWORD(wParam) == BN_CLICKED) {
						searchCategories = !searchCategories;
						InvalidateRect(searchToggle, nullptr, FALSE);
						Search(false);
						return 0;
					}
					if (HIWORD(wParam) == BN_CLICKED) {
						if (LOWORD(wParam) == SaveId) SettingsPage::Save(false);
						else if (LOWORD(wParam) == ApplyId) SettingsPage::Save(true);
						else if (LOWORD(wParam) == DefaultsId) ResetToDefaults(window);
						else if (LOWORD(wParam) == RestartId) RestartTheGame(window);
						else if (LOWORD(wParam) == UndoId) {
							LoadValues();
							SetStatus(L"Every setting is back to what config.yml holds.", DescriptionColor);
						}
						return 0;
					}
					break;
			}
			return DefWindowProcW(window, message, wParam, lParam);
		}
	}

	bool SettingsPage::Create(HWND parent, int screenDpi, bool (*gameRunning)(), void (*restart)()) {
		dpi = screenDpi;
		isGameRunning = gameRunning;
		restartGame = restart;
		const HINSTANCE instance = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(parent, GWLP_HINSTANCE));
		INITCOMMONCONTROLSEX controls{ sizeof(controls), ICC_BAR_CLASSES | ICC_STANDARD_CLASSES };
		InitCommonControlsEx(&controls);
		backgroundBrush = CreateSolidBrush(Background);
		barBrush = CreateSolidBrush(BarBackground);
		inputBrush = CreateSolidBrush(InputBackground);
		foundBrush = CreateSolidBrush(FoundBackground);
		// Large type throughout.
		sectionFont = MakeFont(200, FW_BOLD);
		nameFont = MakeFont(150, FW_SEMIBOLD);
		keyFont = MakeFont(120, FW_NORMAL);
		descriptionFont = MakeFont(135, FW_NORMAL);
		controlFont = MakeFont(140, FW_NORMAL);
		buttonFont = MakeFont(140, FW_SEMIBOLD);
		WNDCLASSEXW pageClass{ sizeof(pageClass) };
		pageClass.lpfnWndProc = &PageProc;
		pageClass.hInstance = instance;
		pageClass.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
		pageClass.hbrBackground = barBrush;
		pageClass.lpszClassName = PageClass;
		WNDCLASSEXW rowsClass = pageClass;
		rowsClass.lpfnWndProc = &RowsProc;
		rowsClass.hbrBackground = backgroundBrush;
		rowsClass.lpszClassName = RowsClass;
		WNDCLASSEXW tipClass = pageClass;
		tipClass.lpfnWndProc = &TipProc;
		tipClass.hbrBackground = nullptr;
		tipClass.lpszClassName = TipClass;
		WNDCLASSEXW noticeClass = tipClass;
		noticeClass.lpfnWndProc = &NoticeProc;
		noticeClass.lpszClassName = NoticeClass;
		if (!RegisterClassExW(&pageClass) || !RegisterClassExW(&rowsClass) || !RegisterClassExW(&tipClass) || !RegisterClassExW(&noticeClass)) return false;
		page = CreateWindowExW(WS_EX_CONTROLPARENT, PageClass, L"", WS_CHILD | WS_CLIPCHILDREN, 0, 0, 0, 0, parent, nullptr, instance, nullptr);
		if (page == nullptr) return false;
		// WS_CLIPSIBLINGS: the rows never paint over the status box (tipWindow) shown above them.
		// WS_EX_COMPOSITED: the rows and every control on them painted together off screen and shown in one go.
		// [user, 2026-12-18] Scrolling flashed: each list, slider and value painted its own background, then itself.
		rowsWindow = CreateWindowExW(WS_EX_CONTROLPARENT | WS_EX_COMPOSITED, RowsClass, L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0, 0, 0, page, nullptr, instance, nullptr);
		SetWindowTheme(rowsWindow, L"DarkMode_Explorer", nullptr);
		const auto button = [&](const wchar_t* text, int id) {
			const HWND made = CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 0, 0, page,
				reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance, nullptr);
			SendMessageW(made, WM_SETFONT, reinterpret_cast<WPARAM>(buttonFont), FALSE);
			SetWindowTheme(made, L"DarkMode_Explorer", nullptr);
			return made;
		};
		undoButton = button(L"Undo changes", UndoId);
		saveButton = button(L"Save", SaveId);
		applyButton = button(L"Save and apply to the game", ApplyId);
		defaultsButton = button(L"Reset to defaults", DefaultsId);
		restartButton = button(L"Restart the game", RestartId);
		searchBox = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, 0, 0, 0, 0, page,
			reinterpret_cast<HMENU>(static_cast<INT_PTR>(SearchBoxId)), instance, nullptr);
		SendMessageW(searchBox, WM_SETFONT, reinterpret_cast<WPARAM>(controlFont), FALSE);
		SendMessageW(searchBox, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Search settings (Ctrl+F)"));
		SetWindowTheme(searchBox, L"DarkMode_CFD", nullptr);
		SetWindowSubclass(searchBox, &SearchBoxProc, 1, 0);
		searchToggle = CreateWindowExW(0, L"BUTTON", L"Search categories", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0, 0, page,
			reinterpret_cast<HMENU>(static_cast<INT_PTR>(SearchToggleId)), instance, nullptr);
		tipWindow = CreateWindowExW(0, TipClass, L"", WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 0, 0, page, nullptr, instance, nullptr);
		// Above the rows (they clip their siblings), hidden until a change makes a clash.
		noticeWindow = CreateWindowExW(WS_EX_CONTROLPARENT, NoticeClass, L"", WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN, 0, 0, 0, 0, page, nullptr, instance, nullptr);
		noticeOk = CreateWindowExW(0, L"BUTTON", L"OK", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 0, 0, 0, 0, noticeWindow,
			reinterpret_cast<HMENU>(static_cast<INT_PTR>(NoticeOkId)), instance, nullptr);
		SendMessageW(noticeOk, WM_SETFONT, reinterpret_cast<WPARAM>(buttonFont), FALSE);
		SetWindowTheme(noticeOk, L"DarkMode_Explorer", nullptr);
		MakeRows();
		MakeControls();
		LoadValues();
		status = L"No changes.";
		return true;
	}

	void SettingsPage::Place(int x, int y, int width, int height) {
		if (page) MoveWindow(page, x, y, width, height, TRUE);
	}

	void SettingsPage::Show(bool shown) {
		if (!page) return;
		if (shown && !IsWindowVisible(page) && !HasChanges()) LoadValues();
		if (!shown) {
			HideTip();
			HideNotice();
		}
		ShowWindow(page, shown ? SW_SHOW : SW_HIDE);
		if (shown) SetFocus(rowsWindow);
	}

	bool SettingsPage::HasChanges() { return ChangeCount() != 0; }

	bool SettingsPage::Save(bool apply) {
		std::vector<std::pair<std::string, std::string>> changes;
		// Mods' settings, a list for each mod's file.
		std::vector<std::vector<std::pair<std::string, std::string>>> modChanges(modFiles.size());
		std::vector<std::string> live, later, invalid;
		const Row* firstInvalid = nullptr;
		for (auto& row : rows) {
			if (!Changed(row)) continue;
			const std::string value = CurrentValue(row);
			const bool valid = row.mod >= 0 ? ModValueValid(row, value) : Config::IsValid(row.option.key, value);
			if (!valid) {
				row.invalid = true;
				invalid.push_back(row.option.key);
				if (firstInvalid == nullptr) firstInvalid = &row;
				continue;
			}
			(row.mod >= 0 ? modChanges[static_cast<std::size_t>(row.mod)] : changes).emplace_back(row.option.key, Config::Quoted(value));
			(row.option.live ? live : later).push_back(row.option.key);
		}
		RefreshNames();
		RedrawRows();
		if (!invalid.empty()) {
			SetStatus(L"Not saved: " + Joined(invalid) + (invalid.size() == 1 ? L" has a value it cannot take" : L" have values they cannot take")
				+ L" (shown in red). Nothing was saved.", InvalidColor);
			if (firstInvalid) ScrollTo(firstInvalid->top - Scale(20));
			return false;
		}
		std::size_t modChangeCount = 0;
		for (const auto& list : modChanges) modChangeCount += list.size();
		if (changes.empty() && modChangeCount == 0 && !apply) {
			SetStatus(L"Nothing to save.", DescriptionColor);
			return true;
		}
		if (!changes.empty() && !Config::SetStrings(changes)) {
			SetStatus(L"config.yml could not be written (is it open somewhere, or read-only?). Nothing was saved.", InvalidColor);
			return false;
		}
		for (std::size_t i = 0; i < modChanges.size(); ++i) {
			if (modChanges[i].empty()) continue;
			ConfigFile file;
			if (!file.Load(modFiles[i].path, {}, "") || !file.SetMany(modChanges[i])) {
				LoadValues();
				SetStatus(L"The " + modFiles[i].title.substr(5) + L" mod's config.yml could not be written (is it open somewhere, or read-only?). "
					+ (changes.empty() ? L"" : L"config.yml was saved."), InvalidColor);
				return false;
			}
		}
		const auto saved = changes.size() + modChangeCount;
		LoadValues();
		std::wstring text = saved == 0 ? L"Nothing new to save." : L"Saved " + std::to_wstring(saved) + (saved == 1 ? L" change." : L" changes.");
		if (apply) {
			const bool running = isGameRunning && isGameRunning();
			if (running && ConsoleServer::SendCommand(ConsolePipe::ReloadConfigCommand)) {
				text += L" The game is reading config.yml again";
				if (!live.empty()) text += L"; now: " + Joined(live);
				if (!later.empty()) text += L"; at the next start: " + Joined(later);
				text += L". Its console says what it did.";
			}
			else text += running ? L" The game is not taking commands yet; try again in a moment." : L" The game is not running; they take effect when it starts.";
		}
		else if (!later.empty()) text += L" At the next start: " + Joined(later) + L".";
		SetStatus(text, RGB(120, 210, 140));
		return true;
	}

	bool SettingsPage::OwnsWindow(HWND window) {
		return rowsWindow != nullptr && window != nullptr && IsWindowVisible(page) && (window == rowsWindow || IsChild(rowsWindow, window));
	}

	void SettingsPage::ScrollBy(int, int pixels) {
		if (pixels != 0) ScrollTo(scroll + pixels);
	}

	bool SettingsPage::PreTranslate(MSG& message) {
		if (rowsWindow == nullptr || !IsWindowVisible(page)) return false;
		// Ctrl+F: to the search box, its text selected.
		if (message.message == WM_KEYDOWN && message.wParam == 'F' && (GetKeyState(VK_CONTROL) & 0x8000) != 0 && searchBox) {
			SetFocus(searchBox);
			SendMessageW(searchBox, EM_SETSEL, 0, -1);
			return true;
		}
		if (message.message != WM_MOUSEWHEEL) return false;
		POINT point{ static_cast<short>(LOWORD(message.lParam)), static_cast<short>(HIWORD(message.lParam)) };
		const HWND under = WindowFromPoint(point);
		if (under != rowsWindow && !IsChild(rowsWindow, under)) return false;
		// An open list scrolls itself (it is not inside the rows).
		SendMessageW(rowsWindow, WM_MOUSEWHEEL, message.wParam, message.lParam);
		return true;
	}
}
