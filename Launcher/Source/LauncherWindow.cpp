#include "LauncherWindow.h"
#include "AutoScroll.h"
#include "Config.h"
#include "ConsolePipe.h"
#include "ConsoleServer.h"
#include "SettingsPage.h"
#include <algorithm>
#include <cmath>
#include <atomic>
#include <climits>
#include <cwchar>
#include <cwctype>
#include <mutex>
#include <string>
#include <vector>
#include <CommCtrl.h>
#include <dwmapi.h>
#include <Richedit.h>
#include <Uxtheme.h>

// Windows' own look for the buttons and boxes (common controls 6).
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace KeeperForge2 {
	namespace {
		constexpr UINT FlushMessage = WM_APP + 1;
		constexpr UINT FinishedMessage = WM_APP + 2;
		constexpr int ConsoleId = 101;
		constexpr int StatsId = 102;
		constexpr int InputId = 103;
		constexpr int SendId = 104;
		constexpr int SuggestionsId = 106;
		constexpr int ResetId = 107;
		constexpr int ConsoleTabId = 108;
		constexpr int SettingsTabId = 109;
		constexpr int StatsTabId = 110;
		constexpr const wchar_t* ClassName = L"KeeperForge2LauncherWindow";
		constexpr const wchar_t* Title = L"KeeperForge2 Launcher";
		// The console keeps this many lines; past it the oldest are let go (they stay in the log files).
		constexpr int MaxLines = 6000;
		constexpr int KeptLines = 5000;
		constexpr std::size_t MaxPending = 20000;
		constexpr std::size_t MaxHistory = 100;
		// The text kinds besides the levels (0 Trace to 5 Critical).
		constexpr int PlainText = -1;
		constexpr int TypedCommand = -2;

		// Colors: a console's dark background, and the levels as the console showed them.
		constexpr COLORREF WindowBackground = RGB(32, 32, 32);
		constexpr COLORREF ConsoleBackground = RGB(12, 12, 12);
		constexpr COLORREF PanelBackground = RGB(24, 24, 24);
		constexpr COLORREF PanelText = RGB(220, 220, 220);
		constexpr COLORREF InputBackground = RGB(40, 40, 40);
		constexpr COLORREF InputText = RGB(235, 235, 235);
		COLORREF ColorOf(int level) {
			switch (level) {
				case 0: return RGB(97, 160, 255);   // Trace: light blue
				case 1: return RGB(118, 118, 118);  // Debug: dark gray
				case 2: return RGB(242, 242, 242);  // Info: bright white
				case 3: return RGB(249, 241, 165);  // Warning: yellow
				case 4: return RGB(231, 72, 86);    // Error: red
				case 5: return RGB(255, 255, 255);  // Critical: white (on red)
				case TypedCommand: return RGB(97, 214, 214);
				default: return RGB(204, 204, 204);
			}
		}
		constexpr COLORREF CriticalBackground = RGB(197, 15, 31);

		struct Pending {
			int level = PlainText;
			std::wstring text;
		};
		std::mutex pendingMutex;
		std::vector<Pending> pending;
		std::wstring pendingStats;
		bool statsChanged = false;
		bool flushPosted = false;

		std::atomic<HWND> window = nullptr;
		HWND console = nullptr;
		HWND stats = nullptr;
		HWND input = nullptr;
		HWND sendButton = nullptr;
		// Under the figures: starts them again.
		HWND resetButton = nullptr;
		// The commands that start with what is typed, in a list above the command box.
		HWND suggestions = nullptr;
		// The two tabs along the top: the console (with the figures) and the settings page.
		HWND consoleTab = nullptr;
		HWND settingsTab = nullptr;
		HWND statsTab = nullptr;
		HFONT tabFont = nullptr;
		// Which tab is shown: the console (and its command box), the game's figures, or the settings page.
		enum class Tab { Console, Stats, Settings };
		Tab shownTab = Tab::Console;
		// Set once the window is shown as it was left, so the sizes it goes through first are not saved as the player's.
		bool placementReady = false;
		bool richConsole = false;
		// The console's (also the command box's and the suggestions'), the panel's and the buttons' fonts. Their sizes
		// follow the room they have (UpdateFonts), in half points.
		HFONT consoleFont = nullptr;
		HFONT panelFont = nullptr;
		HFONT uiFont = nullptr;
		int consoleHalfPoints = 0;
		int panelHalfPoints = 0;
		HBRUSH windowBrush = nullptr;
		HBRUSH panelBrush = nullptr;
		HBRUSH inputBrush = nullptr;
		int dpi = 96;
		std::wstring shownStats;
		std::vector<std::wstring> history;
		std::size_t historyIndex = 0;
		std::atomic<bool> gameRunning = false;
		// Set when the launcher's work is over; a restarted game (the settings page) makes it go on again.
		std::atomic<bool> finished = false;
		// Closes the game and starts it again (main.cpp).
		void (*restartGame)() = nullptr;
		unsigned long finalCode = 0;

		int Scale(int value) { return MulDiv(value, dpi, 96); }

		int clientWidth = 0;
		int clientHeight = 0;
		int Margin() { return Scale(8); }
		int Gap() { return Scale(6); }
		// The tabs' row, and where each tab's page starts under it.
		int TabHeight() { return Scale(46); }
		int TabWidth() { return Scale(170); }
		int Top() { return Margin() + TabHeight() + Gap(); }
		std::wstring Wide(std::string_view utf8) {
			if (utf8.empty()) return {};
			const int length = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
			std::wstring wide(static_cast<std::size_t>(length > 0 ? length : 0), L'\0');
			if (length > 0) MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), length);
			return wide;
		}
		std::string Narrow(std::wstring_view wide) {
			if (wide.empty()) return {};
			const int length = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
			std::string text(static_cast<std::size_t>(length > 0 ? length : 0), '\0');
			if (length > 0) WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), text.data(), length, nullptr, nullptr);
			return text;
		}
		// Line breaks as the edit boxes take them (\r\n), whatever came in.
		std::wstring WindowsLines(std::wstring_view text) {
			std::wstring result;
			result.reserve(text.size() + 16);
			for (std::size_t i = 0; i < text.size(); ++i) {
				const wchar_t c = text[i];
				if (c == L'\r') {
					if (i + 1 < text.size() && text[i + 1] == L'\n') ++i;
					result += L"\r\n";
				}
				else if (c == L'\n') result += L"\r\n";
				else result += c;
			}
			return result;
		}

		// Drawing held while a box is changed, then let go. Letting it go (WM_SETREDRAW TRUE) also makes a window visible, so a
		// box on a tab not shown (hidden) is left alone: otherwise the Stats tab's figures showed on the other tabs each time
		// they came in.
		bool HoldDrawing(HWND box) {
			if (box == nullptr || !IsWindowVisible(box)) return false;
			SendMessageW(box, WM_SETREDRAW, FALSE, 0);
			return true;
		}
		void ReleaseDrawing(HWND box, bool held) {
			if (held) SendMessageW(box, WM_SETREDRAW, TRUE, 0);
		}

		// ---- The Stats tab's figures: a window of our own, drawn off screen and then copied in one go, so new figures
		// replace the old ones without the box being blanked first (a read-only edit box flashed at every update). It
		// scrolls with its bar and the mouse wheel and stays where it was scrolled to when the figures change.
		constexpr const wchar_t* StatsClass = L"KeeperForge2Stats";
		std::wstring statsShownText = L"Waiting for the game's figures...";
		HFONT statsFont = nullptr;
		int statsScroll = 0;
		int statsContentHeight = 0;
		int StatsPadding() { return Scale(10); }
		void MeasureStats() {
			if (stats == nullptr) return;
			RECT client{};
			GetClientRect(stats, &client);
			const HDC dc = GetDC(stats);
			const HGDIOBJ old = SelectObject(dc, statsFont ? statsFont : GetStockObject(DEFAULT_GUI_FONT));
			RECT box{ 0, 0, (std::max)(1L, client.right - 2 * StatsPadding()), 0 };
			DrawTextW(dc, statsShownText.c_str(), -1, &box, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX | DT_EXPANDTABS);
			SelectObject(dc, old);
			ReleaseDC(stats, dc);
			statsContentHeight = box.bottom + 2 * StatsPadding();
			statsScroll = std::clamp(statsScroll, 0, (std::max)(0, statsContentHeight - static_cast<int>(client.bottom)));
			SCROLLINFO info{ sizeof(info), SIF_RANGE | SIF_PAGE | SIF_POS };
			info.nMax = (std::max)(0, statsContentHeight - 1);
			info.nPage = static_cast<UINT>((std::max)(0L, client.bottom));
			info.nPos = statsScroll;
			SetScrollInfo(stats, SB_VERT, &info, TRUE);
		}
		void SetStatsText(std::wstring text) {
			statsShownText = std::move(text);
			MeasureStats();
			// Not erased first: the paint covers the whole box.
			InvalidateRect(stats, nullptr, FALSE);
		}
		void PaintStats(HWND box) {
			PAINTSTRUCT paint{};
			const HDC target = BeginPaint(box, &paint);
			RECT client{};
			GetClientRect(box, &client);
			const HDC dc = CreateCompatibleDC(target);
			const HBITMAP bitmap = CreateCompatibleBitmap(target, (std::max)(1L, client.right), (std::max)(1L, client.bottom));
			const HGDIOBJ oldBitmap = SelectObject(dc, bitmap);
			FillRect(dc, &client, panelBrush);
			SetBkMode(dc, TRANSPARENT);
			SetTextColor(dc, PanelText);
			const HGDIOBJ oldFont = SelectObject(dc, statsFont ? statsFont : GetStockObject(DEFAULT_GUI_FONT));
			RECT text{ StatsPadding(), StatsPadding() - statsScroll, client.right - StatsPadding(), StatsPadding() - statsScroll + statsContentHeight };
			DrawTextW(dc, statsShownText.c_str(), -1, &text, DT_WORDBREAK | DT_NOPREFIX | DT_EXPANDTABS);
			SelectObject(dc, oldFont);
			BitBlt(target, 0, 0, client.right, client.bottom, dc, 0, 0, SRCCOPY);
			SelectObject(dc, oldBitmap);
			DeleteObject(bitmap);
			DeleteDC(dc);
			EndPaint(box, &paint);
		}
		void ScrollStats(int position) {
			const int old = statsScroll;
			statsScroll = position;
			MeasureStats();
			if (statsScroll != old) InvalidateRect(stats, nullptr, FALSE);
		}
		LRESULT CALLBACK StatsProc(HWND box, UINT message, WPARAM wParam, LPARAM lParam) {
			switch (message) {
				case WM_SETFONT:
					statsFont = reinterpret_cast<HFONT>(wParam);
					MeasureStats();
					if (LOWORD(lParam)) InvalidateRect(box, nullptr, FALSE);
					return 0;
				case WM_SIZE:
					MeasureStats();
					InvalidateRect(box, nullptr, FALSE);
					return 0;
				case WM_ERASEBKGND:
					return 1;
				case WM_PAINT:
					PaintStats(box);
					return 0;
				case WM_MOUSEWHEEL:
					ScrollStats(statsScroll - GET_WHEEL_DELTA_WPARAM(wParam) * Scale(60) / WHEEL_DELTA);
					return 0;
				case WM_LBUTTONDOWN:
					// So the wheel comes here.
					SetFocus(box);
					return 0;
				case WM_VSCROLL: {
					RECT client{};
					GetClientRect(box, &client);
					const int line = Scale(30);
					int position = statsScroll;
					switch (LOWORD(wParam)) {
						case SB_LINEUP: position -= line; break;
						case SB_LINEDOWN: position += line; break;
						case SB_PAGEUP: position -= client.bottom - line; break;
						case SB_PAGEDOWN: position += client.bottom - line; break;
						case SB_TOP: position = 0; break;
						case SB_BOTTOM: position = statsContentHeight; break;
						case SB_THUMBTRACK:
						case SB_THUMBPOSITION: {
							SCROLLINFO info{ sizeof(info), SIF_TRACKPOS };
							GetScrollInfo(box, SB_VERT, &info);
							position = info.nTrackPos;
							break;
						}
					}
					ScrollStats(position);
					return 0;
				}
			}
			return DefWindowProcW(box, message, wParam, lParam);
		}

		void PostFlush() {
			// Under pendingMutex.
			const HWND target = window.load();
			if (flushPosted || target == nullptr) return;
			if (PostMessageW(target, FlushMessage, 0, 0)) flushPosted = true;
		}
		void Queue(int level, std::wstring text) {
			std::lock_guard lock(pendingMutex);
			if (pending.size() >= MaxPending) pending.erase(pending.begin(), pending.begin() + static_cast<std::ptrdiff_t>(MaxPending / 4));
			if (!pending.empty() && pending.back().level == level) pending.back().text += text;
			else pending.push_back({ level, std::move(text) });
			PostFlush();
		}

		// ---- The console box.
		bool AtBottom() {
			SCROLLINFO info{ sizeof(info), SIF_ALL };
			if (!GetScrollInfo(console, SB_VERT, &info)) return true;
			return info.nMax <= static_cast<int>(info.nPage) || info.nPos + static_cast<int>(info.nPage) >= info.nMax - 1;
		}
		void Insert(int level, const std::wstring& text) {
			SendMessageW(console, EM_SETSEL, INT_MAX, INT_MAX);
			if (richConsole) {
				CHARFORMAT2W format{};
				format.cbSize = sizeof(format);
				format.dwMask = CFM_COLOR | CFM_BACKCOLOR;
				format.crTextColor = ColorOf(level);
				format.crBackColor = level == 5 ? CriticalBackground : ConsoleBackground;
				SendMessageW(console, EM_SETCHARFORMAT, SCF_SELECTION, reinterpret_cast<LPARAM>(&format));
			}
			SendMessageW(console, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(text.c_str()));
		}
		// Lets the oldest lines go past MaxLines. Returns how many lines and characters went.
		std::pair<int, int> Trim() {
			const int lines = static_cast<int>(SendMessageW(console, EM_GETLINECOUNT, 0, 0));
			if (lines <= MaxLines) return { 0, 0 };
			const int removed = lines - KeptLines;
			const int end = static_cast<int>(SendMessageW(console, EM_LINEINDEX, removed, 0));
			if (end <= 0) return { 0, 0 };
			SendMessageW(console, EM_SETSEL, 0, end);
			SendMessageW(console, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(L""));
			return { removed, end };
		}
		void Flush() {
			std::vector<Pending> lines;
			std::wstring statsText;
			bool newStats = false;
			{
				std::lock_guard lock(pendingMutex);
				lines.swap(pending);
				newStats = statsChanged;
				statsText.swap(pendingStats);
				statsChanged = false;
				flushPosted = false;
			}
			if (newStats && statsText != shownStats) {
				shownStats = statsText;
				// Kept where it was scrolled to.
				SetStatsText(statsText);
			}
			if (lines.empty() || console == nullptr) return;
			// Where the reader is: at the end it follows the new lines, else it stays where it was.
			const bool bottom = AtBottom();
			DWORD selectionStart = 0, selectionEnd = 0;
			SendMessageW(console, EM_GETSEL, reinterpret_cast<WPARAM>(&selectionStart), reinterpret_cast<LPARAM>(&selectionEnd));
			int firstLine = static_cast<int>(SendMessageW(console, EM_GETFIRSTVISIBLELINE, 0, 0));
			const bool consoleHeld = HoldDrawing(console);
			for (const auto& line : lines) Insert(line.level, line.text);
			const auto [removedLines, removedCharacters] = Trim();
			if (selectionStart != selectionEnd) {
				const auto shift = [removedCharacters](DWORD position) { return position > static_cast<DWORD>(removedCharacters) ? position - removedCharacters : 0; };
				SendMessageW(console, EM_SETSEL, shift(selectionStart), shift(selectionEnd));
			}
			if (bottom) SendMessageW(console, WM_VSCROLL, SB_BOTTOM, 0);
			else {
				firstLine = (std::max)(0, firstLine - removedLines);
				const int now = static_cast<int>(SendMessageW(console, EM_GETFIRSTVISIBLELINE, 0, 0));
				SendMessageW(console, EM_LINESCROLL, 0, firstLine - now);
			}
			ReleaseDrawing(console, consoleHeld);
			InvalidateRect(console, nullptr, TRUE);
		}

		// ---- Commands.
		std::wstring Trimmed(std::wstring text) {
			const auto first = text.find_first_not_of(L" \t\r\n");
			if (first == std::wstring::npos) return {};
			const auto last = text.find_last_not_of(L" \t\r\n");
			return text.substr(first, last - first + 1);
		}
		// ---- Suggestions. The commands the game's ConsoleCommands.cpp takes: kept in step
		// with its help text by hand.
		struct Command {
			const wchar_t* text;
			const wchar_t* about;
		};
		constexpr Command Commands[] = {
			{ L"ping", L"latency to Steam's servers and lobby players" },
			{ L"help", L"the list of commands" },
		};
		constexpr int MaxSuggestionsShown = 8;
		std::vector<const Command*> matches;
		std::wstring Lowered(std::wstring text) {
			std::ranges::transform(text, text.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
			return text;
		}
		std::wstring TypedText() {
			const int length = GetWindowTextLengthW(input);
			std::wstring text(static_cast<std::size_t>(length) + 1, L'\0');
			GetWindowTextW(input, text.data(), length + 1);
			text.resize(static_cast<std::size_t>(length));
			return text;
		}
		bool SuggestionsShown() { return suggestions != nullptr && IsWindowVisible(suggestions); }
		void HideSuggestions() {
			matches.clear();
			if (suggestions != nullptr) ShowWindow(suggestions, SW_HIDE);
		}
		// Just above the command box, as wide as it, as tall as its lines (at most MaxSuggestionsShown).
		void PlaceSuggestions() {
			if (!SuggestionsShown() || matches.empty()) return;
			RECT box{};
			GetWindowRect(input, &box);
			MapWindowPoints(nullptr, window.load(), reinterpret_cast<POINT*>(&box), 2);
			const int itemHeight = static_cast<int>(SendMessageW(suggestions, LB_GETITEMHEIGHT, 0, 0));
			const int rows = (std::min)(static_cast<int>(matches.size()), MaxSuggestionsShown);
			const int height = rows * itemHeight + 2 * GetSystemMetrics(SM_CYBORDER) + 2;
			SetWindowPos(suggestions, HWND_TOP, box.left, box.top - height - Scale(2), box.right - box.left, height, SWP_NOACTIVATE);
		}
		// Every command that starts with what is typed (leading spaces and case ignored). Shown while there are any,
		// unless what is typed already is the only one.
		void UpdateSuggestions() {
			std::wstring typed = TypedText();
			typed.erase(0, (std::min)(typed.size(), typed.find_first_not_of(L" \t")));
			typed = Lowered(std::move(typed));
			matches.clear();
			if (!typed.empty()) {
				for (const auto& command : Commands) {
					if (std::wstring_view(command.text).starts_with(typed)) matches.push_back(&command);
				}
			}
			if (matches.empty() || (matches.size() == 1 && typed == matches.front()->text)) {
				HideSuggestions();
				return;
			}
			const bool suggestionsHeld = HoldDrawing(suggestions);
			SendMessageW(suggestions, LB_RESETCONTENT, 0, 0);
			for (const auto* command : matches) {
				wchar_t line[160];
				swprintf_s(line, L"%-11s %s", command->text, command->about);
				SendMessageW(suggestions, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(line));
			}
			SendMessageW(suggestions, LB_SETCURSEL, 0, 0);
			ReleaseDrawing(suggestions, suggestionsHeld);
			ShowWindow(suggestions, SW_SHOWNOACTIVATE);
			PlaceSuggestions();
			InvalidateRect(suggestions, nullptr, TRUE);
		}
		// Up (-1) and Down (+1) through the list, round from one end to the other.
		void MoveSuggestion(int step) {
			const int count = static_cast<int>(matches.size());
			if (count == 0) return;
			int index = static_cast<int>(SendMessageW(suggestions, LB_GETCURSEL, 0, 0));
			index = index < 0 ? 0 : ((index + step) % count + count) % count;
			SendMessageW(suggestions, LB_SETCURSEL, index, 0);
		}
		// Tab (or a click): the chosen command goes in the box, the caret after it.
		void CompleteSuggestion() {
			const int index = static_cast<int>(SendMessageW(suggestions, LB_GETCURSEL, 0, 0));
			if (index < 0 || index >= static_cast<int>(matches.size())) return;
			const std::wstring text = matches[static_cast<std::size_t>(index)]->text;
			SetWindowTextW(input, text.c_str());
			SendMessageW(input, EM_SETSEL, text.size(), text.size());
			UpdateSuggestions();
			SetFocus(input);
		}

		void SendTyped() {
			std::wstring line = Trimmed(TypedText());
			SetWindowTextW(input, L"");
			HideSuggestions();
			if (line.empty()) return;
			if (history.empty() || history.back() != line) history.push_back(line);
			if (history.size() > MaxHistory) history.erase(history.begin());
			historyIndex = history.size();
			Queue(TypedCommand, L"> " + line + L"\r\n");
			if (!ConsoleServer::SendCommand(Narrow(line))) {
				Queue(PlainText, gameRunning ? L"The game is not taking commands yet; try again in a moment.\r\n"
					: L"The game is not running, so there is nothing to send the command to.\r\n");
			}
			Flush();
		}
		// The panel's Reset button: the game starts its figures again (and says so in the console).
		void ResetStats() {
			if (!ConsoleServer::SendCommand(ConsolePipe::ResetStatsCommand)) {
				Queue(PlainText, gameRunning ? L"The game is not taking commands yet; try Reset again in a moment.\r\n"
					: L"The game is not running, so there are no figures to reset.\r\n");
			}
			Flush();
		}
		// Up (-1) and Down (+1): earlier and later commands; past the newest, an empty box.
		void History(int step) {
			if (history.empty()) return;
			const auto size = static_cast<long long>(history.size());
			const long long index = std::clamp(static_cast<long long>(historyIndex) + step, 0LL, size);
			historyIndex = static_cast<std::size_t>(index);
			const std::wstring text = index < size ? history[historyIndex] : std::wstring();
			SetWindowTextW(input, text.c_str());
			SendMessageW(input, EM_SETSEL, text.size(), text.size());
		}

		// ---- Text sizes. The console's text grows with the console (from 10 points at the window's first size, about
		// 900x640 at 100% display scale) and the panel's with the panel's width (from 10 points at 270), between
		// MinTextScale and MaxTextScale times that. The command box, the suggestions and the buttons follow the console.
		constexpr int BaseHalfPoints = 20;
		constexpr int BaseUiHalfPoints = 18;
		constexpr double MinTextScale = 0.9;
		constexpr double MaxTextScale = 2.5;
		// Whole half points, so the fonts are only made again when the size really changes.
		int HalfPointsFor(int baseHalfPoints, double ratio) {
			return static_cast<int>(std::lround(baseHalfPoints * std::clamp(ratio, MinTextScale, MaxTextScale)));
		}
		HFONT MakeFont(int halfPoints, bool mono) {
			return CreateFontW(-MulDiv(halfPoints, dpi, 144), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
				CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, mono ? FIXED_PITCH | FF_MODERN : DEFAULT_PITCH | FF_SWISS, mono ? L"Consolas" : L"Segoe UI");
		}
		// The console's text in its new size, its colors kept; scrolled to the end again if it was there.
		void SetConsoleTextSize() {
			if (console == nullptr) return;
			const bool bottom = AtBottom();
			const bool consoleHeld = HoldDrawing(console);
			if (richConsole) {
				CHARFORMAT2W format{};
				format.cbSize = sizeof(format);
				format.dwMask = CFM_SIZE | CFM_FACE;
				format.yHeight = consoleHalfPoints * 10; // twips: a twentieth of a point
				wcscpy_s(format.szFaceName, L"Consolas");
				SendMessageW(console, EM_SETCHARFORMAT, SCF_ALL, reinterpret_cast<LPARAM>(&format));
				SendMessageW(console, EM_SETCHARFORMAT, SCF_DEFAULT, reinterpret_cast<LPARAM>(&format));
			}
			else SendMessageW(console, WM_SETFONT, reinterpret_cast<WPARAM>(consoleFont), FALSE);
			if (bottom) SendMessageW(console, WM_VSCROLL, SB_BOTTOM, 0);
			ReleaseDrawing(console, consoleHeld);
			InvalidateRect(console, nullptr, TRUE);
		}
		void UpdateFonts(int consoleWidth, int consoleRoom, int panelWidth, int panelHeight) {
			const int consoleHalf = HalfPointsFor(BaseHalfPoints,
				(std::min)(consoleWidth / static_cast<double>(Scale(900)), consoleRoom / static_cast<double>(Scale(640))));
			if (consoleHalf != consoleHalfPoints || consoleFont == nullptr) {
				const HFONT oldConsole = consoleFont, oldUi = uiFont;
				consoleHalfPoints = consoleHalf;
				consoleFont = MakeFont(consoleHalf, true);
				uiFont = MakeFont(MulDiv(consoleHalf, BaseUiHalfPoints, BaseHalfPoints), false);
				SetConsoleTextSize();
				for (const HWND box : { input, suggestions }) SendMessageW(box, WM_SETFONT, reinterpret_cast<WPARAM>(consoleFont), TRUE);
				for (const HWND button : { sendButton, resetButton }) SendMessageW(button, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont), TRUE);
				if (oldConsole != nullptr) DeleteObject(oldConsole);
				if (oldUi != nullptr) DeleteObject(oldUi);
			}
			// The figures' text grows with their tab (from 10 points at about 700x500), as the console's does.
			if (panelWidth <= 0 || panelHeight <= 0) return;
			const int panelHalf = HalfPointsFor(BaseHalfPoints,
				(std::min)(panelWidth / static_cast<double>(Scale(700)), panelHeight / static_cast<double>(Scale(500))));
			if (panelHalf != panelHalfPoints || panelFont == nullptr) {
				const HFONT old = panelFont;
				panelHalfPoints = panelHalf;
				panelFont = MakeFont(panelHalf, true);
				SendMessageW(stats, WM_SETFONT, reinterpret_cast<WPARAM>(panelFont), TRUE);
				if (old != nullptr) DeleteObject(old);
			}
		}

		// ---- The window.
		// Each tab's page takes all the room under the tabs; only the shown tab's controls are visible.
		void Layout() {
			const int margin = Margin(), gap = Gap(), top = Top();
			const int width = (std::max)(Scale(100), clientWidth - 2 * margin);
			const int height = (std::max)(Scale(100), clientHeight - top - margin);
			MoveWindow(consoleTab, margin, margin, TabWidth(), TabHeight(), TRUE);
			MoveWindow(statsTab, margin + TabWidth() + gap, margin, TabWidth(), TabHeight(), TRUE);
			MoveWindow(settingsTab, margin + 2 * (TabWidth() + gap), margin, TabWidth(), TabHeight(), TRUE);
			SettingsPage::Place(0, top, clientWidth, (std::max)(Scale(100), clientHeight - top));
			const bool consoleShown = shownTab == Tab::Console, statsShown = shownTab == Tab::Stats;
			for (const HWND control : { console, input, sendButton }) ShowWindow(control, consoleShown ? SW_SHOW : SW_HIDE);
			for (const HWND control : { stats, resetButton }) ShowWindow(control, statsShown ? SW_SHOW : SW_HIDE);
			if (!consoleShown) HideSuggestions();
			UpdateFonts(width, height, width, height);
			// The command row and the Reset button are as tall as the console's text needs.
			const int inputHeight = (std::max)(Scale(28), MulDiv(consoleHalfPoints, dpi, 144) + Scale(14));
			const int pageHeight = (std::max)(Scale(60), height - inputHeight - gap);
			const int buttonWidth = (std::max)(Scale(84), inputHeight * 3);
			const int rowY = top + pageHeight + gap;
			HDWP positions = BeginDeferWindowPos(5);
			positions = DeferWindowPos(positions, console, nullptr, margin, top, width, pageHeight, SWP_NOZORDER);
			positions = DeferWindowPos(positions, input, nullptr, margin, rowY, width - buttonWidth - gap, inputHeight, SWP_NOZORDER);
			positions = DeferWindowPos(positions, sendButton, nullptr, margin + width - buttonWidth, rowY, buttonWidth, inputHeight, SWP_NOZORDER);
			positions = DeferWindowPos(positions, stats, nullptr, margin, top, width, pageHeight, SWP_NOZORDER);
			positions = DeferWindowPos(positions, resetButton, nullptr, margin, rowY, (std::max)(Scale(200), buttonWidth * 2), inputHeight, SWP_NOZORDER);
			if (positions != nullptr) EndDeferWindowPos(positions);
			PlaceSuggestions();
			if (const HWND target = window.load()) InvalidateRect(target, nullptr, TRUE);
		}
		// The launcher window's size kept: maximized or not (config.yml launcher_maximized, only when changed).
		constexpr const char* MaximizedKey = "launcher_maximized";
		void SaveMaximized(bool maximized) {
			const std::string word = maximized ? "on" : "off";
			if (Config::GetString(MaximizedKey, "off") != word) Config::SetString(MaximizedKey, word);
		}
		void ShowTab(Tab tab) {
			shownTab = tab;
			SettingsPage::Show(tab == Tab::Settings);
			Layout();
			for (const HWND button : { consoleTab, statsTab, settingsTab }) InvalidateRect(button, nullptr, FALSE);
			if (tab == Tab::Console && input != nullptr) SetFocus(input);
			// The wheel then scrolls the figures.
			if (tab == Tab::Stats && stats != nullptr) SetFocus(stats);
		}
		Tab TabOf(UINT id) { return id == SettingsTabId ? Tab::Settings : id == StatsTabId ? Tab::Stats : Tab::Console; }
		void DrawTab(const DRAWITEMSTRUCT& item) {
			const Tab tab = TabOf(item.CtlID);
			const bool selected = tab == shownTab;
			const HBRUSH fill = CreateSolidBrush(selected ? RGB(60, 60, 60) : RGB(36, 36, 36));
			FillRect(item.hDC, &item.rcItem, fill);
			DeleteObject(fill);
			if (selected) {
				RECT line = item.rcItem;
				line.top = line.bottom - Scale(4);
				const HBRUSH accent = CreateSolidBrush(RGB(240, 165, 60));
				FillRect(item.hDC, &line, accent);
				DeleteObject(accent);
			}
			SetBkMode(item.hDC, TRANSPARENT);
			SetTextColor(item.hDC, selected ? RGB(250, 250, 250) : RGB(170, 170, 170));
			const HGDIOBJ old = SelectObject(item.hDC, tabFont);
			RECT text = item.rcItem;
			DrawTextW(item.hDC, tab == Tab::Settings ? L"Settings" : tab == Tab::Stats ? L"Stats" : L"Console", -1, &text, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
			SelectObject(item.hDC, old);
		}
		void CreateChildren(HWND parent) {
			const HINSTANCE instance = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(parent, GWLP_HINSTANCE));
			// The sizes the window starts with; Layout makes them follow the room (UpdateFonts).
			consoleHalfPoints = panelHalfPoints = BaseHalfPoints;
			consoleFont = MakeFont(BaseHalfPoints, true);
			panelFont = MakeFont(BaseHalfPoints, true);
			uiFont = MakeFont(BaseUiHalfPoints, false);
			const DWORD boxStyle = WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL;
			// The rich edit box shows colors; without it (Msftedit.dll missing) a plain one does.
			if (LoadLibraryW(L"Msftedit.dll") != nullptr) {
				console = CreateWindowExW(0, L"RICHEDIT50W", L"", boxStyle | ES_NOHIDESEL, 0, 0, 0, 0, parent,
					reinterpret_cast<HMENU>(static_cast<INT_PTR>(ConsoleId)), instance, nullptr);
			}
			richConsole = console != nullptr;
			if (!richConsole) {
				console = CreateWindowExW(0, L"EDIT", L"", boxStyle, 0, 0, 0, 0, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ConsoleId)), instance, nullptr);
			}
			SendMessageW(console, WM_SETFONT, reinterpret_cast<WPARAM>(consoleFont), FALSE);
			if (richConsole) {
				SendMessageW(console, EM_EXLIMITTEXT, 0, 64 * 1024 * 1024);
				SendMessageW(console, EM_SETBKGNDCOLOR, 0, ConsoleBackground);
				SendMessageW(console, EM_SETUNDOLIMIT, 0, 0);
				CHARFORMAT2W format{};
				format.cbSize = sizeof(format);
				format.dwMask = CFM_COLOR | CFM_BACKCOLOR;
				format.crTextColor = ColorOf(PlainText);
				format.crBackColor = ConsoleBackground;
				SendMessageW(console, EM_SETCHARFORMAT, SCF_ALL, reinterpret_cast<LPARAM>(&format));
			}
			else SendMessageW(console, EM_SETLIMITTEXT, 0, 0);
			WNDCLASSEXW statsClass{ sizeof(statsClass) };
			statsClass.lpfnWndProc = &StatsProc;
			statsClass.hInstance = instance;
			statsClass.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
			statsClass.lpszClassName = StatsClass;
			RegisterClassExW(&statsClass);
			stats = CreateWindowExW(0, StatsClass, L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL,
				0, 0, 0, 0, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(StatsId)), instance, nullptr);
			SendMessageW(stats, WM_SETFONT, reinterpret_cast<WPARAM>(panelFont), FALSE);
			input = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, 0, 0, 0, 0, parent,
				reinterpret_cast<HMENU>(static_cast<INT_PTR>(InputId)), instance, nullptr);
			SendMessageW(input, WM_SETFONT, reinterpret_cast<WPARAM>(consoleFont), FALSE);
			SendMessageW(input, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Type a command (help for the list)"));
			sendButton = CreateWindowExW(0, L"BUTTON", L"Send", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 0, 0, parent,
				reinterpret_cast<HMENU>(static_cast<INT_PTR>(SendId)), instance, nullptr);
			SendMessageW(sendButton, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont), FALSE);
			resetButton = CreateWindowExW(0, L"BUTTON", L"Reset figures", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 0, 0, parent,
				reinterpret_cast<HMENU>(static_cast<INT_PTR>(ResetId)), instance, nullptr);
			SendMessageW(resetButton, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont), FALSE);
			tabFont = CreateFontW(-MulDiv(15, dpi, 72), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
				CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
			consoleTab = CreateWindowExW(0, L"BUTTON", L"Console", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 0, 0, parent,
				reinterpret_cast<HMENU>(static_cast<INT_PTR>(ConsoleTabId)), instance, nullptr);
			statsTab = CreateWindowExW(0, L"BUTTON", L"Stats", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 0, 0, parent,
				reinterpret_cast<HMENU>(static_cast<INT_PTR>(StatsTabId)), instance, nullptr);
			settingsTab = CreateWindowExW(0, L"BUTTON", L"Settings", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 0, 0, parent,
				reinterpret_cast<HMENU>(static_cast<INT_PTR>(SettingsTabId)), instance, nullptr);
			SettingsPage::Create(parent, dpi, [] { return gameRunning.load(); }, [] { if (restartGame) restartGame(); });
			// Made last, so it is drawn over the console.
			suggestions = CreateWindowExW(0, L"LISTBOX", L"", WS_CHILD | WS_BORDER | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, 0, 0, 0, 0, parent,
				reinterpret_cast<HMENU>(static_cast<INT_PTR>(SuggestionsId)), instance, nullptr);
			SendMessageW(suggestions, WM_SETFONT, reinterpret_cast<WPARAM>(consoleFont), FALSE);
			// Dark scroll bars, as the settings page has them.
			for (const HWND box : { console, stats, suggestions }) SetWindowTheme(box, L"DarkMode_Explorer", nullptr);
		}

		LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
			switch (message) {
				case WM_CREATE:
					CreateChildren(hwnd);
					return 0;
				case WM_SIZE:
					if (wParam != SIZE_MINIMIZED) {
						clientWidth = LOWORD(lParam);
						clientHeight = HIWORD(lParam);
						Layout();
						if (placementReady && (wParam == SIZE_MAXIMIZED || wParam == SIZE_RESTORED)) SaveMaximized(wParam == SIZE_MAXIMIZED);
					}
					return 0;
				case WM_DRAWITEM: {
					const auto& item = *reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
					if (item.CtlID == ConsoleTabId || item.CtlID == StatsTabId || item.CtlID == SettingsTabId) {
						DrawTab(item);
						return TRUE;
					}
					break;
				}
				case WM_GETMINMAXINFO: {
					auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
					info->ptMinTrackSize = { Scale(720), Scale(420) };
					return 0;
				}
				case WM_ACTIVATE:
					if (LOWORD(wParam) != WA_INACTIVE && input != nullptr && shownTab == Tab::Console) SetFocus(input);
					else if (LOWORD(wParam) != WA_INACTIVE && shownTab == Tab::Stats && stats != nullptr) SetFocus(stats);
					else HideSuggestions();
					return 0;
				case WM_COMMAND:
					if (LOWORD(wParam) == InputId && HIWORD(wParam) == EN_CHANGE) {
						UpdateSuggestions();
						return 0;
					}
					if (LOWORD(wParam) == SuggestionsId && HIWORD(wParam) == LBN_SELCHANGE) {
						// Only a click changes it this way (the keys set it without a notice).
						CompleteSuggestion();
						return 0;
					}
					if ((LOWORD(wParam) == ConsoleTabId || LOWORD(wParam) == StatsTabId || LOWORD(wParam) == SettingsTabId) && HIWORD(wParam) == BN_CLICKED) {
						ShowTab(TabOf(LOWORD(wParam)));
						return 0;
					}
					if (LOWORD(wParam) == ResetId && HIWORD(wParam) == BN_CLICKED) {
						ResetStats();
						return 0;
					}
					if (LOWORD(wParam) == SendId && HIWORD(wParam) == BN_CLICKED) {
						SendTyped();
						SetFocus(input);
						return 0;
					}
					break;
				case WM_CTLCOLORSTATIC: {
					// Read-only boxes.
					const HDC dc = reinterpret_cast<HDC>(wParam);
					SetTextColor(dc, PanelText);
					SetBkColor(dc, PanelBackground);
					return reinterpret_cast<LRESULT>(panelBrush);
				}
				case WM_CTLCOLORLISTBOX: {
					const HDC dc = reinterpret_cast<HDC>(wParam);
					SetTextColor(dc, InputText);
					SetBkColor(dc, InputBackground);
					return reinterpret_cast<LRESULT>(inputBrush);
				}
				case WM_CTLCOLOREDIT: {
					const HDC dc = reinterpret_cast<HDC>(wParam);
					const bool box = reinterpret_cast<HWND>(lParam) == input;
					SetTextColor(dc, box ? InputText : PanelText);
					SetBkColor(dc, box ? InputBackground : PanelBackground);
					return reinterpret_cast<LRESULT>(box ? inputBrush : panelBrush);
				}
				case FlushMessage:
					Flush();
					return 0;
				case FinishedMessage:
					finished = true;
					gameRunning = false;
					finalCode = static_cast<unsigned long>(wParam);
					if (finalCode == 0) {
						DestroyWindow(hwnd);
						return 0;
					}
					Queue(PlainText, L"\r\nThe launcher is done (code " + std::to_wstring(finalCode)
						+ L"). This window stays open so you can read what happened; close it when you are done.\r\n");
					return 0;
				case WM_CLOSE:
					if (SettingsPage::HasChanges()) {
						const int answer = MessageBoxW(hwnd, L"Some settings are changed but not saved. Save them before closing?", Title, MB_YESNOCANCEL | MB_ICONQUESTION);
						if (answer == IDCANCEL) return 0;
						if (answer == IDYES && !SettingsPage::Save(false)) {
							ShowTab(Tab::Settings);
							return 0;
						}
					}
					if (gameRunning && !finished
						&& MessageBoxW(hwnd, L"Closing the launcher closes the game too. Close both?", Title, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) {
						return 0;
					}
					DestroyWindow(hwnd);
					return 0;
				case WM_DESTROY:
					window = nullptr;
					PostQuitMessage(0);
					return 0;
			}
			return DefWindowProcW(hwnd, message, wParam, lParam);
		}
	}

	bool LauncherWindow::Create(HINSTANCE instance, int show) {
		// Sharp text on scaled displays: sizes below follow the screen's DPI.
		SetProcessDPIAware();
		if (const HDC screen = GetDC(nullptr)) {
			dpi = GetDeviceCaps(screen, LOGPIXELSY);
			ReleaseDC(nullptr, screen);
		}
		windowBrush = CreateSolidBrush(WindowBackground);
		panelBrush = CreateSolidBrush(PanelBackground);
		inputBrush = CreateSolidBrush(InputBackground);
		WNDCLASSEXW windowClass{ sizeof(windowClass) };
		windowClass.style = CS_DBLCLKS;
		windowClass.lpfnWndProc = &WindowProc;
		windowClass.hInstance = instance;
		windowClass.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
		windowClass.hIconSm = windowClass.hIcon;
		windowClass.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)); // IDC_ARROW (the project is not UNICODE, so IDC_ARROW is the narrow one)
		windowClass.hbrBackground = windowBrush;
		windowClass.lpszClassName = ClassName;
		if (!RegisterClassExW(&windowClass)) return false;
		const HWND created = CreateWindowExW(0, ClassName, Title, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, Scale(1200), Scale(720),
			nullptr, nullptr, instance, nullptr);
		if (created == nullptr) return false;
		// A dark title bar to match (Windows 10 20H1 and later; ignored elsewhere).
		const BOOL dark = TRUE;
		DwmSetWindowAttribute(created, 20, &dark, sizeof(dark));
		// Maximized again when it was left so (not when Windows starts it minimized).
		const bool maximized = Config::GetString(MaximizedKey, "off") == "on";
		ShowWindow(created, maximized && show != SW_SHOWMINIMIZED && show != SW_MINIMIZE && show != SW_SHOWMINNOACTIVE ? SW_SHOWMAXIMIZED : show);
		UpdateWindow(created);
		placementReady = true;
		{
			std::lock_guard lock(pendingMutex);
			window = created;
			// Lines logged before the window was there.
			if (!pending.empty() || statsChanged) PostFlush();
		}
		return true;
	}

	namespace {
		// Middle-click scrolling (AutoScroll) in each tab's box. The console (a rich edit box) scrolls by pixels, so it
		// glides; a plain edit box only by lines, the pixels kept until they make one.
		int consoleCarry = 0;
		void ScrollConsole(int, int dy) {
			if (richConsole) {
				POINT position{};
				SendMessageW(console, EM_GETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&position));
				position.y = (std::max)(0L, position.y + dy);
				SendMessageW(console, EM_SETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&position));
				return;
			}
			const int line = (std::max)(1, MulDiv(consoleHalfPoints, dpi, 144) * 4 / 3);
			consoleCarry += dy;
			const int lines = consoleCarry / line;
			consoleCarry -= lines * line;
			if (lines != 0) SendMessageW(console, EM_LINESCROLL, 0, lines);
		}
		void ScrollStatsBy(int, int dy) { ScrollStats(statsScroll + dy); }
		bool BeginAutoScroll(HWND target) {
			if (target == nullptr) return false;
			if (target == console) {
				consoleCarry = 0;
				AutoScroll::Begin(&ScrollConsole, false);
			}
			else if (target == stats) AutoScroll::Begin(&ScrollStatsBy, false);
			else if (SettingsPage::OwnsWindow(target)) AutoScroll::Begin(&SettingsPage::ScrollBy, false);
			else return false;
			return true;
		}
	}

	int LauncherWindow::Run() {
		MSG message;
		while (GetMessageW(&message, nullptr, 0, 0) > 0) {
			if (AutoScroll::PreTranslate(message)) continue;
			if (message.message == WM_MBUTTONDOWN && BeginAutoScroll(message.hwnd)) continue;
			if (SettingsPage::PreTranslate(message)) continue;
			// The command box: Enter sends. With the suggestions shown, Up and Down choose one, Tab puts it in the box and
			// Escape closes the list; without them, Up and Down go through earlier commands.
			if (message.hwnd == input && message.message == WM_KEYDOWN) {
				const bool listed = SuggestionsShown();
				if (message.wParam == VK_RETURN) {
					SendTyped();
					continue;
				}
				if (message.wParam == VK_TAB) {
					if (listed) CompleteSuggestion();
					continue;
				}
				if (message.wParam == VK_ESCAPE && listed) {
					HideSuggestions();
					continue;
				}
				if (message.wParam == VK_UP || message.wParam == VK_DOWN) {
					if (listed) MoveSuggestion(message.wParam == VK_UP ? -1 : 1);
					else {
						History(message.wParam == VK_UP ? -1 : 1);
						// Not a list over a command brought back.
						HideSuggestions();
					}
					continue;
				}
			}
			TranslateMessage(&message);
			DispatchMessageW(&message);
		}
		return static_cast<int>(finalCode);
	}

	void LauncherWindow::AddText(int level, std::string_view text) { Queue(level, WindowsLines(Wide(text))); }

	void LauncherWindow::SetStats(std::string_view text) {
		std::wstring wide = WindowsLines(Wide(text));
		std::lock_guard lock(pendingMutex);
		pendingStats = std::move(wide);
		statsChanged = true;
		PostFlush();
	}

	void LauncherWindow::GameStarted() {
		finished = false;
		gameRunning = true;
	}

	void LauncherWindow::SetRestart(void (*restart)()) { restartGame = restart; }

	void LauncherWindow::Finished(unsigned long exitCode) {
		if (const HWND target = window.load()) PostMessageW(target, FinishedMessage, exitCode, 0);
	}
}
