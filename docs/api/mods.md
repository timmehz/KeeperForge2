# Mods

## Our own mods
The mods we make are not in KeeperForge2's source but in a folder of their own beside it, KeeperForge2_Mods, each a project to
read and copy from: ArcaneVaultMod (a new room; the smallest), ChristmasMod (textures, meshes, objects, shared settings) and
EndlessKeeperMod (a whole level written from scratch at start and again in `OnLevelLoad` from the host's shared seed).
Its README says how to build them and start your own.

## Where mods go
```
KeeperForge2\mods\
  <Mod Name>\          any folder name, for the player only
    <mod_name>.dll     the mod; known by this file name
    config.yml         the mod's settings (created if missing)
    (other .dll files) the mod's own libraries, if any
```
- Each mod is its own project, built into its own DLL; KeeperForge2 has no
  mods built in.
- The runtime (injected by the launcher) loads the mods when it starts
  (ModManager::Initialize). Folders, then the DLLs
  in each, are taken in sorted order, so the order is the same on every
  machine.
- Each DLL is loaded with its own folder searched for its libraries. A DLL
  that exports `KeeperForge2_CreateMod` is a mod; others are left loaded
  as libraries.
- Two mods with the same DLL name: the second is skipped with a warning.
- Any DLL in there runs inside the game with full rights. Only install mods
  you trust.
- Not done yet: turning mods on and off. Players' mods are compared in
  multiplayer (see "Same mods for every player").

## Game data (mods and Flame packs)
- A mod folder may hold a `data\` folder with files at the same paths as the game's `Data` folder
  (`KeeperForge2\mods\<Mod Name>\data\Meshes\...`, `...\data\editor\Creatures.kwd`, ...). A mod may be data only (no DLL).
- Flame resource packs are read too, as they are: `flame\resources\<pack>\data\...` in the game folder. config.yml
  `flame_packs`: `all` (default: every pack folder, the first by name wins), `off`, or pack names joined by `;` (the
  first named wins, as in Flame's own list).
- Which file wins: a mod over a Flame pack over the game; among mods, the later one by folder name.
- What is covered (ModData.cpp):
  - the game's file lists for Meshes, EngineTextures, sprite, frontend, paths, editor, text, Texture and palette: our
    folders are put in front of the game's own after it has made its lists (0x55C700);
  - files the game opens by path for reading (0x5B3980): level files and the shared lists such as Creatures.kwd. A
    path under the game's `Data` folder is taken from the first mod or pack holding the same file.
- Not covered yet: sounds and music (read by their own paths), and KeeperForge2's own level editor, which reads level
  files itself (LevelFiles) and still sees the game's.
- The log says which mods and packs give files (Info); each folder and the first file taken from one are at Debug.

## Adding creature types (ModContent.h)
A mod DLL may also export `KeeperForge2_RegisterContent`. It is called once, right after the mod's `Initialize`, in the
mods' load order (folders sorted by name), before the game has read any of its data:
```cpp
#include "IMod.h"
#include "ModContent.h"
KEEPERFORGE2_MOD_EXPORT void KeeperForge2_RegisterContent(KeeperForge2::IModContent& content) {
	auto& creatures = content.Creatures();
	// A new type made from the Dark Angel (23), with its own name.
	if (auto* angel = creatures.AddCopy(23, "Fallen Angel")) {
		std::uint8_t* record = angel->GetRecord();
		// Change fields in place; the layout is in docs/game/creature-types.md (health, flags, attractions, art names...).
	}
}
```
- `AddCopy(from, name)` copies a type (a base type, or one added before) under a new name (up to 31 characters).
  `AddRecord(bytes, size)` adds a whole record as a creature list holds it (cut or filled with zeros to the list's
  record size). `Find(name)` finds a type any mod added. `GetBaseTypeCount()` is how many the game's own list has.
- `AddPowers(type, powers, count)` gives a type, the game's own or an added one, more spells: each a creature spell (its place in
  CreatureSpells.kwd, from 1) and the level it comes at, a hundred in all with its own. `SetPowerSelection(type, selection)` says whether
  its ready spells take turns (Rotation, the default) or are picked at random. `SetOwnPower` changes one of its own three, `SetSpecialAbility` and `SetSpecialPower` what keys 5 and 6 do while
  possessing it. docs/game/creature-spells.md.
- A type's id is its place in the list from 1: the base list's count plus its place among the added ones. With the
  same mods in the same order every machine gives the same ids. Ids are bytes, so there are at most 255 types.
- How it reaches the game (CreatureRegistry.cpp): the base list is the Creatures.kwd the game would read, with mods'
  and Flame packs' data folders (see above). When the game opens `Data\editor\Creatures.kwd` it gets
  `KeeperForge2\cache\Creatures.kwd`, written once with the added types at the end. Types added after that are left
  out with a warning.
- The art (meshes, textures, portraits), text and sounds a new type names come from the mod's data folder.
- Portals: types past the 46th get places in each player's portal table (see docs/game/creature-types.md).
- A level that carries its own creature list (a `...Creatures.kld` or `...Globals.kld` its file list names, in place
  of the shared list) gets the added types too: when the game opens such a file, it gets a copy in
  `KeeperForge2\cache\levels` with the added types after the level's own, made again at each open. A type the list
  already has by name (case ignored) is not added again: a level our editor saved with the mods' types in it keeps its
  own copy of them. Ids follow the list's own types, so in a level with more types of its own than the shared list a
  mod's type has another id there (a warning names it); `GetId()` is its id in the shared list. Lists are only
  recognized by those two file name endings. [unverified in game]
- Our level editor shows the added types the same way (shared list as the game reads it, from mods' and Flame packs'
  data folders, or the level's own list, then the added types), with the icon of the stock type a copy was made from.
  They are written into the level only when its creature types are changed and saved. Added types cannot be deleted
  in the editor (they would come back).
- Every player having the same mods is checked by ModCheck (below).

## Adding rooms (ModContent.h) [tested in game]
`content.Rooms()` works like `Creatures()`. A room is two records: its own (Rooms.kwd) and its terrain's (Terrain.kwd: the
floor and walls it is built of), so `AddCopy` copies both:
```cpp
KEEPERFORGE2_MOD_EXPORT void KeeperForge2_RegisterContent(KeeperForge2::IModContent& content) {
	// A new room made from the Library (6): it does what a Library does, with its own name, art and settings.
	if (auto* vault = content.Rooms().AddCopy(6, "Arcane Vault")) {
		std::uint8_t* room = vault->GetRecord();           // Rooms.kwd layout, docs/game/room-types.md
		std::uint8_t* terrain = vault->GetTerrainRecord(); // Terrain.kwd layout
	}
}
```
- Ids: the room's type is after the room list's own (27 on for the stock 26), its terrain's after the terrain list's last
  (42 on). The same mods in the same order give the same ids everywhere. `GetBehavesLike()` is the stock room it copies.
- What it does: the game picks each room's behavior from a table by its type, which only reached type 26. KeeperForge2
  makes the table larger, and an added room gets the entry of the room it was copied from. Everywhere else the game tests
  a room's type (creature jobs, the player's room searches and counts, the interface) an added room counts as the room it
  copies, while a search for the added room's own type still finds it (docs/game/room-types.md, "Step 5").
- A sample mod, with its project, is ArcaneVaultMod in the KeeperForge2_Mods folder (a Library copy with code of its own, and
  the same room as a content.yml).
- Building it: the side panel's Rooms tab lists every room the keeper may build, so an added room shows there. A level that
  does not name an added room (every stock level) gives each keeper the copied room's availability; one that names it (its
  Variables) decides as usual.
- How it reaches the game (RoomRegistry.cpp): `KeeperForge2\cache\Rooms.kwd` and `Terrain.kwd` with the added records at the
  end, read in place of the game's; a level's own `...Globals.kld` gets a copy with them too.
- Our level editor shows added rooms on its Rooms tab with the copied room's icon.
- A room's own code (DLL mods): `SetEventHandler(handler, context)` on the added room. The handler gets each
  `RoomEvent` of each room of that type: `Tick` (every game turn), `SizeChanged`, `Damaged`, `AfterLoad` (set up again
  after a load) and `Removed`, with a `ModRoom` (tag, type, owner's player number, size in tiles, first tile, and the
  game's room object). Returning true also runs what the copied room does for that event, after the handler; false skips
  it (for `Tick`, also the game's usual room work that turn). It is part of the game's simulation: it must give the same
  results on every machine (`IModGame::Random` for random numbers, no clocks).
```cpp
bool VaultEvent(KeeperForge2::RoomEvent event, const KeeperForge2::ModRoom& room, void* context) {
	if (event == KeeperForge2::RoomEvent::Tick) {
		// Something of the mod's own each turn, then the Library's own tick.
	}
	return true;
}
// In KeeperForge2_RegisterContent, after AddCopy:
vault->SetEventHandler(&VaultEvent, nullptr);
```
- What the game shows for it [written, not tested in game]: `SetShownName(text)` and `SetDescription(text)` (UTF-8) give
  the room a name and description of its own in place of the copied room's, and `SetCost(gold)` its price per tile. The
  texts are mod texts (below); the record's own name (the one AddCopy gave, used to find it) stays as it was. Which of the
  room record's text ids is the name and which the description is not confirmed in game yet (docs/game/room-types.md).
- Mod texts: `IModContent::AddText(text)` gives a text of the mod's own an id (from 0xF000) that any record field holding
  a text id may use. KeeperForge2 answers the game's text lookup for those ids (ModTexts.cpp, the lookup at 0x62D960).
- Mana (DLL mods, from simulation code only): `IModGame::GetMaxMana(player)` and `AddMana(player, amount)`. AddMana keeps
  the player's mana between 0 and its most, as the game does, and returns how much it changed by. The sample's vault uses
  it to give its keeper mana every 10 seconds by its size.

- A look of its own [written, not tested in game]: a room of the Library's kind is built of ten meshes, its third art
  resource's name (room record offset 0xC8) with 0 to 9 after it. A mod names its own there and gives the meshes and
  their textures in its data folder: `data\Meshes\<name>0.kmf` to `<name>9.kmf`, and each texture a material names as
  `data\EngineTextures\<texture>.png`. What each piece is, the mesh format and the texture rule are in
  docs/game/room-meshes.md. The Arcane Vault sample makes its art in code (its Art\make_art.py).
- The room's objects (record bytes 0x39A to 0x3A1, object ids): the Library has its Book Case first.

## Rooms and creatures with no code (content.yml) [tested in game]
A mod folder may hold a `content.yml` instead of (or as well as) a DLL. It is read after the folder's DLLs, folders in name
order, and it is part of the mods check, so every player must have the same file. Each line is `<what>: <value>`:
```yaml
# A room: a copy of the Library under a new name, with another icon and some bytes changed.
room.Arcane Vault.copy: Library
room.Arcane Vault.name: Arcane Vault
room.Arcane Vault.description: Magic seeps from its walls. Creatures study here as in a Library.
room.Arcane Vault.cost: 1200
room.Arcane Vault.resource.0: ArcaneVaultIcon
room.Arcane Vault.terrain.set.0x196: 05 00
# A creature type: a copy of the Dark Angel.
creature.Fallen Angel.copy: Dark Angel
creature.Fallen Angel.set.0xF0C: E8 03
# Spells, for the game's own creatures too.
creature.Warlock.spells: Knives at 3, Disruption at 5, Wizard Firebomb 1 at 6
creature.Warlock.spell-choice: random
# One of its own three, and its special ability (key 5 while possessing it).
creature.Mistress.spell.3: Disruption at 10
creature.Mistress.special.1: Wind at 8
# A creature becoming another at a level (the game's own or added ones).
creature.Warlock.transform: Wizard at 2
```
- `spell.`, `shot.`, `effect.` and `element.` lines add a creature spell, a shot (projectile), an effect or an effect element
  (particle), each a copy of one there is. The ones used by others come first. [tested in game]
  ```yaml
  element.Frost Spark.copy: Fire Ball Element 0
  element.Frost Spark.look: FrostSpark
  effect.Frost Trail.copy: Fireball Shot Effect
  effect.Frost Trail.elements: Frost Spark
  shot.Frost Ball.copy: Fireball
  shot.Frost Ball.damage: 120
  shot.Frost Ball.effect-flying: Frost Trail
  spell.Frost Ball.copy: Warlock Fireball
  spell.Frost Ball.shot: Frost Ball
  creature.Warlock.spells: Frost Ball at 4
  ```
  - `look`: the art, of the kind the copied one has: a picture (`data\EngineTextures\<name>.png` in the mod's folder, or
    `<name>0.png` on for an animation) or a mesh (`data\Meshes`). A spell's is its picture while possessing a creature.
  - `sprite` (not spells): a picture facing the player in place of whatever art the copied one had: its name, its size in tiles, then
    if wanted the number of frames (2 to 32, files `<name>0.png` on), `alpha` and `once`. It is added to what is behind it, so black
    shows nothing; with `alpha` it covers by its transparency. `once`: it stops at the last frame.
  - `light` (shots, effects): red, green, blue (0 to 511) and the radius in tiles.
  - `elements` (effects): up to eight, separated by commas. `amount`: how many a game turn. `lifetime`: for how many turns.
    `effect-next`: another effect with it. `effect-end`: one when it is over.
  - Elements: `size` (times the picture's own) and `lifetime` (game turns).
  - `shot` (spells): the shot it casts.
  - Shots: `damage`, `speed` (tiles a game turn), `lifetime` (game turns), `effect-flying`, `effect-start`, `effect-end`,
    `effect-hit-wall`, `effect-hit-lava`, `effect-hit-water`, `effect-hit-thing` (effects, or none), and `shot-end`,
    `shot-hit-wall`, `shot-hit-lava`, `shot-hit-water`, `shot-hit-thing` (another shot it becomes, or none).
  - A copy of Lightning Shot or Disruption keeps the game's own rules for them (no flight and a target needed; kills at once) while its
    process (0xC7) is the same.
  - VoidOrbMod in KeeperForge2_Mods is a whole spell made this way.
  - `set.<offset>` for everything else (docs/game/effects.md). In code: `IModContent::CreatureSpells()`, `Shots()`, `Effects()`
    and `EffectElements()`.
- `copy` makes the thing (a room or creature by its name, case ignored, or its number; one added before also works). It
  must come before the thing's other lines.
- `name` and `description` (rooms): the text the game shows for it, in place of the copied room's. `cost` (rooms): its
  price per tile in gold (0 to 65535).
- `spells` (creatures): `<spell> at <level>`, separated by commas, added after those it has, a hundred in all. A spell by its name in
  CreatureSpells.kwd (case ignored) or its number; without a level it comes at 1. `spell-choice`: `in turn` (the default) or
  `random`. These two, and the two below, also work on the game's own creatures, without a `copy`. [tested in game]
  While possessing a creature, keys 1 to 4 choose the first four icons shown and Shift with 1 to 7 the ones after them. With more than
  ten spells, Ctrl with 1 to 0 turns to a page of ten; spells not learned yet take no place. Melee is the first icon of the first page only.
- `transform` (creatures): `<creature> at <level>`: a creature of this type that reaches the level (1 to 10) becomes one of that
  type, at the same place, level, owner and share of health; also for the game's own creatures. One a type; a circle is refused.
  In code: `Creatures().SetTransformation(type, level, into)`. docs/game/creature-transform.md. [tested in game]
- `spell.1` to `spell.3` (creatures): `<spell> at <level>` in place of one of its own three, or `none`. The third is the last one it
  learns. [tested in game]
- `special.1` and `special.2` (creatures): its special ability on key 5 and on key 6 while possessing it. For the first `pick up workers`,
  `turn to bat`, `disguise`, `pray` or `fear attack`, for the second `hypnotise`, for both `none` or `<spell> at <level>`: the key then
  chooses that spell, and the creature also uses it by itself. The game's abilities were made for certain creatures and may look odd
  on others. [spells tested in game, the game's abilities not]
- `resource.0` to `resource.10` (rooms): the name of one of the room's 11 art resources (63 characters at most).
- `set.<offset>` (both) and `terrain.set.<offset>` (rooms): hex bytes written into the record at that offset (decimal or
  0x). The layouts are in docs/game/room-types.md and creature-types.md. The name (the first 32 bytes), the ids
  KeeperForge2 gives and a room's place on the Rooms tab cannot be set.
- A line that cannot be used is left out with a warning in the log naming the file and line.

## Same mods for every player (multiplayer)
- ModCheck.cpp knows this machine's KeeperForge2 version (from the build), a hash of its KeeperForge2 DLL (another
  build of the same version may play differently) and a fingerprint of what mods change in the game: every mod DLL
  (folder and file name, contents) and the editor data (creature lists, levels: any file under the data folder's
  editor folder) of every mod and Flame pack in use, in priority order. Art, text and sounds are left out: they do not
  put the game out of step.
- The host writes them into the lobby's creature list with the session options (11 free bytes of rows 1 to 4, the
  game's own creature rows: all but row 4's last, which holds the co-op parts; bit 0x40 of the first row's options
  byte says they are there), so they reach every player.
- Steam games: each machine also puts them on itself in the Steam lobby (lobby member data "kf2":
  "v=1.2.3;b=XXXXXXXX;m=XXXXXXXX", SteamMultiplayer.cpp). When the level starts, every machine (the host too) compares
  with every other member of the Steam lobby and the chat names who differs (at most two lines about players, then
  "any of them in this game will put it out of step"); the log has every difference. Members who are in the Steam
  lobby but not in this game are compared too. Without a Steam lobby, the lobby rows below are used (joining players
  only).
- Each machine logs its own (Info). A player who joins logs what differs (warnings), and when the level starts the
  game's chat shows it: the host's KeeperForge2 version when it is not the same, another build of the same version,
  mods or Flame packs not the same, and that the game will go out of step. A host that sent nothing (an older
  KeeperForge2) is noticed too. The chat lines come from GoodPlayer's hook of the interface set-up (0x419180), which
  calls ModCheck::OnInterfaceReady.
- Mods are not sent from the host to the players: mod DLLs are programs (taking them from any host would run its code
  on every player's machine), the game's own TCP/IP games have no way to send files, and mods cannot be swapped while
  the game runs (their hooks and the game's file lists are set up at start).
- Not done yet: keeping a player with other KeeperForge2 or mods from starting.

## Writing a mod
```cpp
#include "IMod.h"
class MyMod final : public KeeperForge2::IMod {
	const char* GetName() const override { return "My Mod"; }
	const char* GetAuthor() const override { return "Me, Someone Else"; }
	const char* GetDescription() const override { return "What it does."; }
	const KeeperForge2::ModSetting* GetSettings(std::size_t& count) const override {
		static const KeeperForge2::ModSetting settings[] = {
			{ "speed", "2", "How fast things go." },
		};
		count = std::size(settings);
		return settings;
	}
	bool Initialize(const KeeperForge2::IModConfig& config) override {
		const char* speed = config.Get("speed", "2");
		return true;
	}
	void Shutdown() override {}
};
KEEPERFORGE2_MOD_EXPORT KeeperForge2::IMod* KeeperForge2_CreateMod() { return new MyMod(); }
```
- The runtime deletes the mod at shutdown, before unloading its DLL.
- Build with the same compiler and settings as KeeperForge2 (32-bit, MSVC):
  the interface is C++. Settings are plain C strings and values are read
  through IModConfig, so no runtime functions need linking.

## The mod API: log, hooks, events, game state (ModApi.h)
A mod DLL may also export `KeeperForge2_UseApi`. It is called once, right before the mod's `Initialize`; the api stays
valid until the mod's `Shutdown` has returned. Keep the reference:
```cpp
#include "IMod.h"
#include "ModApi.h"
namespace { KeeperForge2::IModApi* api = nullptr; }
KEEPERFORGE2_MOD_EXPORT void KeeperForge2_UseApi(KeeperForge2::IModApi& given) { api = &given; }

// In Initialize:
api->Log().Info("Hello from my mod.");
api->Events().OnGameTurn([](void*) {
	auto& game = api->Game();
	if (game.GetGameTurn() % 200 == 0 && game.Random(100) < 10) api->Log().Info("A tenth of the time, every 200 turns.");
}, nullptr);
const auto target = api->Hooks().FindPattern("8B 44 24 04 56 8B F1 ?? ??");
if (target != 0) api->Hooks().Hook(target, reinterpret_cast<void*>(&MyDetour), reinterpret_cast<void**>(&original));
```
- **Log**: Trace, Debug, Info, Warning and Error, into the KeeperForge2 log with the mod's name in front. A mod's Error
  does not close the game. Any thread.
- **Hooks**, through KeeperForge2's own hook engine (mods never write game code or name raw addresses):
  `FindPattern` gives the start of the only place in the game's exe matching a byte pattern (`??` any byte); 0 when
  there is none or more than one. `Hook(target, detour, &original)` redirects the game's function there; it fails
  (logged) outside the game's exe, or where KeeperForge2 or another mod already hooks. `Unhook` takes one back; all
  of a mod's hooks are taken back when it shuts down, before its DLL is unloaded. Hook in Initialize, before the game
  runs.
- **Events**: `OnLevelStart` (each level start, before the simulation runs, after multiplayer settings are settled)
  and `OnGameTurn` (before each game turn of a level being played; not while our level editor holds the level).
  `OnLevelLoad` (newer) is called with the level's name just before the game reads its `.kwd` and the files it lists, so
  a mod may write them then (the Endless Keeper mod makes the host's map there). It is the game's level loader
  (0x50E620, from the front end's game start, before world setup) [verified in code]; restarting a level comes through it
  too, loading a saved game does not. In multiplayer the host's shared settings have arrived by then: a joining player's
  lobby message reader runs the read-back (0x549F60, from 0x5433F8) while still in the lobby [verified in code]. That the
  play mode already reads multiplayer there is [unverified]; the Endless Keeper mod logs what it saw. Each
  takes a function and a context pointer. What a callback throws is logged and the game goes on. Game turns come from
  the world tick hook of CoopCampaign.cpp: if that cannot be installed (unexpected game code), there are none.
- **Game state** (read only; on the game's thread): whether a level is played, play mode, game turn, the local player,
  a player by number (mana, heart tile), map size, a tile (terrain, owner, room type), every creature of a player or of
  all (tag, type, level, owner, health, position in 1/4096ths of a tile) in the game's own order, and a creature by tag.
- **Random**: `Random(bound)` is the shared random number. It starts again at each game turn (and level start) from
  the game's own synced seed (world + 0x15A0) and the turn, and never steps the game's seed, so the game's own random
  numbers are unchanged. The same on every machine as long as every machine calls it alike: only in simulation code
  (events, hooks of simulation functions), never for what only this machine shows. All mods share it, in load order.
- Staying in step in multiplayer: change the game only from simulation events and hooks, read only the game's state and
  `Random`, no clocks. [unverified] Whether the game's resync (each machine replays from its last save when out of
  step) runs world ticks again; a mod that keeps state of its own should take it from the game each turn.
- `GetVersion()` is KeeperForge2's version.
- `ShowHint(label, text)` (newer than Session) puts "<label>: <text>" in the chat on this machine only, as the game's own
  hints (Notices::ShowHint). Call it only for this machine's player (IModGame::GetLocalPlayer); nothing is sent or changed.
  The Endless Keeper mod says with it what a research book gave and when a new Circle of Hell is reached.
- Newer still, in IModGame: `IsAvailable(what, player, type)` reads whether a keeper may use a room, spell, trap or door now
  (the player's sorted lists the setters change: a count, then entries of the type byte and its state dword at + 1, 9 bytes
  for rooms, traps and doors, 17 for spells; state 3 usable) [verified in 0x4BAAD0 and 0x4BAF40]; `RaiseCreatureLevel(tag,
  levels)` raises a living creature with the game's own level-up (0x48B120, as reborn creatures; not past 10);
  `GetTurnsPerSecond()` the level's game turns a second from its session (20 when there is none, as the autosave reads it).
- `IModTextures::Read(name, callback, context)` (newer than ReplacePicture) hands over one of the game's textures at its largest
  size, decoded from the game's texture file, or a mod's own PNG, when asked: from OnLevelLoad on, not in Initialize. The Endless
  Keeper mod sets the game's gold and gems in each biome's stone with it, just before the level loads. [tested in game 2026-12-23: all 28 pictures made]
- `IModApi::PlaySound(category, sound, x, y, z)` (newer than ShowHint) plays one of the game's sounds at a place on this machine:
  the category as "BANK/NAME" (looked up with the sound system's + 0x1C, played with + 0x20; docs/game/sound.md), the sound's
  number in it. Which numbers a category holds is what the sound log shows (log_level debug). [written, not tested]
- Interfaces only grow at their end, so a mod built against an older ModApi.h keeps working.
- Not offered yet: changing game state through the api (a mod does that from its hooks), the game's texts, sounds.

## Changing the game's textures (IModApi::Textures)
A mod can draw over the game's own textures as the game loads them: no art of the game's is shipped, and nothing in the
simulation changes. `api->Textures().OnTexture(pattern, callback, context)` calls the callback for every copy of each
texture whose name matches (case ignored, `*` and `?`), each time the game paints one into its texture cache:
```cpp
void Snow(KeeperForge2::ModTexture& texture, void* context) {
	for (std::uint32_t y = 0; y < texture.height; ++y)
		for (std::uint32_t x = 0; x < texture.width; ++x) {
			std::uint8_t* pixel = texture.pixels + (y * texture.width + x) * 4; // red, green, blue, alpha
			const float u = (x + 0.5f) / texture.width;                            // 0 to 1: the same at every size
			// ... change pixel[0] to pixel[2]
		}
}
// In Initialize:
api->Textures().OnTexture("T_Rock_Floor*", &Snow, nullptr);
```
- `ModTexture`: the texture's name, this copy's width, height and size level (the game keeps each texture at several
  sizes, each handed over on its own), and its pixels as 8-bit red, green, blue, alpha, rows from the top. They are
  written back in the cache's own format (often 16 bits a pixel).
- Mods are called in load order, after KeeperForge2's keeper colors; each sees what the ones before it drew.
- Callbacks run on the game's thread while it draws: keep them quick. A callback that throws is logged and not called
  again.
- Ask in Initialize, before the game loads its textures. A texture already in the cache is not handed over until the
  game paints it again.
- The stock texture names, and how it works, are in docs/game/mod-textures.md. The Christmas mod
  (KeeperForge2_Mods/ChristmasMod) uses it for snow.
- `Textures()` is new: a mod that calls it needs a KeeperForge2 that has it.

`ReplacePicture(picture, texture)` changes one of the panel's or menus' pictures, by the name the game's data has for it
(`"gui\\creatures\\evil\\imp"`), for the mod's `data\EngineTextures\<texture>.png`, made to the size of the game's. Only the
screen.

Save PNG textures without color information (the sRGB and gAMA chunks): the game's old PNG reader gives up on files with both as
Windows writes them, and a checkerboard shows.

## Adding parts to the game's meshes (IModApi::Meshes) [tested in game]
A mod can put a part of its own on any of the game's meshes, animated ones included, such as a hat on a creature:
`api->Meshes().OnMesh(pattern, callback, context)` in Initialize calls the callback once for each mesh whose name matches
(without .kmf, case ignored, `*` and `?`), after every mod has loaded. The callback looks at the mesh (`GetFrameCount`,
`GetPosition(frame, index, out)`, `UsesTexture`, and other meshes with `Meshes().Find`) and gives it a part with
`AddPart(ModMeshPart)`: corners, triangles, its own texture (`data\EngineTextures\<name>.png` in the mod's folder) and
where its positions are in every frame. A tile is 1.0 wide, up is -z, creatures face +y. KeeperForge2 makes the changed
meshes at each start from the player's own files. Only the look changes. A part's `look` is `Lit` by the level's lights,
always `Bright`, or a `Glow` (light added to what is behind it); `farTriangleCount` keeps fewer triangles seen from afar. How
it works: docs/game/mod-meshes.md. The Christmas mod's SantaHats.cpp and ChristmasLights.cpp are examples.

`RemoveParts(texture)` takes away the game's own parts drawn with a texture, so a creature can get a whole new model: add its parts
first, moving with the old points (docs/game/mod-meshes.md, "A new model"). The Christmas mod's Santa.cpp is an example.

`OnTile(tileMesh, callback, context)` draws a mesh of the mod's on the map's tiles, each tile its own: the callback gets the x
and y of every tile in view with that floor ("ROCK FLOOR" for dirt paths) and names the mesh, or none. It is only the look, and
is called every frame, so it must be quick and always answer the same for the same tile. Example: the Christmas mod's
SnowDrifts.cpp.

`Preload(mesh)` reads one of the mod's meshes at once (for a level being played), so an animation's frames drawn with `OnTile` do not
stutter as each is first drawn; the game otherwise reads a mesh's file when it is first drawn (0x57EF30 with its "load now" set;
written, not tested).

`ReplaceTile(tileMesh, callback, context)` is the same, but the mod's mesh is drawn in place of the game's and turned as it was:
"ROCK WALL" and "ROCK TOP" for a block of something else (the Christmas mod's Ice.cpp).

## Adding objects (ModContent.h Objects()) [tested in game]
`content.Objects().AddCopy(from, name)` in KeeperForge2_RegisterContent makes a new object type from one of the game's (51,
the Lavatory, is a plain decoration), `SetMesh(name)` gives it a mesh (`data\Meshes\<name>.kmf` in the mod's folder), and
its record can be changed. `api->Game().AddObject(type, owner, x, y, angle)` puts one on the map, `CountObjects(type)`
counts them and `RemoveOldestObject(type)` takes the oldest away. Ask `GetId()` each time: a level with object types of its own gives it another number.
- This is the game's simulation: add objects only from game turns and the like, the same on every machine
  (`IModGame::Random`). Players' config files are not compared, so a setting that decides it must be shared (below).
- A saved game with a mod's objects in it needs the mod. docs/game/mod-objects.md. The Christmas mod's Snowmen.cpp is an
  example.

`ForEachObject(type, callback, context)` lists them with their places and `RemoveObject(tag)` takes one away.

## Adding traps (ModContent.h Traps()) [tested in game]
`content.Traps().AddCopy(from, name)` makes a new trap type from one of the game's. It has SetMesh, SetIcon, SetShownName,
SetDescription and SetCost, and:
- `SetHarmless()`: it never fires. What it does is the mod's code, in its game turn: `IModGame::ForEachTrap(type, ...)` gives each
  one's place, owner and the turn it was made on, `DestroyTrap(tag)` ends one.
- `SetBuiltAtOnce()`: no work in the Workshop.
- `SetPlacement(allowed, context)`: where it may stand, besides the game's rules. Asked by the game turn and by the cursor, so
  it must answer from the game's state alone.

Keepers can build it as soon as they have a Workshop. The computer's keepers do not choose it
by themselves; have them build it with `IModGame::PlaceTrap` (`IsComputerPlayer`, `GetGold` and `CountRooms` help). It has no row in the game settings' trap
list. Keep what changes the game (price, damage) the same for everyone, or share it (below). docs/game/trap-types.md. The
Christmas mod's Firepit.cpp is an example.

## Other words in the game's texts (ModContent.h ReplaceWords) [tested in game]
`content.ReplaceWords("Horny", "Santa")`: wherever one of the game's texts (or a creature's name in the level editor) has the words, capitals and all, it shows the others. Only
what this machine shows; the language is the player's, so a name is the best thing to look for.

More for a mod's game turn: `WalkCreatureTo` (walks a creature somewhere by the game's own path search; it stands idle there, and
`IsCreatureWalking` says whether it is still on its way; tested in game), `HoldCreature`, `ReleaseCreature` and `IsCreatureHeld`
(a held creature stands where it is and does nothing of its own until let go; not kept in saved games; tested in game;
docs/game/creature-sliding.md), `StopComputerPlayer` (the computer stops playing a keeper; call it every turn; written, not tested), `AddCreature` (makes a creature of a type for a player, standing at a place, at level 1; returns its tag) and `RemoveCreature` (takes one off the map with no death, as the level editor deletes; both written, not tested), `SetAvailable` (whether a keeper may build a room, trap or door or cast a keeper spell, set after the lobby's lists, so from a game turn) `CalmCreature` (a creature forgets its anger and is happy, so it does not want to leave), `IsTileOpen`, `TeleportCreature` (puts a creature at once on an open tile) and `SetCreatureFlying` (a creature flies, whatever its type; docs/game/creature-flight.md; the VampireMod uses both), `SetAllied` (two players allies or enemies, both ways) and `SetTile` (a tile becomes another terrain of a player, as a level's Alter Terrain Type does; a room's tile is taken out of its room first, with no refund; not into a room; all three written, not tested), `SlideCreature` (glides instead of walking, docs/game/creature-sliding.md), `BurnCreature`, `AddGold`,
`AddEffect`, `AreEnemies` and `IsOnGround`. `DigComputerPlayerTo` sends a computer keeper digging to a tile as its next job
(docs/game/computer-keepers.md; written, not tested). `IModEvents::OnReinforce` keeps walls from being reinforced.
`IModEvents::OnTileText` changes what the game says about the tile under the hand (docs/game/tile-texts.md).
`IModEvents::OnPlayerResult` can keep a player from getting its result (won or lost), so a game mode never ends by itself; asked
in the game's result setter 0x4BE630, through CustomCampaign's hook of it (being asked is tested in game 2026-12-23, the last keeper's win included; keeping a result back is not). In skirmish and multiplayer the
last keeper's win is given inside the call for the beaten one; it is asked about just after, and false takes it back.

## Settings every player must share (IModApi::Session) [written, not tested in multiplayer]
Players' config.yml files may differ, so a mod's setting that changes the game itself (how many objects it adds, how strong
something is) would put a multiplayer game out of step. Shared, everyone plays with the host's:
```cpp
// In Initialize: this machine's value (0 to 254), and what all use if the host's does not arrive.
number = api->Session().ShareSetting("snowmen", fromConfig, 24);
// In a game turn: the value in use (the host's in multiplayer, else this machine's).
const auto most = api->Session().GetSetting(number);
```
- Always share the same settings in the same order, whatever the config says: they are told apart by their order.
- They travel in spare bytes of the lobby's creature list (docs/game/session-options.md), so there is room for only a handful
  among all mods. The log says at level start which values are used and whether they are the host's.

## A mod's config.yml
```
### HEADER ###
# author: <authors, separated by ','>
# description: <description, may go on over more "# " lines>
######

# How fast things go.
speed: 2
```
- A file without the header gets one made from GetAuthor/GetDescription.
  A header already there is kept as it is and read (authors, description).
  The authors are logged when the mod loads.
- The settings follow the same automatic rules as our config.yml (see
  [logging-and-config.md](logging-and-config.md)), using the mod's
  GetSettings list. A mod that lists no settings gets every value in its
  file as it is, and the file is not changed beyond the header.
- The launcher's Settings tab shows every mod's config.yml after our own settings, a section a mod folder ("Mod: <folder>"),
  each setting with its comment, and saves changes back into that file (written, not tested). The file says nothing about
  what a value may be, so a line of the setting's comment does, and is not shown:
  - `Values: a, b, c` gives a list to pick from (`Values: on, off` a check box);
  - `Range: 2 to 4` a slider; a range wider than 1000 (a seed, `Range: 0 to 4294967295`) a box that takes digits only.
  - Without either: a check box when the value is on or off, else a text box. Mods read their config.yml at start, so the
    page marks them "needs a restart".
