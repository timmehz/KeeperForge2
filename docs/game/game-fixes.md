# Game fixes (bugs in DK2 itself)

The Flame and Ember projects fix many of the game's own bugs. Each one is
taken here as a fact, verified in our export of DKII-DX.exe, and written from
scratch (GameFixes.cpp, CreatureFixes.cpp). Status per fix:
- **done**: implemented (each still needs an in-game test unless marked);
- **todo**: fact noted, not yet verified/implemented;
- **covered**: already handled by another KeeperForge2 feature;
- **skip**: a feature or option rather than a bug fix, or not applicable.

## Done
- **Several network adapters (LAN games)** [verified code, not tested]
  [reference: Flame multi_interface_fix] The network library (WEANETR.dll)
  finds this machine's address when it makes a socket (0x10005D90 area): its
  own name from gethostname, then 0x10005C20, which calls gethostbyname and
  takes the first address. The same 0x10005C20 also looks up a host name typed
  on the TCP/IP screen. The host's socket
  (port, SOCKET, IPv4: 10 bytes at the service + 0x571) is copied into its
  game description at the service + 0x1D6 (description + 0x50, at 0x10001E5C
  and 0x1000220C). The description goes out as packet kind 6 (0xB0 bytes:
  0xBF, 6, a 12-byte header, then the 0xA4-byte description from the service
  + 0x186) in answer to a session query (0x10002341, and the listen thread)
  and every 5 s to a typed host (0x10005A80); every send goes through
  0x10005E90 to sendto. Joiners connect to the address at packet + 0x62. With
  Wi-Fi and cable, a VPN or a virtual machine adapter, the first address can be
  on a network the joiner cannot reach, so the game is listed but cannot be
  joined. LanAddress.cpp patches the library's gethostbyname and sendto import
  slots (not hooks: the library is its own module): lookups of this machine's
  own name record all its addresses, and each kind 6 packet gets the local
  address sharing the longest prefix with the receiver (Flame counts matching
  bits from the first byte's lowest bit; a prefix is how networks are
  numbered). Broadcast, loopback and 0 receivers are left alone. lan_address
  set to an address puts it first in those lookups instead (Flame's
  flame:myip), so the library binds to it; Flame also applied that to a typed
  host name, which we do not. The game's own lookup (0x55E0C0) only fills the
  "IP:" text on the TCP/IP screen and gets the same answer. Off while Steam
  multiplayer is on: its gethostbyname hands out made-up 10.x addresses and
  those games go through Steam.
- **Crash loading art (pixel converter reads past a row)** [verified code and
  crash log] The game's pixel converter 0x5FC460 (thiscall (destination,
  source, count) ret 0xC, called through 0x5D2860) walks a row from its last
  pixel back to its first and reads each source pixel as 4 bytes. For a
  3-byte-per-pixel PNG the last pixel's read takes one byte past the row.
  The PNG body reader (0x5B6560 area, called from the art loader 0x5540B0)
  converts each decoded row from a buffer of exactly width * 3 bytes, made by
  the game's allocator 0x5B75F0 (cdecl (size), 0 for size 0, else the C
  runtime's malloc 0x637BB0). When that block ends at the last byte of a
  memory page the read faults. Seen as an access violation at 0x5FCB80 with
  ESI 3 bytes before a page end, count 64 (a 64-pixel-wide picture), right
  after a screen mode change. 0x5B75F0 is hooked to ask for 16 more bytes
  for every block; its blocks are freed with free (0x6341B0), which does not
  care. Widescreen's engine heap already pads its own blocks for the same
  converter.
- **Screen capture keys (shared keyboard)** [verified code, not tested] Every
  DirectInput device's wanted cooperative flags start at 5 (exclusive and
  foreground, 0x5DCB40); only a full screen mode change (0x5BC280, event 7)
  asks for 6 (shared) for the keyboard (input system + 0x58) and 5 for the
  mouse (+ 0x5C), or 10 for both windowed. An exclusive keyboard keeps keys
  from other programs while the game is in front, which fits the user's report:
  Lightshot and other capture tools did nothing while the game was focused, and
  worked when it was not. 0x5DCBE0 (thiscall (device part, int* result) ret 4,
  called only by 0x5DCCD0, which then acquires) hands the flags to DirectInput;
  it is hooked to turn exclusive into shared for the keyboard only. The mouse is
  left as it is. [unverified] That this was the whole cause.
- **Stuck modifier keys** [verified code] 0x5B2A50 returns the modifiers held
  (1 Shift, 2 Ctrl, 4 Alt) from the game's own keyboard state. It now only
  counts a modifier Windows also says is held. The log says the first time this
  drops one. Replaces the Shift, Ctrl and Alt part of the todo "Keyboard state
  after alt-tab" below.
- **Side panel at level start** [verified code] The tab click 0x416C20 (cdecl
  (button id, panel, interface)): with Shift held it pins the panel (count at
  interface + 0x5F, one place per panel at + 0x60..+ 0x63), and 0x417310 then
  gives every open panel an equal share of the side panel's width. Level setup
  (0x419B15) calls it with button id 0 for Creatures (panel 4), so Shift seen at
  that moment pinned Creatures for the level. Setup now clears the pins and
  ignores the modifiers. Shift + click still pins by choice.
- **The Warlock's bed not lit up** [verified: assembly, mesh files; tested in game]
  The thing the player points at (or the possessed creature aims at) is lit by drawing
  its mesh again with a highlight look. 0x43B220 sets that up with 0x4B45B0, thiscall
  (thing + 0x44; look, 0, see-through too), ret 0xC, and 0x59D4B0 turns it into draw flags:
  0x200 for the highlight, 0x600 with the last argument 1. Where a mesh queues its parts
  (0x581583 and, animated, 0x584FC9), a part whose state has 0x1 or 0x20 (see-through)
  gets no highlight without flag 0x400. The game passes 1 only for door and trap type 8.
  Every material of the Warlock's chair has the transparency flag, and no other bed
  object's do (the Dark Angel's and the Maiden's have it on one part of three), so its
  aim worked and nothing was lit. KeeperForge2 passes 1 for that bed (object 27), at
  0x43BF1F. The highlight of a see-through part is sorted one step nearer than the part,
  so it is drawn after it.
- **Crash at a lit up thing that is gone** [verified: crash dump, assembly]
  (tested in game) The level's drawing (0x43B220) lights up the
  thing whose tag is at bridge + 0x34 and reads its picture's resource
  (thing + 0x6C) with no check. Loading a level while another runs (the level
  editor's Test) kept the last one's tag for a frame: with the hand over a
  creature, its place was empty by then (0x43BE7D). At 0x43BE40 a tag not in use,
  or a thing with no picture yet, now counts as none.
- **Workshop build time** [verified] 0x506B50 (done?) and 0x506B70
  (percent) read the build time of item 0 of the manufacture list instead of
  the item being made: the list is a ring of 0x80 items of 0x10 bytes,
  current index at list + 0x801 (0x506930 reads that item, 0x506970 moves
  on), count at + 0x803, build time a word at item + 0. Both are replaced to
  use the current item. [reference: Flame workshop_manufacture_build_time_fix]
- **Computer player threat response** [verified] In 0x4FE0B0 the computer
  drops a creature at the threat only when the threat's tile is not its own
  (`jz` at 0x4FE5AA past the drop when the owner equals the player), but a
  keeper can only drop on its own tiles, so it never defended. The jump is
  inverted. [reference: Flame response_to_threat_fix; Flame says 1.5.1 has
  it the right way]
- **Computer threat total overflow** [verified code] (written, not tested in
  game) 0x4F9B90 and 0x4FA000 (computer player events) work out threat =
  enemy threat * cp +0x4DA / 100 - own threat, as 32 bit, then store it with a
  16 bit write into the response slot (cp + slot * 8 + 0x5A). The sums come
  from 0x4FAC40: per creature, type data +0x698 (threat; Creatures.kwd +0xF12,
  e.g. Black Knight 213, Dark Angel 280, Horny 560) times the level's
  multiplier (DAT_006E4154 + 0x105 + level * 2) / 100. Above 32767 the slot
  wraps: negative means "no threat, pull back" in the response code 0x4FE0B0,
  a small positive means drop one or two creatures. Fits "huge armies treated
  as a few". Fixed: each of the five 16 bit stores of a total (0x4F9F1E,
  0x4F9F85, 0x4FA37A, 0x4FA3B6, and 0x4FEF82, an attack task's own army
  threat / 2) jumps to a stub that clamps to -32768..32767 and keeps registers
  and flags. Stores of 0 (0x4F9F54, 0x4F9FB6, 0x4FA38B, 0x4FA3BD) are left.
  0x4FE0B0 adds or subtracts one creature's threat at a time as 16 bit, which
  cannot wrap from a clamped value. [unverified: the level multipliers' values,
  i.e. how big an army must be]
