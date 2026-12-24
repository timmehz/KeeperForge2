# Parts mods add to the game's meshes (IModMeshes)

How a mod puts something on a creature or any other mesh (the Christmas mod's Santa hats), and the animated mesh format it
needs. Written 2026-12-02, tested in game 2026-12-03.

## How it works
- A mod asks in Initialize for meshes by name (`api->Meshes().OnMesh("Imp*", ...)`). After every mod has loaded, ModMeshes
  goes through Data\Meshes.WAD's names, reads each mesh asked for (a mod's or Flame pack's loose copy, else the archive's),
  hands it to the callbacks, and writes those that got a part to KeeperForge2\cache\meshes\Meshes. The game searches that
  folder before every other (ModData, docs/api/mods.md), so it loads them as it loads any mod's mesh.
- They are made from the player's own files at each start (files already the same are not written again), so a mod ships
  none of the game's meshes. Files an earlier start made and this one did not are removed.
- Only the look changes: an animation keeps its frames and its events, so it plays the same in multiplayer.
- A part is a sprite of its own with a material of its own: 256 corners and 255 triangles at most.

## Animated meshes (KMF kind 2) [verified in the loader 0x57DAD0 and the blend 0x57E5B0; read back from all Imp and Dwarf files]
- As a still mesh (docs/game/room-meshes.md), with ANIM in place of MESH. Its HEAD: the name, then the sprite, frame,
  position and key counts, whether it goes round (1) or stops at its end (0) [the meaning from which files have it], the
  centre (3 floats), the radius, the cube's half size (a float), and the number of detail levels.
- The SPRS chunk holds the sprite heads, the sprites, then ITAB, GEOM and VGEO. A sprite is its material's number, a POLY
  chunk (every level's triangles) and a VERT chunk: 18 bytes a corner, u and v, the normal, then the position's number (a
  still mesh has the number first, and neither chunk header). A corner has one normal for all frames.
- GEOM: the keys, 5 bytes each: x, y, z packed in 10 bits each (x highest; 512 is the middle, 511 steps to the cube's half
  size) and the frame it is for, counted within its 128 frames.
- ITAB: for each 128 frames (frames / 128 + 1 tables) the first key of every position. VGEO: for every position, a byte a
  frame to add to it. The place in a frame is that key blended with the next one by their frames.
- The radius is a tight sphere around every position of every frame. The shadow painter (0x5855E0) sizes its picture by it,
  so a part that reaches outside has to make it larger [verified code; what happens otherwise was not tried].
- Triangle counts are kept in one byte a level, corner numbers in one byte.
- A sprite's float is the mean of how much texture a unit shows over the mesh's radius [worked out from still meshes: within
  a few percent].

## How a part is lit (ModMeshLook) [verified in the material loader 0x57D390, 0x57C420 and the state setter 0x589250]
- A material in the file is its name, its textures, flags, a brightness, a shininess and an environment map. The game finds
  a material it has by the name alone, so two looks of one texture need two names.
- The brightness is light of the surface's own, 1 for its texture's full colors whatever the level's lights do. Stock
  files that use it (torches, lava, special boxes) also have flag 0x80, which the loader does not look at.
- Flag 4 is light added to what is behind (source and destination both one, no depth written), at full brightness. Every
  stock "#ADD#" texture has it. Black shows nothing.
- Flag 1 blends by the texture's transparency, 0x40 adds the environment map.

## The reinforced wall (CLAIMED WALL) and the Christmas lights
- One mesh for every side of every reinforced wall: x from -0.5 to 0.5, its face at y = -0.5 looking to -y, top z = -2, foot
  z = -1. Its texture runs from x = 0.5 (u = 0) to -0.5 and from the top (v = 0) down [verified: the mesh].
- The stock floors, claimed, dirt and rooms', are flat at z = -1 (the Hatchery's is higher and the Workshop's has things on
  it) [verified: the meshes].
- The lights (2026-12-02) [tested in game]: 3D bulbs on a wire (Bright), a sheet of glow 0.012 in front of the
  wall and one 0.015 above the floor (Glow). First they were painted on the Brick texture: hardly noticeable [user], as
  dark as the wall, and on everything else that uses Brick (spike traps, a few walls of the Training Room, Workshop and
  Crypt). Lights of the game's own were not used: several for every wall tile would be far too many.

