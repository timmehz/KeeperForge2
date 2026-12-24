#pragma once
#include <cstdint>

namespace KeeperForge2 {
	// How computer keepers defend their Dungeon Heart and what they do with beaten enemies. docs/game/computer-keepers.md.
	// - Heart defense: while an enemy stands within HeartAreaTiles of the Dungeon Heart room (counted only over tiles a
	//   creature can walk or swim, water and lava included, never through rock or walls), the computer places its Call to
	//   Arms there and drops every creature that can fight into that area, again only those that leave it. Five seconds
	//   with no enemy there end it, and the Call to Arms is taken back.
	// - Knocked out enemies on its land (heroes too): half go to the Prison, half are left to die for the Graveyard (100% one
	//   way when it has only one of those rooms). An Imp (or Dwarf) is dropped beside a body so it is taken first: its own
	//   knocked out creatures (to a Lair to heal) before Prison-bound enemies, then dead bodies when it has a Graveyard.
	// - Prisoners: half are left to rot into skeletons, half go to the Torture Chamber. With no Torture Chamber yet (but one
	//   it may build) those are healed and the room planner builds a Torture Chamber first. The game's own prisoner choice
	//   (Combat Pit, Temple) is no longer used.
	// Simulation code: everything comes from game state and the game's synced seed, so every machine does the same.
	class ComputerKeepers {
		public:
			// Hooks the computer's prisoner step. GameFixes calls the rest from its computer tick hook.
			static bool Install();
			// The computer player's tick, before and after the game's own (its keeper's state is neither 1 nor 3).
			static void BeforeTick(std::uint8_t* computer, std::uint8_t* keeper);
			static void AfterTick(std::uint8_t* computer, std::uint8_t* keeper);
			// For the room planner's "does it have this room type" (available types): true makes it pass over the type,
			// so a wanted Torture Chamber is chosen first.
			static bool PassOverForTortureChamber(const std::uint8_t* keeper, std::uint32_t type);
			// Casts Heal on a creature the way the computer casts creature spells (0x4BBA40, then 0x4BBF90). Before asking the
			// game it checks, as 0x4BBA40 does, that Heal is available, not recharging and paid for, so the caller can tell a
			// wait from a refusal; turnsLeft gets the recharge left.
			enum class HealResult { Cast, NotAvailable, Recharging, TooLittleMana, Refused };
			static HealResult CastHeal(std::uint8_t* keeper, const std::uint8_t* creature, std::uint32_t* turnsLeft = nullptr);
			// A mod wants this keeper's computer to dig to a tile (IModGame::DigComputerPlayerTo): done as its next job, when it
			// next chooses one, and forgotten if it does not in DigRequestSeconds. False if this is off or the tile will not do.
			static bool RequestDig(const std::uint8_t* keeper, std::int32_t x, std::int32_t y);
			// At each level start.
			static void Clear();
	};
}
