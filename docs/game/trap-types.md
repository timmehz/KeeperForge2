# Trap types and traps mods add

Written for the Christmas mod's Firepit (2026-12-02): `IModContent::Traps()`, TrapRegistry.cpp. Tested in game 2026-12-03, except
the Firepit burning creatures.

## Traps.kwd (section 0x82) [verified: the converter 0x4AA440 and a script over the stock file]
- 16 records of 0x243 bytes: 1 Gas, 2 Boulder, 3 Sentry, 4 Alarm, 5 Fireburst, 6 Lightning, 7 Freeze, 8 Fear, 9 Trigger,
  10 Spike, 11 Guard Post, 12 Magic Door, 13 Spare Door 1, 14 Hero Sentry, 15 Hero Alarm, 16 Jack In The Box.
- Name at 0. Art resources of 0x54 bytes (docs/game/creature-types.md): 0x20 the mesh, 0x74 the picture on the Traps tab, 0xC8 a
  sheet of icons, 0x11C the mood picture, 0x170 the mesh while it fires.
- Values, with the place in the world's trap data (0xD1 bytes a type): 0x1C4 height (+ 0xA0), 0x1C8 recharge time (+ 0x74),
  0x1CC charge time (+ 0x78), 0x1D4 mana to fire (+ 0x9A), 0x1D8 idle effect delay (+ 0x84), 0x1DC range (+ 0x70), 0x1EA threat
  (+ 0x8C), 0x1EC flags (+ 0x88), 0x1F0 health (+ 0xA2), 0x1F2 price (+ 0x92), 0x1F4, 0x1F6 and 0x1F8 the firing, idle and end
  effects (+ 0xB7, + 0xB5, + 0xB9), 0x1FA work to make it (+ 0x94), 0x1FC, 0x1FE, 0x200, 0x208 text ids (0x1FE and 0x208 the name),
  0x202 mana use (+ 0x96), 0x20B what triggers it (+ 0xBD, 0 nothing), 0x20C its id (+ 0xB4), 0x20D its shot (+ 0xBB, 0 none),
  0x20E the object made in the Workshop (+ 0xBC), 0x20F its sound group, 0x230 its place on the Traps tab (+ 0xC0). 0x206 is a
  number in step with the type, its use is not known. Times are in 1/4096ths of a second.
- Flags seen in use: 0x20 hidden until it fires, 0x80 turns to what it aims at, 0x100 mana for each shot, 0x800 a guard post,
  0x2000 not on the Traps tab, 0x8000 not unlocked by the cheat (0x505B30). 0x2000 or 0x8000: not in the game settings' trap list
  (0x548CA0).
- The world finds a type by number (vtable + 0x160, 0x50D8C0) and by place (+ 0x170), in a table as long as the list.

## A trap being placed [verified in the assembly]
- 0x4C3860, thiscall (player, x, y, type): asks whether the tile will do (world vtable + 0x24C, 0x509430: the player's own
  claimed floor, no room, no door or trap), takes the price, makes the trap (0x4B7C10, unfinished: + 0x10C bit 0x20), adds it to
  the Workshop's list (player + 0x219) and the unfinished things (player + 0xA21). 0x4A96D0 finishes it.
- The cursor asks the same test every frame (0x40B4F0, the held type at interface + 0x13E8). Nobody tells the test the type.
- A trap keeps the turn it was made on at + 0x103 (its idle effect moves it on, if it has one).
- Its turn (0x4A84E0) removes it when its tile is no longer its owner's.
- The player's availability of a type is 0x4BAE30 (1 no, 2 to be researched, 3 yes).
- A slip of the game's: the settings' trap rows leave out the types with the flags above, but row n's state goes to type n
  (0x50CAE9), so Jack In The Box's row changes type 12. A row after the stock ones would change type 13, so types mods add have
  flag 0x8000 and no row.

## How an added type works [tested in game]
- The list is merged as objects' is (mod-objects.md): KeeperForge2\cache\Traps.kwd, and copies of lists levels carry.
- Hooks: 0x4C3860 and 0x40B4F0 remember the type so that the hook of 0x509430 can ask the mod about the tile; when the mod wants
  it finished at once, it is taken out of the Workshop's lists as when an unfinished one is sold, and finished. 0x4BAE30 answers
  yes for added types (a Workshop is needed to place any trap), and no to the computer's keepers (0x4FFD80), who choose by
  chance among what they have and cannot know where it belongs. The mod places it for them with `IModGame::PlaceTrap`, which is
  0x4C3860 as for a person: the Christmas mod melts a computer keeper's ice one sheet at a time, when it has a Workshop and
  1500 gold (its active computer player: player + 0x10FA; its gold: + 0x7E; rooms of a type: 0x4C5FD0).

## Fire, poison, gold, effects (IModGame) [verified in the assembly]
- A creature on fire (+ 0x469 turns left, + 0x46B whose) only has flames (effect 88 three times a turn) and a sound; the damage
  comes from whatever lit it. Poison (+ 0x45D turns, + 0x45F damage a turn, + 0x461 whose) takes health each turn. 0x48E160
  counts both down. BurnCreature sets both [written, not tested in game].
- Gold: 0x4BA420, thiscall (player, amount, count only, x, y): into the Treasuries and the Heart, the rest falls on the tile.
- An effect: world vtable + 0x38C, thiscall (world, effect, player tag, position, angle, made).
