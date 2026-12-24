#pragma once
#include <Windows.h>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

// What the DirectDraw layer (DirectDrawLayer.cpp) asks of a graphics API. The game's Direct3D 6 work arrives here
// already turned into plain data: pre-transformed triangles, 32-bit BGRA textures, the texture stage setup as shader
// constants, and blend and depth settings. Every backend draws the same thing the same way:
// - the frame: a render target the size of the game's screen mode, with a depth buffer;
// - the screen: a texture holding a CPU picture (the game drawing straight onto its visible surface);
// - present: either of them scaled into a rectangle of the window, black around it.
// All calls come from the layer with its lock held, so a backend never sees two at once (they may come from
// different threads: the game plays its videos on one of its own).
namespace KeeperForge2::Render {
	enum class Api { D3D11, D3D12, Vulkan };

	// One vertex as the shaders take it. The game's vertices (x, y, z, 1/w, diffuse, up to 3 texture coordinates) are
	// copied into this layout, so every backend has one vertex format. diffuse is the D3DCOLOR as the game stores it
	// (bytes B, G, R, A); the shaders swizzle it.
	struct Vertex {
		float x, y, z, rhw;
		std::uint32_t diffuse;
		float uv[3][2];
	};
	static_assert(sizeof(Vertex) == 44);

	// D3DBLEND values 1-11 and D3DCMPFUNC values 1-8; the layer turns BOTHSRCALPHA/BOTHINVSRCALPHA into these.
	enum class Blend : std::uint8_t { Zero = 1, One, SrcColor, InvSrcColor, SrcAlpha, InvSrcAlpha, DestAlpha, InvDestAlpha, DestColor, InvDestColor, SrcAlphaSat };
	enum class Compare : std::uint8_t { Never = 1, Less, Equal, LessEqual, Greater, NotEqual, GreaterEqual, Always };
	// D3DTEXTUREADDRESS values.
	enum class Address : std::uint8_t { Wrap = 1, Mirror, Clamp, Border };

	// The pixel shader's constants (std140/cbuffer layout: 16-byte rows). The ops and arguments are D3DTOP and D3DTA
	// values per texture stage (x = stage 0, y = 1, z = 2, w unused); the shader runs the stages the way Direct3D 6
	// does. misc.x is the alpha test function (0 = off), misc.y has bit n set when stage n has a texture.
	// view and depth turn the game's screen coordinates into the API's clip space (see each backend).
	struct ShaderConstants {
		std::int32_t colorOp[4];
		std::int32_t colorArg1[4];
		std::int32_t colorArg2[4];
		std::int32_t alphaOp[4];
		std::int32_t alphaArg1[4];
		std::int32_t alphaArg2[4];
		std::int32_t texCoordIndex[4];
		std::int32_t misc[4];
		float textureFactor[4];
		// x = 2 / width, y = y scale, z = y offset, w = alpha test reference (0-1).
		float view[4];
		// x = z scale, y = z offset.
		float depth[4];
		// Bump mapping (a stage with D3DTOP_BUMPENVMAP or BUMPENVMAPLUMINANCE): its 2x2 matrix (D3DTSS_BUMPENVMAT00,
		// 01, 10, 11) and x = luminance scale, y = luminance offset (D3DTSS_BUMPENVLSCALE, LOFFSET). Last, so shaders
		// made before these rows existed still read the rest right.
		float bumpMatrix[4];
		float bumpLuminance[4];
	};
	static_assert(sizeof(ShaderConstants) == 208);

