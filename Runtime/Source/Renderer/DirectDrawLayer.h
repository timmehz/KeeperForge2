#pragma once
#include "Backend.h"
#include "Renderer.h"
#include <Windows.h>
#include <ddraw.h>
#include <string>

// Our own DirectDraw and Direct3D 6, which the game uses instead of patch.dll's when a new renderer is chosen. It
// keeps every surface in memory (so the game can lock, blit and read them as it always did) and hands the 3D work
// and the picture to show to a Backend. See docs/game/renderer.md.
namespace KeeperForge2::Render::Layer {
	// Checks that the API can run here (on a hidden window) and makes it the one the layer starts with. Returns false
	// if it cannot.
	bool Select(Api api);
	// The game's DirectDrawCreate and DirectDrawEnumerateA (its import table points at these).
	HRESULT WINAPI DirectDrawCreate(GUID* guid, LPDIRECTDRAW* directDraw, IUnknown* outer);
	HRESULT WINAPI DirectDrawEnumerateA(LPDDENUMCALLBACKA callback, LPVOID context);
	// True once the game has made its DirectDraw through the layer.
	bool IsInUse();
	// The API drawing now (the selected one until the game's window is known).
	Api Current();
	// Changes the API while the game runs: the picture and every texture are kept and handed to the new one. Returns
	// false (keeping the old one) if the new one cannot start.
	bool Switch(Api api);
	// Videos: stretch the picture over the whole window instead of keeping its shape.
	void SetStretch(bool stretch);
	// Videos: only the film's area of the screen is shown while this is set (see Renderer::SetVideoArea).
	void SetVideoArea(Renderer::VideoAreaFn area);
	// Bars drawn over each game frame (see Renderer::SetOverlay).
	void SetOverlay(Renderer::OverlayFn overlay);
	// Boxes drawn over each game frame (see Renderer::SetOverlayRects).
	void SetOverlayRects(Renderer::OverlayRectsFn rects);
	// A point in a window's client area to the same point on a picture of this size. Where the layer shows the picture
	// when it is its window, otherwise the picture is taken to fill the window.
	void WindowPointToPicture(HWND handle, std::int32_t pictureWidth, std::int32_t pictureHeight, std::int32_t& x, std::int32_t& y);
	// Wait for the vertical blank when showing a frame (frame_rate: vsync).
	void SetVsync(bool vsync);
	// window_mode: borderless puts the game's window over its whole monitor with no frame, and leaves it there when the game
	// loses focus; full screen (false) minimizes it then, as patch.dll does.
	void SetBorderless(bool borderless);
	// window_mode: windowed (ported from Flame: control_windowed_mode, remember_window_location_and_size). The game's window
	// gets a frame and can be moved, resized and maximized; place is where it opens (its outer rectangle; empty = 5/6 of
	// the monitor, centered), and placeChanged is told each new place the player gives it. Like borderless, it is not
	// minimized when the game loses focus.
	void SetWindowed(const RECT& place, void (*placeChanged)(const RECT& place));
	bool IsWindowed();
	// wireframe_key: this virtual key (0 = none) switches the 3D draws between filled and wireframe.
	void SetWireframeKey(unsigned int virtualKey);
	// anti_aliasing: what the backends started from now on use (the hidden test window never gets any).
	void SetAntiAliasing(const AntiAliasing& value);
	// ui_anti_aliasing: how much of FXAA or SMAA the panels, menus and text drawn over the 3D world get, 0 to 100 percent
	// (the world gets all of it). Takes effect at once.
	void SetUiAntiAliasing(std::uint32_t percent);
	// crt_effect: an old CRT screen's look over the whole picture, the last pass before it is shown. For the backends started
	// from now on (not the hidden test window).
	void SetCrtEffect(const CrtSettings& value);
	// bloom: the bright parts of the 3D world spread into a soft glow, laid over it at the end of its scene (before the 2D
	// panels and text). Takes effect at once.
	void SetBloom(const BloomConfig& value);
	// ambient_occlusion: the 3D world darkened where it is closed in, worked out from the depth buffer (GTAO) and laid over
	// it at the end of its scene (before the 2D panels and text); off while the ray tracer's own is on. Takes effect at once.
	void SetAmbientOcclusion(const AoConfig& value);
	// texture_filtering: the game's textures get mip levels (mipmaps), and linear sampling takes up to anisotropy samples
	// along a slanted view (1 = none). For the backends started from now on.
	void SetTextureFiltering(bool mipmaps, std::uint32_t anisotropy);
	// model_smoothing: the 3D world's round shapes made rounder, each curved edge cut into segments pieces (2 to 4; 0 off).
	// See ModelSmoothing.h.
	void SetModelSmoothing(std::uint32_t segments);
	// highlight_bulge: highlights and selections over smoothed models and walls follow the rounded shape and stand this many
	// pixels (at 1080 lines, scaled to the frame) outside it; 0 off (drawn as the game gives them).
	void SetHighlightBulge(float pixels);
	// fog_smoothing: the fog of war's blocks get soft banks toward seen ground and low lumps on top, and its dark lid is
	// evened out and fades at its edges (FogShaping.h). Needs model_smoothing (its detail sets how fine).
	void SetFogSmoothing(bool on);
	// texture_upscale: the 3D world's textures made factor times larger (2, 4 or 8; 1 off) by our own filter on a thread of
	// its own, used once ready (TextureUpscale.h).
	void SetTextureUpscale(std::uint32_t factor);
	// renderer_process: draw through the 64-bit renderer process (KeeperForge2Renderer.exe beside KeeperForge2.dll,
	// RemoteBackend.h) instead of in the game's process; for backends started from now on.
	void SetRendererProcess(bool on);
	// The game is ending (the runtime's shutdown): a renderer process is asked to stop.
	void Shutdown();
	// A picture file saved over as PNG by the renderer process, on a thread of its own there (Backend::ConvertPictureToPng),
	// which logs "<label> saved". False when there is no renderer process to do it: the caller does it itself.
	bool ConvertPictureElsewhere(const std::wstring& path, const std::string& label);
	// gpu_blits: the game's blits onto and out of the frame done by the graphics card, and its whole-frame clears (off:
	// both done in memory, the frame read back; "clears": only the clears on the card).
	void SetGpuBlits(bool blits, bool clears);
	// ray_tracing: the 3D scene traced and laid over the frame, with backends that can (docs/game/ray-tracing.md);
	// occlusion, shadows, reflections and bounce: its parts (ray_tracing_occlusion, ray_tracing_shadows,
	// ray_tracing_reflections, ray_tracing_bounce); divisor: the traced pictures are the frame's size divided by this
	// (ray_tracing_quality).
	// rate: traces a second at most (0: every frame); frames between show the last result.
	void SetRayTracing(bool on, bool occlusion, bool shadows, bool reflections, bool bounce, std::uint32_t divisor, std::uint32_t rate);
	// bump_mapping: 0 off, 1 du/dv, 2 du/dv with luminance. Before the game's display starts: with it on, the bump texture
	// formats are offered and bump surfaces can be made.
	void SetBumpMapping(int mode);
}
