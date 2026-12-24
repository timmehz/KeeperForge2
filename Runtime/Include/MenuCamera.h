#pragma once
#include <cstdint>
namespace KeeperForge2 {
	// [user, 2026-12-23] The main menu's 3D view moved by the player: WASD or the arrow keys move, Q and E turn, R and F (or Page
	// Up and Page Down) tilt, the mouse wheel goes in and out, Shift is faster, a middle click puts it back. Only this computer's
	// view, only while no level is loaded (menu_camera). docs/game/menu-camera.md.
	class MenuCamera {
		public:
			static void Install();
			static void OnMouseWheel(std::int32_t delta);
			static void OnMiddleButton();
	};
}