	// A texture's texels as UpdateTextureWhole takes them: 32-bit BGRA as UpdateTexture takes them, the same with the alpha
	// read as 255 whatever is there, or Direct3D's 16-bit bump formats (V8U8: du in the low byte, dv in the high one; L6V5U5:
	// du in bits 0-4, dv in 5-9, luminance in 10-15), turned into BumpTexel's 32-bit form.
	enum class TexelFormat : std::uint32_t { Bgra = 0, BgraOpaque = 1, BumpDuDv = 2, BumpDuDvLuminance = 3 };
	constexpr std::uint32_t TexelBytes(TexelFormat format) { return format == TexelFormat::BumpDuDv || format == TexelFormat::BumpDuDvLuminance ? 2u : 4u; }
	// One 16-bit bump texel as the shaders read it (0xAARRGGBB: du + 128 in red, dv + 128 in green, luminance in blue).
	std::uint32_t BumpTexel(std::uint16_t value, bool luminance);
	// A row of texels of that format into 32-bit BGRA.
	void ConvertTexels(const void* from, std::uint32_t count, TexelFormat format, std::uint32_t* to);

	struct SamplerState {
		Address addressU = Address::Wrap;
		Address addressV = Address::Wrap;
		bool linear = false;
		bool operator==(const SamplerState&) const = default;
		// 0-31, for backends that keep one sampler of each kind.
		std::uint32_t Key() const { return (static_cast<std::uint32_t>(addressU) - 1) | (static_cast<std::uint32_t>(addressV) - 1) << 2 | (linear ? 16u : 0u); }
	};
	constexpr std::uint32_t SamplerKinds = 32;

	struct DrawState {
		bool blend = false;
		Blend source = Blend::One;
		Blend destination = Blend::Zero;
		bool depthTest = true;
		bool depthWrite = true;
		Compare depthFunc = Compare::LessEqual;
		// wireframe_key (ported from Flame: show_wireframe): triangles drawn as their edges only.
		bool wireframe = false;
		ShaderConstants constants{};
		SamplerState samplers[3];
		// Backend texture handles, 0 for none.
		std::uint32_t textures[3]{};
		// Everything a pipeline depends on, as one number.
		std::uint32_t PipelineKey() const {
			return (blend ? 1u : 0u) | static_cast<std::uint32_t>(source) << 1 | static_cast<std::uint32_t>(destination) << 5
				| (depthTest ? 1u << 9 : 0u) | (depthWrite ? 1u << 10 : 0u) | static_cast<std::uint32_t>(depthFunc) << 11 | (wireframe ? 1u << 15 : 0u);
		}
	};

	// A rectangle of the window's client area, in pixels.
	struct PresentRect {
		std::int32_t left, top, right, bottom;
	};
	enum class PresentSource { Frame, Screen };

	// Anti-aliasing (config.yml anti_aliasing). FXAA and SMAA smooth the finished frame when it is shown (only
	// PresentSource::Frame; what ReadFrame gives back is never smoothed); level picks their quality preset
	// (2 = low, 4 = high, 8 = ultra). MSAA draws the frame with level samples per pixel; the frame is resolved to one
	// sample before it is shown or read back.
	enum class AntiAliasingMode { Off, Fxaa, Smaa, Msaa };
	struct AntiAliasing {
		AntiAliasingMode mode = AntiAliasingMode::Off;
		std::uint32_t level = 4;
		bool operator==(const AntiAliasing&) const = default;
	};
	constexpr AntiAliasing DefaultAntiAliasing{ AntiAliasingMode::Smaa, 4 };
	// "off", "fxaa x2", "smaa x4", "msaa x8" and so on (case and spaces do not matter, "smaa" alone is x4).
	std::optional<AntiAliasing> AntiAliasingFromConfigName(const std::string& name);
	std::string AntiAliasingConfigName(const AntiAliasing& value);
	// For the log, such as "SMAA x4 (high)".
	std::string AntiAliasingName(const AntiAliasing& value);

