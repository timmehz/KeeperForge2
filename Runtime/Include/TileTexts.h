#pragma once
#include "ModApi.h"
namespace KeeperForge2 {
	// What the game says about the tile under the hand, changed by mods (IModEvents::OnTileText): the name beside the cursor and
	// the line in the panel's text bar. Only this machine's screen. docs/game/tile-texts.md.
	class TileTexts {
		public:
			static void Add(const void* owner, const char* modName, ModTileTextFn callback, void* context);
			static void Remove(const void* owner);
	};
}
