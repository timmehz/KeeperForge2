# Creatures with more than three spells

Mods give creatures spells with `AddPowers` (ModContent.h) or a `spells` line in content.yml (docs/api/mods.md), up to a hundred with
their own, and change a creature's own three and its special abilities. CreatureSpells.cpp, ported with changes from Scorpio's "10
creature powers", by permission. Nothing in the game is changed unless a mod changes a creature's spells. [tested in game; the host's
limit in multiplayer not yet]

## How the game keeps them [verified in the assembly]
- A type's data has three places for spells at + 0x5E1, 0x13 bytes each, and how many are used at + 0x789. The loader (0x4935CC)
  skips empty ones. A place: byte 0 the spell (CreatureSpells.kwd by place from 1), 1 the level it comes at, 2 the delay in game
  turns (32 bit), 6 the place it is cast from (x, y, z), 0x12 bit 0 play the animation.
- 0x4943F0 (thiscall (data, place), ret 4) gives a place, or an empty one past the count. Everything goes through it.
- A creature keeps when it last used each, three 32 bit game turns at + 0x41B; + 0x427 is the melee's. Twelve places read or write
  them by number.
- Four loops go over a creature's spells up to a fixed 3: 0x45ABFA, 0x45CE52 (the AI's choice), 0x46526B, 0x4F2FCD.
- The AI keeps the spell it chose in the top four bits of creature + 0x529 (the low four are the kind of attack), so up to 15 fit. Written
  at 0x45DE66, 0x45DF9F (choosing a target) and 0x45AC97; 0x45F6DD to 0x45F7B3 and 0x45FC5B to 0x45FD8B save and put back the same
  one. Read at 0x45A5FE (its range), 0x45FB70 and 0x46001C (ready), 0x45FB96 and 0x460042 (casting), and with the time after that.
  The casting state itself keeps a 32 bit number at creature + 0x399.
- A type's two special abilities are bytes at + 0x673 of its data (in its record + 0xF46), and how long their key is held at + 0x675 (0 for
  every stock creature). 1 pick up workers, 3 turn to bat, 4 fly, 5 hypnotise, 6 disguise, 7 pray, 8 pick locks, 9 fear attack.
  Key 5 (0x40FA90) does something for 1, 3, 6, 7 and 9 of the first, key 6 (0x40FDA0) for 5 of the second.
- The choice (0x45CC6E to 0x45CE5D): of the ready attack spells, the one with the lowest last use plus time to recharge (0x4F7AB0).

## What is changed
- A type's own three are changed first (`spell.1` to `spell.3`), then come a special ability's spell and the added ones. The places
  in the type's data are filled first, the rest are given by the hook on 0x4943F0. An added spell is cast as the type's last own
  one is (from where, delay, animation); a type with none casts from in front of its head, with no animation.
- The spells are put in before a game turn whenever the level's data does not hold them (a new level, a loaded game).
- The times past the third are kept by KeeperForge2, by creature, and are not in saved games: after loading, those spells are ready.
- The choice for creatures with added spells leaves the recharge out, so ready ones take turns; or at random, from the game's seed,
  the turn, the creature and the place, so every machine picks the same.
- The loops end at the most spells any type has.
- The AI's choice past the 16th is kept whole by KeeperForge2, by creature, and taken while its low four bits are the ones in the
  creature. Not in saved games either.
- `creature_spell_limit` (3 to 100, default 100) is the most a creature has; the host's in multiplayer (row 7 of the lobby's creature
  list, session-options.md).

## Possession [verified in the assembly]
- The interface's chosen spell is at + 0x13D9 from bit 3 up (bit 0 melee, bits 1 and 2 the special abilities). The number after the
  last spell is Group: 3 in the game, 12 here (eight places), as 10 and 11 are the spells on keys 5 and 6. Five bits, so it is the place in the page.
- The action (0x514830) has the number in data3's top four bits but reads it with a signed shift, so 8 and up came out negative.
  Ours reads them unsigned. The page (0 to 9) is in four bits the reader leaves out, as angles are 11 bits: the top ones of data1 and
  data2, and data3's 25 and 26. So all machines get the same spell, and the page itself is only the player's.
- The interface looks spells up by place at 0x40BE48 (aim), 0x40FA3D and 0x40FA54 (choose), 0x421629 and 0x421646 (icons), 0x421679
  (recharge) and 0x4104F8 (ready). The page is added there.
- The page goes back to the first when the creature is left.
- Pages are filled from the learned spells only, so each but the last shows ten. Places counted with unlearned ones left page 1 short (the
  Warlock's own come at levels 1, 2 and 8). The interface's place is turned into the real one at the lookups above, and the action gets the
  real one. When a spell is learned while possessed, the chosen one stays chosen. [not tested in game]
- The game's keys: 1 melee, 2 to 4 the first three spells, 5 and 6 the special abilities, 7 Group (the key table in the settings,
  actions 6 to 12). They are compared from 0x4058D3 on, melee's first.
- Ours go by the icons shown: 1 to 4 (the keys of actions 6 to 9) choose the first four, Shift with 1 to 7 the fifth to the eleventh.
  Melee is the first icon of the first page and not on the others, then come the page's learned spells. Turning away from the first
  page with melee chosen chooses the first spell there. [tested in game]
- Ctrl with 1 to 0 turns to page 1 to 10 when the creature has more than one, with a line in the chat.
- A special ability that is a spell (`special.1`, `special.2`): its key chooses that spell and the page stays. The interface has it as place 10
  or 11, and the action gets its real page and place. Its icon is where the game draws the abilities, at the right edge (x esp + 0x1C less
  + 0x28, y + 0x4C, one icon's height + 0x2C apart, in 0x420D10). It is also among the creature's spells, so the AI uses it.
- A lightning spell (shot type 0x1E: Mistress Lightning, Fairy Lightning) does nothing without a target: the action skips the cast
  (0x515362) but still stores the time, so it recharges. The target comes from the ranged search (0x515520): within about 9.5 tiles
  and in front. Other spells fly straight on without one. [verified in the assembly]
- The icons are in a row, 136 of the 2560 wide layout each (0x42184C ends the loop): the possession eye, melee (0x421460 to 0x42161A),
  then one for each spell of the page. The game leaves a gap for a spell not learned yet; ours are the learned ones only, so there is none.