	// The constants every post pass (FXAA, SMAA, the MSAA copy) takes, the same in HLSL and GLSL: metrics is
	// 1/width, 1/height, width, height of the frame; params is the preset's quality: for FXAA minimum contrast,
	// relative contrast, sub-pixel amount, search steps; for SMAA edge threshold, search pixels, contrast factor.
	struct PostConstants {
		float metrics[4];
		float params[4];
	};
	static_assert(sizeof(PostConstants) == 32);
	PostConstants MakePostConstants(const AntiAliasing& value, std::uint32_t width, std::uint32_t height);
	// The HLSL of the FXAA or SMAA passes, for DirectX 11 and 12 (the preset is in the constants).
	std::string PostHlsl(const AntiAliasing& value);
	// How much of FXAA or SMAA the 2D panels, menus and text keep (config.yml ui_anti_aliasing; Backend::SetUiSmoothing): a
	// last pass (UiMixHlsl, Shaders/ui_mix.frag) mixes the sharp frame and the smoothed one. metrics as above; params: how
	// much, and 1 when there is a copy of the 3D world to tell the panels from it (else all of the frame is 2D).
	PostConstants MakeUiMixConstants(float amount, bool worldKept, std::uint32_t width, std::uint32_t height);
	// The CRT effect (config.yml crt_effect): the finished frame as an old tube screen shows it, the last pass before it is
	// shown (after the anti-aliasing, over everything the game drew, its panels and text included). One pass with the
	// PostConstants layout: metrics as above; params = scanlines down the picture, curvature, aperture grille strength,
	// scanline darkness. CrtHlsl is its HLSL (CrtPixel, with PostVertex), for DirectX 11 and 12; Vulkan's is crt.frag.
	// config.yml's crt_ settings, each 0 to 100: how dark between the scanlines (crt_scanlines, percent), how much each
	// column dims the other two colors (crt_grille, percent), how much the picture bulges (crt_curvature: 100 is 0.1).
	struct CrtSettings {
		bool on = false;
		std::uint32_t scanlines = 35;
		std::uint32_t grille = 15;
		std::uint32_t curvature = 40;
	};
	// The pass draws at the size the picture is shown at (outputWidth x outputHeight, the window's pixels), reading the
	// frame (frameWidth x frameHeight): metrics = 1/frameWidth, 1/outputHeight, frameWidth, outputHeight.
	PostConstants MakeCrtConstants(const CrtSettings& settings, std::uint32_t frameWidth, std::uint32_t frameHeight, std::uint32_t outputWidth,
		std::uint32_t outputHeight);
	std::string CrtHlsl();

	// Bloom (config.yml bloom): the bright parts of the 3D world spread into a soft glow. The backend makes the glow from
	// the frame as it is (Backend::MakeBloom) into a small texture (a quarter of the frame's size each way); the layer lays
	// it over the frame at the game's EndScene, before the 2D panels and text are drawn, so they never glow. Three compute
	// passes (BloomHlsl in ShaderSources.h, Vulkan's RendererCore/Shaders/bloom.comp, kept in step): the bright parts
	// (each result pixel the average of the 4x4 frame pixels under it, kept by how far its brightest channel is over the
	// threshold, with a soft knee), a blur across, a blur down that writes the texture scaled by the strength. The same
	// 48 bytes are the shaders' constants (pass is set by the backend for each pass: 0 bright, 1 across, 2 down).
	struct BloomSettings {
		std::uint32_t width = 0;
		std::uint32_t height = 0;
		float frameWidth = 0.0f;
		float frameHeight = 0.0f;
		// The brightness (0-1, the brightest channel) where the glow starts, the knee's half width, how strongly it shows,
		// and the blur's spread (its sigma, in result pixels).
		float threshold = 0.65f;
		float knee = 0.15f;
		float strength = 0.5f;
		float radius = 3.5f;
		std::uint32_t pass = 0;
		std::uint32_t unused[3]{};
	};
	static_assert(sizeof(BloomSettings) == 48);
	// The most a blur pass reaches each way (result pixels); the radius is kept to what that covers (2.5 sigma).
	constexpr int BloomMostReach = 16;
	// config.yml's bloom settings, each 0 to 100: bloom_strength (percent), bloom_threshold (percent of full brightness),
	// bloom_size (the spread: 0 is 1 result pixel, 100 is 6.4).
	struct BloomConfig {
		bool on = false;
		std::uint32_t strength = 50;
		std::uint32_t threshold = 65;
		std::uint32_t size = 50;
	};
	BloomSettings MakeBloomSettings(const BloomConfig& config, std::uint32_t frameWidth, std::uint32_t frameHeight);
	// The result's size for a frame's side (a quarter, at least 1).
	constexpr std::uint32_t BloomSize(std::uint32_t frameSide) { return frameSide >= 4 ? (frameSide + 3) / 4 : 1; }