- **Backstab and North/South combat** [verified code] (one bug; tested in
  game 2026-12-15, by the log) A melee hit's bonus damage is worked out at
  0x4990C4..0x49913F (in the creature's deal-damage function at 0x498E30, a
  vtable entry, not decompiled in our export; ESI the target creature, EDI
  the attacker). The angle comes from 0x65FB54 (cdecl (dx, dy), 0..0x7FF)
  with dx, dy = attacker +0x1A/+0x1E minus target's: 0 for -y, 0x200 for +x,
  0x400 for +y. Values above 0x3FF are folded (0x7FE - a), then / 20 gives
  0..51, and above 15 the damage gets that many percent more. The target's
  facing was never used, so an attacker on the +y side got up to +51%, one on
  the -y side none, east and west about +25% (+y taken as south [unverified:
  map orientation]). A creature's facing is + 0xF4 (Flame's +0xF0 is the same
  field; its offsets are 4 lower than ours): 0x4B2C10 turns it toward an angle
  that callers take from 0x65FB54(target - self) (e.g. 0x46F94C), so facing and
  this angle share one convention [verified]. Fixed: at 0x4990DB ("and eax,
  0xFFFF; add esp, 8", 8 bytes) a stub subtracts the target's facing, so the
  angle is 0 when the target faces the attacker and 0x400 from straight
  behind; the game's fold and bonus then run as before.
  [reference: Flame backstab_fix]
  - The fold's edges [verified in the assembly]: straight behind (0x400) folds
    to 0x3FE, so it gets the full +51%. But 0x7FF, one step from facing the
    attacker, folds to -1, which is 0xFFFF as a word and 0x3FF after the mask:
    the full +51% from the front. The stub now turns 0x7FF into 1 (its mirror).
    [not tested in game]
  - A later, unpublished Flame change (from Quuz, 2026-12-05) folds with 0x800
    less the angle instead, which makes straight behind 0x400, and 0x400 masked
    to 0x3FF is 0: no bonus. Its fix turns 0x400 into 0x3FF. We keep the game's
    fold, where straight behind never reaches 0x400, so that fix is not needed
    here. [reference]
- **No melee bonus (melee-bonus-damage: off)** [verified code; applied
  in game (log), the damage not compared]
  At 0x499122 "cmp eax, 0xF; jle +0x18" skips the bonus (EDX already holds
  the plain damage); with the option off the jle (0x499125) becomes jmp. Set
  at each level start from the session's value (the host's in multiplayer,
  second flags byte, session-options.md). [reference: Flame
  disable_bonus_damage]
- **Network wait spin** [verified] 0x61C090 only returns [this + 0xC] & 2
  and is polled in a loop; it now yields the processor (SwitchToThread)
  first. [reference: Flame while_without_syscall_fix]
- **Exit list overflow** [verified] The C runtime start-up 0x634860
  allocates 0x80 bytes (32 entries) for exit functions; it is made 0x200
  (128). Only when the launcher loads KeeperForge2 with the game.
  [reference: Flame buffer_overrun_fix]
- **Chat box crash** [verified] The game's text input subclasses its window
  (SetWindowLongA at 0x430D0E with 0x430F40, the previous procedure kept at
  + 0x4C) and calls the previous procedure directly at 0x43033D (`call eax`,
  message 0x410) and 0x4305E4 (`call esi`). When the window was subclassed
  before by something else, Windows returns a handle (0xFFFFxxxx) meant for
  CallWindowProc. Tested: clicking the multiplayer chat box crashed with
  EIP = 0xFFFF0877, called from 0x4305E6 (with Steam in the process). Both
  calls now go through CallWindowProcA (jumps at 0x43032C, 19 bytes, and
  0x4305DD, 9 bytes, to stubs that push the same arguments). Our own find,
  not from Flame/Ember.
- **Making a home** (CreatureFixes) see creature-behavior.md.
- **Room objects depend on build order** [verified code] (written, not tested
  in game) Every change to a room clears its own objects (0x4E6BC0) and places
  them again for the whole room (0x4EDFC0, thiscall (world + 0x9BE, room)
  ret 4). Types 4, 9, 10, 11, 13, 14, 15 and 26 go to their own placer, which
  walks the room's tile chain (build order) and takes the first tiles that fit.
  A Hatchery (0x4DE220) wants size / 6 pens (at most 36), on middle tiles
  (0x454110) without one, each at least sqrt(3) tiles from the pens placed so
  far. On a 5x5 only the corners of the inner 3x3 give 4; a chain starting with
  its top middle and bottom middle gives 2 (seen in game, 2026-11-13). The rest
  of 0x4EDFC0 (one object per middle tile) is seeded by the tile's x and y, so
  order does not matter there. Fix: 0x4EDFC0 is hooked and, for those types,
  the chain is put in row order (top to bottom, left to right: what one drag
  builds) first. A room already built keeps its objects until it next changes
  (a tile added or sold).
