#pragma once
#include <cstddef>
#include <cstdint>
// Game content a mod adds (part of the mod SDK, with IMod.h). A mod DLL that exports
//   KEEPERFORGE2_MOD_EXPORT void KeeperForge2_RegisterContent(KeeperForge2::IModContent& content) { ... }
// has it called once, right after its Initialize, before the game has read any of its data. Mods are called in their load
// order (folders sorted by name), so every machine gives the same ids. See docs/api/mods.md.
namespace KeeperForge2 {
	// A creature type a mod added. Its record is the game's creature record (the layout is in docs/game/creature-types.md:
	// name at 0, flags at 0xEFC, attractions at 0xDAC, the art resources' names...), changed in place until the game reads
	// the creature list. The type id at 0xF4B is set by KeeperForge2.
	class ICreatureType {
		public:
			// The type's id in the game (its place in the creature list, from 1).
			virtual std::uint8_t GetId() const = 0;
			virtual std::uint8_t* GetRecord() = 0;
			virtual std::size_t GetRecordSize() const = 0;
		protected:
			~ICreatureType() = default;
	};

	// A spell for a creature: its place in the game's creature spells (CreatureSpells.kwd, from 1) and the level it comes at.
	struct CreaturePower {
		std::uint8_t spellId = 0;
		std::uint8_t unlockLevel = 1;
	};
	// Which of its ready spells a creature with added ones uses (its own and the added alike).
	enum class PowerSelection : std::uint8_t {
		// The one unused the longest.
		Rotation = 0,
		// Any of them, the same on every machine.
		Random = 1,
	};

	// The abilities on keys 5 (the first) and 6 (the second) while possessing a creature. Hypnotise works as the second only, the
	// others as the first only.
	enum class SpecialAbility : std::uint8_t {
		None = 0,
		PickUpWorkers = 1,
		TurnToBat = 3,
		Hypnotise = 5,
		Disguise = 6,
		Pray = 7,
		FearAttack = 9,
	};

	class ICreatureRegistry {
		public:
			// How many creature types the game's own list has (with mods' and Flame packs' data folders), before any added.
			virtual std::size_t GetBaseTypeCount() const = 0;
			// A new type made as a copy of type `from` (an id from 1, a base type or one added before), named `name` (up to 31
			// characters). Null if it cannot be made (no such type, or 255 types already).
			virtual ICreatureType* AddCopy(std::uint8_t from, const char* name) = 0;
			// A new type from a whole record of `size` bytes as a creature list holds it; it is cut or filled with zeros to
			// the list's record size. Null if it cannot be made.
			virtual ICreatureType* AddRecord(const void* record, std::size_t size) = 0;
			// A type added by any mod, by its name; null if none has it.
			virtual ICreatureType* Find(const char* name) = 0;
			// Spells for a creature type, one of the game's or an added one, after those it has: a hundred at most in all (players can set
			// fewer, creature_spell_limit). False, with a warning, when there is no such type or spell, or too many.
			virtual bool AddPowers(std::uint8_t creatureType, const CreaturePower* powers, std::size_t count) = 0;
			// How a type given spells chooses among them (Rotation without this).
			virtual bool SetPowerSelection(std::uint8_t creatureType, PowerSelection selection) = 0;
			// Another spell or level in place of one of a type's own three (place 1 to 3). Spell 0 takes it away. A place it has none in
			// gets one.
			virtual bool SetOwnPower(std::uint8_t creatureType, std::uint8_t place, CreaturePower power) = 0;
			// A type's special ability, 1 (key 5) or 2 (key 6).
			virtual bool SetSpecialAbility(std::uint8_t creatureType, std::uint8_t number, SpecialAbility ability) = 0;
			// A spell in place of the special ability: the key chooses it, from any page. It is one of the type's spells too, so
			// the creature uses it by itself. One it has already keeps its level.
			virtual bool SetSpecialPower(std::uint8_t creatureType, std::uint8_t number, CreaturePower power) = 0;
			// A creature of `creatureType` that reaches `atLevel` (1 to 10) becomes a creature of `intoType`, at the same place,
			// level, owner and share of health (docs/game/creature-transform.md). Either may be one of the game's types or one
			// added. False, with a warning, when a type is missing or 0, the type has a rule already, or it would lead back to
			// itself. Added after the others, so mods built before it still work.
			virtual bool SetTransformation(std::uint8_t creatureType, std::uint8_t atLevel, std::uint8_t intoType) = 0;
		protected:
			~ICreatureRegistry() = default;
	};

