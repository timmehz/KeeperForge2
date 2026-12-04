#pragma once
#include "LevelFiles.h"
#include "ModContent.h"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>
namespace KeeperForge2 {
	// Room types added by mods (ModContent.h Rooms()), each a copy of a room type and of its terrain. They are put at the end of
	// the shared lists: when the game reads Data\editor\Rooms.kwd or Terrain.kwd it gets KeeperForge2\cache\Rooms.kwd or
	// Terrain.kwd with them added. A level's Globals.kld (all the shared lists in one file) gets a copy with them added too. An
	// added room behaves as the room it was copied from (the game's per-type handler table, made larger), and a level that does
	// not name it gives each keeper the original's availability. docs/game/room-types.md.
	class RoomRegistry {
		public:
			// What mods are handed as IModContent::Rooms().
			static IRoomRegistry& Api();
			// The mod being registered now, for the log.
			static void SetCurrentMod(const std::string& name);
			// For a path under the game's Data folder: the merged list's path when it is the shared room or terrain list and mods
			// added rooms, else empty. Made the first time each is asked for.
			static std::filesystem::path ListFor(const std::string& underData);
			// For any file the game opens: a level's Globals.kld with the added rooms in it (KeeperForge2\cache\levels), else empty.
			static std::filesystem::path LevelListFor(const std::filesystem::path& path);
			// After every mod has registered: the per-type handler table made larger for the added rooms, and their availability.
			static void InstallBehavior();
			// The added rooms' terrain records, for the level editor's list of terrains.
			static std::vector<std::vector<std::uint8_t>> AddedTerrainRecords();
			// A room type by its name (a stock one or one added before, case ignored) or its number; 0 if none.
			static std::uint8_t TypeByName(const std::string& name);
			// The stock room type a room of this type behaves as: for any of ours the one it was copied from, else the type itself.
			static std::uint8_t BehavesAs(std::uint8_t type);
			// For an added room (by name): the stock room type it behaves as (0 if none).
			static std::uint8_t CopiedFrom(const std::string& name);
	};
}
