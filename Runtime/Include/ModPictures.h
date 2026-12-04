#pragma once
#include <filesystem>
#include <string>
namespace KeeperForge2 {
	// Pictures of the game's panel and menus changed for mods' own (IModTextures::ReplacePicture): when the game asks for one, as
	// a texture (the panel) or a picture file (menus), it is measured and the mod's, made to that size, is given in its place. docs/game/mod-textures.md.
	class ModPictures {
		public:
			static bool Add(const void* owner, const char* modName, const char* picture, const char* texture);
			static void Remove(const void* owner);
			// The mod's picture for one of the game's, by its name, as a PNG file of this size; empty when no mod replaces it.
			static std::filesystem::path FileFor(const std::string& picture, int width, int height);
			// The folder holding EngineTextures\ with the resized ones; empty when no mod asked.
			static std::filesystem::path DataFolder();
	};
}
