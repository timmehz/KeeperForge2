#pragma once
#include <cstdint>
#include <string>
#include <vector>
namespace KeeperForge2 {
	// texture_upscale ahead of time (docs/game/renderer.md, "Upscaling ahead"): in the main menu, every texture of the
	// game's texture file is decoded with the game's own decoder (as the texture pages get it) and the pieces of it the
	// upscale cache does not hold yet are made on worker threads, so a level's textures are sharp from its first frame.
	// A small window over the game shows how far it is (textures ready of all, the one being made, the time left). The
	// cache is checked first (every piece against its CRC; a damaged one is made again). Leaving the main menu pauses it
	// (the decoding needs the game's thread there); closing the game stops it where it is, and what was being written
	// then is cut out at the next start (RepairUpscaleCache) and made again.
	// [user, 2026-12-18] Mods' textures too (every PNG in a mod's or Flame pack's data\EngineTextures), their pieces in the
	// mods' own packs (modded_pieces_x<n>.kfp), made again from nothing when a mod is added or removed (ModSignature).
	class TexturePrepass {
		public:
			static void Install();
			// Each frame the main menu is drawn (MenuVersionText), on the game's thread.
			static void OnMainMenuFrame();
			// Every mod and every Flame pack in use with textures, by name: the mods' packs are made again from nothing when it
			// is not what they were made with (a mod added or removed). Empty with no mods.
			static std::string ModSignature();
			// One texture at its largest size, for IModTextures::Read: the game's by its name, from its texture file with the game's
			// own decoder, else a mod's (or Flame pack's) data\EngineTextures\<name>.png. 4 bytes a pixel (red, green, blue, alpha),
			// rows from the top. The game's thread only, once the game has drawn a texture (its decoder is set up then); also with
			// texture_upscale off. False if there is none or it cannot be read.
			static bool ReadTexture(const std::string& name, std::vector<std::uint8_t>& rgba, std::uint32_t& width, std::uint32_t& height);
	};
}
