# Mods changing the game's textures (IModTextures)

How KeeperForge2 lets a mod draw over the game's own textures as they load (ModTextures.cpp, ModApi.h's IModTextures), and
the texture names the official Christmas mod uses. Written 2026-12-02, tested in game the same day:
floors, tops and Brick came through at 64 and 128 pixels, 32 bits a pixel.

## Where the pixels can be changed [verified in the export]
- A texture is known by a handle: + 0 its surface (null while not loaded), + 0x24 its number in the texture names (a
  pointer at 0x792D44, 0xC bytes an entry, the name first), + 0x18 the next smaller copy's handle, + 0x3C flags.
- 0x590EC0, fastcall (handle), loads a handle's surface when it has none. It names the cached copy "<name>MM<n>" with n
  the low 3 bits of + 0x3C, so those bits are which size of the texture the handle is (0 the largest; the reading of n as
  the size level is ours, from the name and the + 0x18 chain).
- The surfaces it makes are usually compressed copies, decoded only when painted. The texture cache placing (0x5941B0)
  loads a handle when its surface is null, then paints the surface into a cache page with 0x590450, thiscall
  (destination; source, x, y) ret 0xC. That paint is the one place where a texture's pixels are plain and in the cache,
  so it is where KeeperColors (docs/game/keeper-colors.md) and mods change them. The scaler's work surfaces (pointers at
  0x792D48 + 1 and + 5) are painted with it too while a texture is resized; what lands there is painted again into the
  cache, so changes are made on the cache only.

## How KeeperForge2 does it
- ModTextures owns two hooks: the paint (0x590450) and the handle load (0x590EC0). The load notes which handle each
  surface belongs to. After each paint into a cache page, the painted surface's handle is looked up (and checked: its
  + 0 must still be that surface), which gives the texture's name and size level.
- KeeperColors' recolor runs first (it used to own the paint hook), then the mods' callbacks whose name pattern matches
  (case ignored, * and ?), in mods' load order.
- The painted area is handed to the mods as 8-bit red, green, blue, alpha, rows from the top, and written back in the
  page's own format (2 or 4 bytes a pixel, by the format's masks; bits outside the masks kept). Nothing is written back
  when no callback changed a pixel.
- Each copy (each size) is handed over on its own, so a mod draws in 0 to 1 across the texture to get the same picture at
  every size.
- Only the look changes: the textures play no part in the simulation, so this is safe in multiplayer.
- [unverified] Whether every texture the game draws reaches the cache through this paint (KeeperColors' recolor, which
  works this way, is tested on claimed floors and wall tops only), and whether the texture cache is emptied between
  games: a mod's change is made when a texture is painted, so it lasts for as long as the cache keeps it.

## Texture names the stock meshes use [verified: read from the stock Meshes.WAD's materials]
- Dirt path floor (ROCK FLOOR): T_Rock_Floor2.
- Claimed floor (Claimed Floor): T_Claimed_Path1, 2, 3, 4, 6, T_Claimed_Path2_64, T_Claimed_Good, T_Claimed_Neutral.
- Reinforced wall (CLAIMED WALL): Brick, with Brick_DECAY3 its damaged look. Its top (Claimed Top): T_Claimed_Top0, 1,
  2, 4, 5, 6 and T_Claimed_TopNeutral.
- Earth (ROCK TOP, ROCK WALL, Rock Corner): T_Rock_top2, T_Rock_top3, T_Rock_wall, T_Rock_wall2, T_Rock_corner,
  T_Rock_top; tagged for digging: T_Rock_tagged.
- Gold and gems: T_Gold_Top, T_Gold_Top3, T_Gold_Wall, T_Gold_Tagged, T_Gems_Top, T_Gems_Wall, T_Gems_Tagged.
- Impenetrable rock (both its top and its sides): T_Impen_Rock, T_Impen_Rock2.
- Water and lava beds: T_Water_Bed0 to 3, T_Lava_Bed0 to 3.
- Imp: impfrnt and impback. Dwarf: DWARFfrnt and DWARFback.
- A wall's texture has v = 0 at the top [verified: CLAIMED WALL's mesh, docs/game/mod-meshes.md].

