# Creatures flying and teleporting (IModGame)

Mods can let single creatures fly, whatever their type, and move creatures at once to another place. Both came from Scorpio's
vampire mod (2026-12-10), which did them by reaching into the game; KeeperForge2 does them for mods through its API.
Written 2026-12-10; tested in game 2026-12-16 with the Vampire mod (a level 5 Vampire flew, and a badly hurt one teleported away from an enemy).

## Is a creature in the air: 0x48ED40 [verified in the export]
- fastcall (creature). A worker type (data + 0x686 bit 0) answers by creature + 0x3E6 bit 8. Otherwise, unless its animation
  kind (+ 0xF2) is one of 0xC, 0x11, 0x13, 0x19, 0x1E (asleep, knocked out and the like), it answers by the type's Can Fly flag
  (data + 0x686 bit 13, 0x2000), except while its state is 0xD9 or 0xDA, or a third case (0x494700 giving 3) where + 0x3E6
  bit 11 decides.
- The path search over water and lava and the creature's height ask it [reference: Scorpio's notes; his log of who asks].
- CreatureFlight hooks it: for a creature a mod lets fly (IModGame::SetCreatureFlying) whose own answer is no, it is asked
  again with Can Fly set on its type for that call, and the flag put back (the game runs on one thread). So the game's own
  rules still keep a sleeping or knocked out creature on the ground. The list is by tag, not saved, and pruned before each
  game turn of creatures that are gone.
- Not done: Scorpio also kept a hovering creature from drifting by its "on the ground" test (0x4B2740) [reference]; with no
  height of its own added, the game's flight is used as it is.

## Moving a creature at once: IModGame::TeleportCreature
- The place must be open (IModGame::IsTileOpen): on the map, terrain flags (+ 0x17B) without 1 (solid), 0x80 (water) or 0x100
  (lava), and no door standing there (door things, vtable 0x66D6EC, found by tile).
- The height is the tile's floor there (0x4545C0, thiscall (tile, position)), the move is the game's own (0x4B5560, which
  relinks the thing to its new tile), its speed (+ 0x104, + 0x108) is stopped, and with newPath its way is worked out again
  (0x48ECE0), as Scorpio's jumps do [verified: the functions; reference: his use of them].
- Not for a possessed creature or one in a hand.
