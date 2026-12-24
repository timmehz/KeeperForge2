#include "AutoScroll.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <thread>
#include <dwmapi.h>
#include <cstdint>
#include <cstring>
#include <vector>

namespace KeeperForge2 {
	namespace {
		constexpr const wchar_t* MarkClass = L"KeeperForge2AutoScrollMark";
		// The sign's and the pointer's size: 56 pixels at 100% display scale (set by MakeMark), drawn on a grid of 32.
		int Side = 56;
		// Pointer this near the mark (pixels): no scrolling.
		constexpr int DeadZone = 10;
		// [user, 2026-12-18] The steps came from a 10 ms timer (Windows gives about every 15, unevenly, and none while a paint
		// waits), which looked laggy against the screen's refresh. Now a thread of its own waits for each refresh of the
		// screen (DwmFlush) and asks for one step then (TickMessage), so the box moves once a frame, in step with the screen.
		// Each step still moves by the time really gone since the last.
		constexpr UINT TickMessage = WM_APP + 0x51;
		std::atomic<unsigned> generation{ 0 };
		std::atomic<bool> tickWaiting{ false };
		// A press held this long ends with its release (scrolling while held); shorter, it stays (a click). [user,
		// 2026-12-18] A quick click with the pointer moved fast at once used to count as held (moved past the dead zone),
		// so the release ended it.
		constexpr ULONGLONG ClickMs = 350;

		enum Sign { Still, StillSideways, Up, Down, Left, Right, SignCount };
		HCURSOR cursors[SignCount]{};
		HWND mark = nullptr;
		bool active = false;
		bool sideways = false;
		ULONGLONG pressedAt = 0;
		POINT origin{};
		double carryX = 0.0, carryY = 0.0;
		LARGE_INTEGER lastTick{};
		LARGE_INTEGER frequency{};
		AutoScroll::ScrollFn scrollBox = nullptr;

