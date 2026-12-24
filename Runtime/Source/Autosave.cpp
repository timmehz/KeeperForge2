#include "Autosave.h"
#include "Config.h"
#include "CoopCampaign.h"
#include "FrameRate.h"
#include "GameAddresses.h"
#include "LevelEditor.h"
#include "Logger.h"
#include "Memory.h"
#include "StringUtils.h"
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;

// Ported from Flame: autosave (the timer, the file name, keeping the last few, refreshing the save list, and the two
// buttons in the options menu's Save window, patches/gui/game/esc_options/btn_autosave.cpp). Counting game turns instead
// of the clock is ours.
namespace KeeperForge2 {
	namespace {
		// 0 = off.
		std::uint32_t intervalMinutes = 0;
		std::size_t keepCount = 3;

		// The world the turns were counted in, the turn of the last save (or of the start of counting), and the turn seen
		// last frame (a jump means a saved game was loaded).
		const std::uint8_t* countedWorld = nullptr;
		std::uint32_t lastSaveTurn = 0;
		std::uint32_t lastSeenTurn = 0;
		bool counting = false;

		// The pattern the save list keeps a pointer to.
		constexpr char SavePattern[] = "*.sav";
		constexpr char AutosavePrefix[] = "autosave-";

		std::uint32_t ParseNumber(const std::string& text, std::uint32_t fallback) {
			std::uint32_t value = 0;
			const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
			return error == std::errc{} && end == text.data() + text.size() ? value : fallback;
		}

		std::uint8_t* World() { return Memory::Read<std::uint8_t*>(Game::Resolve(Game::Address::WorldPointer)); }
		bool GameRunning() {
			const auto playerInterface = Game::Resolve(Game::Address::PlayerInterface);
			return Memory::Read<void*>(playerInterface + Game::Offset::InterfaceSession) != nullptr;
		}
		bool SinglePlayer() {
			const auto mode = Memory::Read<std::int32_t>(Game::Resolve(Game::Address::PlayMode));
			return mode != Game::PlayModeMultiplayer && !CoopCampaign::InSession();
		}
		std::uint32_t GameTurn(std::uint8_t* world) {
			return reinterpret_cast<std::uint32_t(__fastcall*)(void*)>(Game::Resolve(Game::Address::WorldGameTurn))(world);
		}
		std::uint32_t TurnsPerSecond(const std::uint8_t* world) {
			const auto* session = *reinterpret_cast<std::uint8_t* const*>(world + Game::Offset::WorldSession);
			const std::uint32_t turns = session != nullptr ? *reinterpret_cast<const std::uint32_t*>(session + Game::Offset::SessionTurnsPerSecond) : 0;
			// The game's default when the session has none.
			return turns != 0 ? turns : 20;
		}

		std::string FileName() {
			// The name only: the date and time on this machine.
			const std::time_t now = std::time(nullptr);
			std::tm local{};
			localtime_s(&local, &now);
			char text[64]{};
			std::strftime(text, sizeof(text), "%Y%m%d-%H%M%S", &local);
			return std::string(AutosavePrefix) + text + ".SAV";
		}

		// Keeps the newest keepCount autosaves (by the time written) and removes the rest.
		void RemoveOldAutosaves(const fs::path& folder) {
			std::error_code error;
			std::vector<std::pair<fs::file_time_type, fs::path>> autosaves;
			for (const auto& entry : fs::directory_iterator(folder, fs::directory_options::skip_permission_denied, error)) {
				if (!entry.is_regular_file(error)) continue;
				const auto name = StringUtils::ToLower(entry.path().filename().string());
				if (!name.starts_with(AutosavePrefix) || !name.ends_with(".sav")) continue;
				autosaves.emplace_back(entry.last_write_time(error), entry.path());
			}
			if (autosaves.size() <= keepCount) return;
			std::ranges::sort(autosaves, [](const auto& a, const auto& b) { return a.first > b.first; });
			for (std::size_t i = keepCount; i < autosaves.size(); ++i) {
				if (fs::remove(autosaves[i].second, error)) Logger::Debug("Autosave: removed the old autosave " + autosaves[i].second.filename().string() + ".");
			}
		}

		// The in-game save and load windows keep a list of the saved games; it is filled again so the new one shows.
		void RefreshSaveList(const char* folder) {
			auto* list = reinterpret_cast<void*>(Game::Resolve(Game::Address::InGameSaveList));
			reinterpret_cast<void(__fastcall*)(void*, void*)>(Game::Resolve(Game::Address::FileListReset))(list, nullptr);
			reinterpret_cast<std::uint8_t(__fastcall*)(void*, void*, const char*, const char*, std::uint32_t)>(
				Game::Resolve(Game::Address::FileListCollect))(list, nullptr, folder, SavePattern, 1);
		}

