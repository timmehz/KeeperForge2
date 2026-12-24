#include "WorkerPanel.h"
#include "GameAddresses.h"
#include "HookManager.h"
#include "Logger.h"
#include "Memory.h"
#include "Paths.h"
#include "PictureFiles.h"
#include "ModPictures.h"
#include "Renderer.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include <Windows.h>

namespace KeeperForge2 {
	namespace {
		// The panel's pictures by the view it shows (panel + 0x124, 0 to 3): pictures 0x9E to 0xA1 of the panel's list, as the
		// tall picture's render 0x4177D0 picks them [verified in the assembly]. 0x9D, the button's own, is never shown that way.
		constexpr const char* Pictures[] = { "gui\\tabs\\t-cp-total", "gui\\tabs\\t-cp-jobs", "gui\\tabs\\t-cp-fights", "gui\\tabs\\t-cp-moods" };
		constexpr const char* ButtonPicture = "gui\\tabs\\t-cp-imp";
		constexpr std::uintptr_t PanelView = 0x124;
		// The panel's GUI manager (layout to screen pixels), as the generic render 0x4129E0 takes it (0x412A8C).
		constexpr std::uintptr_t PanelGuiManager = 0x10C6;

		// A line taken off a picture: its rows as parts of the picture's height, and its color (0xAARRGGBB).
		struct Line {
			float top = 0.0f;
			float bottom = 0.0f;
			std::uint32_t color = 0;
		};
		std::mutex mutex;
		std::unordered_map<std::string, std::vector<Line>> linesOf;
		// Where the panel last drew its tall picture (screen pixels: left, top, right, bottom), which, and when.
		std::array<std::int32_t, 4> shownBox{};
		std::string shownPicture;
		ULONGLONG shownAt = 0;
		constexpr ULONGLONG ShownForMs = 250;

		int Red(std::uint32_t c) { return static_cast<int>(c >> 16 & 0xFF); }
		int Green(std::uint32_t c) { return static_cast<int>(c >> 8 & 0xFF); }
		int Blue(std::uint32_t c) { return static_cast<int>(c & 0xFF); }
		int Difference(std::uint32_t a, std::uint32_t b) { return std::abs(Red(a) - Red(b)) + std::abs(Green(a) - Green(b)) + std::abs(Blue(a) - Blue(b)); }
		std::uint32_t Mix(std::uint32_t a, std::uint32_t b, float t) {
			const auto channel = [t](int x, int y) { return static_cast<std::uint32_t>(std::clamp(static_cast<int>(std::lround(x + (y - x) * t)), 0, 255)); };
			return 0xFF000000u | channel(Red(a), Red(b)) << 16 | channel(Green(a), Green(b)) << 8 | channel(Blue(a), Blue(b));
		}

		// A row is a line's when nearly all of it is one color (the line is painted over the Imp) and that is unlike the rows two
		// above and two below. Lines are looked for near a quarter, a half and three quarters of the height (four rows). The rows
		// are painted over with what is above and below them.
		// The picture as the game has it, kept in KeeperForge2\cache\pictures\seen to work out its lines from.
		void KeepSeen(const std::string& name, const std::vector<std::uint32_t>& pixels, std::uint32_t width, std::uint32_t height) {
			std::string base = name;
			if (const auto slash = base.find_last_of("\\/"); slash != std::string::npos) base = base.substr(slash + 1);
			std::error_code error;
			const auto folder = Paths::Root() / "cache" / "pictures" / "seen";
			std::filesystem::create_directories(folder, error);
			Render::WritePng((folder / (base + ".png")).wstring(), width, height, pixels);
		}
		bool CleanLines(const std::string& name, std::vector<std::uint32_t>& pixels, std::uint32_t width, std::uint32_t height) {
			KeepSeen(name, pixels, width, height);
			if (width < 8 || height < 32) return false;
			const auto at = [&](std::uint32_t x, std::uint32_t y) -> std::uint32_t& { return pixels[static_cast<std::size_t>(y) * width + x]; };
			std::vector<float> score(height, 0.0f);
			std::vector<std::uint32_t> median(height, 0);
			for (std::uint32_t y = 2; y + 2 < height; ++y) {
				std::vector<std::uint32_t> row(pixels.begin() + static_cast<std::ptrdiff_t>(y) * width, pixels.begin() + static_cast<std::ptrdiff_t>(y + 1) * width);
				std::vector<int> luminance(width);
				for (std::uint32_t x = 0; x < width; ++x) luminance[x] = Red(row[x]) * 3 + Green(row[x]) * 6 + Blue(row[x]);
				std::vector<std::uint32_t> order(width);
				for (std::uint32_t x = 0; x < width; ++x) order[x] = x;
				std::nth_element(order.begin(), order.begin() + width / 2, order.end(), [&](std::uint32_t a, std::uint32_t b) { return luminance[a] < luminance[b]; });
				median[y] = row[order[width / 2]];
				std::uint32_t same = 0, unlike = 0;
				for (std::uint32_t x = 0; x < width; ++x) {
					if (Difference(row[x], median[y]) <= 60) ++same;
					if (Difference(row[x], at(x, y - 2)) >= 60 && Difference(row[x], at(x, y + 2)) >= 60) ++unlike;
				}
				score[y] = (std::min)(static_cast<float>(same), static_cast<float>(unlike)) / static_cast<float>(width);
			}
			std::vector<std::pair<std::uint32_t, std::uint32_t>> found;
			for (int quarter = 1; quarter <= 3; ++quarter) {
				const auto middle = height * static_cast<std::uint32_t>(quarter) / 4;
				const auto reach = height / 10;
				std::uint32_t best = 0;
				for (std::uint32_t y = middle - reach; y <= middle + reach; ++y) if (y >= 2 && y + 2 < height && score[y] > score[best]) best = y;
				if (best == 0 || score[best] < 0.6f) {
					Logger::Warning("Worker panel: no line found near " + std::to_string(quarter) + "/4 of " + name + " (best row " + std::to_string(best) + ", "
						+ std::to_string(static_cast<int>(score[best] * 100.0f)) + "%); it keeps its lines.");
					return false;
				}
				std::uint32_t top = best, bottom = best;
				while (top > 2 && best - top < 3 && score[top - 1] >= 0.5f) --top;
				while (bottom + 3 < height && bottom - best < 3 && score[bottom + 1] >= 0.5f) ++bottom;
				found.emplace_back(top, bottom);
			}
			std::vector<Line> lines;
			for (const auto& [top, bottom] : found) {
				long long red = 0, green = 0, blue = 0;
				for (auto y = top; y <= bottom; ++y) { red += Red(median[y]); green += Green(median[y]); blue += Blue(median[y]); }
				const long long rows = bottom - top + 1;
				const auto color = 0xFF000000u | static_cast<std::uint32_t>(red / rows) << 16 | static_cast<std::uint32_t>(green / rows) << 8 | static_cast<std::uint32_t>(blue / rows);
				for (std::uint32_t x = 0; x < width; ++x) {
					const auto above = at(x, top - 1), below = at(x, bottom + 1);
					for (auto y = top; y <= bottom; ++y) at(x, y) = Mix(above, below, static_cast<float>(y - top + 1) / static_cast<float>(rows + 1));
				}
				lines.push_back({ static_cast<float>(top) / height, static_cast<float>(bottom + 1) / height, color });
			}
			std::string where;
			for (const auto& [top, bottom] : found) where += (where.empty() ? "" : ", ") + std::to_string(top) + "-" + std::to_string(bottom);
			Logger::Info("Worker panel: the lines of " + name + " (" + std::to_string(width) + " by " + std::to_string(height) + ", rows " + where
				+ ") are taken off and drawn over the panel.");
			std::scoped_lock lock(mutex);
			linesOf[name] = std::move(lines);
			return true;
		}