	// Screen-space ambient occlusion (config.yml ambient_occlusion; GTAO, ground truth ambient occlusion): how closed in
	// each point the camera sees is, worked out from the frame's depth buffer alone, at half the frame's size, then
	// blurred keeping edges; the layer multiplies the frame by it at the game's EndScene (before the 2D panels). Two
	// compute passes (AoHlsl.h; Vulkan's RendererCore/Shaders/ao.comp, kept in step): 0 the occlusion, 1 the blur into the
	// texture. A depth value z (0-1, as the game wrote it) turns back into the distance along the view: depthMode 0,
	// 1 / (depthA * z + depthB) (z follows 1/w); 1, depthA * z + depthB (z follows w); the layer fits them from the game's
	// own vertices. A point's place in the camera's space: ((pixel - center) * w / focal, w), the game's projection. radius:
	// how far the occlusion looks (in those units); mostPixels: the most pixels a search may reach; strength 0-1;
	// directions and steps: the search's slices and steps each way. The same 64 bytes are the shaders' constants (pass
	// is set by the backend).
	struct AoSettings {
		std::uint32_t width = 0;
		std::uint32_t height = 0;
		float frameWidth = 0.0f;
		float frameHeight = 0.0f;
		float centerX = 0.0f;
		float centerY = 0.0f;
		float focal = 0.0f;
		float depthA = 0.0f;
		float depthB = 0.0f;
		std::uint32_t depthMode = 0;
		float radius = 0.0f;
		float strength = 0.7f;
		std::uint32_t directions = 3;
		std::uint32_t steps = 6;
		std::uint32_t pass = 0;
		float mostPixels = 64.0f;
	};
	static_assert(sizeof(AoSettings) == 64);
	// config.yml's settings: ambient_occlusion off, low, medium or high (quality 0-3: 2, 3 or 4 directions of 4, 6 or 8
	// steps), ambient_occlusion_strength (percent), ambient_occlusion_radius (0 is a quarter of the scene's typical edge,
	// about a tile, 100 two of them).
	struct AoConfig {
		std::uint32_t quality = 0;
		std::uint32_t strength = 70;
		std::uint32_t radius = 50;
	};
	// The result's size for a frame's side (half, at least 1).
	constexpr std::uint32_t AoSize(std::uint32_t frameSide) { return frameSide >= 2 ? (frameSide + 1) / 2 : 1; }

	// A pixel as memory holds it (A in the top byte, then R, G, B) as red, green, blue, alpha from 0 to 1, the order
	// every API's clear color takes whatever the format's byte order.
	inline void PixelToFloats(std::uint32_t pixel, float (&rgba)[4]) {
		rgba[0] = static_cast<float>((pixel >> 16) & 0xFF) / 255.0f;
		rgba[1] = static_cast<float>((pixel >> 8) & 0xFF) / 255.0f;
		rgba[2] = static_cast<float>(pixel & 0xFF) / 255.0f;
		rgba[3] = static_cast<float>((pixel >> 24) & 0xFF) / 255.0f;
	}

