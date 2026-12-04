#pragma once
#include "ModContent.h"
#include <cstdint>
#include <filesystem>
#include <string>
namespace KeeperForge2 {
	// Trap types added by mods (ModContent.h Traps()), each a copy of one of the game's, put at the end of the shared trap list as
	// ObjectRegistry does with objects: KeeperForge2\cache\Traps.kwd, and copies of the lists levels carry themselves. Their
	// placement rules, being finished at once and availability are hooks of the game's own functions. docs/game/trap-types.md.
	class TrapRegistry {
		public:
			// What mods are handed as IModContent::Traps().
			static ITrapRegistry& Api();
			// The mod being registered now, for the log.
			static void SetCurrentMod(const std::string& name);
			// For a path under the game's Data folder: the merged list's path when it is the shared trap list and mods added types,
			// else empty.
			static std::filesystem::path ListFor(const std::string& underData);
			// For any file the game opens: a level's own trap list ("...Traps.kld" or "...Globals.kld" with a trap section) with the
			// added types in it, else empty.
			static std::filesystem::path LevelListFor(const std::filesystem::path& path);
			// A player places one of the mods' traps, as if by hand. In a game turn.
			static bool Place(std::uint8_t* player, std::uint8_t type, std::int32_t x, std::int32_t y);
			// After every mod has registered: the hooks, when one added a trap.
			static void Install();
	};
}