		using RenderFn = void(__cdecl*)(void* button, std::uint8_t* panel);
		RenderFn originalRender = nullptr;
		using ButtonRectFn = std::int32_t*(__fastcall*)(void* button, void* unused, std::int32_t* box);
		using BoxToScreenFn = std::int32_t*(__fastcall*)(void* manager, void* unused, std::int32_t* out, const std::int32_t* in);
		void __cdecl RenderDetour(void* button, std::uint8_t* panel) {
			originalRender(button, panel);
			if (button == nullptr || panel == nullptr) return;
			const auto view = Memory::Read<std::uint32_t>(reinterpret_cast<std::uintptr_t>(panel) + PanelView);
			if (view >= std::size(Pictures)) return;
			std::int32_t layout[4]{};
			std::int32_t screen[4]{};
			reinterpret_cast<ButtonRectFn>(Game::Resolve(Game::Address::GuiButtonRect))(button, nullptr, layout);
			reinterpret_cast<BoxToScreenFn>(Game::Resolve(Game::Address::GuiBoxToScreen))(panel + PanelGuiManager, nullptr, screen, layout);
			std::scoped_lock lock(mutex);
			shownBox = { screen[0], screen[1], screen[2], screen[3] };
			shownPicture = Pictures[view];
			shownAt = GetTickCount64();
		}

		std::size_t PanelLines(Renderer::OverlayRect* rects, std::size_t max) {
			std::scoped_lock lock(mutex);
			if (shownAt == 0 || GetTickCount64() - shownAt > ShownForMs) return 0;
			const auto found = linesOf.find(shownPicture);
			if (found == linesOf.end()) return 0;
			const float left = static_cast<float>(shownBox[0]), right = static_cast<float>(shownBox[2]);
			const float top = static_cast<float>(shownBox[1]), height = static_cast<float>(shownBox[3] - shownBox[1]);
			if (right <= left || height <= 0.0f) return 0;
			std::size_t count = 0;
			for (const auto& line : found->second) {
				if (count == max) break;
				float y0 = std::round(top + line.top * height), y1 = std::round(top + line.bottom * height);
				if (y1 < y0 + 1.0f) y1 = y0 + 1.0f;
				rects[count++] = { left, y0, right, y1, line.color };
			}
			return count;
		}
	}

	void WorkerPanel::Install() {
		const auto render = Game::Resolve(Game::Address::PanelTallPictureRender);
		// mov edx, [esp + 8]; mov ecx, [esp + 4]; mov eax, [edx + 0x124]
		if (!Memory::Matches(render, { 0x8B, 0x54, 0x24, 0x08, 0x8B, 0x4C, 0x24, 0x04, 0x8B, 0x82, 0x24, 0x01, 0x00, 0x00 })
			|| !HookManager::CreateHook(render, reinterpret_cast<void*>(&RenderDetour), reinterpret_cast<void**>(&originalRender))
			|| !HookManager::EnableHook(render)) {
			HookManager::RemoveHook(render);
			Logger::Warning("Worker panel: unexpected game code; the creature panel's Imp keeps its lines.");
			return;
		}
		for (const auto* picture : Pictures) ModPictures::CleanTexture(picture, &CleanLines);
		ModPictures::CleanTexture(ButtonPicture, &CleanLines);
		Renderer::SetOverlayRects(&PanelLines);
		Logger::Debug("Worker panel: the creature panel's Imp lines are drawn over the panel.");
	}
}
