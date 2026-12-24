#include "DirectDrawLayer.h"
#include "DrawShaper.h"
#include "TextureUpscale.h"
#include "RemoteBackend.h"
#include "RayScene.h"
#include "ModelDetail.h"
#include "RayTracing.h"
#include "WidescreenCamera.h"
#include "BackgroundRunning.h"
#include "GameFixes.h"
#include "WindowsMouse.h"
#include "CrashHandler.h"
#include "Logger.h"
#include <Windows.h>
#include <ddraw.h>
#include <d3d.h>
#include <algorithm>
#include <cmath>
#include <utility>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// How the game uses DirectDraw and Direct3D 6 (the same calls patch.dll's wrapper answers, see docs/game/renderer.md):
// - DirectDraw 1 makes the screen (a primary surface with one back buffer), plain surfaces and the depth buffer;
//   DirectDraw 2 is asked for FourCC (video) surfaces; DirectDraw 4 makes the textures.
// - The back buffer is the 3D render target. The game draws 3D into it, then locks it and blits its panels onto it,
//   then flips. It sometimes draws straight onto the primary surface too.
// - Direct3D 3 makes one device on the back buffer and draws indexed triangle lists of pre-transformed vertices.
// So every surface lives in memory here. The back buffer also lives in the backend (the frame): whichever copy was
// changed last is the right one, and the other is brought up to date only when it is needed.
namespace KeeperForge2::Render::Layer {
	namespace {
		std::recursive_mutex layerMutex;
		// Which thread holds the lock and since when, for the hang watchdog (StartWatchdog).
		std::atomic<DWORD> lockOwner = 0;
		std::atomic<ULONGLONG> lockSince = 0;
		thread_local int lockDepth = 0;
		class Guard {
			public:
				explicit Guard(std::recursive_mutex& mutex) : mutex(mutex) {
					mutex.lock();
					if (lockDepth++ == 0) {
						lockSince = GetTickCount64();
						lockOwner = GetCurrentThreadId();
					}
				}
				~Guard() {
					if (--lockDepth == 0) lockOwner = 0;
					mutex.unlock();
				}
				Guard(const Guard&) = delete;
				Guard& operator=(const Guard&) = delete;
			private:
				std::recursive_mutex& mutex;
		};

		Api selectedApi = Api::D3D11;
		std::unique_ptr<Backend> backend;
		// renderer_process: the renderer process started as soon as the game's window is there (StartRendererEarly), its
		// API starting while the game sets up; StartBackend takes it when the game first draws.
		std::unique_ptr<Backend> earlyBackend;
		Api earlyApi = Api::D3D11;
		HWND earlyWindow = nullptr;
		// When the game closes, the backend is left for Windows to clean up: by the time static objects are destroyed
		// the game's window is gone and the graphics drivers may already be unloading (destroying it there crashed).
		// Declared after backend, so it runs first.
		struct LeaveBackendAtExit {
			~LeaveBackendAtExit() {
				static_cast<void>(backend.release());
				static_cast<void>(earlyBackend.release());
			}
		} leaveBackendAtExit;
		bool backendFailed = false;
		bool inUse = false;
		HWND window = nullptr;
		std::uint32_t modeWidth = 640;
		std::uint32_t modeHeight = 480;
		bool stretch = false;
		Renderer::VideoAreaFn videoArea = nullptr;
		bool videoAreaLogged = false;
		Renderer::OverlayFn overlay = nullptr;
		Renderer::OverlayRectsFn overlayRects = nullptr;
		// The overlay's icons, made on the backend that draws them (0: not made for this backend yet).
		std::uint32_t overlayIcons[3]{};
		bool vsync = false;
		bool depthClearPending = true;
		// config.yml gpu_blits: blits onto and out of the frame done on the card, and the shown frame kept there at a flip
		// (gpuBlits); whole-frame clears done on the card (gpuClears). "clears" keeps only the clears, "off" neither.
		bool gpuBlits = true;
		bool gpuClears = true;
		// config.yml ray_tracing, and its parts ray_tracing_occlusion and ray_tracing_shadows (RayScene.h,
		// docs/game/ray-tracing.md).
		bool rayTracing = false;
		bool rayOcclusion = true;
		bool rayShadows = true;
		bool rayReflections = true;
		bool rayBounce = true;
		// ray_tracing_quality: the traced pictures are the frame's size divided by this (high 2, medium 3, low 4).
		std::uint32_t rayDivisor = 3;
		// config.yml ray_tracing_rate: traces a second at most (0: every frame); frames between show the last result.
		std::uint32_t rayRate = 30;
		// config.yml texture_filtering: the game's textures get mip levels (textureMipmaps, made here by HalveMip), and the
		// backends' linear samplers take up to textureAnisotropy samples along a slanted view (1 = none).
		bool textureMipmaps = true;
		std::uint32_t textureAnisotropy = 16;
		// config.yml model_smoothing: how many pieces a curved edge of the 3D world is cut into (ModelSmoothing.h); 0 off.
		std::uint32_t smoothingSegments = 3;
		// config.yml highlight_bulge: how far (pixels at 1080 lines) highlights over models and walls stand out; 0 off.
		float highlightBulge = 2.0f;
		// config.yml fog_smoothing: the fog of war's blocks given soft banks and lumps, its lid evened out (FogShaping.h).
		bool fogSmoothing = true;
		// The view's zoom: how many pixels a tile takes at the middle of the view, scaled to a 1080 line frame (0 not known).
		// model_detail auto and fog shaping's grid follow it. From the engine's camera as it drew the last frame: the ray
		// through the view's middle meets the floor (height 1, world z -1) at distance t, and a tile there is focal / t
		// pixels wide.
		float viewTilePixels = 0.0f;
		bool viewScaleLogged = false;
		// Fog shaping's grid (pieces an edge) for this zoom: model_smoothing's plus one up close, two when zoomed out
		// (the lumps and banks are a few pixels there), and far out only the corners moved (a tile is a few pixels; zoomed
		// out over a busy dungeon shaping took 11 to 19 ms a frame in the renderer process). The same for every draw of a
		// frame, so shared edges still match.
		constexpr float ShapingFarPixels = 40.0f;
		std::uint32_t FogSegmentsForView(std::uint32_t full) {
			if (viewTilePixels <= 0.0f || viewTilePixels >= 100.0f) return full;
			if (viewTilePixels >= ShapingFarPixels) return (std::min)(full, 2u);
			return 1;
		}
		// Model smoothing's pieces for this zoom: model_smoothing's up close, the fewest (2) from 100 pixels a tile down,
		// and none far out (a creature is a few pixels tall there; its highlights then go unrounded too, as the shape
		// under them).
		std::uint32_t ModelSegmentsForView(std::uint32_t full) {
			if (full == 0 || viewTilePixels <= 0.0f || viewTilePixels >= 100.0f) return full;
			if (viewTilePixels >= ShapingFarPixels) return (std::min)(full, 2u);
			return 0;
		}
		// config.yml renderer_process: the backends run in KeeperForge2Renderer.exe (64-bit) instead of the game's process.
		bool rendererProcess = false;
		// config.yml texture_upscale: how many times larger the world's textures are made (TextureUpscale.h); 1 off.
		std::uint32_t upscaleFactor = 2;
		bool upscaleLogged = false;
		// Model smoothing and fog shaping (RendererShaping's DrawShaper): done here when drawing in the game's process; with
		// the renderer process, each draw is handed to it to shape (Backend::DrawShaped), with the fog's tile grid sent
		// whenever it changed (the copy last sent, and the grid's version then; cleared for a new backend).
		DrawShaper drawShaper{ "Renderer: " };
		std::vector<std::uint8_t> sentFogGrid;
		std::uint32_t sentFogGridVersion = 0;
		bool shapingHandedLogged = false;

		// HalveMip (the next mip level of a picture) is RendererCore's (TextureUpscale.h): the renderer process makes mip levels too.

		// ---- Frame timing, for the log: where a frame's time goes. Reading the frame back from the graphics card
		// waits for all the 3D work so far, so it is the cost to watch; every 10 s one line sums it up.
		// Copy: a surface whose picture was only on the card (CopyFrameOnCard) read back for the game.
		enum class ReadCause { Lock, Blit, Clear, Other, Screen, Copy, Count };
		ReadCause readCause = ReadCause::Other;
		struct FrameStats {
			std::int64_t start = 0;
			std::int64_t lastFrame = 0;
			std::uint32_t frames = 0;
			double slowestMs = 0;
			std::uint32_t slowFrames = 0;
			std::uint32_t reads = 0;
			std::uint32_t areaReads = 0;
			double readMs = 0;
			std::uint32_t readsBy[static_cast<int>(ReadCause::Count)]{};
			std::uint32_t uploads = 0;
			double uploadMs = 0;
			std::uint32_t gpuClears = 0;
			std::uint32_t gpuBlits = 0;
			std::uint32_t blitUploads = 0;
			std::uint32_t gpuCopies = 0;
			double presentMs = 0;
			std::uint32_t width = 0;
			std::uint32_t height = 0;
		};
		FrameStats frameStats;
		std::int64_t Ticks() {
			LARGE_INTEGER now{};
			QueryPerformanceCounter(&now);
			return now.QuadPart;
		}
		double TicksToMs(std::int64_t ticks) {
			static const std::int64_t rate = [] {
				LARGE_INTEGER frequency{};
				QueryPerformanceFrequency(&frequency);
				return frequency.QuadPart;
			}();
			return static_cast<double>(ticks) * 1000.0 / static_cast<double>(rate);
		}
		void ReadFrameTimed(void* pixels, std::uint32_t pitch) {
			const std::int64_t started = Ticks();
			backend->ReadFrame(pixels, pitch);
			frameStats.readMs += TicksToMs(Ticks() - started);
			++frameStats.reads;
			++frameStats.readsBy[static_cast<int>(readCause)];
		}
		void UploadFrameTimed(const void* pixels, std::uint32_t pitch) {
			const std::int64_t started = Ticks();
			backend->UploadFrame(pixels, pitch);
			frameStats.uploadMs += TicksToMs(Ticks() - started);
			++frameStats.uploads;
		}
		// After each frame is shown (not the menus' screens).
		void CountShownFrame(std::uint32_t width, std::uint32_t height, double presentMs) {
			const std::int64_t now = Ticks();
			FrameStats& stats = frameStats;
			stats.presentMs += presentMs;
			if (stats.start == 0 || width != stats.width || height != stats.height) {
				stats = {};
				stats.start = stats.lastFrame = now;
				stats.width = width;
				stats.height = height;
				return;
			}
			const double frameMs = TicksToMs(now - stats.lastFrame);
			stats.lastFrame = now;
			++stats.frames;
			stats.slowestMs = (std::max)(stats.slowestMs, frameMs);
			// Longer than one and a half frames at 60 fps: a visible stutter.
			if (frameMs > 25.0) ++stats.slowFrames;
			const double elapsedMs = TicksToMs(now - stats.start);
			if (elapsedMs < 10000.0 || stats.frames == 0) return;
			const double frames = stats.frames;
			const auto& by = stats.readsBy;
			char text[640];
			std::snprintf(text, sizeof(text),
				"Renderer: %ux%u, last %.0f s: %u frames (%.1f fps), slowest %.1f ms, %u over 25 ms. Per frame: %.2f read backs (%.2f ms; lock %u, blit %u, "
				"clear %u, other %u, screen %u, copy %u in all; %u of them only an area), %.2f uploads (%.2f ms), %.2f clears, %.2f blits and %.2f copies "
				"out of the frame on the graphics card (%.2f blit pictures uploaded), present %.2f ms.",
				stats.width, stats.height, elapsedMs / 1000.0, stats.frames, frames * 1000.0 / elapsedMs, stats.slowestMs, stats.slowFrames, stats.reads / frames,
				stats.readMs / frames, by[0], by[1], by[2], by[3], by[4], by[5], stats.areaReads, stats.uploads / frames, stats.uploadMs / frames,
				stats.gpuClears / frames, stats.gpuBlits / frames, stats.gpuCopies / frames, stats.blitUploads / frames, stats.presentMs / frames);
			Logger::Debug(text);
			stats = {};
			stats.start = stats.lastFrame = now;
			stats.width = width;
			stats.height = height;
		}

		void LogUnused(const char* name) {
			static std::mutex loggedMutex;
			static std::set<std::string> logged;
			std::lock_guard lock(loggedMutex);
			if (logged.insert(name).second) Logger::Debug(std::string("Renderer: the game called ") + name + ", which the renderer does not support.");
		}
#define KF_UNUSED(name) { LogUnused(name); return DDERR_UNSUPPORTED; }

		// ---- Bump mapping (bump_mapping in config.yml): 0 off, 1 du/dv, 2 du/dv with luminance. Set before the game's
		// display starts. When on, two 16-bit bump texture formats are offered as well, and their surfaces are kept as the
		// game writes them and turned into 32-bit texels when sent to the card (du, dv + 128 in red and green,
		// luminance in blue).
		int bumpMode = 0;
		enum class Bump : std::uint8_t { None, DuDv, DuDvLuminance };
		// L6V5U5: du in bits 0-4, dv in 5-9, luminance in 10-15. V8U8: du in the low byte, dv in the high one.
		void FillBumpFormat(DDPIXELFORMAT& format, Bump bump) {
			std::memset(&format, 0, sizeof(format));
			format.dwSize = sizeof(DDPIXELFORMAT);
			format.dwFlags = DDPF_BUMPDUDV | (bump == Bump::DuDvLuminance ? DDPF_BUMPLUMINANCE : 0);
			format.dwBumpBitCount = 16;
			format.dwBumpDuBitMask = bump == Bump::DuDvLuminance ? 0x001F : 0x00FF;
			format.dwBumpDvBitMask = bump == Bump::DuDvLuminance ? 0x03E0 : 0xFF00;
			format.dwBumpLuminanceBitMask = bump == Bump::DuDvLuminance ? 0xFC00 : 0;
		}
		// One 16-bit bump texel as the card reads it (0xAARRGGBB): RendererCore's (Backend.h), which the renderer process uses too.
		std::uint32_t BumpTexel(std::uint16_t value, Bump bump) { return Render::BumpTexel(value, bump == Bump::DuDvLuminance); }

		// ---- Pixel formats: everything is 32-bit, as patch.dll offers it.
		void FillPixelFormat(DDPIXELFORMAT& format, bool alpha) {
			std::memset(&format, 0, sizeof(format));
			format.dwSize = sizeof(DDPIXELFORMAT);
			format.dwFlags = DDPF_RGB | (alpha ? DDPF_ALPHAPIXELS : 0);
			format.dwRGBBitCount = 32;
			format.dwRBitMask = 0x00FF0000;
			format.dwGBitMask = 0x0000FF00;
			format.dwBBitMask = 0x000000FF;
			format.dwRGBAlphaBitMask = alpha ? 0xFF000000 : 0;
		}
		// Copies a structure the game passed with its own dwSize: only as much as both sides have, dwSize kept.
		template<typename T> void CopyOut(void* destination, const T& source) {
			auto* out = static_cast<std::uint8_t*>(destination);
			DWORD size = 0;
			std::memcpy(&size, out, sizeof(DWORD));
			const DWORD count = std::min<DWORD>(size, sizeof(T));
			std::memcpy(out, &source, count);
			if (count >= sizeof(DWORD)) std::memcpy(out, &size, sizeof(DWORD));
		}

		class SurfaceObject;
		class DeviceObject;
		SurfaceObject* primary = nullptr;
		SurfaceObject* renderTarget = nullptr;
		std::unordered_set<SurfaceObject*> textures;
		// What the window shows now, to show it again after switching APIs.
		PresentSource lastPresent = PresentSource::Frame;

		bool EnsureBackend();
		void StartRendererEarly();
		void UpdateViewScale();
		// Ray tracing: a solid draw's triangles kept for the frame's scene; at the end of the scene, the scene traced and
		// its ambient occlusion laid over the frame; a scene never ended dropped before the frame is shown.
		float RayMaterialFor(const DrawState& state, std::uint32_t triangleCount);
		void RayAdd(const Vertex* vertices, std::uint32_t vertexCount, const std::uint16_t* indices, std::uint32_t indexCount, float material);
		void RayFinishScene();
		void RayDropScene();
		// Bloom: the glow of a scene's world laid over the frame at its end, before the 2D panels and text.
		void BloomWorld();
		bool bloomWorldDrawn = false;
		// ui_anti_aliasing: the finished world kept by the backend, to tell the 2D panels and text drawn after it from it. The
		// amount is handed to the backend when it changed (uiSmoothingSent; below 0 for a new backend).
		void KeepWorldForUi();
		void SendUiSmoothing();
		float uiSmoothing = 0.8f;
		float uiSmoothingSent = -1.0f;
		// Screen-space ambient occlusion: a few of the world's triangles kept as it is drawn (to learn how its depth turns
		// into distance, and its scale), then the occlusion laid over the frame at the scene's end.
		void AoSample(const Vertex* vertices, std::uint32_t vertexCount, const std::uint16_t* indices, std::uint32_t indexCount);
		void AoWorld();
		void AoForget();
		void MoveToWindow();
		void PresentFrame();
		void PresentSurface(SurfaceObject* surface);
		// A fill of the whole frame (surface is the 3D render target) done by the graphics card. False when it cannot
		// be (another surface, no backend), and the fill is then done in memory.
		bool ClearOnCard(SurfaceObject* surface, std::uint32_t color);
		// A blit onto the frame (target is the 3D render target) drawn by the graphics card, so the frame is not read
		// back. False when it cannot be, and the blit is then done in memory as before.
		bool BlitOnCard(SurfaceObject* target, SurfaceObject* source, const RECT& from, const RECT& to, bool keyed, std::uint32_t keyLow, std::uint32_t keyHigh);
		// A blit out of the frame (source is the 3D render target, only up to date on the card) into a whole surface,
		// done on the card: the surface's picture then lives in its blitTexture (cardOnly) until the game uses it some
		// other way. False when it cannot be (keyed, stretched, not the whole surface...): the frame is read back then.
		bool CopyFrameOnCard(SurfaceObject* target, SurfaceObject* source, const RECT& from, const RECT& to, bool keyed);
		// Surfaces with a blitTexture, to forget them when the backend changes.
		std::unordered_set<SurfaceObject*> blitSources;

		// ---- Surfaces. One object answers as IDirectDrawSurface (1 and 2), IDirectDrawSurface4 and
		// IDirect3DTexture2; DirectDraw 1 hands out version 2's table, which starts with version 1's.
		enum class Kind { Primary, BackBuffer, Plain, Texture, ZBuffer };
		constexpr std::uint32_t SurfaceMagic = 0x4B465331;

		class SurfaceObject final : public IDirectDrawSurface2, public IDirectDrawSurface4, public IDirect3DTexture2 {
			public:
				std::uint32_t magic = SurfaceMagic;
				Kind kind;
				std::uint32_t width;
				std::uint32_t height;
				DWORD caps;
				bool alpha;
				// A bump texture: its texels are 16-bit (the first half of pixels, rows of width * 2 bytes).
				Bump bump = Bump::None;
				std::vector<std::uint32_t> pixels;
				ULONG references = 1;
				SurfaceObject* attachedBack = nullptr;
				SurfaceObject* attachedDepth = nullptr;
				bool colorKey = false;
				std::uint32_t colorKeyLow = 0;
				std::uint32_t colorKeyHigh = 0;
				// Textures: the backend's copy, and whether the memory copy changed since it was made.
				std::uint32_t gpuTexture = 0;
				bool gpuDirty = true;
				// How many mip levels gpuTexture has (texture_filtering; 1 for none).
				std::uint32_t gpuLevels = 1;
				// texture_upscale: how many times larger gpuTexture is than the picture (1 as it is); where the sharper copy
				// stands (None: not asked; Waiting: its key is with the worker; Done: gpuTexture is it; Never: not for this
				// one), its key and factor, how often the game changed the picture after it was asked, and draws spent waiting.
				enum class Upscale : std::uint8_t { None, Waiting, Done, Never };
				std::uint32_t gpuScale = 1;
				Upscale upscale = Upscale::None;
				std::uint64_t upscaleKey = 0;
				std::uint32_t upscaleFactor = 1;
				std::uint32_t upscaleChanges = 0;
				std::uint32_t upscaleWaits = 0;
				// The render target: which copy is up to date.
				bool cpuCurrent = true;
				bool gpuCurrent = false;
				// The primary: it shows this surface, whose memory copy is only taken when the primary is used.
				SurfaceObject* mirror = nullptr;
				// The primary: the picture last flipped to is kept on the card (Backend::SaveShownFrame) and is only read
				// into memory if the primary is used.
				bool shownOnCard = false;
				// Any surface blitted onto the frame on the card (BlitOnCard): the backend's copy of its memory picture,
				// with the color key it was made for (keyed pixels transparent), and whether the memory copy changed.
				std::uint32_t blitTexture = 0;
				bool blitDirty = true;
				bool blitKeyed = false;
				std::uint32_t blitKeyLow = 0;
				std::uint32_t blitKeyHigh = 0;
				// The picture is only in blitTexture (CopyFrameOnCard: copied there from the frame, unkeyed), not in memory.
				bool cardOnly = false;
				RECT lockedRect{};
				bool lockedWithRect = false;

				SurfaceObject(Kind kind, std::uint32_t width, std::uint32_t height, DWORD caps, bool alpha)
					: kind(kind), width(std::max<std::uint32_t>(width, 1)), height(std::max<std::uint32_t>(height, 1)), caps(caps), alpha(alpha) {
					if (kind != Kind::ZBuffer) pixels.assign(static_cast<std::size_t>(this->width) * this->height, 0);
					if (kind == Kind::Texture) textures.insert(this);
				}
				~SurfaceObject() {
					magic = 0;
					if (gpuTexture != 0 && backend) backend->DestroyTexture(gpuTexture);
					if (blitTexture != 0 && backend) backend->DestroyTexture(blitTexture);
					textures.erase(this);
					blitSources.erase(this);
					if (primary == this) primary = nullptr;
					if (renderTarget == this) renderTarget = nullptr;
					if (primary && primary->mirror == this) primary->mirror = nullptr;
					if (attachedBack) attachedBack->ReleaseObject();
					if (attachedDepth) attachedDepth->ReleaseObject();
				}
				static SurfaceObject* From(IDirectDrawSurface2* surface) { return Check(surface ? static_cast<SurfaceObject*>(surface) : nullptr); }
				static SurfaceObject* From(IDirectDrawSurface4* surface) { return Check(surface ? static_cast<SurfaceObject*>(surface) : nullptr); }
				static SurfaceObject* From(IDirect3DTexture2* texture) { return Check(texture ? static_cast<SurfaceObject*>(texture) : nullptr); }
				static SurfaceObject* From(IDirectDrawSurface* surface) { return From(reinterpret_cast<IDirectDrawSurface2*>(surface)); }
				static SurfaceObject* Check(SurfaceObject* surface) { return surface && surface->magic == SurfaceMagic ? surface : nullptr; }

				std::uint32_t BytesPerPixel() const { return bump != Bump::None ? 2u : 4u; }
				std::uint32_t Pitch() const { return width * BytesPerPixel(); }
				std::uint8_t* Bytes() { return reinterpret_cast<std::uint8_t*>(pixels.data()); }
				ULONG AddObject() { Guard lock(layerMutex); return ++references; }
				ULONG ReleaseObject() {
					Guard lock(layerMutex);
					if (references == 0) return 0;
					const ULONG left = --references;
					if (left == 0) delete this;
					return left;
				}
				DWORD Caps() const {
					DWORD result = caps;
					if (kind == Kind::Primary) result |= DDSCAPS_PRIMARYSURFACE | DDSCAPS_FRONTBUFFER | DDSCAPS_VISIBLE | DDSCAPS_FLIP | DDSCAPS_COMPLEX | DDSCAPS_3DDEVICE;
					if (kind == Kind::BackBuffer) result |= DDSCAPS_BACKBUFFER | DDSCAPS_FLIP | DDSCAPS_COMPLEX | DDSCAPS_3DDEVICE;
					if ((result & (DDSCAPS_SYSTEMMEMORY | DDSCAPS_VIDEOMEMORY)) == 0) result |= DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM;
					return result;
				}
				void FillDescription(DDSURFACEDESC2& description) {
					std::memset(&description, 0, sizeof(description));
					description.dwSize = sizeof(DDSURFACEDESC2);
					description.dwFlags = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT;
					description.dwWidth = width;
					description.dwHeight = height;
					description.ddsCaps.dwCaps = Caps();
					if (kind == Kind::ZBuffer) {
						description.dwFlags |= DDSD_ZBUFFERBITDEPTH;
						description.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
						description.ddpfPixelFormat.dwFlags = DDPF_ZBUFFER;
						description.ddpfPixelFormat.dwZBufferBitDepth = 32;
						description.ddpfPixelFormat.dwZBitMask = 0xFFFFFF;
						return;
					}
					description.dwFlags |= DDSD_PITCH;
					description.lPitch = static_cast<LONG>(Pitch());
					if (bump != Bump::None) FillBumpFormat(description.ddpfPixelFormat, bump);
					else FillPixelFormat(description.ddpfPixelFormat, alpha);
					if (kind == Kind::Primary && attachedBack) {
						description.dwFlags |= DDSD_BACKBUFFERCOUNT;
						description.dwBackBufferCount = 1;
					}
				}

				// Makes the memory copy right before it is read or partly written.
				void PrepareRead() {
					if (cardOnly) {
						cardOnly = false;
						if (backend && blitTexture != 0) {
							const std::int64_t started = Ticks();
							backend->ReadTexture(blitTexture, pixels.data(), Pitch());
							frameStats.readMs += TicksToMs(Ticks() - started);
							++frameStats.reads;
							++frameStats.readsBy[static_cast<int>(ReadCause::Copy)];
						}
						// Uploaded again as the game's keys and alpha want it, when next blitted.
						blitDirty = true;
					}
					if (this == renderTarget && !cpuCurrent && backend) {
						ReadFrameTimed(pixels.data(), Pitch());
						cpuCurrent = true;
						// Its memory picture changed under any blit copy made of it.
						blitDirty = true;
					}
					if (kind == Kind::Primary && shownOnCard) {
						shownOnCard = false;
						if (backend && renderTarget && renderTarget->width == width && renderTarget->height == height) {
							const std::int64_t started = Ticks();
							backend->ReadShownFrame(pixels.data(), Pitch());
							frameStats.readMs += TicksToMs(Ticks() - started);
							++frameStats.reads;
							++frameStats.readsBy[static_cast<int>(ReadCause::Screen)];
						}
					}
					if (kind == Kind::Primary && mirror) {
						SurfaceObject* shown = mirror;
						mirror = nullptr;
						shown->PrepareRead();
						if (shown->width == width && shown->height == height) std::memcpy(pixels.data(), shown->pixels.data(), pixels.size() * 4);
					}
				}
				// After the memory copy changed.
				// Before a blit reads area of this surface: for the frame, only that area is read back when it is a small part
				// of it (the memory copy then stays marked out of date, as the rest of it is), otherwise as PrepareRead.
				void PrepareReadArea(const RECT& area) {
					if (this != renderTarget || cpuCurrent || !backend) return PrepareRead();
					RECT part = area;
					if (!ClipRect(part, width, height)) return;
					const std::uint64_t partPixels = static_cast<std::uint64_t>(part.right - part.left) * static_cast<std::uint64_t>(part.bottom - part.top);
					// Half the frame or more: the whole of it costs about the same and leaves memory up to date.
					if (partPixels * 2 >= static_cast<std::uint64_t>(width) * height) return PrepareRead();
					const std::int64_t started = Ticks();
					backend->ReadFrameArea(pixels.data(), Pitch(), static_cast<std::uint32_t>(part.left), static_cast<std::uint32_t>(part.top),
						static_cast<std::uint32_t>(part.right - part.left), static_cast<std::uint32_t>(part.bottom - part.top));
					frameStats.readMs += TicksToMs(Ticks() - started);
					++frameStats.reads;
					++frameStats.areaReads;
					++frameStats.readsBy[static_cast<int>(readCause)];
					// For the log: what the game copies out of the frame, the first few times.
					static int logged = 0;
					if (logged < 5) {
						++logged;
						char text[160];
						std::snprintf(text, sizeof(text), "Renderer: a blit read %ldx%ld at %ld,%ld out of the %ux%u frame; only that was read back.",
							part.right - part.left, part.bottom - part.top, part.left, part.top, width, height);
						Logger::Debug(text);
					}
				}
				void Changed() {
					blitDirty = true;
					// Memory has the picture now (written over whole, or read first).
					cardOnly = false;
					if (this == renderTarget) {
						cpuCurrent = true;
						gpuCurrent = false;
					}
					if (kind == Kind::Texture) gpuDirty = true;
					if (kind == Kind::Primary) PresentSurface(this);
				}