	// A room of the level being played, as a room event gets it.
	struct ModRoom {
		// Its tag (the game's handle for it while it stands), its type, its owner's player number (1 Good, 2 neutral, 3 and up
		// keepers), its size in tiles and its first tile.
		std::uint16_t tag = 0;
		std::uint8_t type = 0;
		std::uint8_t owner = 0;
		std::uint16_t size = 0;
		std::uint8_t firstX = 0;
		std::uint8_t firstY = 0;
		// The game's room object, for mods that know its layout (docs/game/room-types.md).
		void* handle = nullptr;
	};
	// What happens to a room, as the game tells each room type through its handler table (docs/game/room-types.md).
	enum class RoomEvent : std::uint8_t {
		// Every game turn. Returning false also stops the game's usual room work for that room this turn.
		Tick,
		// Tiles were added or taken away.
		SizeChanged,
		// It was damaged (a level's script, a record's health).
		Damaged,
		// Set up again after the level or a saved game was loaded.
		AfterLoad,
		// It is going away.
		Removed,
	};
	// Called on the game's thread, as part of the game's simulation: it must give the same results on every machine (no
	// clocks, no unseeded random numbers; IModGame::Random is the shared one). Returning true also runs what the copied room
	// does for that event, after it; false skips it.
	using RoomEventFn = bool (*)(RoomEvent event, const ModRoom& room, void* context);

	// A room type a mod added (docs/game/room-types.md). It has two records, changed in place until the game reads the lists:
	// its room record (Rooms.kwd: name at 0, 11 art resources of 0x54 bytes from 0x20...) and the record of its own terrain
	// (Terrain.kwd: name at 0, the floor and walls the room is built of). The ids (room record 0x392, its terrain id at 0x394,
	// the terrain's id at 0x1D6) are set by KeeperForge2.
	class IRoomType {
		public:
			// The room type's id in the game (its place in the room list, from 1), and its terrain's id.
			virtual std::uint8_t GetId() const = 0;
			virtual std::uint8_t GetTerrainId() const = 0;
			virtual std::uint8_t* GetRecord() = 0;
			virtual std::size_t GetRecordSize() const = 0;
			virtual std::uint8_t* GetTerrainRecord() = 0;
			virtual std::size_t GetTerrainRecordSize() const = 0;
			// The stock room type whose behavior it has (what it does, where it may be built, its availability when a level
			// does not name it).
			virtual std::uint8_t GetBehavesLike() const = 0;
			// The mod's own code for this room type: called for each RoomEvent of each room of it (null to stop). With none, the
			// room does what the copied room does.
			virtual void SetEventHandler(RoomEventFn handler, void* context) = 0;
			// Its name and description as the game shows them (UTF-8), in place of the copied room's (each gets a text of its
			// own, IModContent::AddText; the room record's text ids: the name at 0x376 and 0x37E, the descriptions at 0x374
			// and 0x37C). The record's name stays
			// what AddCopy gave it.
			virtual void SetShownName(const char* name) = 0;
			virtual void SetDescription(const char* description) = 0;
			// Its price per tile, in gold (the room record's 16 bits at 0x378).
			virtual void SetCost(std::uint16_t gold) = 0;
		protected:
			~IRoomType() = default;
	};