## Meshes drawn on tiles (IModMeshes::OnTile) [tested in game]
- The tile drawer makes every piece of every tile in view again each frame (0x43C310). Pieces that are one whole tile go
  through the engine interface's + 0xF4 (0x59A050: the tile's x and y, the mesh's number, a turn of 0 to 3, a color, flags, a
  scale and a tint) [verified in the assembly]. The dirt path's floor is such a piece: terrain 3's first mesh, ROCK FLOOR,
  never turned, so every dirt tile looks the same [verified: 0x43E860's last part, the stock record].
- ModMeshes hooks it: after a piece whose mesh a mod asked about, it makes the mesh the mod names for that tile the same way,
  with the same color and tint. A mesh's number comes from its name with 0x57EF30, which adds a new name; the file is read
  when it is first drawn. A name with no file is never handed over.
- The list of mesh names is at *(0x766A6C), 0xC bytes a name, and how many it holds at 0x766A60 [verified in the assembly].
  A tile mesh's number is kept and used again while the list still has that name at that number, so a frame does not search
  for each tile's.
- 0x57EF30 (cdecl (name, load now, 1, kind)): for a name it does not know it adds an entry and, with "load now" set, reads the
  file at once (0x57D270); otherwise the file is read when first drawn [verified in the export]. IModMeshes::Preload uses "load
  now" so a mod's frames do not stutter (Tycoon's rides; not tested yet).
- A tile the player has not seen is drawn with other meshes, so nothing is drawn on it.
- Rock is different: its sides ("ROCK WALL", one piece for each that shows, turned) and its top ("ROCK TOP") are also what unseen
  tiles are drawn with [verified: Terrain.kwd, 0x43E320, 0x43E860]. `ReplaceTile` (the mesh in place of the game's, turned as it
  was) asks only about seen tiles (tile + 9 bit 0x20, or + 0xB bit 0x40). Rock smoothing goes by the tile, so it shapes the new
  mesh as it does rock.
- Material flag 1 with a texture that has transparency makes a see-through surface (the ice sheet) [unverified in game].
- The Christmas mod's snow drifts use it: pieces with three levels of snow at each corner (80 combinations that are not bare,
  two of each), the level of each corner of the map worked out from its place. Along an edge a piece's height depends on that
  edge's corners alone, so any pieces put together by their corners join without a step [checked over all of them].

## Finding a creature's head [measured over every stock file]
- All of the Imp's files have the same 96 positions in the same order, all of the Dwarf's the same 119. Files with something
  more in them (the horn, the bottle, the chicken) have its positions first and the rest moved along; the Dwarf's dance and
  torture have fewer (no axe or shield), off the end.
- The head moves as one piece: its points fit the standing pose (Imp-PoseFrame, Dwa-PoseFrame) turned and moved, to about
  0.001 of a tile, up to 0.006 in a few Imp files. The Christmas mod finds it by the distances between its points.
- Creatures stand on z = 0, up is -z, and face +y. An Imp is 0.36 tall, the Dwarf 0.45.

## A new model for a creature (Horny as Santa, 2026-12-02) [tested in game]
- Horny's record (Creatures.kwd) names REA3_* meshes: 17 files with the standing pose REA3-PoseFrame. All have the same 206
  positions in the same order (26 more for the gem in REA3_PickUpGem2, 4 and 5) and six sprites: ReaperLegs, ReaperBack,
  ReaperTorso, the face (one material with three textures, ReaperFace, ReaperFaceSmile and ReaperFaceSmirk) and the scythe twice
  (ReaperSchythe, its blade see-through) [measured over every file].
- There are no bones in the files, but groups of positions keep their distances to each other over all animations: 16 groups
  fit the pose by a move and a turn to 0.005 on average (head, upper arms, hands and feet to 0.001) [measured]. The new model's
  corners go with one to four of them, blended. The shoulders slide up to 0.07 over the chest, which a coat does not hide, so most
  of that is taken back.
- The old sprites are removed (RemoveParts), their positions kept. The CTRL chunk (12 entries in his files) was left as it is; its
  entries are small numbers, not sprite numbers as far as seen [unverified].
- A part's positions only get a key where they do not move evenly (within a step of the 10 bit positions, at most 32 frames apart),
  as the game's own files do; parts that look alike share a material.
- The same way Horny can stay himself and only be dressed up (hat, lights, candy cane): the parts are added, and just the
  "ReaperSchythe" sprites removed [tested in game].
