#pragma once
#include <cstddef>
#include <cstdint>
// What KeeperForge2 offers a mod beyond content (part of the mod SDK, with IMod.h and ModContent.h): its log, hooks of
// the game's functions, events and the game's state. A mod DLL that exports
//   KEEPERFORGE2_MOD_EXPORT void KeeperForge2_UseApi(KeeperForge2::IModApi& api) { ... }
// has it called once, right before its Initialize. The api, and everything it hands out, stays valid until the mod's
// Shutdown has returned. All of it is for the game's own thread (the mod's Initialize, its events, its hooks' detours),
// unless it says otherwise. See docs/api/mods.md.
//
// Interfaces only grow at their end, so a mod built against an older copy of this file keeps working.
namespace KeeperForge2 {
	// The KeeperForge2 log (KeeperForge2\Logs). Each line starts with the mod's name. Any thread.
	class IModLog {
		public:
			virtual void Trace(const char* message) = 0;
			virtual void Debug(const char* message) = 0;
			virtual void Info(const char* message) = 0;
			virtual void Warning(const char* message) = 0;
			// Logged as an error, without closing the game (as KeeperForge2's own errors do).
			virtual void Error(const char* message) = 0;
		protected:
			~IModLog() = default;
	};

	// Hooks of the game's functions, through KeeperForge2's own hook engine. A mod never writes the game's code itself, and
	// never names a raw address: it finds a place by a byte pattern, then hooks it.
	class IModHooks {
		public:
			// The start of the only place in the game's exe matching a pattern such as "8B 44 ?? 04" (hex bytes, ? or ?? for
			// any byte). 0 when there is none, more than one, or the pattern cannot be read: a pattern that matches
			// several places is not specific enough to hook.
			virtual std::uintptr_t FindPattern(const char* pattern) = 0;
			// Sends calls of the game's function at target to detour; *original is then a function that runs the game's
			// own code. False if the place cannot be hooked or is hooked already (by KeeperForge2 or another mod); the log
			// says why. Best made in Initialize, before the game runs.
			virtual bool Hook(std::uintptr_t target, void* detour, void** original) = 0;
			// Takes back a hook this mod made. Every hook a mod made is taken back when it shuts down.
			virtual bool Unhook(std::uintptr_t target) = 0;
		protected:
			~IModHooks() = default;
	};

	// Called with the context the mod gave when it registered.
	using ModEventFn = void (*)(void* context);

	// When things happen in the game. Simulation events (level start, game turns) come at the same point on every
	// machine of a multiplayer game, so what a mod does in them stays in step if it reads only the game's state and
	// IModGame::Random.
	// What is said about a tile (UTF-8, about 250 characters at most); null keeps the game's. Good until the next call.
	struct ModTileText {
		// Beside the cursor, a few words.
		const char* name = nullptr;
		// In the panel's text bar.
		const char* description = nullptr;
	};
	using ModTileTextFn = void (*)(std::uint32_t x, std::uint32_t y, ModTileText& text, void* context);
	using ModReinforceFn = bool (*)(std::uint32_t x, std::uint32_t y, void* context);
	class IModEvents {
		public:
			// At each level start, before the simulation runs (multiplayer settings settled).
			virtual void OnLevelStart(ModEventFn callback, void* context) = 0;
			// Before each game turn of a level being played (not while our level editor holds the level).
			virtual void OnGameTurn(ModEventFn callback, void* context) = 0;
			// (Newer than OnGameTurn.) Asked whether a wall may be reinforced, where the game allows it: false leaves it as it is, as
			// gold and gems are. Asked in the game turn, so it must answer alike on every machine, and be quick.
			virtual void OnReinforce(ModReinforceFn allowed, void* context) = 0;
			// Asked while this machine's hand is over a tile the player has seen, with no room on it and nothing standing there that
			// has a text of its own: what to say about it instead of its terrain. Only the screen; change nothing in it.
			virtual void OnTileText(ModTileTextFn callback, void* context) = 0;
		protected:
			~IModEvents() = default;
	};

