#pragma once
#include "Backend.h"
#include "ModelSmoothing.h"
#include <cstdint>
#include <vector>

// Fog of war shaping (config.yml fog_smoothing, docs/game/renderer.md). The tiles the player has not seen are Rock blocks
// (one tile wide, from floor height 1 to height 2, up being the world's -z), and some open tiles get a dark lid. Their
// triangles, which arrive already on the screen, are turned back into the world (with the engine's camera), cut into a
// fine grid and reshaped by where each point is in the world alone, so pieces in different draws still meet exactly:
// - a block's edge facing seen open ground is rounded into a soft bank;
// - its top gets low lumps;
// - both fade out toward seen solid rock, so fog stays flush with the rock beside it, and never touch the floor;
// - a lid's color is evened out across its tiles and fades out over its last half tile.
// Our own code.
namespace KeeperForge2::Render {
	struct FogCamera {
		// The engine's camera (RayCamera): world position (tiles), rotation (row major, view to world).
		float position[3];
		float rotation[9];
	};
	// How a lid's draw is blended, so it can fade: alpha (source alpha), adding light, or darkening (multiplying).
	enum class FogBlend : std::uint8_t { Alpha, Add, Multiply };
	// What the tile grid says (ModelDetail::FogTileState): TileFog 1, TileOpen 2, TileSolid 4, TileLid 8; 0 not known.
	using FogTileLookup = std::uint8_t (*)(std::int32_t x, std::int32_t y);

	struct FogStats {
		// Block triangles whose middle fell on a tile the grid has as fog (or within 0.05 of one: a block's sides stand on
		// the line between two tiles), and all block triangles looked at: a check that the world positions are right.
		std::uint32_t onFog = 0;
		std::uint32_t blocks = 0;
		// The same with x and y swapped, and with tiles taken half a tile over: for the log, should the check fail.
		std::uint32_t onFogSwapped = 0;
		std::uint32_t onFogShifted = 0;
		// The blocks' corners' heights (up, the world's -z), which should run from about 1 (floor) to 2 (top).
		float lowest = 1.0e30f;
		float highest = -1.0e30f;
	};

	// kinds: one per vertex (0 not fog, 1 block, 2 lid). triangles: the draw's fog triangles (three indices each, all
	// three corners of one kind). The reshaped triangles are added to outVertices and outIndices (which may already hold
	// other triangles). segments: how many pieces each edge is cut into (1 to 6; 1: only the corners are moved). Returns false when the result would
	// pass 65535 vertices (the output is then as it came in). pullNearer: a share (0 to 0.01) by which every point is
	// brought toward the camera along its own line of sight (the same place on the screen, nearer in depth), for a pass
	// drawn again over the same shape (a tagged tile's highlight), so it is not hidden by the shaped tile under it.
	bool ShapeFog(const Vertex* vertices, std::uint32_t vertexCount, const std::uint8_t* kinds, const std::uint16_t* triangles, std::uint32_t indexCount,
		const SmoothingProjection& projection, const FogCamera& camera, FogTileLookup tiles, FogBlend blend, std::uint32_t segments, float pullNearer,
		std::vector<Vertex>& outVertices, std::vector<std::uint16_t>& outIndices, FogStats& stats);
}