		void SaveNow(std::uint8_t* world) {
			const auto* folderText = reinterpret_cast<const char*>(Game::Resolve(Game::Address::SavesFolder));
			const fs::path folder(folderText);
			std::error_code error;
			// As the game's own quicksave: the folder is made when it is missing.
			fs::create_directories(folder, error);
			const std::string path = (folder / FileName()).string();
			// The world's save to a file, thiscall (world, path) ret 4, 1 when written.
			const auto save = reinterpret_cast<std::int32_t(__fastcall*)(void*, void*, const char*)>(Game::Resolve(Game::Address::WorldSaveFile));
			if (save(world, nullptr, path.c_str()) == 0) {
				Logger::Warning("Autosave: the game could not write " + path + ".");
				return;
			}
			Logger::Info("Autosave: saved " + fs::path(path).filename().string() + ".");
			RemoveOldAutosaves(folder);
			RefreshSaveList(folderText);
		}

		void AfterPresent() {
			if (intervalMinutes == 0) {
				counting = false;
				return;
			}
			std::uint8_t* world = World();
			if (world == nullptr || !GameRunning() || !SinglePlayer() || LevelEditor::InSession()) {
				counting = false;
				return;
			}
			const std::uint32_t turn = GameTurn(world);
			const std::uint32_t perSecond = TurnsPerSecond(world);
			// A new level, another world, or a jump in turns (a saved game loaded): count from here.
			if (!counting || world != countedWorld || turn < lastSeenTurn || turn - lastSeenTurn > perSecond * 5) {
				counting = true;
				countedWorld = world;
				lastSaveTurn = turn;
				lastSeenTurn = turn;
				return;
			}
			lastSeenTurn = turn;
			const std::uint32_t interval = intervalMinutes * 60 * perSecond;
			if (turn - lastSaveTurn < interval) return;
			lastSaveTurn = turn;
			SaveNow(world);
		}

		// ---- The Save window's two buttons (Flame's): "autosave in N min" / "autosave disabled", and "keep last N
		// autosaves" (shown while autosave is on). Left click raises, right click lowers; each change goes into config.yml.
		template<typename T> T GameFunction(std::uintptr_t address) { return reinterpret_cast<T>(Game::Resolve(address)); }
		template<typename T> T Load(const std::uint8_t* at) { T value; std::memcpy(&value, at, sizeof(T)); return value; }
		template<typename T> void Store(std::uint8_t* at, T value) { std::memcpy(at, &value, sizeof(T)); }
		struct FontValue { std::uint8_t bytes[0x50]; };
		using BoxToScreenFn = std::int32_t*(__fastcall*)(void* manager, void* unused, std::int32_t* out, const std::int32_t* box);
		using CopyFontFn = void(__fastcall*)(void* to, void* unused, const void* from);
		using ConvertTextFn = void(__cdecl*)(const wchar_t* text, void* out, std::int32_t size);
		using ViewTextFn = void(__fastcall*)(std::uint8_t* playerInterface, void* unused, std::uint8_t* view, std::int32_t x, std::int32_t y, const void* text,
			const std::uint8_t* color, std::int32_t alignment, std::int32_t clear, FontValue font, std::int32_t upload);
		using ClickFn = void(__cdecl*)(std::int32_t, std::int32_t, void*);
		using RenderFn = std::int32_t(__cdecl*)(std::uint8_t* button, std::uint8_t* playerInterface);

