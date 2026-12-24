#pragma once
#include "Backend.h"
#include <atomic>
#include <cstdint>

// The 64-bit renderer process's protocol (docs/game/renderer-process.md). The runtime's RemoteBackend (32-bit, in the
// game) writes Backend calls as commands into shared memory; KeeperForge2Renderer.exe (64-bit) reads them and runs a
// real backend on the game's window. Every type here has a fixed size and no pointers, so both builds see the same
// layout; Init also sends the sizes of the structures that cross, and the renderer process refuses if any differ.
namespace KeeperForge2::Render::Remote {
	// 2: UpscaleTexture (texture_upscale done in the renderer process). 3: ShapedDraw and ShapeData (model smoothing and
	// fog shaping done in the renderer process). 4: the ray tracer's scene made there (RayBegin, RayCollectNext,
	// TraceCollected, RayDrop), and pictures saved as PNG there (ConvertPicture). 5: UpdateTextureWhole (textures
	// converted and their mip levels made there). 7: MakeBloom (bloom made there; 6 was taken by the anti-aliasing branch's
	// SmoothFrame, so a game and renderer from those two builds never take each other's commands). 8: MakeScreenAo
	// (screen-space ambient occlusion made there). 9: KeepWorld and SetUiSmoothing (ui_anti_aliasing).
	constexpr std::uint32_t ProtocolVersion = 9;

	// The main shared memory: the control block, then the command ring. Ring positions are byte counters that wrap at
	// 2^32 (the ring's size divides that), so free space is always RingBytes - (written - read).
	constexpr std::uint32_t ControlBytes = 64 * 1024;
	constexpr std::uint32_t RingBytes = 32u * 1024u * 1024u;
	constexpr std::uint32_t MappingBytes = ControlBytes + RingBytes;
	static_assert((RingBytes & (RingBytes - 1)) == 0, "the ring's size must be a power of two");
	// A payload this large or larger goes through the transfer area (its own shared memory, made larger when needed)
	// instead of the ring, and its command waits for the renderer process to take it.
	constexpr std::uint32_t LargePayload = 4u * 1024u * 1024u;
	// Presents the renderer process may be behind before Present waits (frame pacing). 3 (was 2, 2026-12-01): zoomed out
	// over a busy dungeon the game waited 3.7 ms a frame at its present while the renderer process caught up with uneven
	// frames; one more frame of room evens them out, at most one frame more of delay to the screen.
	constexpr std::uint32_t FramesInFlight = 3;

	enum class Command : std::uint32_t {
		// The rest of the ring up to its end is unused; the next command starts at the ring's beginning.
		Wrap = 0,
		Init,
		SetFrameSize,
		CreateTexture,
		UpdateTexture,
		DestroyTexture,
		CopyFrameToTexture,
		ReadTexture,
		UploadFrame,
		ReadFrame,
		ReadFrameArea,
		SaveShownFrame,
		ReadShownFrame,
		ClearDepth,
		ClearFrame,
		Draw,
		UploadScreen,
		Present,
		Trace,
		UseTransfer,
		Quit,
		UpscaleTexture,
		ShapedDraw,
		ShapeData,
		RayBegin,
		RayCollectNext,
		TraceCollected,
		RayDrop,
		ConvertPicture,
		UpdateTextureWhole,
		MakeBloom,
		MakeScreenAo,
		KeepWorld,
		SetUiSmoothing,
	};
	// The command's payload is in the transfer area, not after its header (CommandHeader::flags).
	constexpr std::uint32_t InTransfer = 1;
	// The game's side waits for this command's reply (CommandHeader::flags).
	constexpr std::uint32_t WantsReply = 2;

	// Every command: this header, then its payload, padded so the next header is 8-byte aligned. bytes counts both.
	struct CommandHeader {
		Command command;
		std::uint32_t bytes;
		std::uint32_t sequence;
		std::uint32_t flags;
	};
	static_assert(sizeof(CommandHeader) == 16);

	// The control block, at the start of the main shared memory.
	struct Control {
		std::uint32_t version;
		std::uint32_t gameProcessId;
		// Ring positions (see RingBytes) and whether each side is asleep waiting for the other (it is woken by an event
		// only then, so a busy frame costs no system calls).
		alignas(64) std::atomic<std::uint32_t> written;
		alignas(64) std::atomic<std::uint32_t> read;
		alignas(64) std::atomic<std::uint32_t> readerWaiting;
		std::atomic<std::uint32_t> writerWaiting;
		// The last command answered, its result, and up to 8 numbers.
		alignas(64) std::atomic<std::uint32_t> replied;
		std::int32_t result;
		std::uint32_t values[8];
		// Presents done by the renderer process (frame pacing).
		std::atomic<std::uint32_t> presentsDone;
		// Text from the renderer process: its backend's name after Init, or why it failed.
		char text[512];
	};
	static_assert(sizeof(std::atomic<std::uint32_t>) == 4, "the ring's counters must be plain 32-bit numbers on both builds");
	static_assert(sizeof(Control) <= ControlBytes);