	// A player of the level being played.
	struct ModPlayer {
		// 1 the Good player (heroes), 2 neutral, 3 and up the keepers.
		std::uint8_t number = 0;
		std::int32_t mana = 0;
		// Where its Dungeon Heart is, in tiles (the game keeps 1, 1 when it has none).
		std::uint16_t heartX = 0;
		std::uint16_t heartY = 0;
	};
	// A creature of the level being played.
	// An object or a trap on the map.
	struct ModThing {
		// The game's handle for it while it is there (tags are used again after it is gone).
		std::uint16_t tag = 0;
		std::uint8_t type = 0;
		// Its owner's player number (as ModPlayer::number).
		std::uint8_t owner = 0;
		// Where it is, in 1/4096ths of a tile (tile = x >> 12).
		std::int32_t x = 0;
		std::int32_t y = 0;
		// A trap: the game turn it was made on. Objects: 0.
		std::uint32_t madeTurn = 0;
	};
	using ModThingFn = void (*)(const ModThing& thing, void* context);
	struct ModCreature {
		// Its tag: the game's handle for it while it lives (tags are used again after it is gone).
		std::uint16_t tag = 0;
		// Its type: the place in the creature list from 1 (docs/game/creatures.md; mods' types after the stock ones).
		std::uint8_t type = 0;
		std::uint8_t level = 0;
		// Its owner's player number (as ModPlayer::number).
		std::uint8_t owner = 0;
		std::int32_t health = 0;
		// Where it is, in 1/4096ths of a tile (tile = x >> 12).
		std::int32_t x = 0;
		std::int32_t y = 0;
	};
	// A tile of the map.
	struct ModTile {
		// Its terrain's id (Terrain.kwd), its owner's player number (0 none), and its room's type (Rooms.kwd; 0 none).
		std::uint8_t terrain = 0;
		std::uint8_t owner = 0;
		std::uint8_t roomType = 0;
	};
	using ModCreatureFn = void (*)(const ModCreature& creature, void* context);

