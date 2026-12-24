#include "MenuCamera.h"
#include "Config.h"
#include "GameAddresses.h"
#include "HookManager.h"
#include "Logger.h"
#include "Memory.h"
#include "StringUtils.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <Windows.h>

namespace KeeperForge2 {
	namespace {
		// The camera 0x575A00 is given (cdecl (camera, light scale)): position (3 floats, tiles), then the rotation (9 floats, row
		// major, view to world; view x right, y down, z ahead), then the focal length and the viewport. World up is -z.
		constexpr std::size_t CameraFloats = 12;
		using DrawWorldFn = void(__cdecl*)(float* camera, std::uint32_t lightScale);
		DrawWorldFn originalDrawWorld = nullptr;

		bool enabled = false;
		// What the player has added to the menu's own camera: a move in the world (tiles), a turn about the world's up and a tilt
		// about the camera's right (radians), and how far ahead along the view (tiles).
		std::array<float, 3> offset{};
		float turn = 0.0f;
		float tilt = 0.0f;
		float ahead = 0.0f;
		std::atomic<std::int32_t> wheel{ 0 };
		std::atomic<bool> reset{ false };
		LARGE_INTEGER lastTime{};

		constexpr float MoveSpeed = 6.0f;
		constexpr float TurnSpeed = 1.6f;
		constexpr float WheelTiles = 1.5f;
		constexpr float FastFactor = 3.0f;
		constexpr float MostTilt = 1.2f;
		constexpr float MostDistance = 200.0f;

		// The 3D menu runs in a world of its own (the game component's routine with GameCfg's front end 3D flag set), so the
		// world pointer is not null there; the flag tells it from a level [verified: docs/game/coop-campaign.md].
		bool InMenu() { return Memory::Read<std::int32_t>(Game::Resolve(Game::Address::GameConfigFrontEnd3d)) != 0; }
		bool GameInFront() {
			DWORD process = 0;
			const auto window = GetForegroundWindow();
			return window != nullptr && GetWindowThreadProcessId(window, &process) != 0 && process == GetCurrentProcessId();
		}
		bool Held(int key) { return (GetAsyncKeyState(key) & 0x8000) != 0; }
		float Axis(int plusA, int plusB, int minusA, int minusB) {
			return (Held(plusA) || Held(plusB) ? 1.0f : 0.0f) - (Held(minusA) || Held(minusB) ? 1.0f : 0.0f);
		}

		// The keys and the wheel since the last frame.
		void ReadInput(const float* rotation) {
			LARGE_INTEGER now{}, frequency{};
			QueryPerformanceCounter(&now);
			QueryPerformanceFrequency(&frequency);
			const float seconds = lastTime.QuadPart == 0 ? 0.0f : std::clamp(static_cast<float>(now.QuadPart - lastTime.QuadPart) / static_cast<float>(frequency.QuadPart), 0.0f, 0.1f);
			lastTime = now;
			if (reset.exchange(false)) {
				offset = {};
				turn = tilt = ahead = 0.0f;
				wheel = 0;
			}
			const auto notches = wheel.exchange(0);
			if (!GameInFront()) return;
			const float speed = Held(VK_SHIFT) ? FastFactor : 1.0f;
			ahead = std::clamp(ahead + static_cast<float>(notches) / WHEEL_DELTA * WheelTiles * speed, -MostDistance, MostDistance);
			turn += Axis('E', 'E', 'Q', 'Q') * TurnSpeed * speed * seconds;
			tilt = std::clamp(tilt + Axis('R', VK_PRIOR, 'F', VK_NEXT) * TurnSpeed * speed * seconds, -MostTilt, MostTilt);
			const float forward = Axis('W', VK_UP, 'S', VK_DOWN);
			const float right = Axis('D', VK_RIGHT, 'A', VK_LEFT);
			if (forward == 0.0f && right == 0.0f) return;
			// Along the ground, by where the camera (with the player's turn) looks.
			const float c = std::cos(turn), s = std::sin(turn);
			auto flat = [&](float x, float y) {
				const float rx = c * x - s * y, ry = s * x + c * y;
				const float length = std::sqrt(rx * rx + ry * ry);
				return length > 1e-4f ? std::array<float, 2>{ rx / length, ry / length } : std::array<float, 2>{ 0.0f, 0.0f };
			};
			const auto ahead2 = flat(rotation[2], rotation[5]);
			const auto right2 = flat(rotation[0], rotation[3]);
			const float step = MoveSpeed * speed * seconds;
			offset[0] = std::clamp(offset[0] + (ahead2[0] * forward + right2[0] * right) * step, -MostDistance, MostDistance);
			offset[1] = std::clamp(offset[1] + (ahead2[1] * forward + right2[1] * right) * step, -MostDistance, MostDistance);
		}