				// ---- Blits, in memory.
				static bool ClipRect(RECT& rect, std::uint32_t width, std::uint32_t height) {
					rect.left = std::max<LONG>(rect.left, 0);
					rect.top = std::max<LONG>(rect.top, 0);
					rect.right = std::min<LONG>(rect.right, static_cast<LONG>(width));
					rect.bottom = std::min<LONG>(rect.bottom, static_cast<LONG>(height));
					return rect.right > rect.left && rect.bottom > rect.top;
				}
				bool Keyed(std::uint32_t pixel) const {
					const std::uint32_t value = pixel & 0x00FFFFFF;
					return value >= (colorKeyLow & 0x00FFFFFF) && value <= (colorKeyHigh & 0x00FFFFFF);
				}
				void Fill(const RECT* area, std::uint32_t color) {
					RECT rect = area ? *area : RECT{ 0, 0, static_cast<LONG>(width), static_cast<LONG>(height) };
					if (!ClipRect(rect, width, height)) return;
					if (bump != Bump::None) {
						auto* texels = reinterpret_cast<std::uint16_t*>(Bytes());
						for (LONG y = rect.top; y < rect.bottom; ++y) std::fill_n(texels + static_cast<std::size_t>(y) * width + rect.left, rect.right - rect.left, static_cast<std::uint16_t>(color));
						return;
					}
					for (LONG y = rect.top; y < rect.bottom; ++y) {
						std::fill_n(pixels.data() + static_cast<std::size_t>(y) * width + rect.left, rect.right - rect.left, color);
					}
				}
				// Copies source's sourceRect to destinationRect here (scaling with the nearest pixel when the sizes
				// differ), skipping source pixels in keyRange when keyed.
				void Copy(SurfaceObject* source, RECT sourceRect, RECT destinationRect, bool keyed, std::uint32_t keyLow, std::uint32_t keyHigh) {
					const LONG sourceWidth = sourceRect.right - sourceRect.left;
					const LONG sourceHeight = sourceRect.bottom - sourceRect.top;
					const LONG destinationWidth = destinationRect.right - destinationRect.left;
					const LONG destinationHeight = destinationRect.bottom - destinationRect.top;
					if (sourceWidth <= 0 || sourceHeight <= 0 || destinationWidth <= 0 || destinationHeight <= 0) return;
					if (bump != Bump::None || source->bump != Bump::None) {
						CopyBump(source, sourceRect, destinationRect);
						return;
					}
					// Same pixels on both sides (a surface copied onto itself) need a copy to read from.
					std::vector<std::uint32_t> selfCopy;
					const std::uint32_t* from = source->pixels.data();
					if (source == this) {
						selfCopy = pixels;
						from = selfCopy.data();
					}
					const bool scaled = sourceWidth != destinationWidth || sourceHeight != destinationHeight;
					keyLow &= 0x00FFFFFF;
					keyHigh &= 0x00FFFFFF;
					for (LONG y = 0; y < destinationHeight; ++y) {
						const LONG targetY = destinationRect.top + y;
						if (targetY < 0 || targetY >= static_cast<LONG>(height)) continue;
						const LONG fromY = sourceRect.top + (scaled ? y * sourceHeight / destinationHeight : y);
						if (fromY < 0 || fromY >= static_cast<LONG>(source->height)) continue;
						const std::uint32_t* sourceRow = from + static_cast<std::size_t>(fromY) * source->width;
						std::uint32_t* targetRow = pixels.data() + static_cast<std::size_t>(targetY) * width;
						if (!scaled && !keyed) {
							LONG first = 0;
							LONG last = destinationWidth;
							first = std::max<LONG>(first, -destinationRect.left);
							first = std::max<LONG>(first, -sourceRect.left);
							last = std::min<LONG>(last, static_cast<LONG>(width) - destinationRect.left);
							last = std::min<LONG>(last, static_cast<LONG>(source->width) - sourceRect.left);
							if (last > first) std::memcpy(targetRow + destinationRect.left + first, sourceRow + sourceRect.left + first, static_cast<std::size_t>(last - first) * 4);
							continue;
						}
						for (LONG x = 0; x < destinationWidth; ++x) {
							const LONG targetX = destinationRect.left + x;
							if (targetX < 0 || targetX >= static_cast<LONG>(width)) continue;
							const LONG fromX = sourceRect.left + (scaled ? x * sourceWidth / destinationWidth : x);
							if (fromX < 0 || fromX >= static_cast<LONG>(source->width)) continue;
							const std::uint32_t pixel = sourceRow[fromX];
							if (keyed && (pixel & 0x00FFFFFF) >= keyLow && (pixel & 0x00FFFFFF) <= keyHigh) continue;
							targetRow[targetX] = pixel;
						}
					}
				}

				// Bump texels between two bump surfaces of the same kind, 16 bits each, nearest pixel when the sizes differ;
				// no color keys. Anything else involving a bump surface is left as it is.
				void CopyBump(SurfaceObject* source, RECT sourceRect, RECT destinationRect) {
					if (bump != source->bump) return;
					const LONG sourceWidth = sourceRect.right - sourceRect.left;
					const LONG sourceHeight = sourceRect.bottom - sourceRect.top;
					const LONG destinationWidth = destinationRect.right - destinationRect.left;
					const LONG destinationHeight = destinationRect.bottom - destinationRect.top;
					std::vector<std::uint32_t> selfCopy;
					const auto* from = reinterpret_cast<const std::uint16_t*>(source->pixels.data());
					if (source == this) {
						selfCopy = pixels;
						from = reinterpret_cast<const std::uint16_t*>(selfCopy.data());
					}
					auto* to = reinterpret_cast<std::uint16_t*>(Bytes());
					for (LONG y = 0; y < destinationHeight; ++y) {
						const LONG targetY = destinationRect.top + y;
						const LONG fromY = sourceRect.top + y * sourceHeight / destinationHeight;
						if (targetY < 0 || targetY >= static_cast<LONG>(height) || fromY < 0 || fromY >= static_cast<LONG>(source->height)) continue;
						for (LONG x = 0; x < destinationWidth; ++x) {
							const LONG targetX = destinationRect.left + x;
							const LONG fromX = sourceRect.left + x * sourceWidth / destinationWidth;
							if (targetX < 0 || targetX >= static_cast<LONG>(width) || fromX < 0 || fromX >= static_cast<LONG>(source->width)) continue;
							to[static_cast<std::size_t>(targetY) * width + targetX] = from[static_cast<std::size_t>(fromY) * source->width + fromX];
						}
					}
				}

				HRESULT DoBlt(LPRECT destination, SurfaceObject* source, LPRECT sourceArea, DWORD flags, LPDDBLTFX effects) {
					Guard lock(layerMutex);
					if (kind == Kind::ZBuffer) {
						if ((flags & DDBLT_DEPTHFILL) != 0 && EnsureBackend()) {
							backend->ClearDepth();
							depthClearPending = false;
						}
						return DD_OK;
					}
					RECT target = destination ? *destination : RECT{ 0, 0, static_cast<LONG>(width), static_cast<LONG>(height) };
					if ((flags & DDBLT_COLORFILL) != 0) {
						const bool whole = target.left <= 0 && target.top <= 0 && target.right >= static_cast<LONG>(width) && target.bottom >= static_cast<LONG>(height);
						// A fill of the whole surface needs no copy of what was there.
						if (whole && ClearOnCard(this, effects ? effects->dwFillColor : 0)) return DD_OK;
						if (whole) {
							if (kind == Kind::Primary) {
								mirror = nullptr;
								shownOnCard = false;
							}
							if (this == renderTarget) cpuCurrent = true;
						}
						else {
							readCause = ReadCause::Clear;
							PrepareRead();
							readCause = ReadCause::Other;
						}
						Fill(&target, effects ? effects->dwFillColor : 0);
						Changed();
						return DD_OK;
					}
					if (!source) return DDERR_INVALIDPARAMS;
					RECT from = sourceArea ? *sourceArea : RECT{ 0, 0, static_cast<LONG>(source->width), static_cast<LONG>(source->height) };
					// The frame copied whole onto the primary is just showing it.
					const bool wholeSource = from.left == 0 && from.top == 0 && from.right == static_cast<LONG>(source->width) && from.bottom == static_cast<LONG>(source->height);
					const bool wholeTarget = target.left == 0 && target.top == 0 && target.right == static_cast<LONG>(width) && target.bottom == static_cast<LONG>(height);
					if (kind == Kind::Primary && source == renderTarget && wholeSource && wholeTarget && source->width == width && source->height == height
						&& (flags & (DDBLT_KEYSRC | DDBLT_KEYSRCOVERRIDE)) == 0) {
						mirror = source;
						shownOnCard = false;
						PresentFrame();
						return DD_OK;
					}
					bool keyed = false;
					std::uint32_t low = 0;
					std::uint32_t high = 0;
					if ((flags & DDBLT_KEYSRCOVERRIDE) != 0 && effects) {
						keyed = true;
						low = effects->ddckSrcColorkey.dwColorSpaceLowValue;
						high = effects->ddckSrcColorkey.dwColorSpaceHighValue;
					}
					else if ((flags & DDBLT_KEYSRC) != 0 && source->colorKey) {
						keyed = true;
						low = source->colorKeyLow;
						high = source->colorKeyHigh;
					}
					if (BlitOnCard(this, source, from, target, keyed, low, high)) return DD_OK;
					if (CopyFrameOnCard(this, source, from, target, keyed)) return DD_OK;
					readCause = ReadCause::Blit;
					source->PrepareReadArea(from);
					PrepareRead();
					readCause = ReadCause::Other;
					Copy(source, from, target, keyed, low, high);
					Changed();
					return DD_OK;
				}
				HRESULT DoBltFast(DWORD x, DWORD y, SurfaceObject* source, LPRECT sourceArea, DWORD type) {
					Guard lock(layerMutex);
					if (!source) return DDERR_INVALIDPARAMS;
					RECT from = sourceArea ? *sourceArea : RECT{ 0, 0, static_cast<LONG>(source->width), static_cast<LONG>(source->height) };
					RECT target{ static_cast<LONG>(x), static_cast<LONG>(y), static_cast<LONG>(x) + from.right - from.left, static_cast<LONG>(y) + from.bottom - from.top };
					const bool keyed = (type & DDBLTFAST_SRCCOLORKEY) != 0 && source->colorKey;
					if (BlitOnCard(this, source, from, target, keyed, source->colorKeyLow, source->colorKeyHigh)) return DD_OK;
					if (CopyFrameOnCard(this, source, from, target, keyed)) return DD_OK;
					readCause = ReadCause::Blit;
					source->PrepareReadArea(from);
					PrepareRead();
					readCause = ReadCause::Other;
					Copy(source, from, target, keyed, source->colorKeyLow, source->colorKeyHigh);
					Changed();
					return DD_OK;
				}
				HRESULT DoLock(LPRECT area, void* description, bool version4) {
					Guard lock(layerMutex);
					if (kind == Kind::ZBuffer) return DDERR_UNSUPPORTED;
					readCause = ReadCause::Lock;
					PrepareRead();
					readCause = ReadCause::Other;
					DDSURFACEDESC2 filled;
					FillDescription(filled);
					std::size_t offset = 0;
					lockedWithRect = area != nullptr;
					if (area) {
						lockedRect = *area;
						offset = static_cast<std::size_t>(std::max<LONG>(area->top, 0)) * Pitch() + static_cast<std::size_t>(std::max<LONG>(area->left, 0)) * BytesPerPixel();
					}
					filled.lpSurface = Bytes() + offset;
					filled.dwFlags |= DDSD_LPSURFACE;
					if (version4) CopyOut(description, filled);
					else {
						// DDSURFACEDESC is DDSURFACEDESC2 without the last fields; ddsCaps is 4 bytes there instead of 16.
						DDSURFACEDESC older{};
						std::memcpy(&older, &filled, offsetof(DDSURFACEDESC, ddsCaps));
						older.dwSize = sizeof(DDSURFACEDESC);
						older.ddsCaps.dwCaps = filled.ddsCaps.dwCaps;
						CopyOut(description, older);
					}
					return DD_OK;
				}
				HRESULT DoUnlock() {
					Guard lock(layerMutex);
					lockedWithRect = false;
					Changed();
					return DD_OK;
				}
				HRESULT DoGetAttached(DWORD wanted, SurfaceObject** found) {
					Guard lock(layerMutex);
					SurfaceObject* result = nullptr;
					if ((wanted & (DDSCAPS_BACKBUFFER | DDSCAPS_FLIP)) != 0) result = attachedBack;
					if ((wanted & DDSCAPS_ZBUFFER) != 0) result = attachedDepth;
					if (!result) return DDERR_NOTFOUND;
					result->AddObject();
					*found = result;
					return DD_OK;
				}
				HRESULT DoFlip() {
					Guard lock(layerMutex);
					if (kind != Kind::Primary || !attachedBack) return DDERR_NOTFLIPPABLE;
					SurfaceObject* back = attachedBack;
					mirror = back;
					shownOnCard = false;
					if (back == renderTarget) PresentFrame();
					else PresentSurface(back);
					// Like a real flip, the screen keeps the picture just shown. Copied lazily (mirror), it was taken from the
					// back buffer only when the screen was next used (the pointer drawn onto it), by which time the game was
					// often drawing the next frame there: a half-drawn picture now and then (flicker in levels). When both
					// copies of the 3D frame match (the game drew its panels on it, and it was just uploaded and shown),
					// the two buffers swap their memory; the back buffer then holds the old screen, as after a real flip,
					// and its graphics card copy (the frame just shown) counts as the newer one.
					if (back == renderTarget && back->cpuCurrent && back->gpuCurrent && back->pixels.size() == pixels.size()) {
						std::swap(pixels, back->pixels);
						back->cpuCurrent = false;
						back->blitDirty = true;
						mirror = nullptr;
					}
					// The frame only on the card (its panels were blitted there): the card keeps a copy of what was just
					// shown, read into memory only if the game uses the screen before the next flip.
					else if (gpuBlits && back == renderTarget && !back->cpuCurrent && back->gpuCurrent && back->width == width && back->height == height && backend) {
						backend->SaveShownFrame();
						shownOnCard = true;
						mirror = nullptr;
					}
					depthClearPending = true;
					return DD_OK;
				}
				HRESULT DoQuery(REFIID id, void** object);

				// IUnknown (all interfaces)
				STDMETHOD(QueryInterface)(REFIID id, void** object) override { return DoQuery(id, object); }
				STDMETHOD_(ULONG, AddRef)() override { return AddObject(); }
				STDMETHOD_(ULONG, Release)() override { return ReleaseObject(); }

				// Methods both surface versions share.
				STDMETHOD(AddOverlayDirtyRect)(LPRECT) override KF_UNUSED("Surface::AddOverlayDirtyRect")
				STDMETHOD(BltBatch)(LPDDBLTBATCH, DWORD, DWORD) override KF_UNUSED("Surface::BltBatch")
				STDMETHOD(GetBltStatus)(DWORD) override { return DD_OK; }
				STDMETHOD(GetClipper)(LPDIRECTDRAWCLIPPER*) override KF_UNUSED("Surface::GetClipper")
				STDMETHOD(GetColorKey)(DWORD flags, LPDDCOLORKEY key) override {
					if (!key || (flags & DDCKEY_SRCBLT) == 0 || !colorKey) return DDERR_NOCOLORKEY;
					key->dwColorSpaceLowValue = colorKeyLow;
					key->dwColorSpaceHighValue = colorKeyHigh;
					return DD_OK;
				}
				STDMETHOD(GetDC)(HDC*) override KF_UNUSED("Surface::GetDC")
				STDMETHOD(GetFlipStatus)(DWORD) override { return DD_OK; }
				STDMETHOD(GetOverlayPosition)(LPLONG, LPLONG) override KF_UNUSED("Surface::GetOverlayPosition")
				STDMETHOD(GetPalette)(LPDIRECTDRAWPALETTE*) override { return DDERR_NOPALETTEATTACHED; }
				STDMETHOD(GetPixelFormat)(LPDDPIXELFORMAT format) override {
					if (!format) return DDERR_INVALIDPARAMS;
					DDSURFACEDESC2 description;
					FillDescription(description);
					*format = description.ddpfPixelFormat;
					return DD_OK;
				}
				STDMETHOD(IsLost)() override { return DD_OK; }
				STDMETHOD(ReleaseDC)(HDC) override KF_UNUSED("Surface::ReleaseDC")
				STDMETHOD(Restore)() override { return DD_OK; }
				STDMETHOD(SetClipper)(LPDIRECTDRAWCLIPPER) override { return DD_OK; }
				STDMETHOD(SetColorKey)(DWORD flags, LPDDCOLORKEY key) override {
					Guard lock(layerMutex);
					if ((flags & DDCKEY_SRCBLT) == 0) return DD_OK;
					colorKey = key != nullptr;
					if (key) {
						colorKeyLow = key->dwColorSpaceLowValue;
						colorKeyHigh = (flags & DDCKEY_COLORSPACE) != 0 ? key->dwColorSpaceHighValue : key->dwColorSpaceLowValue;
					}
					return DD_OK;
				}
				STDMETHOD(SetOverlayPosition)(LONG, LONG) override KF_UNUSED("Surface::SetOverlayPosition")
				STDMETHOD(SetPalette)(LPDIRECTDRAWPALETTE) override KF_UNUSED("Surface::SetPalette")
				STDMETHOD(UpdateOverlayDisplay)(DWORD) override KF_UNUSED("Surface::UpdateOverlayDisplay")
				STDMETHOD(GetDDInterface)(LPVOID*) override KF_UNUSED("Surface::GetDDInterface")
				STDMETHOD(PageLock)(DWORD) override { return DD_OK; }
				STDMETHOD(PageUnlock)(DWORD) override { return DD_OK; }

				// IDirectDrawSurface2
				STDMETHOD(AddAttachedSurface)(LPDIRECTDRAWSURFACE2 surface) override { return Attach(From(surface)); }
				STDMETHOD(Blt)(LPRECT destination, LPDIRECTDRAWSURFACE2 source, LPRECT sourceArea, DWORD flags, LPDDBLTFX effects) override { return DoBlt(destination, From(source), sourceArea, flags, effects); }
				STDMETHOD(BltFast)(DWORD x, DWORD y, LPDIRECTDRAWSURFACE2 source, LPRECT sourceArea, DWORD type) override { return DoBltFast(x, y, From(source), sourceArea, type); }
				STDMETHOD(DeleteAttachedSurface)(DWORD, LPDIRECTDRAWSURFACE2) override { return DD_OK; }
				STDMETHOD(EnumAttachedSurfaces)(LPVOID, LPDDENUMSURFACESCALLBACK) override KF_UNUSED("Surface::EnumAttachedSurfaces")
				STDMETHOD(EnumOverlayZOrders)(DWORD, LPVOID, LPDDENUMSURFACESCALLBACK) override KF_UNUSED("Surface::EnumOverlayZOrders")
				STDMETHOD(Flip)(LPDIRECTDRAWSURFACE2, DWORD) override { return DoFlip(); }
				STDMETHOD(GetAttachedSurface)(LPDDSCAPS wanted, LPDIRECTDRAWSURFACE2* found) override {
					if (!wanted || !found) return DDERR_INVALIDPARAMS;
					SurfaceObject* surface = nullptr;
					const HRESULT result = DoGetAttached(wanted->dwCaps, &surface);
					if (SUCCEEDED(result)) *found = static_cast<IDirectDrawSurface2*>(surface);
					return result;
				}
				STDMETHOD(GetCaps)(LPDDSCAPS out) override {
					if (!out) return DDERR_INVALIDPARAMS;
					out->dwCaps = Caps();
					return DD_OK;
				}
				STDMETHOD(GetSurfaceDesc)(LPDDSURFACEDESC description) override {
					if (!description) return DDERR_INVALIDPARAMS;
					DDSURFACEDESC2 filled;
					FillDescription(filled);
					DDSURFACEDESC older{};
					std::memcpy(&older, &filled, offsetof(DDSURFACEDESC, ddsCaps));
					older.dwSize = sizeof(DDSURFACEDESC);
					older.ddsCaps.dwCaps = filled.ddsCaps.dwCaps;
					CopyOut(description, older);
					return DD_OK;
				}
				STDMETHOD(Initialize)(LPDIRECTDRAW, LPDDSURFACEDESC) override { return DDERR_ALREADYINITIALIZED; }
				STDMETHOD(Lock)(LPRECT area, LPDDSURFACEDESC description, DWORD, HANDLE) override { return description ? DoLock(area, description, false) : DDERR_INVALIDPARAMS; }
				STDMETHOD(Unlock)(LPVOID) override { return DoUnlock(); }
				STDMETHOD(UpdateOverlay)(LPRECT, LPDIRECTDRAWSURFACE2, LPRECT, DWORD, LPDDOVERLAYFX) override KF_UNUSED("Surface::UpdateOverlay")
				STDMETHOD(UpdateOverlayZOrder)(DWORD, LPDIRECTDRAWSURFACE2) override KF_UNUSED("Surface::UpdateOverlayZOrder")

				// IDirectDrawSurface4
				STDMETHOD(AddAttachedSurface)(LPDIRECTDRAWSURFACE4 surface) override { return Attach(From(surface)); }
				STDMETHOD(Blt)(LPRECT destination, LPDIRECTDRAWSURFACE4 source, LPRECT sourceArea, DWORD flags, LPDDBLTFX effects) override { return DoBlt(destination, From(source), sourceArea, flags, effects); }
				STDMETHOD(BltFast)(DWORD x, DWORD y, LPDIRECTDRAWSURFACE4 source, LPRECT sourceArea, DWORD type) override { return DoBltFast(x, y, From(source), sourceArea, type); }
				STDMETHOD(DeleteAttachedSurface)(DWORD, LPDIRECTDRAWSURFACE4) override { return DD_OK; }
				STDMETHOD(EnumAttachedSurfaces)(LPVOID, LPDDENUMSURFACESCALLBACK2) override KF_UNUSED("Surface4::EnumAttachedSurfaces")
				STDMETHOD(EnumOverlayZOrders)(DWORD, LPVOID, LPDDENUMSURFACESCALLBACK2) override KF_UNUSED("Surface4::EnumOverlayZOrders")
				STDMETHOD(Flip)(LPDIRECTDRAWSURFACE4, DWORD) override { return DoFlip(); }
				STDMETHOD(GetAttachedSurface)(LPDDSCAPS2 wanted, LPDIRECTDRAWSURFACE4* found) override {
					if (!wanted || !found) return DDERR_INVALIDPARAMS;
					SurfaceObject* surface = nullptr;
					const HRESULT result = DoGetAttached(wanted->dwCaps, &surface);
					if (SUCCEEDED(result)) *found = static_cast<IDirectDrawSurface4*>(surface);
					return result;
				}
				STDMETHOD(GetCaps)(LPDDSCAPS2 out) override {
					if (!out) return DDERR_INVALIDPARAMS;
					std::memset(out, 0, sizeof(DDSCAPS2));
					out->dwCaps = Caps();
					return DD_OK;
				}
				STDMETHOD(GetSurfaceDesc)(LPDDSURFACEDESC2 description) override {
					if (!description) return DDERR_INVALIDPARAMS;
					DDSURFACEDESC2 filled;
					FillDescription(filled);
					CopyOut(description, filled);
					return DD_OK;
				}
				STDMETHOD(Initialize)(LPDIRECTDRAW, LPDDSURFACEDESC2) override { return DDERR_ALREADYINITIALIZED; }
				STDMETHOD(Lock)(LPRECT area, LPDDSURFACEDESC2 description, DWORD, HANDLE) override { return description ? DoLock(area, description, true) : DDERR_INVALIDPARAMS; }
				STDMETHOD(Unlock)(LPRECT) override { return DoUnlock(); }
				STDMETHOD(UpdateOverlay)(LPRECT, LPDIRECTDRAWSURFACE4, LPRECT, DWORD, LPDDOVERLAYFX) override KF_UNUSED("Surface4::UpdateOverlay")
				STDMETHOD(UpdateOverlayZOrder)(DWORD, LPDIRECTDRAWSURFACE4) override KF_UNUSED("Surface4::UpdateOverlayZOrder")
				STDMETHOD(SetSurfaceDesc)(LPDDSURFACEDESC2, DWORD) override KF_UNUSED("Surface4::SetSurfaceDesc")
				STDMETHOD(SetPrivateData)(REFGUID, LPVOID, DWORD, DWORD) override KF_UNUSED("Surface4::SetPrivateData")
				STDMETHOD(GetPrivateData)(REFGUID, LPVOID, LPDWORD) override KF_UNUSED("Surface4::GetPrivateData")
				STDMETHOD(FreePrivateData)(REFGUID) override KF_UNUSED("Surface4::FreePrivateData")
				STDMETHOD(GetUniquenessValue)(LPDWORD value) override {
					if (value) *value = 1;
					return DD_OK;
				}
				STDMETHOD(ChangeUniquenessValue)() override { return DD_OK; }

				// IDirect3DTexture2
				STDMETHOD(GetHandle)(LPDIRECT3DDEVICE2, LPD3DTEXTUREHANDLE handle) override {
					if (!handle) return DDERR_INVALIDPARAMS;
					*handle = static_cast<D3DTEXTUREHANDLE>(reinterpret_cast<std::uintptr_t>(this));
					return D3D_OK;
				}
				STDMETHOD(PaletteChanged)(DWORD, DWORD) override { return D3D_OK; }
				STDMETHOD(Load)(LPDIRECT3DTEXTURE2 source) override {
					Guard lock(layerMutex);
					SurfaceObject* from = From(source);
					if (!from) return DDERR_INVALIDPARAMS;
					from->PrepareRead();
					Copy(from, { 0, 0, static_cast<LONG>(from->width), static_cast<LONG>(from->height) }, { 0, 0, static_cast<LONG>(width), static_cast<LONG>(height) }, false, 0, 0);
					Changed();
					return D3D_OK;
				}

			private:
				HRESULT Attach(SurfaceObject* surface) {
					Guard lock(layerMutex);
					if (!surface) return DDERR_INVALIDPARAMS;
					if (surface->kind == Kind::ZBuffer && surface != attachedDepth) {
						if (attachedDepth) attachedDepth->ReleaseObject();
						attachedDepth = surface;
						surface->AddObject();
					}
					return DD_OK;
				}
		};

		// ---- Showing pictures.
		PresentRect Target(std::uint32_t pictureWidth, std::uint32_t pictureHeight) {
			RECT client{};
			GetClientRect(window, &client);
			const LONG width = client.right - client.left;
			const LONG height = client.bottom - client.top;
			if (stretch || pictureWidth == 0 || pictureHeight == 0) return { 0, 0, width, height };
			// Keep the picture's shape, centered.
			const double scale = std::min<double>(static_cast<double>(width) / pictureWidth, static_cast<double>(height) / pictureHeight);
			const LONG shownWidth = static_cast<LONG>(pictureWidth * scale + 0.5);
			const LONG shownHeight = static_cast<LONG>(pictureHeight * scale + 0.5);
			const LONG left = (width - shownWidth) / 2;
			const LONG top = (height - shownHeight) / 2;
			return { left, top, left + shownWidth, top + shownHeight };
		}
		bool WindowShowable() {
			if (!window || !IsWindow(window) || IsIconic(window)) return false;
			RECT client{};
			return GetClientRect(window, &client) && client.right > client.left && client.bottom > client.top;
		}
		// For the log: what is being shown, the first time each way and then now and then, with whether the memory
		// copy has anything in it (so a black screen tells apart "the game drew nothing" from "it was not shown").
		std::uint32_t framePresents = 0;
		std::uint32_t screenPresents = 0;
		// For the hang watchdog: when a picture was last shown, and which thread shows the frames.
		std::atomic<ULONGLONG> lastShown = 0;
		std::atomic<DWORD> frameThread = 0;
		void LogPresent(PresentSource source, SurfaceObject* surface, const PresentRect& target) {
			lastShown = GetTickCount64();
			if (source == PresentSource::Frame) frameThread = GetCurrentThreadId();
			std::uint32_t& count = source == PresentSource::Frame ? framePresents : screenPresents;
			++count;
			// The 30th and 300th too, so a short video or menu shows whether its pictures have anything in them.
			if (count != 1 && count != 30 && count != 300 && count % 1000 != 0) return;
			std::string contents = "not in memory";
			if (surface->cpuCurrent || surface != renderTarget) {
				std::size_t lit = 0;
				for (std::size_t i = 0; i < surface->pixels.size(); i += 97) if ((surface->pixels[i] & 0x00FFFFFF) != 0) ++lit;
				contents = lit == 0 ? "all black" : std::to_string(lit) + " sampled pixels lit";
			}
			RECT client{};
			GetClientRect(window, &client);
			Logger::Debug(std::string("Renderer: shown ") + std::to_string(count) + (source == PresentSource::Frame ? " frames" : " screens") + " so far ("
				+ std::to_string(surface->width) + "x" + std::to_string(surface->height) + ", " + contents + ", into " + std::to_string(target.right - target.left)
				+ "x" + std::to_string(target.bottom - target.top) + " at " + std::to_string(target.left) + "," + std::to_string(target.top) + " of a "
				+ std::to_string(client.right - client.left) + "x" + std::to_string(client.bottom - client.top) + " window).");
		}
		std::uint32_t skippedPresents = 0;
		void LogSkipped(const char* why) {
			if (++skippedPresents == 1 || skippedPresents % 1000 == 0) Logger::Debug(std::string("Renderer: a picture was not shown (") + why + "), " + std::to_string(skippedPresents) + " so far.");
		}