	// The game's state (read only, except AddMana at the end). Everything but GetPlayMode is about the level being played: without one the counts are
	// 0 and the functions return false.
	class IModGame {
		public:
			// Whether a level is being played (its world exists).
			virtual bool InLevel() const = 0;
			// 1 campaign, 2 skirmish, 3 multiplayer.
			virtual std::int32_t GetPlayMode() const = 0;
			// The level's game turn (0 before the first).
			virtual std::uint32_t GetGameTurn() const = 0;
			// The player number this machine plays (0 when unknown).
			virtual std::uint8_t GetLocalPlayer() const = 0;
			virtual bool GetPlayer(std::uint8_t number, ModPlayer& out) const = 0;
			virtual std::uint32_t GetMapWidth() const = 0;
			virtual std::uint32_t GetMapHeight() const = 0;
			virtual bool GetTile(std::uint32_t x, std::uint32_t y, ModTile& out) const = 0;
			// Every creature a player owns (number 0: every player's), in the game's own order, the same on every machine.
			virtual void ForEachCreature(std::uint8_t owner, ModCreatureFn callback, void* context) const = 0;
			virtual bool GetCreature(std::uint16_t tag, ModCreature& out) const = 0;
			// The shared random number: 0 to bound - 1 (0 for bound 0). The same on every machine when every machine
			// calls it alike: only from simulation events and the game's simulation code, never for what only this
			// machine shows. Started again at each game turn from the game's own synced seed (which it never changes).
			virtual std::uint32_t Random(std::uint32_t bound) = 0;
			// A keeper's most mana (0 when there is no such player).
			virtual std::int32_t GetMaxMana(std::uint8_t player) const = 0;
			// Changes the game: only from simulation code (game turn events, room events, hooks of the game's simulation
			// functions), so every machine does it alike. Adds mana to a player (negative takes it away), kept between 0 and
			// its most mana as the game keeps it; returns how much it changed by.
			virtual std::int32_t AddMana(std::uint8_t player, std::int32_t amount) = 0;
			// Changes the game (simulation code only, as AddMana): puts an object on the map. type is its id (a mod's own:
			// IObjectType::GetId), owner a player number (2 neutral), x and y in 1/4096ths of a tile, angle 0 to 2047 for a full
			// turn. False if there is no such type, player or tile, or the level has no room for more things.
			virtual bool AddObject(std::uint8_t type, std::uint8_t owner, std::int32_t x, std::int32_t y, std::uint16_t angle) = 0;
			// How many objects of a type are on the map.
			virtual std::uint32_t CountObjects(std::uint8_t type) const = 0;
			// Changes the game (simulation code only, as AddMana): takes away the object of a type that has been on the map the
			// longest, also counting from before a saved game was loaded. False if there is none.
			virtual bool RemoveOldestObject(std::uint8_t type) = 0;
			// (Newer than RemoveOldestObject from here on. Everything that changes the game: simulation code only, as AddMana.)
			// Every object of a type, the newest first, in the same order on every machine. Remove them after it, not in callback.
			virtual void ForEachObject(std::uint8_t type, ModThingFn callback, void* context) const = 0;
			// Takes an object away by its tag. False if that is not an object.
			virtual bool RemoveObject(std::uint16_t tag) = 0;
			// Every finished trap of a type (ITrapType::GetId), in the same order on every machine. Remove them after it.
			virtual void ForEachTrap(std::uint8_t type, ModThingFn callback, void* context) const = 0;
			// Destroys a trap by its tag as selling does, but pays nothing. False if that is not a trap.
			virtual bool DestroyTrap(std::uint16_t tag) = 0;
			// Gives a keeper gold (more than 0), as if it came from that tile: into their Treasuries and Heart, what does not fit
			// onto the tile. The amount floats up from it, as when something is sold.
			virtual bool AddGold(std::uint8_t player, std::int32_t amount, std::uint32_t tileX, std::uint32_t tileY) = 0;
			// Whether two players fight each other.
			virtual bool AreEnemies(std::uint8_t player, std::uint8_t other) const = 0;
			// Whether a creature is on the map (not held in a hand) and on its feet, not flying.
			virtual bool IsOnGround(std::uint16_t creature) const = 0;
			// In the coming turn the creature does not walk: it glides by this much (1/4096ths of a tile, at most half a tile) with
			// its animation standing still, and stops at walls. Once for each turn it is to glide.
			virtual bool SlideCreature(std::uint16_t creature, std::int32_t x, std::int32_t y) = 0;
			// Sets a creature on fire for this many turns: flames on it, and damage a turn counted as byPlayer's. A fire or poison on
			// it that has more damage left is kept. Saved with the game.
			virtual bool BurnCreature(std::uint16_t creature, std::uint8_t byPlayer, std::uint16_t turns, std::uint16_t damageEachTurn) = 0;
			// Makes one of the game's effects (Effects.kwd; 88 is the flames on a burning creature) at a place, z up from the floor.
			virtual bool AddEffect(std::uint16_t effect, std::uint8_t owner, std::int32_t x, std::int32_t y, std::int32_t z) = 0;
			// Whether the computer plays this keeper now.
			virtual bool IsComputerPlayer(std::uint8_t player) const = 0;
			// All the gold a keeper has.
			virtual std::int32_t GetGold(std::uint8_t player) const = 0;
			// How many rooms of a type (Rooms.kwd; 10 the Workshop) a keeper has.
			virtual std::uint32_t CountRooms(std::uint8_t player, std::uint8_t roomType) const = 0;
			// A keeper places a mod's trap, as if by hand: by the game's rules and the type's own, for its price. False if they cannot.
			virtual bool PlaceTrap(std::uint8_t player, std::uint8_t type, std::uint32_t tileX, std::uint32_t tileY) = 0;
		protected:
			~IModGame() = default;
	};

