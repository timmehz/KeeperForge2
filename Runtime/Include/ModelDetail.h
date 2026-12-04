#pragma once
#include <cstdint>
#include <vector>
namespace KeeperForge2 {
	// Model detail (config.yml model_detail). The game's creatures and objects are progressive meshes: the engine draws
	// fewer of a model's triangles the farther and smaller it is on screen. With "full" every model is drawn whole at any
	// distance, which the game itself does in one play mode. Only the value the engine is handed when it starts is
	// changed; the game's own saved setting is not. "game" keeps the game's own way. See docs/game/renderer.md.
	//
	// It also tells the renderer which draws are models (for model_smoothing): the engine draws the world in batches,
	// and a batch that creatures' or objects' meshes added triangles to is a model batch. Effects and overlays never
	// are. A batch the terrain's meshes (floors, walls) added triangles to is a terrain batch (wall_smoothing): the
	// renderer rounds its walls and keeps its floors and wall tops flat. And which of a batch's vertices are fog of war
	// (fog_smoothing).
	class ModelDetail {
		public:
			// Before the engine starts (the game's entry).
			static void Install();
			// True while the engine draws a batch with creatures' or objects' triangles in it. Always false when the hooks
			// could not be made (or model_smoothing is off).
			static bool DrawingModels();
			// True while the engine draws a batch with the terrain's triangles in it. Always false when the hooks could
			// not be made, or model_smoothing or wall_smoothing is off.
			static bool DrawingTerrain();
			// model_detail auto: the view's zoom (pixels a tile takes at the middle of the view, at 1080 lines; 0 not known),
			// from the renderer each scene. Up close every model is whole; zoomed out the game's own detail.
			static void SetViewScale(float tilePixels);

			// fog_smoothing: the tiles the player has not seen are drawn as Rock blocks (terrain 0x1B, Fog Of War), and some
			// open tiles get a dark lid. While a batch is drawn: which of its vertices (first to end, counted from 0 as the
			// draw gets them) came from those meshes. Empty when the hooks could not be made, or model_smoothing or
			// fog_smoothing is off.
			enum : std::uint8_t { FogBlock = 1, FogLid = 2 };
			struct FogRange {
				std::uint32_t first;
				std::uint32_t end;
				std::uint8_t kind;
			};
			static const std::vector<FogRange>& FogRanges();
			// How tile (x, y) was last drawn (0: never): TileFog, TileOpen or TileSolid, | TileLid with a lid. Tile (x, y)
			// covers world x to x + 1 and y to y + 1.
			enum : std::uint8_t { TileFog = 1, TileOpen = 2, TileSolid = 4, TileLid = 8 };
			static std::uint8_t FogTileState(std::int32_t x, std::int32_t y);
			// The whole grid (FogGridSize squared, row y at y * FogGridSize), for the renderer process, and a number that
			// changes whenever a tile's state does.
			static constexpr std::int32_t FogGridSize = 256;
			static const std::uint8_t* FogGrid();
			static std::uint32_t FogGridVersion();
	};
}
