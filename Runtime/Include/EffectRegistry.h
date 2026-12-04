#pragma once
#include "ModContent.h"
#include <filesystem>
#include <string>
#include <vector>
namespace KeeperForge2 {
	// Creature spells, shots (projectiles), effects and effect elements (particles) mods add (ModContent.h), each a copy of one
	// there is. They go at the end of the game's lists, as creature types do: the game reads KeeperForge2\cache\<list>.kwd, and a
	// level with spells or shots of its own a copy of those with them added. docs/game/effects.md.
	class EffectRegistry {
		public:
			enum class List { Spells, Shots, Effects, Elements };
			// What mods are handed for a list.
			static IRecordList& Api(List list);
			// The mod being registered now, for the log.
			static void SetCurrentMod(const std::string& name);
			// For a path under the game's Data folder: the merged list's path when it is one mods added to, else empty.
			static std::filesystem::path ListFor(const std::string& underData);
			// For any file the game opens: a level's own spells or shots with the added ones in it, else empty.
			static std::filesystem::path LevelListFor(const std::filesystem::path& path);
			// The names in a list by id less one, the mods' ones included; empty when it could not be read.
			static std::vector<std::string> Names(List list);
			// After every mod has registered: the rules the game ties to a shot's number kept for copies of it.
			static void Install();
	};
}
