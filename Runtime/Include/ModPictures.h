#pragma once
#include <filesystem>
#include <cstdint>
#include <string>
#include <vector>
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
			// A texture's second look (texture bank 1, the mercenary and Unique look, which the game names "unique_<name>") taken
			// from another texture of the game's file instead, when it has that one. Names as the meshes spell them, case ignored.
			static bool UseForBank(const char* name, const char* bankTexture);
			// A texture of the game's own changed by code before the game gets it: the first time the game asks for it by name,
			// its pixels (0xAARRGGBB, top row first, from TexturePrepass::ReadTexture) are given to clean, and what clean leaves,
			// written as a PNG into the cache, is used in its place. clean returns false to keep the game's own. Call at start.
			using CleanFn = bool (*)(const std::string& name, std::vector<std::uint32_t>& pixels, std::uint32_t width, std::uint32_t height);
			static bool CleanTexture(const char* name, CleanFn clean);
	};
}
