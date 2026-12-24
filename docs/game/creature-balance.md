# Creature balance

Runtime/Source/CreatureBalance.cpp. Two session options (the host's values in
multiplayer, [session-options.md](session-options.md)), both on by default. Not
tested in game yet.

## Slow creatures faster (`slow-creatures-faster`)
- Walk and run speed live in each creature type's live data: + 0x5B4 walk and
  + 0x5B8 run, 32 bit, a game turn's distance (the record's speed / the global
  settings' + 0x40, copied by 0x492320). Movement reads them each time, so a
  change reaches every creature of the type at once. [verified]
- Type data + 0x63A is the creature's size, not a speed (a dead end). [verified]
- Stock speeds (Creatures.kwd, tiles a second): most walk 0.7 and run 1.26; Bile
  Demon and Stone Knight walk 0.4; Knight, Giant, Black Knight, Guard and Royal
  Guard 0.5; Warlock, Troll, Salamander, Wizard, Thief and Monk 0.6. [verified]
- At each world setup (level start and saved game load), the speed most types
  have is found among all types (mods' included), and every type below it gets
  half of the difference added, walk and run separately. A Bile Demon walks 0.55,
  a Knight 0.6, a Warlock 0.65. Faster types are untouched.
- What was written is remembered per type, so a second setup on the same data
  (a saved game loaded without the data copied again) does not add twice, and the
  option off puts the game's own values back.

## Ranged damage by level (`ranged-level-damage`)
- Melee damage (0x494D00) is the type's + 0x5C4 at level 1, else that times the
  global settings' + 0x117 table (16 bit percent by level, at + 0x117 + level * 2)
  / 100. [verified]
- Shots: + 0x13D is the damage (from the shot data's + 0x37, or the casting
  creature's spell at 0x49846F), + 0x145 the caster's tag (16 bit; a creature
  writes its own there when it casts). [verified]
- Damage is dealt by the area handlers (0x4AC3C0, fastcall shot, a switch on the
  shot data's + 0x6B: 1, 2, 3, 4, 8) and the direct hit (0x4AC420, thiscall shot,
  target, owner tag, ret 8; doubled when + 0x165 is set). All read + 0x13D. [verified]
- Both are hooked: when the caster is a creature (its vtable) above level 1, the
  shot's damage is multiplied by the same percent as melee for the call, then put
  back. Shots from traps, keepers' spells and creatures gone since keep the game's
  damage. Nothing is stored, so it is the same on every machine.
