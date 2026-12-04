#pragma once
#include "ModApi.h"
#include <cstdint>
namespace KeeperForge2 {
	// The game's textures changed as they are painted into its texture cache (docs/game/mod-textures.md): mods'
	// IModTextures callbacks, and KeeperColors' recoloring. Owns the hooks of the texture paint (0x590450) and the
	// texture handle load (0x590EC0), which tells which texture a painted surface is.
	class ModTextures {
		public:
			// Before KeeperColors, which paints through it.
			static void Install();
			static bool IsInstalled();
			// Called after each paint of a texture into a cache page (not the scaler's work surfaces), before the mods'
			// callbacks: KeeperColors' recolor. One only.
			using AfterPaintFn = void (*)(std::uint8_t* destination, std::uint8_t* source, std::int32_t x, std::int32_t y);
			static void SetKeeperRecolor(AfterPaintFn function);
			// The game's own paint (no recoloring, no mods): destination, source surface, x, y.
			static void GamePaint(std::uint8_t* destination, std::uint8_t* source, std::int32_t x, std::int32_t y);
			// A mod's callback (IModTextures::OnTexture); owner tells whose it is for Remove.
			static bool Add(const void* owner, const char* modName, const char* pattern, ModTextureFn callback, void* context);
			static void Remove(const void* owner);
	};
}
