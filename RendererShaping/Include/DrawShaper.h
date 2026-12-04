#pragma once
#include "Backend.h"
#include "FogShaping.h"
#include "ModelSmoothing.h"
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

// One draw of the 3D world reshaped: model_smoothing, wall_smoothing and highlight_bulge (ModelSmoothing.h) and
// fog_smoothing and rock_smoothing (FogShaping.h), then culled. The game's side (DirectDrawLayer) works out what a draw
// needs as a ShapeRequest; the DrawShaper does the rest, in the game's process or, with the renderer process, in
// KeeperForge2Renderer.exe (64-bit), which gets the request, the draw's own vertices and its triangles through
// Backend::DrawShaped (docs/game/renderer-process.md). Both run this same code, so a draw comes out the same.
// Our own code.
namespace KeeperForge2::Render {
	// Fixed-size, no pointers: it crosses between the processes as it is.
	struct ShapeRequest {
		enum : std::uint32_t {
			// Smooth the draw's triangles (those that are not fog).
			Smooth = 1,
			// The draw has fog triangles: kinds come with it (one per vertex: 0, ModelDetail's FogBlock or FogLid).
			Fog = 2,
			// flatUp is set (the terrain: flat faces stay flat).
			FlatUp = 4,
			// A solid draw: its corners are remembered for the highlights drawn over it (SmoothingOptions::remember).
			Remember = 8,
			// A highlight over a model or the terrain: bulged out, the remembered corners reused.
			Reuse = 16,
			// With Reuse: a draw outside the batches known to hold models and walls (a thing's highlight drawn on its own, a
			// bed's for one), shaped only when most of its vertices are a smoothed shape's remembered ones; others are left.
			ReuseOnly = 32,
		};
		std::uint32_t flags = 0;
		// model_smoothing's pieces an edge, and fog shaping's for this zoom.
		std::uint32_t segments = 0;
		std::uint32_t fogSegments = 0;
		// SmoothingOptions::outward.
		std::int32_t outward = 0;
		// Which triangles are dropped after shaping, as D3DCULL: 1 none, 2 clockwise on the screen, 3 counter-clockwise.
		std::uint32_t cull = 1;
		// FogBlend, for the lids' fade.
		std::uint32_t fogBlend = 0;
		// The projection (SmoothingProjection).
		float focal = 0.0f;
		float centerX = 0.0f;
		float centerY = 0.0f;
		float flatUp[3]{};
		float bulgePixels = 0.0f;
		float pullNearer = 0.0f;
		float fogPullNearer = 0.0f;
		// The engine's camera (FogCamera), for the fog.
		float cameraPosition[3]{};
		float cameraRotation[9]{};
	};
	static_assert(sizeof(ShapeRequest) == 108);

	// Backend::SendShapeData's kinds: a new scene (nothing with it), and the fog's tile grid (FogTileGridSize squared
	// bytes, row by row, as ModelDetail::FogTileState gives them).
	constexpr std::uint32_t ShapeDataNewScene = 1;
	constexpr std::uint32_t ShapeDataFogTiles = 2;
	constexpr std::int32_t FogTileGridSize = 256;

	// What to draw: the reshaped vertices and triangles, or the draw's own vertices with its triangles culled.
	struct ShapedDraw {
		const Vertex* vertices = nullptr;
		std::uint32_t vertexCount = 0;
		const std::uint16_t* indices = nullptr;
		std::uint32_t indexCount = 0;
		bool shaped = false;
	};

	class DrawShaper {
		public:
			// logPrefix: how its log lines start ("Renderer: " in the game, "Renderer process: " in the renderer process).
			explicit DrawShaper(std::string logPrefix) : logPrefix(std::move(logPrefix)) {}
			// Each scene's start (SmoothingNewScene).
			void NewScene();
			// Where the fog's tiles are read: a lookup (the game's own grid), or a copy sent over (SetFogTiles).
			void UseFogTiles(FogTileLookup lookup) { tiles = lookup; }
			void SetFogTiles(const std::uint8_t* cells, std::uint32_t bytes);
			// Backend::SendShapeData's data arriving (ShapeDataNewScene, ShapeDataFogTiles).
			void TakeData(std::uint32_t kind, const void* data, std::uint32_t bytes);
			// triangles: the draw's triangles before culling (three indices each). kinds: one per vertex, with
			// ShapeRequest::Fog. state is only for the log. The result points into this shaper (or at vertices) and holds
			// until the next call.
			ShapedDraw Shape(const ShapeRequest& request, const Vertex* vertices, std::uint32_t vertexCount, const std::uint8_t* kinds,
				const std::uint16_t* triangles, std::uint32_t indexCount, const DrawState* state = nullptr);
			// The triangles (three indices each) without those that name a vertex past vertexCount and those the cull mode
			// (ShapeRequest::cull) drops, into out: what the game's own draw shows.
			static void CullTriangles(const Vertex* vertices, std::uint32_t vertexCount, const std::uint16_t* triangles, std::uint32_t indexCount,
				std::uint32_t cull, std::vector<std::uint16_t>& out);

		private:
			void CheckFog(const FogStats& stats);

			std::string logPrefix;
			FogTileLookup tiles = nullptr;
			std::vector<std::uint16_t> fogList;
			std::vector<std::uint16_t> restList;
			std::vector<std::uint16_t> allList;
			std::vector<Vertex> outVertices;
			std::vector<std::uint16_t> outIndices;
			std::vector<std::uint16_t> culled;
			// The highlight's corners found under it, and looked for (for the log).
			std::uint32_t reused = 0;
			std::uint32_t looked = 0;
			bool smoothingLogged = false;
			bool wallSmoothingLogged = false;
			bool highlightLogged = false;
			bool terrainHighlightLogged = false;
			bool looseHighlightLogged = false;
			bool fogLogged = false;
			// The positions check (CheckFog): fog triangles looked at, those found on fog tiles, done, and failed (fog then
			// left as it is).
			std::uint64_t fogBlocksSeen = 0;
			std::uint64_t fogBlocksOnFog = 0;
			std::uint64_t fogBlocksSwapped = 0;
			std::uint64_t fogBlocksShifted = 0;
			float fogLowest = 1.0e30f;
			float fogHighest = -1.0e30f;
			bool fogChecked = false;
			bool fogBroken = false;
	};
}