	class IRoomRegistry {
		public:
			// How many room types the game's own list has (with mods' and Flame packs' data folders), before any added.
			virtual std::size_t GetBaseTypeCount() const = 0;
			// A new room type made as a copy of type `from` (an id from 1, a base type or one added before) and of its terrain,
			// both named `name` (up to 31 characters). It behaves as `from` does. Null if it cannot be made (no such type, or
			// 255 room types or terrains already).
			virtual IRoomType* AddCopy(std::uint8_t from, const char* name) = 0;
			// A room type added by any mod, by its name; null if none has it.
			virtual IRoomType* Find(const char* name) = 0;
		protected:
			~IRoomRegistry() = default;
	};

	// An object type a mod added: something that stands on the map (Objects.kwd: name at 0, art resources of 0x54 bytes from
	// 0x20, the first its mesh, height at 0x32C in 1/4096ths of a tile, flags at 0x344). Its id (0x35A) is set by
	// KeeperForge2. Put on the map with IModGame::AddObject.
	class IObjectType {
		public:
			// Its id in the level being played: the same on every machine, but another in a level with object types of its own,
			// so ask when it is used. 0 while the game has no list with it.
			virtual std::uint8_t GetId() const = 0;
			virtual std::uint8_t* GetRecord() = 0;
			virtual std::size_t GetRecordSize() const = 0;
			// Its mesh: data\Meshes\<name>.kmf in the mod's folder, or one of the game's still meshes (63 characters at most).
			virtual void SetMesh(const char* name) = 0;
		protected:
			~IObjectType() = default;
	};
	class IObjectRegistry {
		public:
			// A new object type made as a copy of the game's type `from` (an id from 1), named `name` (up to 31 characters). What
			// the game does for a type by its number (a chicken walking, a bed being slept in) does not come along: copy a
			// plain one, such as the Lavatory (51). Null if it cannot be made (no such type, or 255 already).
			virtual IObjectType* AddCopy(std::uint8_t from, const char* name) = 0;
		protected:
			~IObjectRegistry() = default;
	};

	// Whether a keeper may put a trap on a tile that the game allows (their own claimed floor, with no room, door or trap on it).
	// Asked by the simulation when one is placed and by the cursor every frame: look only at the game's state (IModGame) and at
	// what the mod's simulation code made of it, so every machine answers alike, and be quick.
	using ModTrapPlaceFn = bool (*)(std::uint32_t x, std::uint32_t y, std::uint8_t owner, void* context);
	// A trap type a mod added (Traps.kwd, docs/game/trap-types.md: name at 0, art resources of 0x54 bytes from 0x20, values from
	// 0x1C4). Its id (0x20C) and its place on the Traps tab (0x230) are set by KeeperForge2. Keepers have it as soon as they have
	// a Workshop. The computer's keepers do not choose it by themselves: they cannot know where it belongs. The mod can have them
	// place it (IModGame::PlaceTrap).
	class ITrapType {
		public:
			// Its id in the level being played, as IObjectType::GetId.
			virtual std::uint8_t GetId() const = 0;
			virtual std::uint8_t* GetRecord() = 0;
			virtual std::size_t GetRecordSize() const = 0;
			// Its mesh, as IObjectType::SetMesh, standing still also when it fires.
			virtual void SetMesh(const char* name) = 0;
			// Its picture on the Traps tab: data\EngineTextures\<name>.png in the mod's folder.
			virtual void SetIcon(const char* name) = 0;
			virtual void SetShownName(const char* name) = 0;
			virtual void SetDescription(const char* description) = 0;
			virtual void SetCost(std::uint16_t gold) = 0;
			// It never fires, uses no mana and sets off nothing: what it does is the mod's own code (IModGame::ForEachTrap).
			virtual void SetHarmless() = 0;
			// Finished the moment it is placed, with no work in the Workshop.
			virtual void SetBuiltAtOnce() = 0;
			// Where it may stand, besides the game's own rules.
			virtual void SetPlacement(ModTrapPlaceFn allowed, void* context) = 0;
		protected:
			~ITrapType() = default;
	};
	class ITrapRegistry {
		public:
			// A new trap type made as a copy of the game's type `from` (an id from 1: 1 Gas, 5 Fireburst, 10 Spike...), named `name`
			// (up to 31 characters). Null if it cannot be made.
			virtual ITrapType* AddCopy(std::uint8_t from, const char* name) = 0;
		protected:
			~ITrapRegistry() = default;
	};

