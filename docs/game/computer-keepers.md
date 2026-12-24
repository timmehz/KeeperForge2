# Computer keepers: heart defense, beaten enemies, prisoners

How computer keepers (the game's computer players) defend their Dungeon Heart and what they do with enemies they beat,
and what KeeperForge2 changes (Runtime/Source/ComputerKeepers.cpp, called from the computer tick hook in GameFixes).
The game's own computer player code is described in game-fixes.md ("Computer player ..." entries).

## The game's side

### Threat response
- [verified] The computer's threat response (0x4FE0B0) drops, one creature a pass, the first creature of its list that
  passes its tests: not a worker (type data + 0x686 bit 1), not data flag 0x4000, not answering a Call to Arms
  (0x4888C0, which says yes for every creature while the keeper's Call to Arms is out), 0x45A6D0 with 0, more than half
  its health, state table byte (0x6DA8C6 + state * 0x19) not 7 or 3, state kind (0x478050) not 0x16, not held, state not
  0x4C, not in states 0xD1 or 0xFF to 0x101 (0x48F350). It never asks whether the creature is already at the threat,
  so a creature standing there is lifted and dropped again, pass after pass.
- [verified] The drop itself (0x4FE860..0x4FE8AD): the keeper readies the creature (0x4BFBD0, thiscall (player,
  creature), state 0x4B and its action stopped), takes it (0x4BC500), checks it is held (0x4BCAE0), and drops it
  (0x4BC710, thiscall (player, int position[3], u16* direction) ret 8). The hand: tags at player + 0xB2, count + 0x1BF
  (byte), room + 0x1C0.
- [verified] 0x48E6A0 (thiscall (creature, player tag) ret 4) is whether a player may lift a creature: not unconscious,
  its type liftable (data + 0x686 bit 2), its owner (or the Prison holder for prisoners), not in states 0x4C or 0xC1.

### Call to Arms
- [verified] A keeper's Call to Arms: player + 0x76 bit 4 while it is out (the creature idle 0x4778E0 reads it), its
  tile at player + 0x13A, + 0x13C (16 bit), its object's tag at player + 0x138.
- [verified] The computer casts its own (0x4FECE0) as spell 3 through CastKeeperSpell at its attack place (+ 0x4E,
  + 0x52), only while + 0x4F3 (turns it waits after an attack, counted down by its tick) is 0, and sets its flags' bit
  0x80. 0x4FEFC0 takes it back when its timer (+ 0x4EF) runs out or too few enemies or own creatures are near: action
  kind 0x3F through 0x50E5C0 (thiscall (world, action) ret 4, the handler by the action's kind at + 0xC), with + 0 the
  object's tag (player + 0x138) and + 0x10 the player's tag; its handler (0x5136E0) has the player lift that object
  (0x4C09F0 with 6). It then sets + 0x4F3 to + 0x4EE * 4.

### Knocked out enemies and bodies
- [verified] A creature at no health is knocked out (0x48B770): state 0xD8, creature + 0x3E6 bit 0x200000 (the flag the
  worker searches test), health set to a sixth of its most.
- [verified] Creature + 0x3F7 ("high priority body", 16 bit, bit number - 1 for each player number) decides whether an
  Imp takes an unconscious enemy to the Prison: the worker search by tile (0x46D810) takes only enemies on its keeper's
  land that carry its keeper's bit (task kind 0xD, the Prison found with room for one); unmarked ones are never taken.
  The computer's events (0x4F9B90 when it has a Prison, 0x4FA000) set or clear that bit on every enemy creature by its
  "imprison" chance (+ 0x4C3), drawn again at each event.
- [unverified] That an unconscious creature left alone dies in the end: its health is set when it is knocked out, and
  the health change (0x490120, thiscall (creature, amount)) still adds to it but returns early for unconscious creatures,
  before the knock out test.
- [verified] Dead bodies: a list from the thing whose tag is at 0x6F2548 (its + 0x12 the first body, a body's + 0x10 the
  next; + 0x132 set while carried). The Graveyard's search (0x46D3C0) takes bodies on its keeper's land (tile owner) when
  the keeper has a Graveyard (task kind 0xC).

### Prisoners
- [verified] The computer's prisoner step (0x5006D0, thiscall (computer, budget) ret 4) picks one prisoner of a random
  Prison (room + 0xA, next + 0x238) and, by its level setting + 0x4B6 >> 28 & 3, drops it into the Torture Chamber (1),
  Combat Pit (2) or Temple (3), or leaves it (0). Its own creatures held there go to a Lair. It skips a creature with
  less than 301 at + 0x46D once the game is past turn 300.
- [verified] Heal is cast on a creature by its tag: the computer (0x50361D) and the player's action (0x513340) call
  0x4BBA40 (may it be cast) and 0x4BBF90 (the cast), both thiscall (player, spell, tag, flag) ret 0xC; world vtable
  + 0x250 says which spells take a creature. The cast refuses Heal on a creature at full health. The cast at a place
  (CastKeeperSpell) is for the other spells; our earlier prisoner heal used it and was refused every time in game.

### The room planner
- [verified] The planner (0x4F93B0) takes the first type of its room order (computer + 0x4C6 to + 0x4D4, then types 16
  and up) that is available (0x4BAB20 gives 3) and that 0x4C6460 (at 0x4F940C) says it has none of, passing over
  types 3, 5, 8, 9, 0x11, 0x16 and + 0x98 & 0x7F. A second loop (0x4F94A6) does the same for types still to research.

### Choosing a job, and a dig to a place
- [verified in the assembly] The computer's job is a state (flags >> 22 & 0xF). In state 0 its tick calls the planner
  (0x4FC690, called only at 0x50111F), unless it may not build (+ 0x96 bit 1) or 0x4FAEF0 found an attack.
- [verified in the assembly] A dig to a place, as to a neutral Portal: + 4 set to 0, the target at + 0x72, the start at
  + 0x76 (16 bit x and y each) and the flags & 0xD1FFFFFD | 0x11C00000: state 7 (plan the dig, 0x4FDC50) with sub state
  4, which leads back to state 0. The place must be in its build area (+ 0x12 left, + 0x16 top, + 0x1A right, + 0x1E bottom).

## What KeeperForge2 does

### A job that never ends [written, not tested]
- [verified] Building a room (state 3, 0x4FD2B0) stays on a tile until it can build there, and the dig plan (state 7) returns
  while few dig marks are free; neither has a limit. In an Endless Keeper game (2026-12-23) a computer chose its second room at
  turn 377 and chose nothing more in 26 minutes. [unverified: which tile, and why its Imps never made it ready]
- Now a job (states 2, 3, 5, 6, 7) with the same tile and target for 240 seconds is ended as the game ends one (state 4), and
  the way it looks for a room's place (flags >> 8 & 3) is turned. Its log line names the tile and the workers it has left.

### Digging through a blockade [written, not tested]
- [verified: the .kld files] In the game's own maps most Dungeon Hearts stand in a closed ring of 24 Reinforced Walls; others
  have 1 to 4 openings. A computer whose Imps and rooms start outside that ring may never open it (Endless Keeper,
  2026-12-23: only the heart's own 25 tiles could be reached from it after 26 minutes, until it was broken into).
- Every 10 seconds a computer keeper with a worker looks for its rooms and creatures that cannot come to its heart over open
  floor. The one that takes the fewest tiles, 3 at most, gets them marked for digging (action 0x28, as the computer marks its
  rooms). Earth, gold and its own walls only; not an enemy's walls or land. Again after 60 seconds if still cut off.

### A dig a mod asks for (IModGame::DigComputerPlayerTo) [written, not tested]
- The planner's call goes through ours: a waiting dig is started there in place of that one choice, from the keeper's open
  floor nearest the place. Forgotten after 60 seconds, at a level's start and when a game is loaded.

### Heart defense (replaces the 8-tile response of Flame issue 102)
- Once a second the area is made: the Dungeon Heart room's tiles (its tile chain from room + 0x2D), then up to 3
  steps over tiles that are not solid (terrain flags + 0x17B bit 1), so water and lava count and rock, earth and walls
  stop it. A diagonal step needs both tiles beside it open.
- An enemy in it: a creature of a player that is not the keeper or its ally, placed, awake, and not held in anyone's
  Prison or pit (+ 0x3CB 0).
- While there are any, the computer's Call to Arms goes to the open tile of its own nearest the heart (spell 3 through
  CastKeeperSpell; another Call to Arms of its own is taken back first with action 0x3F and its bit 0x80 cleared), and
  every creature that can fight and is outside the area is dropped into it, at most 8 a second, onto the keeper's open
  floor nearest the enemies (never water, lava, Prison, Torture Chamber, Temple or Combat Pit). A creature dropped is not
  lifted again for 3 seconds. The tests are the threat response's, but a quarter of its health is enough and the Call to
  Arms test is left out.
- While defending, + 0x4F3 is kept at 2 or more, so the computer casts no Call to Arms of its own and starts no attack.
- After 5 seconds with no enemy in the area (or with its heart gone) it stops, and takes its Call to Arms back if it is
  still at the heart.
- The game's own threat response still runs for events, but finds nobody to drop while the Call to Arms is out
  (0x4888C0).

### Knocked out enemies
- Each tick, after the computer's own tick (whose events draw the marks again), every knocked out enemy on the keeper's
  land keeps the mark of its fate: Prison (the keeper's bit set) or Graveyard (cleared, so no Imp takes it; it is left
  to die). The fate comes from a number 0..99 made from the synced seed when it was first seen, its tag and the keeper:
  below 50 the Prison when the keeper has both rooms; only a Prison, always the Prison; only a Graveyard, always the
  Graveyard; neither, the game's own marks stay. The number is made again after loading a save.
- Once a second one worker (an Imp, or a Dwarf with Dwarf workers: any creature whose type has the worker flag) is dropped
  beside the first body that needs one, in this order: the keeper's own knocked out creatures on its land, when it has
  a Lair or the creature a bed (the second loop of 0x46D810 carries them to their bed or a Lair with room, to heal;
  not held, + 0x3B9 0); then enemies bound for the Prison; then dead bodies on its land (not already in a Graveyard)
  when it has a Graveyard. None when one of its workers is within two tiles. The same body gets no other for
  8 seconds. A worker already walking to a body (states 0x28 to 0x2B, 0xE8 [unverified: which states those are]) is not
  taken.

### Prisoners
- The game's prisoner step runs with + 0x4B6's choice bits cleared for the call, so it only sends the keeper's own
  creatures to a Lair. Enemies in its Prisons each get a number 0..99 the same way: below 50 they go to the Torture
  Chamber (one a second, with the step's own tests), the rest are left to rot into skeletons.
- No Torture Chamber built but one available: those meant for torture are healed (the most hurt below half health,
  every 4 seconds), and the planner's first loop counts every other type as had, so it chooses the Torture Chamber,
  only when the Torture Chamber is in its room order and is not the type it passes over (else it would find nothing to
  build). Not available at all: every prisoner is left to rot.
- The Torture Chamber heal (game-fixes.md, "Computer player heals its prisoners") now casts by the creature's tag too.
- [verified] 0x4BBA40 refuses a keeper spell while it recharges: the turn it was last cast (spell entry + 5) and the
  spell data's + 0x3E (game turns); then its price (+ 0x58) against mana (0x4C1740); then the target rules, two tables
  by the spell data's + 0x76 and + 0x77 (0x5176B0, 0x517730). CastHeal checks the first two itself and says which held
  it back. In the 2026-12-23 test the refusal came 93 turns after the last Heal (mana 2167): most likely its recharge,
  as the heal is tried every 4 seconds [unverified until the next log].

### Who counts
- [verified] Workers: the worker job code (0x468520, its ring searches through 0x468D10 with the tile tests 0x46D810 and
  0x46D3C0) runs for every creature whose type has the worker flag, so a Dwarf (keeper-dwarf-workers keeps the flag on
  the Dwarf's type, GoodPlayer.cpp) is dropped and carries bodies as an Imp does. The searches work outward from the
  worker, so the one dropped beside a body is the one that takes it.
- [verified] Enemies: every player of the world's list (keeper + 0x10FD, set by 0x4B8640 from world + 0x7A) that is
  not the keeper or its ally, so the heroes (the Good player) count in the heart defense, as knocked out enemies and
  as prisoners. The Good player is also visited by its own tag (0x6F254C) should it not be in that list.

## The test map
- Tools/TestMaps/make_test_maps.py (KF2 Auto Test) has a case for each part: heart areas reached over lava (keeper 2)
  and water (keeper 3), heroes walled off near a heart (must not count), weak heroes on keepers 2 and 4's land (Prison
  and Graveyard; Prison only, no Torture Chamber), strong heroes on keeper 3's land (its own creatures down).

## Not yet tested in game
- Seen in the logs of 2026-12-23: the heart's area and the defense starting and stopping, up to 13 creatures dropped into it in
  one defense, a worker dropped beside a knocked out enemy and a new prisoner after it, a worker dropped beside the keeper's own
  knocked out creature and beside a dead body.
- Not seen yet: the Call to Arms at the heart (refused with 0 mana, or not available), a creature arriving in the Lair or a
  body in the Graveyard, a prisoner taken to the Torture Chamber, a Heal that the game took, a job given up, a blockade dug
  through, a dig for a mod. The log lines: "Computer keepers: player N defends its heart: ...", "... put its
  Call to Arms at its heart.", "... stops defending its heart (...)", and first-time lines for each part.