		// Flame's steps: 1 to 5 one at a time, then by 5, up to 30 (a larger value from config.yml is kept until lowered).
		constexpr std::uint32_t MaxClickedInterval = 30;
		constexpr std::size_t MaxClickedKeep = 20;
		void SetInterval(std::uint32_t minutes) {
			if (minutes == intervalMinutes) return;
			intervalMinutes = minutes;
			Config::SetString("autosave", minutes == 0 ? std::string("off") : std::to_string(minutes));
			Logger::Info(minutes == 0 ? std::string("Autosave: off (Save window).") : "Autosave: every " + std::to_string(minutes) + " min (Save window).");
		}
		void SetKeep(std::size_t keep) {
			if (keep == keepCount) return;
			keepCount = keep;
			Config::SetString("autosave_keep", std::to_string(keep));
			Logger::Info("Autosave: keeping the last " + std::to_string(keep) + " (Save window).");
		}
		void __cdecl IntervalLeftClick(std::int32_t, std::int32_t, void*) {
			const std::uint32_t now = intervalMinutes;
			if (now >= MaxClickedInterval) return;
			SetInterval((std::min)(MaxClickedInterval, now >= 5 ? now + 5 : now + 1));
		}
		void __cdecl IntervalRightClick(std::int32_t, std::int32_t, void*) {
			const std::uint32_t now = intervalMinutes;
			SetInterval(now > 5 ? now - 5 : now > 0 ? now - 1 : 0);
		}
		void __cdecl KeepLeftClick(std::int32_t, std::int32_t, void*) {
			if (intervalMinutes != 0 && keepCount < MaxClickedKeep) SetKeep(keepCount + 1);
		}
		void __cdecl KeepRightClick(std::int32_t, std::int32_t, void*) {
			if (intervalMinutes != 0 && keepCount > 1) SetKeep(keepCount - 1);
		}

		// As the options menu's own text buttons (0x428A30): the box in screen pixels, full brightness under the mouse, else
		// 200, into the menu's view.
		void DrawButtonText(std::uint8_t* button, std::uint8_t* playerInterface, const std::wstring& text) {
			if (Load<std::int32_t>(button + Game::Offset::ButtonShown) != 1) return;
			std::int32_t layout[4]{};
			std::memcpy(layout, button + Game::Offset::ButtonLayoutBox, sizeof(layout));
			std::int32_t box[4]{};
			const std::int32_t* screen = GameFunction<BoxToScreenFn>(Game::Address::GuiBoxToScreen)(playerInterface + Game::Offset::InterfaceGuiManager, nullptr, box, layout);
			const bool lit = Load<std::int32_t>(button + Game::Offset::ButtonHighlights) != 0 && Load<std::int32_t>(button + Game::Offset::ButtonMouseOver) != 0;
			const std::uint8_t brightness = lit ? 0xFF : 200;
			const std::uint8_t color[5] = { brightness, brightness, brightness, 0, 0 };
			alignas(4) std::uint8_t converted[0x100]{};
			GameFunction<ConvertTextFn>(Game::Address::ConvertText)(text.c_str(), converted, 0x40);
			FontValue font;
			GameFunction<CopyFontFn>(Game::Address::TextFontCopy)(&font, nullptr, reinterpret_cast<const void*>(Game::Resolve(Game::Address::OptionsButtonFont)));
			// Alignment 0x11 as the game's buttons; not cleared first, uploaded (Flame's arguments).
			GameFunction<ViewTextFn>(Game::Address::GuiViewText)(playerInterface, nullptr, playerInterface + Game::Offset::InterfaceMenuView, screen[0], screen[1], converted,
				color, 0x11, 0, font, 1);
		}
		std::int32_t __cdecl RenderInterval(std::uint8_t* button, std::uint8_t* playerInterface) {
			DrawButtonText(button, playerInterface, intervalMinutes == 0 ? std::wstring(L"autosave disabled") : L"autosave in " + std::to_wstring(intervalMinutes) + L" min");
			return 0;
		}
		std::int32_t __cdecl RenderKeep(std::uint8_t* button, std::uint8_t* playerInterface) {
			if (intervalMinutes != 0) DrawButtonText(button, playerInterface, L"keep last " + std::to_wstring(keepCount) + L" autosaves");
			return 0;
		}

