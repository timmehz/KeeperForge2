# Object types mods add (IModContent::Objects)

Things of a mod's own standing on the map (the Christmas mod's snowmen). Written 2026-12-02, tested in game 2026-12-03.

## The game's object types [verified in the export]
- Objects.kwd is section 0xF0 with 145 records of 0x37E bytes: the name at 0, art resources of 0x54 bytes from 0x20 (the
  first is the mesh, its kind at + 0x50: 5 a still mesh, 6 an animated one), flags at 0x344, its number at 0x35A.
- [unverified] The height in 1/4096ths of a tile at 0x32C (the values go with the meshes' heights).
- The world makes its type table as long as the lists it was given (0x51E54D, 0x11D bytes each) and keeps it in number order
  (0x521650). World vtable + 0x184 says whether a number has a type and + 0x188 gives its data, both by looking for the
  number from its place in the list down, so types past 145 need no change anywhere.
- What a type does is mostly tested by its number (chickens, beds, the heart...), so a copy under another number has only
  what its record says. The Lavatory (51) has nothing but its look: flags 0x10000, no state.

## How KeeperForge2 adds them (ObjectRegistry)
- As creature types and rooms: the game reading Data\editor\Objects.kwd gets KeeperForge2\cache\Objects.kwd with the added
  records at the end, and a level with its own list (...Objects.kld or ...Globals.kld) gets a copy with them too. A type's
  number is its place in the list of the level being played, so a mod asks for it each time.
- `IModGame::AddObject` calls the game's own maker, 0x4B7A90, thiscall (world + 8; type, owner's tag, position, object **),
  then sets the way it is turned (object + 0xF4, 0x800 a full turn), as the game does with a bed [verified code]. It gives 0
  for a type that is not there.
- Objects are part of the simulation and of saved games: a mod may only add them from game turns, the same on every machine,
  and a saved game with a mod's object in it needs that mod to load: without it the load stops at the object, as its type does not exist
  [verified in the export, 0x4B65E0; not tried in game].
- The world's objects are a list with the newest first (things' collection, world + 8, + 4; the next older one's tag at
  thing + 8): a new one goes in front (0x4B4A10), the save writes the oldest first (0x4B6040), and the load makes them again
  in that order, with the tags they had (0x4B65E0) [verified in the export]. So the last of a type in it is the oldest, on
  every machine and after a load; `IModGame::RemoveOldestObject` takes that one away with the object's own removal (vtable
  + 0x30). [tested in game]
- Not done yet: the level editor does not list them.
