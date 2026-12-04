# What the game says about the tile under the hand

`IModEvents::OnTileText`, TileTexts.cpp (2026-12-02). Tested in game 2026-12-03.

- Two functions, both fastcall (player interface), each writing a wide text of at most 0x200 characters at 0x740780 and giving 1
  when there is one [verified in the assembly]:
  - 0x42D4A0: the short name beside the cursor (caller 0x42E590). For a tile its terrain's name, text id terrain data + 0x18D.
  - 0x42D1F0: the line in the panel's text bar (caller 0x42E140). For a tile 0x455450, thiscall (tile, text), a text by terrain
    id, some with numbers in it (gold left, a wall's strength).
- What is under the hand is at interface + 0x1068 (tile x and y at + 8 and + 0xC, kind at + 0x1C, tag at + 0x20). They take, in
  this order: nothing for no tile, "not seen" for an unseen one, a creature, object, door or trap that has a text, the tile's
  room, the tile.
- What the text was about goes to interface + 0x10BE (16 bit): a tag, 0x1000 for an unseen tile, x + y + 1 for a tile. The mod's
  text replaces the game's only in the last case.