		// ---- The signs, drawn here: a white disc with dark arrows (the mark, and the pointer while still), or a dark arrow
		// and dot with a white edge (the pointer while scrolling). Side x Side, premultiplied alpha.
		struct Picture {
			std::vector<std::uint32_t> pixels;
		};
		bool InTriangle(double x, double y, double ax, double ay, double bx, double by, double cx, double cy) {
			const auto side = [](double px, double py, double qx, double qy, double rx, double ry) { return (px - rx) * (qy - ry) - (qx - rx) * (py - ry); };
			const double d1 = side(x, y, ax, ay, bx, by), d2 = side(x, y, bx, by, cx, cy), d3 = side(x, y, cx, cy, ax, ay);
			const bool negative = d1 < 0 || d2 < 0 || d3 < 0, positive = d1 > 0 || d2 > 0 || d3 > 0;
			return !(negative && positive);
		}
		// An arrow's triangle pointing one way from the middle (16, 16 on the grid of 32), its tip `reach` away.
		bool InArrow(double x, double y, Sign way, double reach, double length, double halfWidth) {
			const double c = 16.0;
			double tipX = c, tipY = c, dirX = 0, dirY = 0;
			switch (way) {
				case Up: dirY = -1; break;
				case Down: dirY = 1; break;
				case Left: dirX = -1; break;
				case Right: dirX = 1; break;
				default: return false;
			}
			tipX += dirX * reach;
			tipY += dirY * reach;
			const double baseX = tipX - dirX * length, baseY = tipY - dirY * length;
			return InTriangle(x, y, tipX, tipY, baseX - dirY * halfWidth, baseY - dirX * halfWidth, baseX + dirY * halfWidth, baseY + dirX * halfWidth);
		}
		// How much of a pixel (0 to 1) a shape covers, from 4 by 4 samples, so the larger signs have smooth edges.
		template<typename Inside> double Cover(int x, int y, Inside inside) {
			const double toGrid = 32.0 / Side;
			int hits = 0;
			for (int sy = 0; sy < 4; ++sy) {
				for (int sx = 0; sx < 4; ++sx) hits += inside((x + (sx + 0.5) / 4.0) * toGrid, (y + (sy + 0.5) / 4.0) * toGrid) ? 1 : 0;
			}
			return hits / 16.0;
		}
		std::uint32_t Mix(std::uint32_t under, std::uint32_t over, double amount) {
			// Straight (not premultiplied) colors with alpha, over another.
			const auto channel = [&](int shift) {
				const double a = ((under >> shift) & 0xFF), b = ((over >> shift) & 0xFF);
				return static_cast<std::uint32_t>(a + (b - a) * amount + 0.5) << shift;
			};
			return channel(24) | channel(16) | channel(8) | channel(0);
		}
		Picture Draw(Sign sign) {
			Picture picture;
			picture.pixels.assign(static_cast<std::size_t>(Side) * Side, 0);
			const bool still = sign == Still || sign == StillSideways;
			const auto dark = [&](double gx, double gy) {
				if (std::hypot(gx - 16.0, gy - 16.0) <= 2.4) return true;
				if (still) {
					for (const Sign way : { Up, Down, Left, Right }) {
						if ((way == Left || way == Right) && sign != StillSideways) continue;
						if (InArrow(gx, gy, way, 11.0, 5.0, 4.0)) return true;
					}
					return false;
				}
				return InArrow(gx, gy, sign, 13.0, 7.0, 6.0);
			};
			// The white edge around the scrolling pointer's shape (about a grid pixel wide).
			const auto edge = [&](double gx, double gy) {
				for (int dy = -1; dy <= 1; ++dy) {
					for (int dx = -1; dx <= 1; ++dx) {
						if (dark(gx + dx * 1.2, gy + dy * 1.2)) return true;
					}
				}
				return false;
			};
			for (int y = 0; y < Side; ++y) {
				for (int x = 0; x < Side; ++x) {
					std::uint32_t color = 0;
					if (still) {
						color = Mix(color, 0xF0606060, Cover(x, y, [](double gx, double gy) { return std::hypot(gx - 16.0, gy - 16.0) <= 14.0; }));
						color = Mix(color, 0xF0F4F4F4, Cover(x, y, [](double gx, double gy) { return std::hypot(gx - 16.0, gy - 16.0) <= 12.8; }));
					}
					else color = Mix(color, 0xFFFFFFFF, Cover(x, y, edge));
					color = Mix(color, 0xFF202020, Cover(x, y, dark));
					picture.pixels[static_cast<std::size_t>(y) * Side + x] = color;
				}
			}
			return picture;
		}
		HBITMAP Bitmap(const Picture& picture) {
			BITMAPINFO info{};
			info.bmiHeader.biSize = sizeof(info.bmiHeader);
			info.bmiHeader.biWidth = Side;
			info.bmiHeader.biHeight = -Side;
			info.bmiHeader.biPlanes = 1;
			info.bmiHeader.biBitCount = 32;
			info.bmiHeader.biCompression = BI_RGB;
			void* bits = nullptr;
			const HBITMAP bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
			if (bitmap == nullptr || bits == nullptr) return bitmap;
			// Premultiplied, as cursors with alpha and layered windows take it.
			auto* out = static_cast<std::uint32_t*>(bits);
			for (std::size_t i = 0; i < picture.pixels.size(); ++i) {
				const std::uint32_t p = picture.pixels[i];
				const std::uint32_t a = p >> 24;
				const auto scale = [a](std::uint32_t c) { return c * a / 255; };
				out[i] = a << 24 | scale((p >> 16) & 0xFF) << 16 | scale((p >> 8) & 0xFF) << 8 | scale(p & 0xFF);
			}
			return bitmap;
		}
		HCURSOR MakeCursor(Sign sign) {
			const HBITMAP color = Bitmap(Draw(sign));
			const HBITMAP mask = CreateBitmap(Side, Side, 1, 1, nullptr);
			ICONINFO icon{ FALSE, static_cast<DWORD>(Side / 2), static_cast<DWORD>(Side / 2), mask, color };
			const HCURSOR cursor = CreateIconIndirect(&icon);
			DeleteObject(color);
			DeleteObject(mask);
			return cursor ? cursor : LoadCursorW(nullptr, MAKEINTRESOURCEW(32646)); // IDC_SIZEALL
		}