- **Chickens hatching outside the Hatchery** [verified code] (written, not
  tested in game) The Hatchery lays an egg (object type 0x2F) on a random pen
  (0x4DE620, from the room's tick 0x4DE0A0), 0x800 above the floor, in object
  state 0x18 (0x4A21C0). That state destroys the egg if it is not on a pen
  tile (0x4DEA50). At 4 seconds old it throws the egg off the pen, at the
  pen's facing give or take a random 0x80 (speed 0x6000 across, 0x3000 up).
  Once its speed drops below 0x1000 the egg goes to state 0x20 (0x4A1CF0).
  That state makes a chicken (type 9) at the egg's position with the egg's
  owner, and nothing checks the egg is still in the room. A throw from a pen
  near the room's edge, or a bounce, could leave it outside, so the chicken
  came out there. Fix: the egg stops at the room's edge. 0x4A21C0 is hooked,
  and after each of its turns (while the egg sits and while it rolls) an egg
  that is not on a tile of a Hatchery its owner owns is moved (0x4B5560, which
  relinks it into the tile's list) to the nearest point inside such a tile
  within 5 tiles, an eighth of a tile in from its edge. It is never put below
  that tile's floor (0x4545C0). Its speed across (+ 0x104, + 0x108) is set to
  0, and its upward speed (+ 0x10C) is kept. The game's own speed check then
  hatches it there. 0x4A1CF0 is hooked too and does the same check once more
  just before the chicken is made. Ties go to the first tile in row order.
  If there is none (the room was sold meanwhile), the game's own behavior is
  kept. The fix only reads game state, so multiplayer stays in step. Our own
  find, not from Flame/Ember.
- **Chickens walking out of the Hatchery** [verified code] (written, not
  tested in game) [user: a bunch walked out of the Hatchery] An object's turn
  (0x49BD20, object vtable + 0x14) runs its state (0x49EED0) and then moves it
  (0x4B2030). A chicken's wander state (0x4A24A0) turns it at random (0x4B2C10)
  and looks at the room under it only when its walk ends (its own Hatchery:
  state 6, a Prison: 3, elsewhere: 0xA), so nothing kept it on the room's
  tiles while it walked. Fix: 0x49BD20 is hooked; a chicken that starts its
  turn on a Hatchery tile of its owner and ends it off one is put back where
  it was (0x4B5560), its speed across set to 0 and its heading (+ 0xF4) turned
  half round. Chickens already outside are left alone. Our own find.
- **Videos frozen after switching away** [verified code] (seen acting in
  game 2026-12-23) While a video plays, PlayMovie (0x53BCD0) adds 0x53C2E0 to the game's
  focus handlers (list at 0x757D71). 0x558C70 calls them on WM_ACTIVATE,
  WM_ACTIVATEAPP and WM_NCACTIVATE, with event 0 when focus comes (low word of
  wParam not 0) and 1 when it goes; 2 is a screen mode change. The video's
  handler swapped the player between playing and paused (0x5A8FF0: state at
  player + 0x9C, 3 and 4, and its sound buffer) on 0 and 1 alike, so only an even
  count kept it playing. Windows does not always send the same set (minimize and
  restore, clicking back in), and background running hands the held focus-loss
  messages over only as focus comes back, so a video could stay paused on its
  last frame for good. Fix: 0x53C2E0 is hooked; on 0 it plays the video (player
  at 0x73F594) and on 1 pauses it, each only when it is not so already and only
  between those two states; any other event goes to the game's handler. Our own
  find, not from Flame/Ember.
- **Portal creatures missing from a level's pool** (CreatureFixes; written,
  not tested in game) A portal only brings a type whose pool number is above
  0 (0x506400). The pool (player + 0x1109) holds one entry per creature type
  (its debug dump says NumberOfCreatureTypes), so a type the level leaves out
  is 0. Only Variables kind 1 sets it (handler 0x51C9C0; skirmish and
  multiplayer refill it from the lobby list when the play mode is 2 or 3).
  The portal choice (0x4DBF90) never reads availability. The trigger action
  "make available" (action type 6, 0x518AD0: byte 0 player, 1 category, 2
  type, 3 on) sets availability only (0x4BAA10 creatures, 0x4BAAD0 rooms,
  stored as given: 3 on, 1 off; the level's own values 4, 3 or 1) [verified].
  A survey of the stock levels [verified: level files]: Level15a, 15b and 17
  make the Temple available to player 3 by trigger, Level18, 19 and 20 have it
  in their Variables, and none gives player 3 Dark Angels; Level15a, 15b, 18,
  19 and 20 also have the Combat Pit with no Black Knights; Level17's rivals
  (4 and 5) get Dark Angels made available and the Temple, with no pool entry.
  Other gaps (Training Room without Salamanders, Casino without Rogues, from
  the early levels on) look like the campaign's pacing and are left alone.
  Fix: at the start of every portal choice (through MercenaryPortal's hook of
  0x4DBF90), in campaign play only (play mode 1, or a campaign level played
  together): at a keeper's first choice in a level, a Dark Angel or Black
  Knight number of 0 with none owned marks that type as never set; once the
  keeper's Temple or Combat Pit state is 2 or more (researchable or
  available), the type's number is set to the largest number in that
  keeper's pool (20 if none) and a line is logged. After loading a saved game
  a type whose number had run down to 0 with none alive would be given its
  number again.
- **Possessing a sleeping creature** [verified code] (CreatureFixes; written,
  not tested in game) 0x45A8B0 (fastcall (creature)) sets whether a creature
  can be attacked (+ 0x3EA bit 0x40). One test (0x45A93F) says no when the
  creature's state is a sleep-type one (state table 0x6DA8C0, 0x19-byte
  entries, flags at + 8 bit 4). Possessing a creature leaves its state as it
  was, so a possessed sleeper was ignored by enemies and most traps. A
  creature's + 0x3E6 bit 0x80 is "possessed" (the game's own debug line for it
  says so, in its creature dump). Fixed: that test jumps to a stub that skips it for a
  possessed creature. [reference: Flame sleeping_possession_fix]
- **Wooden Bridge burning** [verified code] (written, not tested in game)
  Attaching a tile to a room (0x450770) sets the tile's burn level to 0
  (0x452B70: tile + 0xB bits 1-4), and every change to a room attaches its
  tiles again, so selling or losing one tile of a burning bridge put the rest
  out. Fixed: at 0x4507B5 a stub skips that for rooms of type 8 (Wooden
  Bridge; room tag is the third argument), and a bridge tile being built
  (below, the build call) has its burn level set to 0 first.
  [reference: Flame wooden_bridge_burn_fix]
- **Room limit crash** [verified code] (written, not tested in game) A player
  may have 96 rooms (player + 0x10F9 counts them). Building (call 0x4C5CC5 to
  0x4ED1A0) and selling (call 0x4C5E3B to 0x4ED440) pass "96 - count" as a
  byte. Selling one tile splits its room: 0x4ED7B0 attaches the other tiles
  again one by one through 0x4ED320, which may make a new room only while
  rooms are left; with none left a tile that cannot join a neighboring room
  is attached to no room, and the failure is ignored. Such tiles crash the
  game later [unverified: where]. Fixed: both calls go to our functions; a
  sale is allowed at least 3 more rooms (one removed tile leaves at most 4
  pieces, the room itself counts as one), and since the count can then pass
  96 (making "96 - count" wrap to a large number), building with the count
  over 96 is given 0. The world's room array holds 96 * 7 [reference: Flame];
  going over needs every keeper near the limit. [reference: Flame raises the
  limit (override_max_room_count) and sells the whole room when under 4 are
  left; ours raises it to 100 by default, room_limit]
- **Room limit option (room_limit)** [verified code and in game: well over 96 rooms
  built at 200]
  [reference: Flame override_max_room_count] The world's room array
  (0x4EC000, thiscall (rooms, world) ret 4) is 96 * 7 = 0x2A0 rooms of 0xA9
  bytes with its count in front: "push 0x1BBA4" to the allocator, "push 0x2A0"
  and "mov [eax], 0x2A0" for the constructor loop, "cmp eax, 0x1BBA0" ending
  the setup loop; a second loop over all rooms ends at 0x4EC3F7 ("cmp ecx,
  0x1BBA0"), and making a room stops at 0x4EC495 ("cmp [esi + 0x12], 0x2A0").
  No other code uses those numbers. Building (0x4C5CAC) and selling pass
  "mov dl, 0x60; sub dl, count" (the player's count, a byte at + 0x10F9; the
  other reads of it are a log line, a zero test and a statistics call). Every
  thing (rooms, creatures, objects) takes a tag from one 4096-slot table
  (0x6EE540, given out by 0x507850), and the array's rooms take theirs when it
  is made. room_limit (96 to 252: the count is a byte and a sale may go 3
  past) is the host's in multiplayer (row 5 of the lobby list, byte 4). The
  room array's hook writes the six numbers for the limit before each new
  world's array is made, and our build and sale calls (above) turn the game's
  "96 - count" back into the count and give "limit - count" (at most 127, as
  the game only ever passed 0 to 96). Flame raises the limit to 255 by default;
  more rooms leave fewer of the 4096 tags for creatures and objects. Ours
  defaults to 100 (700 rooms in the world, only 28 more tags than the game's 672);
  higher limits are the player's choice. A game
  saved with more rooms than the current limit allows is not handled
  [unverified: what loading it does].
- **Drop from hand** [verified code] (written, not tested in game) The
  interface checks the drop rules (0x40D8F0, thiscall (interface, thing, tile
  x, tile y) ret 0xC, reading only the interface's player tag + 8 and world
  + 0x53) on the machine that clicked; the drop action (0x4C0EE0) runs later
  on every machine and does not check again. Fixed: the action's call of the
  player's drop (0x4C0F70 to 0x4BC710) goes to our function, which asks the
  same rules with a stand-in interface for the last thing in the hand and, if
  they say no, keeps it in the hand. CoopHands hooks 0x4C0EE0 itself, so this
  is the call inside it. [reference: Flame drop_thing_from_hand_fix]

- **Dungeon Heart "dying" warning** [verified code] (written, not tested in
  game) The Heart room's tick (0x4D9A60, raw bytes in our export, decoded by
  hand) finds the heart object among the room's things (type 0xD at + 0x12C),
  works out health (+ 0x40) * 100 / the maximum (0x6F294B) and raises event
  0x27 at exactly 50 and 0x28 at exactly 10 (0x4D9ACB..0x4D9AFD, through the
  event list 0x4C4600), every tick, whether the Heart is being hit or healing.
  Fixed: the compare at 0x4D9ACB jumps to a stub that allows a warning only
  on a tick where the Heart's health is lower than when the tick last saw it
  (sightings older than 1000 turns, or from a later turn, do not count).

- **Imps per tile face** (CreatureFixes; written, not tested in game) see
  creature-behavior.md, "Dig and gold task slots": slots held by a creature
  no longer working them are freed when a worker looks for work.

- **Chat message read past its end** [verified code] (written, not tested in
  game) A received chat message (0x409E30, cdecl (message, interface)) is
  copied into the last of the 3 history lines with a fixed 0x102 bytes
  (0x409E8F: message + 4 to interface + 0x1E37), reading past the end of a
  shorter message. A history line is the sender (16 bits, a player's tag:
  0x409EC0, thiscall (interface, sender, text) ret 8, writes it at + 0x1E37
  and the text at + 0x1E39). Fixed: those 18 bytes jump to a stub that copies
  the sender and then the text (16-bit characters ended by 0) up to its end,
  at most 0x102 bytes, and clears the rest of the line. The local path
  (0x409EC0) copies from the game's own full-size buffer and is left. [reference: Flame
  fix_chat_buffer_invalid_memory_access]