	// Ray tracing (config.yml ray_tracing, RayScene.h, docs/game/ray-tracing.md). The scene in camera space (x right, y
	// down, z into the screen, in the game's own units up to one scale), built on the CPU each frame: triangles as a
	// corner and two edges, and a bounding volume tree over them. A node with count 0 is inner, its children at
	// leftOrFirst and leftOrFirst + 1; otherwise a leaf of count triangles from leftOrFirst. The same layout in the
	// compute shaders (std430: a node is two vec4, a triangle three). corner[3] is the triangle's material:
	// RayMaterialSolid, or RayMaterialMirror for water and lava (they reflect, and other rays pass through them).
	constexpr float RayMaterialSolid = 0.0f;
	constexpr float RayMaterialMirror = 1.0f;
	struct RayTriangle {
		float corner[4];
		float edge1[4];
		float edge2[4];
	};
	static_assert(sizeof(RayTriangle) == 48);
	struct RayNode {
		float boundsMin[3];
		std::int32_t leftOrFirst;
		float boundsMax[3];
		std::int32_t count;
	};
	static_assert(sizeof(RayNode) == 32);
	// A light for shadows, in the same space: position and reach, color (0-1) and strength (two vec4).
	struct RayLight {
		float position[3];
		float radius;
		float color[3];
		float strength;
	};
	static_assert(sizeof(RayLight) == 32);
	struct RaySceneData {
		const RayNode* nodes = nullptr;
		std::uint32_t nodeCount = 0;
		const RayTriangle* triangles = nullptr;
		std::uint32_t triangleCount = 0;
		const RayLight* lights = nullptr;
		std::uint32_t lightCount = 0;
	};
	// What a trace works out. width and height are the result's (the texture's) size; frame sizes, the projection's
	// middle and focal length (pixels) are the frame's. radius: how far ambient occlusion looks (scene units); rays per
	// pixel. occlusion and shadows: how strongly each darkens (0 off, 1 full); ambient: the light every point gets
	// besides the scene's lights, against which a light's shadow is weighed; reflections: how strongly water and lava
	// show what their reflection rays hit (0 off), reflectReach how far those look; bounce: how strongly light bounced off
	// nearby surfaces is added (0 off), bounceReach how far its rays look. The same 80 bytes are the compute shaders'
	// push constants.
	struct RayTraceSettings {
		std::uint32_t width = 0;
		std::uint32_t height = 0;
		float frameWidth = 0.0f;
		float frameHeight = 0.0f;
		float centerX = 0.0f;
		float centerY = 0.0f;
		float focal = 0.0f;
		float radius = 0.0f;
		std::uint32_t rays = 0;
		std::uint32_t frame = 0;
		std::uint32_t nodeCount = 0;
		std::uint32_t triangleCount = 0;
		std::uint32_t lightCount = 0;
		float occlusion = 1.0f;
		float shadows = 1.0f;
		float ambient = 0.35f;
		float reflections = 0.0f;
		float reflectReach = 0.0f;
		float bounce = 0.0f;
		float bounceReach = 0.0f;
	};
	static_assert(sizeof(RayTraceSettings) == 80);