	// Payloads (after the header, or in the transfer area).
	struct InitData {
		Api api;
		// The game's window as a 32-bit number (window handles keep only 32 bits between processes; the renderer process
		// sign-extends it, as Windows documents).
		std::uint32_t window;
		AntiAliasingMode antiAliasing;
		std::uint32_t antiAliasingLevel;
		std::uint32_t anisotropy;
		// crt_effect: 1 on; crt_scanlines, crt_grille, crt_curvature (CrtSettings).
		std::uint32_t crtEffect;
		std::uint32_t crtScanlines;
		std::uint32_t crtGrille;
		std::uint32_t crtCurvature;
		// The game's sizes of what crosses, checked against the renderer process's own.
		std::uint32_t sizeofDrawState;
		std::uint32_t sizeofVertex;
		std::uint32_t sizeofRaySettings;
		std::uint32_t sizeofControl;
	};
	// Init's reply: values[0] 1 if it started, values[1] FlipsY, values[2] CanRayTrace, values[3] 1 when it needs no ray
	// tracing tree (the card's hardware builds its own), values[4] CanBloom, values[5] CanScreenAo; text: the backend's
	// name, or why not.
	struct SizeData {
		std::uint32_t width;
		std::uint32_t height;
	};
	struct TextureData {
		std::uint32_t texture;
		std::uint32_t width;
		std::uint32_t height;
		std::uint32_t levels;
	};
	// UpdateTexture: then the texels, width * height, rows packed (width * 4 bytes).
	struct UpdateData {
		std::uint32_t texture;
		std::uint32_t level;
		std::uint32_t width;
		std::uint32_t height;
	};
	// UpdateTextureWhole: then level 0's texels, width * height of the format (TexelBytes each), rows packed.
	struct WholeTextureData {
		std::uint32_t texture;
		std::uint32_t width;
		std::uint32_t height;
		TexelFormat format;
		std::uint32_t mips;
	};
	// UpscaleTexture: then the picture, width * height, rows packed.
	struct UpscaleData {
		std::uint32_t texture;
		std::uint32_t width;
		std::uint32_t height;
		std::uint32_t factor;
		std::uint32_t wrapU;
		std::uint32_t wrapV;
	};
	struct CopyData {
		std::uint32_t texture;
		std::uint32_t x, y, width, height, toX, toY;
	};
	// UploadFrame, UploadScreen: then the picture, rows packed. ReadFrameArea: the rectangle.
	struct AreaData {
		std::uint32_t x, y, width, height;
	};
	struct DrawData {
		DrawState state;
		std::uint32_t vertexCount;
		std::uint32_t indexCount;
		// Then the vertices, then the indices.
	};
	// ShapedDraw (Backend::DrawShaped): then the request (requestBytes), the vertices, the triangles (before culling,
	// indexCount) and, with hasKinds, one kind per vertex.
	struct ShapedDrawData {
		DrawState state;
		std::uint32_t requestBytes;
		std::uint32_t vertexCount;
		std::uint32_t indexCount;
		std::uint32_t hasKinds;
	};
	// ShapeData (Backend::SendShapeData): then bytes of data.
	struct ShapeDataHeader {
		std::uint32_t kind;
		std::uint32_t bytes;
	};
	// RayBegin (Backend::RayBeginScene).
	struct RayBeginData {
		std::uint32_t width;
		std::uint32_t height;
		float focal;
		float centerX;
		float centerY;
	};
	// TraceCollected: then the lights.
	struct TraceCollectedData {
		RayTraceSettings settings;
		std::uint32_t texture;
		std::uint32_t reflectionTexture;
		std::uint32_t bounceTexture;
		std::uint32_t lightCount;
	};
	// MakeBloom (Backend::MakeBloom).
	struct BloomData {
		BloomSettings settings;
		std::uint32_t texture;
		std::uint32_t unused;
	};
	static_assert(sizeof(BloomData) == 56);
	// MakeScreenAo (Backend::MakeScreenAo).
	struct ScreenAoData {
		AoSettings settings;
		std::uint32_t texture;
		std::uint32_t unused;
	};
	static_assert(sizeof(ScreenAoData) == 72);
	// SetUiSmoothing (Backend::SetUiSmoothing). KeepWorld has no payload.
	struct UiSmoothingData {
		float amount;
		std::uint32_t unused;
	};
	static_assert(sizeof(UiSmoothingData) == 8);
	// ConvertPicture: the file's full path (UTF-16, with its zero) and a label for the log (UTF-8, with its zero).
	struct ConvertPictureData {
		wchar_t path[520];
		char label[64];
	};
	struct PresentData {
		PresentSource source;
		PresentRect target;
		std::uint32_t vsync;
	};
	struct TraceData {
		RayTraceSettings settings;
		std::uint32_t texture;
		std::uint32_t reflectionTexture;
		std::uint32_t bounceTexture;
		std::uint32_t nodeCount;
		std::uint32_t triangleCount;
		std::uint32_t lightCount;
		// Then the nodes, triangles and lights.
	};
	// The transfer area to use from now on: its name and size. Read backs come back in it, rows packed.
	struct TransferData {
		std::uint32_t bytes;
		wchar_t name[96];
	};
	static_assert(sizeof(wchar_t) == 2);

	// Names of the shared memory and events: the base name the game's side makes up, then these.
	constexpr const wchar_t* MemorySuffix = L"-Memory";
	constexpr const wchar_t* DataEventSuffix = L"-Data";
	constexpr const wchar_t* SpaceEventSuffix = L"-Space";
	constexpr const wchar_t* ReplyEventSuffix = L"-Reply";
	constexpr const wchar_t* PresentEventSuffix = L"-Present";

	// The renderer process's program, beside KeeperForge2.dll.
	constexpr const wchar_t* ProgramName = L"KeeperForge2Renderer.exe";

	constexpr std::uint32_t PaddedSize(std::uint32_t bytes) { return (bytes + 7u) & ~7u; }
}