- **Keys held after alt-tab** [verified code] (written, not tested in game)
  The game's key state is one byte per DirectInput key code from + 0x1C of the
  object at input system (0x79CF90) + 0x70 (0x5BB280 reads it). Keys let go
  while another program had the keyboard stayed down for the game. Now
  cleared when the window becomes active again (WM_ACTIVATEAPP, our window
  procedure in DirectDrawLayer). The Shift/Ctrl/Alt fix above stays.
  [reference: Flame fix_keyboard_state_on_alt_tab] The crash on switching
  away in multiplayer was the old display's lost surfaces, covered by our
  renderer (see Covered).
- **Hero party spawn at the creature limit** [verified code] (written, not
  tested in game) The hero party trigger action (type 0xE) runs 0x519F90
  (thiscall (world, party index, action point, invasion flag) ret 0xC). It
  makes up to 16 members one by one through 0x519B20, which returns 0 when no
  creature can be made (the world is full). On 0 it returned at once
  (0x51A274 to 0x51A756), so the members already made never got their leader
  links, speed or party count. The finish code after the loop (0x51A5E2) finds
  the leader (creature + 0x46F bit 2) and uses it twice: an effect at its
  position (0x51A66A, through thing 0 when there is none) and its place in the
  party (0x51A73A, writing through a null pointer when there is none). Fixed:
  a failed member jumps to the finish code, and both leader uses are skipped
  when no leader was made, so the spawn returns 1 with a smaller party.
  Followers of a leaderless party get leader tag 0, as in Flame [unverified:
  how they behave]. [reference: Flame hero_party_spawn_limit_fix]
- **Missing picture** [verified code] (written, not tested in game)
  0x59A4B0 (cdecl (name)) loads a PNG through the bridge object's method
  + 0x11C and returns a 40-byte picture record (four color masks, bits per
  pixel, a bytes-per-pixel flag, pixels, width, height, row pitch), or 0 when
  the file is missing. Its only caller (0x5912D3) reads the width and height
  from it at once and copies its pixels (0x5914E0), so a missing file crashed
  the game; the record is not freed there. Fixed: 0x59A4B0 is hooked and
  returns a shared 64x64, 32-bit placeholder (dark gray and purple squares)
  instead of 0, with a warning in the log naming the file.
  [reference: Flame null_surf_fix]
  Our addition: a picture wider or taller than 255 pixels gets the placeholder
  too (with a warning). The texture handle keeps width and height in one byte
  each (+ 0x40, + 0x41), so a 256 pixel PNG became size 0 and its copy overran
  the game's memory, crashing it later when that memory was freed [verified in
  game, with a mod's 256 pixel textures].
- **Room tile with no room** [verified code] (written, not tested in game)
  0x443610 (thiscall (bridge, x, y, tile, terrain data, mesh arrays) ret
  0x14, called at 0x43E3E0 for room terrain) builds a room tile's meshes. It
  takes the tile's room like 0x4559B0 does (ThingTable[(tile + 2) & 0xFFF])
  and reads the room's data (+ 0x19) without a check, so a tile marked as room
  terrain with no room crashed the game when drawn. This may be where the
  roomless tiles from the room limit (above) crashed [unverified]. Fixed:
  hooked; a tile with no room draws no room meshes. [reference: Flame
  CBridge room check]
- **Long save path** [verified code] (written, not tested in game) Loading a
  saved game (in the game component's loop 0x525370, 0x52555E..0x5255AF)
  copies the save's name (wide, game config 0x75AD47 + 0x90) into a
  64-character buffer, turns it into the code page's text in a 64-byte one
  (0x5557E0, WideCharToMultiByte), then writes "%s%s" of the saves folder
  (0x758754: the game's folder followed by data\Save\ [reference: Flame]) and
  that name into a 64-byte buffer ([esp + 0x114])
  with no limit, and hands that to the save loader (0x50E920, at 0x5255CD).
  A Steam install's saves folder alone is close to 64 characters, so the path
  ran into the buffers after it, and past about 190 characters into the
  function's exception frame. Nothing else in the function reads those
  buffers. Fixed: the block jumps to a stub that builds the path (same code
  page conversion) into a 1024-byte buffer of ours, logging when it is cut,
  and the loader is given that buffer. [reference: Flame buffer_overrun_fix,
  save path part]
- **Sound thread stop wait** [verified code] (written, not tested in game)
  Stopping the sound list thread (0x60D630, called from its destructor
  0x60D5C0; thiscall (thread object)) sets + 0x39 (exit) and + 0x3C (wake,
  InterlockedExchange), then waits for + 0x38 (stopped) at 0x60D64A in a loop
  that never gives up the processor. With the game's threads on one processor
  (patch.dll, see cpu-threads.md) that loop can keep the sound thread from
  running, hanging the game as it closes [unverified: seen]. Fixed: the 14
  bytes jump to a stub that calls SwitchToThread on each pass.
  [reference: Flame while_without_syscall_fix, sound thread part]
- **Closing the window during a game** [verified code] (written, not tested
  in game) The game's window procedure (0x5B5070) answers WM_CLOSE (Alt+F4,
  the close button) by calling 0x5B2E50(1), the quit flag, so a running game
  dropped out mid-level without its own exit. The in-game "exit to Windows"
  confirmation (0x4205B0, raw bytes in our export) instead sends an action of
  kind 0x7D with the interface's player tag (+ 8) at + 0x10, through the
  interface's push 0x4346E0 (thiscall (interface, action) ret 4: counts it at
  + 0xA, sends it through the session at + 4 with 0x527130). Fixed: our
  window procedure (DirectDrawLayer) sends that same action when the
  interface's session is set (a game is running) and does not pass WM_CLOSE
  on; in the menus the game closes as before.
  [reference: Flame fix_close_window]
- **Host port box** [verified code] (written, not tested in game) A text
  input's configure (0x52AA10, thiscall (button, config) ret 4) sets its
  limit (button + 0x280) from the config's + 0x1A (11 or 16 by keyboard layout
  when that is -1). Typing (0x52C40E) takes a character only while the length
  (+ 0x1DC of the edit state) is below limit - 1, so the limit counts the
  closing 0. The TCP/IP menu's port box (button id 0x212, + 0x74) has a limit
  of 5 [reference: Flame menu data], so a 5-digit port could not be typed.
  Fixed: 0x52AA10 is hooked; after it, the port box's limit gets one more.
  [reference: Flame max_host_port_number_fix]
