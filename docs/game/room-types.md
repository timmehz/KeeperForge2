# Room type records and custom rooms (research, 2026-11-24)

Groundwork for rooms added by mods (as creature-types.md is for creatures). Steps 1 to 3 below and the no-code file are
written (RoomRegistry.cpp, ModContentFile.cpp; docs/api/mods.md), not built or tested in game yet.

## Rooms.kwd (section 0x78) [verified: a script over the stock file]
- 26 records of 0x41F bytes. A room's type is its place in the list from 1, also at +0x392. Its terrain id is at +0x394.
- The game's converter 0x56DFD0 (thiscall (out, file record)) [verified in the export] copies: the name (+0, 32 chars),
  11 art resources of 0x54 bytes (+0x20, +0x74, +0xC8, +0x11C, +0x170, +0x1C4, +0x218, +0x26C, +0x2C0, +0x314, +0x3C7, the
  same size as a creature's), a dword at +0x368, 16 bit values at +0x374, +0x376, +0x378, +0x37C, +0x37E, and bytes from
  +0x392. What the 16 bit values and later bytes mean is not known yet [unverified].
- The world's room data (0x486 bytes each, from 0x4EAB70) is a list sized by the records read (world + 0x15B8 adds each
  list's count, 0x51EE40; array at world + 0x15B4, 0x51E2C0). Lookup 0x50D0B0 is by place (type - 1), clamped to the count.
  Room data + 0x43D flags (bit 0x80: shown on the side panel's Rooms tab), + 0x43F cost [reference: Flame name], + 0x44E
  the terrain id (0x50B550 finds a terrain's room type by walking every room for it).

## Terrain.kwd (section 0x6E) [verified]
- 41 records of 0x228 bytes, id at +0x1D6. No field points back to a room: the link is only room -> terrain.
- The world's terrain data (0x1CC bytes each) is an array of (count + 1), indexed by terrain id (world + 0x15A4, count at
  + 0x15A8, 0x51E2C0 and 0x51EB30). So a new terrain's id must stay within the count: the next id after the last.

## What a room does: the per-type handler table [verified in the export]
- 26 entries of 0x29 bytes from 0x6A1EC8 (type 1): the type byte, six function pointers (+1 .. +0x15, 0 for none), then
  four dwords (+0x19 .. +0x25). Hero Portal (25) has the Portal's (3) functions.
- Read in 12 places (two, 0x4E3993 and 0x4E8F48, with edx for ecx, found 2026-12-03), all the same code: the room's type (room + 0x18), "test al, al; jbe none; cmp al, 0x1A; ja
  none", then "lea eax, [eax + ecx*8 + 0x6A1E9F]" (type * 0x29 + 0x6A1E9F): at 0x4E39EA, 0x4E3E00, 0x4E44BE, 0x4E4B23,
  0x4E585A, 0x4E6CAC, 0x4E6CEC, 0x4E6D2C, 0x4E9003, 0x4E905D. A type past 26 gets no entry (no behavior, no crash).
- Plan: a larger copy of the table, the ten displacements pointed at it and the ten "cmp al, 0x1A" raised to the last
  type; an added room's entry is a copy of the room it was copied from (borrowed behavior), later the mod's own functions.
- Not covered by the table: code that tests room type numbers directly (creatures' jobs, for one) [unverified: where].
- What the function slots are, by the function around each of the ten places [verified in the export; names from Flame's
  mapping, reference]: + 0x15 the room's tick (0x4E4B00; a result of 0 ends the room's turn there, before its usual work
  0x4E7CD0; Treasury's is tickTreasury, Casino's the Casino tick), + 9 a size change (0x4E4480), + 0xD damage (0x4E5650,
  thiscall (room, amount), from 0x4E5300, the heart's code and level scripts), + 0x11 set up again (0x4E3DD0, from the
  room reset loop 0x4EC424, after the room's objects are refreshed by 0x4EF6C0), + 5 clean up (0x4E39C0). Each is called
  thiscall with the room alone, and only when not 0. + 1 is the room's start-up, called when it
  is made (0x4E3993, in the room's set-up 0x4E3800): a Hatchery's (0x4DE060) sets when its next egg comes. The four dwords are returned
  by small readers (+ 0x19 0x4E6C90, + 0x1D 0x4E6D10, + 0x21 0x4E6CD0) and + 0x25 is used by a creature function
  (0x4E8DA0); what they mean is not known.
- Step 4 (written): an added room's five slots go to KeeperForge2's dispatchers, which run the mod's RoomEventFn and then,
  unless it returned false, the copied room's function from that slot.
- A room object: type + 0x18, owner's tag + 0x1D, size in tiles + 0xA7, first tile + 0x2D (x, y bytes), its tag + 4.

## Step 5: added rooms counted as the room they copy (written 2026-11-25, not built or tested)
- Besides the handler table, the game compares room types in many places [verified in the export]: 87 comparisons with a
  fixed type ("is it a Heart", "a Lair", "a Prison"...: creature jobs and states, the player's treasury and lair code, the
  interface, the computer player) and searches by a type given (the player's rooms walked from player + 0x36, next room
  + 8): counts 0x4C5FD0 (34 callers), 0x4C6E70, 0x4DCE30, tiles of a type 0x4C6EB0; a random room of a type (shared random
  number) 0x4C6460 (findRoomOfType, 39 callers), 0x4C6860, 0x4C6CF0; the nearest of a type 0x4C6510, 0x4C6610 (14
  callers), 0x4C6750, 0x4C6A00, 0x4C6AE0.
- A script over the listing found 115 comparisons of room + 0x18, each "cmp byte [reg + 0x18], imm8", "cmp byte [reg +
  0x18], r8" or "cmp r8, byte [reg + 0x18]" with a conditional jump right after (the PNG loader's two left out); they are
  Game::Address::RoomTypeComparisons. No comparison of the room code's own tile merging (0x4ED1A0 and on) is among them.
- KeeperForge2 (RoomRegistry, MapTypeComparisons) replaces each of those that tests equality (je, jne) with a jump to a stub
  of its own: the type is read, mapped to the copied room's type through a table when the object is a room (its vtable
  0x66DB7C, so other data at + 0x18 stays as it is), compared as the site did, and the site's own jump taken. Where the type
  is compared with another type (a search), the exact type matches first, so a search for an added room's own type still
  finds it and a search for the Library also finds its copies. Random and nearest searches pick among them with the game's
  own logic and shared random number, so every machine picks alike.
- Types taken into a register first (2026-12-03) [tested in game]: a copied Hatchery had no pens [user], as the code
  that places a room's objects (0x4EDFC0) switches over the type. A script over the listing found 141 reads "mov r8, [reg +
  0x18]"; 96 of them are Game::Address::RoomTypeReads, among them "is this tile's room of type T" (0x453A20, and with an owner
  or ally 0x4539B0), "is this a middle tile" (0x454110), the floor's height (0x4545C0), the nearest room of a type (0x4C6510,
  0x4C6610, 0x4C6750, 0x4C6A00, 0x4C6AE0), gold rooms and the rooms' own drawing (0x443F20, 0x444F10). Each jumps to a stub that
  reads the effective type for a room object and runs the instructions the jump replaced; a search compares the exact type first.
  Left exact: joining tiles into rooms (0x44F5D0, 0x450770, 0x450840, 0x4EC900, 0x4EF1F0), removing and splitting (0x4C5DB0,
  0x4ED7B0), script and interface messages, what a creature remembers of the room it walks to (0x471460, 0x471A70), the
  handler table's own.
