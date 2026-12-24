"""Makes KeeperForge2's test map, every file of it from scratch (none of the game's own levels is read or copied).

    python make_test_maps.py

Writes the map's six files into the `out` folder beside this script. To play it, copy them into the game's
Data\\editor\\maps folder; it is in the skirmish map list.

The file format is docs/game/level-files.md (the Tycoon mod's Map/make_map.py writes a level the same way). Fields whose
meaning is not known are set as the game's own maps most often set them, and marked so here.

KF2 Auto Test (64 x 64, four keepers). In the skirmish lobby set keepers 2, 3 and 4 to computer players, start, and let
it run (numpad + speeds the game up). You are sealed in a small dungeon of your own that nothing can reach; the two
computer keepers play against each other, and the map is laid out so that what they do anyway sets off the fixes
still to be tested in game (docs/game/game-fixes.md). Each fix logs once, at log_level debug, the first time it acts
("Game fixes: ... (first time)."), so the log shows which ones ran.

- Keeper 2 (bottom left) is rich: 20000 gold and gold beside it, level 8 creatures, every room and spell from the start
  (so its Library has nothing to research and its Workshop may have nothing to make: the "room with no work" fix), a
  Training Room and no Combat Pit (the training cap fix), a Workshop of 2 tiles and a Lair of 3 (counted as lost and
  built again),
  a Prison and Torture Chamber and Heal (healing its prisoners), and a neutral Training Room near it with no neutral
  Portal anywhere (digging to neutral rooms).
- Keeper 3 (right) is poor: no gold and none near it, so its creatures go unpaid and leave through its Portal (leaving
  the dungeon); a Library of keeper 2's touches its land and no one else's, so its Imps capture it, and with under 1000
  gold it sells the captured tiles. A neutral Library is near it.
- Keeper 3 also has a room of keeper 2's (a 3 x 3 Library) inside its own land, beside its heart, so its Imps reach it
  at once.
- Keeper 4 (top right) is idle: sealed in like you, with nothing to fight but three weak heroes beaten at once, everything researched (its Library has nothing
  to research) and Warlocks and Trolls who soon have nothing to do; they complain, and its computer would drop them into
  the Library or Workshop (the "room with no work" fix). Its Workshop of 2 tiles is counted as lost too.
- Heroes stand in the middle and in a squad against each computer's land, Imps and Dwarfs among them (hero workers);
  the keepers fight them (prisoners, backstab, threat responses) and each other.
- Your own dungeon, top left: a Hatchery (chickens' shadows), a Workshop with Trolls, a Torture Chamber, a Prison, and
  three weak heroes on their own ground beside it for your creatures to beat, and for the Vampire mod two level 5
  Vampires (they fly) and a level 3 one (it teleports) beside a pool of water and one of lava. By hand, if you like: possess a creature
  for a few seconds (Possession's own mana), order a trap and slap a Troll at work (the Workshop's bonus), press numpad
  + and - (the speed keys).

Computer keepers (docs/game/computer-keepers.md), each logging "Computer keepers: ..." at log_level debug:
- Heart defense, reached over lava: keeper 2's heart ring has a gap on its north side, a row of lava beyond it and two
  heroes on their own ground beyond that, 3 steps from the heart room, so it defends from the start (Call to Arms at
  the heart, its creatures dropped there). Not through walls: three heroes sit in a pocket of Impenetrable Rock against
  the south of the same heart's ring, nearer in a straight line but not reachable; the first "defends its heart" line must count 2
  enemies, not 5.
- Heart defense, reached over water: keeper 3's heart ring has a gap on its south side, water beyond it and three
  heroes beyond that.
- Knocked out heroes on a keeper's land: weak heroes stand on keeper 2's land (it has a Prison and a Graveyard: half to
  each, a worker dropped beside them, dead bodies to the Graveyard; a Torture Chamber, so half its prisoners go there)
  and on keeper 4's (a Prison but no Graveyard and no Torture Chamber: all to the Prison, those meant for torture
  healed, and it builds a Torture Chamber first, if that room is in its computer's room order). Keeper 3 has neither
  room, so the game's own marks stay.
- Its own creatures knocked out: strong heroes stand on poor keeper 3's land beside its Treasury; its level 3 creatures
  go down on its own land and a worker is dropped beside them to carry them to its Lair.
- With keeper-dwarf-workers on in the lobby, the workers dropped beside bodies are Dwarfs.
"""
import os
import struct