- **Why a game cannot be joined** [verified code] (written, not tested in
  game) The multiplayer session list (0x54D370, raw bytes in our export,
  disassembled with ml + dumpbin) walks the found sessions (count 0x73FE74,
  array 0x73FE78, 0xA4 bytes each: + 0 version as major << 16 | minor, + 0x28
  players, + 0x40 map info (+ 0x40 bits 0..6 computer players, + 0x41 name
  length, + 0x42 the map's players, + 0x44 name hash, + 0x48 file check),
  + 0x64 name). Each line is name, "#players / max#", map name and
  "#major.minor", then a separator. A session is joinable (front end + 0x602B
  + index) when players < max, its version equals ours (0x6BC430, 0x6BC434),
  its file check equals ours (0x7962A0) and max > 1; the map lookup (0x53ED60,
  1 found, else the "unknown map" text) does not count. Nothing told the
  player why a game was greyed out. Fixed (two stubs in 0x54D370): after the
  version text is made (0x54D548), "#reason" is added to it (map not found,
  game is full, version x.y, different game files, one player map; the
  game's order, last wins), so it is counted in the line's size; after the
  joinable byte (0x54D58C) a session whose map is missing is made not
  joinable, as Flame does. [unverified: how the list shows the line's fifth
  field] [reference: Flame display_incompatible_reason]
- **Start-up errors** [verified code] (written, not tested in game) The
  game's start-up (0x5A5DA0, cdecl (argc, argv), called once at 0x64780B)
  makes the mutex "DKII MUTEX" (0x5BAE70: CreateMutexA; byte + 0 set on
  ERROR_ALREADY_EXISTS) and stops at once when another copy has it. Then
  each of these calls ends it with no message when it returns 0: the command
  line (0x5A63B0 at 0x5A5FAC), fonts and texts (0x552F10 at 0x5A5FBC), the
  window (0x557CB0 at 0x5A60DB), speech (0x567F90 at 0x5A6187, with sound
  only), the network library (0x559BE0 at 0x5A6199), the Windows check
  (0x557FB0 at 0x5A61D0) and the components (0x552BE0 at 0x5A61F8). Fixed:
  each of those calls goes to a wrapper that logs the first failing step
  (ErrorAndContinue); the start-up's own call goes to a wrapper that checks
  for the mutex first and, after the start-up, shows a message box: "already
  running", or which step failed. Only works when the launcher starts the
  runtime before the game's code. patch.dll sends the command line call
  (rel32 at 0x5A5FAD) to its own parser [verified in our patch.dll export
  and in game: the first build refused it as "unexpected game code"], so a
  step's call is only required to be a "call rel32" and its wrapper calls
  whatever it led to. [reference: Flame print_game_start_errors,
  notify_another_instance_is_running]
- **Windows version check** [verified code] (written, not tested in game)
  The start-up's Windows check (0x557FB0) is "push 0; push 0; push 6; call
  0x557FD0; neg eax; sbb eax, eax; inc eax": it passes only when Windows is
  NOT at least 6.0 (0x557FD0, stdcall (major, minor, service pack), compares
  with GetVersionExA). So the game only started on Windows before Vista,
  unless Windows reported an older version to it [unverified: what does that
  on current installs; patch.dll does not]. Fixed: the "push 6" (0x557FB4)
  becomes "push 11"; Windows 11 still reports 10.0, so every current Windows
  passes. [reference: Flame modern_windows_support]
- **Computer player stuck on one creature** [verified code] (written, not
  tested in game) In the threat response (0x4FE0B0), each pass picks the
  first creature of the keeper's list (keeper at computer player + 0xE,
  creature count at keeper + 0x16) that passes its tests; every test that
  fails goes to 0x4FE50D, the last one ("not a worker", 0x4FE504) picks it
  (0x4FE522). Then 0x48E6A0 (creature, keeper tag) says whether it is the
  keeper's; when not (0x4FE544 to 0x4FE914) nothing is dropped, and the next
  pass picks the same creature again, so the computer can spend its whole
  response on it. Fixed: such a creature gets a penalty of (creatures owned
  - 1); each later pick skips it and counts it down (kept to at most
  creatures owned - 1). Kept by creature tag in our own table, cleared at
  each level start (SessionOptions' level start, from the world's set-up)
  [unverified: whether that also runs when a saved game is loaded].
  [reference: Flame blocking_response_to_threat_fix]
- **Computer player gold** [verified code] (tested in game 2026-12-15: it went for reachable gold)
  From a Flame issue report (the computer ignores gold, stops doing anything
  when it finds none, and trips over gem seams); not a Flame fix. How the
  computer finds gold:
  - The gold search (0x501C10) flood fills every group of touching tiles whose
    terrain has a gold value (terrain data + 0x185; Gems have 3000 in
    Terrain.kwd, so a gem seam is a gold area too, one that never runs out).
    An area's place is the nearest tile to its middle that is not
    impenetrable (a spiral search), its total is the sum of its tiles' gold
    values, and only the four areas nearest to the computer's rooms (player +
    0x36, room place + 0x27) are kept, nearest first, at computer player +
    0x2E (8 bytes each: x, y, total). [verified in the assembly]
  - + 0x9A is the area in use, but it is only ever set to 0, so only the
    nearest area is ever tried. The other three are never used. [verified:
    every write in the export]
  - Two places start a dig to gold: the room planner (0x4FC690) when the next
    room costs more than the keeper has, and the tick's "low on gold" step
    (0x4FD590). Each copies the area's place into the dig target (+ 0x72,
    + 0x74), rescans and goes to state 5 (0x4FD660: start at the nearest
    room), which runs state 7 (0x4FDC50: plan the dig, tagging tiles on the
    way, round impenetrable tiles and gems; bridges over water and lava when
    it has them), then state 6 (0x4FD750: tag gold tiles in a spiral round
    the end). A target outside the computer's build area (+ 0x12 .. + 0x1E,
    the whole map less its edge in skirmish) sends it back to state 4.
    [verified in the assembly]
  - Only 0x4FD590 tests that the area holds gold. With none known, it rescans
    and casts keeper spell 13 (Create Gold, in KeeperSpells.kwd) near its
    heart when it has it. The planner does not test, so with no gold known it
    dug toward the empty area's place (0, 0), off the build area, came back,
    and did it again, and the Create Gold step never ran while it was too
    poor for its next room. [verified in the assembly]
  - Fixed: the planner's copy (0x4FC9AE) now goes to a stub that rescans and
    returns, leaving state 0, when the area holds no gold, so the tick's own
    "no gold" step can run.
  - Fixed: a dig to gold (state 7 with sub state 6) whose plan ends anywhere
    but at its target (state 4, or state 6 with + 0x76 not the target: no
    bridge, no way round, a breach into an enemy, outside the build area)
    puts that area's place aside for 2400 game turns (about two minutes; a
    fixed count, the same on every machine). The gold search's result (hooked) leaves those areas out, so the next
    nearest comes first; with all of them set aside the computer sees no
    gold. The dig plan is reached through its one call (0x501226). Kept by
    computer player in our own table, cleared at each level start.
  - Gem seams as gold: a seam's tiles are impenetrable, so its place (the
    nearest tile to its middle that is not impenetrable) is not on the seam.
    It can be on the far side, or more than the rings state 6 tags round the
    plan's end, so the plan "reached" it and no gem was ever tagged; the
    computer then went back to the same place for good. [verified in the
    assembly: the place search, state 6's ring limit of 6] Fixed: after each
    gold search, an area whose place has no gold is given a new place: the
    seam is found from its nearest gold tile (up to 8 rings from the place)
    and flood filled, and the place becomes the tile touching it that is not
    impenetrable, inside the build area, not a solid tile of the computer's
    own (its walls, which the dig would dig out), open tiles before solid
    ones, nearest to the computer's rooms. Every step in a fixed order, so
    every machine picks alike. A reachable gem seam that is nearest still
    stays the computer's gold source (it never runs out), as the game means.
  - Rooms on a gem seam [verified in the assembly]: state 1 (0x4FCE70) looks
    for a room's place with 0x5012A0: a walk out from a room (+ 0x76) in one
    of four ways past open and room tiles, refused where it stops on a solid
    tile that cannot be dug (terrain flag 1 without 8); a corridor of up to
    + 0x4B2 >> 2 & 0xF tiles, tested the same way; then the room's square.
    A square tile is good when it can be dug (flag 8), when terrain data
    + 0x1CB bit 1 is set, or when it is the keeper's own with nothing on it.
    State 2 (0x4FD030) tags the square for digging and plans the corridor
    with state 7 (sub state 2), which goes round impenetrable tiles. State 3
    (0x4FD2B0) builds the room tile by tile and stays on a tile until it can
    build there, tagging it again while it can be dug. Gems are flag 8 and 2
    (Terrain.kwd: 0x1100000B), so a gem in the square was taken as "to be
    dug", the Imps mined it for ever, and state 3 never moved on: the
    computer stopped building. Only Gems, Fog Of War (27) and Claim Scan (38)
    have both flags. Fixed: at 0x501589 a tile with flags 8 and 2 refuses the
    place, so the search tries the next way or gives up as it does for rock.
    A gem where the walk or corridor ends is still taken: the corridor's dig
    plan goes round it, and its Imps mine it (gold, not a stop).
- **King and Stone Knight show nothing in the hand** [verified: stock
  Creatures.kwd; code] (written, not tested in game; our own find) In the
  stock creature list, animation 11 (In Hand, record + 0x20 + 0x54 * 11) is
  empty for King Reginald (21) and the Stone Knight (28); every other hero
  has a "-Swing" mesh there. Nobody could pick them up before, but with the
  Mercenary Portal a keeper can own one, and the hand then showed nothing
  (seen in game with the King). Fixed: the record converter 0x568E30
  (thiscall (type, record) ret 4, its one caller the list reader at
  0x56A41A) is hooked; a record with an empty In Hand animation gets its
  Stunned pose (animation 10, "King-Stunned_pose") copied there before it
  is converted. Works for the shared list and levels' own lists.
- **Title screen wait** [verified code] (written, not tested in game) The
  title screen (0x5340F0) shows "TitleScreen\TitleScreen" and then waits
  10 seconds (0x5341D8..0x5341F6: the game's millisecond clock 0x5B5E90 + 10000,
  then a loop that only reads the clock again, no messages, no sleep).
  Changed: the loop jumps to a stub that waits `title_screen_ms`
  (config.yml, default 600, Flame's) sleeping between checks, and Space,
  Escape, Enter or a left click ends it; after a skip it waits (at most 1 s)
  for the key to be let go, so the click does not land on the main menu.
  [reference: Flame skippable_title_screen]
- **Spell with no shot on a creature that is not a worker** [verified code, tested in game]
  (tested 2026-12-10: Goblins with Imp Teleport fought, no crash) Reported with a Flame crash report (a test
  level giving a creature the Imp's Teleport): the crash was at 0x45E148, in
  a creature choosing a spell to cast (0x45CB00). Workers skip that function
  (creature data + 0x686 flag 1), so only other creatures reach it. For a
  spell of one kind (spell data + 0x27 with 2, not 1) it looks up the spell's
  shot (spell + 0x44) with the world's getShotTypeData (vtable + 0x1B0, name
  [reference: Flame's mapping]) and reads its + 0x6A with no null check; a
  spell with no shot gives null. Changed: the test jumps to a stub that passes
  over such a spell (on to the next, 0x45CE43), as it does a spell of another
  shot process. The other uses of that lookup are keeper spells. Flame
  (build 260228) does not fix it.
- **Creature leaving with no room underfoot** [verified code, not tested in game]
  From a Flame crash report (0x45A059). Leaving the dungeon (state handler
  0x45A000) checks whether the creature stands on its owner's Portal
  (0x4539B0) or has the "must leave" flag (creature + 0x3E6 bit 0x4000), then
  takes the room under it (0x4559B0: the room thing of the tile's room tag,
  null for none) and reads it with no check. With the flag set and no room
  under the creature it crashed. Changed: with no room the handler returns 0,
  its own "not at the Portal yet" result, and the creature walks on. The log
  says so once for each case (a room found, none found). In a test (2026-12-16) every creature of
  an unpaid keeper left through its Portal with no crash; the no-room case never came up.
- **Worker whose owner has no task list** [verified code, not tested in game]
  From a Flame crash report in multiplayer (0x508210, both machines at once).
  A worker's idle state (0x463DF0) sends a neutral player's worker to state
  0xC and returns; every other owner goes on to the work search, whose
  functions (0x464A80 to 0x46D3C0) read the owner's task list (player +
  0x1105) with no check. Player init skips that list for the Good and neutral
  players (PlayerInitTaskSkip), so a hero worker in that state crashed.
  Changed: an owner with no task list takes the neutral branch. A Good player
  you play as (SkirmishSwapKeeper) has a list and is unchanged.
- **Guards for broken things** [verified code, not tested in game] From
  Flame crash reports whose cause could not be found from the log; each now
  passes over the broken thing and logs it once (a warning), so a report
  shows what was wrong:
  - Path search rules (0x4D0E60, stdcall (creature, place, flags)) read the
    creature's owner (+ 0x2A) with no check; seen null from the computer
    player's 0x4FE9C0 (crash at 0x4D0EA2). A creature with no owner is
    turned down (0).
  - A room's turn (0x4E4B00) reaches 0x4E7CD0, which reads the room's type
    data (room + 0x19) with no check (crash at 0x4E7CDC). A room with none
    skips its turn.
  - EngineThingMove (0x446C70) looks up the new tile's list of engine things
    (engine world 0x6DA458 + 0x326, 0x4435E0, null outside the grid at + 8,
    + 0xC) and writes through it with no check (crash at 0x446F65, twice,
    once loading an autosave). A place off the map is moved to the map's
    edge.
- **Always seen terrain** [verified code, not tested in game] From a Flame
  issue (the editor's Always Revealed flag does nothing in 1.7). Terrain flag
  0x200 (terrain data + 0x17B) is read in one place: at world setup
  (0x50C800), only for skirmish and multiplayer (play mode 2 or 3) with fog
  of war, 0x451FD0 marks such tiles seen (tile + 8 bit 0x2000), apart from the
  map's border rows; with fog off 0x451EF0 shows all. Campaign levels (custom
  ones too) and My Pet Dungeon never mark them. No stock terrain has the flag
  (Terrain.kwd). Changed: after every world setup (SessionOptions::
  OnWorldReady) tiles of such terrain, border rows left out, are marked seen.
  What this machine shows only. That 0x200 is the bit the editor's Always
  Revealed box writes is [unverified]; it is the only reveal-at-start bit the
  game reads.
- **Computer player frozen by one threat response** [verified code] (written,
  not tested in game; Flame issue 99) The computer's tick (0x500C20) runs only
  the threat response (0x4FE0B0) while a response slot is open (flags
  & 0x3C0000, the count; slot at flags >> 14 & 0xF): Call to Arms removal,
  building, digging and attacks all wait. The response's pull back half (slot
  threat below 0) picks the first own creature near the place that passes its
  tests (0x4FE1B4), then lifts it only if 0x48E6A0 says it is the keeper's
  (0x4FE1F1); otherwise the threat is unchanged and the next pass picks the
  same creature, so the slot never ends. The same mistake as the drop half
  ("Computer player stuck on one creature"). Fixed with the same penalty. As
  a last guard, a slot whose index, count and threat do not change for 2400
  of the computer's ticks is closed as the game closes one (threat 0, next
  slot, one fewer). The Call to Arms itself has a timer (+ 0x4EF from
  + 0x4E9, "remove Call to Arms after"; 240 by default) and ends when it runs
  out or when fewer enemies (+ 0x4EB) or own creatures (+ 0x4ED) are near
  (0x4FEFC0) [verified code]; it only stayed because the tick never reached
  that test. [unverified: that unconscious creatures are what the reporter
  saw as corpses]
- **Possession's own mana** [verified code] (tested in game 2026-12-16, by the log;
  Flame issue 87) A keeper's mana spent each second (0x4C17A0, fastcall
  (player)) adds Imps, traps, the possessed creature's own cost (type data
  + 0x764, by level), Call to Arms (spell 3's + 0x5C) and the Horned Reaper
  (spell 5's), but never the Possession spell's own (spell 2's + 0x5C). Added
  after the original. Spell ids from KeeperSpells.kwd + 0xEE: 1 Sight Of
  Evil, 2 Possession, 3 Call To Arms, 4 Create Imp, 5 Summon Horny, 10 Heal,
  13 Create Gold [verified: kwd and the code's own uses of 3 and 5].
- **Game speed keys** [verified code] (tested in game 2026-12-16; Flame
  issue 86) Numpad + and - send action 0x2D (handler 0x5127B0: speed + step),
  action 0x2E sets a speed (0x512800). Both ignore a result outside 4 to 15,
  then clamp to 2 to 16. Level start (0x50C800) and the camera paths clamp the
  options' speed to 2 to 16, so 2, 3 and 16 came only from the options, at
  the next load. Both ranges are now 2 to 16. The speed is world + 4, + 8.
- **Workshop work bonuses** [verified code] (tested in game 2026-12-16, by the log;
  Flame issue 79) Research (0x4C2DC0, thiscall (player, amount, creature))
  adds bonuses once a second: the keeper's + 0x20D, a creature whose type is
  being tortured (0x4F2300, the keeper's list at + 0x4C), a creature slapped
  a moment ago (+ 0x4BB, globals 0x6F2914 and 0x6F2938). Manufacture
  (0x4C3200) makes the same calls and drops every result: it adds only the
  amount to + 0x217. Now hooked to add the same bonuses, with research's own
  sums (including its "turns a second + percent" for torture, as the game
  has it).
- **Imprison mark after a change of owner** [verified code] (tested in game 2026-12-16, by the log;
  Flame issue 84) Creature + 0x3F7 is "high priority body"
  (the game's debug dump names it): a bit for each player number (player
  + 0x10FC), toggled by action 0x6A, drawn as the Imprison icon to that
  player (0x596770 and 0x5965A0), read by the Imps' body search (0x46D3C0:
  marked unconscious enemies first). Only the Torture Chamber's conversion
  (0x4F2800) cleared its converter's bit, so the icon stayed on a creature
  that changed side any other way. The creature's owner change (vtable + 0x24,
  0x48D050) now clears the new owner's bit. [unverified: whether the Imps'
  priority works in game, as the reporter saw no effect]
- **Computer player training past the cap** [verified code] (written, not
  tested in game; Flame issue 101) The computer drops creatures to train
  (0x4FF5C0): near their next level, or at or above the Training Room's cap
  (byte 0x6F28FC; a creature only trains below it, 0x485240) and below the
  computer's own pit level (+ 0x4B2 >> 19 & 0xF), into the Combat Pit; all
  others into the Training Room, past the cap too, where they stood idle.
  Those at or above the cap now stay where they are.
  The Workshop and Library drops: when a creature complains of having no
  work, the computer's answer (0x4F9710, case 3) drops it into the room of
  the first job it likes that the keeper has (job table 0x6ED490; the room
  from 0x4C6460 at 0x4F9948, one of the keeper's rooms of that type picked
  with the game's random numbers), with no test that the room has work.
  Creatures research only while keeper + 0x213 (the research) is set
  (0x4759D0) and make things only while the Workshop's count (keeper + 0xA1C)
  is not 0 [verified]. Now a Library with nothing to research, a Workshop with
  nothing ordered and a Training Room at or past the creature's cap count as
  missing there, so the next liked job is tried.
  When it runs: the computer answers a creature's complaint (event 0x11,
  0x4FA400) only while bit 15 of its behavior flags (computer + 0x4B6) is
  set, and only for a creature that is unhappy (+ 0x28A) whose highest anger
  is "no work" (index 3 of its six anger values, 0x4871B0) [verified]. In a
  test with three Master Keeper computers (2026-12-16) only one of the three
  had that bit (0x856D955A against 0x056D955A) [verified in-game], so the
  bit differs between computers of the same lobby type.
- **Computer player heals its prisoners** (seen trying in tests 2026-12-16, the game refused the
  cast each time, reason not yet known;
  Flame issue 95; a feature, not a fix) The computer's prisoners
  (0x5006D0: from its Prison to the Torture Chamber, Combat Pit or Temple by
  + 0x4B6 >> 28 & 3, or left) were never healed, so torture killed them all.
  Every 4 seconds of the computer's ticks, a computer keeper with Heal (spell
  10, state 3) casts it (0x4BBD30, flag 0: the cast checks the place and pays
  the mana) on the most hurt creature in its Torture Chambers (room + 0xA,
  next creature + 0x238) below a quarter of its health (+ 0x40; most health
  type + 0x692, by level from the settings' + 0xE1 table). Since 2026-12-23
  it casts by the creature's tag (0x4BBA40, then 0x4BBF90), as the computer's
  own creature spells do; the cast at a place is likely why it was refused
  [unverified in game]. The Prison-to-Torture choice is now ComputerKeepers'
  (computer-keepers.md).
- **Chickens' shadows** [verified code; reference: what the flag is named]
  (tested in game 2026-12-15, by the log; Flame issue 83) An object being made
  (0x49B1C0) sets its + 0x90 bit 0 when its type's flags (data + 0xF4,
  Objects.kwd + 0x344) have 0x4000000, the bit creatures get at their own
  start. Beds, Call to Arms and the front end's gem holder have it; the
  Chicken (type 9) does not. Set in the Chicken's data before every world
  tick (CreatureFixes), so chickens made from then on have one; chickens
  already placed by the map keep none.

- **Wall repair task left behind** [verified code] (written, not tested in
  game; Flame issue 91) Workers reinforce neutral walls (task kind 6, state
  0x466390, test 0x453DC0) and repair their own damaged walls (kind 0x10,
  state 0x466710, test 0x453E30). When the wall no longer needs it, each
  state removes its task (0x508040) if the task's tile and kind match; the
  repair state compares the kind with 6 (0x46680E), so its task stayed, and
  the Imp came back to it, turned and left for ever. Now compared with 0x10.
- **Computer player attacks only once** [verified code] (tested in game
  2026-12-15; Flame issue 100) For each enemy, by player number n, the computer
  keeps a count of new breaches it may dig (+ 0xDF + n * 0x41, from + 0x4B6
  >> 11 & 0xF at start) and up to 8 breach places it dug (+ 0x9F + n * 0x41,
  8 bytes each, written when a dig to an enemy ends, 0x4FDC50). The attack
  planner (0x4FAEF0) digs a new breach while the count lasts, then reuses the
  saved places and clears each as it goes; with both gone it never attacked
  that enemy again. Now, while the computer is neither waiting after an attack
  (+ 0x4F3) nor holding a Call to Arms, an enemy with no count and no saved
  place gets its count back. The attack test itself does weigh each enemy
  creature by type and level (0x4FBDB0) [verified].
- **Computer player defends its heart** (tested in game 2026-12-15; Flame
  issue 102; new behavior) Once a second, enemy creatures (not allied: keeper
  + 0x1AE + their number, as 0x4BF390) within 8 tiles of the computer's
  Dungeon Heart are summed by threat; if any, and no response is open near
  the heart, a response slot is opened at the heart the way 0x4FECE0 opens
  one (threat times + 0x4DA / 100, state 1), and the threat response drops
  creatures there. Replaced 2026-12-23 (players saw creatures thrown at the
  heart with no real threat): ComputerKeepers now watches only the tiles
  within 3 steps of the heart room that a creature can reach, uses the Call
  to Arms and drops each fighter once (computer-keepers.md).
- **Computer player rebuilds rooms it lost** [verified code] (seen acting in a
  test 2026-12-16: a 2-tile Workshop counted as lost; the rebuild itself not yet seen; Flame issue 98) The planner's next room (0x4F93B0) is the
  first available type it has no room of (0x4C6460 at 0x4F940C and
  0x4F94A6), so a room lost entirely was rebuilt, but one tile left of a room
  sold, claimed or broken counted as having it. A type whose rooms hold fewer
  than 4 tiles in all (room + 0xA7) now counts as none there. The level's
  "build lost room after minimum time" (+ 0x4DE) is never read by the game.
- **Computer player digs to neutral rooms** [verified code] (tested in game
  2026-12-15: a skirmish computer player has a range of 25 tiles; Flame issue 96; new behavior) With nothing left to build,
  the planner digs to the nearest neutral Portal or Hero Portal (0x4C61C0
  on the neutral player, the Hero Portal at 0x4FCC12); other neutral rooms
  only when one was the type it meant to build next (0x4FC799). Now, with no
  Portal to go for, the nearest other neutral room (types 1 to 16 but the
  Portal, heart and Wooden Bridge) within the computer's "neutral room range
  from heart" (+ 0x4E0, in tiles, read from the level and otherwise unused;
  0 leaves it off) is handed to the planner in its place, and the planner's
  own tests and dig follow. A room handed over 3 times without being taken is
  left for 2400 game turns. Special objects are not looked for: "special
  range", "special search chance" and "special find chance" (+ 0x4DF,
  + 0x4C5, + 0x4D5) are never read by the game either.