		// For the log: what Windows tells the game's window about focus and minimizing. The game pauses on these
		// (a video switches between playing and paused on each one), so a lost or doubled one leaves it paused.
		std::mutex watchMutex;
		std::unordered_map<HWND, WNDPROC> watchedWindows;
		std::uint32_t loggedMessages = 0;
		// While another program has focus nothing is shown (as patch.dll does): a full-screen window in the background
		// may not take pictures, and the drivers can wait on it.
		std::atomic<bool> appActive = true;
		// Focus-loss messages kept from the game while it runs in the background (BackgroundRunning); used only on the
		// window's own thread.
		struct HeldMessage {
			UINT message;
			WPARAM wParam;
			LPARAM lParam;
		};
		std::vector<HeldMessage> heldFocusLoss;
		// window_mode: borderless. The game's window is a plain window with no frame over the whole monitor it is on, left
		// where it is when the game loses focus (another program simply comes in front), instead of minimized.
		std::atomic<bool> borderless = true;
		// Set while the window is being put in place, so the move it causes does not start another.
		bool placingWindow = false;
		// window_mode: windowed. The game never moves or sizes its window itself (0x5B4260 makes a popup the size of the
		// screen; later it only sets it on top or not, with SWP_NOMOVE | SWP_NOSIZE), so once it has its frame every later
		// change is the player's, remembered when a move or resize ends.
		std::atomic<bool> windowed = false;
		// wireframe_key (ported from Flame: show_wireframe): the key (a virtual key, 0 for none) switches the 3D draws
		// between filled and wireframe. Flame's third mode, points, has no DirectX 11/12 counterpart and is left out.
		std::atomic<UINT> wireframeKey = 0;
		std::atomic<bool> wireframe = false;
		RECT windowedPlace{};
		void (*windowedPlaceChanged)(const RECT&) = nullptr;
		bool inSizeMove = false;
		RECT DefaultWindowedPlace(HWND handle) {
			MONITORINFO monitor{};
			monitor.cbSize = sizeof(monitor);
			GetMonitorInfoW(MonitorFromWindow(handle, MONITOR_DEFAULTTOPRIMARY), &monitor);
			const RECT& work = monitor.rcWork;
			const LONG width = (work.right - work.left) * 5 / 6;
			const LONG height = (work.bottom - work.top) * 5 / 6;
			const LONG left = work.left + (work.right - work.left - width) / 2;
			const LONG top = work.top + (work.bottom - work.top - height) / 2;
			return { left, top, left + width, top + height };
		}
		void PlaceWindowed(HWND handle) {
			if (placingWindow || IsIconic(handle)) return;
			const LONG_PTR style = GetWindowLongPtrA(handle, GWL_STYLE);
			const LONG_PTR extended = GetWindowLongPtrA(handle, GWL_EXSTYLE);
			const bool framed = (style & WS_CAPTION) == WS_CAPTION && (style & WS_POPUP) == 0;
			placingWindow = true;
			if (!framed) {
				SetWindowLongPtrA(handle, GWL_STYLE, (style & ~static_cast<LONG_PTR>(WS_POPUP)) | WS_OVERLAPPEDWINDOW);
				SetWindowLongPtrA(handle, GWL_EXSTYLE, extended & ~static_cast<LONG_PTR>(WS_EX_TOPMOST));
				RECT place = windowedPlace;
				// A place that is on no monitor any more (one taken away) is not used.
				if (IsRectEmpty(&place) || MonitorFromRect(&place, MONITOR_DEFAULTTONULL) == nullptr) place = DefaultWindowedPlace(handle);
				SetWindowPos(handle, HWND_NOTOPMOST, place.left, place.top, place.right - place.left, place.bottom - place.top, SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
				Logger::Debug("Renderer: the game's window is windowed, " + std::to_string(place.right - place.left) + "x" + std::to_string(place.bottom - place.top) + " at "
					+ std::to_string(place.left) + "," + std::to_string(place.top) + ".");
			}
			else if ((extended & WS_EX_TOPMOST) != 0) {
				// The game sets its window on top now and then; a window among others is not.
				SetWindowPos(handle, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
			}
			placingWindow = false;
		}
		void RememberWindowedPlace(HWND handle) {
			if (placingWindow || inSizeMove || IsIconic(handle) || IsZoomed(handle)) return;
			const LONG_PTR style = GetWindowLongPtrA(handle, GWL_STYLE);
			if ((style & WS_CAPTION) != WS_CAPTION || (style & WS_POPUP) != 0) return;
			RECT place{};
			if (!GetWindowRect(handle, &place) || EqualRect(&place, &windowedPlace)) return;
			windowedPlace = place;
			if (windowedPlaceChanged) windowedPlaceChanged(place);
		}
		void PlaceBorderless(HWND handle) {
			if (windowed) return PlaceWindowed(handle);
			if (!borderless || placingWindow || IsIconic(handle)) return;
			MONITORINFO monitor{};
			monitor.cbSize = sizeof(monitor);
			if (!GetMonitorInfoW(MonitorFromWindow(handle, MONITOR_DEFAULTTOPRIMARY), &monitor)) return;
			const RECT& area = monitor.rcMonitor;
			const LONG_PTR style = GetWindowLongPtrA(handle, GWL_STYLE);
			const LONG_PTR frame = WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_BORDER | WS_DLGFRAME;
			const LONG_PTR wantedStyle = (style & ~frame) | WS_POPUP;
			const LONG_PTR extended = GetWindowLongPtrA(handle, GWL_EXSTYLE);
			const LONG_PTR wantedExtended = extended & ~(WS_EX_TOPMOST | WS_EX_DLGMODALFRAME | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE | WS_EX_WINDOWEDGE);
			RECT now{};
			GetWindowRect(handle, &now);
			if (style == wantedStyle && extended == wantedExtended && EqualRect(&now, &area)) return;
			placingWindow = true;
			if (style != wantedStyle) SetWindowLongPtrA(handle, GWL_STYLE, wantedStyle);
			if (extended != wantedExtended) SetWindowLongPtrA(handle, GWL_EXSTYLE, wantedExtended);
			SetWindowPos(handle, HWND_NOTOPMOST, area.left, area.top, area.right - area.left, area.bottom - area.top, SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
			placingWindow = false;
			static int logged = 0;
			if (logged++ < 5) {
				char text[160];
				std::snprintf(text, sizeof(text), "Renderer: the game's window is borderless, %ldx%ld at %ld,%ld (its style was 0x%X).", area.right - area.left, area.bottom - area.top,
					area.left, area.top, static_cast<unsigned>(style));
				Logger::Debug(text);
			}
		}
		// The game hides Windows' pointer each time it comes to the front (ShowCursor, which counts per thread; 0x5BC280), and so
		// over a window's frame as well, where the player needs it to move and size the window. Raised to just shown, no further:
		// over the game itself it is kept away by having no shape (WM_SETCURSOR below).
		void ShowPointerOverFrame() {
			int count = ShowCursor(TRUE);
			if (count > 0) ShowCursor(FALSE);
			while (count < 0) count = ShowCursor(TRUE);
		}
		LRESULT CALLBACK WatchedWindowProc(HWND handle, UINT message, WPARAM wParam, LPARAM lParam) {
			WNDPROC original = nullptr;
			{
				std::lock_guard lock(watchMutex);
				const auto found = watchedWindows.find(handle);
				if (found != watchedWindows.end()) original = found->second;
				if (message == WM_NCDESTROY && original) {
					SetWindowLongPtrA(handle, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(original));
					watchedWindows.erase(found);
				}
			}
			if (!original) return DefWindowProcA(handle, message, wParam, lParam);
			const char* name = nullptr;
			switch (message) {
				case WM_ACTIVATEAPP: name = "WM_ACTIVATEAPP"; break;
				case WM_ACTIVATE: name = "WM_ACTIVATE"; break;
				case WM_SETFOCUS: name = "WM_SETFOCUS"; break;
				case WM_KILLFOCUS: name = "WM_KILLFOCUS"; break;
				case WM_SIZE: name = "WM_SIZE"; break;
				case WM_SYSCOMMAND: if ((wParam & 0xFFF0) == SC_MINIMIZE || (wParam & 0xFFF0) == SC_RESTORE) name = "WM_SYSCOMMAND"; break;
				default: break;
			}
			if (name && ++loggedMessages <= 300) {
				char text[160];
				std::snprintf(text, sizeof(text), "Renderer: the game's window got %s (wParam 0x%X)%s.", name, static_cast<unsigned>(wParam), IsIconic(handle) ? ", minimized" : "");
				Logger::Trace(text);
			}
			if ((message == WM_KEYDOWN || message == WM_SYSKEYDOWN) && wireframeKey != 0 && wParam == wireframeKey && (lParam & (1 << 30)) == 0) {
				wireframe = !wireframe;
				Logger::Info(wireframe ? "Renderer: wireframe on (wireframe_key)." : "Renderer: wireframe off (wireframe_key).");
			}
			// The mouse from Windows' messages (windows_mouse), before focus-loss messages may be held back below.
			WindowsMouse::OnWindowMessage(handle, message, wParam, lParam);
			if (message == WM_ACTIVATEAPP) appActive = wParam != 0;
			if (message == WM_ACTIVATEAPP && wParam != 0) GameFixes::OnWindowActivated();
			if (message == WM_CLOSE && GameFixes::OnWindowClose()) return 0;
			// The game pauses when it is told it lost focus (0x558C70 runs its "inactive" callbacks on these three with
			// a low word of 0). With background running those messages are held back, so it keeps running. They are
			// handed to it just before focus comes back: what it lets go of on focus loss and sets up again on focus
			// coming back (the menu's 3D view was black when it only heard the second half) stays paired, with no
			// pause between.
			const bool focusMessage = message == WM_ACTIVATEAPP || message == WM_ACTIVATE || message == WM_NCACTIVATE;
			if (focusMessage && LOWORD(wParam) == 0 && BackgroundRunning::KeepsRunning()) {
				heldFocusLoss.push_back({ message, wParam, lParam });
				const LRESULT result = DefWindowProcA(handle, message, wParam, lParam);
				if (message == WM_ACTIVATEAPP && !IsIconic(handle) && !borderless) ShowWindow(handle, SW_MINIMIZE);
				BackgroundRunning::SetSeen(appActive && !IsIconic(handle));
				return result;
			}
			if (focusMessage && !heldFocusLoss.empty()) {
				const auto held = std::move(heldFocusLoss);
				heldFocusLoss.clear();
				for (const HeldMessage& lost : held) CallWindowProcA(original, handle, lost.message, lost.wParam, lost.lParam);
			}
			// No painting by Windows: DirectX 11/12 and Vulkan show their pictures past the window's own pixels, and the
			// window's black background painted into those covered the picture (it showed for a moment after a restore,
			// then went black; Vulkan showed once this was in).
			if (message == WM_ERASEBKGND) return 1;
			if (message == WM_PAINT) {
				ValidateRect(handle, nullptr);
				return 0;
			}
			if (windowed && message == WM_SETCURSOR && LOWORD(lParam) != HTCLIENT) ShowPointerOverFrame();
			const LRESULT result = CallWindowProcA(original, handle, message, wParam, lParam);
			// Ported from Flame: hide_mouse_cursor_in_window. The game draws its own pointer, and its window class has none,
			// so over the game Windows kept whatever shape it last had (a resize arrow from the edge). With the game in
			// front and nothing else having set one (the editor's arrow answers TRUE), Windows' pointer is none.
			if (message == WM_SETCURSOR && result == FALSE && appActive && LOWORD(lParam) == HTCLIENT) {
				SetCursor(nullptr);
				return TRUE;
			}
			// Full screen, the window covers the screen and stays on top, so it is minimized when the game loses focus (as
			// with patch.dll); otherwise it stays over the program the player switched to. Borderless, that program comes
			// in front of it as any window, and the game shows nothing new while it is behind (appActive).
			if (message == WM_ACTIVATEAPP && wParam == 0 && !IsIconic(handle) && !borderless) ShowWindow(handle, SW_MINIMIZE);
			// The game sets its window's size and place again when its screen mode changes; borderless puts it back.
			// 0x02E0 is WM_DPICHANGED: the window moved to a monitor with other scaling (the game is DPI-aware, Renderer.cpp).
			if (message == WM_WINDOWPOSCHANGED || message == WM_DISPLAYCHANGE || message == 0x02E0 || (message == WM_ACTIVATEAPP && wParam != 0)) PlaceBorderless(handle);
			// Windowed: the place the player gives the window, when a drag ends, or at once for a snap or a restore.
			if (windowed) {
				if (message == WM_ENTERSIZEMOVE) inSizeMove = true;
				if (message == WM_EXITSIZEMOVE) inSizeMove = false;
				if (message == WM_EXITSIZEMOVE || message == WM_WINDOWPOSCHANGED) RememberWindowedPlace(handle);
			}
			if (message == WM_ACTIVATEAPP || message == WM_SIZE) BackgroundRunning::SetSeen(appActive && !IsIconic(handle));
			return result;
		}
		void WatchWindow(HWND handle) {
			char name[64]{};
			GetClassNameA(handle, name, sizeof(name));
			if (std::strcmp(name, "_BullfrogLibScreen") != 0) return;
			{
				// Released before the calls below, which send the window messages (and its procedure takes this lock).
				std::lock_guard lock(watchMutex);
				if (watchedWindows.contains(handle)) return;
				const auto original = reinterpret_cast<WNDPROC>(SetWindowLongPtrA(handle, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&WatchedWindowProc)));
				if (!original) return;
				watchedWindows[handle] = original;
			}
			// The class's black brush is what Windows paints the background with; with none, nothing is painted.
			SetClassLongPtrA(handle, GCLP_HBRBACKGROUND, 0);
			// Not always on top (as patch.dll's NotOnTop does). On top, a game that stopped responding covered
			// everything, Task Manager included, and the PC had to be switched off. A window covering the screen still
			// hides the taskbar while it is in front.
			SetWindowPos(handle, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
			PlaceBorderless(handle);
			// Ported from Flame: bring_to_foreground. Started by the launcher, the window could open behind it.
			SetForegroundWindow(handle);
		}

		// A video: the player draws the film into a band of the screen (black around it), so only that band is shown,
		// scaled to the window (in the film's shape unless stretching). False when no video is playing or its film's
		// place is not known yet. The surface's memory copy must be current.
		bool PresentVideoArea(SurfaceObject* surface) {
			Renderer::VideoArea area{};
			if (!videoArea || !videoArea(surface->width, surface->height, area)) return false;
			const LONG left = std::clamp<LONG>(area.left, 0, static_cast<LONG>(surface->width));
			const LONG top = std::clamp<LONG>(area.top, 0, static_cast<LONG>(surface->height));
			const LONG right = std::clamp<LONG>(area.left + area.width, left, static_cast<LONG>(surface->width));
			const LONG bottom = std::clamp<LONG>(area.top + area.height, top, static_cast<LONG>(surface->height));
			if (right <= left || bottom <= top || area.shape <= 0.0) return false;
			if (!videoAreaLogged) {
				videoAreaLogged = true;
				Logger::Debug("Renderer: the video's film is " + std::to_string(right - left) + "x" + std::to_string(bottom - top) + " at " + std::to_string(left) + ","
					+ std::to_string(top) + " of the " + std::to_string(surface->width) + "x" + std::to_string(surface->height) + " screen; only that is shown.");
			}
			const PresentRect target = Target(static_cast<std::uint32_t>(area.shape * 10000.0 + 0.5), 10000);
			LogPresent(PresentSource::Screen, surface, target);
			backend->UploadScreen(surface->pixels.data() + static_cast<std::size_t>(top) * surface->width + left, static_cast<std::uint32_t>(right - left),
				static_cast<std::uint32_t>(bottom - top), surface->Pitch());
			backend->Present(PresentSource::Screen, target, vsync);
			lastPresent = PresentSource::Screen;
			return true;
		}
		// ---- The overlay (Renderer::SetOverlay): bars with an icon, drawn over the finished frame. The icons are drawn
		// here in code, 16 pixels square (0xAARRGGBB).
		constexpr std::uint32_t OverlayIconSize = 16;
		std::vector<std::uint32_t> MakeOverlayIcon(int icon) {
			std::vector<std::uint32_t> pixels(OverlayIconSize * OverlayIconSize, 0);
			auto put = [&](int x, int y, std::uint32_t color) {
				if (x >= 0 && y >= 0 && x < static_cast<int>(OverlayIconSize) && y < static_cast<int>(OverlayIconSize)) pixels[static_cast<std::size_t>(y) * OverlayIconSize + static_cast<std::size_t>(x)] = color;
			};
			if (icon == 1) {
				// A drumstick: the meat, lighter on top, and the bone with its knob, down to the lower left.
				for (int y = 0; y < 16; ++y) {
					for (int x = 0; x < 16; ++x) {
						const float dx = (x - 9.5f) / 5.5f;
						const float dy = (y - 6.0f) / 4.5f;
						if (dx * dx + dy * dy <= 1.0f) put(x, y, dy < -0.3f ? 0xFFD98A4Au : 0xFFB0602Au);
					}
				}
				for (int i = 0; i < 6; ++i) {
					put(5 - i, 9 + i, 0xFFF2EBDDu);
					put(6 - i, 9 + i, 0xFFF2EBDDu);
				}
				constexpr int knob[6][2] = { { 0, 13 }, { 1, 13 }, { 0, 14 }, { 1, 15 }, { 2, 15 }, { 0, 12 } };
				for (const auto& point : knob) put(point[0], point[1], 0xFFF2EBDDu);
			}
			else if (icon == 2) {
				// "Zz": a big Z and a small one, pale blue.
				auto z = [&](int left, int top, int size, std::uint32_t color) {
					for (int i = 0; i < size; ++i) {
						put(left + i, top, color);
						put(left + i, top + size - 1, color);
						put(left + size - 1 - i, top + i, color);
					}
				};
				z(1, 6, 9, 0xFFBFE4FFu);
				z(2, 7, 7, 0xFFBFE4FFu);
				z(10, 1, 5, 0xFF8CC8FFu);
			}
			return pixels;
		}
		DrawState OverlayState(float width, float height, bool textured) {
			DrawState state;
			state.blend = true;
			state.source = Blend::SrcAlpha;
			state.destination = Blend::InvSrcAlpha;
			state.depthTest = false;
			state.depthWrite = false;
			state.depthFunc = Compare::Always;
			ShaderConstants& constants = state.constants;
			std::memset(&constants, 0, sizeof(constants));
			for (int stage = 0; stage < 4; ++stage) {
				constants.colorOp[stage] = D3DTOP_DISABLE;
				constants.alphaOp[stage] = D3DTOP_DISABLE;
			}
			constants.colorOp[0] = D3DTOP_SELECTARG1;
			constants.colorArg1[0] = textured ? D3DTA_TEXTURE : D3DTA_DIFFUSE;
			constants.alphaOp[0] = D3DTOP_SELECTARG1;
			constants.alphaArg1[0] = textured ? D3DTA_TEXTURE : D3DTA_DIFFUSE;
			constants.misc[1] = textured ? 1 : 0;
			// As DeviceObject::MakeState sets them for the game's own draws.
			constants.view[0] = 2.0f / width;
			constants.view[1] = backend->FlipsY() ? 2.0f / height : -2.0f / height;
			constants.view[2] = backend->FlipsY() ? -1.0f : 1.0f;
			constants.depth[0] = 1.0f;
			state.samplers[0] = { Address::Clamp, Address::Clamp, false };
			return state;
		}
		void DrawOverlayQuad(const DrawState& state, float left, float top, float right, float bottom, std::uint32_t color) {
			Render::Vertex corners[4]{};
			const float places[4][4] = { { left, top, 0.0f, 0.0f }, { right, top, 1.0f, 0.0f }, { left, bottom, 0.0f, 1.0f }, { right, bottom, 1.0f, 1.0f } };
			for (int i = 0; i < 4; ++i) {
				corners[i].x = places[i][0] - 0.5f;
				corners[i].y = places[i][1] - 0.5f;
				corners[i].rhw = 1.0f;
				corners[i].diffuse = color;
				corners[i].uv[0][0] = places[i][2];
				corners[i].uv[0][1] = places[i][3];
			}
			const std::uint16_t indices[6] = { 0, 1, 2, 2, 1, 3 };
			backend->Draw(state, corners, 4, indices, 6);
		}
		void DrawOverlayRects(std::uint32_t frameWidth, std::uint32_t frameHeight) {
			if (overlayRects == nullptr || !backend || frameWidth == 0 || frameHeight == 0) return;
			Renderer::OverlayRect rects[16]{};
			const std::size_t count = std::min<std::size_t>(overlayRects(rects, std::size(rects)), std::size(rects));
			if (count == 0) return;
			const DrawState plain = OverlayState(static_cast<float>(frameWidth), static_cast<float>(frameHeight), false);
			for (std::size_t i = 0; i < count; ++i) DrawOverlayQuad(plain, rects[i].left, rects[i].top, rects[i].right, rects[i].bottom, rects[i].color);
		}
		void DrawOverlay(std::uint32_t frameWidth, std::uint32_t frameHeight) {
			DrawOverlayRects(frameWidth, frameHeight);
			if (overlay == nullptr || !backend || frameWidth == 0 || frameHeight == 0) return;
			Renderer::OverlayBar bars[4]{};
			const std::size_t count = std::min<std::size_t>(overlay(bars, std::size(bars)), std::size(bars));
			if (count == 0) return;
			const float width = static_cast<float>(frameWidth);
			const float height = static_cast<float>(frameHeight);
			const DrawState plain = OverlayState(width, height, false);
			// Sizes from the frame's height, so they look the same at any resolution.
			const float icon = std::round(height * 0.04f);
			const float barWidth = std::round(height * 0.26f);
			const float barHeight = std::round(icon * 0.5f);
			const float gap = std::round(icon * 0.35f);
			const float left = std::round(width * 0.02f);
			// Above the possession view's map at the bottom left [the user: at 80% it was partly behind it].
			float bottom = std::round(height * 0.60f);
			for (std::size_t i = 0; i < count; ++i) {
				const auto& bar = bars[i];
				const float top = bottom - icon;
				const float barLeft = left + icon + gap;
				const float barTop = top + (icon - barHeight) / 2.0f;
				const float fill = std::clamp(bar.fill, 0.0f, 1.0f);
				// A dark frame, the bar's empty part, then the filled part.
				DrawOverlayQuad(plain, barLeft - 2.0f, barTop - 2.0f, barLeft + barWidth + 2.0f, barTop + barHeight + 2.0f, 0xC0101010u);
				DrawOverlayQuad(plain, barLeft, barTop, barLeft + barWidth, barTop + barHeight, 0x80303030u);
				if (fill > 0.0f) DrawOverlayQuad(plain, barLeft, barTop, barLeft + barWidth * fill, barTop + barHeight, bar.color);
				if (bar.icon >= 1 && bar.icon <= 2) {
					auto& texture = overlayIcons[bar.icon];
					if (texture == 0) {
						texture = backend->CreateTexture(OverlayIconSize, OverlayIconSize);
						const auto pixels = MakeOverlayIcon(bar.icon);
						if (texture != 0) backend->UpdateTexture(texture, pixels.data(), OverlayIconSize * 4);
					}
					if (texture != 0) {
						DrawState textured = OverlayState(width, height, true);
						textured.textures[0] = texture;
						DrawOverlayQuad(textured, left, top, left + icon, top + icon, 0xFFFFFFFFu);
					}
				}
				bottom = top - gap;
			}
		}

		void PresentFrame() {
			// A world never ended as a scene does not glow (or darken) in the next frame.
			bloomWorldDrawn = false;
			AoForget();
			if (!renderTarget) return LogSkipped("no render target");
			if (!appActive) {
				// Time in the background is neither a slow frame nor a hang.
				frameStats.start = 0;
				lastShown = GetTickCount64();
				return LogSkipped("the game is in the background");
			}
			if (!EnsureBackend()) return LogSkipped("no graphics API");
			if (!WindowShowable()) return LogSkipped("the window is minimized, gone or has no size");
			// The 3D view can be attached to the video's back buffer (a video from the menu's Movies list, tested), so
			// the film comes this way too. Only while a video plays: the memory copy is brought up to date first.
			if (videoArea) {
				renderTarget->PrepareRead();
				if (PresentVideoArea(renderTarget)) return;
			}
			LogPresent(PresentSource::Frame, renderTarget, Target(renderTarget->width, renderTarget->height));
			RayDropScene();
			if (!renderTarget->gpuCurrent) {
				UploadFrameTimed(renderTarget->pixels.data(), renderTarget->Pitch());
				renderTarget->gpuCurrent = true;
			}
			DrawOverlay(renderTarget->width, renderTarget->height);
			SendUiSmoothing();
			const std::int64_t presentStarted = Ticks();
			backend->Present(PresentSource::Frame, Target(renderTarget->width, renderTarget->height), vsync);
			CountShownFrame(renderTarget->width, renderTarget->height, TicksToMs(Ticks() - presentStarted));
			lastPresent = PresentSource::Frame;
		}
		void PresentSurface(SurfaceObject* surface) {
			if (!surface) return;
			if (!appActive) return LogSkipped("the game is in the background");
			if (!EnsureBackend()) return LogSkipped("no graphics API");
			if (!WindowShowable()) return LogSkipped("the window is minimized, gone or has no size");
			if (surface == renderTarget) {
				PresentFrame();
				return;
			}
			surface->PrepareRead();
			if (PresentVideoArea(surface)) return;
			LogPresent(PresentSource::Screen, surface, Target(surface->width, surface->height));
			backend->UploadScreen(surface->pixels.data(), surface->width, surface->height, surface->Pitch());
			backend->Present(PresentSource::Screen, Target(surface->width, surface->height), vsync);
			lastPresent = PresentSource::Screen;
		}

		// ---- The 3D device.
		D3DDEVICEDESC DeviceDescription() {
			D3DDEVICEDESC description{};
			description.dwSize = sizeof(D3DDEVICEDESC);
			description.dwFlags = D3DDD_COLORMODEL | D3DDD_DEVCAPS | D3DDD_TRANSFORMCAPS | D3DDD_BCLIPPING | D3DDD_LIGHTINGCAPS | D3DDD_LINECAPS
				| D3DDD_TRICAPS | D3DDD_DEVICERENDERBITDEPTH | D3DDD_DEVICEZBUFFERBITDEPTH | D3DDD_MAXBUFFERSIZE | D3DDD_MAXVERTEXCOUNT;
			description.dcmColorModel = D3DCOLOR_RGB;
			description.dwDevCaps = D3DDEVCAPS_FLOATTLVERTEX | D3DDEVCAPS_EXECUTESYSTEMMEMORY | D3DDEVCAPS_TLVERTEXSYSTEMMEMORY | D3DDEVCAPS_TEXTUREVIDEOMEMORY
				| D3DDEVCAPS_DRAWPRIMTLVERTEX | D3DDEVCAPS_CANRENDERAFTERFLIP | D3DDEVCAPS_TEXTURENONLOCALVIDMEM | D3DDEVCAPS_DRAWPRIMITIVES2 | D3DDEVCAPS_HWRASTERIZATION;
			description.dtcTransformCaps.dwSize = sizeof(D3DTRANSFORMCAPS);
			description.dtcTransformCaps.dwCaps = D3DTRANSFORMCAPS_CLIP;
			description.bClipping = TRUE;
			description.dlcLightingCaps.dwSize = sizeof(D3DLIGHTINGCAPS);
			description.dlcLightingCaps.dwCaps = D3DLIGHTCAPS_POINT | D3DLIGHTCAPS_SPOT | D3DLIGHTCAPS_DIRECTIONAL;
			description.dlcLightingCaps.dwLightingModel = D3DLIGHTINGMODEL_RGB;
			description.dlcLightingCaps.dwNumLights = 8;
			D3DPRIMCAPS caps{};
			caps.dwSize = sizeof(D3DPRIMCAPS);
			caps.dwMiscCaps = D3DPMISCCAPS_MASKZ | D3DPMISCCAPS_CULLNONE | D3DPMISCCAPS_CULLCW | D3DPMISCCAPS_CULLCCW;
			caps.dwRasterCaps = D3DPRASTERCAPS_DITHER | D3DPRASTERCAPS_ZTEST | D3DPRASTERCAPS_SUBPIXEL | D3DPRASTERCAPS_FOGVERTEX | D3DPRASTERCAPS_ZBIAS;
			caps.dwZCmpCaps = 0xFF;
			caps.dwSrcBlendCaps = 0x1FFF;
			caps.dwDestBlendCaps = 0x1FFF;
			caps.dwAlphaCmpCaps = 0xFF;
			caps.dwShadeCaps = D3DPSHADECAPS_COLORFLATRGB | D3DPSHADECAPS_COLORGOURAUDRGB | D3DPSHADECAPS_SPECULARGOURAUDRGB | D3DPSHADECAPS_ALPHAFLATBLEND
				| D3DPSHADECAPS_ALPHAGOURAUDBLEND | D3DPSHADECAPS_FOGGOURAUD;
			caps.dwTextureCaps = D3DPTEXTURECAPS_PERSPECTIVE | D3DPTEXTURECAPS_ALPHA | D3DPTEXTURECAPS_TRANSPARENCY | D3DPTEXTURECAPS_BORDER;
			caps.dwTextureFilterCaps = D3DPTFILTERCAPS_NEAREST | D3DPTFILTERCAPS_LINEAR | D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MINFLINEAR
				| D3DPTFILTERCAPS_MAGFPOINT | D3DPTFILTERCAPS_MAGFLINEAR;
			caps.dwTextureBlendCaps = D3DPTBLENDCAPS_DECAL | D3DPTBLENDCAPS_MODULATE | D3DPTBLENDCAPS_DECALALPHA | D3DPTBLENDCAPS_MODULATEALPHA
				| D3DPTBLENDCAPS_COPY | D3DPTBLENDCAPS_ADD;
			caps.dwTextureAddressCaps = D3DPTADDRESSCAPS_WRAP | D3DPTADDRESSCAPS_MIRROR | D3DPTADDRESSCAPS_CLAMP | D3DPTADDRESSCAPS_BORDER | D3DPTADDRESSCAPS_INDEPENDENTUV;
			description.dpcLineCaps = caps;
			description.dpcTriCaps = caps;
			description.dwDeviceRenderBitDepth = DDBD_16 | DDBD_32;
			description.dwDeviceZBufferBitDepth = DDBD_16 | DDBD_24 | DDBD_32;
			description.dwMaxBufferSize = 0;
			description.dwMaxVertexCount = 65535;
			description.dwMinTextureWidth = 1;
			description.dwMinTextureHeight = 1;
			description.dwMaxTextureWidth = 4096;
			description.dwMaxTextureHeight = 4096;
			description.dwMaxTextureRepeat = 8192;
			description.dwMaxTextureAspectRatio = 4096;
			description.dwMaxAnisotropy = 1;
			description.dwFVFCaps = 3;
			description.dwTextureOpCaps = D3DTEXOPCAPS_DISABLE | D3DTEXOPCAPS_SELECTARG1 | D3DTEXOPCAPS_SELECTARG2 | D3DTEXOPCAPS_MODULATE | D3DTEXOPCAPS_MODULATE2X
				| D3DTEXOPCAPS_MODULATE4X | D3DTEXOPCAPS_ADD | D3DTEXOPCAPS_ADDSIGNED | D3DTEXOPCAPS_ADDSIGNED2X | D3DTEXOPCAPS_SUBTRACT | D3DTEXOPCAPS_ADDSMOOTH
				| D3DTEXOPCAPS_BLENDDIFFUSEALPHA | D3DTEXOPCAPS_BLENDTEXTUREALPHA | D3DTEXOPCAPS_BLENDFACTORALPHA | D3DTEXOPCAPS_BLENDTEXTUREALPHAPM
				| D3DTEXOPCAPS_BLENDCURRENTALPHA | D3DTEXOPCAPS_MODULATEALPHA_ADDCOLOR | D3DTEXOPCAPS_MODULATECOLOR_ADDALPHA
				| D3DTEXOPCAPS_MODULATEINVALPHA_ADDCOLOR | D3DTEXOPCAPS_MODULATEINVCOLOR_ADDALPHA | D3DTEXOPCAPS_DOTPRODUCT3
				| (bumpMode != 0 ? D3DTEXOPCAPS_BUMPENVMAP | D3DTEXOPCAPS_BUMPENVMAPLUMINANCE : 0);
			description.wMaxTextureBlendStages = 3;
			description.wMaxSimultaneousTextures = 3;
			return description;
		}

		class ViewportObject final : public IDirect3DViewport3 {
			public:
				STDMETHOD(QueryInterface)(REFIID id, void** object) override {
					if (!object) return E_POINTER;
					if (IsEqualGUID(id, IID_IUnknown) || IsEqualGUID(id, IID_IDirect3DViewport) || IsEqualGUID(id, IID_IDirect3DViewport2) || IsEqualGUID(id, IID_IDirect3DViewport3)) {
						*object = static_cast<IDirect3DViewport3*>(this);
						return D3D_OK;
					}
					*object = nullptr;
					return E_NOINTERFACE;
				}
				// One viewport for the whole game, never freed.
				STDMETHOD_(ULONG, AddRef)() override { return 2; }
				STDMETHOD_(ULONG, Release)() override { return 1; }
				STDMETHOD(Initialize)(LPDIRECT3D) override { return DDERR_ALREADYINITIALIZED; }
				STDMETHOD(GetViewport)(LPD3DVIEWPORT) override KF_UNUSED("Viewport::GetViewport")
				STDMETHOD(SetViewport)(LPD3DVIEWPORT) override { return D3D_OK; }
				STDMETHOD(TransformVertices)(DWORD, LPD3DTRANSFORMDATA, DWORD, LPDWORD) override KF_UNUSED("Viewport::TransformVertices")
				STDMETHOD(LightElements)(DWORD, LPD3DLIGHTDATA) override KF_UNUSED("Viewport::LightElements")
				STDMETHOD(SetBackground)(D3DMATERIALHANDLE) override { return D3D_OK; }
				STDMETHOD(GetBackground)(LPD3DMATERIALHANDLE, LPBOOL) override KF_UNUSED("Viewport::GetBackground")
				STDMETHOD(SetBackgroundDepth)(LPDIRECTDRAWSURFACE) override { return D3D_OK; }
				STDMETHOD(GetBackgroundDepth)(LPDIRECTDRAWSURFACE*, LPBOOL) override KF_UNUSED("Viewport::GetBackgroundDepth")
				STDMETHOD(Clear)(DWORD count, LPD3DRECT rects, DWORD flags) override { return DoClear(count, rects, flags, 0); }
				STDMETHOD(AddLight)(LPDIRECT3DLIGHT) override { return D3D_OK; }
				STDMETHOD(DeleteLight)(LPDIRECT3DLIGHT) override { return D3D_OK; }
				STDMETHOD(NextLight)(LPDIRECT3DLIGHT, LPDIRECT3DLIGHT*, DWORD) override KF_UNUSED("Viewport::NextLight")
				STDMETHOD(GetViewport2)(LPD3DVIEWPORT2) override KF_UNUSED("Viewport::GetViewport2")
				STDMETHOD(SetViewport2)(LPD3DVIEWPORT2) override { return D3D_OK; }
				STDMETHOD(SetBackgroundDepth2)(LPDIRECTDRAWSURFACE4) override { return D3D_OK; }
				STDMETHOD(GetBackgroundDepth2)(LPDIRECTDRAWSURFACE4*, LPBOOL) override KF_UNUSED("Viewport::GetBackgroundDepth2")
				STDMETHOD(Clear2)(DWORD count, LPD3DRECT rects, DWORD flags, D3DCOLOR color, D3DVALUE, DWORD) override { return DoClear(count, rects, flags, color); }
			private:
				HRESULT DoClear(DWORD count, LPD3DRECT rects, DWORD flags, D3DCOLOR color) {
					Guard lock(layerMutex);
					if ((flags & D3DCLEAR_ZBUFFER) != 0 && EnsureBackend()) {
						backend->ClearDepth();
						depthClearPending = false;
					}
					if ((flags & D3DCLEAR_TARGET) != 0 && renderTarget) {
						// The whole frame: cleared on the graphics card, with nothing read back or uploaded.
						bool whole = count == 0 || !rects;
						for (DWORD i = 0; rects && i < count; ++i) {
							whole = whole || (rects[i].x1 <= 0 && rects[i].y1 <= 0 && rects[i].x2 >= static_cast<LONG>(renderTarget->width) && rects[i].y2 >= static_cast<LONG>(renderTarget->height));
						}
						if (whole && ClearOnCard(renderTarget, color)) return D3D_OK;
						readCause = ReadCause::Clear;
						renderTarget->PrepareRead();
						readCause = ReadCause::Other;
						if (count == 0 || !rects) renderTarget->Fill(nullptr, color);
						for (DWORD i = 0; rects && i < count; ++i) {
							const RECT area{ rects[i].x1, rects[i].y1, rects[i].x2, rects[i].y2 };
							renderTarget->Fill(&area, color);
						}
						renderTarget->Changed();
					}
					return D3D_OK;
				}
		};
		ViewportObject viewport;

		class GammaObject final : public IDirectDrawGammaControl {
			public:
				STDMETHOD(QueryInterface)(REFIID id, void** object) override {
					if (!object) return E_POINTER;
					if (IsEqualGUID(id, IID_IUnknown) || IsEqualGUID(id, IID_IDirectDrawGammaControl)) {
						*object = static_cast<IDirectDrawGammaControl*>(this);
						return DD_OK;
					}
					*object = nullptr;
					return E_NOINTERFACE;
				}
				STDMETHOD_(ULONG, AddRef)() override { return 2; }
				STDMETHOD_(ULONG, Release)() override { return 1; }
				// The game's gamma slider changes this ramp. patch.dll ignores it too, so the picture is the same as there.
				STDMETHOD(GetGammaRamp)(DWORD, LPDDGAMMARAMP out) override {
					if (!out) return DDERR_INVALIDPARAMS;
					*out = ramp;
					return DD_OK;
				}
				STDMETHOD(SetGammaRamp)(DWORD, LPDDGAMMARAMP in) override {
					if (in) ramp = *in;
					return DD_OK;
				}
			private:
				DDGAMMARAMP ramp = [] {
					DDGAMMARAMP identity{};
					for (int i = 0; i < 256; ++i) identity.red[i] = identity.green[i] = identity.blue[i] = static_cast<WORD>(i * 257);
					return identity;
				}();
		};
		GammaObject gamma;

		HRESULT SurfaceObject::DoQuery(REFIID id, void** object) {
			if (!object) return E_POINTER;
			*object = nullptr;
			if (IsEqualGUID(id, IID_IUnknown) || IsEqualGUID(id, IID_IDirectDrawSurface) || IsEqualGUID(id, IID_IDirectDrawSurface2)) {
				*object = static_cast<IDirectDrawSurface2*>(this);
			}
			else if (IsEqualGUID(id, IID_IDirectDrawSurface4)) {
				*object = static_cast<IDirectDrawSurface4*>(this);
			}
			else if (IsEqualGUID(id, IID_IDirect3DTexture2) || IsEqualGUID(id, IID_IDirect3DTexture)) {
				if (kind != Kind::Texture) return E_NOINTERFACE;
				*object = static_cast<IDirect3DTexture2*>(this);
			}
			else if (IsEqualGUID(id, IID_IDirectDrawGammaControl)) {
				*object = static_cast<IDirectDrawGammaControl*>(&gamma);
				return DD_OK;
			}
			else {
				LogUnused("Surface::QueryInterface (unknown interface)");
				return E_NOINTERFACE;
			}
			AddObject();
			return DD_OK;
		}

		// Render states the device keeps (D3DRENDERSTATETYPE goes up to 255) and the texture stage states (3 stages).
		constexpr std::size_t RenderStateCount = 256;
		constexpr std::size_t StageCount = 3;
		constexpr std::size_t StageStateCount = 32;

		class DeviceObject final : public IDirect3DDevice3 {
			public:
				DeviceObject() {
					renderStates.fill(0);
					renderStates[D3DRENDERSTATE_ZENABLE] = D3DZB_TRUE;
					renderStates[D3DRENDERSTATE_ZWRITEENABLE] = TRUE;
					renderStates[D3DRENDERSTATE_ZFUNC] = D3DCMP_LESSEQUAL;
					renderStates[D3DRENDERSTATE_SRCBLEND] = D3DBLEND_ONE;
					renderStates[D3DRENDERSTATE_DESTBLEND] = D3DBLEND_ZERO;
					renderStates[D3DRENDERSTATE_ALPHAFUNC] = D3DCMP_ALWAYS;
					renderStates[D3DRENDERSTATE_CULLMODE] = D3DCULL_CCW;
					renderStates[D3DRENDERSTATE_TEXTUREFACTOR] = 0xFFFFFFFF;
					for (std::size_t stage = 0; stage < StageCount; ++stage) {
						auto& states = stageStates[stage];
						states.fill(0);
						states[D3DTSS_COLOROP] = stage == 0 ? D3DTOP_MODULATE : D3DTOP_DISABLE;
						states[D3DTSS_COLORARG1] = D3DTA_TEXTURE;
						states[D3DTSS_COLORARG2] = D3DTA_CURRENT;
						states[D3DTSS_ALPHAOP] = stage == 0 ? D3DTOP_SELECTARG1 : D3DTOP_DISABLE;
						states[D3DTSS_ALPHAARG1] = D3DTA_TEXTURE;
						states[D3DTSS_ALPHAARG2] = D3DTA_CURRENT;
						states[D3DTSS_TEXCOORDINDEX] = static_cast<DWORD>(stage);
						states[D3DTSS_ADDRESSU] = D3DTADDRESS_WRAP;
						states[D3DTSS_ADDRESSV] = D3DTADDRESS_WRAP;
						states[D3DTSS_MAGFILTER] = D3DTFG_POINT;
						states[D3DTSS_MINFILTER] = D3DTFN_POINT;
						states[D3DTSS_MIPFILTER] = D3DTFP_NONE;
					}
				}
				~DeviceObject() {
					for (auto* texture : boundTextures) if (texture) texture->ReleaseObject();
				}

				STDMETHOD(QueryInterface)(REFIID id, void** object) override {
					if (!object) return E_POINTER;
					if (IsEqualGUID(id, IID_IUnknown) || IsEqualGUID(id, IID_IDirect3DDevice3)) {
						AddRef();
						*object = static_cast<IDirect3DDevice3*>(this);
						return D3D_OK;
					}
					*object = nullptr;
					return E_NOINTERFACE;
				}
				STDMETHOD_(ULONG, AddRef)() override {
					Guard lock(layerMutex);
					return ++references;
				}
				STDMETHOD_(ULONG, Release)() override {
					Guard lock(layerMutex);
					const ULONG left = --references;
					if (left == 0) delete this;
					return left;
				}
				STDMETHOD(GetCaps)(LPD3DDEVICEDESC hardware, LPD3DDEVICEDESC software) override {
					const D3DDEVICEDESC description = DeviceDescription();
					if (hardware) CopyOut(hardware, description);
					if (software) {
						D3DDEVICEDESC none{};
						none.dwSize = sizeof(none);
						CopyOut(software, none);
					}
					return D3D_OK;
				}
				STDMETHOD(GetStats)(LPD3DSTATS) override KF_UNUSED("Device::GetStats")
				STDMETHOD(AddViewport)(LPDIRECT3DVIEWPORT3) override { return D3D_OK; }
				STDMETHOD(DeleteViewport)(LPDIRECT3DVIEWPORT3) override { return D3D_OK; }
				STDMETHOD(NextViewport)(LPDIRECT3DVIEWPORT3, LPDIRECT3DVIEWPORT3*, DWORD) override KF_UNUSED("Device::NextViewport")
				STDMETHOD(EnumTextureFormats)(LPD3DENUMPIXELFORMATSCALLBACK callback, LPVOID context) override {
					if (!callback) return DDERR_INVALIDPARAMS;
					DDPIXELFORMAT format;
					FillPixelFormat(format, false);
					if (callback(&format, context) != D3DENUMRET_OK) return D3D_OK;
					FillPixelFormat(format, true);
					if (callback(&format, context) != D3DENUMRET_OK || bumpMode == 0) return D3D_OK;
					// The game keeps the last 16-bit bump format it is offered of the kind it wants (0x5908xx): with
					// luminance first and du/dv only last, du/dv mode ends up with the plain one.
					FillBumpFormat(format, Bump::DuDvLuminance);
					if (callback(&format, context) != D3DENUMRET_OK) return D3D_OK;
					FillBumpFormat(format, Bump::DuDv);
					callback(&format, context);
					return D3D_OK;
				}
				STDMETHOD(BeginScene)() override {
					Guard lock(layerMutex);
					drawShaper.NewScene();
					if (backend && backend->ShapesDraws()) backend->SendShapeData(ShapeDataNewScene, nullptr, 0);
					UpdateViewScale();
					if (depthClearPending && EnsureBackend()) {
						backend->ClearDepth();
						depthClearPending = false;
					}
					return D3D_OK;
				}
				STDMETHOD(EndScene)() override {
					Guard lock(layerMutex);
					RayFinishScene();
					// Screen-space ambient occlusion, then bloom over it (after the ray traced light, so lit places glow as shown).
					const bool world = bloomWorldDrawn;
					AoWorld();
					BloomWorld();
					// Last: the world as it will be shown.
					if (world) KeepWorldForUi();
					return D3D_OK;
				}
				STDMETHOD(GetDirect3D)(LPDIRECT3D3* direct3D) override;
				STDMETHOD(SetCurrentViewport)(LPDIRECT3DVIEWPORT3) override { return D3D_OK; }
				STDMETHOD(GetCurrentViewport)(LPDIRECT3DVIEWPORT3* out) override {
					if (!out) return DDERR_INVALIDPARAMS;
					*out = &viewport;
					return D3D_OK;
				}
				STDMETHOD(SetRenderTarget)(LPDIRECTDRAWSURFACE4 surface, DWORD) override {
					Guard lock(layerMutex);
					if (SurfaceObject* target = SurfaceObject::From(surface)) SetTarget(target);
					return D3D_OK;
				}
				STDMETHOD(GetRenderTarget)(LPDIRECTDRAWSURFACE4* out) override {
					Guard lock(layerMutex);
					if (!out || !renderTarget) return DDERR_INVALIDPARAMS;
					renderTarget->AddObject();
					*out = static_cast<IDirectDrawSurface4*>(renderTarget);
					return D3D_OK;
				}
				STDMETHOD(Begin)(D3DPRIMITIVETYPE, DWORD, DWORD) override KF_UNUSED("Device::Begin")
				STDMETHOD(BeginIndexed)(D3DPRIMITIVETYPE, DWORD, LPVOID, DWORD, DWORD) override KF_UNUSED("Device::BeginIndexed")
				STDMETHOD(Vertex)(LPVOID) override KF_UNUSED("Device::Vertex")
				STDMETHOD(Index)(WORD) override KF_UNUSED("Device::Index")
				STDMETHOD(End)(DWORD) override KF_UNUSED("Device::End")
				STDMETHOD(GetRenderState)(D3DRENDERSTATETYPE state, LPDWORD value) override {
					if (!value || static_cast<std::size_t>(state) >= RenderStateCount) return DDERR_INVALIDPARAMS;
					*value = renderStates[state];
					return D3D_OK;
				}
				STDMETHOD(SetRenderState)(D3DRENDERSTATETYPE state, DWORD value) override {
					Guard lock(layerMutex);
					if (static_cast<std::size_t>(state) >= RenderStateCount) return D3D_OK;
					renderStates[state] = value;
					ApplyOldRenderState(state, value);
					return D3D_OK;
				}
				STDMETHOD(GetLightState)(D3DLIGHTSTATETYPE, LPDWORD value) override {
					if (value) *value = 0;
					return D3D_OK;
				}
				STDMETHOD(SetLightState)(D3DLIGHTSTATETYPE, DWORD) override { return D3D_OK; }
				STDMETHOD(SetTransform)(D3DTRANSFORMSTATETYPE, LPD3DMATRIX) override { return D3D_OK; }
				STDMETHOD(GetTransform)(D3DTRANSFORMSTATETYPE, LPD3DMATRIX) override KF_UNUSED("Device::GetTransform")
				STDMETHOD(MultiplyTransform)(D3DTRANSFORMSTATETYPE, LPD3DMATRIX) override { return D3D_OK; }
				STDMETHOD(DrawPrimitive)(D3DPRIMITIVETYPE type, DWORD format, LPVOID vertices, DWORD vertexCount, DWORD) override {
					Guard lock(layerMutex);
					indexScratch.resize(vertexCount);
					for (DWORD i = 0; i < vertexCount; ++i) indexScratch[i] = static_cast<std::uint16_t>(i);
					std::vector<std::uint16_t> indices = indexScratch;
					return DoDraw(type, format, vertices, vertexCount, indices.data(), static_cast<DWORD>(indices.size()));
				}
				STDMETHOD(DrawIndexedPrimitive)(D3DPRIMITIVETYPE type, DWORD format, LPVOID vertices, DWORD vertexCount, LPWORD indices, DWORD indexCount, DWORD) override {
					Guard lock(layerMutex);
					return DoDraw(type, format, vertices, vertexCount, indices, indexCount);
				}
				STDMETHOD(SetClipStatus)(LPD3DCLIPSTATUS) override { return D3D_OK; }
				STDMETHOD(GetClipStatus)(LPD3DCLIPSTATUS) override KF_UNUSED("Device::GetClipStatus")
				STDMETHOD(DrawPrimitiveStrided)(D3DPRIMITIVETYPE, DWORD, LPD3DDRAWPRIMITIVESTRIDEDDATA, DWORD, DWORD) override KF_UNUSED("Device::DrawPrimitiveStrided")
				STDMETHOD(DrawIndexedPrimitiveStrided)(D3DPRIMITIVETYPE, DWORD, LPD3DDRAWPRIMITIVESTRIDEDDATA, DWORD, LPWORD, DWORD, DWORD) override KF_UNUSED("Device::DrawIndexedPrimitiveStrided")
				STDMETHOD(DrawPrimitiveVB)(D3DPRIMITIVETYPE, LPDIRECT3DVERTEXBUFFER, DWORD, DWORD, DWORD) override KF_UNUSED("Device::DrawPrimitiveVB")
				STDMETHOD(DrawIndexedPrimitiveVB)(D3DPRIMITIVETYPE, LPDIRECT3DVERTEXBUFFER, LPWORD, DWORD, DWORD) override KF_UNUSED("Device::DrawIndexedPrimitiveVB")
				STDMETHOD(ComputeSphereVisibility)(LPD3DVECTOR, LPD3DVALUE, DWORD, DWORD, LPDWORD) override KF_UNUSED("Device::ComputeSphereVisibility")
				STDMETHOD(GetTexture)(DWORD stage, LPDIRECT3DTEXTURE2* out) override {
					Guard lock(layerMutex);
					if (!out || stage >= StageCount) return DDERR_INVALIDPARAMS;
					*out = boundTextures[stage] ? static_cast<IDirect3DTexture2*>(boundTextures[stage]) : nullptr;
					if (boundTextures[stage]) boundTextures[stage]->AddObject();
					return D3D_OK;
				}
				STDMETHOD(SetTexture)(DWORD stage, LPDIRECT3DTEXTURE2 texture) override {
					Guard lock(layerMutex);
					if (stage >= StageCount) return D3D_OK;
					Bind(stage, SurfaceObject::From(texture));
					return D3D_OK;
				}
				STDMETHOD(GetTextureStageState)(DWORD stage, D3DTEXTURESTAGESTATETYPE type, LPDWORD value) override {
					if (!value || stage >= StageCount || static_cast<std::size_t>(type) >= StageStateCount) return DDERR_INVALIDPARAMS;
					*value = stageStates[stage][type];
					return D3D_OK;
				}
				STDMETHOD(SetTextureStageState)(DWORD stage, D3DTEXTURESTAGESTATETYPE type, DWORD value) override {
					Guard lock(layerMutex);
					if (stage >= StageCount || static_cast<std::size_t>(type) >= StageStateCount) return D3D_OK;
					stageStates[stage][type] = value;
					if (type == D3DTSS_ADDRESS) {
						stageStates[stage][D3DTSS_ADDRESSU] = value;
						stageStates[stage][D3DTSS_ADDRESSV] = value;
					}
					return D3D_OK;
				}
				STDMETHOD(ValidateDevice)(LPDWORD passes) override {
					if (passes) *passes = 1;
					return D3D_OK;
				}

				void SetTarget(SurfaceObject* target) {
					if (target == renderTarget) return;
					// The old target's frame goes back into memory before the frame becomes the new one's.
					if (renderTarget && !renderTarget->cpuCurrent && backend) {
						ReadFrameTimed(renderTarget->pixels.data(), renderTarget->Pitch());
						renderTarget->cpuCurrent = true;
					}
					if (renderTarget) {
						renderTarget->gpuCurrent = false;
						renderTarget->blitDirty = true;
					}
					renderTarget = target;
					Logger::Debug("Renderer: 3D draws into a " + std::to_string(target->width) + "x" + std::to_string(target->height)
						+ (target->kind == Kind::BackBuffer ? " back buffer." : " surface."));
					target->cpuCurrent = true;
					target->gpuCurrent = false;
					if (backend) backend->SetFrameSize(target->width, target->height);
				}

			private:
				ULONG references = 1;
				std::array<DWORD, RenderStateCount> renderStates{};
				std::array<std::array<DWORD, StageStateCount>, StageCount> stageStates{};
				std::array<SurfaceObject*, StageCount> boundTextures{};
				// Render::Vertex: inside this class "Vertex" is IDirect3DDevice3::Vertex.
				std::vector<Render::Vertex> vertexScratch;
				std::vector<std::uint16_t> indexScratch;
				// Shaping (model_smoothing, fog_smoothing): the draw's triangles before culling, and each vertex's fog kind
				// (ModelDetail::FogBlock, FogLid or 0).
				std::vector<std::uint16_t> smoothInput;
				std::vector<std::uint8_t> fogKinds;
				// The renderer process shapes: the fog's tile grid sent when it changed since it was last sent.
				void SendFogTiles() {
					const std::uint32_t version = ModelDetail::FogGridVersion();
					if (!sentFogGrid.empty() && version == sentFogGridVersion) return;
					sentFogGridVersion = version;
					const std::size_t bytes = static_cast<std::size_t>(ModelDetail::FogGridSize) * ModelDetail::FogGridSize;
					const std::uint8_t* grid = ModelDetail::FogGrid();
					// A lid's tile is cleared and set again every frame, so the version moves while the grid stays the same.
					if (sentFogGrid.size() == bytes && std::memcmp(sentFogGrid.data(), grid, bytes) == 0) return;
					sentFogGrid.assign(grid, grid + bytes);
					backend->SendShapeData(ShapeDataFogTiles, grid, static_cast<std::uint32_t>(bytes));
				}
				// Marks fogKinds from the batch's fog vertex ranges; false when none of this draw's vertices are fog.
				bool MarkFog(DWORD vertexCount) {
					const auto& ranges = ModelDetail::FogRanges();
					if (ranges.empty()) return false;
					fogKinds.assign(vertexCount, 0);
					bool any = false;
					for (const auto& range : ranges) {
						const std::uint32_t end = std::min<std::uint32_t>(range.end, vertexCount);
						for (std::uint32_t i = range.first; i < end; ++i) fogKinds[i] = range.kind;
						any = any || range.first < end;
					}
					return any;
				}
				// How the draw is blended, so a lid can fade out (FogShaping.h).
				FogBlend FogBlendNow() const {
					const DWORD source = renderStates[D3DRENDERSTATE_SRCBLEND];
					const DWORD dest = renderStates[D3DRENDERSTATE_DESTBLEND];
					if (dest == D3DBLEND_ONE) return FogBlend::Add;
					if (source == D3DBLEND_DESTCOLOR || (source == D3DBLEND_ZERO && dest == D3DBLEND_SRCCOLOR)) return FogBlend::Multiply;
					return FogBlend::Alpha;
				}
				// The 3D world: depth tested and written, not blended, and not water or lava (a bump mapping stage).
				// highlight_bulge: a highlight or selection over a model or the terrain (the game draws the same mesh again, or the
				// hand's box piece, with a highlight look): depth tested but blended or not written, and not a liquid.
				bool OverlayFits() const {
					const auto& rs = renderStates;
					if (rs[D3DRENDERSTATE_ZENABLE] == D3DZB_FALSE) return false;
					if (rs[D3DRENDERSTATE_ZWRITEENABLE] != 0 && rs[D3DRENDERSTATE_ALPHABLENDENABLE] == 0) return false;
					for (std::size_t stage = 0; stage < StageCount; ++stage) {
						const DWORD op = stageStates[stage][D3DTSS_COLOROP];
						if (op == D3DTOP_DISABLE) break;
						if (op == D3DTOP_BUMPENVMAP || op == D3DTOP_BUMPENVMAPLUMINANCE) return false;
					}
					return true;
				}
				// Which way is out for the triangles that are drawn (SmoothingOptions::outward): culling counter-clockwise keeps the
				// ones clockwise on the screen, whose cross product points away from the camera, so out is the other way.
				int OutwardSign() const {
					const DWORD cull = renderStates[D3DRENDERSTATE_CULLMODE];
					return cull == D3DCULL_CCW ? -1 : cull == D3DCULL_CW ? 1 : 0;
				}
				bool SmoothingFits() const {
					const auto& rs = renderStates;
					if (rs[D3DRENDERSTATE_ZENABLE] == D3DZB_FALSE || rs[D3DRENDERSTATE_ZWRITEENABLE] == 0 || rs[D3DRENDERSTATE_ALPHABLENDENABLE] != 0) return false;
					for (std::size_t stage = 0; stage < StageCount; ++stage) {
						const DWORD op = stageStates[stage][D3DTSS_COLOROP];
						if (op == D3DTOP_DISABLE) break;
						if (op == D3DTOP_BUMPENVMAP || op == D3DTOP_BUMPENVMAPLUMINANCE) return false;
					}
					return true;
				}
				// The engine's projection when it has one that fits the frame (as the ray tracer takes it); else the frame's
				// middle and WidescreenCamera's focal length.
				// wall_smoothing: the world's up (its z) in the camera's space, from the engine's camera (as the ray tracer takes it: its
				// rotation turns the camera's space into the world's, so up there is the rotation's last row). False without a camera.
				bool WorldUp(float (&up)[3]) const {
					RayCamera camera{};
					if (!RayTracing::Camera(camera)) return false;
					const float x = camera.rotation[6], y = camera.rotation[7], z = camera.rotation[8];
					const float length = std::sqrt(x * x + y * y + z * z);
					if (!(length > 0.5f) || !std::isfinite(length)) return false;
					up[0] = x / length;
					up[1] = y / length;
					up[2] = z / length;
					return true;
				}
				SmoothingProjection SmoothingCamera() const {
					SmoothingProjection projection;
					RayCamera camera{};
					const float width = static_cast<float>(renderTarget->width);
					const float height = static_cast<float>(renderTarget->height);
					if (RayTracing::Camera(camera) && camera.centerX > 0.0f && camera.centerX < width && camera.centerY > 0.0f && camera.centerY < height) {
						projection.focal = camera.focal;
						projection.centerX = camera.centerX;
						projection.centerY = camera.centerY;
					}
					else {
						projection.focal = WidescreenCamera::FocalLength(renderTarget->height);
						projection.centerX = width * 0.5f;
						projection.centerY = height * 0.5f;
					}
					return projection;
				}
				std::vector<std::uint32_t> uploadScratch;
				// Two mip levels at a time (UploadMips: the one being made and the one it is made from).
				std::vector<std::uint32_t> mipScratch[2];

				void Bind(DWORD stage, SurfaceObject* texture) {
					if (texture == boundTextures[stage]) return;
					if (texture) texture->AddObject();
					if (boundTextures[stage]) boundTextures[stage]->ReleaseObject();
					boundTextures[stage] = texture;
				}
				// Direct3D 5 render states that Direct3D 6 turns into texture stage states.
				void ApplyOldRenderState(D3DRENDERSTATETYPE state, DWORD value) {
					auto& stage = stageStates[0];
					switch (state) {
						case D3DRENDERSTATE_TEXTUREHANDLE:
							Bind(0, value == 0 ? nullptr : SurfaceObject::Check(reinterpret_cast<SurfaceObject*>(static_cast<std::uintptr_t>(value))));
							break;
						case D3DRENDERSTATE_TEXTUREADDRESS:
							stage[D3DTSS_ADDRESSU] = stage[D3DTSS_ADDRESSV] = value;
							break;
						case D3DRENDERSTATE_TEXTUREADDRESSU: stage[D3DTSS_ADDRESSU] = value; break;
						case D3DRENDERSTATE_TEXTUREADDRESSV: stage[D3DTSS_ADDRESSV] = value; break;
						case D3DRENDERSTATE_TEXTUREMAG: stage[D3DTSS_MAGFILTER] = value == D3DFILTER_NEAREST ? D3DTFG_POINT : D3DTFG_LINEAR; break;
						case D3DRENDERSTATE_TEXTUREMIN: stage[D3DTSS_MINFILTER] = value == D3DFILTER_NEAREST ? D3DTFN_POINT : D3DTFN_LINEAR; break;
						case D3DRENDERSTATE_TEXTUREMAPBLEND: {
							const auto set = [&stage](DWORD colorOp, DWORD colorArg1, DWORD colorArg2, DWORD alphaOp, DWORD alphaArg1, DWORD alphaArg2) {
								stage[D3DTSS_COLOROP] = colorOp;
								stage[D3DTSS_COLORARG1] = colorArg1;
								stage[D3DTSS_COLORARG2] = colorArg2;
								stage[D3DTSS_ALPHAOP] = alphaOp;
								stage[D3DTSS_ALPHAARG1] = alphaArg1;
								stage[D3DTSS_ALPHAARG2] = alphaArg2;
							};
							switch (value) {
								case D3DTBLEND_DECAL:
								case D3DTBLEND_COPY:
									set(D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE); break;
								case D3DTBLEND_MODULATE:
									set(D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE); break;
								case D3DTBLEND_DECALALPHA:
									set(D3DTOP_BLENDTEXTUREALPHA, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG2, D3DTA_TEXTURE, D3DTA_DIFFUSE); break;
								case D3DTBLEND_MODULATEALPHA:
									set(D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE); break;
								case D3DTBLEND_ADD:
									set(D3DTOP_ADD, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG2, D3DTA_TEXTURE, D3DTA_DIFFUSE); break;
								default: break;
							}
							break;
						}
						default: break;
					}
				}

				static Blend ToBlend(DWORD value) {
					return value >= D3DBLEND_ZERO && value <= D3DBLEND_SRCALPHASAT ? static_cast<Blend>(value) : Blend::One;
				}
				static Address ToAddress(DWORD value) {
					return value >= D3DTADDRESS_WRAP && value <= D3DTADDRESS_BORDER ? static_cast<Address>(value) : Address::Wrap;
				}
				static void ToFloats(D3DCOLOR color, float out[4]) {
					out[0] = ((color >> 16) & 0xFF) / 255.0f;
					out[1] = ((color >> 8) & 0xFF) / 255.0f;
					out[2] = (color & 0xFF) / 255.0f;
					out[3] = ((color >> 24) & 0xFF) / 255.0f;
				}

				// The game's vertices (any pre-transformed layout) in our vertex format.
				bool ConvertVertices(DWORD format, const void* vertices, DWORD count) {
					if ((format & D3DFVF_POSITION_MASK) != D3DFVF_XYZRHW) {
						LogUnused("Device draw with untransformed vertices");
						return false;
					}
					std::size_t offset = 16;
					std::size_t diffuseOffset = 0;
					bool hasDiffuse = false;
					if ((format & D3DFVF_NORMAL) != 0) offset += 12;
					if ((format & D3DFVF_RESERVED1) != 0) offset += 4;
					if ((format & D3DFVF_DIFFUSE) != 0) {
						hasDiffuse = true;
						diffuseOffset = offset;
						offset += 4;
					}
					if ((format & D3DFVF_SPECULAR) != 0) offset += 4;
					const std::size_t textureOffset = offset;
					const std::size_t textureCount = std::min<std::size_t>((format & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT, 8);
					const std::size_t stride = offset + textureCount * 8;
					vertexScratch.resize(count);
					const auto* from = static_cast<const std::uint8_t*>(vertices);
					for (DWORD i = 0; i < count; ++i, from += stride) {
						Render::Vertex& vertex = vertexScratch[i];
						std::memcpy(&vertex.x, from, 16);
						vertex.diffuse = 0xFFFFFFFF;
						if (hasDiffuse) std::memcpy(&vertex.diffuse, from + diffuseOffset, 4);
						for (std::size_t t = 0; t < 3; ++t) {
							if (t < textureCount) std::memcpy(vertex.uv[t], from + textureOffset + t * 8, 8);
							else vertex.uv[t][0] = vertex.uv[t][1] = 0.0f;
						}
					}
					return true;
				}
				// Triangle lists (strips and fans unrolled) with the culled triangles left out. The vertices are in
				// screen space, so the winding is known here; the backends never cull.
				void BuildTriangles(D3DPRIMITIVETYPE type, const WORD* indices, DWORD indexCount, DWORD vertexCount) {
					ListTriangles(type, indices, indexCount, vertexCount, true, indexScratch);
				}
				// The draw's triangles as a list into out; with cull, without the ones facing away (as the cull mode says).
				void ListTriangles(D3DPRIMITIVETYPE type, const WORD* indices, DWORD indexCount, DWORD vertexCount, bool culled, std::vector<std::uint16_t>& out) {
					out.clear();
					const DWORD cull = culled ? renderStates[D3DRENDERSTATE_CULLMODE] : static_cast<DWORD>(D3DCULL_NONE);
					const auto add = [&](WORD a, WORD b, WORD c) {
						if (a >= vertexCount || b >= vertexCount || c >= vertexCount) return;
						if (cull == D3DCULL_CW || cull == D3DCULL_CCW) {
							const Render::Vertex& p = vertexScratch[a];
							const Render::Vertex& q = vertexScratch[b];
							const Render::Vertex& r = vertexScratch[c];
							// Positive on screen (y down) means clockwise.
							const float area = (q.x - p.x) * (r.y - p.y) - (r.x - p.x) * (q.y - p.y);
							if (cull == D3DCULL_CW && area > 0.0f) return;
							if (cull == D3DCULL_CCW && area < 0.0f) return;
						}
						out.push_back(a);
						out.push_back(b);
						out.push_back(c);
					};
					if (type == D3DPT_TRIANGLELIST) {
						for (DWORD i = 0; i + 2 < indexCount; i += 3) add(indices[i], indices[i + 1], indices[i + 2]);
					}
					else if (type == D3DPT_TRIANGLESTRIP) {
						for (DWORD i = 0; i + 2 < indexCount; ++i) {
							if ((i & 1) == 0) add(indices[i], indices[i + 1], indices[i + 2]);
							else add(indices[i + 1], indices[i], indices[i + 2]);
						}
					}
					else if (type == D3DPT_TRIANGLEFAN) {
						for (DWORD i = 1; i + 1 < indexCount; ++i) add(indices[0], indices[i], indices[i + 1]);
					}
					else LogUnused("Device draw of points or lines");
				}

				void MakeState(DrawState& state) {
					const auto& rs = renderStates;
					state.blend = rs[D3DRENDERSTATE_ALPHABLENDENABLE] != 0;
					DWORD source = rs[D3DRENDERSTATE_SRCBLEND];
					DWORD destination = rs[D3DRENDERSTATE_DESTBLEND];
					if (source == D3DBLEND_BOTHSRCALPHA) {
						source = D3DBLEND_SRCALPHA;
						destination = D3DBLEND_INVSRCALPHA;
					}
					else if (source == D3DBLEND_BOTHINVSRCALPHA) {
						source = D3DBLEND_INVSRCALPHA;
						destination = D3DBLEND_SRCALPHA;
					}
					state.source = ToBlend(source);
					state.destination = ToBlend(destination);
					state.depthTest = rs[D3DRENDERSTATE_ZENABLE] != D3DZB_FALSE;
					state.depthWrite = state.depthTest && rs[D3DRENDERSTATE_ZWRITEENABLE] != 0;
					const DWORD depthFunc = rs[D3DRENDERSTATE_ZFUNC];
					state.depthFunc = depthFunc >= D3DCMP_NEVER && depthFunc <= D3DCMP_ALWAYS ? static_cast<Compare>(depthFunc) : Compare::LessEqual;
					state.wireframe = wireframe;

					ShaderConstants& constants = state.constants;
					std::memset(&constants, 0, sizeof(constants));
					std::int32_t textureMask = 0;
					bool disabled = false;
					for (std::size_t stage = 0; stage < 4; ++stage) {
						const bool real = stage < StageCount && !disabled;
						const auto& states = stageStates[std::min<std::size_t>(stage, StageCount - 1)];
						if (!real || states[D3DTSS_COLOROP] == D3DTOP_DISABLE) {
							disabled = true;
							constants.colorOp[stage] = D3DTOP_DISABLE;
							constants.alphaOp[stage] = D3DTOP_DISABLE;
							if (stage < StageCount) state.textures[stage] = 0;
							continue;
						}
						constants.colorOp[stage] = static_cast<std::int32_t>(states[D3DTSS_COLOROP]);
						constants.colorArg1[stage] = static_cast<std::int32_t>(states[D3DTSS_COLORARG1]);
						constants.colorArg2[stage] = static_cast<std::int32_t>(states[D3DTSS_COLORARG2]);
						constants.alphaOp[stage] = static_cast<std::int32_t>(states[D3DTSS_ALPHAOP]);
						constants.alphaArg1[stage] = static_cast<std::int32_t>(states[D3DTSS_ALPHAARG1]);
						constants.alphaArg2[stage] = static_cast<std::int32_t>(states[D3DTSS_ALPHAARG2]);
						constants.texCoordIndex[stage] = static_cast<std::int32_t>(std::min<DWORD>(states[D3DTSS_TEXCOORDINDEX] & 0xFFFF, 2));
						SamplerState& sampler = state.samplers[stage];
						sampler.addressU = ToAddress(states[D3DTSS_ADDRESSU]);
						sampler.addressV = ToAddress(states[D3DTSS_ADDRESSV]);
						sampler.linear = states[D3DTSS_MAGFILTER] >= D3DTFG_LINEAR || states[D3DTSS_MINFILTER] >= D3DTFN_LINEAR;
						state.textures[stage] = 0;
						if (SurfaceObject* texture = boundTextures[stage]) {
							state.textures[stage] = UploadTexture(texture, rs[D3DRENDERSTATE_ZENABLE] != D3DZB_FALSE, sampler.addressU == Address::Wrap,
								sampler.addressV == Address::Wrap);
							if (state.textures[stage] != 0) textureMask |= 1 << stage;
						}
					}
					constants.misc[0] = rs[D3DRENDERSTATE_ALPHATESTENABLE] != 0 ? static_cast<std::int32_t>(rs[D3DRENDERSTATE_ALPHAFUNC]) : 0;
					constants.misc[1] = textureMask;
					ToFloats(rs[D3DRENDERSTATE_TEXTUREFACTOR], constants.textureFactor);
					const float width = renderTarget ? static_cast<float>(renderTarget->width) : 640.0f;
					const float height = renderTarget ? static_cast<float>(renderTarget->height) : 480.0f;
					constants.view[0] = 2.0f / width;
					// Clip space y: +1 at the top (DirectX), or -1 at the top (Vulkan's y points down).
					if (backend->FlipsY()) {
						constants.view[1] = 2.0f / height;
						constants.view[2] = -1.0f;
					}
					else {
						constants.view[1] = -2.0f / height;
						constants.view[2] = 1.0f;
					}
					constants.view[3] = (rs[D3DRENDERSTATE_ALPHAREF] & 0xFF) / 255.0f;
					// Every backend takes z from 0 to 1, as the game gives it.
					constants.depth[0] = 1.0f;
					constants.depth[1] = 0.0f;
					// The bump stage's matrix and luminance scale and offset (floats kept in the state's DWORDs).
					for (std::size_t stage = 0; stage < StageCount; ++stage) {
						const auto op = constants.colorOp[stage];
						if (op != D3DTOP_BUMPENVMAP && op != D3DTOP_BUMPENVMAPLUMINANCE) continue;
						const auto& states = stageStates[stage];
						std::memcpy(&constants.bumpMatrix[0], &states[D3DTSS_BUMPENVMAT00], sizeof(float));
						std::memcpy(&constants.bumpMatrix[1], &states[D3DTSS_BUMPENVMAT01], sizeof(float));
						std::memcpy(&constants.bumpMatrix[2], &states[D3DTSS_BUMPENVMAT10], sizeof(float));
						std::memcpy(&constants.bumpMatrix[3], &states[D3DTSS_BUMPENVMAT11], sizeof(float));
						std::memcpy(&constants.bumpLuminance[0], &states[D3DTSS_BUMPENVLSCALE], sizeof(float));
						std::memcpy(&constants.bumpLuminance[1], &states[D3DTSS_BUMPENVLOFFSET], sizeof(float));
						break;
					}
				}
				// texture_upscale: the picture as uploaded (no alpha bits: opaque), in upscaleScratch.
				std::vector<std::uint32_t> upscaleScratch;
				UpscaleSource UpscaleSourceOf(SurfaceObject* texture, bool wrapU, bool wrapV) {
					texture->PrepareRead();
					upscaleScratch.resize(texture->pixels.size());
					for (std::size_t i = 0; i < upscaleScratch.size(); ++i) upscaleScratch[i] = texture->alpha ? texture->pixels[i] : texture->pixels[i] | 0xFF000000;
					UpscaleSource source;
					source.pixels = upscaleScratch.data();
					source.width = texture->width;
					source.height = texture->height;
					source.wrapU = wrapU;
					source.wrapV = wrapV;
					return source;
				}
				// The sharper copy in place of gpuTexture (with its mip levels made from it); false if the card would not take it.
				bool UseUpscaled(SurfaceObject* texture, const UpscaledPicture& picture) {
					const bool mips = texture->gpuLevels > 1;
					const std::uint32_t levels = mips ? MipLevelCount(picture.width, picture.height) : 1;
					const std::uint32_t made = backend->CreateTexture(picture.width, picture.height, levels);
					if (made == 0) return false;
					if (texture->gpuTexture != 0) backend->DestroyTexture(texture->gpuTexture);
					texture->gpuTexture = made;
					texture->gpuLevels = levels;
					texture->gpuScale = picture.width / texture->width;
					backend->UpdateTexture(made, picture.pixels.data(), picture.width * 4);
					if (levels > 1) UploadMips(texture, picture.pixels.data(), picture.width, picture.height);
					return true;
				}
				// world: drawn by a depth-tested draw (the 3D world; menus, panels and text are not upscaled). wrapU, wrapV: how
				// the draw samples it.
				std::uint32_t UploadTexture(SurfaceObject* texture, bool world, bool wrapU, bool wrapV) {
					if (texture->kind == Kind::ZBuffer) return 0;
					if (texture->gpuTexture == 0) {
						// Made again (a new backend): from the picture as it is, upscaled again when next drawn in the world.
						texture->gpuScale = 1;
						if (texture->upscale != SurfaceObject::Upscale::Never) texture->upscale = SurfaceObject::Upscale::None;
					}
					else if (texture->gpuDirty && texture->upscale != SurfaceObject::Upscale::None && texture->upscale != SurfaceObject::Upscale::Never) {
						// The game changed the picture: the sharper copy is of the old one. One that keeps changing (a moving or
						// drawn-on texture) is left as it is from then on.
						texture->upscale = ++texture->upscaleChanges > 2 ? SurfaceObject::Upscale::Never : SurfaceObject::Upscale::None;
						if (texture->gpuScale != 1) {
							backend->DestroyTexture(texture->gpuTexture);
							texture->gpuTexture = 0;
							texture->gpuScale = 1;
						}
					}
					if (texture->gpuTexture == 0) {
						// texture_filtering: the game's own textures get mip levels (not bump maps, whose texels are offsets).
						const bool mips = textureMipmaps && texture->kind == Kind::Texture && texture->bump == Bump::None && (texture->width > 1 || texture->height > 1);
						texture->gpuLevels = mips ? MipLevelCount(texture->width, texture->height) : 1;
						texture->gpuTexture = backend->CreateTexture(texture->width, texture->height, texture->gpuLevels);
						if (texture->gpuTexture == 0 && texture->gpuLevels > 1) {
							texture->gpuLevels = 1;
							texture->gpuTexture = backend->CreateTexture(texture->width, texture->height);
						}
						texture->gpuDirty = true;
					}
					if (texture->gpuTexture != 0 && texture->gpuDirty && backend->PreparesTextures()) {
						// The renderer process converts the texels and makes the mip levels: only level 0 is sent, as the game has it.
						texture->PrepareRead();
						if (texture->bump != Bump::None) {
							backend->UpdateTextureWhole(texture->gpuTexture, texture->pixels.data(), texture->width * 2,
								texture->bump == Bump::DuDvLuminance ? TexelFormat::BumpDuDvLuminance : TexelFormat::BumpDuDv, false);
						}
						else {
							backend->UpdateTextureWhole(texture->gpuTexture, texture->pixels.data(), texture->Pitch(), texture->alpha ? TexelFormat::Bgra : TexelFormat::BgraOpaque,
								texture->gpuLevels > 1);
						}
						texture->gpuDirty = false;
					}
					if (texture->gpuTexture != 0 && texture->gpuDirty) {
						texture->PrepareRead();
						const std::uint32_t* top = nullptr;
						if (texture->bump != Bump::None) {
							const auto* texels = reinterpret_cast<const std::uint16_t*>(texture->pixels.data());
							uploadScratch.resize(static_cast<std::size_t>(texture->width) * texture->height);
							for (std::size_t i = 0; i < uploadScratch.size(); ++i) uploadScratch[i] = BumpTexel(texels[i], texture->bump);
							backend->UpdateTexture(texture->gpuTexture, uploadScratch.data(), texture->width * 4);
						}
						else if (texture->alpha) {
							top = texture->pixels.data();
							backend->UpdateTexture(texture->gpuTexture, top, texture->Pitch());
						}
						else {
							// No alpha bits: whatever the game left there must read as opaque.
							uploadScratch.resize(texture->pixels.size());
							for (std::size_t i = 0; i < uploadScratch.size(); ++i) uploadScratch[i] = texture->pixels[i] | 0xFF000000;
							top = uploadScratch.data();
							backend->UpdateTexture(texture->gpuTexture, top, texture->Pitch());
						}
						if (top != nullptr && texture->gpuLevels > 1) UploadMips(texture, top, texture->width, texture->height);
						texture->gpuDirty = false;
					}
					// texture_upscale: the first time it is drawn in the world, its picture goes to the worker; when the sharper copy is
					// ready, it takes gpuTexture's place (the game's own picture is drawn until then).
					if (texture->gpuTexture != 0 && world && upscaleFactor > 1 && texture->kind == Kind::Texture && texture->bump == Bump::None) {
						if (texture->upscale == SurfaceObject::Upscale::None) {
							texture->upscaleFactor = UpscaleFactorFor(texture->width, texture->height, upscaleFactor);
							if (texture->upscaleFactor < 2) texture->upscale = SurfaceObject::Upscale::Never;
							else if (backend->UpscalesTextures()) {
								// The renderer process upscales it in its own memory and swaps the copy in by itself; here it stays
								// the game's size (gpuScale 1). Done means only "handed over": a change of the picture hands it again.
								const UpscaleSource source = UpscaleSourceOf(texture, wrapU, wrapV);
								backend->UpscaleTexture(texture->gpuTexture, source.pixels, source.width, source.height, texture->upscaleFactor, wrapU, wrapV);
								texture->upscale = SurfaceObject::Upscale::Done;
								if (!upscaleLogged) {
									upscaleLogged = true;
									Logger::Debug("Renderer: texture upscaling is handed to the renderer process (first: " + std::to_string(texture->width) + "x"
										+ std::to_string(texture->height) + ", x" + std::to_string(texture->upscaleFactor) + ").");
								}
							}
							else {
								const UpscaleSource source = UpscaleSourceOf(texture, wrapU, wrapV);
								texture->upscaleKey = UpscaleKey(source, texture->upscaleFactor);
								RequestUpscale(texture->upscaleKey, source, texture->upscaleFactor);
								texture->upscale = SurfaceObject::Upscale::Waiting;
								texture->upscaleWaits = 0;
							}
						}
						if (texture->upscale == SurfaceObject::Upscale::Waiting) {
							if (const auto picture = FindUpscaled(texture->upscaleKey)) {
								texture->upscale = UseUpscaled(texture, *picture) ? SurfaceObject::Upscale::Done : SurfaceObject::Upscale::Never;
								if (!upscaleLogged && texture->upscale == SurfaceObject::Upscale::Done) {
									upscaleLogged = true;
									Logger::Debug("Renderer: texture upscaling is drawing (first: " + std::to_string(texture->width) + "x" + std::to_string(texture->height)
										+ " made " + std::to_string(picture->width) + "x" + std::to_string(picture->height) + ").");
								}
							}
							else if (++texture->upscaleWaits % 2000 == 0) {
								// Asked long ago and still not there (dropped from the kept pictures): asked again (once per key).
								RequestUpscale(texture->upscaleKey, UpscaleSourceOf(texture, wrapU, wrapV), texture->upscaleFactor);
							}
						}
					}
					return texture->gpuTexture;
				}
				// The rest of a texture's mip levels from its picture (level 0, width x height, rows packed), each made from the
				// one above it.
				void UploadMips(SurfaceObject* texture, const std::uint32_t* top, std::uint32_t topWidth, std::uint32_t topHeight) {
					const std::size_t count = static_cast<std::size_t>(topWidth) * topHeight;
					bool binaryAlpha = true;
					for (std::size_t i = 0; i < count && binaryAlpha; ++i) {
						const std::uint32_t alpha = top[i] >> 24;
						binaryAlpha = alpha == 0 || alpha == 255;
					}
					mipScratch[0].resize(count);
					mipScratch[1].resize(count);
					const std::uint32_t* from = top;
					std::uint32_t width = topWidth;
					std::uint32_t height = topHeight;
					for (std::uint32_t level = 1; level < texture->gpuLevels; ++level) {
						std::uint32_t* to = mipScratch[level & 1].data();
						HalveMip(from, width, height, to, binaryAlpha);
						width = MipLevelSize(width, 1);
						height = MipLevelSize(height, 1);
						backend->UpdateTexture(texture->gpuTexture, to, width * 4, level);
						from = to;
					}
				}

				HRESULT DoDraw(D3DPRIMITIVETYPE type, DWORD format, const void* vertices, DWORD vertexCount, const WORD* indices, DWORD indexCount) {
					if (!vertices || !indices || vertexCount == 0 || indexCount == 0) return D3D_OK;
					if (!renderTarget || !EnsureBackend()) return D3D_OK;
					if (!ConvertVertices(format, vertices, vertexCount)) return D3D_OK;
					BuildTriangles(type, indices, indexCount, vertexCount);
					if (indexScratch.empty()) return D3D_OK;
					// model_smoothing: the triangles of creatures and objects (ModelDetail::DrawingModels) made round, from all of them (the ones facing away too, so an
					// outline's both sides are known), then culled again. The ray tracer keeps the game's own. wall_smoothing: the terrain's too
					// (ModelDetail::DrawingTerrain), but only its walls' sides: floors and wall tops stay flat. highlight_bulge: the highlights and
					// selections drawn again over them (blended or not depth written, in the same kind of batch) are smoothed the same way and moved
					// out a little along their normals, so they follow the rounded shape and show outside it.
					// fog_smoothing: the fog of war's triangles in a terrain batch (ModelDetail::FogRanges says which vertices) are taken out and
					// reshaped on their own (FogShaping.h); the rest of the draw goes on as above.
					// What a draw needs is worked out here (ShapeRequest); the shaping itself is the DrawShaper's, here or in the renderer process.
					const bool models = ModelDetail::DrawingModels();
					float up[3]{};
					const bool terrain = !models && ModelDetail::DrawingTerrain() && WorldUp(up);
					const bool solid = SmoothingFits();
					const bool overlay = !solid && highlightBulge > 0.0f && OverlayFits();
					const std::uint32_t modelSegments = ModelSegmentsForView(smoothingSegments);
					const bool smoothRest = modelSegments != 0 && (models || terrain) && (solid || overlay);
					// A highlight outside those batches (the engine draws see-through triangles later, sorted by depth) is shaped only
					// when it is the same mesh as a smoothed shape drawn under it, so the rounded shape does not hide it. Effects and
					// shadows match nothing and are left alone.
					const bool looseOverlay = modelSegments != 0 && overlay && !models && !ModelDetail::DrawingTerrain();
					ShapeRequest request;
					if (smoothRest) request.flags |= ShapeRequest::Smooth;
					if (looseOverlay) request.flags |= ShapeRequest::Smooth | ShapeRequest::ReuseOnly;
					RayCamera fogCamera{};
					if (smoothingSegments != 0 && fogSmoothing && !models && (solid || OverlayFits()) && MarkFog(vertexCount) && RayTracing::Camera(fogCamera)) {
						request.flags |= ShapeRequest::Fog;
						std::memcpy(request.cameraPosition, fogCamera.position, sizeof(request.cameraPosition));
						std::memcpy(request.cameraRotation, fogCamera.rotation, sizeof(request.cameraRotation));
						request.fogBlend = static_cast<std::uint32_t>(FogBlendNow());
						request.fogSegments = FogSegmentsForView(smoothingSegments + 1);
						request.fogPullNearer = solid ? 0.0f : 0.003f;
					}
					const bool shape = request.flags != 0;
					if (shape) {
						request.segments = modelSegments;
						request.cull = renderStates[D3DRENDERSTATE_CULLMODE];
						const SmoothingProjection projection = SmoothingCamera();
						request.focal = projection.focal;
						request.centerX = projection.centerX;
						request.centerY = projection.centerY;
						if (terrain) {
							request.flags |= ShapeRequest::FlatUp;
							std::memcpy(request.flatUp, up, sizeof(request.flatUp));
						}
						if (solid) request.flags |= ShapeRequest::Remember;
						if (overlay && (smoothRest || looseOverlay)) {
							request.flags |= ShapeRequest::Reuse;
							// highlightBulge is pixels at 1080 lines; the same share of the frame at any size.
							request.bulgePixels = highlightBulge * static_cast<float>(renderTarget->height) / 1080.0f;
							request.outward = OutwardSign();
							// Half a percent of the depth: in front of a rounded body even where the highlight's corners are not the body's.
							request.pullNearer = 0.005f;
						}
						ListTriangles(type, indices, indexCount, vertexCount, false, smoothInput);
					}
					if (!renderTarget->gpuCurrent) {
						UploadFrameTimed(renderTarget->pixels.data(), renderTarget->Pitch());
						renderTarget->gpuCurrent = true;
					}
					DrawState state;
					MakeState(state);
					// ray_tracing: whether this draw goes into the frame's scene (the game's own triangles, culled), as what
					// material. With the renderer process making the scene, the mark goes before the draw it is for.
					const float rayMaterial = RayMaterialFor(state, static_cast<std::uint32_t>(indexScratch.size() / 3));
					// bloom: a solid draw of the world (depth tested and written, not blended) makes the scene's end glow.
					if (state.depthTest && state.depthWrite && !state.blend) {
						bloomWorldDrawn = true;
						AoSample(vertexScratch.data(), vertexCount, indexScratch.data(), static_cast<std::uint32_t>(indexScratch.size()));
					}
					if (rayMaterial >= 0.0f && backend->CollectsRayScene()) backend->RayCollectNext(rayMaterial);
					const std::uint8_t* kinds = (request.flags & ShapeRequest::Fog) != 0 ? fogKinds.data() : nullptr;
					if (shape && backend->ShapesDraws()) {
						if (kinds != nullptr) SendFogTiles();
						if (!shapingHandedLogged) {
							shapingHandedLogged = true;
							Logger::Debug("Renderer: model smoothing and fog shaping are done in the renderer process (see its log).");
						}
						backend->DrawShaped(state, &request, sizeof(request), vertexScratch.data(), vertexCount, kinds, smoothInput.data(),
							static_cast<std::uint32_t>(smoothInput.size()));
					}
					else if (shape) {
						drawShaper.UseFogTiles(&ModelDetail::FogTileState);
						const ShapedDraw drawn = drawShaper.Shape(request, vertexScratch.data(), vertexCount, kinds, smoothInput.data(),
							static_cast<std::uint32_t>(smoothInput.size()), &state);
						if (drawn.indexCount != 0) backend->Draw(state, drawn.vertices, drawn.vertexCount, drawn.indices, drawn.indexCount);
					}
					else backend->Draw(state, vertexScratch.data(), vertexCount, indexScratch.data(), static_cast<std::uint32_t>(indexScratch.size()));
					// The ray tracer takes the game's own triangles (culled), shaped or not.
					if (rayMaterial >= 0.0f) RayAdd(vertexScratch.data(), vertexCount, indexScratch.data(), static_cast<std::uint32_t>(indexScratch.size()), rayMaterial);
					renderTarget->cpuCurrent = false;
					return D3D_OK;
				}
		};

		// ---- Direct3D (versions 1, 2 and 3 in one object).
		class Direct3DObject final : public IDirect3D, public IDirect3D2, public IDirect3D3 {
			public:
				STDMETHOD(QueryInterface)(REFIID id, void** object) override;
				STDMETHOD_(ULONG, AddRef)() override { return 2; }
				STDMETHOD_(ULONG, Release)() override { return 1; }
				STDMETHOD(Initialize)(REFCLSID) override { return DDERR_ALREADYINITIALIZED; }
				STDMETHOD(EnumDevices)(LPD3DENUMDEVICESCALLBACK callback, LPVOID context) override {
					if (!callback) return DDERR_INVALIDPARAMS;
					D3DDEVICEDESC hardware = DeviceDescription();
					D3DDEVICEDESC software{};
					software.dwSize = sizeof(software);
					static char name[] = "KeeperForge2";
					static char description[] = "KeeperForge2 renderer";
					GUID guid = IID_IDirect3DHALDevice;
					callback(&guid, description, name, &hardware, &software, context);
					return D3D_OK;
				}
				STDMETHOD(CreateLight)(LPDIRECT3DLIGHT*, IUnknown*) override KF_UNUSED("Direct3D::CreateLight")
				STDMETHOD(CreateMaterial)(LPDIRECT3DMATERIAL*, IUnknown*) override KF_UNUSED("Direct3D::CreateMaterial")
				STDMETHOD(CreateMaterial)(LPDIRECT3DMATERIAL2*, IUnknown*) override KF_UNUSED("Direct3D2::CreateMaterial")
				STDMETHOD(CreateMaterial)(LPDIRECT3DMATERIAL3*, LPUNKNOWN) override KF_UNUSED("Direct3D3::CreateMaterial")
				STDMETHOD(CreateViewport)(LPDIRECT3DVIEWPORT* out, IUnknown*) override {
					if (!out) return DDERR_INVALIDPARAMS;
					*out = reinterpret_cast<LPDIRECT3DVIEWPORT>(static_cast<IDirect3DViewport3*>(&viewport));
					return D3D_OK;
				}
				STDMETHOD(CreateViewport)(LPDIRECT3DVIEWPORT2* out, IUnknown*) override {
					if (!out) return DDERR_INVALIDPARAMS;
					*out = reinterpret_cast<LPDIRECT3DVIEWPORT2>(static_cast<IDirect3DViewport3*>(&viewport));
					return D3D_OK;
				}
				STDMETHOD(CreateViewport)(LPDIRECT3DVIEWPORT3* out, LPUNKNOWN) override {
					if (!out) return DDERR_INVALIDPARAMS;
					*out = &viewport;
					return D3D_OK;
				}
				STDMETHOD(FindDevice)(LPD3DFINDDEVICESEARCH, LPD3DFINDDEVICERESULT) override KF_UNUSED("Direct3D::FindDevice")
				STDMETHOD(CreateDevice)(REFCLSID, LPDIRECTDRAWSURFACE, LPDIRECT3DDEVICE2*) override KF_UNUSED("Direct3D2::CreateDevice")
				STDMETHOD(CreateDevice)(REFCLSID, LPDIRECTDRAWSURFACE4 surface, LPDIRECT3DDEVICE3* out, LPUNKNOWN) override {
					Guard lock(layerMutex);
					SurfaceObject* target = SurfaceObject::From(surface);
					if (!target || !out) return DDERR_INVALIDPARAMS;
					auto* device = new DeviceObject();
					device->SetTarget(target);
					*out = device;
					return D3D_OK;
				}
				STDMETHOD(CreateVertexBuffer)(LPD3DVERTEXBUFFERDESC, LPDIRECT3DVERTEXBUFFER*, DWORD, LPUNKNOWN) override KF_UNUSED("Direct3D3::CreateVertexBuffer")
				STDMETHOD(EnumZBufferFormats)(REFCLSID, LPD3DENUMPIXELFORMATSCALLBACK callback, LPVOID context) override {
					if (!callback) return DDERR_INVALIDPARAMS;
					for (const DWORD bits : { 16u, 24u, 32u }) {
						DDPIXELFORMAT format{};
						format.dwSize = sizeof(format);
						format.dwFlags = DDPF_ZBUFFER;
						format.dwZBufferBitDepth = bits;
						format.dwZBitMask = bits == 16 ? 0xFFFF : 0xFFFFFF;
						if (callback(&format, context) != D3DENUMRET_OK) break;
					}
					return D3D_OK;
				}
				STDMETHOD(EvictManagedTextures)() override { return D3D_OK; }
		};
		Direct3DObject direct3D;

		HRESULT DeviceObject::GetDirect3D(LPDIRECT3D3* out) {
			if (!out) return DDERR_INVALIDPARAMS;
			*out = static_cast<IDirect3D3*>(&direct3D);
			return D3D_OK;
		}

		// ---- DirectDraw (versions 1, 2 and 4 in one object).
		class DirectDrawObject final : public IDirectDraw, public IDirectDraw2, public IDirectDraw4 {
			public:
				STDMETHOD(QueryInterface)(REFIID id, void** object) override {
					if (!object) return E_POINTER;
					*object = nullptr;
					if (IsEqualGUID(id, IID_IUnknown) || IsEqualGUID(id, IID_IDirectDraw)) *object = static_cast<IDirectDraw*>(this);
					else if (IsEqualGUID(id, IID_IDirectDraw2)) *object = static_cast<IDirectDraw2*>(this);
					else if (IsEqualGUID(id, IID_IDirectDraw4)) *object = static_cast<IDirectDraw4*>(this);
					else if (IsEqualGUID(id, IID_IDirect3D)) *object = static_cast<IDirect3D*>(&direct3D);
					else if (IsEqualGUID(id, IID_IDirect3D2)) *object = static_cast<IDirect3D2*>(&direct3D);
					else if (IsEqualGUID(id, IID_IDirect3D3)) *object = static_cast<IDirect3D3*>(&direct3D);
					else {
						LogUnused("DirectDraw::QueryInterface (unknown interface)");
						return E_NOINTERFACE;
					}
					return DD_OK;
				}
				// One DirectDraw for the whole game, never freed (the game makes and drops several while it starts).
				STDMETHOD_(ULONG, AddRef)() override { return 2; }
				STDMETHOD_(ULONG, Release)() override { return 1; }
				STDMETHOD(Compact)() override { return DD_OK; }
				STDMETHOD(CreateClipper)(DWORD, LPDIRECTDRAWCLIPPER*, IUnknown*) override KF_UNUSED("DirectDraw::CreateClipper")
				STDMETHOD(CreatePalette)(DWORD, LPPALETTEENTRY, LPDIRECTDRAWPALETTE*, IUnknown*) override KF_UNUSED("DirectDraw::CreatePalette")
				STDMETHOD(CreateSurface)(LPDDSURFACEDESC description, LPDIRECTDRAWSURFACE* out, IUnknown*) override {
					if (!description || !out) return DDERR_INVALIDPARAMS;
					DDSURFACEDESC2 wider{};
					std::memcpy(&wider, description, std::min<DWORD>(description->dwSize, offsetof(DDSURFACEDESC, ddsCaps)));
					wider.ddsCaps.dwCaps = description->ddsCaps.dwCaps;
					wider.dwFlags = description->dwFlags;
					SurfaceObject* surface = nullptr;
					const HRESULT result = Create(wider, &surface);
					if (SUCCEEDED(result)) *out = reinterpret_cast<LPDIRECTDRAWSURFACE>(static_cast<IDirectDrawSurface2*>(surface));
					return result;
				}
				STDMETHOD(CreateSurface)(LPDDSURFACEDESC2 description, LPDIRECTDRAWSURFACE4* out, IUnknown*) override {
					if (!description || !out) return DDERR_INVALIDPARAMS;
					SurfaceObject* surface = nullptr;
					const HRESULT result = Create(*description, &surface);
					if (SUCCEEDED(result)) *out = static_cast<IDirectDrawSurface4*>(surface);
					return result;
				}
				STDMETHOD(DuplicateSurface)(LPDIRECTDRAWSURFACE, LPDIRECTDRAWSURFACE*) override KF_UNUSED("DirectDraw::DuplicateSurface")
				STDMETHOD(DuplicateSurface)(LPDIRECTDRAWSURFACE4, LPDIRECTDRAWSURFACE4*) override KF_UNUSED("DirectDraw4::DuplicateSurface")
				STDMETHOD(EnumDisplayModes)(DWORD, LPDDSURFACEDESC, LPVOID context, LPDDENUMMODESCALLBACK callback) override {
					if (!callback) return DDERR_INVALIDPARAMS;
					for (const auto& [width, height] : Modes()) {
						DDSURFACEDESC mode{};
						mode.dwSize = sizeof(mode);
						mode.dwFlags = DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT | DDSD_PITCH;
						mode.dwWidth = width;
						mode.dwHeight = height;
						mode.lPitch = static_cast<LONG>(width * 4);
						FillPixelFormat(mode.ddpfPixelFormat, false);
						if (callback(&mode, context) != DDENUMRET_OK) break;
					}
					return DD_OK;
				}
				STDMETHOD(EnumDisplayModes)(DWORD, LPDDSURFACEDESC2, LPVOID context, LPDDENUMMODESCALLBACK2 callback) override {
					if (!callback) return DDERR_INVALIDPARAMS;
					for (const auto& [width, height] : Modes()) {
						DDSURFACEDESC2 mode{};
						mode.dwSize = sizeof(mode);
						mode.dwFlags = DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT | DDSD_PITCH;
						mode.dwWidth = width;
						mode.dwHeight = height;
						mode.lPitch = static_cast<LONG>(width * 4);
						FillPixelFormat(mode.ddpfPixelFormat, false);
						if (callback(&mode, context) != DDENUMRET_OK) break;
					}
					return DD_OK;
				}
				STDMETHOD(EnumSurfaces)(DWORD, LPDDSURFACEDESC, LPVOID, LPDDENUMSURFACESCALLBACK) override KF_UNUSED("DirectDraw::EnumSurfaces")
				STDMETHOD(EnumSurfaces)(DWORD, LPDDSURFACEDESC2, LPVOID, LPDDENUMSURFACESCALLBACK2) override KF_UNUSED("DirectDraw4::EnumSurfaces")
				STDMETHOD(FlipToGDISurface)() override { return DD_OK; }
				STDMETHOD(GetCaps)(LPDDCAPS hardware, LPDDCAPS software) override {
					DDCAPS caps{};
					caps.dwSize = sizeof(caps);
					caps.dwCaps = DDCAPS_3D | DDCAPS_BLT | DDCAPS_BLTCOLORFILL | DDCAPS_BLTDEPTHFILL | DDCAPS_BLTSTRETCH | DDCAPS_COLORKEY | DDCAPS_CANBLTSYSMEM;
					caps.dwCaps2 = DDCAPS2_WIDESURFACES | DDCAPS2_NO2DDURING3DSCENE | DDCAPS2_PRIMARYGAMMA;
					caps.dwCKeyCaps = DDCKEYCAPS_SRCBLT;
					caps.dwFXCaps = DDFXCAPS_BLTSTRETCHX | DDFXCAPS_BLTSTRETCHY | DDFXCAPS_BLTSHRINKX | DDFXCAPS_BLTSHRINKY;
					caps.dwZBufferBitDepths = DDBD_16 | DDBD_24 | DDBD_32;
					caps.dwVidMemTotal = 512u * 1024 * 1024;
					caps.dwVidMemFree = 512u * 1024 * 1024;
					caps.ddsCaps.dwCaps = DDSCAPS_3DDEVICE | DDSCAPS_BACKBUFFER | DDSCAPS_COMPLEX | DDSCAPS_FLIP | DDSCAPS_FRONTBUFFER | DDSCAPS_OFFSCREENPLAIN
						| DDSCAPS_PRIMARYSURFACE | DDSCAPS_SYSTEMMEMORY | DDSCAPS_TEXTURE | DDSCAPS_VIDEOMEMORY | DDSCAPS_VISIBLE | DDSCAPS_ZBUFFER | DDSCAPS_LOCALVIDMEM;
					if (hardware) CopyOut(hardware, caps);
					if (software) {
						DDCAPS none{};
						none.dwSize = sizeof(none);
						CopyOut(software, none);
					}
					return DD_OK;
				}
				STDMETHOD(GetDisplayMode)(LPDDSURFACEDESC out) override {
					if (!out) return DDERR_INVALIDPARAMS;
					DDSURFACEDESC mode{};
					mode.dwSize = sizeof(mode);
					mode.dwFlags = DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT | DDSD_PITCH;
					mode.dwWidth = modeWidth;
					mode.dwHeight = modeHeight;
					mode.lPitch = static_cast<LONG>(modeWidth * 4);
					FillPixelFormat(mode.ddpfPixelFormat, false);
					CopyOut(out, mode);
					return DD_OK;
				}
				STDMETHOD(GetDisplayMode)(LPDDSURFACEDESC2 out) override {
					if (!out) return DDERR_INVALIDPARAMS;
					DDSURFACEDESC2 mode{};
					mode.dwSize = sizeof(mode);
					mode.dwFlags = DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT | DDSD_PITCH;
					mode.dwWidth = modeWidth;
					mode.dwHeight = modeHeight;
					mode.lPitch = static_cast<LONG>(modeWidth * 4);
					FillPixelFormat(mode.ddpfPixelFormat, false);
					CopyOut(out, mode);
					return DD_OK;
				}
				STDMETHOD(GetFourCCCodes)(LPDWORD count, LPDWORD) override {
					if (count) *count = 0;
					return DD_OK;
				}
				STDMETHOD(GetGDISurface)(LPDIRECTDRAWSURFACE*) override KF_UNUSED("DirectDraw::GetGDISurface")
				STDMETHOD(GetGDISurface)(LPDIRECTDRAWSURFACE4*) override KF_UNUSED("DirectDraw4::GetGDISurface")
				STDMETHOD(GetMonitorFrequency)(LPDWORD frequency) override {
					if (frequency) *frequency = 60;
					return DD_OK;
				}
				STDMETHOD(GetScanLine)(LPDWORD line) override {
					if (line) *line = 0;
					return DD_OK;
				}
				STDMETHOD(GetVerticalBlankStatus)(LPBOOL blank) override {
					if (blank) *blank = TRUE;
					return DD_OK;
				}
				STDMETHOD(Initialize)(GUID*) override { return DDERR_ALREADYINITIALIZED; }
				STDMETHOD(RestoreDisplayMode)() override { return DD_OK; }
				// The game hands over several windows: while it lists the display modes it uses a hidden "ModeList"
				// window it then destroys (0x5B4E20), and later its own. The backend always draws into the latest one.
				STDMETHOD(SetCooperativeLevel)(HWND handle, DWORD) override {
					Guard lock(layerMutex);
					if (handle && handle != window) {
						window = handle;
						char name[64]{};
						GetClassNameA(handle, name, sizeof(name));
						RECT client{};
						GetClientRect(handle, &client);
						Logger::Debug(std::string("Renderer: the game's window is now \"") + name + "\" (" + std::to_string(client.right - client.left) + "x"
							+ std::to_string(client.bottom - client.top) + ").");
						MoveToWindow();
						WatchWindow(handle);
						StartRendererEarly();
					}
					return DD_OK;
				}
				STDMETHOD(SetDisplayMode)(DWORD width, DWORD height, DWORD) override { return SetMode(width, height); }
				STDMETHOD(SetDisplayMode)(DWORD width, DWORD height, DWORD, DWORD, DWORD) override { return SetMode(width, height); }
				STDMETHOD(WaitForVerticalBlank)(DWORD, HANDLE) override { return DD_OK; }
				STDMETHOD(GetAvailableVidMem)(LPDDSCAPS, LPDWORD total, LPDWORD free) override { return VideoMemory(total, free); }
				STDMETHOD(GetAvailableVidMem)(LPDDSCAPS2, LPDWORD total, LPDWORD free) override { return VideoMemory(total, free); }
				STDMETHOD(GetSurfaceFromDC)(HDC, LPDIRECTDRAWSURFACE4*) override KF_UNUSED("DirectDraw4::GetSurfaceFromDC")
				STDMETHOD(RestoreAllSurfaces)() override { return DD_OK; }
				STDMETHOD(TestCooperativeLevel)() override { return DD_OK; }
				STDMETHOD(GetDeviceIdentifier)(LPDDDEVICEIDENTIFIER identifier, DWORD) override {
					if (!identifier) return DDERR_INVALIDPARAMS;
					std::memset(identifier, 0, sizeof(*identifier));
					std::snprintf(identifier->szDriver, sizeof(identifier->szDriver), "KeeperForge2");
					std::snprintf(identifier->szDescription, sizeof(identifier->szDescription), "KeeperForge2 (%s)", ApiName(Current()));
					return DD_OK;
				}

			private:
				static HRESULT VideoMemory(LPDWORD total, LPDWORD free) {
					if (total) *total = 512u * 1024 * 1024;
					if (free) *free = 512u * 1024 * 1024;
					return DD_OK;
				}
				static std::vector<std::pair<std::uint32_t, std::uint32_t>> Modes() {
					std::vector<std::pair<std::uint32_t, std::uint32_t>> modes = { { 640, 480 }, { 800, 600 }, { 1024, 768 }, { 1280, 1024 }, { 1600, 1200 } };
					const std::pair<std::uint32_t, std::uint32_t> desktop{ static_cast<std::uint32_t>(GetSystemMetrics(SM_CXSCREEN)), static_cast<std::uint32_t>(GetSystemMetrics(SM_CYSCREEN)) };
					if (desktop.first >= 640 && desktop.second >= 480 && !std::ranges::contains(modes, desktop)) modes.push_back(desktop);
					return modes;
				}
				static HRESULT SetMode(DWORD width, DWORD height) {
					Guard lock(layerMutex);
					if (width == 0 || height == 0) return DDERR_INVALIDMODE;
					modeWidth = width;
					modeHeight = height;
					depthClearPending = true;
					// The log then tells for each screen mode (a video, the menu, a level) whether pictures reach the window.
					framePresents = 0;
					screenPresents = 0;
					Logger::Info("Renderer: screen mode " + std::to_string(width) + "x" + std::to_string(height) + ".");
					return DD_OK;
				}
				static HRESULT Create(const DDSURFACEDESC2& description, SurfaceObject** out) {
					Guard lock(layerMutex);
					const DWORD flags = description.dwFlags;
					const DWORD caps = (flags & DDSD_CAPS) != 0 ? description.ddsCaps.dwCaps : 0;
					const bool hasFormat = (flags & DDSD_PIXELFORMAT) != 0;
					const DDPIXELFORMAT& format = description.ddpfPixelFormat;
					std::uint32_t width = (flags & DDSD_WIDTH) != 0 ? description.dwWidth : modeWidth;
					std::uint32_t height = (flags & DDSD_HEIGHT) != 0 ? description.dwHeight : modeHeight;
					if ((flags & DDSD_ZBUFFERBITDEPTH) != 0 || (caps & DDSCAPS_ZBUFFER) != 0 || (hasFormat && (format.dwFlags & DDPF_ZBUFFER) != 0)) {
						*out = new SurfaceObject(Kind::ZBuffer, width, height, caps | DDSCAPS_ZBUFFER, false);
						return DD_OK;
					}
					// No FourCC (video) surfaces: the game then plays its videos through plain surfaces.
					if (hasFormat && (format.dwFlags & DDPF_FOURCC) != 0) return DDERR_INVALIDPIXELFORMAT;
					if (hasFormat && (format.dwFlags & DDPF_BUMPDUDV) != 0) {
						if (bumpMode == 0 || format.dwBumpBitCount != 16) return DDERR_INVALIDPIXELFORMAT;
						auto* surface = new SurfaceObject((caps & DDSCAPS_TEXTURE) != 0 ? Kind::Texture : Kind::Plain, width, height, caps, false);
						surface->bump = (format.dwFlags & DDPF_BUMPLUMINANCE) != 0 ? Bump::DuDvLuminance : Bump::DuDv;
						*out = surface;
						return DD_OK;
					}
					if (hasFormat && ((format.dwFlags & DDPF_RGB) == 0 || format.dwRGBBitCount != 32)) return DDERR_INVALIDPIXELFORMAT;
					const bool alpha = hasFormat && (format.dwFlags & DDPF_ALPHAPIXELS) != 0;
					if ((caps & DDSCAPS_PRIMARYSURFACE) != 0) {
						auto* front = new SurfaceObject(Kind::Primary, modeWidth, modeHeight, caps & ~(DDSCAPS_BACKBUFFER), false);
						if ((flags & DDSD_BACKBUFFERCOUNT) != 0 && description.dwBackBufferCount > 0) {
							front->attachedBack = new SurfaceObject(Kind::BackBuffer, modeWidth, modeHeight, (caps & ~(DDSCAPS_PRIMARYSURFACE | DDSCAPS_FRONTBUFFER | DDSCAPS_VISIBLE)) | DDSCAPS_BACKBUFFER, false);
						}
						primary = front;
						Logger::Debug("Renderer: the game made its screen, " + std::to_string(modeWidth) + "x" + std::to_string(modeHeight)
							+ (front->attachedBack ? " with a back buffer." : " without a back buffer."));
						*out = front;
						return DD_OK;
					}
					*out = new SurfaceObject((caps & DDSCAPS_TEXTURE) != 0 ? Kind::Texture : Kind::Plain, width, height, caps, alpha);
					return DD_OK;
				}
		};
		DirectDrawObject directDraw;

		HRESULT Direct3DObject::QueryInterface(REFIID id, void** object) {
			if (!object) return E_POINTER;
			*object = nullptr;
			if (IsEqualGUID(id, IID_IUnknown) || IsEqualGUID(id, IID_IDirect3D)) *object = static_cast<IDirect3D*>(this);
			else if (IsEqualGUID(id, IID_IDirect3D2)) *object = static_cast<IDirect3D2*>(this);
			else if (IsEqualGUID(id, IID_IDirect3D3)) *object = static_cast<IDirect3D3*>(this);
			else if (IsEqualGUID(id, IID_IDirectDraw)) *object = static_cast<IDirectDraw*>(&directDraw);
			else if (IsEqualGUID(id, IID_IDirectDraw2)) *object = static_cast<IDirectDraw2*>(&directDraw);
			else if (IsEqualGUID(id, IID_IDirectDraw4)) *object = static_cast<IDirectDraw4*>(&directDraw);
			else return E_NOINTERFACE;
			return D3D_OK;
		}

		// ---- Backends.
		// config.yml anti_aliasing. Not for the hidden test window, which only checks the API can start.
		AntiAliasing antiAliasingSetting = DefaultAntiAliasing;
		// config.yml crt_effect.
		CrtSettings crtSetting;
		std::unique_ptr<Backend> StartBackend(Api api, HWND target, bool probe = false) {
			// renderer_process: the API in the 64-bit renderer process, drawing on the same window; if it cannot, in this
			// process as before. The hidden test window only checks an API can start, so it stays in this process.
			if (rendererProcess && !probe) {
				std::unique_ptr<Backend> remote;
				if (earlyBackend && earlyApi == api && earlyWindow == target) remote = std::move(earlyBackend);
				else {
					earlyBackend.reset();
					remote = CreateRemoteBackend(api);
					remote->SetAntiAliasing(antiAliasingSetting);
					remote->SetAnisotropy(textureAnisotropy);
					remote->SetCrtEffect(crtSetting);
				}
				if (remote->Init(target)) return remote;
				Logger::Warning(std::string("Renderer: the renderer process could not draw with ") + ApiName(api) + "; drawing in the game's process instead.");
			}
			auto made = CreateBackend(api);
			if (!made) return nullptr;
			if (!probe) {
				made->SetAntiAliasing(antiAliasingSetting);
				made->SetAnisotropy(textureAnisotropy);
				made->SetCrtEffect(crtSetting);
			}
			if (!made->Init(target)) return nullptr;
			return made;
		}
		// renderer_process: the renderer process started on the game's own window as soon as it is handed over, so its API
		// (about a second for Vulkan) starts while the game goes on setting up (its screen modes, about two seconds)
		// instead of when it first draws. Only the game's main window ("_BullfrogLibScreen"), not the ModeList one.
		void StartRendererEarly() {
			if (!rendererProcess || backend || earlyBackend || backendFailed || !window) return;
			char name[64]{};
			GetClassNameA(window, name, sizeof(name));
			if (std::strcmp(name, "_BullfrogLibScreen") != 0) return;
			auto remote = CreateRemoteBackend(selectedApi);
			remote->SetAntiAliasing(antiAliasingSetting);
			remote->SetAnisotropy(textureAnisotropy);
			remote->SetCrtEffect(crtSetting);
			if (!remote->BeginInit(window)) return;
			earlyBackend = std::move(remote);
			earlyApi = selectedApi;
			earlyWindow = window;
			Logger::Debug(std::string("Renderer: the renderer process is starting ") + ApiName(selectedApi) + " on the game's window while the game sets up.");
		}
		// Surfaces whose picture is only on the card (CopyFrameOnCard), into memory, before their backend goes.
		void BringCardPicturesHome() {
			std::vector<SurfaceObject*> waiting;
			for (auto* source : blitSources) if (source->cardOnly) waiting.push_back(source);
			for (auto* source : waiting) source->PrepareRead();
		}
		// Hands every surface the new backend needs to it: the frame (from memory) and, as they are used, the textures.
		void AdoptBackend(std::unique_ptr<Backend> made) {
			backend = std::move(made);
			uiSmoothingSent = -1.0f;
			// A new renderer process has no fog tiles yet.
			sentFogGrid.clear();
			for (auto& icon : overlayIcons) icon = 0;
			for (auto* texture : textures) {
				texture->gpuTexture = 0;
				texture->gpuDirty = true;
				texture->gpuScale = 1;
				if (texture->upscale != SurfaceObject::Upscale::Never) texture->upscale = SurfaceObject::Upscale::None;
			}
			// Their pictures belonged to the old backend; made again when next blitted.
			for (auto* source : blitSources) {
				source->blitTexture = 0;
				source->blitDirty = true;
				// Read into memory before (BringCardPicturesHome) when the old backend could still give it.
				source->cardOnly = false;
			}
			blitSources.clear();
			// The old backend's copy of the screen is gone (MoveToWindow and Switch read it into memory first).
			if (primary) primary->shownOnCard = false;
			if (renderTarget) {
				backend->SetFrameSize(renderTarget->width, renderTarget->height);
				renderTarget->gpuCurrent = false;
				renderTarget->cpuCurrent = true;
			}
			depthClearPending = true;
		}
		// The window changed: the backend's swap chain belongs to the old one. The picture and textures go back into
		// memory and the backend starts again on the new window when it is next needed.
		void MoveToWindow() {
			if (!backend) return;
			if (renderTarget && !renderTarget->cpuCurrent) {
				backend->ReadFrame(renderTarget->pixels.data(), renderTarget->Pitch());
				renderTarget->cpuCurrent = true;
			}
			if (primary) primary->PrepareRead();
			BringCardPicturesHome();
			for (auto* texture : textures) texture->gpuTexture = 0;
			backend.reset();
			backendFailed = false;
			Logger::Debug("Renderer: the game moved to another window.");
		}
		// The hang watchdog: the game once stopped for good (the PC had to be switched off; the log just ended, with no
		// crash report). Once a second it checks whether a thread has held the renderer's lock for more than 5 s, or
		// whether nothing was shown for 10 s while the game is in front, and logs where the threads involved are, so
		// the next hang can be found. Each case is logged once until it clears.
		DWORD WINAPI Watchdog(LPVOID) {
			DWORD reportedOwner = 0;
			ULONGLONG reportedSince = 0;
			bool reportedStill = false;
			for (;;) {
				Sleep(1000);
				const DWORD owner = lockOwner;
				const ULONGLONG since = lockSince;
				// Read after the lock's time: a lock taken in between is not counted as held for ages.
				const ULONGLONG now = GetTickCount64();
				if (owner != 0 && now > since && now - since > 5000 && !(owner == reportedOwner && since == reportedSince)) {
					reportedOwner = owner;
					reportedSince = since;
					Logger::Warning("Renderer: thread " + std::to_string(owner) + " has held the renderer's lock for " + std::to_string((now - since) / 1000) + " s. It is "
						+ CrashHandler::DescribeThread(owner));
					const DWORD shower = frameThread;
					if (shower != 0 && shower != owner) Logger::Warning("Renderer: the thread that shows frames (" + std::to_string(shower) + ") is " + CrashHandler::DescribeThread(shower));
				}
				const ULONGLONG shown = lastShown;
				const bool inFront = appActive && window && IsWindow(window) && !IsIconic(window);
				if (shown != 0 && now - shown < 10000) reportedStill = false;
				else if (shown != 0 && inFront && !reportedStill) {
					reportedStill = true;
					const DWORD shower = frameThread;
					Logger::Warning("Renderer: nothing was shown for " + std::to_string((now - shown) / 1000) + " s while the game is in front (a long load does this too). "
						+ (owner != 0 ? "Thread " + std::to_string(owner) + " holds the renderer's lock. " : std::string("No thread holds the renderer's lock. "))
						+ "The thread that shows frames (" + std::to_string(shower) + ") is " + (shower != 0 ? CrashHandler::DescribeThread(shower) : std::string("not known")));
				}
			}
		}
		void StartWatchdog() {
			static bool started = false;
			if (started) return;
			started = true;
			if (HANDLE thread = CreateThread(nullptr, 0, &Watchdog, nullptr, 0, nullptr)) CloseHandle(thread);
		}
		bool ClearOnCard(SurfaceObject* surface, std::uint32_t color) {
			// Not while a video plays: its pictures are taken from the memory copy.
			if (!gpuClears || !surface || surface != renderTarget || surface->kind == Kind::Primary || videoArea) return false;
			if (!EnsureBackend()) return false;
			backend->ClearFrame(color);
			// The memory copy is now out of date; it is read back only if the game reads or partly writes the frame.
			surface->cpuCurrent = false;
			surface->gpuCurrent = true;
			++frameStats.gpuClears;
			return true;
		}
		// The source's memory picture as the backend's texture, made again only when it or the color key changed.
		// Keyed pixels get alpha 0 (the draw's alpha test drops them); every other pixel is opaque.
		std::vector<std::uint32_t> blitScratch;
		bool UploadBlitPicture(SurfaceObject* source, bool keyed, std::uint32_t keyLow, std::uint32_t keyHigh) {
			if (source->blitTexture == 0) {
				source->blitTexture = backend->CreateTexture(source->width, source->height);
				if (source->blitTexture == 0) return false;
				source->blitDirty = true;
				blitSources.insert(source);
			}
			if (!source->blitDirty && source->blitKeyed == keyed && (!keyed || (source->blitKeyLow == keyLow && source->blitKeyHigh == keyHigh))) return true;
			blitScratch.resize(source->pixels.size());
			for (std::size_t i = 0; i < blitScratch.size(); ++i) {
				const std::uint32_t pixel = source->pixels[i];
				const std::uint32_t color = pixel & 0x00FFFFFF;
				blitScratch[i] = keyed && color >= keyLow && color <= keyHigh ? 0 : pixel | 0xFF000000;
			}
			backend->UpdateTexture(source->blitTexture, blitScratch.data(), source->width * 4);
			source->blitDirty = false;
			source->blitKeyed = keyed;
			source->blitKeyLow = keyLow;
			source->blitKeyHigh = keyHigh;
			++frameStats.blitUploads;
			return true;
		}
		bool BlitOnCard(SurfaceObject* target, SurfaceObject* source, const RECT& from, const RECT& to, bool keyed, std::uint32_t keyLow, std::uint32_t keyHigh) {
			if (!gpuBlits || !target || target != renderTarget || target->kind == Kind::Primary || videoArea || !backend) return false;
			if (!source || source == target || source->kind == Kind::Primary || source->kind == Kind::ZBuffer) return false;
			// Only while the card has the newest frame: when only memory has it, the blit there is cheaper than
			// uploading the whole frame for it.
			if (!target->gpuCurrent) return false;
			// Parts outside the source are skipped in memory; the card would stretch its edge instead.
			if (from.left < 0 || from.top < 0 || from.right > static_cast<LONG>(source->width) || from.bottom > static_cast<LONG>(source->height)) return false;
			if (from.right <= from.left || from.bottom <= from.top || to.right <= to.left || to.bottom <= to.top) return true;
			// A picture only on the card (copied there from the frame) is drawn from there as it is; a keyed blit needs it
			// in memory to mark its keyed pixels.
			if (!source->cardOnly || keyed) source->PrepareRead();
			keyLow &= 0x00FFFFFF;
			keyHigh &= 0x00FFFFFF;
			if (!UploadBlitPicture(source, keyed, keyLow, keyHigh)) return false;

			// One texture stage that takes the texture as it is, no blending, no depth, point sampling; with a key the
			// alpha test (alpha greater than 0) drops the keyed pixels.
			DrawState state;
			state.blend = false;
			state.depthTest = false;
			state.depthWrite = false;
			state.depthFunc = Compare::Always;
			ShaderConstants& constants = state.constants;
			std::memset(&constants, 0, sizeof(constants));
			for (int stage = 0; stage < 4; ++stage) {
				constants.colorOp[stage] = D3DTOP_DISABLE;
				constants.alphaOp[stage] = D3DTOP_DISABLE;
			}
			constants.colorOp[0] = D3DTOP_SELECTARG1;
			constants.colorArg1[0] = D3DTA_TEXTURE;
			constants.alphaOp[0] = D3DTOP_SELECTARG1;
			constants.alphaArg1[0] = D3DTA_TEXTURE;
			constants.misc[0] = keyed ? D3DCMP_GREATER : 0;
			constants.misc[1] = 1;
			const float width = static_cast<float>(target->width);
			const float height = static_cast<float>(target->height);
			// As DeviceObject::MakeState sets them for the game's own draws.
			constants.view[0] = 2.0f / width;
			constants.view[1] = backend->FlipsY() ? 2.0f / height : -2.0f / height;
			constants.view[2] = backend->FlipsY() ? -1.0f : 1.0f;
			constants.view[3] = 0.0f;
			constants.depth[0] = 1.0f;
			constants.depth[1] = 0.0f;
			state.samplers[0] = { Address::Clamp, Address::Clamp, false };
			state.textures[0] = source->blitTexture;

			// The shaders add half a pixel (Direct3D 6 puts pixel centers on whole numbers), so corners half a pixel
			// back cover exactly the destination's pixels; nearest sampling then picks the same source pixels as the
			// copy in memory (for a stretched blit, within one pixel).
			const float left = static_cast<float>(to.left) - 0.5f;
			const float top = static_cast<float>(to.top) - 0.5f;
			const float right = static_cast<float>(to.right) - 0.5f;
			const float bottom = static_cast<float>(to.bottom) - 0.5f;
			const float u0 = static_cast<float>(from.left) / static_cast<float>(source->width);
			const float v0 = static_cast<float>(from.top) / static_cast<float>(source->height);
			const float u1 = static_cast<float>(from.right) / static_cast<float>(source->width);
			const float v1 = static_cast<float>(from.bottom) / static_cast<float>(source->height);
			Render::Vertex corners[4]{};
			const float places[4][4] = { { left, top, u0, v0 }, { right, top, u1, v0 }, { left, bottom, u0, v1 }, { right, bottom, u1, v1 } };
			for (int i = 0; i < 4; ++i) {
				corners[i].x = places[i][0];
				corners[i].y = places[i][1];
				corners[i].z = 0.0f;
				corners[i].rhw = 1.0f;
				corners[i].diffuse = 0xFFFFFFFF;
				corners[i].uv[0][0] = places[i][2];
				corners[i].uv[0][1] = places[i][3];
			}
			const std::uint16_t indices[6] = { 0, 1, 2, 2, 1, 3 };
			backend->Draw(state, corners, 4, indices, 6);
			// The frame changed on the card only.
			target->cpuCurrent = false;
			++frameStats.gpuBlits;
			return true;
		}
		bool CopyFrameOnCard(SurfaceObject* target, SurfaceObject* source, const RECT& from, const RECT& to, bool keyed) {
			if (!gpuBlits || !backend || videoArea || keyed) return false;
			if (!source || source != renderTarget || source->cpuCurrent || !source->gpuCurrent) return false;
			if (!target || target == source || target->kind == Kind::Primary || target->kind == Kind::ZBuffer) return false;
			// Pixel for pixel, from inside the frame to inside the target.
			const LONG width = from.right - from.left;
			const LONG height = from.bottom - from.top;
			if (width <= 0 || height <= 0 || to.right - to.left != width || to.bottom - to.top != height) return false;
			if (to.left < 0 || to.top < 0 || to.right > static_cast<LONG>(target->width) || to.bottom > static_cast<LONG>(target->height)) return false;
			if (from.left < 0 || from.top < 0 || from.right > static_cast<LONG>(source->width) || from.bottom > static_cast<LONG>(source->height)) return false;
			// The texture holds no more than the frame can read back (ReadTexture).
			if (target->width > source->width || target->height > source->height) return false;
			const bool whole = to.left == 0 && to.top == 0 && width == static_cast<LONG>(target->width) && height == static_cast<LONG>(target->height);
			if (!whole && !target->cardOnly) {
				// Part of it: the rest of its picture must be in the texture first (once; it stays on the card after).
				target->PrepareRead();
				if (!UploadBlitPicture(target, false, 0, 0)) return false;
			}
			else if (target->blitTexture == 0) {
				target->blitTexture = backend->CreateTexture(target->width, target->height);
				if (target->blitTexture == 0) return false;
				blitSources.insert(target);
			}
			backend->CopyFrameToTexture(target->blitTexture, static_cast<std::uint32_t>(from.left), static_cast<std::uint32_t>(from.top),
				static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), static_cast<std::uint32_t>(to.left), static_cast<std::uint32_t>(to.top));
			// The texture is the picture now, unkeyed; memory is not. A 3D texture made from it is made again.
			target->cardOnly = true;
			target->blitDirty = false;
			target->blitKeyed = false;
			if (target->kind == Kind::Texture) target->gpuDirty = true;
			++frameStats.gpuCopies;
			static int logged = 0;
			if (logged < 3) {
				++logged;
				char text[160];
				std::snprintf(text, sizeof(text), "Renderer: copied %ldx%ld at %ld,%ld out of the %ux%u frame into a surface on the graphics card.",
					width, height, from.left, from.top, source->width, source->height);
				Logger::Debug(text);
			}
			return true;
		}
		// ---- Ray tracing (config.yml ray_tracing; RayScene.h; docs/game/ray-tracing.md). The scene is every solid draw of
		// a Direct3D scene (depth tested and written, not blended: the world, not effects or the 2D panels). At EndScene
		// it is traced at half the frame's size into a texture of how open each point is, which is then laid over the frame
		// multiplying it (darker where closed in), before the game draws its panels.
		RayScene rayScene;
		std::uint32_t rayTexture = 0;
		const Backend* rayTextureOwner = nullptr;
		std::uint32_t rayTextureWidth = 0;
		std::uint32_t rayTextureHeight = 0;
		std::uint32_t rayTraces = 0;
		bool rayFailureLogged = false;
		bool rayDroppedLogged = false;
		// Rays per pixel, how far they look in the scene's typical edges (a tile's side), and the fewest triangles worth
		// tracing (fewer: a menu's picture, nothing to darken).
		constexpr std::uint32_t RayAoRays = 6;
		constexpr float RayAoReach = 1.0f;
		constexpr std::uint32_t RayMinimumTriangles = 64;
		// Traces logged: the first ones, then one in this many.
		constexpr std::uint32_t RayLogEvery = 1800;

		bool RayTracingActive() { return rayTracing && (rayOcclusion || rayShadows || rayReflections || rayBounce) && backend && backend->CanRayTrace(); }
		// The engine's camera for the scene being collected (read when it starts), and the lights for shadows.
		RayCamera rayCamera{};
		bool rayCameraValid = false;
		constexpr std::uint32_t RayMostLights = 64;
		RayLightInfo rayLightInfos[RayMostLights];
		std::vector<RayLight> rayLights;
		// The light every point gets besides the scene's lights, against which shadows are weighed (a light's full share
		// is about 1).
		constexpr float RayAmbient = 0.35f;
		// Reflections: how strongly they show, and how far their rays look (in typical edges, about tiles).
		constexpr float RayReflectionStrength = 0.6f;
		constexpr float RayReflectionReach = 12.0f;
		// Bounce light: how strongly it is added, and how far its rays look (in typical edges).
		constexpr float RayBounceStrength = 0.5f;
		constexpr float RayBounceReach = 5.0f;
		// The reflections' and the bounced light's textures (the same size as the lighting's).
		std::uint32_t rayReflectionTexture = 0;
		std::uint32_t rayBounceTexture = 0;
		// The scene is made in the renderer process (Backend::CollectsRayScene) from the draws it gets: only marks go there
		// before each draw, and the count of triangles is kept here. The backend the scene was begun with, so a scene is
		// never finished on another one.
		bool rayCollectRemote = false;
		std::uint32_t rayRemoteTriangles = 0;
		const Backend* rayCollectBackend = nullptr;
		std::uint32_t RayTriangleCount() { return rayCollectRemote ? rayRemoteTriangles : rayScene.TriangleCount(); }
		// The scene thrown away, on this side and the renderer process's.
		void RayClear() {
			if (rayScene.Begun() && rayCollectRemote && backend && backend.get() == rayCollectBackend) backend->RayDropScene();
			rayScene.Clear();
			rayRemoteTriangles = 0;
		}
		// ray_tracing_rate: a scene between traces is not collected (no triangles, no tree, no trace); at its end the last
		// result is laid over the frame again, if it is recent and the frame's size has not changed.
		bool raySkipping = false;
		std::uint32_t raySkippedTriangles = 0;
		std::int64_t rayLastTrace = 0;
		std::uint32_t rayLastFrameWidth = 0;
		std::uint32_t rayLastFrameHeight = 0;
		bool rayLastLighting = false;
		bool rayLastBouncing = false;
		bool rayLastReflecting = false;
		// A last result older than this is not shown again (the view has moved on).
		constexpr double RayReuseMs = 250.0;
		// Water and lava: the game bump maps them (a texture stage of BUMPENVMAP or BUMPENVMAPLUMINANCE).
		bool RayMirror(const DrawState& state) {
			for (int stage = 0; stage < 3; ++stage) {
				const auto op = state.constants.colorOp[stage];
				if (op == D3DTOP_BUMPENVMAP || op == D3DTOP_BUMPENVMAPLUMINANCE) return true;
			}
			return false;
		}

		// Whether a draw goes into the frame's scene, and as what (RayMaterialSolid or Mirror; below 0: not). Starts the scene
		// with the frame's first such draw.
		float RayMaterialFor(const DrawState& state, std::uint32_t triangleCount) {
			if (!RayTracingActive() || !renderTarget || triangleCount == 0) return -1.0f;
			// Solid draws (the world), and water and lava even when blended (they reflect; other rays pass through them).
			const bool mirror = RayMirror(state);
			if (!state.depthTest || (!mirror && (state.blend || !state.depthWrite))) return -1.0f;
			if (raySkipping) {
				raySkippedTriangles += triangleCount;
				return -1.0f;
			}
			if (!rayScene.Begun() && rayRate != 0 && rayLastTrace != 0 && TicksToMs(Ticks() - rayLastTrace) < 1000.0 / rayRate) {
				raySkipping = true;
				raySkippedTriangles = triangleCount;
				return -1.0f;
			}
			// A scene begun with a backend that has since been replaced is not added to.
			if (rayScene.Begun() && rayCollectBackend != backend.get()) return -1.0f;
			if (!rayScene.Begun()) {
				// The engine's own projection when it has one that fits this frame; else the middle and WidescreenCamera's
				// focal length.
				rayCameraValid = RayTracing::Camera(rayCamera) && rayCamera.centerX > 0.0f && rayCamera.centerX < static_cast<float>(renderTarget->width)
					&& rayCamera.centerY > 0.0f && rayCamera.centerY < static_cast<float>(renderTarget->height);
				if (rayCameraValid) rayScene.Begin(renderTarget->width, renderTarget->height, rayCamera.focal, rayCamera.centerX, rayCamera.centerY);
				else {
					rayScene.Begin(renderTarget->width, renderTarget->height, WidescreenCamera::FocalLength(renderTarget->height),
						static_cast<float>(renderTarget->width) * 0.5f, static_cast<float>(renderTarget->height) * 0.5f);
				}
				rayCollectBackend = backend.get();
				rayCollectRemote = backend->CollectsRayScene();
				rayRemoteTriangles = 0;
				if (rayCollectRemote) backend->RayBeginScene(rayScene.Width(), rayScene.Height(), rayScene.Focal(), rayScene.CenterX(), rayScene.CenterY());
			}
			if (rayCollectRemote) rayRemoteTriangles += triangleCount;
			return mirror ? RayMaterialMirror : RayMaterialSolid;
		}
		// A draw's triangles into the scene made here (with the renderer process making it, its mark was sent instead).
		void RayAdd(const Vertex* vertices, std::uint32_t vertexCount, const std::uint16_t* indices, std::uint32_t indexCount, float material) {
			if (rayCollectRemote || !rayScene.Begun()) return;
			rayScene.Add(vertices, vertexCount, indices, indexCount, material);
		}

		void RayDropScene() {
			raySkipping = false;
			if (!rayScene.Begun()) return;
			if (!rayDroppedLogged && RayTriangleCount() >= RayMinimumTriangles) {
				rayDroppedLogged = true;
				Logger::Debug("Ray tracing: a frame was shown with its scene never ended (" + std::to_string(RayTriangleCount()) + " triangles); not traced.");
			}
			RayClear();
		}

		// The trace's results laid over the frame: the lighting multiplied in, the bounced light added in its own color, the
		// reflections mixed in by their alpha.
		void RayDrawOverlay(bool lighting, bool bouncing, bool reflecting) {
			// Laid over the frame: color times the texture (blend zero and source color), stretched with linear sampling.
			DrawState state;
			state.blend = true;
			state.source = Blend::Zero;
			state.destination = Blend::SrcColor;
			state.depthTest = false;
			state.depthWrite = false;
			state.depthFunc = Compare::Always;
			ShaderConstants& constants = state.constants;
			std::memset(&constants, 0, sizeof(constants));
			for (int stage = 0; stage < 4; ++stage) {
				constants.colorOp[stage] = D3DTOP_DISABLE;
				constants.alphaOp[stage] = D3DTOP_DISABLE;
			}
			constants.colorOp[0] = D3DTOP_SELECTARG1;
			constants.colorArg1[0] = D3DTA_TEXTURE;
			constants.alphaOp[0] = D3DTOP_SELECTARG1;
			constants.alphaArg1[0] = D3DTA_TEXTURE;
			constants.misc[1] = 1;
			const float frameWidth = static_cast<float>(renderTarget->width);
			const float frameHeight = static_cast<float>(renderTarget->height);
			constants.view[0] = 2.0f / frameWidth;
			constants.view[1] = backend->FlipsY() ? 2.0f / frameHeight : -2.0f / frameHeight;
			constants.view[2] = backend->FlipsY() ? -1.0f : 1.0f;
			constants.depth[0] = 1.0f;
			state.samplers[0] = { Address::Clamp, Address::Clamp, true };
			state.textures[0] = rayTexture;
			// The shaders add half a pixel, so corners half a pixel back cover the whole frame.
			Render::Vertex corners[4]{};
			const float places[4][4] = { { -0.5f, -0.5f, 0.0f, 0.0f }, { frameWidth - 0.5f, -0.5f, 1.0f, 0.0f },
				{ -0.5f, frameHeight - 0.5f, 0.0f, 1.0f }, { frameWidth - 0.5f, frameHeight - 0.5f, 1.0f, 1.0f } };
			for (int i = 0; i < 4; ++i) {
				corners[i].x = places[i][0];
				corners[i].y = places[i][1];
				corners[i].rhw = 1.0f;
				corners[i].diffuse = 0xFFFFFFFF;
				corners[i].uv[0][0] = places[i][2];
				corners[i].uv[0][1] = places[i][3];
			}
			const std::uint16_t quad[6] = { 0, 1, 2, 2, 1, 3 };
			if (lighting) backend->Draw(state, corners, 4, quad, 6);
			// The bounced light: each pixel brightened by it in its own color (blend dest color and one: frame * (1 +
			// bounce)), as the surface's own color would take the light that arrives.
			if (bouncing) {
				state.source = Blend::DestColor;
				state.destination = Blend::One;
				state.textures[0] = rayBounceTexture;
				backend->Draw(state, corners, 4, quad, 6);
			}
			// Then the reflections, mixed in by their alpha (0 where nothing reflects).
			if (reflecting) {
				state.source = Blend::SrcAlpha;
				state.destination = Blend::InvSrcAlpha;
				state.textures[0] = rayReflectionTexture;
				backend->Draw(state, corners, 4, quad, 6);
			}
			renderTarget->cpuCurrent = false;
		}
		// Between traces (ray_tracing_rate): the last result again, when it is recent and fits this frame.
		void RayShowLast() {
			if (!RayTracingActive() || !renderTarget || !renderTarget->gpuCurrent || raySkippedTriangles < RayMinimumTriangles) return;
			if (rayTextureOwner != backend.get() || rayTexture == 0 || rayLastTrace == 0) return;
			if (rayLastFrameWidth != renderTarget->width || rayLastFrameHeight != renderTarget->height) return;
			if (TicksToMs(Ticks() - rayLastTrace) > RayReuseMs) return;
			RayDrawOverlay(rayLastLighting, rayLastBouncing, rayLastReflecting);
		}

		void RayFinishScene() {
			if (raySkipping) {
				raySkipping = false;
				RayShowLast();
				return;
			}
			if (!rayScene.Begun()) return;
			if (rayCollectBackend != backend.get()) {
				// Begun with a backend that has been replaced: its scene went with it.
				rayScene.Clear();
				rayRemoteTriangles = 0;
				return;
			}
			if (!RayTracingActive() || !renderTarget || !renderTarget->gpuCurrent || RayTriangleCount() < RayMinimumTriangles
				|| rayScene.Width() != renderTarget->width || rayScene.Height() != renderTarget->height) {
				RayClear();
				return;
			}
			const std::int64_t started = Ticks();
			// The card's ray tracing hardware builds its own structures: the CPU's tree (most of this time with a big scene,
			// on the game's thread) is not made then. With the renderer process making the scene, nothing is built here.
			const bool rayTree = !rayCollectRemote && backend->NeedsRayTree();
			if (!rayCollectRemote) rayScene.Build(rayTree);
			const double buildMs = TicksToMs(Ticks() - started);
			const std::uint32_t width = (renderTarget->width + rayDivisor - 1) / rayDivisor;
			const std::uint32_t height = (renderTarget->height + rayDivisor - 1) / rayDivisor;
			// Checkerboard (see ray_ao.comp): every pixel when the buffers are new or the last trace is too old to fill in
			// the other half.
			bool traceAll = rayLastTrace == 0 || TicksToMs(Ticks() - rayLastTrace) > RayReuseMs
				|| rayLastFrameWidth != renderTarget->width || rayLastFrameHeight != renderTarget->height;
			if (rayTextureOwner != backend.get() || rayTextureWidth != width || rayTextureHeight != height) {
				traceAll = true;
				// Textures of a backend that is gone (switched) went with it.
				if (rayTextureOwner == backend.get()) {
					for (const std::uint32_t texture : { rayTexture, rayReflectionTexture, rayBounceTexture }) if (texture != 0) backend->DestroyTexture(texture);
				}
				rayTexture = backend->CreateTexture(width, height);
				rayReflectionTexture = backend->CreateTexture(width, height);
				rayBounceTexture = backend->CreateTexture(width, height);
				rayTextureOwner = backend.get();
				rayTextureWidth = width;
				rayTextureHeight = height;
			}
			if (rayTexture == 0) {
				RayClear();
				return;
			}
			const RaySceneData data = rayCollectRemote ? RaySceneData{} : rayScene.Data();
			RayTraceSettings settings;
			settings.width = width;
			settings.height = height;
			settings.frameWidth = static_cast<float>(renderTarget->width);
			settings.frameHeight = static_cast<float>(renderTarget->height);
			settings.centerX = rayScene.CenterX();
			settings.centerY = rayScene.CenterY();
			settings.focal = rayScene.Focal();
			// With the renderer process making the scene, the reaches go in typical edges and are measured there.
			const float typicalEdge = rayCollectRemote ? 1.0f : rayScene.TypicalEdge();
			settings.radius = rayCollectRemote ? RayAoReach : (std::max)(typicalEdge * RayAoReach, 1e-6f);
			// Fewer rays where fewer pixels are traced anyway: high 6, medium 4, low 3 (bounce light takes half, at least 2).
			settings.rays = rayDivisor <= 2 ? RayAoRays : rayDivisor == 3 ? 4u : 3u;
			settings.frame = (rayTraces & 1u) | (traceAll ? 2u : 0u);
			settings.nodeCount = data.nodeCount;
			settings.triangleCount = data.triangleCount;
			settings.occlusion = rayOcclusion ? 1.0f : 0.0f;
			settings.shadows = rayShadows ? 1.0f : 0.0f;
			settings.ambient = RayAmbient;
			settings.reflections = rayReflections ? RayReflectionStrength : 0.0f;
			settings.reflectReach = rayCollectRemote ? RayReflectionReach : (std::max)(typicalEdge, 0.05f) * RayReflectionReach;
			settings.bounce = rayBounce ? RayBounceStrength : 0.0f;
			settings.bounceReach = rayCollectRemote ? RayBounceReach : (std::max)(typicalEdge, 0.05f) * RayBounceReach;
			// The level's lights near what the camera sees, in the scene's space.
			RaySceneData traced = data;
			rayLights.clear();
			if (rayShadows && rayCameraValid) {
				const std::uint32_t count = RayTracing::Lights(rayCamera, settings.frameWidth, settings.frameHeight, rayLightInfos, RayMostLights);
				for (std::uint32_t i = 0; i < count; ++i) {
					const RayLightInfo& info = rayLightInfos[i];
					rayLights.push_back({ { info.position[0], info.position[1], info.position[2] }, info.radius, { info.color[0], info.color[1], info.color[2] }, info.strength });
				}
			}
			traced.lights = rayLights.data();
			traced.lightCount = static_cast<std::uint32_t>(rayLights.size());
			settings.lightCount = traced.lightCount;
			const bool reflecting = rayReflections && rayReflectionTexture != 0;
			const bool bouncing = rayBounce && rayBounceTexture != 0;
			if (rayCollectRemote) {
				// Traced there from the scene made there; the textures are always written (white and clear if it could not).
				backend->TraceCollected(settings, traced.lights, traced.lightCount, rayTexture, reflecting ? rayReflectionTexture : 0, bouncing ? rayBounceTexture : 0);
			}
			else if (!backend->TraceAmbientOcclusion(traced, settings, rayTexture, reflecting ? rayReflectionTexture : 0, bouncing ? rayBounceTexture : 0)) {
				if (!rayFailureLogged) {
					rayFailureLogged = true;
					Logger::Warning(std::string("Ray tracing: ") + backend->Name() + " could not trace a frame; the picture is shown without it.");
				}
				rayScene.Clear();
				return;
			}

			rayLastTrace = Ticks();
			rayLastFrameWidth = renderTarget->width;
			rayLastFrameHeight = renderTarget->height;
			rayLastLighting = rayOcclusion || rayShadows;
			rayLastBouncing = bouncing;
			rayLastReflecting = reflecting;
			RayDrawOverlay(rayLastLighting, rayLastBouncing, rayLastReflecting);

			if (rayTraces < 3 || rayTraces % RayLogEvery == 0) {
				char line[256];
				std::snprintf(line, sizeof(line), "Ray tracing: %ux%u from %u triangles (%s, built in %.2f ms), %u lights, focal %.1f, middle %.1f,%.1f (%s), reach %.4g.",
					width, height, rayCollectRemote ? rayRemoteTriangles : data.triangleCount,
					rayCollectRemote ? "scene made in the renderer process" : rayTree ? (std::to_string(data.nodeCount) + " tree nodes").c_str() : "no tree: the card builds its own",
					buildMs, settings.lightCount, settings.focal, settings.centerX, settings.centerY,
					rayCameraValid ? "engine" : "guessed", settings.radius);
				Logger::Debug(line);
				// Where the first light is, to check the world-to-camera turn: in front (z > 0) and near the picture.
				if (!rayLights.empty()) {
					const RayLight& light = rayLights.front();
					const float z = light.position[2];
					std::snprintf(line, sizeof(line), "Ray tracing: nearest light at %.2f,%.2f,%.2f (camera space), reach %.2f, color %.2f %.2f %.2f, strength %.2f, on screen at %.0f,%.0f.",
						light.position[0], light.position[1], z, light.radius, light.color[0], light.color[1], light.color[2], light.strength,
						z > 0.01f ? settings.centerX + settings.focal * light.position[0] / z : -1.0f, z > 0.01f ? settings.centerY + settings.focal * light.position[1] / z : -1.0f);
					Logger::Debug(line);
				}
			}
			++rayTraces;
			// The renderer process ends its scene with the trace.
			rayScene.Clear();
			rayRemoteTriangles = 0;
		}

		// A texture stretched over the whole frame (linear sampling, no depth) with this blending.
		void LayOverFrame(std::uint32_t texture, Blend source, Blend destination) {
			DrawState state;
			state.blend = true;
			state.source = source;
			state.destination = destination;
			state.depthTest = false;
			state.depthWrite = false;
			state.depthFunc = Compare::Always;
			ShaderConstants& constants = state.constants;
			std::memset(&constants, 0, sizeof(constants));
			for (int stage = 0; stage < 4; ++stage) {
				constants.colorOp[stage] = D3DTOP_DISABLE;
				constants.alphaOp[stage] = D3DTOP_DISABLE;
			}
			constants.colorOp[0] = D3DTOP_SELECTARG1;
			constants.colorArg1[0] = D3DTA_TEXTURE;
			constants.alphaOp[0] = D3DTOP_SELECTARG1;
			constants.alphaArg1[0] = D3DTA_TEXTURE;
			constants.misc[1] = 1;
			const float frameWidth = static_cast<float>(renderTarget->width);
			const float frameHeight = static_cast<float>(renderTarget->height);
			constants.view[0] = 2.0f / frameWidth;
			constants.view[1] = backend->FlipsY() ? 2.0f / frameHeight : -2.0f / frameHeight;
			constants.view[2] = backend->FlipsY() ? -1.0f : 1.0f;
			constants.depth[0] = 1.0f;
			state.samplers[0] = { Address::Clamp, Address::Clamp, true };
			state.textures[0] = texture;
			// The shaders add half a pixel, so corners half a pixel back cover the whole frame.
			Render::Vertex corners[4]{};
			const float places[4][4] = { { -0.5f, -0.5f, 0.0f, 0.0f }, { frameWidth - 0.5f, -0.5f, 1.0f, 0.0f },
				{ -0.5f, frameHeight - 0.5f, 0.0f, 1.0f }, { frameWidth - 0.5f, frameHeight - 0.5f, 1.0f, 1.0f } };
			for (int i = 0; i < 4; ++i) {
				corners[i].x = places[i][0];
				corners[i].y = places[i][1];
				corners[i].rhw = 1.0f;
				corners[i].diffuse = 0xFFFFFFFF;
				corners[i].uv[0][0] = places[i][2];
				corners[i].uv[0][1] = places[i][3];
			}
			const std::uint16_t quad[6] = { 0, 1, 2, 2, 1, 3 };
			backend->Draw(state, corners, 4, quad, 6);
			renderTarget->cpuCurrent = false;
		}

		// ---- Screen-space ambient occlusion (config.yml ambient_occlusion; AoSettings in Backend.h; docs/game/renderer.md).
		// At the end of a scene that drew the world, the backend works out how closed in each point of the depth buffer is
		// (GTAO, at half the frame's size, blurred keeping edges) and the layer multiplies the frame by it, before the 2D
		// panels and text. The depth buffer holds the game's z, which is not the distance: how z turns into it is learned
		// from the world's own vertices (z and 1/w each), up to SampleTriangles a frame, fitted both ways (1/w or w a straight
		// line of z) and used only when the fit holds; the same triangles give the scene's typical edge (its scale, about a
		// tile), which the radius is measured in. Off while the ray tracer's own ambient occlusion is on.
		AoConfig aoSetting;
		struct AoCorner {
			float x, y, z, rhw;
		};
		std::vector<AoCorner> aoCorners;
		// [user, 2026-12-18, the second test] 256 triangles, 4 a draw, took only the frame's first 64 solid draws; now 2 a
		// draw from up to 512 draws, so the whole world is in the fit.
		constexpr std::uint32_t AoSampleTriangles = 1024;
		constexpr std::uint32_t AoTrianglesPerDraw = 2;
		// The fit's largest error allowed (a share of the distance), over the corners that follow it.
		constexpr double AoFitError = 0.02;
		// [user, 2026-12-18, the second test] In the game (not the main menu) one line through every sampled corner was off
		// by 28% to 148% in every frame: some solid draws use a depth rule of their own (the keeper's hand and what it holds
		// are drawn with a near range of their own, [unverified]). So the fit is robust: the line most corners follow (tried
		// through pairs of corners, then fitted again on those that follow it), used when at least AoFitShare of them do.
		// The others are left out; where they are on screen the shading may be wrong.
		constexpr double AoInlierError = 0.015;
		// [user, 2026-12-19] Up to a third of a level's frames went without it with 60% (55 to 59% of corners on one line), and
		// the user wants it on as many frames as can be: 40% now, and a frame whose own fit falls short uses the last good one.
		constexpr double AoFitShare = 0.4;
		// The last depth rule that fitted, kept for frames whose own corners do not settle one (the rule is the camera's
		// projection, which stays as it is while the screen keeps its size).
		struct AoKeptFit {
			bool valid = false;
			std::uint32_t mode = 0;
			float a = 0.0f, b = 0.0f;
			std::uint32_t width = 0, height = 0;
		} aoKeptFit;
		// The fit's outcome, for the log.
		struct AoFitInfo {
			double share = 0.0;
			std::size_t corners = 0;
			std::size_t outliers = 0;
			double outlierZLow = 0.0, outlierZHigh = 0.0, outlierWLow = 0.0, outlierWHigh = 0.0;
		};
		bool aoOutliersLogged = false;
		std::uint32_t aoTexture = 0;
		const Backend* aoTextureOwner = nullptr;
		std::uint32_t aoTextureWidth = 0;
		std::uint32_t aoTextureHeight = 0;
		bool aoLogged = false;
		bool aoUnavailableLogged = false;
		bool aoFailureLogged = false;
		bool aoFitLogged = false;
		bool aoRayLogged = false;
		// [user, 2026-12-18, the first test] The log only said the first frame, in the main menu, and one frame whose
		// depth did not fit: whether the game's frames had it could not be told. So: the first frame at each size, and every
		// 10 s (debug) how many frames had it and how many not, and why.
		std::uint32_t aoLoggedWidth = 0;
		std::uint32_t aoLoggedHeight = 0;
		struct AoCounts {
			std::uint64_t shown = 0;
			// Of those shown, how many used the last good rule as their own did not fit.
			std::uint64_t kept = 0;
			std::uint64_t depthOff = 0;
			std::uint64_t failed = 0;
			double worstFit = 0.0;
			// The lowest share of corners on one line among the frames without it.
			double lowestShare = 0.0;
		} aoCounts;
		ULONGLONG aoCountsSince = 0;
		void AoCountsLog() {
			const ULONGLONG now = GetTickCount64();
			if (aoCountsSince == 0) aoCountsSince = now;
			if (now - aoCountsSince < 10000) return;
			const auto& c = aoCounts;
			if (c.shown + c.depthOff + c.failed != 0) {
				char line[320];
				char missed[96] = "";
				if (c.depthOff != 0) std::snprintf(missed, sizeof(missed), " (as few as %.0f%% of the corners on one line)", c.lowestShare * 100.0);
				std::snprintf(line, sizeof(line), "Renderer: ambient occlusion, last %llu s: %llu frames with it (%llu with the last good depth rule; fit off by up to "
					"%.2f%%), %llu without as the depth did not fit%s, %llu failed.", static_cast<unsigned long long>((now - aoCountsSince) / 1000),
					static_cast<unsigned long long>(c.shown), static_cast<unsigned long long>(c.kept), c.worstFit * 100.0, static_cast<unsigned long long>(c.depthOff), missed,
					static_cast<unsigned long long>(c.failed));
				Logger::Debug(line);
			}
			aoCounts = {};
			aoCountsSince = now;
		}
		void AoForget() { aoCorners.clear(); }
		void AoSample(const Vertex* vertices, std::uint32_t vertexCount, const std::uint16_t* indices, std::uint32_t indexCount) {
			if (aoSetting.quality == 0 || indexCount < 3) return;
			const std::uint32_t triangles = indexCount / 3;
			const std::uint32_t room = AoSampleTriangles - static_cast<std::uint32_t>(aoCorners.size() / 3);
			const std::uint32_t take = (std::min)({ triangles, AoTrianglesPerDraw, room });
			for (std::uint32_t i = 0; i < take; ++i) {
				const std::uint32_t triangle = static_cast<std::uint32_t>(static_cast<std::uint64_t>(i) * triangles / take);
				const std::uint16_t* corners = indices + static_cast<std::size_t>(triangle) * 3;
				if (corners[0] >= vertexCount || corners[1] >= vertexCount || corners[2] >= vertexCount) continue;
				for (std::uint32_t corner = 0; corner < 3; ++corner) {
					const Vertex& v = vertices[corners[corner]];
					aoCorners.push_back({ v.x, v.y, v.z, v.rhw });
				}
			}
		}
		// How the depth turns into distance: mode 0, 1/w = a z + b; mode 1, w = a z + b, for most of the sampled corners.
		// False when no line holds for enough of them.
		bool AoFitDepth(std::uint32_t& mode, float& a, float& b, double& error, AoFitInfo& info) {
			std::vector<std::pair<double, double>> points;
			points.reserve(aoCorners.size());
			double low = 2.0, high = -1.0;
			for (const AoCorner& c : aoCorners) {
				if (!(c.rhw > 0.0f) || !(c.z > 0.0f) || !(c.z < 1.0f)) continue;
				points.emplace_back(c.z, c.rhw);
				low = (std::min)(low, static_cast<double>(c.z));
				high = (std::max)(high, static_cast<double>(c.z));
			}
			info = {};
			info.corners = points.size();
			error = 1e30;
			if (points.size() < 8 || high - low < 1e-4) return false;
			const std::size_t n = points.size();
			// A point's error against a line: a share of its distance.
			const auto miss = [](std::uint32_t tried, double fa, double fb, double z, double rhw) {
				const double v = fa * z + fb;
				const double w = tried == 0 ? (v > 0.0 ? 1.0 / v : 1e30) : v;
				return std::fabs(w * rhw - 1.0);
			};
			std::size_t bestCount = 0;
			for (std::uint32_t tried = 0; tried < 2; ++tried) {
				const auto value = [tried](double rhw) { return tried == 0 ? rhw : 1.0 / rhw; };
				// Lines through pairs of corners spread over the sample (the same pairs each frame).
				double candidateA = 0.0, candidateB = 0.0;
				std::size_t candidateCount = 0;
				constexpr std::size_t Pairs = 64;
				for (std::size_t k = 0; k < Pairs; ++k) {
					const std::size_t first = k * n / Pairs;
					const std::size_t second = (first + n / 2 + k * 7 + 1) % n;
					const auto& [z1, r1] = points[first];
					const auto& [z2, r2] = points[second];
					if (std::fabs(z1 - z2) < 1e-6) continue;
					const double fa = (value(r2) - value(r1)) / (z2 - z1);
					const double fb = value(r1) - fa * z1;
					std::size_t count = 0;
					for (const auto& [z, rhw] : points) count += miss(tried, fa, fb, z, rhw) <= AoInlierError ? 1 : 0;
					if (count > candidateCount) {
						candidateCount = count;
						candidateA = fa;
						candidateB = fb;
					}
				}
				if (candidateCount < 8) continue;
				// Fitted again on the corners that follow it, twice (each fit may take in a few more).
				double fa = candidateA, fb = candidateB;
				for (int round = 0; round < 2; ++round) {
					double sz = 0, sv = 0, szz = 0, szv = 0, m = 0;
					for (const auto& [z, rhw] : points) {
						if (miss(tried, fa, fb, z, rhw) > AoInlierError) continue;
						const double v = value(rhw);
						sz += z;
						sv += v;
						szz += z * z;
						szv += z * v;
						m += 1;
					}
					const double d = m * szz - sz * sz;
					if (m < 8 || std::fabs(d) < 1e-18) break;
					fa = (m * szv - sz * sv) / d;
					fb = (sv - fa * sz) / m;
				}
				std::size_t count = 0;
				double worst = 0.0;
				for (const auto& [z, rhw] : points) {
					const double e = miss(tried, fa, fb, z, rhw);
					if (e > AoInlierError) continue;
					++count;
					worst = (std::max)(worst, e);
				}
				if (count > bestCount || (count == bestCount && worst < error)) {
					bestCount = count;
					error = worst;
					mode = tried;
					a = static_cast<float>(fa);
					b = static_cast<float>(fb);
				}
			}
			if (bestCount == 0) return false;
			info.share = static_cast<double>(bestCount) / static_cast<double>(n);
			bool firstOutlier = true;
			for (const auto& [z, rhw] : points) {
				if (miss(mode, a, b, z, rhw) <= AoInlierError) continue;
				const double w = 1.0 / rhw;
				if (firstOutlier) {
					info.outlierZLow = info.outlierZHigh = z;
					info.outlierWLow = info.outlierWHigh = w;
					firstOutlier = false;
				}
				info.outlierZLow = (std::min)(info.outlierZLow, z);
				info.outlierZHigh = (std::max)(info.outlierZHigh, z);
				info.outlierWLow = (std::min)(info.outlierWLow, w);
				info.outlierWHigh = (std::max)(info.outlierWHigh, w);
				++info.outliers;
			}
			return info.share >= AoFitShare && error <= AoFitError;
		}
		void AoWorld() {
			const bool drawn = bloomWorldDrawn;
			struct Forget {
				~Forget() { AoForget(); }
			} forget;
			if (aoSetting.quality == 0 || !drawn || !backend || !renderTarget || !renderTarget->gpuCurrent) return;
			if (RayTracingActive() && rayOcclusion) {
				if (!aoRayLogged) {
					aoRayLogged = true;
					Logger::Info("Renderer: ambient_occlusion is not laid over the world while the ray tracer's own ambient occlusion is on.");
				}
				return;
			}
			if (!backend->CanScreenAo()) {
				if (!aoUnavailableLogged) {
					aoUnavailableLogged = true;
					Logger::Warning(std::string("Renderer: ambient_occlusion is on, but ") + backend->Name() + " cannot make it here (see the lines above; Vulkan needs "
						"ao.comp built into VulkanShaders.h by compile_vulkan_shaders.bat); the picture is shown without it.");
				}
				return;
			}
			AoSettings settings;
			double fitError = 0.0;
			AoCountsLog();
			AoFitInfo fit;
			const auto frameW = static_cast<std::uint32_t>(renderTarget->width), frameH = static_cast<std::uint32_t>(renderTarget->height);
			bool keptRule = false;
			if (AoFitDepth(settings.depthMode, settings.depthA, settings.depthB, fitError, fit)) {
				aoKeptFit = { true, settings.depthMode, settings.depthA, settings.depthB, frameW, frameH };
			}
			else if (aoKeptFit.valid && aoKeptFit.width == frameW && aoKeptFit.height == frameH) {
				// This frame's corners did not settle a rule: the last good one, at the same screen size.
				settings.depthMode = aoKeptFit.mode;
				settings.depthA = aoKeptFit.a;
				settings.depthB = aoKeptFit.b;
				fitError = 0.0;
				keptRule = true;
			}
			else {
				if (aoCorners.size() >= 24) {
					++aoCounts.depthOff;
					aoCounts.lowestShare = aoCounts.depthOff == 1 ? fit.share : (std::min)(aoCounts.lowestShare, fit.share);
				}
				if (!aoFitLogged && aoCorners.size() >= 24) {
					aoFitLogged = true;
					Logger::Warning("Renderer: ambient_occlusion: the game's depth follows one straight line of the distance or its inverse for only "
						+ std::to_string(static_cast<int>(fit.share * 100.0 + 0.5)) + "% of " + std::to_string(fit.corners)
						+ " sampled corners here (at least 40% needed) and no earlier rule fits this screen size; frames like this are shown without it.");
				}
				return;
			}
			if (fit.outliers != 0 && !aoOutliersLogged) {
				aoOutliersLogged = true;
				char line[320];
				std::snprintf(line, sizeof(line), "Renderer: ambient occlusion: %.0f%% of %zu sampled corners follow the depth rule; the other %zu (z %.4g to %.4g, "
					"distance %.4g to %.4g) are drawn with a rule of their own and left out of the fit.", fit.share * 100.0, fit.corners, fit.outliers,
					fit.outlierZLow, fit.outlierZHigh, fit.outlierWLow, fit.outlierWHigh);
				Logger::Debug(line);
			}
			// The engine's own projection when it has one that fits this frame; else the middle and WidescreenCamera's focal length.
			RayCamera camera{};
			const float frameWidth = static_cast<float>(renderTarget->width), frameHeight = static_cast<float>(renderTarget->height);
			if (RayTracing::Camera(camera) && camera.centerX > 0.0f && camera.centerX < frameWidth && camera.centerY > 0.0f && camera.centerY < frameHeight) {
				settings.focal = camera.focal;
				settings.centerX = camera.centerX;
				settings.centerY = camera.centerY;
			}
			else {
				settings.focal = WidescreenCamera::FocalLength(renderTarget->height);
				settings.centerX = frameWidth * 0.5f;
				settings.centerY = frameHeight * 0.5f;
			}
			// The scene's typical edge: the middle of the sampled triangles' longest sides, in camera space.
			std::vector<float> edges;
			edges.reserve(aoCorners.size() / 3);
			for (std::size_t i = 0; i + 2 < aoCorners.size(); i += 3) {
				float place[3][3];
				bool usable = true;
				for (int c = 0; c < 3; ++c) {
					const AoCorner& corner = aoCorners[i + c];
					if (!(corner.rhw > 0.0f)) usable = false;
					const float w = usable ? 1.0f / corner.rhw : 0.0f;
					place[c][0] = (corner.x - settings.centerX) * w / settings.focal;
					place[c][1] = (corner.y - settings.centerY) * w / settings.focal;
					place[c][2] = w;
				}
				if (!usable) continue;
				float longest = 0.0f;
				for (int c = 0; c < 3; ++c) {
					const float* p = place[c];
					const float* q = place[(c + 1) % 3];
					longest = (std::max)(longest, std::sqrt((p[0] - q[0]) * (p[0] - q[0]) + (p[1] - q[1]) * (p[1] - q[1]) + (p[2] - q[2]) * (p[2] - q[2])));
				}
				if (longest > 0.0f) edges.push_back(longest);
			}
			if (edges.empty()) return;
			std::nth_element(edges.begin(), edges.begin() + static_cast<std::ptrdiff_t>(edges.size() / 2), edges.end());
			const float typicalEdge = edges[edges.size() / 2];
			settings.width = AoSize(renderTarget->width);
			settings.height = AoSize(renderTarget->height);
			settings.frameWidth = frameWidth;
			settings.frameHeight = frameHeight;
			settings.radius = typicalEdge * (0.25f + 1.75f * static_cast<float>((std::min)(aoSetting.radius, 100u)) / 100.0f);
			settings.strength = static_cast<float>((std::min)(aoSetting.strength, 100u)) / 100.0f;
			settings.directions = aoSetting.quality == 1 ? 2u : aoSetting.quality == 2 ? 3u : 4u;
			settings.steps = aoSetting.quality == 1 ? 4u : aoSetting.quality == 2 ? 6u : 8u;
			settings.mostPixels = frameHeight * 0.15f;
			if (aoTextureOwner != backend.get() || aoTextureWidth != settings.width || aoTextureHeight != settings.height) {
				// A texture of a backend that is gone (switched) went with it.
				if (aoTextureOwner == backend.get() && aoTexture != 0) backend->DestroyTexture(aoTexture);
				aoTexture = backend->CreateTexture(settings.width, settings.height);
				aoTextureOwner = backend.get();
				aoTextureWidth = settings.width;
				aoTextureHeight = settings.height;
			}
			if (aoTexture == 0) return;
			if (!backend->MakeScreenAo(settings, aoTexture)) {
				++aoCounts.failed;
				if (!aoFailureLogged) {
					aoFailureLogged = true;
					Logger::Warning(std::string("Renderer: ") + backend->Name() + " could not make the ambient occlusion for a frame (its depth buffer cannot be "
						"read here, or it failed); frames like this are shown without it.");
				}
				return;
			}
			// Laid over the frame: color times the texture (blend zero and source color).
			LayOverFrame(aoTexture, Blend::Zero, Blend::SrcColor);
			++aoCounts.shown;
			if (keptRule) ++aoCounts.kept;
			aoCounts.worstFit = (std::max)(aoCounts.worstFit, fitError);
			if (!aoLogged || aoLoggedWidth != renderTarget->width || aoLoggedHeight != renderTarget->height) {
				aoLogged = true;
				aoLoggedWidth = renderTarget->width;
				aoLoggedHeight = renderTarget->height;
				char line[400];
				std::snprintf(line, sizeof(line), "Renderer: ambient occlusion laid over the 3D world (first time at this size): %ux%u from a %ux%u frame; depth: %s = %.6g * z + %.6g (off by up "
					"to %.2f%%); focal %.1f, middle %.1f,%.1f; typical edge %.4g, radius %.4g; %u directions, %u steps.",
					settings.width, settings.height, renderTarget->width, renderTarget->height, settings.depthMode == 0 ? "1/w" : "w", settings.depthA, settings.depthB,
					fitError * 100.0, settings.focal, settings.centerX, settings.centerY, typicalEdge, settings.radius, settings.directions, settings.steps);
				Logger::Debug(line);
			}
		}

		// ---- Bloom (config.yml bloom; BloomSettings in Backend.h; docs/game/renderer.md). At the end of a scene that drew
		// the world, the backend makes the glow of the frame's bright parts into a texture a quarter of the frame's size each
		// way, laid over the frame with screen blending (glow + frame * (1 - glow): it brightens without going past white),
		// stretched with linear sampling. The 2D panels and text come after the scene, so they never glow.
		BloomConfig bloomSetting;
		std::uint32_t bloomTexture = 0;
		const Backend* bloomTextureOwner = nullptr;
		std::uint32_t bloomTextureWidth = 0;
		std::uint32_t bloomTextureHeight = 0;
		bool bloomLogged = false;
		bool bloomUnavailableLogged = false;
		bool bloomFailureLogged = false;
		void BloomWorld() {
			const bool drawn = bloomWorldDrawn;
			bloomWorldDrawn = false;
			if (!bloomSetting.on || !drawn || !backend || !renderTarget || !renderTarget->gpuCurrent) return;
			if (!backend->CanBloom()) {
				if (!bloomUnavailableLogged) {
					bloomUnavailableLogged = true;
					Logger::Warning(std::string("Renderer: bloom is on, but ") + backend->Name() + " cannot make it here (see the lines above; Vulkan needs "
						"bloom.comp built into VulkanShaders.h by compile_vulkan_shaders.bat); the picture is shown without it.");
				}
				return;
			}
			const BloomSettings settings = MakeBloomSettings(bloomSetting, renderTarget->width, renderTarget->height);
			if (bloomTextureOwner != backend.get() || bloomTextureWidth != settings.width || bloomTextureHeight != settings.height) {
				// A texture of a backend that is gone (switched) went with it.
				if (bloomTextureOwner == backend.get() && bloomTexture != 0) backend->DestroyTexture(bloomTexture);
				bloomTexture = backend->CreateTexture(settings.width, settings.height);
				bloomTextureOwner = backend.get();
				bloomTextureWidth = settings.width;
				bloomTextureHeight = settings.height;
			}
			if (bloomTexture == 0) return;
			if (!backend->MakeBloom(settings, bloomTexture)) {
				if (!bloomFailureLogged) {
					bloomFailureLogged = true;
					Logger::Warning(std::string("Renderer: ") + backend->Name() + " could not make bloom for a frame; the picture is shown without it.");
				}
				return;
			}
			LayOverFrame(bloomTexture, Blend::One, Blend::InvSrcColor);
			if (!bloomLogged) {
				bloomLogged = true;
				char line[256];
				std::snprintf(line, sizeof(line), "Renderer: bloom laid over the 3D world (first time): %ux%u from a %ux%u frame, threshold %.2f, strength %.2f, spread %.2f.",
					settings.width, settings.height, renderTarget->width, renderTarget->height, settings.threshold, settings.strength, settings.radius);
				Logger::Debug(line);
			}
		}

		void SendUiSmoothing() {
			if (!backend || uiSmoothingSent == uiSmoothing) return;
			backend->SetUiSmoothing(uiSmoothing);
			uiSmoothingSent = uiSmoothing;
			const auto mode = backend->GetAntiAliasing().mode;
			if (mode == AntiAliasingMode::Fxaa || mode == AntiAliasingMode::Smaa) {
				Logger::Debug("Renderer: the panels, menus and text get " + std::to_string(static_cast<int>(uiSmoothing * 100.0f + 0.5f)) + "% of the anti-aliasing (ui_anti_aliasing).");
			}
		}
		void KeepWorldForUi() {
			if (!backend || !renderTarget || !renderTarget->gpuCurrent) return;
			SendUiSmoothing();
			backend->KeepWorld();
		}

		// renderer_process: the renderer process was lost (it crashed or stopped answering). Its picture and textures are
		// gone with it; what the game's side keeps in memory is what is left: the frame's memory copy and every texture's
		// picture, which AdoptBackend hands to the next backend. That one runs in the game's process for the rest of the
		// session, with the same API.
		void LeaveLostRenderer() {
			Logger::Warning(std::string("Renderer: the renderer process was lost; drawing with ") + ApiName(selectedApi)
				+ " in the game's process from now on (renderer_process is used again next time the game starts).");
			if (renderTarget) renderTarget->cpuCurrent = true;
			for (auto* texture : textures) texture->gpuTexture = 0;
			backend.reset();
			rendererProcess = false;
			backendFailed = false;
		}

		bool EnsureBackend() {
			if (backend && RemoteBackendLost(*backend)) LeaveLostRenderer();
			if (backend) return true;
			if (backendFailed || !window || !IsWindow(window)) return false;
			// The chosen API, then the others in order, so the game always gets a picture.
			std::vector<Api> order{ selectedApi };
			for (const Api api : { Api::D3D11, Api::Vulkan, Api::D3D12 }) if (api != selectedApi) order.push_back(api);
			for (const Api api : order) {
				if (auto made = StartBackend(api, window)) {
					if (api != selectedApi) Logger::Warning(std::string("Renderer: ") + ApiName(selectedApi) + " could not start on the game's window, using " + ApiName(api) + " instead.");
					selectedApi = api;
					AdoptBackend(std::move(made));
					Logger::Info(std::string("Renderer: drawing with ") + backend->Name() + ".");
					StartWatchdog();
					// For the log: whether the window can be seen at all, and what kind of window it is.
					RECT area{};
					GetWindowRect(window, &area);
					char text[220];
					std::snprintf(text, sizeof(text), "Renderer: the window is %s, %s, style 0x%X, extended style 0x%X, at %ld,%ld to %ld,%ld%s.",
						IsWindowVisible(window) ? "visible" : "hidden", IsIconic(window) ? "minimized" : "not minimized",
						static_cast<unsigned>(GetWindowLongA(window, GWL_STYLE)), static_cast<unsigned>(GetWindowLongA(window, GWL_EXSTYLE)),
						area.left, area.top, area.right, area.bottom, GetForegroundWindow() == window ? ", in front" : ", not in front");
					Logger::Debug(text);
					return true;
				}
			}
			backendFailed = true;
			Logger::Error("Renderer: no graphics API could start, the game cannot show anything.");
			return false;
		}

		// A hidden window to try an API on before the game commits to it.
		void UpdateViewScale() {
			RayCamera camera{};
			if (!renderTarget || renderTarget->height == 0 || !RayTracing::Camera(camera)) return;
			// The view's forward way in the world: the rotation's third column (view to world).
			const float forwardZ = camera.rotation[8];
			if (std::fabs(forwardZ) < 1.0e-3f) return;
			const float t = (-1.0f - camera.position[2]) / forwardZ;
			if (!(t > 0.1f) || !std::isfinite(t)) return;
			viewTilePixels = camera.focal / t * 1080.0f / static_cast<float>(renderTarget->height);
			ModelDetail::SetViewScale(viewTilePixels);
			if (!viewScaleLogged) {
				viewScaleLogged = true;
				Logger::Debug("Renderer: the view's zoom is read (a tile " + std::to_string(static_cast<int>(viewTilePixels)) + " pixels wide at 1080 lines).");
			}
		}

		HWND MakeProbeWindow() {
			static const wchar_t* className = L"KeeperForge2RendererProbe";
			static bool registered = false;
			if (!registered) {
				WNDCLASSW windowClass{};
				windowClass.lpfnWndProc = DefWindowProcW;
				windowClass.hInstance = GetModuleHandleW(nullptr);
				windowClass.lpszClassName = className;
				windowClass.style = CS_OWNDC;
				registered = RegisterClassW(&windowClass) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
			}
			return CreateWindowExW(0, className, L"", WS_POPUP, 0, 0, 64, 64, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
		}
	}

	bool Select(Api api) {
		Guard lock(layerMutex);
		// renderer_process: the API is started by the renderer process on the game's window, and in this process only if
		// that fails. Trying it here first on a test window would load its 32-bit driver into the game for good (memory the
		// renderer process is there to save), so it is taken as it is.
		if (rendererProcess) {
			selectedApi = api;
			Logger::Debug(std::string("Renderer: ") + ApiName(api) + " is not tried in the game's process first (the renderer process starts it).");
			return true;
		}
		HWND probe = MakeProbeWindow();
		if (!probe) return false;
		bool works = false;
		{
			auto made = StartBackend(api, probe, true);
			works = made != nullptr;
		}
		DestroyWindow(probe);
		if (works) selectedApi = api;
		return works;
	}

	HRESULT WINAPI DirectDrawCreate(GUID*, LPDIRECTDRAW* out, IUnknown*) {
		if (!out) return DDERR_INVALIDPARAMS;
		Guard lock(layerMutex);
		if (!inUse) Logger::Debug("Renderer: the game made its DirectDraw through KeeperForge2.");
		inUse = true;
		*out = static_cast<IDirectDraw*>(&directDraw);
		return DD_OK;
	}

	HRESULT WINAPI DirectDrawEnumerateA(LPDDENUMCALLBACKA callback, LPVOID context) {
		if (!callback) return DDERR_INVALIDPARAMS;
		static char name[] = "KeeperForge2";
		static char description[] = "KeeperForge2";
		callback(nullptr, description, name, context);
		return DD_OK;
	}

	bool IsInUse() {
		Guard lock(layerMutex);
		return inUse;
	}

	Api Current() {
		Guard lock(layerMutex);
		return selectedApi;
	}

	bool Switch(Api api) {
		Guard lock(layerMutex);
		if (!backend) {
			// Nothing drawn yet: the new one simply starts when it is first needed.
			if (!Select(api)) return false;
			backendFailed = false;
			return true;
		}
		if (api == selectedApi) return true;
		// Everything the old backend holds goes back into memory first.
		if (renderTarget && !renderTarget->cpuCurrent) {
			backend->ReadFrame(renderTarget->pixels.data(), renderTarget->Pitch());
			renderTarget->cpuCurrent = true;
		}
		if (primary) primary->PrepareRead();
		BringCardPicturesHome();
		for (auto* texture : textures) texture->gpuTexture = 0;
		const Api old = selectedApi;
		backend.reset();
		Api started = api;
		auto made = StartBackend(api, window);
		if (!made) {
			Logger::Warning(std::string("Renderer: ") + ApiName(api) + " could not start, staying with " + ApiName(old) + ".");
			started = old;
			made = StartBackend(old, window);
			if (!made) {
				// The next draw tries every API in turn.
				backendFailed = false;
				return false;
			}
		}
		selectedApi = started;
		AdoptBackend(std::move(made));
		Logger::Info(std::string("Renderer: now drawing with ") + backend->Name() + ".");
		if (lastPresent == PresentSource::Screen && primary) PresentSurface(primary);
		else PresentFrame();
		return started == api;
	}

	void SetStretch(bool value) {
		Guard lock(layerMutex);
		stretch = value;
	}

	void WindowPointToPicture(HWND handle, std::int32_t pictureWidth, std::int32_t pictureHeight, std::int32_t& x, std::int32_t& y) {
		Guard lock(layerMutex);
		RECT client{};
		GetClientRect(handle, &client);
		PresentRect shown{ 0, 0, static_cast<std::int32_t>(client.right), static_cast<std::int32_t>(client.bottom) };
		if (handle == window) shown = Target(static_cast<std::uint32_t>(pictureWidth), static_cast<std::uint32_t>(pictureHeight));
		const auto width = shown.right - shown.left;
		const auto height = shown.bottom - shown.top;
		if (width <= 0 || height <= 0) return;
		x = MulDiv(x - shown.left, pictureWidth, width);
		y = MulDiv(y - shown.top, pictureHeight, height);
	}

	void SetOverlay(Renderer::OverlayFn value) {
		Guard lock(layerMutex);
		overlay = value;
	}

	void SetOverlayRects(Renderer::OverlayRectsFn value) {
		Guard lock(layerMutex);
		overlayRects = value;
	}

	void SetVideoArea(Renderer::VideoAreaFn area) {
		Guard lock(layerMutex);
		videoArea = area;
		videoAreaLogged = false;
	}

	void SetVsync(bool value) {
		Guard lock(layerMutex);
		vsync = value;
	}
	void SetBorderless(bool value) { borderless = value; }
	void SetWindowed(const RECT& place, void (*placeChanged)(const RECT&)) {
		windowedPlace = place;
		windowedPlaceChanged = placeChanged;
		// Not minimized on focus loss, as borderless.
		borderless = true;
		windowed = true;
	}
	bool IsWindowed() { return windowed; }
	void SetWireframeKey(unsigned int virtualKey) { wireframeKey = virtualKey; }

	void SetBumpMapping(int mode) { bumpMode = mode; }

	void SetRayTracing(bool on, bool occlusion, bool shadows, bool reflections, bool bounce, std::uint32_t divisor, std::uint32_t rate) {
		Guard lock(layerMutex);
		rayTracing = on;
		rayOcclusion = occlusion;
		rayShadows = shadows;
		rayReflections = reflections;
		rayBounce = bounce;
		rayDivisor = std::clamp<std::uint32_t>(divisor, 1, 8);
		rayRate = rate;
	}

	void SetGpuBlits(bool blits, bool clears) {
		Guard lock(layerMutex);
		gpuBlits = blits;
		gpuClears = clears;
	}

	void SetAntiAliasing(const AntiAliasing& value) {
		Guard lock(layerMutex);
		antiAliasingSetting = value;
	}

	void SetUiAntiAliasing(std::uint32_t percent) {
		Guard lock(layerMutex);
		uiSmoothing = static_cast<float>((std::min)(percent, 100u)) / 100.0f;
	}

	void SetCrtEffect(const CrtSettings& value) {
		Guard lock(layerMutex);
		crtSetting = value;
	}

	void SetBloom(const BloomConfig& value) {
		Guard lock(layerMutex);
		bloomSetting = value;
	}

	void SetAmbientOcclusion(const AoConfig& value) {
		Guard lock(layerMutex);
		aoSetting = value;
	}

	void SetModelSmoothing(std::uint32_t segments) {
		Guard lock(layerMutex);
		smoothingSegments = segments == 0 ? 0 : std::clamp<std::uint32_t>(segments, 2, 4);
	}

	bool ConvertPictureElsewhere(const std::wstring& path, const std::string& label) {
		Guard lock(layerMutex);
		if (!backend || !backend->ConvertsPictures()) return false;
		backend->ConvertPictureToPng(path, label);
		return true;
	}

	void Shutdown() {
		// The game is ending: a renderer process is asked to stop (it would be ended anyway, with the game's job, but
		// this way it closes its log). No lock: other threads may be gone already, and nothing draws any more. A backend
		// in the game's own process is left alone, as before: its driver may be gone already too.
		if (backend && IsRemoteBackend(*backend)) backend.reset();
		earlyBackend.reset();
	}

	void SetRendererProcess(bool on) {
		Guard lock(layerMutex);
		rendererProcess = on;
	}

	void SetTextureUpscale(std::uint32_t factor) {
		Guard lock(layerMutex);
		upscaleFactor = factor >= 8 ? 8 : factor >= 4 ? 4 : factor >= 2 ? 2 : 1;
	}

	void SetFogSmoothing(bool on) {
		Guard lock(layerMutex);
		fogSmoothing = on;
	}

	void SetHighlightBulge(float pixels) {
		Guard lock(layerMutex);
		highlightBulge = std::isfinite(pixels) ? std::clamp(pixels, 0.0f, 8.0f) : 0.0f;
	}

	void SetTextureFiltering(bool mipmaps, std::uint32_t anisotropy) {
		Guard lock(layerMutex);
		textureMipmaps = mipmaps;
		textureAnisotropy = std::clamp<std::uint32_t>(anisotropy, 1, 16);
	}
}