		Sign SignFor(int dx, int dy) {
			if (!sideways) dx = 0;
			if (std::abs(dx) <= DeadZone && std::abs(dy) <= DeadZone) return sideways ? StillSideways : Still;
			if (std::abs(dx) > std::abs(dy)) return dx < 0 ? Left : Right;
			return dy < 0 ? Up : Down;
		}
		// Pixels a second for how far the pointer is past the dead zone: slow near it, quicker the further away (about 300 a
		// second 50 pixels past it, 900 at 150).
		double Speed(int distance) {
			const int past = std::abs(distance) - DeadZone;
			if (past <= 0) return 0.0;
			const double speed = 2.0 * std::pow(static_cast<double>(past), 1.22);
			return distance < 0 ? -speed : speed;
		}
		void End() {
			if (!active) return;
			active = false;
			// The step thread stops at its next wait.
			++generation;
			if (mark) ShowWindow(mark, SW_HIDE);
			if (GetCapture() == mark) ReleaseCapture();
		}
		void Follow() {
			POINT point{};
			GetCursorPos(&point);
			const int dx = point.x - origin.x, dy = point.y - origin.y;
			SetCursor(cursors[SignFor(dx, dy)]);
		}
		void Tick() {
			POINT point{};
			GetCursorPos(&point);
			LARGE_INTEGER now{};
			QueryPerformanceCounter(&now);
			// The time really gone (at most a tenth of a second, after a stall).
			const double seconds = (std::min)(0.1, static_cast<double>(now.QuadPart - lastTick.QuadPart) / static_cast<double>(frequency.QuadPart));
			lastTick = now;
			carryX += sideways ? Speed(point.x - origin.x) * seconds : 0.0;
			carryY += Speed(point.y - origin.y) * seconds;
			const int moveX = static_cast<int>(carryX), moveY = static_cast<int>(carryY);
			carryX -= moveX;
			carryY -= moveY;
			if ((moveX != 0 || moveY != 0) && scrollBox) scrollBox(moveX, moveY);
			Follow();
		}
		LRESULT CALLBACK MarkProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
			switch (message) {
				case TickMessage:
					tickWaiting = false;
					// [user, 2026-12-18] A click while it scrolled was never seen: Windows hands out posted messages (these
					// steps) before mouse and keyboard input, and with a step taking about a frame the next was always
					// waiting. So a step waits while a click or key is waiting, and that goes first.
					if (active && HIWORD(GetQueueStatus(QS_MOUSEBUTTON | QS_KEY)) == 0) Tick();
					return 0;
				case WM_MOUSEMOVE:
					if (active) Follow();
					return 0;
				case WM_SETCURSOR:
					if (active) {
						Follow();
						return TRUE;
					}
					break;
				case WM_MBUTTONUP:
					if (active && GetTickCount64() - pressedAt >= ClickMs) End();
					return 0;
				case WM_LBUTTONDOWN:
				case WM_RBUTTONDOWN:
				case WM_MBUTTONDOWN:
				case WM_XBUTTONDOWN:
					End();
					return 0;
				case WM_CAPTURECHANGED:
					if (active && reinterpret_cast<HWND>(lParam) != window) End();
					return 0;
				case WM_MOUSEACTIVATE:
					return MA_NOACTIVATE;
				case WM_NCHITTEST:
					// Still the mark's own messages while it has the mouse.
					return HTCLIENT;
			}
			return DefWindowProcW(window, message, wParam, lParam);
		}
		bool MakeMark() {
			if (mark) return true;
			const HINSTANCE instance = GetModuleHandleW(nullptr);
			if (const HDC screen = GetDC(nullptr)) {
				Side = std::clamp(MulDiv(56, GetDeviceCaps(screen, LOGPIXELSY), 96), 40, 160);
				ReleaseDC(nullptr, screen);
			}
			WNDCLASSEXW windowClass{ sizeof(windowClass) };
			windowClass.lpfnWndProc = &MarkProc;
			windowClass.hInstance = instance;
			windowClass.lpszClassName = MarkClass;
			RegisterClassExW(&windowClass);
			mark = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, MarkClass, L"", WS_POPUP, 0, 0, Side, Side,
				nullptr, nullptr, instance, nullptr);
			for (int sign = 0; sign < SignCount; ++sign) cursors[sign] = MakeCursor(static_cast<Sign>(sign));
			return mark != nullptr;
		}
		// The round sign where the scrolling started.
		void ShowMark(bool withSideways) {
			const HBITMAP bitmap = Bitmap(Draw(withSideways ? StillSideways : Still));
			const HDC screen = GetDC(nullptr);
			const HDC dc = CreateCompatibleDC(screen);
			const HGDIOBJ old = SelectObject(dc, bitmap);
			POINT place{ origin.x - Side / 2, origin.y - Side / 2 };
			SIZE size{ Side, Side };
			POINT from{ 0, 0 };
			BLENDFUNCTION blend{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
			UpdateLayeredWindow(mark, screen, &place, &size, dc, &from, 0, &blend, ULW_ALPHA);
			SelectObject(dc, old);
			DeleteDC(dc);
			ReleaseDC(nullptr, screen);
			DeleteObject(bitmap);
			SetWindowPos(mark, HWND_TOPMOST, place.x, place.y, Side, Side, SWP_NOACTIVATE | SWP_SHOWWINDOW);
		}
	}

	void AutoScroll::Begin(ScrollFn scroll, bool canGoSideways) {
		End();
		if (!MakeMark()) return;
		GetCursorPos(&origin);
		scrollBox = scroll;
		sideways = canGoSideways;
		carryX = carryY = 0.0;
		QueryPerformanceFrequency(&frequency);
		QueryPerformanceCounter(&lastTick);
		pressedAt = GetTickCount64();
		active = true;
		ShowMark(sideways);
		SetCapture(mark);
		// One step a screen refresh, until it ends (or a newer one starts).
		const unsigned mine = ++generation;
		tickWaiting = false;
		std::thread([mine, window = mark] {
			while (generation == mine) {
				if (FAILED(DwmFlush())) Sleep(8);
				// One waiting at a time: a slow step is not followed by a burst.
				if (generation == mine && !tickWaiting.exchange(true)) PostMessageW(window, TickMessage, 0, 0);
			}
		}).detach();
		Follow();
	}

	bool AutoScroll::Active() { return active; }

	bool AutoScroll::PreTranslate(const MSG& message) {
		if (!active) return false;
		switch (message.message) {
			// [user, 2026-12-18] A second middle click did not stop it. With no button held, the capture only brings the mark
			// the clicks made over the mark itself; one anywhere else in the launcher went to the window under the pointer,
			// whose middle click started the scrolling again at once. So any click in the launcher while it scrolls ends it
			// here, and is used up (it does not also click what is under it).
			case WM_LBUTTONDOWN:
			case WM_RBUTTONDOWN:
			case WM_MBUTTONDOWN:
			case WM_XBUTTONDOWN:
			case WM_LBUTTONDBLCLK:
			case WM_RBUTTONDBLCLK:
			case WM_MBUTTONDBLCLK:
			case WM_XBUTTONDBLCLK:
			case WM_NCLBUTTONDOWN:
			case WM_NCRBUTTONDOWN:
			case WM_NCMBUTTONDOWN:
			case WM_NCXBUTTONDOWN:
				End();
				return true;
			case WM_KEYDOWN:
			case WM_SYSKEYDOWN:
			case WM_MOUSEWHEEL:
			case WM_MOUSEHWHEEL:
				End();
				// Escape only ends it; other keys and the wheel go on to do their own work too.
				return message.message == WM_KEYDOWN && message.wParam == VK_ESCAPE;
		}
		return false;
	}
}