- **Computer player sells captured rooms** [verified code] (written, not
  tested in game; Flame issue 97; new behavior) A capturable room tile (room
  data + 0x17B & 0x10) that changes owner leaves its old owner's room with no
  refund (0x4C5DB0) and joins the new owner's (0x4C5C30, called at 0x452D38
  and 0x5195D7). The computer never sells anything. Both calls now note the
  tile for its new owner, and a computer keeper with under 1000 gold (player
  + 0x7E) sells one noted tile a second, the way the Sell action (0x512890)
  does: world rooms' before and after (0x4F0840, 0x4F09B0) around the
  player's removal with a refund. A tile no longer its own is refused by the
  removal and the next is tried. Portals, hearts and Hero Portals are never
  noted; the notes are not kept in saved games.
- **Traps as obstacles** [verified code] (tested in game 2026-12-15; Flame
  issue 80) The steering obstacles near a creature (0x4D12B0) take objects
  with flag 0x4000 always, but traps (thing + 0x12 == 3, trap flag 0x10000,
  0x20000 solid) only while the local player possesses (0x6ECA78), a local
  value in a simulation. The jump at 0x4D1449 is gone, so traps with the flag
  are steered around always. Most stock traps have it (Traps.kwd + 0x1EC:
  Gas 0x3053A, Boulder 0x31418; Spike none), so one in a one-tile corridor
  can block it: the owner's choice.