## The Christmas mod (KeeperForge2_Mods/ChristmasMod)
- Snow on T_Rock_Floor* (only frost while its 3D snow drifts are on, docs/game/mod-meshes.md), T_Claimed_Path*, T_Claimed_Good, T_Claimed_Neutral, T_Rock_top* and
  T_Claimed_Top*: noise that repeats at the texture's edges (so tiles join), settling on the lighter parts first, with a
  frost, blue edges and sparkles on a fixed grid.
- Its Christmas lights were painted on Brick at first; they are parts of the wall's mesh now (docs/game/mod-meshes.md).

- Reinforced wall tops get little snow (snow_walls, 20) and none where the texture is strongly colored: with 80 the keeper's
  trim could not be made out [user].
- Its Santa hats are in docs/game/mod-meshes.md, its snowmen in docs/game/mod-objects.md.
- Gold and gems get no snow: with it they could only be told from rock by their light [user].

## Pictures of the panel and the menus (ReplacePicture, ModPictures.cpp, 2026-12-02, panel 2026-12-03) [tested in game]
- The panel's pictures in a level (icons, portraits, spells, weapons) are textures: the engine's loader (0x59A6A0, kind 1) makes a
  material with the picture's name, and the texture maker 0x5924A0 has 0x59A3C0 resolve that name, in the texture file or as a
  loose PNG, before it looks for a texture already made [verified in the assembly]. KeeperForge2 hooks 0x59A3C0: for a name a mod
  replaces it reads the game's texture's size from the texture file and gives the name of the mod's PNG made to that size.
- Other pictures are files: the front end loads them with 0x5540B0 and 0x554240, which like the loader of loose PNG textures
  (0x43E0F0) open the file with 0x554000, cdecl (file, file manager, name, kinds) [verified in the assembly]. It tries the name with each ending of the
  kinds asked for, ".444" (the game's own 16 bit format) before ".png", through the EngineTextures list. So a mod's PNG of the same
  name as a ".444" would not be found first.
- KeeperForge2 hooks 0x554000 too: for a name a mod replaces it opens the game's picture, reads its size with its reader (0x5B6BE0),
  writes the mod's PNG at that size into KeeperForge2\cache\pictures\EngineTextures, and opens that. The log has the sizes at debug.
- Of Horny's pictures only his 64 by 64 icon came through 0x554000, at the level's start; the panel kept its own [log, user].
- The game gives its PNG reader (libpng 1.0.2, made at 0x5B5F52 and 0x5B60D6) one function (0x5B6740) for errors and warnings
  alike, and it ends the reading: a PNG libpng only warns about does not load [verified in the assembly]. With an sRGB chunk it warns
  of any gAMA but 45000, and Windows' encoder (and programs using it) writes both, with 45455. So the PNG files the swap made
  showed the placeholder [log, user]; they keep only IHDR, IDAT and IEND now. Mods' own PNG files are best saved without them too.
- The level editor's Creatures tab shows a replaced icon as well.
- 0x5540B0 looks for pictures of creatures by a list in the exe (0x66C5D8 on), the panel by the creature's record (icon
  0xC44, portrait 0xD40, weapon 0x1027), the same names. Records are left alone: the game adds up their bytes to compare them.

## Words in texts (ReplaceWords, ModTexts.cpp, 2026-12-02) [tested in game]
- Plain texts come from the lookup 0x62D960, which gets a changed copy. Texts with arguments are read by the formatter 0x62D6F0 from
  the list itself, as a row of parts: a word with the kind in its low byte, 0 the end, 1 a text of the length above it (and zeros to
  a whole word), 3 with that many words after it, 2, 4, 5 and 6 alone [verified in the assembly]. A changed copy stands in the
  list for that one call.