WIDTH = 64
HEIGHT = 64
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "out")

# Terrain ids (Terrain.kwd: its record's +0x1D6).
IMPENETRABLE_ROCK, ROCK, DIRT_PATH, WATER, LAVA = 1, 2, 3, 4, 5
PORTAL = 12
GOLD, GEMS, CLAIMED_PATH, REINFORCED_WALL = 6, 7, 8, 9
TREASURY, LAIR, HATCHERY, DUNGEON_HEART = 10, 11, 13, 14
LIBRARY, TRAINING_ROOM, WORKSHOP, PRISON, TORTURE_CHAMBER, GRAVEYARD, COMBAT_PIT = 15, 16, 19, 20, 21, 23, 25
# Players.
GOOD, NEUTRAL, KEEPER1, KEEPER2, KEEPER3, KEEPER4 = 1, 2, 3, 4, 5, 6
# Creature types (Creatures.kwd, their place from 1).
IMP, BILE_DEMON, MISTRESS, WARLOCK, DARK_ELF, GOBLIN, VAMPIRE, TROLL = 1, 3, 4, 5, 6, 7, 8, 10
KNIGHT, DWARF, WIZARD, ELVEN_ARCHER, THIEF, MONK, FAIRY = 13, 14, 16, 17, 18, 19, 20
BLACK_KNIGHT, DARK_ANGEL, ROGUE = 22, 23, 24
# Trap types (Traps.kwd, their place from 1).
GAS_TRAP, BOULDER_TRAP, SENTRY_TRAP, FIREBURST_TRAP, SPIKE_TRAP = 1, 2, 3, 5, 10

# Section ids.
MAP, PLAYERS, THINGS, TRIGGERS, VARIABLES, LEVEL = 100, 0xB4, 0xBE, 0xD2, 0xE6, 0xDC
SECOND_DWORD = 4          # the second dword of every section header in the game's files
VERSION = 1               # after the record count in every section's first block
DATE = struct.pack("<HBBHBBBB", 2026, 12, 15, 0, 12, 0, 0, 0)  # a date stamp, 10 bytes (the year, then the rest)


def section(sid, body):
    return struct.pack("<III", sid, SECOND_DWORD, 12 + len(body)) + body


def block(bid, body):
    return struct.pack("<II", bid, len(body)) + body


def info_block(bid, count):
    # Record count, version and two date stamps: 0x1C bytes.
    return block(bid, struct.pack("<II", count, VERSION) + DATE + DATE)


def thing(kind, body):
    return struct.pack("<II", kind, len(body)) + body


