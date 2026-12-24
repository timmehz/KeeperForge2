#pragma once
#include <cstddef>
#include <cstdint>
namespace KeeperForge2 {
	// Chooses what draws the game: the original Direct3D (through patch.dll), or DirectX 11, DirectX 12 or Vulkan
	// through our own DirectDraw (Runtime/Source/Renderer). Set by "renderer" in config.yml. See docs/game/renderer.md.
	class Renderer {
		public:
			// While Windows starts the game's DLLs, when KeeperForge2 is loaded among them (the launcher does this): every
			// DLL is in memory but none has started. Keeps DDrawCompat (the game folder's ddraw.dll) from starting when
			// one of our renderers is chosen (the launcher passes the choice in KEEPERFORGE2_RENDERER).
			static void BeforeDllsStart();
			// Before the game makes its DirectDraw (it does at its first screen setup).
			static void Install();
			// The settings it takes while the game runs, read again from config.yml (ConfigReload): ambient_occlusion and
			// bloom with their strengths, highlight_bulge, and ray_tracing's parts (ray_tracing itself at the next start).
			static void ApplyLiveSettings();
			// True when one of our renderers draws the game.
			static bool IsActive();
			// True once Install has pointed the game at our DirectDraw, before the game has made it (IsActive turns true
			// only then). Our DirectDraw is what watches the game's window (its messages), so this is known early.
			static bool IsChosen();
			// window_mode: windowed (a framed window the player moves and resizes).
			static bool IsWindowed();
			// Videos: stretch the picture over the whole window instead of keeping its shape.
			static void SetStretch(bool stretch);
			// Videos: where the film is on the screen (in screen pixels) and the film's own shape (width / height).
			struct VideoArea {
				std::int32_t left;
				std::int32_t top;
				std::int32_t width;
				std::int32_t height;
				double shape;
			};
			// Asked each time the screen is shown; false while the film's place is not known yet.
			using VideoAreaFn = bool(*)(std::uint32_t screenWidth, std::uint32_t screenHeight, VideoArea& area);
			// While set, only the film's area of the screen is shown, scaled to the window (whole window when
			// stretching, else in the film's shape). nullptr when the video ends.
			static void SetVideoArea(VideoAreaFn area);
			// Bars drawn over the game (our renderers only), on the left above the map, the first lowest: what a possessed creature
			// needs (hunger, sleep). icon: 1 hunger (a drumstick), 2 sleep (Zz); fill 0 to 1; color 0xAARRGGBB.
			struct OverlayBar {
				std::uint8_t icon;
				float fill;
				std::uint32_t color;
			};
			// Asked each time a game frame is shown: fills up to max bars and returns how many (0 for none).
			using OverlayFn = std::size_t(*)(OverlayBar* bars, std::size_t max);
			static void SetOverlay(OverlayFn overlay);
			// Solid boxes drawn over each finished frame (our renderers only), in the game's screen pixels (0xAARRGGBB): the
			// lines WorkerPanel took off the creature panel's pictures. Asked each time a frame is shown; returns how many.
			struct OverlayRect {
				float left;
				float top;
				float right;
				float bottom;
				std::uint32_t color;
			};
			using OverlayRectsFn = std::size_t(*)(OverlayRect* rects, std::size_t max);
			static void SetOverlayRects(OverlayRectsFn rects);
			// A point in the window's client area to the same point on the game's screen, whatever draws the game.
			static void WindowPointToScreen(void* window, std::int32_t screenWidth, std::int32_t screenHeight, std::int32_t& x, std::int32_t& y);
	};
}
