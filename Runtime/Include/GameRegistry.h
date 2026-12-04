#pragma once
namespace KeeperForge2 {
	// The game's own settings (video, sound, keys, player name...), which it keeps in the registry under
	// Software\Bullfrog Productions Ltd (machine and user), are kept in KeeperForge2\game-registry-config.yml instead:
	// the game's registry calls for that part are answered from the file. The first time, everything the registry holds
	// there is copied into the file, so nothing is lost. Controlled by "game_registry_file" in config.yml. From Flame
	// (registry_to_config). See docs/game/game-registry.md.
	class GameRegistry {
		public:
			// Before anything the game reads its settings in.
			static void Install();
	};
}
