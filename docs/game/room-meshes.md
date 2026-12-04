# Room meshes and textures (research, 2026-11-26)

How a room's look is made of meshes, the mesh file format, and how a mod gives a room meshes and textures of its own.
Used by the Arcane Vault sample (KeeperForge2_Mods/ArcaneVaultMod/Art/make_art.py builds its art from scratch).

## Which meshes a room uses [verified in the export]
- The room record's third art resource (offset 0xC8, the name in its first 64 characters) is the base name of the room's
  meshes; in the world's room data it is at + 0x19C. The record's byte + 0x395 (room data + 0x469, + 0x452 of the room's
  own data) is its tile construction, which decides how many meshes are loaded and how they are named (0x4EACC0).
- Construction 5 (Lair, Hatchery, Library, Training Room, Treasury, Workshop, Guard Room, Torture Chamber, Casino) loads
  ten meshes, the base name with 0 to 9 after it (the counter is pushed for "%s%d" at each of the ten loads, checked in
  the assembly). The other constructions load other counts: 4 for 2, 9 for 3 and 9, 15 for 7, 3 for 4, 16 for 12, and
  the Dungeon Heart (8) also its "Dungeon Destroyed" pieces [verified in the export; what each count's pieces are is
  not looked at].
- Each mesh is loaded by name with the art resource's type byte (+ 0x50 of the resource, 4 for a mesh) and flags (+ 0x40,
  0x20000 for the stock rooms) through the resource manager.

## What the ten pieces of construction 5 are [reference: OpenKeeper's room builder; checked against the stock meshes]
- 0 to 3: quarter floors, each a half tile square centred on its quarter. 0 is on the room's edge, 1 on an outside
  corner, 2 on an inside corner (the two neighbours there are room, the diagonal is not), 3 inside the room. One quarter
  of a tile is chosen by its neighbours and turned to face the right way.