	// One copy of a game texture, just painted into the game's texture cache, for a mod to change (IModTextures).
	struct ModTexture {
		// The game's name for it, such as "T_Rock_Floor2" (the name a mesh's material gives).
		const char* name = nullptr;
		// This copy's size in pixels. The game keeps each texture at several sizes (level 0 the largest, each next level
		// half as big), and each is handed over on its own: work in 0 to 1 across the texture (x / width), not in pixels,
		// so every size comes out alike.
		std::uint32_t width = 0;
		std::uint32_t height = 0;
		std::uint32_t level = 0;
		// width * height pixels, rows from the top, 4 bytes each: red, green, blue, alpha (0 to 255). Change them in place;
		// they are written back in the cache's own format (often 16 bits a pixel, so small changes may not show). Alpha is
		// only kept where the cache has it.
		std::uint8_t* pixels = nullptr;
	};
	using ModTextureFn = void (*)(ModTexture& texture, void* context);

	// The game's own textures, changed as the game loads them: a mod draws over them in code (snow on floors, lights on
	// walls) without shipping any of the game's art. Only what this machine shows: nothing here may change the
	// simulation. Callbacks run on the game's thread while it draws, so keep them quick.
	class IModTextures {
		public:
			// Calls callback for every copy of each texture whose name matches pattern (case ignored; * any run of
			// characters, ? any one), each time the game paints one into its cache. Mods are called in load order; a mod
			// sees what the mods before it painted. False if pattern is empty or texture changes are off (the log says why).
			virtual bool OnTexture(const char* pattern, ModTextureFn callback, void* context) = 0;
			// One of the panel's or menus' pictures, by the name the game's data gives it ("gui\\creatures\\evil\\imp"), is the mod's
			// data\EngineTextures\<texture>.png instead, made to the size of the game's (its edges cut where the shape is another). Ask in
			// Initialize. (Newer than OnTexture.)
			virtual bool ReplacePicture(const char* picture, const char* texture) = 0;
		protected:
			~IModTextures() = default;
	};

	// A corner of a part added to a mesh: which of the part's positions it is at, its place on the part's texture (0 to 1
	// across and down), and the way the surface faces there.
	struct ModMeshCorner {
		std::uint16_t position = 0;
		float u = 0.0f;
		float v = 0.0f;
		float normal[3] = {};
	};
	// How a part is lit.
	enum class ModMeshLook : std::uint32_t {
		// By the level's lights, as most things are.
		Lit,
		// Always at its texture's full brightness (a lamp, a glowing eye).
		Bright,
		// As light added to what is behind it: the texture's black shows nothing, and it hides nothing. For glows and light
		// on a surface, laid a little in front of it. Keep it to few triangles.
		Glow,
	};
	// A part added to a mesh, drawn with a texture of its own (a mod's data\EngineTextures\<texture>.png, or one of the
	// game's). At most 256 corners and 255 triangles.
	struct ModMeshPart {
		const char* texture = nullptr;
		const ModMeshCorner* corners = nullptr;
		std::size_t cornerCount = 0;
		// Three corner numbers a triangle. For a triangle a, b, c the cross product of b - a and c - a points into the
		// surface, against its normals.
		const std::uint8_t* triangles = nullptr;
		std::size_t triangleCount = 0;
		// The part's positions (x, y, z each) in every frame: the first frame's positionCount of them, then the next's.
		const float* positions = nullptr;
		std::size_t positionCount = 0;
		ModMeshLook look = ModMeshLook::Lit;
		// How many of the triangles, from the first, are kept in the mesh's lower half of detail levels (seen from afar);
		// 0 for all of them.
		std::size_t farTriangleCount = 0;
	};
	// One of the game's meshes. A tile is 1.0 wide, up is -z, and creatures face +y.
	class IModMesh {
		public:
			// Its file's name without .kmf, such as "Imp_Run".
			virtual const char* GetName() const = 0;
			// 1 for a mesh that does not move.
			virtual std::size_t GetFrameCount() const = 0;
			virtual std::size_t GetPositionCount() const = 0;
			virtual bool GetPosition(std::size_t frame, std::size_t index, float out[3]) const = 0;
			// Whether one of its parts uses this texture (case ignored).
			virtual bool UsesTexture(const char* texture) const = 0;
			// False if the part does not fit (the log says why).
			virtual bool AddPart(const ModMeshPart& part) = 0;
			// Takes away every part drawn with this texture (case ignored), to put others in their place: add those first. Their
			// positions stay and can still be asked for. Returns how many went; 0 also when nothing would be left of the mesh.
			// (Newer than AddPart.)
			virtual std::size_t RemoveParts(const char* texture) = 0;
		protected:
			~IModMesh() = default;
	};
	using ModMeshFn = void (*)(IModMesh& mesh, void* context);