## Todo (facts from the references, to verify)
- **Flame issues still open here** (78 to 102; flame-port.md lists them all).
  Findings so far:
  - 85 (Goblin's no-Lair message names a Salamander): Creatures.kwd's three
    16 bit ids at + 0xD05, + 0xD07, + 0xD09 run in blocks of 9 by creature
    (Imp 585, Bile Demon 594, ... Skeleton 648, Goblin 657, Salamander 666),
    with the Goblin's in its place [verified by eye]. So the wrong text is not
    there; the message may come from the mentor's speech list. Text.str is
    compressed, so the ids were not read.
    Speech.str (BFST, 1542 strings) holds blocks of 9 by creature at the same
    ids, and the Goblin's block differs from the Salamander's in every entry,
    with lengths that fit the shorter name, so the speech list looks right too
    [verified by eye]. The strings are packed (not plain bytes through
    MBToUni.dat), so their words were not read. Needs the level and creature
    it happens with.
  - 92 (Bile Demon's idle animation fires Heal): Shots.kwd has Fart (the third
    record) and Modify Health (the fourth); which Bile Demon field names the
    shot was not found.
  - 94 (the Horned Reaper cannot be summoned again): the cast test (0x4BB8A0)
    refuses Summon Horny while any creature of the keeper's has type flag
    0x4000 (the Horned Reaper) [verified]. So a Reaper that never leaves
    blocks it; why he stayed needs a game where it happens.
  - 93 (creatures jerking when a need cannot be met), 78 (stranded in the
    Temple pool), 81 and 82 (animation and mesh look), 88 (stock level
    mistakes): need the game running to see; not changed.
- **Ember: uninitialized structure** [reference] Ember
  fix_usage_unitialized_structure.cpp (to read).
- **Ember: relative mouse data** [reference] Ember mouse_dinput
  fix_relative_mouse_data.cpp (to read).
- **Movie clip icons (All Change, Chicken and Hyde swapped)** [verified
  mechanism] The Movies menu's clips come from a table at 0x6B0DD0: 22
  entries of 9 bytes { clip number, title text id (int), unlocked (int) }.
  0x53B750 picks each clip's picture from its number ("Mov_Shots_M_%02d_0"
  with number - 1; 0 Intro, 0x14 and 0x15 Outro), 0x53B480 shows the title
  from the text id, and 0x53BBxx plays "CutSceneLevel<number>.tgq" (0x14
  Outro). Title ids in order from clip 1: 0x589, 0x59F, 0x59B, 0x5A5, 0x594,
  0x592, 0x596, 0x598, 0x5A1, 0x597, 0x599, 0x58B, 0x586, 0x59D, 0x588, 0x58C,
  0x58D, 0x5A3, 0x58E (Intro 0x4D, Outro 0xB1B). So picture and film follow
  the number and only the title can disagree with them, or the pictures
  themselves (FrontEnd.WAD) are in the wrong place. Not fixed: which two clips
  are meant is not known yet (Text.str is compressed past its code page, so
  the titles were not read here).