class Level:
    def __init__(self, name, description, keepers):
        self.name = name
        self.keepers = keepers
        self.description = description
        # Rock everywhere, the edge Impenetrable Rock.
        self.tiles = [[(ROCK, NEUTRAL)] * WIDTH for _ in range(HEIGHT)]
        self.box(0, 0, WIDTH - 1, 0, IMPENETRABLE_ROCK, NEUTRAL)
        self.box(0, HEIGHT - 1, WIDTH - 1, HEIGHT - 1, IMPENETRABLE_ROCK, NEUTRAL)
        self.box(0, 0, 0, HEIGHT - 1, IMPENETRABLE_ROCK, NEUTRAL)
        self.box(WIDTH - 1, 0, WIDTH - 1, HEIGHT - 1, IMPENETRABLE_ROCK, NEUTRAL)
        self.things = []
        self.players = {}

    def box(self, x0, y0, x1, y1, terrain, owner):
        for y in range(y0, y1 + 1):
            for x in range(x0, x1 + 1):
                self.tiles[y][x] = (terrain, owner)

    def heart(self, cx, cy, owner):
        # As the game's own: 5 x 5 heart tiles in a ring of the keeper's Reinforced Wall, the room's record at the middle.
        self.box(cx - 3, cy - 3, cx + 3, cy + 3, REINFORCED_WALL, owner)
        self.box(cx - 2, cy - 2, cx + 2, cy + 2, DUNGEON_HEART, owner)
        # +0 x, +4 y of the middle tile, +0xF 1 and +0x10 100 (as every heart in the game's maps), +0x12 the terrain,
        # +0x13 the player.
        body = bytearray(0x14)
        struct.pack_into("<ii", body, 0, cx, cy)
        body[0xF] = 1
        body[0x10] = 100
        body[0x12] = DUNGEON_HEART
        body[0x13] = owner
        self.things.append(thing(0xCC, bytes(body)))

    def keeper_creature(self, x, y, kind, owner, level=1):
        # +0 x, +4 y, +8 z (tiles), +0xC gold, +0xE level, +0xF flags (9 as most), +0x10 health percent, +0x14 and
        # +0x18 not understood (0), +0x1A type, +0x1B player.
        self.things.append(thing(0xC8, struct.pack("<iiiHBBiiHBB", x, y, 0, 0, level, 9, 100, 0, 0, kind, owner)))

    def hero_creature(self, x, y, kind, level=1):
        # +0 x, +4 y, +8 z, +0xC gold, +0xE level, +0xF flags (9), +0x10 dword (0), +0x14 health percent, +0x18 16 bit
        # (0), +0x1A and +0x1B not understood (3 and 19, the game's maps' most common), +0x1C type, +0x1D (0),
        # +0x1E (255 always), +0x1F (0).
        self.things.append(thing(0xC7, struct.pack("<iiiHBBIIHBBBBBB", x, y, 0, 0, level, 9, 0, 100, 0, 3, 19, kind, 0,
                                                     255, 0)))

    def trap(self, x, y, kind, owner):
        # +0 x, +4 y, +8 z, +0xC 4 (a finished trap; 0 a blueprint), +0xD type, +0xE player, +0xF a flag byte (0).
        self.things.append(thing(0xC3, struct.pack("<iiiBBBB", x, y, 0, 4, kind, owner, 0)))

    def player(self, number, gold, computer, start, name):
        # 0xCD bytes: +0 gold, +4 computer player, +8 0x9E bytes of computer player settings (left 0: the lobby's choice
        # of computer player sets its own), +0xA6 its trigger tree, +0xA8 its number, +0xA9 and +0xAB its starting tile,
        # +0xAD a 32 character name.
        record = bytearray(0xCD)
        struct.pack_into("<iI", record, 0, gold, computer)
        record[0xA8] = number
        struct.pack_into("<HH", record, 0xA9, *start)
        record[0xAD:0xAD + len(name)] = name.encode("ascii")
        self.players[number] = bytes(record)

    def write(self):
        os.makedirs(OUT, exist_ok=True)
        name = self.name

        def put(file, data):
            with open(os.path.join(OUT, file), "wb") as f:
                f.write(data)

        # Third byte 1 on every tile of the game's maps; fourth not understood, 1 on most.
        tile_bytes = b"".join(struct.pack("<BBBB", t, o, 1, 1) for row in self.tiles for (t, o) in row)
        put(f"{name}Map.kld", section(MAP, block(0x65, struct.pack("<II", WIDTH, HEIGHT)) + block(0x66, tile_bytes)))

        players = [self.players[n] for n in sorted(self.players)]
        put(f"{name}Players.kld", section(PLAYERS, info_block(0xB5, len(players)) + block(0xB6, b"".join(players))))
        put(f"{name}Things.kld", section(THINGS, info_block(0xBF, len(self.things)) + block(0xC0, b"".join(self.things))))
        # No triggers. The first block has two counts (triggers, actions), so it is 4 bytes longer.
        put(f"{name}Triggers.kld", section(TRIGGERS, block(0xD3, struct.pack("<III", 0, 0, VERSION) + DATE + DATE)
                                           + block(0xD4, b"")))

        # Availability (kind 2): 3 can be built or cast, 4 only the ones the map gives (no more can be built), 1 not available.
        # Every room, trap, door and spell can be used from the start; no
        # creature comes (there is no Portal), each keeper has its own from the start.
        variables = []
        for number in self.keepers:
            def available(category, kinds, value):
                for kind in kinds:
                    variables.append((2, number * 0x10000 + category, kind, value))
            available(1, range(1, 18), 3)     # Treasury to Stone Bridge (Rooms.kwd; the hero rooms are not a keeper's)
            available(2, range(1, 47), 1)
            available(3, range(1, 16), 3)
            available(4, range(1, 9), 3)
            available(5, range(1, 13), 3)     # KeeperSpells.kwd, without the One-Shot Reaper
        # Not understood; as every multiplayer map of the game has them: kind 66 once for neutral (1) and each keeper
        # (2), kinds 74 (340), 241 and 242 (30 for each keeper) once.
        variables.append((66, NEUTRAL, 1, 0))
        for number in self.keepers:
            variables.append((66, number, 2, 0))
        variables += [(74, 340, 0, 0), (241, 4268, 0, 0), (242, 30 * len(self.keepers), 0, 0)]
        put(f"{name}Variables.kld", section(VARIABLES, info_block(0xE7, len(variables))
                                            + block(0xE8, b"".join(struct.pack("<4I", *v) for v in variables))))

        # The level: its description, the files it is made of, and the creature types it uses.
        description = bytearray(0x6453)

        def wide(offset, characters, text):
            data = text.encode("utf-16-le")[: (characters - 1) * 2]
            description[offset:offset + len(data)] = data

        wide(0x0, 0x40, f"{name}.kwd")
        wide(0x80, 0x400, self.description)
        wide(0x880, 0x40, "KeeperForge2")
        struct.pack_into("<H", description, 0x1182, 4)       # 4 in nearly every level (a count of turns)
        struct.pack_into("<H", description, 0x638C, 0x0C04)  # as every multiplayer map: the skirmish and multiplayer lists
        description[0x63B7] = 1                              # 1 in nearly every level
        description[0x63B8] = 40                             # what the game takes when it is not there
        description[0x63C1:0x63C3] = bytes((0xF7, 0x18))     # not understood; as the multiplayer maps
        description[0x6404] = len(self.keepers)                   # how many keepers

        files = [
            (0x6E, "Data\\Editor\\Terrain"), (0xF0, "Data\\Editor\\Objects"), (0x78, "Data\\Editor\\Rooms"),
            (0xAA, "Data\\Editor\\Creatures"), (0xA0, "Data\\Editor\\CreatureSpells"), (0x82, "Data\\Editor\\Traps"),
            (0x8C, "Data\\Editor\\Doors"), (0x104, "Data\\Editor\\Shots"), (0x96, "Data\\Editor\\KeeperSpells"),
            (PLAYERS, f"Data\\Editor\\Maps\\{name}Players.kld"), (MAP, f"Data\\Editor\\Maps\\{name}Map.kld"),
            (TRIGGERS, f"Data\\Editor\\Maps\\{name}Triggers.kld"), (VARIABLES, "Data\\Editor\\GlobalVariables.kwd"),
            (VARIABLES, f"Data\\Editor\\Maps\\{name}Variables.kld"), (THINGS, f"Data\\Editor\\Maps\\{name}Things.kld"),
        ]
        # The keepers' creatures and the heroes, as the Tycoon map lists them.
        creature_types = [1, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 22, 23, 24, 45, 13, 14, 15, 16, 17, 18, 19, 20, 25]
        file_list = b""
        for kind, path in files:
            assert len(path) < 64, path
            file_list += struct.pack("<II", kind, 0) + path.encode("ascii").ljust(64, b"\0")
        # First block: the counts of files and of creature types, 10649 (as every level of the game; not understood),
        # two dates. The creature types follow the file list inside its block.
        first = block(0xDD, struct.pack("<HHI", len(files), len(creature_types), 10649) + DATE + DATE)
        level = (first + block(0xDF, bytes(description))
                 + block(0xDE, file_list + b"".join(struct.pack("<I", t) for t in creature_types)))
        put(f"{name}.kwd", section(LEVEL, level))
        print(f"Wrote {name} ({WIDTH} x {HEIGHT}) into {OUT}")