- The line about a room in the text bar (0x4E9250, room vtable + 8) is one text a type, the name written in it, with an "owned"
  from 0x4C5FD0 [verified in the assembly]. With the types mapped a copy had its original's name there and the two counted each
  other [user]. RoomRegistry hooks both: in that line a room has its own name (room data + 0x443) and counts its very type only
  [tested in game].
- Our own code asks RoomRegistry::BehavesAs for a room's type: the Hatchery's eggs, chickens and pen order, the possession actions
  and the Mercenary Portal.

## Name, description and price (written 2026-11-25, not tested in game)
- The record's 16 bit value at +0x378 is the price per tile [verified: a script over the stock file, Treasury 200 up to
  Temple 3000, in step with the game's prices]. SetCost and content.yml's cost write it.
- +0x374, +0x376, +0x37C and +0x37E hold text ids. +0x376 and +0x37E have the same id in almost every stock room (the
  Library 2440 in both): the name, shown in the game settings' room list and the tooltip [verified in game: a
  description written there showed in that list]. +0x374 (one more, 2441 for the Library) and +0x37C (2175) are
  descriptions [unverified: which one the side panel's help shows]. SetShownName writes +0x376 and +0x37E,
  SetDescription +0x374 and +0x37C.
- The in-game panel draws a room's text through the text formatter 0x62D6F0 as well as the lookup: it reads the text
  table with no check of the id, so a mod text id there crashed until ModTexts hooked it too [verified in game].
- Text ids: the game's text lookup 0x62D960 (thiscall (manager, id)) answers from the text manager (pointer at 0x741550)
  and gives none for an id at or past its count (manager + 8) [verified in the export]. KeeperForge2 hooks it and answers
  ids from 0xF000 with mods' texts, made into the game's text form by its own converter 0x553B20 (cdecl (wide text, out,
  size)) the first time each is asked for, and kept as the game keeps its texts: a word with type 1 and the length (with
  the zero) in bits 8 and up, the text, zeros to a whole word, then a zero word; the lookup's own code checks the type
  and the end word and gives entry + 4 [verified in the assembly]. Only one hook of the lookup can exist (HookManager), so
  ModTexts owns it and GoodPlayer's Create Dwarf names are a filter in it. A room record only gets a mod text id when the
  hook is in: a record naming an id the lookup cannot answer crashed the game's text drawing (the game settings' room
  list) [verified in game].