	// Called with a tile's place; returns the name of a mesh (without .kmf) to draw on it too, or null for none.
	using ModTileFn = const char* (*)(std::uint32_t x, std::uint32_t y, void* context);

	// The game's own meshes, with parts added by a mod (a hat on a creature): made again at each start from the player's own
	// game files, so a mod ships none of them. Only what this machine shows.
	class IModMeshes {
		public:
			// Calls callback once for each mesh whose name (without .kmf) matches pattern (case ignored, * and ?), after every
			// mod has loaded and before the game reads its meshes. Ask in Initialize. Mods are called in load order.
			virtual bool OnMesh(const char* pattern, ModMeshFn callback, void* context) = 0;
			// One of the game's meshes to look at, as no mod has changed it, or null. Only inside an OnMesh callback, and good
			// until that callback returns.
			virtual const IModMesh* Find(const char* name) = 0;
			// Draws something more on the tiles whose floor or top is a mesh of the game's, such as "ROCK FLOOR" (dirt paths),
			// each tile its own: callback is called for every such tile in view, every frame, so keep it quick and always answer
			// the same for the same tile. The mesh it names is drawn at the tile's place, lit as the tile is; it comes from the
			// mod's data\Meshes. Only the look: creatures walk through it. Ask in Initialize.
			virtual bool OnTile(const char* tileMesh, ModTileFn callback, void* context) = 0;
			// The mesh the callback names is drawn in place of the game's, turned as it was, such as the block of "ROCK WALL" (each
			// side that shows; its face at y = -0.5) and "ROCK TOP". Null leaves the game's. Not asked about tiles this player has
			// not seen. Otherwise as OnTile. (Newer than OnTile.)
			virtual bool ReplaceTile(const char* tileMesh, ModTileFn callback, void* context) = 0;
		protected:
			~IModMeshes() = default;
	};

	// Settings of a mod that change the game itself, so every player must play with the same value: in multiplayer everyone
	// uses the host's, else it is this machine's own.
	class IModSession {
		public:
			// Shares a setting, 0 to 254: `value` is this machine's (from the mod's config.yml), which others get when it hosts.
			// `fallback` is what everyone uses in a multiplayer game where the host's did not arrive; it must not come from the
			// config. Returns a number for GetSetting. In Initialize, always the same ones in the same order (not only when
			// something is on). There is room for a handful among all mods.
			virtual std::size_t ShareSetting(const char* name, std::uint8_t value, std::uint8_t fallback) = 0;
			// The value the game being played uses. Settled at level start; ask when it is needed.
			virtual std::uint8_t GetSetting(std::size_t number) const = 0;
		protected:
			~IModSession() = default;
	};

	class IModApi {
		public:
			virtual IModLog& Log() = 0;
			virtual IModHooks& Hooks() = 0;
			virtual IModEvents& Events() = 0;
			virtual IModGame& Game() = 0;
			// The KeeperForge2 version, such as "0.1.0".
			virtual const char* GetVersion() const = 0;
			// Changing the game's textures as they load (added after 0.1; a mod that uses it needs a KeeperForge2 that has it).
			virtual IModTextures& Textures() = 0;
			// Adding parts to the game's meshes (newer than Textures).
			virtual IModMeshes& Meshes() = 0;
			// Settings every player must share (newer than Meshes).
			virtual IModSession& Session() = 0;
		protected:
			~IModApi() = default;
	};

	using UseApiFn = void (*)(IModApi& api);
	inline constexpr const char* UseApiExport = "KeeperForge2_UseApi";
}
