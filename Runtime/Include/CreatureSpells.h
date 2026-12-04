#pragma once
namespace KeeperForge2 {
	// Creatures with more than the game's three spells, up to a hundred in pages of ten, and with their own three and their special
	// abilities changed (ModContent.h ICreatureRegistry, content.yml's creature lines). Ported, with
	// changes, from Scorpio's "10 creature powers" (a KeeperForge2 variant), by permission. docs/game/creature-spells.md.
	class CreatureSpells {
		public:
			// After every mod has registered: the changes to the game, when one gave a creature spells.
			static void Install();
			// Before every game turn, on every machine: the spells put into the level's creature types.
			static void BeforeGameTurn();
	};
}
