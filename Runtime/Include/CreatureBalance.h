#pragma once
namespace KeeperForge2 {
	// Balance changes for creatures (docs/game/creature-balance.md), each a session option (the host's in multiplayer):
	// - slow-creatures-faster: creature types that walk or run slower than most get half of the difference added, at each
	//   level start and saved game load (types' live data, + 0x5B4 walk, + 0x5B8 run).
	// - ranged-level-damage: a creature's shots (its spells' projectiles and area hits) do more damage at higher levels,
	//   by the same level table melee uses (the global settings' + 0x117 percent by level).
	// Simulation code: every player in a multiplayer game runs the same KeeperForge2 with the host's values.
	class CreatureBalance {
		public:
			static void Install();
	};
}