- Mana: a player's mana is at player + 0x82 and its most at + 0x10EA; the game's income 0x4C10E0 keeps it between 0 and
  the most [verified in the export]. IModGame::AddMana does the same.

## A room's look
- The meshes and textures a room is built of, and how a mod gives a room its own: docs/game/room-meshes.md.

## Building it in game [verified in the export]
- The side panel's Rooms tab (window 0 of ActivePanel_Rooms, list button tick 0x410990, choice 0x410AE0) walks the
  places 1 to the number of room types (world vtable + 0x9C, 0x508E20: world + 0x15BC), asks for the room in each place
  (+ 0xA8, 0x50D150: the room data whose byte + 0x466 equals the place; its type, data + 0x44D, or 0 when none), skips
  those the player cannot have, and shows those with room data flag 0x80 [verified in the export].
- That place is the room record's byte + 0x3C2 (the converter copies it, 0x56DFD0) [verified: the stock values are 1 to
  26, each once, in the in-game tab's order: Lair 1, Hatchery 2, Library 3, Training Room 4, Treasury 5, Workshop 6,
  Casino 7, Guard Room 8, Wooden Bridge 9, Prison 10, Torture Chamber 11, Stone Bridge 12, Graveyard 13, Combat Pit 14,
  Temple 15, Portal 16, Dungeon Heart 17, then the gates and the rest 18 to 26]. Tested: a copy that kept its original's
  place did not show on the tab at all (the search stops at the original, and no room had the last place). Added rooms
  now get the next place after every other room's (RoomRegistry), and content.yml cannot set it.
- Availability: each player has a sorted list of 9-byte entries { type, state (int), int } (player + 0x5A, count + 0x56),
  one per world room type, made with state 1 (not available) at the player's set-up; 0x4BAB20 (thiscall (player, type))
  reads it. A level's Variables set states, so an added room in a stock level stays at 1. RoomRegistry hooks 0x4BAB20 so
  an added room at state 1 takes its original's state for that player, in the campaign only (below).
- The setters [verified in the export]: rooms 0x4BAAD0, traps 0x4BAC80, doors 0x4BADE0, keeper spells 0x4BAF40, each thiscall (player,
  type, state) ret 8 on the player's sorted list of 9-byte entries (counts at + 0x56, + 0x5E, + 0x66, + 0x6E; the rooms' list at
  + 0x5A, the others' 4 bytes after their counts [unverified]); a type the list does not have is left alone. States: 1 not
  available, 2 to be researched, 3 available (finished research sets 3). The world's set-up gives every keeper all four lobby lists in skirmish and multiplayer
  (0x50CA8D, 0x50CACA, 0x50CB0A, 0x50CB46), so they win over the level's own. IModGame::SetAvailable calls these setters
  (written, not tested).
- The game settings' room list (skirmish and multiplayer) [verified in the export]: the lobby keeps it as 5-byte
  entries { type, state, ... } (GameCfg pointer 0x75AEC3, count 0x75AED7; the front end's copy from + 0x30CB7, its rows
  from + 0x30CD3, count + 0x30CF3, the options screen's tab 2); the world's set-up (0x50C800, in play modes 2 and 3,
  for every keeper) gives each entry to the room setter 0x4BAAD0 (thiscall (player, type, state): the list at player
  + 0x5A). An added room has its own row there. So in skirmish and multiplayer its own state stands (2026-11-30): the
  fall back to its original's made a vault switched off in that list follow the Library [user].
- The side panel's room button, right click (0x4118B0 [reference: Flame name CButton_handleRightClick], raw bytes in our
  export, read by hand): it finds the button's room type (0x410AE0), sends player action 0x72 (0x422600; its handler
  0x513EB0 only checks level script triggers of kind 0x35) and calls 0x415F00 (thiscall (button, type); also from the
  keyboard handler at 0x405C76), which moves the view to the player's next room of that type, keeping the last one at
  button + 0x12A [verified in the export]. Its four room type comparisons (0x415F5F, 0x415F89, 0x415FC9, 0x416007) were
  among the mapped ones (step 5), so right-clicking the Library also went to Arcane Vaults [user]. They are left exact
  now (Game::Address::RoomTypeComparisonsExact): each button cycles only rooms of its own type.

## Plan agreed with the owner (1 to 5 and the no-code file written 2026-11-25)
1. Registering rooms and terrains (ModContent.h Rooms(), copy of a stock room under a new name, its own terrain), merged
   Rooms.kwd and Terrain.kwd as for creatures, levels' own lists, the editor.
2. Borrowed behavior (the handler table above).
3. Building in game (panel, availability, saves).
Also a no-code file per mod (rooms and creatures). ModCheck hashes mod DLLs and data folders' editor files; such a file
must be added to that hash.
