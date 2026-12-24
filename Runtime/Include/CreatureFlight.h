#pragma once
#include <cstdint>
namespace KeeperForge2 {
	// Creatures a mod lets fly (IModGame::SetCreatureFlying), one by one rather than by type: when the game asks whether one of
	// them is in the air (0x48ED40: its path search over water and lava, its height), it is asked as if the creature's type had
	// the Can Fly flag (data + 0x686 bit 13), so the game's own rules (asleep, knocked out, being carried...) still decide.
	// Scorpio's way, in his vampire mod (2026-12-10). docs/game/creature-flight.md.
	class CreatureFlight {
		public:
			// From game turn code only. False if the game's code is not as expected.
			static bool Set(std::uint16_t tag, bool flying);
			static bool Has(std::uint16_t tag);
			// At a level's start; before each game turn those gone are forgotten.
			static void Forget();
			static void Prune();
	};
}
