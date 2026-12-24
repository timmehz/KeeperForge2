#pragma once
#include <cstdint>
namespace KeeperForge2 {
	// Creatures gliding (IModGame::SlideCreature): for one game turn a creature does not walk and its animation stands still,
	// and the game's own physics moves it, so it stops at walls and closed doors. docs/game/creature-sliding.md.
	class CreatureSlide {
		public:
			// For the coming turn; from game turn code only. x and y in 1/4096ths of a tile. False if the game's code is not as
			// expected.
			static bool Add(std::uint8_t* creature, std::int32_t x, std::int32_t y);
			// Around the mods' game turn callbacks, before the game runs the turn.
			static void BeforeCallbacks();
			static void AfterCallbacks();
			// At a level's start.
			static void Forget();
			// Creatures held where they stand (IModGame::HoldCreature): they do not think (no state of their own, no AI) and do
			// not walk until let go. From game turn code only. False if the game's code is not as expected or it is possessed.
			static bool Hold(std::uint8_t* creature);
			static void Release(std::uint16_t tag);
			static bool IsHeld(std::uint16_t tag);
			// Before each game turn: those gone or possessed are let go.
			static void PruneHeld();
	};
}
