#include "TexturePrepass.h"
#include "Config.h"
#include "GameAddresses.h"
#include "Logger.h"
#include "Memory.h"
#include "ModData.h"
#include "Paths.h"
#include "PictureFiles.h"
#include "Renderer.h"
#include "StringUtils.h"
#include "TextureUpscale.h"
#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <deque>
#include <filesystem>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace KeeperForge2 {
	namespace {
		// The texture pages the game packs its textures into are 128x128 [verified, 2026-12-17], so their pieces are made
		// with the factor a 128x128 picture gets; the game reads a texture whole from its file when both sides are 16 to 128
		// (0x590EC0), and pieces need sides that are multiples of 16.
		constexpr std::uint32_t PageSide = 128;
		constexpr std::uint32_t LeastSide = 16;
		constexpr std::uint32_t MostSide = 128;
		constexpr std::uint32_t PieceSide = 16;
		// The game's thread spends at most this long a frame decoding.
		constexpr ULONGLONG FrameBudgetMs = 6;
		// No main menu frame for this long: the window hides (a level, the loading screen).
		constexpr ULONGLONG MenuGoneMs = 1500;
		// The window stays this long after the last texture, saying it is done.
		constexpr ULONGLONG DoneShownMs = 4000;
		constexpr std::size_t EntryBytes = 0xC;

		using FormatFn = void(__cdecl*)(std::uint32_t red, std::uint32_t green, std::uint32_t blue, std::uint32_t alpha);
		using DecodeFn = std::uint32_t(__cdecl*)(const std::uint8_t* bytes, std::uint32_t* pixels, std::int32_t pitch, std::uint32_t width, std::uint32_t height);

		enum class Phase { Off, Waiting, Checking, Scanning, Making, Done };
		std::atomic<Phase> phase = Phase::Off;
		std::atomic<ULONGLONG> lastMenuFrame = 0;

		// The game's thread only.
		struct Needed {
			std::uint32_t entry;
			std::uint32_t missing;
		};
		HANDLE file = INVALID_HANDLE_VALUE;
		// [user, 2026-12-18] Mods' textures too: every PNG in a mod's (or Flame pack's) data\EngineTextures, the one of the
		// highest priority for each name, as the game loads it (a loose PNG at its own size). They come after the texture
		// file's entries (their index is entryCount + their place here), and their pieces go into the mods' packs.
		struct ModTexture {
			std::filesystem::path path;
			std::string label;
		};
		std::vector<ModTexture> modTextures;
		std::vector<Needed> needed;
		std::size_t nextNeeded = 0;
		std::uint32_t scanIndex = 0;
		std::uint32_t entryCount = 0;
		std::uint32_t settingFactor = 4;
		std::uint32_t pieceFactor = 4;
		std::uint32_t workerCount = 1;
		bool workersStarted = false;
		bool opaquePages = false;
		std::vector<std::uint8_t> packed;

		struct Job {
			std::string name;
			bool modded = false;
			std::vector<std::uint32_t> pixels;
			std::uint32_t width = 0;
			std::uint32_t height = 0;
			std::uint32_t missing = 0;
		};
		// Shared with the workers and the window.
		struct Shared {
			std::mutex mutex;
			std::condition_variable wake;
			std::deque<Job> jobs;
			std::string current;
			std::uint32_t totalTextures = 0;
			std::uint32_t readyTextures = 0;
			std::uint32_t neededTextures = 0;
			std::uint32_t finishedJobs = 0;
			std::uint64_t missingPieces = 0;
			std::uint64_t madePieces = 0;
			std::uint64_t checkDone = 0;
			std::uint64_t checkTotal = 0;
			std::uint64_t damaged = 0;
			std::uint32_t scanned = 0;
			std::uint32_t entries = 0;
			std::uint32_t modTextures = 0;
			ULONGLONG makingStarted = 0;
			ULONGLONG doneAt = 0;
			std::uint32_t loggedTenth = 0;
		};
		Shared& State() {
			// Never destroyed: the workers may still run when the game ends.
			static Shared* shared = new Shared;
			return *shared;
		}

		std::string Thousands(std::uint64_t number) {
			std::string digits = std::to_string(number);
			for (int at = static_cast<int>(digits.size()) - 3; at > 0; at -= 3) digits.insert(static_cast<std::size_t>(at), ",");
			return digits;
		}
		std::string Duration(std::uint64_t seconds) {
			if (seconds < 60) return "under a minute";
			char text[64];
			if (seconds < 3600) std::snprintf(text, sizeof(text), "%llu min %02llu s", seconds / 60, seconds % 60);
			else std::snprintf(text, sizeof(text), "%llu h %02llu min", seconds / 3600, seconds / 60 % 60);
			return text;
		}

		// ---- The texture file (the game's thread).
		const std::uint8_t* Entries() { return Memory::Read<const std::uint8_t*>(Game::Resolve(Game::Address::TextureFileEntries)); }
		std::string EntryName(std::uint32_t index) {
			const auto* entries = Entries();
			const char* name = entries ? *reinterpret_cast<const char* const*>(entries + index * EntryBytes) : nullptr;
			return name ? std::string(name) : std::string();
		}
		std::uint32_t EntryOffset(std::uint32_t index) {
			const auto* entries = Entries();
			return entries ? *reinterpret_cast<const std::uint32_t*>(entries + index * EntryBytes + 4) : 0;
		}
		bool ReadAt(std::uint32_t offset, void* into, std::uint32_t bytes) {
			OVERLAPPED at{};
			at.Offset = offset;
			DWORD read = 0;
			return ReadFile(file, into, bytes, &read, &at) && read == bytes;
		}
		// Whether the game's decoder is the code we know.
		bool KnownDecoder() {
			// "push ebp; mov ebp, esp; sub esp, 0x10; mov eax, [0x7982E4]" and "push ebp; mov ebp, esp; sub esp, 0xC; push ebx".
			static const bool known = Memory::Matches(Game::Resolve(Game::Address::TextureDecoderFormat), { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x10, 0xA1, 0xE4, 0x82, 0x79, 0x00 })
				&& Memory::Matches(Game::Resolve(Game::Address::TextureDecode), { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x0C, 0x53 });
			return known;
		}
		// The game's texture file, opened once for us.
		bool OpenTextureFile() {
			if (file != INVALID_HANDLE_VALUE) return true;
			const auto* path = Memory::Read<const char*>(Game::Resolve(Game::Address::TextureFilePath));
			if (path == nullptr || Entries() == nullptr) return false;
			file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
			return file != INVALID_HANDLE_VALUE;
		}
		// A texture's width, height and compressed length, and whether it is one the pages hold whole as it is.
		bool Header(std::uint32_t offset, std::uint32_t& width, std::uint32_t& height, std::uint32_t& bytes) {
			std::uint32_t header[3]{};
			if (!ReadAt(offset, header, sizeof(header))) return false;
			width = header[0];
			height = header[1];
			bytes = header[2];
			return width >= LeastSide && width <= MostSide && height >= LeastSide && height <= MostSide && width % PieceSide == 0 && height % PieceSide == 0
				&& bytes != 0 && bytes <= 4 * 1024 * 1024;
		}
		// Decoded by the game's own decoder into the pages' format (32 bits: blue, green, red, alpha from the low byte).
		bool Decode(std::uint32_t offset, std::uint32_t width, std::uint32_t height, std::uint32_t bytes, std::vector<std::uint32_t>& pixels) {
			// Room past the end: the decoder may read a little ahead.
			packed.assign(static_cast<std::size_t>(bytes) + 64, 0);
			if (!ReadAt(offset + 12, packed.data(), bytes)) return false;
			// It writes whole 8x8 blocks.
			const std::uint32_t paddedWidth = (width + 7) & ~7u, paddedHeight = (height + 7) & ~7u;
			std::vector<std::uint32_t> decoded(static_cast<std::size_t>(paddedWidth) * paddedHeight, 0);
			reinterpret_cast<FormatFn>(Game::Resolve(Game::Address::TextureDecoderFormat))(0x00FF0000u, 0x0000FF00u, 0x000000FFu, opaquePages ? 0u : 0xFF000000u);
			reinterpret_cast<DecodeFn>(Game::Resolve(Game::Address::TextureDecode))(packed.data(), decoded.data(), static_cast<std::int32_t>(paddedWidth * 4), width, height);
			pixels.resize(static_cast<std::size_t>(width) * height);
			for (std::uint32_t y = 0; y < height; ++y) {
				std::memcpy(&pixels[static_cast<std::size_t>(y) * width], &decoded[static_cast<std::size_t>(y) * paddedWidth], static_cast<std::size_t>(width) * 4);
			}
			// As the renderer reads a page without alpha (DirectDrawLayer's UpscaleSourceOf).
			if (opaquePages) {
				for (auto& texel : pixels) texel |= 0xFF000000u;
			}
			return true;
		}
		Render::UpscaleSource SourceOf(const std::vector<std::uint32_t>& pixels, std::uint32_t width, std::uint32_t height) {
			Render::UpscaleSource source;
			source.pixels = pixels.data();
			source.width = width;
			source.height = height;
			// The game's textures mostly tile; a piece's margin only shapes its outermost texels.
			source.wrapU = source.wrapV = true;
			return source;
		}

		// ---- Mods' textures.
		std::vector<ModTexture> FindModTextures() {
			std::vector<ModTexture> found;
			std::set<std::wstring> names;
			std::error_code error;
			// Highest priority first: the first of each name is the one the game loads.
			for (const auto& data : ModData::DataFolders()) {
				std::vector<std::filesystem::path> files;
				for (const auto& entry : std::filesystem::directory_iterator(data / "EngineTextures", error)) {
					if (entry.is_regular_file(error) && _wcsicmp(entry.path().extension().c_str(), L".png") == 0) files.push_back(entry.path());
				}
				std::ranges::sort(files);
				for (const auto& path : files) {
					std::wstring name = path.stem().wstring();
					for (auto& c : name) c = static_cast<wchar_t>(towlower(c));
					if (!names.insert(name).second) continue;
					// data's folder is the mod's (or the pack's).
					found.push_back({ path, path.stem().string() + " (" + data.parent_path().filename().string() + ")" });
				}
			}
			return found;
		}
		// A mod's texture as the pages hold it: 32 bits, blue in the low byte, alpha on top (or full, opaque pages).
		bool ReadModTexture(std::size_t index, std::vector<std::uint32_t>& pixels, std::uint32_t& width, std::uint32_t& height) {
			if (index >= modTextures.size()) return false;
			unsigned wide = 0, high = 0;
			if (!Render::ReadPicture(modTextures[index].path.wstring(), wide, high, pixels, true)) return false;
			width = wide;
			height = high;
			// As the game's own: only those it reads whole into the pages.
			if (width < LeastSide || width > MostSide || height < LeastSide || height > MostSide || width % PieceSide != 0 || height % PieceSide != 0) return false;
			if (opaquePages) {
				for (auto& texel : pixels) texel |= 0xFF000000u;
			}
			return true;
		}

		// ---- The workers.
		void Finished(Shared& state) {
			// With the state's lock held.
			if (state.finishedJobs < state.neededTextures || phase != Phase::Making) return;
			state.current.clear();
			state.doneAt = GetTickCount64();
			phase = Phase::Done;
			Logger::Info("Texture upscaling ahead: done, all " + Thousands(state.totalTextures) + " textures are ready (" + Thousands(state.madePieces) + " pieces made in "
				+ Duration((state.doneAt - state.makingStarted) / 1000) + ").");
		}
		void WorkerLoop() {
			SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
			Shared& state = State();
			for (;;) {
				Job job;
				{
					std::unique_lock lock(state.mutex);
					state.wake.wait(lock, [&state] { return !state.jobs.empty(); });
					job = std::move(state.jobs.front());
					state.jobs.pop_front();
					state.current = job.name;
				}
				const auto made = Render::PrepareUpscalePieces(SourceOf(job.pixels, job.width, job.height), pieceFactor, [&state] {
					std::lock_guard lock(state.mutex);
					++state.madePieces;
				}, job.modded);
				std::lock_guard lock(state.mutex);
				// Pieces another texture made meanwhile (the same picture under another name) count as done too.
				if (made.missing < job.missing) state.madePieces += job.missing - made.missing;
				++state.readyTextures;
				++state.finishedJobs;
				if (state.missingPieces != 0) {
					const auto tenth = static_cast<std::uint32_t>((std::min)(state.madePieces, state.missingPieces) * 10 / state.missingPieces);
					if (tenth > state.loggedTenth && tenth < 10) {
						state.loggedTenth = tenth;
						Logger::Info("Texture upscaling ahead: " + std::to_string(tenth * 10) + "% (" + Thousands(state.readyTextures) + " of " + Thousands(state.totalTextures)
							+ " textures ready).");
					}
				}
				Finished(state);
			}
		}

		// ---- The window: over the game, never taking its focus.
		constexpr const wchar_t* WindowClass = L"KeeperForge2TexturePrepass";
		std::atomic<bool> hiddenByPlayer = false;
		int windowDpi = 96;
		int Scaled(int value) { return MulDiv(value, windowDpi, 96); }
		RECT HideButton(const RECT& client) { return { client.right - Scaled(96), client.bottom - Scaled(40), client.right - Scaled(14), client.bottom - Scaled(12) }; }
		HFONT Font(int points, bool bold) {
			return CreateFontW(-MulDiv(points, windowDpi, 72), 0, 0, 0, bold ? FW_SEMIBOLD : FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
				CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
		}
		std::wstring Wide(const std::string& text) {
			if (text.empty()) return {};
			const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
			std::wstring wide(static_cast<std::size_t>(length > 0 ? length : 0), L'\0');
			if (length > 0) MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), length);
			return wide;
		}
		void Paint(HWND window) {
			PAINTSTRUCT paint{};
			const HDC target = BeginPaint(window, &paint);
			RECT client{};
			GetClientRect(window, &client);
			// Drawn off screen first, so it does not flicker.
			const HDC dc = CreateCompatibleDC(target);
			const HBITMAP bitmap = CreateCompatibleBitmap(target, client.right, client.bottom);
			const HGDIOBJ oldBitmap = SelectObject(dc, bitmap);
			const HBRUSH background = CreateSolidBrush(RGB(28, 26, 30));
			FillRect(dc, &client, background);
			DeleteObject(background);
			SetBkMode(dc, TRANSPARENT);

			std::string title, line1, line2, line3;
			double share = 0.0;
			{
				Shared& state = State();
				std::lock_guard lock(state.mutex);
				title = "KeeperForge2: upscaling the game's " + std::string(state.modTextures ? "and mods' " : "") + "textures (x" + std::to_string(settingFactor) + ")";
				switch (phase.load()) {
					case Phase::Checking:
						share = state.checkTotal ? static_cast<double>(state.checkDone) / static_cast<double>(state.checkTotal) : 0.0;
						line1 = "Checking the upscaled textures kept: " + Thousands(state.checkDone) + " / " + Thousands(state.checkTotal) + " pieces";
						line2 = state.damaged ? Thousands(state.damaged) + " damaged pieces found; they are made again." : "Damaged or missing ones are made again.";
						break;
					case Phase::Scanning:
						share = state.entries ? static_cast<double>(state.scanned) / static_cast<double>(state.entries) : 0.0;
						line1 = "Looking for textures still to upscale: " + Thousands(state.scanned) + " / " + Thousands(state.entries);
						line2 = Thousands(state.neededTextures) + " found so far.";
						break;
					case Phase::Making: {
						share = state.missingPieces ? static_cast<double>((std::min)(state.madePieces, state.missingPieces)) / static_cast<double>(state.missingPieces) : 0.0;
						line1 = "Textures ready: " + Thousands(state.readyTextures) + " / " + Thousands(state.totalTextures);
						line2 = state.current.empty() ? std::string("Waiting for the main menu...") : "Now: " + state.current;
						const ULONGLONG elapsed = GetTickCount64() - state.makingStarted;
						if (elapsed < 3000 || state.madePieces < 8) line3 = "Working out the time left...";
						else {
							const double perMs = static_cast<double>(state.madePieces) / static_cast<double>(elapsed);
							const std::uint64_t left = state.missingPieces > state.madePieces ? state.missingPieces - state.madePieces : 0;
							line3 = "About " + Duration(static_cast<std::uint64_t>(static_cast<double>(left) / perMs / 1000.0)) + " left ("
								+ Thousands(left) + " pieces to make). Leaving the main menu pauses it.";
						}
						break;
					}
					case Phase::Done:
						share = 1.0;
						line1 = "Done: all " + Thousands(state.totalTextures) + " textures are upscaled.";
						line2 = state.madePieces ? Thousands(state.madePieces) + " pieces made." : "Nothing was missing.";
						break;
					default:
						break;
				}
			}
			const int margin = Scaled(16);
			const HFONT titleFont = Font(13, true), textFont = Font(11, false), smallFont = Font(10, false);
			const HGDIOBJ oldFont = SelectObject(dc, titleFont);
			SetTextColor(dc, RGB(240, 236, 228));
			RECT line{ margin, margin, client.right - margin, margin + Scaled(26) };
			const auto wideTitle = Wide(title);
			DrawTextW(dc, wideTitle.c_str(), -1, &line, DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
			// The bar.
			RECT bar{ margin, margin + Scaled(36), client.right - margin, margin + Scaled(60) };
			const HBRUSH barBack = CreateSolidBrush(RGB(58, 54, 62));
			FillRect(dc, &bar, barBack);
			DeleteObject(barBack);
			RECT filled = bar;
			filled.right = bar.left + static_cast<LONG>(static_cast<double>(bar.right - bar.left) * std::clamp(share, 0.0, 1.0));
			const HBRUSH barFill = CreateSolidBrush(phase == Phase::Done ? RGB(80, 180, 100) : RGB(196, 120, 40));
			FillRect(dc, &filled, barFill);
			DeleteObject(barFill);
			SelectObject(dc, smallFont);
			wchar_t percent[16];
			swprintf_s(percent, L"%d%%", static_cast<int>(share * 100.0));
			DrawTextW(dc, percent, -1, &bar, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
			SelectObject(dc, textFont);
			int y = bar.bottom + Scaled(10);
			for (const auto& text : { line1, line2 }) {
				RECT row{ margin, y, client.right - margin, y + Scaled(22) };
				const auto wide = Wide(text);
				DrawTextW(dc, wide.c_str(), -1, &row, DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
				y += Scaled(24);
			}
			SelectObject(dc, smallFont);
			SetTextColor(dc, RGB(190, 184, 176));
			RECT row{ margin, y, client.right - Scaled(110), client.bottom - Scaled(8) };
			const auto wide3 = Wide(line3);
			DrawTextW(dc, wide3.c_str(), -1, &row, DT_WORDBREAK | DT_NOPREFIX);
			// Hide.
			const RECT hide = HideButton(client);
			const HBRUSH buttonBack = CreateSolidBrush(RGB(64, 60, 68));
			FillRect(dc, &hide, buttonBack);
			DeleteObject(buttonBack);
			SetTextColor(dc, RGB(240, 236, 228));
			RECT hideText = hide;
			DrawTextW(dc, L"Hide", -1, &hideText, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
			SelectObject(dc, oldFont);
			DeleteObject(titleFont);
			DeleteObject(textFont);
			DeleteObject(smallFont);
			BitBlt(target, 0, 0, client.right, client.bottom, dc, 0, 0, SRCCOPY);
			SelectObject(dc, oldBitmap);
			DeleteObject(bitmap);
			DeleteDC(dc);
			EndPaint(window, &paint);
		}
		LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
			switch (message) {
				case WM_MOUSEACTIVATE:
					// Clicked, it still leaves the game in front.
					return MA_NOACTIVATE;
				case WM_LBUTTONDOWN: {
					RECT client{};
					GetClientRect(window, &client);
					const RECT hide = HideButton(client);
					const POINT point{ static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
					if (PtInRect(&hide, point)) {
						hiddenByPlayer = true;
						ShowWindow(window, SW_HIDE);
					}
					return 0;
				}
				case WM_TIMER: {
					const ULONGLONG now = GetTickCount64();
					const Phase current = phase.load();
					if (current == Phase::Done) {
						ULONGLONG doneAt = 0;
						{
							std::lock_guard lock(State().mutex);
							doneAt = State().doneAt;
						}
						if (now - doneAt > DoneShownMs) {
							DestroyWindow(window);
							return 0;
						}
					}
					const bool inMenu = now - lastMenuFrame.load() < MenuGoneMs;
					const bool shown = !hiddenByPlayer && (inMenu || current == Phase::Done) && current != Phase::Off && current != Phase::Waiting;
					if (shown != (IsWindowVisible(window) != FALSE)) ShowWindow(window, shown ? SW_SHOWNOACTIVATE : SW_HIDE);
					if (shown) InvalidateRect(window, nullptr, FALSE);
					return 0;
				}
				case WM_PAINT:
					Paint(window);
					return 0;
				case WM_ERASEBKGND:
					return 1;
				case WM_DESTROY:
					PostQuitMessage(0);
					return 0;
			}
			return DefWindowProcW(window, message, wParam, lParam);
		}
		void WindowLoop() {
			if (const HDC screen = GetDC(nullptr)) {
				windowDpi = GetDeviceCaps(screen, LOGPIXELSY);
				ReleaseDC(nullptr, screen);
			}
			const HINSTANCE instance = GetModuleHandleW(nullptr);
			WNDCLASSEXW windowClass{ sizeof(windowClass) };
			windowClass.lpfnWndProc = &WindowProc;
			windowClass.hInstance = instance;
			windowClass.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
			windowClass.lpszClassName = WindowClass;
			RegisterClassExW(&windowClass);
			// The top right of the game's screen.
			const HWND game = FindWindowA("_BullfrogLibScreen", nullptr);
			MONITORINFO monitor{ sizeof(monitor) };
			GetMonitorInfoW(MonitorFromWindow(game, MONITOR_DEFAULTTOPRIMARY), &monitor);
			const int width = Scaled(560), height = Scaled(196);
			const HWND window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, WindowClass, L"KeeperForge2 texture upscaling", WS_POPUP | WS_BORDER,
				monitor.rcWork.right - width - Scaled(24), monitor.rcWork.top + Scaled(24), width, height, nullptr, nullptr, instance, nullptr);
			if (window == nullptr) return;
			SetTimer(window, 1, 250, nullptr);
			MSG message;
			while (GetMessageW(&message, nullptr, 0, 0) > 0) {
				TranslateMessage(&message);
				DispatchMessageW(&message);
			}
		}

		// ---- The steps on the game's thread.
		bool Start() {
			if (Memory::Read<std::int32_t>(Game::Resolve(Game::Address::TextureDecoderReady)) == 0) return false;
			const auto count = Memory::Read<std::int32_t>(Game::Resolve(Game::Address::TextureFileNameCount));
			const auto* path = Memory::Read<const char*>(Game::Resolve(Game::Address::TextureFilePath));
			if (count <= 0 || Entries() == nullptr || path == nullptr) return false;
			// The pages' format: 32 bits, as our renderers give every surface (DirectDrawLayer's FillPixelFormat).
			const auto* format = reinterpret_cast<const std::uint8_t*>(Game::Resolve(Game::Address::TexturePageFormat));
			std::uint32_t masks[4]{};
			std::memcpy(masks, format + 0x1C, sizeof(masks));
			const auto bytesPerPixel = *reinterpret_cast<const std::uint32_t*>(format + 8);
			if (bytesPerPixel != 4 || masks[0] != 0x00FF0000u || masks[1] != 0x0000FF00u || masks[2] != 0x000000FFu || (masks[3] != 0 && masks[3] != 0xFF000000u)) {
				Logger::Info("Texture upscaling ahead: the texture pages are not in the format it knows, so textures are upscaled as they are used.");
				phase = Phase::Off;
				return false;
			}
			opaquePages = masks[3] == 0;
			if (!OpenTextureFile()) {
				Logger::Warning(std::string("Texture upscaling ahead: could not open ") + path + "; textures are upscaled as they are used.");
				phase = Phase::Off;
				return false;
			}
			entryCount = static_cast<std::uint32_t>(count);
			modTextures = FindModTextures();
			{
				std::lock_guard lock(State().mutex);
				State().entries = entryCount + static_cast<std::uint32_t>(modTextures.size());
				State().modTextures = static_cast<std::uint32_t>(modTextures.size());
			}
			const unsigned threads = std::thread::hardware_concurrency();
			workerCount = std::clamp<unsigned>(threads > 2 ? threads - 2 : 1, 1, 8);
			phase = Phase::Checking;
			Logger::Info("Texture upscaling ahead: checking the cache, then the " + Thousands(entryCount) + " textures of the game's texture file"
				+ (modTextures.empty() ? std::string(".") : " and " + Thousands(modTextures.size()) + " of mods (their pieces kept in modded_pieces_x" + std::to_string(pieceFactor) + ".kfp)."));
			std::thread(WindowLoop).detach();
			std::thread([] {
				const auto damaged = Render::VerifyUpscaleCache(pieceFactor, [](std::uint64_t done, std::uint64_t total) {
					std::lock_guard lock(State().mutex);
					State().checkDone = done;
					State().checkTotal = total;
				});
				{
					std::lock_guard lock(State().mutex);
					State().damaged = damaged;
				}
				if (damaged != 0) Logger::Warning("Texture upscaling ahead: " + Thousands(damaged) + " damaged pieces in the cache; they are made again.");
				phase = Phase::Scanning;
			}).detach();
			return true;
		}
		void BeginMaking() {
			Shared& state = State();
			std::lock_guard lock(state.mutex);
			state.neededTextures = static_cast<std::uint32_t>(needed.size());
			state.makingStarted = GetTickCount64();
			if (needed.empty()) {
				state.doneAt = state.makingStarted;
				phase = Phase::Done;
				Logger::Info("Texture upscaling ahead: all " + Thousands(state.totalTextures) + " textures are upscaled already.");
				return;
			}
			phase = Phase::Making;
			Logger::Info("Texture upscaling ahead: " + Thousands(needed.size()) + " of " + Thousands(state.totalTextures) + " textures need " + Thousands(state.missingPieces)
				+ " pieces made (" + std::to_string(workerCount) + " threads).");
		}
		void ScanStep(ULONGLONG until) {
			std::vector<std::uint32_t> pixels;
			const std::uint32_t total = entryCount + static_cast<std::uint32_t>(modTextures.size());
			while (scanIndex < total && GetTickCount64() < until) {
				const std::uint32_t index = scanIndex++;
				std::uint32_t width = 0, height = 0, bytes = 0;
				if (index >= entryCount) {
					if (!ReadModTexture(index - entryCount, pixels, width, height)) continue;
				}
				else {
					const std::uint32_t offset = EntryOffset(index);
					if (!Header(offset, width, height, bytes) || !Decode(offset, width, height, bytes, pixels)) continue;
				}
				const auto counts = Render::CountUpscalePieces(SourceOf(pixels, width, height), pieceFactor);
				std::lock_guard lock(State().mutex);
				++State().totalTextures;
				if (counts.missing == 0) ++State().readyTextures;
				else {
					needed.push_back({ index, counts.missing });
					State().missingPieces += counts.missing;
					State().neededTextures = static_cast<std::uint32_t>(needed.size());
				}
			}
			{
				std::lock_guard lock(State().mutex);
				State().scanned = scanIndex;
			}
			if (scanIndex >= total) BeginMaking();
		}
		void FeedStep(ULONGLONG until) {
			Shared& state = State();
			while (nextNeeded < needed.size() && GetTickCount64() < until) {
				{
					std::lock_guard lock(state.mutex);
					if (state.jobs.size() >= workerCount * 2) break;
				}
				const Needed texture = needed[nextNeeded++];
				Job job;
				job.modded = texture.entry >= entryCount;
				std::uint32_t bytes = 0;
				const bool read = job.modded ? ReadModTexture(texture.entry - entryCount, job.pixels, job.width, job.height)
					: Header(EntryOffset(texture.entry), job.width, job.height, bytes) && Decode(EntryOffset(texture.entry), job.width, job.height, bytes, job.pixels);
				if (!read) {
					std::lock_guard lock(state.mutex);
					++state.finishedJobs;
					state.madePieces += texture.missing;
					Finished(state);
					continue;
				}
				job.name = job.modded ? modTextures[texture.entry - entryCount].label : EntryName(texture.entry);
				job.missing = texture.missing;
				{
					std::lock_guard lock(state.mutex);
					state.jobs.push_back(std::move(job));
				}
				state.wake.notify_one();
				if (!workersStarted) {
					workersStarted = true;
					for (std::uint32_t i = 0; i < workerCount; ++i) std::thread(WorkerLoop).detach();
				}
			}
		}
	}

	std::string TexturePrepass::ModSignature() {
		// [user, 2026-12-21] Which mods and Flame packs are in use, by name: the mods' packs start again from nothing when one is
		// added or removed. Not what is in their textures: pieces are found by the picture they were made from, so a texture
		// that changed only gets new pieces, and the old ones are never shown again (they go at the next change of mods). Mods
		// may also write their own textures while the game runs (Endless Keeper makes its gold and gem pictures then), which
		// made the packs start again at every start when the textures' contents were part of this.
		std::string signature;
		std::error_code error;
		const auto hasTextures = [&error](const std::filesystem::path& data) {
			for (const auto& entry : std::filesystem::directory_iterator(data / "EngineTextures", error)) {
				if (entry.is_regular_file(error)) return true;
			}
			return false;
		};
		std::vector<std::string> mods;
		for (const auto& entry : std::filesystem::directory_iterator(Paths::Mods(), error)) {
			if (entry.is_directory(error)) mods.push_back(entry.path().filename().string());
		}
		std::ranges::sort(mods);
		for (const auto& mod : mods) signature += "mod " + mod + "\n";
		// Flame packs in use with textures of their own (mods' own data folders are counted above).
		const auto modsRoot = std::filesystem::absolute(Paths::Mods(), error).lexically_normal();
		for (const auto& data : ModData::DataFolders()) {
			const auto absolute = std::filesystem::absolute(data, error).lexically_normal();
			if (_wcsicmp(absolute.parent_path().parent_path().wstring().c_str(), modsRoot.wstring().c_str()) == 0) continue;
			if (hasTextures(data)) signature += "pack " + data.parent_path().filename().string() + "\n";
		}
		return signature;
	}

	bool TexturePrepass::ReadTexture(const std::string& name, std::vector<std::uint8_t>& rgba, std::uint32_t& width, std::uint32_t& height) {
		std::vector<std::uint32_t> pixels;
		const auto readGames = [&] {
			if (!KnownDecoder() || Memory::Read<std::int32_t>(Game::Resolve(Game::Address::TextureDecoderReady)) == 0 || !OpenTextureFile()) return false;
			const auto count = Memory::Read<std::int32_t>(Game::Resolve(Game::Address::TextureFileNameCount));
			// The file holds each size of a texture on its own, "<name>MM<size>", the largest 0 (docs/game/mod-textures.md).
			const auto largest = name + "MM0";
			for (std::int32_t i = 0; i < count; ++i) {
				const auto entry = EntryName(static_cast<std::uint32_t>(i));
				if (_stricmp(entry.c_str(), largest.c_str()) != 0 && _stricmp(entry.c_str(), name.c_str()) != 0) continue;
				const auto offset = EntryOffset(static_cast<std::uint32_t>(i));
				std::uint32_t bytes = 0;
				return Header(offset, width, height, bytes) && Decode(offset, width, height, bytes, pixels);
			}
			return false;
		};
		const auto readMods = [&] {
			for (const auto& data : ModData::DataFolders()) {
				const auto path = data / "EngineTextures" / (name + ".png");
				std::error_code error;
				if (!std::filesystem::is_regular_file(path, error)) continue;
				unsigned wide = 0, high = 0;
				if (!Render::ReadPicture(path.wstring(), wide, high, pixels, true)) return false;
				width = wide;
				height = high;
				return true;
			}
			return false;
		};
		if (!readGames() && !readMods()) return false;
		if (width == 0 || height == 0 || pixels.size() < static_cast<std::size_t>(width) * height) return false;
		rgba.resize(static_cast<std::size_t>(width) * height * 4);
		for (std::size_t i = 0; i < static_cast<std::size_t>(width) * height; ++i) {
			rgba[i * 4] = static_cast<std::uint8_t>(pixels[i] >> 16);
			rgba[i * 4 + 1] = static_cast<std::uint8_t>(pixels[i] >> 8);
			rgba[i * 4 + 2] = static_cast<std::uint8_t>(pixels[i]);
			rgba[i * 4 + 3] = static_cast<std::uint8_t>(pixels[i] >> 24);
		}
		return true;
	}

	void TexturePrepass::Install() {
		const auto word = StringUtils::ToLower(Config::GetString("texture_upscale", "x4"));
		if (word != "x2" && word != "x4" && word != "x8") return;
		settingFactor = word == "x8" ? 8 : word == "x4" ? 4 : 2;
		pieceFactor = Render::UpscaleFactorFor(PageSide, PageSide, settingFactor);
		if (pieceFactor < 2) return;
		if (!KnownDecoder()) {
			Logger::Warning("Texture upscaling ahead: unexpected code at the game's texture decoder; textures are upscaled as they are used.");
			return;
		}
		phase = Phase::Waiting;
	}

	void TexturePrepass::OnMainMenuFrame() {
		const Phase current = phase.load();
		if (current == Phase::Off || current == Phase::Done) return;
		const ULONGLONG now = GetTickCount64();
		lastMenuFrame = now;
		if (current == Phase::Waiting) {
			// Only with one of our renderers, which are what upscale.
			if (!Renderer::IsActive()) {
				phase = Phase::Off;
				return;
			}
			Start();
			return;
		}
		if (current == Phase::Scanning) ScanStep(now + FrameBudgetMs);
		else if (current == Phase::Making) FeedStep(now + FrameBudgetMs);
	}
}
