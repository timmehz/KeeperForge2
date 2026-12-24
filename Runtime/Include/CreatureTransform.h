#pragma once
#include "ModApi.h"
#include <cstdint>
#include <string>
namespace KeeperForge2 {
	// Creatures that become another type once they reach a level (docs/game/creature-transform.md): set by mods through
	// ICreatureRegistry::SetTransformation or a content.yml "transform" line, for the game's own types and mods' types alike.
	// Asked for by Scorpio (KeeperKlan Discord), after KeeperFX's GrowUp.
	class CreatureTransform {
		public:
			// A rule by the shared creature list's ids: a creature of `from` at `atLevel` or above becomes `into`. False, with a
			// warning, for a missing type, a level outside 1 to 10, a type with a rule already, or a rule that would lead back
			// to `from` (creatures would keep turning).
			static bool Add(std::uint8_t from, std::uint8_t atLevel, std::uint8_t into, const std::string& mod);
			// Each game turn, before mods' callbacks: every creature that has reached its type's level and is free (on the map,
			// not possessed, in a hand, a prison or dying) is swapped for one of the new type at the same place, level, owner
			// and share of health. Deterministic: it goes through the players and their creatures in the game's order.
			static void BeforeGameTurn(IModGame& game);
	};
}
