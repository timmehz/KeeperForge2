# Creatures turning into others at a level

Asked for by Scorpio (KeeperKlan Discord, 2026-12-19), as KeeperFX's GrowUp does for Dungeon Keeper 1. The game has nothing like
it, so KeeperForge2 swaps the creature for a new one. Code: Runtime/Source/CreatureTransform.cpp. [tested in game, 2026-12-19: a Warlock became a Wizard and the mod's Hatchling a Drake at
level 2, each with the level-up effect; the Wizard went on fighting]

## For mods
- content.yml: `creature.<Name>.transform: <creature> at <level>` (docs/api/mods.md). Either side by name (the game's or one a mod
  added before the line) or number; the level 1 to 10.
- Code: `ICreatureRegistry::SetTransformation(type, atLevel, intoType)` (ModContent.h), added at the end of the interface so mods
  built before it still work.
- One rule a type. A rule that leads back to its own type (A into B, B into A, or longer circles) is refused with a warning.
- Rules are kept by the shared creature list's ids and turned into the ids of the list the game read for the level
  (CreatureRegistry::LevelType), as a level with its own creature list gives added types other ids.
- The showcase is KeeperForge2_Mods\CreatureTransformMod: Warlock into Wizard at 2, and its own Hatchling (a Firefly copy) into
  its own Drake (a Salamander copy) at 2.

## How the change is made
- Before each game turn (ModApiHost::BeforeGameTurn, before mods' callbacks) every creature of every player is looked at in the
  game's order; one whose type has a rule and whose level is at or above it is changed. Nothing local (no clock, no random
  number), so every machine changes the same creatures on the same turn.
- Only a free creature changes: on the map (ThingPlaced is not 2, so not in a hand), not possessed (no player's + 0x134),
  not held in a prison (+ 0x3CB is 0) and with health above 0. Others are tried again each turn.
- The new one is made as the game makes a reborn creature (0x487C70) [verified]: 0x4B78D0 on the world's creature list with the
  type, the owner's tag and the position (IModGame::AddCreature), then 0x48B120 once a level up to the old one's level.
  0x48B120 (fastcall, the creature) raises the level by one up to 10, scales its most health, plays the level-up effect 0x153 and
  a sound, and returns the level [verified].
- Its health is the old one's share of its most health times the new one's most. Most health: the type data's + 0x692 (16 bit)
  at level 1, else the global settings' + 0xE1 table (16 bit percent by level) times it / 100, as 0x48B120 works it out [verified].
- The old one is taken off as the level editor deletes one (IModGame::RemoveCreature): no death, body, sound or counts. If that
  fails, the new one is taken off again, so there are never two.
- Not carried over: experience toward the next level (the new one starts at 0 of its level), the name, spells being cast,
  the creature's job and mood. [unverified: how the computer player and the creature's room counts take the swap; to be seen
  in testing]
