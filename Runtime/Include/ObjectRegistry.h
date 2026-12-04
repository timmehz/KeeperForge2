#pragma once
#include "ModContent.h"
#include <filesystem>
#include <string>
namespace KeeperForge2 {
	// Object types added by mods (ModContent.h Objects()), each a copy of one of the game's. They are put at the end of the
	// shared object list: when the game reads Data\editor\Objects.kwd it gets KeeperForge2\cache\Objects.kwd with them added,
	// and a level that carries its own list gets a copy of that with them added. docs/game/mod-objects.md.
	class ObjectRegistry {
		public:
			// What mods are handed as IModContent::Objects().
			static IObjectRegistry& Api();
			// The mod being registered now, for the log.
			static void SetCurrentMod(const std::string& name);
			// For a path under the game's Data folder: the merged list's path when it is the shared object list and mods added
			// types, else empty.
			static std::filesystem::path ListFor(const std::string& underData);
			// For any file the game opens: a level's own object list ("...Objects.kld" or "...Globals.kld" with an object section)
			// with the added types in it (KeeperForge2\cache\levels), else empty.
			static std::filesystem::path LevelListFor(const std::filesystem::path& path);
	};
}