def make_auto_test_map():
    level = Level("KF2 Auto Test", "KeeperForge2 test map: set keepers 2, 3 and 4 to computer players and let them play. "
                  "You are sealed in a test dungeon of your own; the log shows which fixes acted.",
                  (KEEPER1, KEEPER2, KEEPER3, KEEPER4))
    level.player(GOOD, 0, 1, (0, 0), "Good Player")
    level.player(NEUTRAL, 0, 1, (0, 0), "Neutral Player")

    # You: sealed in Impenetrable Rock at the top left, with a test bench of rooms.
    level.box(1, 1, 26, 26, IMPENETRABLE_ROCK, NEUTRAL)
    level.box(2, 2, 24, 24, CLAIMED_PATH, KEEPER1)
    you = (7, 7)
    level.heart(*you, KEEPER1)
    level.box(13, 3, 17, 7, HATCHERY, KEEPER1)
    level.box(19, 3, 23, 7, WORKSHOP, KEEPER1)
    level.box(13, 10, 17, 14, LAIR, KEEPER1)
    level.box(19, 10, 23, 12, TREASURY, KEEPER1)
    level.box(3, 14, 7, 18, TORTURE_CHAMBER, KEEPER1)
    level.box(9, 14, 13, 18, PRISON, KEEPER1)
    for dx, dy in ((4, -1), (4, 1), (-4, -1), (-4, 1)):
        level.keeper_creature(you[0] + dx, you[1] + dy, IMP, KEEPER1)
    for i, kind in enumerate([TROLL, TROLL, MISTRESS, MISTRESS, BILE_DEMON, BILE_DEMON, DARK_ELF, GOBLIN]):
        level.keeper_creature(14 + i % 4, 16 + i // 4, kind, KEEPER1, level=5)
    # Three weak heroes on their own ground in the bench's corner, for your creatures to beat.
    level.box(19, 19, 24, 24, CLAIMED_PATH, GOOD)
    for x, y, kind in ((21, 21, KNIGHT), (23, 21, WIZARD), (21, 23, THIEF)):
        level.hero_creature(x, y, kind, level=1)
    # For the Vampire mod (flight from level 5, teleports from level 3): a pool of water and one of lava below the
    # Torture Chamber and Prison, two Vampires of level 5 and one of level 3 beside them.
    level.box(3, 20, 6, 23, WATER, NEUTRAL)
    level.box(10, 20, 13, 23, LAVA, NEUTRAL)
    for x, y, vampire_level in ((8, 20, 5), (8, 23, 5), (15, 21, 3)):
        level.keeper_creature(x, y, VAMPIRE, KEEPER1, level=vampire_level)
    level.player(KEEPER1, 30000, 0, you, "You")

    # Keeper 2, rich, bottom left.
    rich = (12, 51)
    level.box(3, 40, 25, 60, CLAIMED_PATH, KEEPER2)
    level.heart(*rich, KEEPER2)
    level.box(3, 41, 7, 45, TREASURY, KEEPER2)
    level.box(9, 41, 11, 41, LAIR, KEEPER2)             # 3 tiles: counted as lost, so it builds a Lair again
    level.box(15, 41, 19, 45, LIBRARY, KEEPER2)
    level.box(21, 41, 25, 45, TRAINING_ROOM, KEEPER2)
    level.box(19, 47, 23, 51, HATCHERY, KEEPER2)
    level.box(17, 55, 19, 57, PRISON, KEEPER2)
    level.box(21, 55, 23, 57, TORTURE_CHAMBER, KEEPER2)
    level.box(3, 47, 4, 47, WORKSHOP, KEEPER2)          # 2 tiles: counted as lost, so it builds one again
    level.box(3, 30, 9, 36, GOLD, NEUTRAL)
    level.box(26, 56, 30, 60, GOLD, NEUTRAL)
    for dx, dy in ((5, -1), (5, 1), (-5, -1), (-5, 1), (5, 3), (-5, 3)):
        level.keeper_creature(rich[0] + dx, rich[1] + dy, IMP, KEEPER2)
    theirs = [WARLOCK, WARLOCK, WARLOCK, BILE_DEMON, BILE_DEMON, DARK_ELF, DARK_ELF, GOBLIN, GOBLIN, GOBLIN, MISTRESS,
              MISTRESS, TROLL, TROLL, BLACK_KNIGHT, DARK_ANGEL]
    for i, kind in enumerate(theirs):
        level.keeper_creature(4 + i % 8, 57 + i // 8 * 2, kind, KEEPER2, level=8)
    level.box(17, 59, 19, 60, GRAVEYARD, KEEPER2)
    # Heart defense over lava: a gap in the heart's ring (north), lava, then two heroes on their own ground, 3 steps from
    # the heart room.
    level.box(11, 48, 13, 48, CLAIMED_PATH, KEEPER2)
    level.box(11, 47, 13, 47, LAVA, NEUTRAL)
    level.box(11, 46, 13, 46, CLAIMED_PATH, GOOD)
    for x in (11, 13):
        level.hero_creature(x, 46, KNIGHT, level=2)
    # Not through walls: three heroes in a pocket of Impenetrable Rock against the south of the ring, 2 tiles from the
    # heart room in a straight line but not reachable.
    level.box(10, 55, 14, 56, IMPENETRABLE_ROCK, NEUTRAL)
    level.box(11, 55, 13, 55, CLAIMED_PATH, GOOD)
    for x in (11, 12, 13):
        level.hero_creature(x, 55, WIZARD, level=1)
    # Weak heroes on its own land beside its creatures: knocked out there (Prison or Graveyard), or killed (bodies).
    for x, y, kind in ((13, 58, KNIGHT), (14, 59, ELVEN_ARCHER), (15, 58, MONK), (16, 59, THIEF)):
        level.hero_creature(x, y, kind, level=1)
    level.player(KEEPER2, 20000, 0, rich, "Rich computer")

    # Keeper 3, poor, on the right, with its own Portal for creatures that leave.
    poor = (50, 32)
    level.box(40, 22, 61, 42, CLAIMED_PATH, KEEPER3)
    level.heart(*poor, KEEPER3)
    level.box(56, 24, 58, 26, PORTAL, KEEPER3)
    level.box(41, 23, 45, 27, LAIR, KEEPER3)
    level.box(41, 37, 45, 41, HATCHERY, KEEPER3)
    level.box(56, 38, 58, 40, TREASURY, KEEPER3)
    for dx, dy in ((5, -1), (5, 1), (-5, -1), (-5, 1), (2, 7), (0, -5)):
        level.keeper_creature(poor[0] + dx, poor[1] + dy, IMP, KEEPER3)
    # Heart defense over water: a gap in the heart's ring (south), water, then three heroes on their own ground.
    level.box(49, 35, 51, 35, CLAIMED_PATH, KEEPER3)
    level.box(49, 36, 51, 36, WATER, NEUTRAL)
    level.box(49, 37, 51, 37, CLAIMED_PATH, GOOD)
    for x, kind in ((49, KNIGHT), (50, ELVEN_ARCHER), (51, MONK)):
        level.hero_creature(x, 37, kind, level=1)
    # Strong heroes on its land: its level 3 creatures go down on their own land (carried to its Lair).
    for x, y, kind in ((59, 34, KNIGHT), (60, 35, WIZARD), (59, 36, ELVEN_ARCHER)):
        level.hero_creature(x, y, kind, level=6)
    for i, kind in enumerate([GOBLIN, GOBLIN, GOBLIN, GOBLIN, DARK_ELF, DARK_ELF, WARLOCK, WARLOCK, BILE_DEMON, MISTRESS]):
        level.keeper_creature(47 + i % 5, 39 + i // 5, kind, KEEPER3, level=3)
    level.player(KEEPER3, 0, 0, poor, "Poor computer")
    # A Library of the rich keeper's that touches only the poor keeper's land, for its Imps to capture, and a small one
    # inside its land beside its heart, which they reach at once.
    level.box(44, 43, 54, 47, LIBRARY, KEEPER2)
    level.box(55, 29, 57, 31, LIBRARY, KEEPER2)

    # Keeper 4, idle, top right: sealed in Impenetrable Rock, everything researched, nothing to fight. Warlocks (research)
    # and Trolls (the Workshop) soon have nothing to do; a Lair, Hatchery and Treasury with gold keep them otherwise happy.
    idle = (44, 9)
    level.box(38, 1, 62, 18, IMPENETRABLE_ROCK, NEUTRAL)
    level.box(39, 2, 61, 17, CLAIMED_PATH, KEEPER4)
    level.heart(*idle, KEEPER4)
    level.box(50, 3, 54, 7, LIBRARY, KEEPER4)
    level.box(56, 3, 57, 3, WORKSHOP, KEEPER4)          # 2 tiles: counted as lost, so it builds one again
    level.box(50, 11, 54, 15, LAIR, KEEPER4)
    level.box(56, 11, 60, 15, HATCHERY, KEEPER4)
    level.box(56, 6, 60, 8, TREASURY, KEEPER4)
    for dx, dy in ((5, -1), (5, 1), (-4, -5), (-4, 5)):
        level.keeper_creature(idle[0] + dx, idle[1] + dy, IMP, KEEPER4)
    for i, kind in enumerate([WARLOCK, WARLOCK, WARLOCK, WARLOCK, TROLL, TROLL, TROLL]):
        level.keeper_creature(41 + i, 15, kind, KEEPER4, level=8)
    # A Prison and no Torture Chamber or Graveyard, and three weak heroes on its land: all to the Prison, those meant for
    # torture healed, and a Torture Chamber built first.
    level.box(58, 2, 60, 4, PRISON, KEEPER4)
    for x, y, kind in ((58, 17, KNIGHT), (60, 17, THIEF), (61, 16, MONK)):
        level.hero_creature(x, y, kind, level=1)
    level.player(KEEPER4, 20000, 0, idle, "Idle computer")

    # Neutral rooms in a little dirt, one near each computer, and no neutral Portal anywhere.
    level.box(28, 47, 34, 53, DIRT_PATH, NEUTRAL)
    level.box(29, 48, 33, 52, TRAINING_ROOM, NEUTRAL)
    level.box(31, 22, 37, 28, DIRT_PATH, NEUTRAL)
    level.box(32, 23, 36, 27, LIBRARY, NEUTRAL)

    # Heroes in the middle, on their own ground: Imps and Dwarfs among them.
    level.box(29, 33, 36, 40, CLAIMED_PATH, GOOD)
    for i, kind in enumerate([IMP, IMP, IMP, DWARF, DWARF, DWARF, KNIGHT, WIZARD, ELVEN_ARCHER, MONK]):
        level.hero_creature(30 + i % 4 * 2, 34 + i // 4 * 2, kind, level=2)
    # A squad of heroes against each computer's land, so they fight (and take prisoners) from the start.
    level.box(26, 40, 28, 45, CLAIMED_PATH, GOOD)
    for x, y, kind in ((27, 41, KNIGHT), (27, 43, ELVEN_ARCHER), (27, 45, WIZARD), (26, 42, DWARF), (26, 44, IMP)):
        level.hero_creature(x, y, kind, level=1)
    level.box(37, 30, 39, 35, CLAIMED_PATH, GOOD)
    for x, y, kind in ((38, 31, KNIGHT), (38, 33, MONK), (38, 35, THIEF), (37, 32, DWARF), (37, 34, IMP)):
        level.hero_creature(x, y, kind, level=1)
    level.write()


make_auto_test_map()