		// The Save window's buttons, copied with ours added before the end entry.
		constexpr std::uint8_t SaveWindowId = 0x18;
		constexpr std::int32_t ButtonListEnd = -1;
		constexpr std::int32_t ContinueButtonId = 4;
		constexpr std::int32_t IntervalButtonId = 9200;
		constexpr std::int32_t KeepButtonId = 9201;
		std::vector<std::uint8_t> saveButtons;
		void MakeButton(std::uint8_t* entry, const std::uint8_t* model, std::int32_t id, std::int16_t x, ClickFn left, ClickFn right, RenderFn render) {
			std::memcpy(entry, model, Game::ButtonConfigSize);
			Store<std::int32_t>(entry + Game::Offset::ButtonConfigId, id);
			Store<std::uint32_t>(entry + Game::Offset::ButtonConfigClick, reinterpret_cast<std::uint32_t>(left));
			Store<std::uint32_t>(entry + Game::Offset::ButtonConfigRightClick, reinterpret_cast<std::uint32_t>(right));
			Store<std::int32_t>(entry + Game::Offset::ButtonConfigClickArgument, 0);
			Store<std::int32_t>(entry + Game::Offset::ButtonConfigClickArgument + 4, 0);
			// Flame's places: x 1280 and 1800, y 100, 400x72 (in the 2560x1280 window); the text box the same size at 0,0.
			const std::int16_t place[4] = { x, 100, 400, 72 };
			std::memcpy(entry + Game::Offset::ButtonConfigX, place, sizeof(place));
			const std::int16_t textBox[4] = { 0, 0, 400, 72 };
			std::memcpy(entry + Game::Offset::ButtonConfigX + 8, textBox, sizeof(textBox));
			Store<std::uint32_t>(entry + Game::Offset::ButtonConfigTick, 0);
			Store<std::uint32_t>(entry + Game::Offset::ButtonConfigRender, reinterpret_cast<std::uint32_t>(render));
			Store<std::int32_t>(entry + Game::Offset::ButtonConfigRender + 4, 0);
			Store<std::int32_t>(entry + Game::Offset::ButtonConfigTextId, 0);
			Store<std::int32_t>(entry + Game::Offset::ButtonConfigTextIndex, 0);
			// Flame's last two values (1, 21); Continue has 1, 23.
			Store<std::int32_t>(entry + 0x48, 1);
			Store<std::int32_t>(entry + 0x4C, 21);
		}
		void InstallSaveWindowButtons() {
			const auto window = Game::Resolve(Game::Address::SaveWindowConfig);
			const auto* buttons = reinterpret_cast<const std::uint8_t*>(Memory::Read<std::uint32_t>(window + Game::Offset::WindowConfigButtons));
			if (Memory::Read<std::uint8_t>(window) != SaveWindowId || buttons != reinterpret_cast<const std::uint8_t*>(Game::Resolve(Game::Address::SaveWindowButtons))) {
				Logger::Warning("Autosave: unexpected Save window, its autosave buttons are not added.");
				return;
			}
			std::size_t count = 0;
			const std::uint8_t* model = nullptr;
			for (; count < 64; ++count) {
				const auto* entry = buttons + count * Game::ButtonConfigSize;
				const auto id = Load<std::int32_t>(entry + Game::Offset::ButtonConfigId);
				if (id == ButtonListEnd) break;
				if (id == ContinueButtonId) model = entry;
			}
			if (count == 64 || model == nullptr) {
				Logger::Warning("Autosave: unexpected Save window buttons, its autosave buttons are not added.");
				return;
			}
			saveButtons.assign((count + 3) * Game::ButtonConfigSize, 0);
			std::memcpy(saveButtons.data(), buttons, count * Game::ButtonConfigSize);
			MakeButton(saveButtons.data() + count * Game::ButtonConfigSize, model, IntervalButtonId, 1280, &IntervalLeftClick, &IntervalRightClick, &RenderInterval);
			MakeButton(saveButtons.data() + (count + 1) * Game::ButtonConfigSize, model, KeepButtonId, 1800, &KeepLeftClick, &KeepRightClick, &RenderKeep);
			std::memcpy(saveButtons.data() + (count + 2) * Game::ButtonConfigSize, buttons + count * Game::ButtonConfigSize, Game::ButtonConfigSize);
			Memory::Write<std::uint32_t>(window + Game::Offset::WindowConfigButtons, reinterpret_cast<std::uint32_t>(saveButtons.data()));
			Logger::Debug("Autosave: the Save window has its autosave buttons (left click raises, right click lowers).");
		}
	}

	void Autosave::Reload() {
		const auto setting = StringUtils::ToLower(Config::GetString("autosave", "5"));
		keepCount = (std::max<std::size_t>)(1, ParseNumber(Config::GetString("autosave_keep", "3"), 3));
		if (setting == "off") intervalMinutes = 0;
		else {
			intervalMinutes = ParseNumber(setting, 5);
			if (intervalMinutes == 0) intervalMinutes = 5;
		}
	}

	void Autosave::Install() {
		Reload();
		if (!FrameRate::IsPresentHooked()) {
			Logger::Warning("Autosave: the frame hook is not in place, so the game is not autosaved.");
			return;
		}
		// Always in place, as the Save window's buttons can turn autosave on.
		FrameRate::AddAfterPresent(&AfterPresent);
		InstallSaveWindowButtons();
		if (intervalMinutes == 0) Logger::Info("Autosave: off.");
		else Logger::Info("Autosave: every " + std::to_string(intervalMinutes) + " min of play in single player, keeping the last "
			+ std::to_string(keepCount) + ".");
	}
}