	class Backend {
		public:
			virtual ~Backend() = default;
			// Ray tracing in compute shaders (our own tracer: no API ray tracing, which the drivers do not give a 32-bit
			// program). TraceAmbientOcclusion writes, into texture (made by CreateTexture at settings.width x height), how
			// much light each point the camera sees keeps: white all of it, darker closed in (ambient occlusion) or cut off
			// from the scene's lights (shadows), already smoothed. With reflections, reflectionTexture (the same size) gets
			// what water and lava reflect, its alpha how much of it shows (0 elsewhere); with bounce, bounceTexture (the same
			// size) gets the light bounced onto each point from nearby surfaces, smoothed, already scaled by its strength.
			// The frame as it is now is where reflected and bounced colors come from. A texture of 0 is not written. False
			// when this backend cannot (then nothing was written).
			virtual bool CanRayTrace() const { return false; }
			// Whether TraceAmbientOcclusion walks the scene's tree. False when the card's ray tracing hardware builds its own
			// structures from the triangles: the layer then skips building the tree (RayScene::Build(false)).
			virtual bool NeedsRayTree() const { return true; }
			virtual bool TraceAmbientOcclusion(const RaySceneData& scene, const RayTraceSettings& settings, std::uint32_t texture, std::uint32_t reflectionTexture,
				std::uint32_t bounceTexture) { return false; }
			// Bloom (BloomSettings above): the glow of the frame as it is now into texture (made by CreateTexture at
			// settings.width x height), RGB scaled by the strength, alpha 1; the frame is not changed. False when this
			// backend cannot (then nothing was written).
			virtual bool CanBloom() const { return false; }
			virtual bool MakeBloom(const BloomSettings& settings, std::uint32_t texture) { return false; }
			// Screen-space ambient occlusion (AoSettings above): how open each point of the frame's depth buffer as it is now
			// is, gray (white open, darker closed in, alpha 1), into texture (made by CreateTexture at settings.width x
			// height), already blurred. Neither the frame nor its depth is changed. False when this backend cannot (then
			// nothing was written: the depth buffer cannot be read on this card, or no frame yet); CanScreenAo is false when the
			// backend cannot do it at all (its shaders).
			virtual bool CanScreenAo() const { return false; }
			virtual bool MakeScreenAo(const AoSettings& settings, std::uint32_t texture) { return false; }
			// texture_upscale done by the backend itself (the renderer process, RemoteBackend): the layer still picks which
			// textures to upscale, then hands each one's picture (width x height, rows packed, level 0 as just uploaded)
			// here; the backend makes the sharper copy (factor times larger) and swaps it in on its side when ready, with
			// its mip levels. The texture's handle stays the same. A later UpdateTexture of level 0 drops the sharper copy.
			// False here: the layer upscales and uploads the sharper copy itself (TextureUpscale.h).
			virtual bool UpscalesTextures() const { return false; }
			// A texture's level 0 in the game's own form (the backend's side converts it), and with mips every level after it
			// made from it there too (when the texture has them): one picture sent instead of every level (the renderer
			// process). False here: the layer converts and makes the levels itself, through UpdateTexture.
			virtual bool PreparesTextures() const { return false; }
			virtual void UpdateTextureWhole(std::uint32_t texture, const void* texels, std::uint32_t pitch, TexelFormat format, bool mips) {}
			virtual void UpscaleTexture(std::uint32_t texture, const std::uint32_t* pixels, std::uint32_t width, std::uint32_t height, std::uint32_t factor,
				bool wrapU, bool wrapV) {}
			// Draws reshaped by the backend's side (the renderer process, RemoteBackend): model smoothing and fog shaping
			// (RendererShaping's DrawShaper, which knows the game's world; RendererCore only carries its data). request is
			// a ShapeRequest (requestBytes long, a multiple of 4), triangles the draw's triangles before culling, kinds one
			// byte per vertex or null. The other side shapes, culls and draws it. SendShapeData hands it what shaping needs
			// besides the draws (a new scene, the fog's tiles). False here: the layer shapes and draws itself.
			virtual bool ShapesDraws() const { return false; }
			virtual void DrawShaped(const DrawState& state, const void* request, std::uint32_t requestBytes, const Vertex* vertices, std::uint32_t vertexCount,
				const std::uint8_t* kinds, const std::uint16_t* triangles, std::uint32_t indexCount) {}
			virtual void SendShapeData(std::uint32_t kind, const void* data, std::uint32_t bytes) {}
			// The ray tracer's scene made on the backend's side (the renderer process) from the draws it is sent, instead of
			// the layer making it and sending it with TraceAmbientOcclusion. RayBeginScene starts a frame's scene (the frame's
			// size, the projection's focal length and middle in pixels); RayCollectNext puts the next Draw or DrawShaped's own
			// triangles (as drawn by the game, culled; never the shaped ones) into it as this material; TraceCollected traces
			// it as TraceAmbientOcclusion would, with settings.radius, reflectReach and bounceReach given in the scene's typical
			// edges (the backend's side measures it) and the rest of the scene's figures filled in there. Every texture given
			// is always written: when nothing could be traced, the lighting white and the others clear. RayDropScene throws
			// the scene away.
			virtual bool CollectsRayScene() const { return false; }
			virtual void RayBeginScene(std::uint32_t width, std::uint32_t height, float focal, float centerX, float centerY) {}
			virtual void RayCollectNext(float material) {}
			virtual void TraceCollected(const RayTraceSettings& settings, const RayLight* lights, std::uint32_t lightCount, std::uint32_t texture,
				std::uint32_t reflectionTexture, std::uint32_t bounceTexture) {}
			virtual void RayDropScene() {}
			// A picture file (BMP, or anything Windows' imaging reads) saved over as PNG by the backend's side, on a thread of
			// its own, so the game does not wait (PictureFiles.h). False here: the caller does it itself.
			virtual bool ConvertsPictures() const { return false; }
			virtual void ConvertPictureToPng(const std::wstring& path, const std::string& label) {}
			virtual const char* Name() const = 0;
			// Set before Init. A backend that cannot do what is asked turns it down or off (and logs it) in Init.
			void SetAntiAliasing(const AntiAliasing& value) { antiAliasing = value; }
			const AntiAliasing& GetAntiAliasing() const { return antiAliasing; }
			// texture_filtering: the most samples a linear sampler takes along a slanted view (1 = none, up to 16). Set before
			// Init; mip levels are used whenever a texture has them.
			void SetAnisotropy(std::uint32_t value) { anisotropy = value < 1 ? 1 : value > 16 ? 16 : value; }
			// crt_effect (MakeCrtConstants above). Set before Init; a backend that cannot do it logs so and shows the frame as it is.
			void SetCrtEffect(const CrtSettings& value) { crt = value; }
			// Creates the device and the window's swap chain. Returns false (and logs why) if this API cannot run.
			virtual bool Init(HWND window) = 0;
			// Starts Init ahead where it can run on its own: the renderer process (RemoteBackend) starts its API on the
			// window while the game goes on setting up, and Init with the same window then only waits for the rest.
			// Settings as for Init (set before). False: nothing was started (Init then does it all).
			virtual bool BeginInit(HWND) { return false; }
			// The game's screen mode: makes the frame (color and depth) this size. Its contents are undefined after.
			virtual bool SetFrameSize(std::uint32_t width, std::uint32_t height) = 0;