- 9: a whole floor tile, used when all eight neighbours are the same room.
- 4, 5: the two halves of a wall's end; 6: the half beside it; 7 and 8: the middle of a wall, taken in turn.
- In a piece's own coordinates [verified: the stock pieces' positions and normals]: a tile is 1.0 wide, floors are at
  z = -1 and up is -z (walls reach -2). Wall pieces face +y: the halves stand at y = -0.25, the middle pieces at
  y = -0.5. A floor piece's room edge is its -y side; an outside corner's edges are -y and +x; an inside corner's open
  corner is at -x, +y [reference: from OpenKeeper's turns, not seen in game yet].
- The stock floor quarters 0 to 3 share one texture in four parts (x along u, y along v, v = 0 at -y) [verified].
- The Library's bookcases are not part of these meshes: they are objects (below).

## The room's objects [verified in the export and the stock file]
- Record bytes + 0x39A to + 0x3A1 (room data + 0x46E) are object ids the room uses: the Library has the Book Case (64)
  first and the Library Book (58) fourth, the Graveyard its four tomb stones, the Workshop its work bench among others.
  Object ids are an object record's byte + 0x35A in Objects.kwd. They go on to room data + 0x431
  (0x56E2AC, 0x4EAE13). The first three are for the room's middle tiles, one object a tile (0x4EE053 on), the fourth on is a second
  group for others (0x4EE7BC on). The Arcane Vault puts the Temple Candlestick (111) in the Library's Book Case slot [tested].
- The Library's rules know the Book Case by its number: 0x4E11A0 gives room for twice as many books as there are, and books stand
  on middle tiles (0x4E1AC0, at most two a tile), so a copy with another object there refused every book while Imps were still sent
  to it, over and over [user]. RoomRegistry makes that count the room's own first middle object [tested in game].
  Creatures study at Book Cases and Library Books (0x4E1ED0); a copy without Book Cases has only the latter [verified].

## Meshes.WAD [verified: our own reader over the stock file]
- "DWFB", version 2; at 0x48 the number of files, where the names are and their size; 40-byte entries from 0x58: a hash,
  the name's place and length, the data's place, its packed size, its kind (4: packed), its size, then unused words.
- Packed data: a short header (2 bytes, or 5 when bit 0 of the first is set), the unpacked size in 3 bytes (high byte
  first), then a stream of commands, each a flag byte: four forms copy 0 to 3 new bytes and then repeat bytes from
  earlier in the output (distance and length packed in the flag and 1 to 3 following bytes), one form copies 4 to 112
  new bytes, and its largest values end the stream. Every stock mesh we unpacked came out at exactly its stated size.
- Names end in ".kmf". A mod gives a mesh as a loose file, data\Meshes\<name>.kmf in its folder (docs/api/mods.md).

## The mesh file (KMF) [verified: every field below read back from the stock Library meshes]
- Little endian. Every chunk is a 4-letter tag and a 32-bit size that counts the whole chunk, its 8 bytes included.
- "KMSH" (its size is the whole file), a 32-bit version (17 in the stock files), then "HEAD" with the kind (1 a still
  mesh) and a second word (1).
- "MATL": the number of materials, then one "MAT2" each: its name (a zero-ended string), the number of textures and
  their names (zero-ended), 32-bit flags, two floats (brightness, shininess) and an environment map name
  ("DefaultEnvMap" in the stock meshes).
- "MESH" holding "HEAD": the mesh's name, the number of sprites (one per material used), the number of positions, the
  centre of its bounds (3 floats), the radius around it (a float), and the number of detail levels (16).
- "CTRL": a count (0 for room pieces) and that many pairs of words.
- "SPRS": first one "SPHD" per sprite (a triangle count for each detail level, the vertex count, and a float the game
  uses for its texture detail; about 1 over the sprite's radius in the stock pieces), then one "SPRS" per sprite: its
  material's number, each level's triangles (three vertex numbers of one byte each, so at most 256 vertices a sprite),
  then its vertices (18 bytes: position number, u and v as 16 bits where 32768 is 1.0, and the normal as 3 floats).
- "GEOM": the positions, 3 floats each.
- Triangles turn the other way from their normal: for a triangle a, b, c, the cross product of b - a and c - a points
  away from the vertices' normal.
- Lower detail levels in the stock meshes drop triangles (and add vertices of their own); giving every level all the
  triangles is allowed by the format.

## Animated meshes
- Creatures and moving objects: docs/game/mod-meshes.md.

## Textures [verified in the export]
- A mesh material's texture is looked up by its name in the game's texture list; when it is not there, 0x59A3C0 asks
  the EngineTextures file list (resources 0x758340 + 0xD98, the same list mods' data\EngineTextures folders join)
  whether name + ".png" exists, and the engine's loader (0x43E0F0) opens it through 0x554000, which adds each image
  extension of its table (0x6BC200: ".png" first) to a name that has none. So a mod's texture "ArcaneVault_Floor" is
  the file data\EngineTextures\ArcaneVault_Floor.png [verified in game: files named ArcaneVault_Floor0.png were not
  found and the missing-picture placeholder showed].
- Animated textures (0x59C020) are name0, name1... (up to 32 frames), each name<frame>.png when not in the list: the
  stock bump map textures (BumpWater0.png...) are of that kind.
- Those PNG files are loaded by the game's own PNG reader (it has libpng), as the stock bump map textures in the game's
  Data\EngineTextures folder are. The art patch switch (0x75AF6C) that allows it is always on: the command line reader
  sets it at its end.
- At most 255 pixels a side, so 128 for a square texture: a texture handle keeps its width and height in one byte each
  (+ 0x40, + 0x41). A 256 pixel PNG came out as size 0 and was painted whole into a surface made for that, overrunning
  memory; the game crashed later when it was freed (starting a game from the lobby) [verified in game]. KeeperForge2's
  PNG loader hook now shows its placeholder for anything larger. The Arcane Vault's textures are 8-bit RGB PNG files,
  64 or 128 pixels square [verified in game: they load].

## The Rooms tab picture
- The room's picture on the Rooms tab is its first art resource (record + 0x20, e.g. gui\rooms\dark_library; image type
  1, scale 0x1000 in both directions). It is a texture as a mesh's is (above; mod-textures.md), so a mod's picture is
  data\EngineTextures\<name>.png, drawn at the panel's own size [verified in game: the vault's ArcaneVault_Icon.png, 128
  pixels square].

## Not done yet
- The second art resource (a number, a cell of the editor's RoomIcons sheet) is still the Library's.
- (Objects of a mod's own: docs/game/mod-objects.md.)
- Whether the "_DECAY" second texture the stock walls name matters (the vault's materials name one texture each).