- **Dungeon Heart icon flashing after a load** [unverified] Not found yet.
  Ruled out: the side alert icons (0x423BD0) flash while their event's flag
  (+ 0x27) is set, and the event tick (0x4C41E0) clears it after 200 ticks and
  ends the event at its duration, so an event alone cannot flash for ever;
  the disassembled part of the Heart tick (from 0x4D9C2A) is the Heart's beat
  and destruction. Left: which icon it is (the nav button "gui\nav\Dungeon_Heart", the "gui\windows\heart-alarm" window, or an alert icon).

- **Skirmish: Dark Angels and Black Knights not coming** [verified: stock
  data, not tested in game] Nothing found in the stock maps. In skirmish and
  multiplayer the pools come from the lobby's creature list, which is built
  from the shared Creatures.kwd (0x548B70: types with Available Via Portal,
  0x400, and without 1 or 0x8004100); Black Knight (22) and Dark Angel (23)
  have it, with the Combat Pit and Temple as their rooms. Every stock
  skirmish and multiplayer map lets each of its keepers have both rooms
  (Variables, 3 or 4), and Furnace_hero's own creature list has the same two
  records. Left: how the lobby sets each creature's starting count (its list
  is made all zero, 0x5488A0) and maps from outside the game folder.

- **Neutral creatures in the Combat Pit** [unverified: cause] Neutral
  creatures may be dropped into a Prison, Torture Chamber or Combat Pit as in
  the original game (a drop rule refusing those rooms was written, then taken
  out at the user's choice). Wanted: in the Combat Pit they fight back, so
  they cannot be farmed for experience. Found so far [verified]: a creature
  landing in a pit's middle gets creature + 0x3E6 bit 0x8000 (pit fighter),
  + 0x3CB the tag of the player whose room holds it, and state 0x8B
  (0x457A70); state 0x8B's handler (0x457CF0, set in the state table at
  0x47E0C0) only waits and calls 0x478B80(5, ..., 9); creatures with bit
  0x8000 count as not attackable in 0x45A8B0, so pit fights are paired
  somewhere else. A neutral creature dropped in a Prison becomes the room
  owner's (0x473920). Pairing found since [verified]: state 0x8A (0x457B40)
  asks the room for an opponent (0x4D8100) and gives each the other as attack
  target (0x48F390), see possession.md. Not found yet: why a neutral one does
  not hit back.
- Combat Pit log (CombatPitLog.cpp, log_level debug or trace only): hooks the
  state setter (0x476D30, thiscall (state block, state, value) ret 8; the
  block's + 8 is its creature) and the melee hit (0x498E30, thiscall
  (creature); target tag at + 0x399), and writes at Debug level every state
  change of a creature in a Combat Pit or with the fighter bit, and every
  hit where either side is one (owner, state, fighter bit, holder tag).

## Developer tools
- **Debug heap (debug_heap)** [verified code, not tested] [reference: Flame
  replace_heap] The game's C runtime heap: __nh_malloc 0x637BD0 (cdecl (size,
  call new handler)), through which malloc 0x637BB0 and new 0x634E80 go;
  free 0x638350 (delete 0x6341B0 calls it); realloc 0x637A00; calloc 0x638650;
  _msize 0x6393F0 (used by the exit list's growth at 0x6347BC). __heap_alloc
  0x637C20 is only called from __nh_malloc, and the runtime's own HeapAlloc
  and HeapFree calls are all inside these. All five are hooked (DebugHeap.cpp).
  zero: a heap of its own (HEAP_GENERATE_EXCEPTIONS), blocks zeroed, as Flame
  runs by default (its guard page code is switched off there). guard: each
  block's pages come from one reserved range of up to 1 GB, the block ending
  against a page left reserved, freed pages left reserved; one VirtualAlloc a
  block (Flame's way) would take 64 KB of address space each. When the range
  is used up new blocks come from the zero heap. The launcher normally loads
  us with the game's own DLLs and starts us at the game's entry point
  (RuntimeStartup), before its C runtime has made a block; in the older
  injection path the game is already running, so any block not ours goes
  back to the game's own free, realloc or _msize.
- **Crash reports** [reference: Flame bug_hunter] Each address in the game's
  code is named by its function and offset from Flame's mapping
  (GameFunctionNames.h, made by Runtime/Tools/make_game_function_names.py).
  Also: the chain of saved frame pointers, the loaded modules, and the other
  threads' code addresses (each paused in turn). Flame's own stack walker uses
  frame sizes from its build tools, which we do not have.

## Covered
- Engine heap growth and big resolutions (Widescreen), the GUI tile table
  (Widescreen), patch.dll's display wrapper (Renderer), window focus and
  minimizing with our renderers (DirectDrawLayer).

## Skip (features or options)
- Flame's options are tracked in ../flame-port.md (all ported or covered
  except its developer shortcuts and imgui window).
