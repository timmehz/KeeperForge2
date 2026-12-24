#pragma once
#include "ModApi.h"
#include <filesystem>
namespace KeeperForge2 {
	// Parts mods add to the game's meshes (IModMeshes): after every mod has loaded, each mesh one asked for is read from the
	// player's own files (a mod's or Flame pack's copy, else Data\Meshes.WAD), handed to the mods, and written with their parts
	// into KeeperForge2\cache\meshes, which the game searches before its own. docs/game/mod-meshes.md.
	class ModMeshes {
		public:
			static bool Add(const void* owner, const char* modName, const char* pattern, ModMeshFn callback, void* context);
			static void Remove(const void* owner);
			// A mod's meshes drawn on tiles (IModMeshes::OnTile), or in place of the game's (ReplaceTile).
			static bool AddTile(const void* owner, const char* modName, const char* tileMesh, ModTileFn callback, void* context, bool replace);
			// Reads a mod's mesh now (IModMeshes::Preload).
			static bool Preload(const char* modName, const char* mesh);
			// An unchanged mesh, while the callbacks run (null otherwise).
			static const IModMesh* Find(const char* name);
			// After every mod has loaded, before the game lists its files (ModData).
			static void Build();
			// The folder holding Meshes\ with what Build made; empty when it made none.
			static std::filesystem::path DataFolder();
	};
}