	// A creature spell, shot, effect or effect element a mod added (docs/game/effects.md has the records). Its id is the same in
	// every level and set by KeeperForge2. Other records name it by that id: a spell its shot, a shot its effects, an effect its
	// elements, a creature its spells (AddPowers).
	class IRecord {
		public:
			virtual std::uint16_t GetId() const = 0;
			virtual std::uint8_t* GetRecord() = 0;
			virtual std::size_t GetRecordSize() const = 0;
			// Its art, of the kind the copied one has: a picture (data\EngineTextures in the mod's folder, <name>.png, or <name>0.png on
			// for an animation) or a mesh (data\Meshes). A spell's is its picture. 63 characters at most.
			virtual void SetLook(const char* name) = 0;
			// A picture that always faces the player, `size` tiles wide and high, in place of whatever art it had (not for spells): one
			// picture, or with `frames` from 2 to 32 an animation of <name>0.png on. Its light is added to what is behind it, so black
			// shows nothing; with `alpha` it covers by its transparency instead. `once`: the animation stops at its last picture.
			virtual void SetSprite(const char* name, float size, unsigned frames, bool alpha, bool once) = 0;
			// The light it gives off (shots and effects): red, green and blue from 0 to 511 and how far it reaches in tiles.
			virtual void SetLight(unsigned red, unsigned green, unsigned blue, float radius) = 0;
		protected:
			~IRecord() = default;
	};
	class IRecordList {
		public:
			// The id of one of the game's or an added one, by its name (case ignored) or its number as text; 0 if none.
			virtual std::uint16_t FindId(const char* name) = 0;
			// An added one by its name; null if none has it.
			virtual IRecord* Find(const char* name) = 0;
			// A new one made as a copy of `from` (an id), named `name` (up to 31 characters, not one there is). Null if it cannot be made.
			virtual IRecord* AddCopy(std::uint16_t from, const char* name) = 0;
		protected:
			~IRecordList() = default;
	};

	// What a mod can add. New kinds of content are added at the end, so mods built against an older copy keep working.
	class IModContent {
		public:
			virtual ICreatureRegistry& Creatures() = 0;
			virtual IRoomRegistry& Rooms() = 0;
			// A text of the mod's own (UTF-8) and its text id, for any record field that holds one; 0 if it cannot be added.
			virtual std::uint16_t AddText(const char* text) = 0;
			// Objects (newer than AddText).
			virtual IObjectRegistry& Objects() = 0;
			// Traps (newer than Objects).
			virtual ITrapRegistry& Traps() = 0;
			// Wherever one of the game's texts has these words (UTF-8, capitals and all), it shows others. Only what this machine shows.
			// Words given first are looked for first. False if it cannot be done. (Newer than Traps.)
			virtual bool ReplaceWords(const char* words, const char* with) = 0;
			// Creature spells, shots, effects and effect elements (newer than ReplaceWords). 255 spells and 255 shots at most.
			virtual IRecordList& CreatureSpells() = 0;
			virtual IRecordList& Shots() = 0;
			virtual IRecordList& Effects() = 0;
			virtual IRecordList& EffectElements() = 0;
		protected:
			~IModContent() = default;
	};

	using RegisterContentFn = void (*)(IModContent& content);
	inline constexpr const char* RegisterContentExport = "KeeperForge2_RegisterContent";
}
