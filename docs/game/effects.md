# Spells, shots, effects and particles mods add

`IModContent::CreatureSpells()`, `Shots()`, `Effects()` and `EffectElements()` (ModContent.h), or `spell.`, `shot.`, `effect.` and
`element.` lines in content.yml (docs/api/mods.md). EffectRegistry.cpp. [tested in game with VoidOrbMod]

## The chain
A creature's spell names a shot, the shot names effects for each thing that happens to it, and an effect names up to eight effect
elements, the particles. Each is a record in its own list and named by its id. So a projectile with a look of its own is a copy of
all it should differ in, from the element up.

| List (Data\editor) | Section | Record | Id at | Ids | Stock |
|---|---|---|---|---|---|
| CreatureSpells.kwd | 0xA0 | 0x10A | 0xE6, byte | 1 to 255 | 41 |
| Shots.kwd | 0x104 | 0xEF | 0xBE, byte | 1 to 255 | 65 |
| Effects.kwd | 0x10E | 0xF6 | 0xB8, 16 bit | 1 to 65535 | 370 |
| EffectElements.kwd | 0xFA | 0xB6 | 0xA0, 16 bit | 1 to 65535 | 596 |

[verified: the files and the game's converters 0x56A560, 0x56E690, 0x56AFE0, 0x56B570]

## No limit of types in the game [verified in the assembly]
- The world makes its spell and shot tables as long as the lists (counts at world + 0x1618 and + 0x1628, shots 0x76 bytes each at
  + 0x1624, kept in id order by 0x521810). A shot's data is found by looking for its id from its place down (0x50E1E0).
- The bridge does the same with effects (0x94 bytes each, 0x440720, 0x4407D0) and elements (0x4F each, 0x4405A0, 0x440640).
- What a shot does is its record's: damage, process (0xC7), what it collides with, and so on. Only two numbers are tested: 0x1E
  (Lightning Shot: 0x4986E3, 0x515287, 0x51535C; it strikes its target at once, and without one nothing is cast) and 0x2B (Disruption,
  0x4ADC5B: it kills). KeeperForge2 makes those four places see a copy as the original while its process is the original's.
  [written; not built or tested]

## An effect id with no record crashes the maker
[verified in a crash, 2026-12-16] The world's effect maker (world vtable + 0x38C, through 0x50E490 to the bridge at world + 4, then
+ 0x10) looks up the effect's data (bridge vtable + 0x184, by id) and reads its + 0x5F without testing it (0x440494), so an id with
no record crashes the game. The Vampire mod asked for 418, 431 and 435, effects from Scorpio's own modded Effects.kwd; the stock
one has 1 to 370. IModGame::AddEffect now looks the id up first and refuses one with no record, with a warning in the log.

## Live ones do have a limit
[verified] Things in the world, creatures and shots alike, have tags up to 0xFFF, so 4095 at once; effects and particles on the
screen have a table of 4096 (0x6D6458). When it is full nothing new is made. Not changed here: adding types costs none of it, but an
effect making very many particles does.

## Records
All have the name (32 characters) at 0 and an art resource of 0x54 bytes at 0x20 (its file's name first; a spell's is its icon's).
- Spell: the shot 0xE7.
- Shot: speed 0x94 (tiles a game turn, 12 bits of fraction), damage 0x98 (for shots that are not for damage it means something
  else), lifetime 0xBC (16 bit, game turns). Effects, 16 bit each: flying 0xAC, start 0xAE, end 0xB0, timed 0xB2, hit wall 0xB4, hit
  lava 0xB6, hit water 0xB8, hit thing 0xBA. Shots it turns into, a byte each: end 0xBF, (0xC0 the timed one's delay,) hit wall 0xC1,
  hit lava 0xC2, hit water 0xC3, hit thing 0xC4. Damage type 0xC5, collision 0xC6, process 0xC7, attack category 0xC8, sound
  category 0xC9 (32 characters). [offsets verified; the fields' meanings from the stock records' names, and speed, damage and
  lifetime also from where a shot is made, 0x4AAC90; the rest reference: OpenKeeper]
- Shot and effect: light 0x74 (x, y, z, radius, flags that add 256 to a color, red, green, blue, as a creature's).
- Effect: lifetime least 0xBA and most 0xBC, fade 0xBE (percent), next effect 0xC0, end effect 0xC2, hit wall 0xC4, water 0xC6, lava
  0xC8, its elements' ids eight times 16 bit at 0xCA, elements a game turn 0xF3. [offsets verified; meanings from stock records
  (Explosion: next Firering, end Explosion sputter) and reference: OpenKeeper]
- Element: speeds 0x80 to 0x8C, size least 0x90 and most 0x94 (times the art's own, 12 bits of fraction), growth 0x98, lifetime least
  0xA2 and most 0xA4, a color it is multiplied by 0xAE (three bytes). [the same]
- Art kinds (creature-types.md): 2 a sprite with transparency, 3 a sprite added to what is behind it. An animated one (flag 4) is
  <name>0 on, each a PNG file in EngineTextures when the game has none of that name.

## How KeeperForge2 adds them
- As the other lists: the game reads KeeperForge2\cache\<list>.kwd with the added records at the end. A level with spells or shots
  of its own (...CreatureSpells.kld, ...Shots.kld or ...Globals.kld) gets a copy with them too. Effects and elements are always read
  from the shared lists.
- Ids are given when a record is added and are the same in every level, because other records hold them. When a level's own list
  uses such a number for something else, the mods' ones are left out of that level, with a warning.
- They are part of the mods check (the DLL or content.yml), and of the simulation as far as spells and shots go: a saved game with a
  mod's shot flying in it needs that mod.
- The level editor lists added spells and effects with the game's own. A level that uses one needs the mod.