			// Textures are 32-bit BGRA, rows top first. Handles are never 0. levels: how many mip levels it has (1, or up to
			// MipLevelCount); each is filled on its own with UpdateTexture's level, which is MipLevelSize of the texture's size.
			virtual std::uint32_t CreateTexture(std::uint32_t width, std::uint32_t height, std::uint32_t levels = 1) = 0;
			virtual void UpdateTexture(std::uint32_t texture, const void* pixels, std::uint32_t pitch, std::uint32_t level = 0) = 0;
			virtual void DestroyTexture(std::uint32_t texture) = 0;
			// A rectangle of the frame (inside it) into a texture at (toX, toY) (inside it too), on the card: the game copying
			// part of the frame into a surface of its own. ReadTexture brings such a texture's picture into memory (rows top
			// first), only when the game uses that surface some other way; the texture must not be bigger than the frame.
			virtual void CopyFrameToTexture(std::uint32_t texture, std::uint32_t x, std::uint32_t y, std::uint32_t width, std::uint32_t height, std::uint32_t toX, std::uint32_t toY) = 0;
			virtual void ReadTexture(std::uint32_t texture, void* pixels, std::uint32_t pitch) = 0;

			// The frame's color from or to a CPU picture of the frame's size (BGRA, rows top first).
			virtual void UploadFrame(const void* pixels, std::uint32_t pitch) = 0;
			virtual void ReadFrame(void* pixels, std::uint32_t pitch) = 0;
			// Only a rectangle of it (inside the frame): pixels is still the whole picture's memory, and only that
			// rectangle there is written. Much less to copy when the game copies a small part of the frame elsewhere.
			virtual void ReadFrameArea(void* pixels, std::uint32_t pitch, std::uint32_t x, std::uint32_t y, std::uint32_t width, std::uint32_t height) = 0;
			// A flip while the frame is only on the card: keeps a copy of the frame as it is now there (the picture the
			// game's screen surface holds after a real flip), and gives it back in memory only if the game reads that
			// surface later. Both are the frame's size; the copy is lost when the frame changes size.
			virtual void SaveShownFrame() = 0;
			virtual void ReadShownFrame(void* pixels, std::uint32_t pitch) = 0;
			virtual void ClearDepth() = 0;
			// Fills the whole frame's color with one pixel (BGRA as a 32-bit number, as in memory), on the card.
			virtual void ClearFrame(std::uint32_t pixel) = 0;
			// A triangle list into the frame. indices index vertices.
			virtual void Draw(const DrawState& state, const Vertex* vertices, std::uint32_t vertexCount, const std::uint16_t* indices, std::uint32_t indexCount) = 0;

