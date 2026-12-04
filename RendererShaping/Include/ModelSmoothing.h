#pragma once
#include "Backend.h"
#include <cstdint>
#include <vector>

// Model smoothing (config.yml model_smoothing, docs/game/renderer.md): the game's triangles, which arrive already on the
// screen, are turned back into the camera's space, each made a curved patch from its corners and their smoothed normals
// (PN triangles), cut into smaller triangles and put back on the screen. Round shapes get rounder and their outlines
// smoother; flat surfaces stay flat. Our own code.
namespace KeeperForge2::Render {
	// The projection the triangles were made with: screen = center + focal * view.xy / view.z, rhw = 1 / view.z.
	struct SmoothingProjection {
		float focal = 0.0f;
		float centerX = 0.0f;
		float centerY = 0.0f;
	};

	struct SmoothingOptions {
		// For the terrain (wall_smoothing): the world's up in the camera's space (unit length), or null. Every corner of a
		// face that lies flat (within 35 degrees of level: floors, wall tops) is then never curved, so floors do not bulge
		// and what the game draws over them still fits; only the walls' sides round off.
		const float* flatUp = nullptr;
		// For a highlight or selection drawn over a model or the terrain (highlight_bulge): every corner is first moved out
		// along its normal by this many pixels (as seen at its depth), so the highlight follows the rounded shape and stands
		// a little outside it. 0: none.
		float bulgePixels = 0.0f;
		// Which way is out: +1 the way the triangles' cross product points (camera space, x right, y down, z in), -1 the
		// other way, 0 worked out from the draw (away from its middle).
		int outward = 0;
		// A solid draw remembers each corner's normal and whether it is smooth (for this scene); a highlight drawn over it
		// reuses them (corners it cannot find stay straight), so it takes the model's own shape.
		bool remember = false;
		bool reuse = false;
		// With reuse: the share (0 to 1) of the draw's vertices that must be found remembered, else nothing is done (false is
		// returned before any other work). For draws outside the batches known to hold models and walls (a thing's highlight
		// drawn on its own): one that is not the same mesh as a smoothed shape under it (an effect, a shadow) is left alone.
		float reuseRequired = 0.0f;
		// With a bulge: a share (0 to 0.02) by which every point's depth is brought toward the camera (its place on the
		// screen stays), so a highlight is not hidden by the rounded shape under it where the two do not line up exactly.
		float pullNearer = 0.0f;
		// Filled in (when not null) with how many of the draw's corners reuse found, and how many it looked for.
		std::uint32_t* reusedCorners = nullptr;
		std::uint32_t* lookedCorners = nullptr;
	};
	// Each scene's start: what the last scene remembered becomes the one before (SmoothingOptions::remember).
	void SmoothingNewScene();

	// segments: how many pieces a curved edge is cut into (2 to 4). triangles: every triangle of one draw, three indices
	// each, before back faces are culled (so the patches see both sides of an outline). Writes the new vertices and
	// triangles (the same winding as the ones they come from) and returns true, or returns false when nothing in the draw
	// is curved enough to change (or there would be more than 65535 vertices), leaving the output undefined. With a bulge
	// every triangle is moved, so it returns true whenever it could do that.
	bool SmoothTriangles(const Vertex* vertices, std::uint32_t vertexCount, const std::uint16_t* triangles, std::uint32_t indexCount,
		const SmoothingProjection& projection, std::uint32_t segments, std::vector<Vertex>& outVertices, std::vector<std::uint16_t>& outIndices,
		const SmoothingOptions& options = {});
}
