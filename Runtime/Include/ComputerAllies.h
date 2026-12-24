#pragma once
namespace KeeperForge2 {
	// Alliances with computer players in multiplayer. The game makes two players allies only when each has offered it to
	// the other (the ally window: offer 0x76, accept 0x7B), and a computer player never offers or accepts, so allying with
	// one never happened. Now a human's offer to a computer player is accepted at once, in the game's own handling of the
	// offer, so every machine does the same. docs/game/alliances.md.
	class ComputerAllies {
		public:
			static void Install();
	};
}
