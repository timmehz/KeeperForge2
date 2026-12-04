#include "DrawShaper.h"
#include "Logger.h"
#include <algorithm>
#include <cstdio>
#include <cstring>

// See DrawShaper.h. What was DirectDrawLayer's own draw reshaping, moved here so the renderer process runs it too.
namespace KeeperForge2::Render {
	namespace {
		// The fog's tile grid as the game's side sent it (SetFogTiles): one per process, read by a plain function, as
		// FogShaping's lookup takes it.
		std::vector<std::uint8_t> sentTiles;
		std::uint8_t SentTile(std::int32_t x, std::int32_t y) {
			if (x < 0 || y < 0 || x >= FogTileGridSize || y >= FogTileGridSize || sentTiles.empty()) return 0;
			return sentTiles[static_cast<std::size_t>(y) * FogTileGridSize + static_cast<std::size_t>(x)];
		}
		constexpr std::uint32_t CullNone = 1;
		constexpr std::uint32_t CullClockwise = 2;
		constexpr std::uint32_t CullCounterClockwise = 3;
	}

	void DrawShaper::NewScene() { SmoothingNewScene(); }

	void DrawShaper::SetFogTiles(const std::uint8_t* cells, std::uint32_t bytes) {
		const std::size_t size = static_cast<std::size_t>(FogTileGridSize) * FogTileGridSize;
		if (cells == nullptr || bytes < size) return;
		sentTiles.assign(cells, cells + size);
		tiles = &SentTile;
	}

	void DrawShaper::TakeData(std::uint32_t kind, const void* data, std::uint32_t bytes) {
		if (kind == ShapeDataNewScene) NewScene();
		else if (kind == ShapeDataFogTiles) SetFogTiles(static_cast<const std::uint8_t*>(data), bytes);
	}

	void DrawShaper::CullTriangles(const Vertex* vertices, std::uint32_t vertexCount, const std::uint16_t* from, std::uint32_t indexCount, std::uint32_t cull,
		std::vector<std::uint16_t>& to) {
		to.clear();
		if (vertices == nullptr || from == nullptr) return;
		to.reserve(indexCount);
		for (std::uint32_t i = 0; i + 2 < indexCount; i += 3) {
			if (from[i] >= vertexCount || from[i + 1] >= vertexCount || from[i + 2] >= vertexCount) continue;
			const Vertex& p = vertices[from[i]];
			const Vertex& q = vertices[from[i + 1]];
			const Vertex& r = vertices[from[i + 2]];
			if (cull == CullClockwise || cull == CullCounterClockwise) {
				// Positive on the screen (y down) means clockwise.
				const float area = (q.x - p.x) * (r.y - p.y) - (r.x - p.x) * (q.y - p.y);
				if (cull == CullClockwise && area > 0.0f) continue;
				if (cull == CullCounterClockwise && area < 0.0f) continue;
			}
			to.insert(to.end(), from + i, from + i + 3);
		}
	}

	// The check that world positions come out right: fog block triangles should lie on tiles the grid has as fog. After
	// enough of them, too few means the camera or the tiles are read wrong, and fog smoothing stops (logged once).
	void DrawShaper::CheckFog(const FogStats& stats) {
		if (fogChecked) return;
		fogBlocksSeen += stats.blocks;
		fogBlocksOnFog += stats.onFog;
		fogBlocksSwapped += stats.onFogSwapped;
		fogBlocksShifted += stats.onFogShifted;
		if (stats.blocks > 0) {
			fogLowest = (std::min)(fogLowest, stats.lowest);
			fogHighest = (std::max)(fogHighest, stats.highest);
		}
		if (fogBlocksSeen < 2000) return;
		fogChecked = true;
		const std::uint32_t percent = static_cast<std::uint32_t>(100ull * fogBlocksOnFog / fogBlocksSeen);
		char heights[64];
		std::snprintf(heights, sizeof(heights), "%.2f to %.2f", fogLowest, fogHighest);
		// Blocks stand from height 1 to 2 (bumps on a rock top reach a little past), so heights far outside that mean the
		// positions are scaled or shifted, whatever the tiles say.
		const bool heightsFit = fogLowest > 0.5f && fogHighest < 2.6f;
		if (percent < 80 || !heightsFit) {
			fogBroken = true;
			Logger::Warning(logPrefix + "fog smoothing turned off: " + std::to_string(percent) + "% of the fog's triangles were found on fog tiles"
				" (80% needed) and their heights run " + heights + " (about 1 to 2 expected), so the fog's world positions are not read right"
				" (with x and y swapped " + std::to_string(100ull * fogBlocksSwapped / fogBlocksSeen) + "%, half a tile over "
				+ std::to_string(100ull * fogBlocksShifted / fogBlocksSeen) + "%).");
		}
		else Logger::Debug(logPrefix + "fog smoothing's positions check out (" + std::to_string(percent) + "% of the fog's triangles on fog tiles, heights "
			+ heights + ").");
	}