			// The screen picture (any size, BGRA, rows top first) for PresentSource::Screen.
			virtual void UploadScreen(const void* pixels, std::uint32_t width, std::uint32_t height, std::uint32_t pitch) = 0;
			// With FXAA or SMAA: how much of it what is drawn over the 3D world (panels, menus, text) gets, 0 (left sharp) to
			// 1 (as much as the world, the default). KeepWorld copies the frame as it is now, on the card: called when the
			// world is drawn and nothing 2D is yet. Where the frame shown differs from that copy is what was drawn over it.
			// The copy stays until the next one, or until the frame changes size.
			virtual void SetUiSmoothing(float amount) { uiSmoothing = amount < 0.0f ? 0.0f : amount > 1.0f ? 1.0f : amount; }
			virtual void KeepWorld() {}
			// Shows the frame or the screen scaled into target (in the window's client area, black elsewhere).
			virtual void Present(PresentSource source, const PresentRect& target, bool vsync) = 0;

			// How this API's clip space is reached from the game's screen coordinates (see ShaderConstants::view/depth).
			// y_clip = (y + 0.5) * yScale + yOffset with yScale = ±2 / height; z_clip = z * zScale + zOffset.
			virtual bool FlipsY() const = 0;

		protected:
			AntiAliasing antiAliasing;
			std::uint32_t anisotropy = 1;
			CrtSettings crt;
			float uiSmoothing = 1.0f;
	};

	// Mip levels down to 1x1 for a texture of this size, and the size of one of them (never below 1).
	constexpr std::uint32_t MipLevelCount(std::uint32_t width, std::uint32_t height) {
		std::uint32_t levels = 1;
		for (std::uint32_t side = width > height ? width : height; side > 1; side >>= 1) ++levels;
		return levels;
	}
	constexpr std::uint32_t MipLevelSize(std::uint32_t size, std::uint32_t level) {
		const std::uint32_t shifted = level < 32 ? size >> level : 0;
		return shifted == 0 ? 1 : shifted;
	}

	std::unique_ptr<Backend> CreateD3D11Backend();
	std::unique_ptr<Backend> CreateD3D12Backend();
	std::unique_ptr<Backend> CreateVulkanBackend();
	std::unique_ptr<Backend> CreateBackend(Api api);

	const char* ApiName(Api api);
	// The config.yml word for an API (dx11, dx12, vulkan), and back. Unknown words give none.
	constexpr Api DefaultApi = Api::Vulkan;
	const char* ApiConfigName(Api api);
	std::optional<Api> ApiFromConfigName(const std::string& name);
}