		// The player's changes put on the menu's camera: turned about the world's up, tilted about its own right, moved.
		void Apply(float* camera) {
			float* m = camera + 3;
			const float c = std::cos(turn), s = std::sin(turn);
			// About -z (up): a turn to the right for a positive angle as seen from above.
			float turned[9];
			for (int column = 0; column < 3; ++column) {
				const float x = m[column], y = m[3 + column], z = m[6 + column];
				turned[column] = c * x - s * y;
				turned[3 + column] = s * x + c * y;
				turned[6 + column] = z;
			}
			// Tilt in view space: view = Rx(tilt) * view, so world = turned * Rx.
			const float ct = std::cos(tilt), st = std::sin(tilt);
			for (int row = 0; row < 3; ++row) {
				const float y = turned[row * 3 + 1], z = turned[row * 3 + 2];
				m[row * 3 + 0] = turned[row * 3 + 0];
				m[row * 3 + 1] = ct * y + st * z;
				m[row * 3 + 2] = -st * y + ct * z;
			}
			camera[0] += offset[0] + m[2] * ahead;
			camera[1] += offset[1] + m[5] * ahead;
			camera[2] += offset[2] + m[8] * ahead;
		}

		bool Changed() { return offset != std::array<float, 3>{} || turn != 0.0f || tilt != 0.0f || ahead != 0.0f; }

		void __cdecl DrawWorldDetour(float* camera, std::uint32_t lightScale) {
			if (!enabled || camera == nullptr || !InMenu()) {
				lastTime.QuadPart = 0;
				originalDrawWorld(camera, lightScale);
				return;
			}
			ReadInput(camera + 3);
			if (!Changed()) {
				originalDrawWorld(camera, lightScale);
				return;
			}
			float kept[CameraFloats];
			std::memcpy(kept, camera, sizeof(kept));
			Apply(camera);
			originalDrawWorld(camera, lightScale);
			std::memcpy(camera, kept, sizeof(kept));
		}
	}

	void MenuCamera::OnMouseWheel(std::int32_t delta) {
		if (enabled && delta != 0 && InMenu()) wheel += delta;
	}

	void MenuCamera::OnMiddleButton() {
		if (enabled && InMenu()) reset = true;
	}

	void MenuCamera::Install() {
		if (StringUtils::ToLower(Config::GetString("menu_camera", "on")) == "off") {
			Logger::Info("Menu camera: menu_camera is off.");
			return;
		}
		const auto target = Game::Resolve(Game::Address::EngineDrawWorld);
		// mov eax, [esp + 4]; push ebx; push esi; push edi; mov ecx, [eax]
		if (!Memory::Matches(target, { 0x8B, 0x44, 0x24, 0x04, 0x53, 0x56, 0x57, 0x8B, 0x08 })
			|| !HookManager::CreateHook(target, reinterpret_cast<void*>(&DrawWorldDetour), reinterpret_cast<void**>(&originalDrawWorld))
			|| !HookManager::EnableHook(target)) {
			HookManager::RemoveHook(target);
			Logger::Warning("Menu camera: unexpected game code, the main menu's camera cannot be moved.");
			return;
		}
		enabled = true;
		Logger::Info("Menu camera: on (WASD or arrows move, Q/E turn, R/F tilt, wheel in and out, middle click resets).");
	}
}