	ShapedDraw DrawShaper::Shape(const ShapeRequest& request, const Vertex* vertices, std::uint32_t vertexCount, const std::uint8_t* kinds,
		const std::uint16_t* triangles, std::uint32_t indexCount, const DrawState* state) {
		ShapedDraw result;
		if (vertices == nullptr || triangles == nullptr || vertexCount == 0) return result;
		// The triangles, with any that name a vertex the draw does not have left out.
		allList.clear();
		allList.reserve(indexCount);
		for (std::uint32_t i = 0; i + 2 < indexCount; i += 3) {
			if (triangles[i] >= vertexCount || triangles[i + 1] >= vertexCount || triangles[i + 2] >= vertexCount) continue;
			allList.insert(allList.end(), triangles + i, triangles + i + 3);
		}

		const bool smoothRest = (request.flags & ShapeRequest::Smooth) != 0 && request.segments != 0;
		const bool terrain = (request.flags & ShapeRequest::FlatUp) != 0;
		const bool overlay = (request.flags & ShapeRequest::Reuse) != 0;
		SmoothingProjection projection;
		projection.focal = request.focal;
		projection.centerX = request.centerX;
		projection.centerY = request.centerY;
		SmoothingOptions options;
		options.flatUp = terrain ? request.flatUp : nullptr;
		options.remember = (request.flags & ShapeRequest::Remember) != 0;
		options.reuse = overlay;
		const bool loose = overlay && (request.flags & ShapeRequest::ReuseOnly) != 0;
		if (loose) options.reuseRequired = 0.5f;
		options.bulgePixels = request.bulgePixels;
		options.outward = request.outward;
		options.pullNearer = request.pullNearer;
		options.reusedCorners = &reused;
		options.lookedCorners = &looked;

		// fog_smoothing: the fog's triangles are taken out and reshaped on their own (FogShaping.h); the rest goes on as below.
		bool fogShaped = false;
		if ((request.flags & ShapeRequest::Fog) != 0 && kinds != nullptr && tiles != nullptr && !fogBroken) {
			fogList.clear();
			restList.clear();
			for (std::size_t i = 0; i + 2 < allList.size(); i += 3) {
				const std::uint8_t kind = kinds[allList[i]];
				const bool fogTriangle = kind != 0 && kinds[allList[i + 1]] == kind && kinds[allList[i + 2]] == kind;
				auto& to = fogTriangle ? fogList : restList;
				to.insert(to.end(), allList.begin() + static_cast<std::ptrdiff_t>(i), allList.begin() + static_cast<std::ptrdiff_t>(i) + 3);
			}
			if (!fogList.empty()) {
				// The rest: smoothed as usual, or the draw's own vertices and the rest's triangles.
				bool restDone = false;
				if (smoothRest && !restList.empty()) {
					restDone = SmoothTriangles(vertices, vertexCount, restList.data(), static_cast<std::uint32_t>(restList.size()), projection, request.segments,
						outVertices, outIndices, options);
				}
				if (!restDone) {
					outVertices.assign(vertices, vertices + vertexCount);
					outIndices = restList;
				}
				FogCamera camera{};
				std::memcpy(camera.position, request.cameraPosition, sizeof(camera.position));
				std::memcpy(camera.rotation, request.cameraRotation, sizeof(camera.rotation));
				FogStats stats;
				if (ShapeFog(vertices, vertexCount, kinds, fogList.data(), static_cast<std::uint32_t>(fogList.size()), projection, camera, tiles,
					static_cast<FogBlend>(request.fogBlend), request.fogSegments, request.fogPullNearer, outVertices, outIndices, stats)) {
					fogShaped = true;
					CheckFog(stats);
					if (!fogLogged) {
						fogLogged = true;
						Logger::Debug(logPrefix + "fog smoothing is drawing (first draw: " + std::to_string(fogList.size() / 3) + " fog triangles of "
							+ std::to_string(allList.size() / 3) + " into " + std::to_string(outIndices.size() / 3) + ").");
					}
				}
			}
		}

		bool shaped = fogShaped;
		if (!fogShaped && smoothRest) {
			shaped = SmoothTriangles(vertices, vertexCount, allList.data(), static_cast<std::uint32_t>(allList.size()), projection, request.segments, outVertices,
				outIndices, options);
			if (shaped) {
				bool& logged = loose ? looseHighlightLogged : overlay ? (terrain ? terrainHighlightLogged : highlightLogged) : terrain ? wallSmoothingLogged : smoothingLogged;
				if (!logged) {
					logged = true;
					std::string extra;
					if (overlay) {
						// What the highlight's draw is like, and how much of it is the same mesh as the shape under it.
						extra = ", " + std::to_string(reused) + " of " + std::to_string(looked) + " corners found under it, cull " + std::to_string(request.cull);
						if (state != nullptr) {
							extra += ", blend " + std::to_string(state->blend ? 1 : 0) + " (" + std::to_string(static_cast<int>(state->source)) + ", "
								+ std::to_string(static_cast<int>(state->destination)) + "), depth write " + std::to_string(state->depthWrite ? 1 : 0) + ", depth test "
								+ std::to_string(static_cast<int>(state->depthFunc));
						}
					}
					Logger::Debug(logPrefix + (loose ? "highlight of a thing drawn on its own" : overlay ? (terrain ? "terrain highlight" : "model highlight")
						: terrain ? "wall smoothing" : "model smoothing")
						+ " is drawing (first draw: " + std::to_string(allList.size() / 3) + " triangles into " + std::to_string(outIndices.size() / 3) + extra + ").");
				}
			}
		}

		// Culled last: the patches needed both sides of an outline.
		if (shaped) {
			CullTriangles(outVertices.data(), static_cast<std::uint32_t>(outVertices.size()), outIndices.data(), static_cast<std::uint32_t>(outIndices.size()),
				request.cull, culled);
			result.vertices = outVertices.data();
			result.vertexCount = static_cast<std::uint32_t>(outVertices.size());
		}
		else {
			CullTriangles(vertices, vertexCount, allList.data(), static_cast<std::uint32_t>(allList.size()), request.cull, culled);
			result.vertices = vertices;
			result.vertexCount = vertexCount;
		}
		result.indices = culled.data();
		result.indexCount = static_cast<std::uint32_t>(culled.size());
		result.shaped = shaped;
		return result;
	}
}
