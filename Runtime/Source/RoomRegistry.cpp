#include "RoomRegistry.h"
#include "GameAddresses.h"
#include "HookManager.h"
#include "InstructionDecoder.h"
#include "Logger.h"
#include "Memory.h"
#include "ModData.h"
#include "ModTexts.h"
#include "Paths.h"
#include "StringUtils.h"
#include <Windows.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;

// Rooms added by mods, built the way CreatureRegistry adds creature types: a copy of the shared list the game would read, with
// the added records at its end. A room needs two records, its own and its terrain's (the tiles it is built of).
namespace KeeperForge2 {
	namespace {
		constexpr const char* RoomsPath = "editor\\Rooms.kwd";
		constexpr const char* TerrainPath = "editor\\Terrain.kwd";
		constexpr std::uint32_t RoomsSection = 0x78;
		constexpr std::uint32_t TerrainSection = 0x6E;
		// Record sizes in the stock lists (for an empty list only; a list's own size wins).
		constexpr std::size_t RoomRecordSize = 0x41F;
		constexpr std::size_t TerrainRecordSize = 0x228;
		// Room record: its type (its place in the list from 1) and its terrain's id. Terrain record: its id.
		constexpr std::size_t RoomTypeOffset = 0x392;
		constexpr std::size_t RoomTerrainOffset = 0x394;
		// The room's place on the in-game Rooms tab (1, 2, 3...; each room its own): the tab lists, for each place up to the
		// number of rooms, the room holding it (0x50D150, world vtable + 0xA8, through the room data's copy of this byte).
		// Stock: Lair 1, Hatchery 2, Library 3, Training Room 4, Treasury 5, Workshop 6 ... Dungeon Heart 17, then 18 to 26.
		constexpr std::size_t RoomPanelPlaceOffset = 0x3C2;
		constexpr std::size_t TerrainIdOffset = 0x1D6;
		constexpr std::size_t NameSize = 32;
		// Ids are bytes; 0 is none.
		constexpr std::size_t MostIds = 255;
		// The game's own handler table covers these.
		constexpr std::size_t StockHandlerTypes = 26;
		constexpr std::size_t HandlerEntrySize = 0x29;

		std::string NameOf(const std::vector<std::uint8_t>& record) {
			const auto* text = reinterpret_cast<const char*>(record.data());
			return std::string(text, strnlen(text, (std::min)(record.size(), NameSize)));
		}
		void SetName(std::vector<std::uint8_t>& record, const char* name) {
			if (name == nullptr || record.size() < NameSize) return;
			std::fill_n(record.begin(), NameSize, std::uint8_t{ 0 });
			std::memcpy(record.data(), name, (std::min)(std::strlen(name), NameSize - 1));
		}

		class AddedRoom final : public IRoomType {
			public:
				std::uint8_t id = 0;
				std::uint8_t terrainId = 0;
				std::uint8_t behavesLike = 0;
				std::string mod;
				std::vector<std::uint8_t> record;
				std::vector<std::uint8_t> terrain;
				std::uint8_t GetId() const override { return id; }
				std::uint8_t GetTerrainId() const override { return terrainId; }
				std::uint8_t* GetRecord() override { return record.data(); }
				std::size_t GetRecordSize() const override { return record.size(); }
				std::uint8_t* GetTerrainRecord() override { return terrain.data(); }
				std::size_t GetTerrainRecordSize() const override { return terrain.size(); }
				std::uint8_t GetBehavesLike() const override { return behavesLike; }
				void SetEventHandler(RoomEventFn handler_, void* context_) override {
					handler = handler_;
					context = context_;
				}
				// The record's text ids: the name (0x374), and the description and the texts that go with it (0x376, 0x37C,
				// 0x37E) [unverified: which the game shows where; the stock values pair 0x374 with an odd id and 0x376 with the
				// one before it, which 0x37E repeats]; the price per tile (0x378) [stock values: Treasury 200 to Temple 3000].
				// The name is at 0x376 and again at 0x37E (the stock rooms have the same id in both: the lists and the tooltip),
				// the descriptions at 0x374 and 0x37C [verified in game: a description at 0x376 showed in the game settings'
				// room list].
				void SetShownName(const char* name) override { SetText(name, { 0x376, 0x37E }); }
				void SetDescription(const char* description) override { SetText(description, { 0x374, 0x37C }); }
				void SetCost(std::uint16_t gold) override {
					if (record.size() >= 0x37A) std::memcpy(record.data() + 0x378, &gold, sizeof(gold));
				}
				void SetText(const char* text, std::initializer_list<std::size_t> places) {
					if (text == nullptr) return;
					const auto id = ModTexts::Add(text);
					if (id == 0) return;
					for (const auto place : places) {
						if (record.size() >= place + 2) std::memcpy(record.data() + place, &id, sizeof(id));
					}
				}
				// The mod's code, and the copied room's own functions for each event (EventSlots order; 0 none).
				RoomEventFn handler = nullptr;
				void* context = nullptr;
				std::array<std::uint32_t, 5> originals{};
				bool failedLogged = false;
		};
		// Where each RoomEvent's function sits in a handler table entry [verified: the callers 0x4E4B00 (tick, its result
		// decides whether the room's usual work runs), 0x4E4480 (size change), 0x4E5650 (damage), 0x4E3DD0 (set up again, from
		// the reset loop at 0x4EC424), 0x4E39C0 (clean up); each called thiscall with the room alone].
		constexpr std::array<std::size_t, 5> EventSlots = { 0x15, 0x9, 0xD, 0x11, 0x5 };

		// A shared list as the game would read it (with mods' and Flame packs' data folders).
		struct BaseList {
			fs::path path;
			LevelFiles::File file;
			LevelFiles::ListData list;
		};
		std::optional<BaseList> ReadList(const char* underData, std::uint32_t sectionId, std::size_t emptySize) {
			const auto path = ModData::Find(underData);
			if (path.empty()) {
				Logger::Warning(std::string("Room registry: the game's ") + underData + " was not found; mods cannot add rooms.");
				return std::nullopt;
			}
			std::string error;
			auto file = LevelFiles::ReadFile(path, error);
			const auto* section = file ? file->Find(sectionId) : nullptr;
			auto list = section ? LevelFiles::DecodeList(*section, emptySize, error) : std::nullopt;
			if (!list) {
				Logger::Warning("Room registry: could not read " + path.string() + " (" + (error.empty() ? "no list in it" : error) + "); mods cannot add rooms.");
				return std::nullopt;
			}
			return BaseList{ path, std::move(*file), std::move(*list) };
		}
		std::optional<BaseList> baseRooms;
		std::optional<BaseList> baseTerrain;
		bool baseTried = false;
		bool Bases() {
			if (!baseTried) {
				baseTried = true;
				baseRooms = ReadList(RoomsPath, RoomsSection, RoomRecordSize);
				baseTerrain = ReadList(TerrainPath, TerrainSection, TerrainRecordSize);
			}
			return baseRooms && baseTerrain;
		}
		std::uint8_t MaxPanelPlace(const LevelFiles::ListData& list) {
			std::uint8_t most = 0;
			for (const auto& record : list.records) {
				if (record.size() > RoomPanelPlaceOffset) most = (std::max)(most, record[RoomPanelPlaceOffset]);
			}
			return most;
		}
		std::uint8_t MaxTerrainId(const LevelFiles::ListData& list) {
			std::uint8_t most = 0;
			for (const auto& record : list.records) {
				if (record.size() > TerrainIdOffset) most = (std::max)(most, record[TerrainIdOffset]);
			}
			return most;
		}

		std::vector<std::unique_ptr<AddedRoom>> added;
		std::string currentMod = "a mod";
		bool listsInUse = false;

		const AddedRoom* FindAdded(std::uint8_t id) {
			for (const auto& room : added) if (room->id == id) return room.get();
			return nullptr;
		}

		class Registry final : public IRoomRegistry {
			public:
				std::size_t GetBaseTypeCount() const override { return Bases() ? baseRooms->list.records.size() : 0; }
				IRoomType* AddCopy(std::uint8_t from, const char* name) override {
					if (!Bases()) return nullptr;
					if (listsInUse) {
						Logger::Warning("Room registry: " + currentMod + " added a room after the game read its room list; it is left out.");
						return nullptr;
					}
					const auto& rooms = baseRooms->list.records;
					const std::vector<std::uint8_t>* source = nullptr;
					std::uint8_t behavesLike = 0;
					if (from >= 1 && from <= rooms.size()) {
						source = &rooms[from - 1u];
						behavesLike = from;
					}
					else if (const auto* other = FindAdded(from)) {
						source = &other->record;
						behavesLike = other->behavesLike;
					}
					if (source == nullptr || source->size() <= RoomTerrainOffset) {
						Logger::Warning("Room registry: " + currentMod + " asked to copy room type " + std::to_string(from) + ", which does not exist.");
						return nullptr;
					}
					// Its terrain: the one the copied room is built of, by id.
					const auto sourceTerrainId = (*source)[RoomTerrainOffset];
					const std::vector<std::uint8_t>* terrainSource = nullptr;
					for (const auto& record : baseTerrain->list.records) {
						if (record.size() > TerrainIdOffset && record[TerrainIdOffset] == sourceTerrainId) terrainSource = &record;
					}
					for (const auto& room : added) if (room->terrainId == sourceTerrainId) terrainSource = &room->terrain;
					if (terrainSource == nullptr) {
						Logger::Warning("Room registry: room type " + std::to_string(from) + "'s terrain " + std::to_string(sourceTerrainId) + " was not found; "
							+ currentMod + "'s room is left out.");
						return nullptr;
					}
					const auto roomCount = rooms.size() + added.size();
					const auto terrainId = static_cast<std::size_t>(MaxTerrainId(baseTerrain->list)) + added.size() + 1;
					const auto terrainCount = baseTerrain->list.records.size() + added.size() + 1;
					if (roomCount >= MostIds || terrainId > MostIds) {
						Logger::Warning("Room registry: " + currentMod + " could not add a room, there are already " + std::to_string(roomCount) + " rooms.");
						return nullptr;
					}
					// The game keeps terrain in an array of (count + 1), by id, so ids must not run past the count.
					if (terrainId > terrainCount) {
						Logger::Warning("Room registry: the terrain list's ids run past its count; " + currentMod + "'s room is left out.");
						return nullptr;
					}
					auto room = std::make_unique<AddedRoom>();
					room->id = static_cast<std::uint8_t>(roomCount + 1);
					room->terrainId = static_cast<std::uint8_t>(terrainId);
					room->behavesLike = behavesLike;
					room->mod = currentMod;
					room->record = *source;
					room->record.resize(baseRooms->list.recordSize, 0);
					room->terrain = *terrainSource;
					room->terrain.resize(baseTerrain->list.recordSize, 0);
					SetName(room->record, name);
					SetName(room->terrain, name);
					room->record[RoomTypeOffset] = room->id;
					room->record[RoomTerrainOffset] = room->terrainId;
					// Its own place on the Rooms tab, after every other room's: a copy keeps its original's otherwise, and the tab
					// would show the original in its place and the copy nowhere.
					room->record[RoomPanelPlaceOffset] = static_cast<std::uint8_t>((std::min<std::size_t>)(MaxPanelPlace(baseRooms->list) + added.size() + 1, MostIds));
					room->terrain[TerrainIdOffset] = room->terrainId;
					Logger::Info("Room registry: " + currentMod + " added room type " + std::to_string(room->id) + " \"" + NameOf(room->record) + "\" (terrain "
						+ std::to_string(room->terrainId) + "), a copy of type " + std::to_string(from) + " that behaves as type " + std::to_string(behavesLike) + ".");
					added.push_back(std::move(room));
					return added.back().get();
				}
				IRoomType* Find(const char* name) override {
					if (name == nullptr) return nullptr;
					const auto wanted = StringUtils::ToLower(name);
					for (const auto& room : added) if (StringUtils::ToLower(NameOf(room->record)) == wanted) return room.get();
					return nullptr;
				}
		};
		Registry registry;

		// Adds the rooms to a room list and a terrain list (a level's own, or the shared ones): each one the room list has no room
		// of that name for, with ids after the lists' own. Returns how many.
		std::size_t AddTo(LevelFiles::ListData& rooms, LevelFiles::ListData& terrain, const std::string& what) {
			listsInUse = true;
			std::size_t count = 0;
			for (const auto& room : added) {
				const auto name = StringUtils::ToLower(NameOf(room->record));
				if (std::ranges::any_of(rooms.records, [&](const auto& record) { return StringUtils::ToLower(NameOf(record)) == name; })) continue;
				const auto id = rooms.records.size() + 1;
				const auto terrainId = static_cast<std::size_t>(MaxTerrainId(terrain)) + 1;
				if (id > MostIds || terrainId > MostIds) {
					Logger::Warning("Room registry: " + what + " has no room for \"" + NameOf(room->record) + "\" and the rooms after it.");
					break;
				}
				auto record = room->record;
				auto terrainRecord = room->terrain;
				if (rooms.recordSize != 0) record.resize(rooms.recordSize, 0);
				if (terrain.recordSize != 0) terrainRecord.resize(terrain.recordSize, 0);
				if (record.size() <= RoomTerrainOffset || terrainRecord.size() <= TerrainIdOffset) continue;
				record[RoomTypeOffset] = static_cast<std::uint8_t>(id);
				record[RoomTerrainOffset] = static_cast<std::uint8_t>(terrainId);
				record[RoomPanelPlaceOffset] = static_cast<std::uint8_t>((std::min<std::size_t>)(MaxPanelPlace(rooms) + 1, MostIds));
				terrainRecord[TerrainIdOffset] = static_cast<std::uint8_t>(terrainId);
				if (id != room->id || terrainId != room->terrainId) {
					Logger::Warning("Room registry: in " + what + " the mod room \"" + NameOf(room->record) + "\" is type " + std::to_string(id) + " (it is "
						+ std::to_string(room->id) + " elsewhere), as that level has rooms or terrain of its own.");
				}
				rooms.records.push_back(std::move(record));
				terrain.records.push_back(std::move(terrainRecord));
				++count;
			}
			return count;
		}

		fs::path WriteCache(const fs::path& folder, const std::string& name, const LevelFiles::File& file) {
			std::error_code error;
			const auto absolute = fs::absolute(folder, error);
			fs::create_directories(absolute, error);
			const auto path = absolute / name;
			std::string writeError;
			if (!LevelFiles::WriteFile(path, file, writeError)) {
				Logger::Warning("Room registry: could not write " + path.string() + " (" + writeError + "); the game reads it without the mods' rooms.");
				return {};
			}
			return path;
		}
		// The shared room and terrain lists with the added rooms, written once (both together, so their ids agree).
		bool mergedTried = false;
		fs::path mergedRooms;
		fs::path mergedTerrain;
		void MakeMerged() {
			mergedTried = true;
			listsInUse = true;
			if (!Bases()) return;
			auto rooms = baseRooms->list;
			auto terrain = baseTerrain->list;
			AddTo(rooms, terrain, "the shared lists");
			auto roomsFile = baseRooms->file;
			auto terrainFile = baseTerrain->file;
			auto* roomsSection = roomsFile.Find(RoomsSection);
			auto* terrainSection = terrainFile.Find(TerrainSection);
			if (roomsSection == nullptr || terrainSection == nullptr) return;
			LevelFiles::EncodeList(rooms, *roomsSection);
			LevelFiles::EncodeList(terrain, *terrainSection);
			mergedRooms = WriteCache(Paths::Root() / "cache", "Rooms.kwd", roomsFile);
			mergedTerrain = WriteCache(Paths::Root() / "cache", "Terrain.kwd", terrainFile);
			// Both or neither: a room whose terrain is missing would not work.
			if (mergedRooms.empty() || mergedTerrain.empty()) {
				mergedRooms.clear();
				mergedTerrain.clear();
			}
			else Logger::Info("Room registry: the game's room list has " + std::to_string(baseRooms->list.records.size()) + " rooms and " + std::to_string(added.size())
				+ " added by mods.");
		}

		// ---- What the added rooms do: the per-type handler table, made larger. Each added room's entry is its original's, with
		// its five event functions going through these, which call the mod's code (if it set some) and the original's.
		std::vector<std::uint8_t> handlerTable;
		std::uint8_t PlayerNumberOfTag(std::uint16_t tag) {
			const auto* player = reinterpret_cast<const std::uint8_t* const*>(Game::Resolve(Game::Address::ThingTable))[tag & Game::TagMask];
			return player != nullptr ? player[Game::Offset::PlayerNumber] : std::uint8_t{ 0 };
		}
		template<typename T> T Load(const std::uint8_t* at) { T value; std::memcpy(&value, at, sizeof(T)); return value; }
		using SlotFn = std::int32_t(__fastcall*)(std::uint8_t* room, void* unused);
		template<RoomEvent Event, std::size_t Index>
		std::int32_t __fastcall Dispatch(std::uint8_t* room, void* unused) {
			auto* added = const_cast<AddedRoom*>(FindAdded(room[Game::Offset::RoomType]));
			if (added == nullptr) return 1;
			bool runOriginal = true;
			if (added->handler != nullptr) {
				ModRoom info;
				info.tag = static_cast<std::uint16_t>(Load<std::uint16_t>(room + 4) & Game::TagMask);
				info.type = room[Game::Offset::RoomType];
				info.owner = PlayerNumberOfTag(Load<std::uint16_t>(room + Game::Offset::RoomOwner));
				info.size = Load<std::uint16_t>(room + Game::Offset::RoomSize);
				info.firstX = room[Game::Offset::RoomFirstTile];
				info.firstY = room[Game::Offset::RoomFirstTile + 1];
				info.handle = room;
				try {
					runOriginal = added->handler(Event, info, added->context);
				}
				catch (...) {
					if (!added->failedLogged) {
						added->failedLogged = true;
						Logger::ErrorAndContinue("Room registry: " + added->mod + "'s room code failed (an exception); the room does what the copied room does.");
					}
				}
			}
			// The tick's 0 ends the room's turn there; the others' results are not read.
			if (!runOriginal) return Event == RoomEvent::Tick ? 0 : 1;
			const auto original = added->originals[Index];
			return original != 0 ? reinterpret_cast<SlotFn>(original)(room, unused) : 1;
		}
		// ---- Step 5: everywhere else the game compares a room's type (its own code for each room type, creature jobs, the
		// player's room searches and counts), an added room counts as the room it copies. Each comparison of room + 0x18 that a
		// conditional jump follows (Game::Address::RoomTypeComparisons) jumps to a stub of its own, which compares the room's
		// effective type instead, then takes the same jump. The stub only maps the type for a room object (its vtable checked),
		// so a comparison that turns out to be about something else is unchanged.
		std::array<std::uint8_t, 256> effectiveType{};
		constexpr std::size_t StubSize = 48;
		struct Emitter {
			std::uint8_t* at;
			void Byte(std::uint8_t value) { *at++ = value; }
			void Dword(std::uint32_t value) {
				std::memcpy(at, &value, sizeof(value));
				at += sizeof(value);
			}
			// A rel32 to `target` from the end of the 4 bytes about to be written.
			void Relative(std::uintptr_t target) { Dword(static_cast<std::uint32_t>(target - (reinterpret_cast<std::uintptr_t>(at) + 4))); }
		};
		// Builds the stub for one site at `stub`; the number of bytes the site's comparison and jump take, or 0 if the bytes are
		// not one of the three forms with a conditional jump right after.
		std::size_t MakeTypeStub(std::uintptr_t site, std::uint8_t* stub) {
			const auto* code = reinterpret_cast<const std::uint8_t*>(site);
			enum class Form { Immediate, MemoryFirst, RegisterFirst };
			Form form = Form::Immediate;
			std::size_t compareSize = 0;
			std::uint8_t base = 0;
			std::uint8_t reg8 = 0;
			std::uint8_t immediate = 0;
			if (code[0] == 0x80 && (code[1] & 0xF8) == 0x78 && code[2] == 0x18) {
				form = Form::Immediate;
				base = code[1] & 7;
				immediate = code[3];
				compareSize = 4;
			}
			else if ((code[0] == 0x38 || code[0] == 0x3A) && (code[1] >> 6) == 1 && code[2] == 0x18) {
				form = code[0] == 0x38 ? Form::MemoryFirst : Form::RegisterFirst;
				base = code[1] & 7;
				reg8 = (code[1] >> 3) & 7;
				compareSize = 3;
			}
			else return 0;
			if (base == 4) return 0;
			// The jump after it: short (7x rel8) or near (0F 8x rel32).
			const auto* jump = code + compareSize;
			std::uint8_t condition = 0;
			std::size_t jumpSize = 0;
			std::uintptr_t target = 0;
			if ((jump[0] & 0xF0) == 0x70) {
				condition = jump[0] & 0x0F;
				jumpSize = 2;
				target = site + compareSize + 2 + static_cast<std::int8_t>(jump[1]);
			}
			else if (jump[0] == 0x0F && (jump[1] & 0xF0) == 0x80) {
				condition = jump[1] & 0x0F;
				jumpSize = 6;
				std::int32_t relative = 0;
				std::memcpy(&relative, jump + 2, sizeof(relative));
				target = site + compareSize + 6 + relative;
			}
			else return 0;
			// Only equality is mapped (je / jne): "is this room a Library", "is it the type searched for".
			constexpr std::uint8_t Equal = 0x4;
			constexpr std::uint8_t NotEqual = 0x5;
			if (condition != Equal && condition != NotEqual) return 0;
			// A scratch register (EAX, ECX or EDX) that is neither the base nor the compared byte register's.
			std::uint8_t scratch = 0;
			while (scratch == base || (form != Form::Immediate && scratch == (reg8 & 3))) ++scratch;
			if (scratch > 2) return 0;
			Emitter out{ stub };
			// The comparison with the type in scratch, in the site's own order.
			const auto compare = [&] {
				switch (form) {
					case Form::Immediate: out.Byte(0x80); out.Byte(static_cast<std::uint8_t>(0xF8 | scratch)); out.Byte(immediate); break; // cmp scratch8, imm8
					case Form::MemoryFirst: out.Byte(0x38); out.Byte(static_cast<std::uint8_t>(0xC0 | reg8 << 3 | scratch)); break;     // cmp scratch8, r8
					case Form::RegisterFirst: out.Byte(0x38); out.Byte(static_cast<std::uint8_t>(0xC0 | scratch << 3 | reg8)); break;   // cmp r8, scratch8
				}
			};
			const std::uint8_t compareBytes = form == Form::Immediate ? 3 : 2;
			out.Byte(static_cast<std::uint8_t>(0x50 + scratch));                                   // push scratch
			out.Byte(0x0F); out.Byte(0xB6); out.Byte(static_cast<std::uint8_t>(0x40 | scratch << 3 | base)); out.Byte(0x18); // movzx scratch, byte [base + 0x18]
			// A type compared with another (a search for type T): the exact type always matches, so a search for an added room's
			// own type still finds it; otherwise its effective type is tried.
			if (form != Form::Immediate) {
				compare();
				out.Byte(0x74); out.Byte(static_cast<std::uint8_t>(7 + 2 + 6 + compareBytes));       // je to the pop, equal as it is
			}
			out.Byte(0x81); out.Byte(static_cast<std::uint8_t>(0x78 | base)); out.Byte(0x00);       // cmp dword [base], room vtable
			out.Dword(static_cast<std::uint32_t>(Game::Resolve(Game::Address::RoomVtable)));
			out.Byte(0x75); out.Byte(0x06);                                                          // jne past the mapping
			out.Byte(0x8A); out.Byte(static_cast<std::uint8_t>(0x80 | scratch << 3 | scratch));      // mov scratch8, [scratch + effectiveType]
			out.Dword(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(effectiveType.data())));
			compare();
			out.Byte(static_cast<std::uint8_t>(0x58 + scratch));                                   // pop scratch (flags kept)
			out.Byte(0x0F); out.Byte(static_cast<std::uint8_t>(0x80 | condition)); out.Relative(target); // the site's own jump
			out.Byte(0xE9); out.Relative(site + compareSize + jumpSize);                             // back after it
			return compareSize + jumpSize;
		}
		// ---- The same where the game takes the type into a register first (Game::Address::RoomTypeReads): the stub reads the
		// effective type instead, runs the instructions its jump took the place of, and goes back. Where the type is then compared
		// with another register (a search for a type), the exact type is tried first, as above.
		constexpr std::size_t ReadStubSize = 96;
		// The number of bytes the site's jump takes the place of, or 0 if it is not such a read. `kept` holds the effective type
		// between the read and the comparison.
		std::size_t MakeReadStub(std::uintptr_t site, std::uint8_t* stub, std::uint8_t* kept) {
			const auto* code = reinterpret_cast<const std::uint8_t*>(site);
			constexpr std::size_t ReadSize = 3;
			if (code[0] != 0x8A || (code[1] & 0xC0) != 0x40 || code[2] != 0x18) return 0;
			const std::uint8_t base = code[1] & 7;
			const std::uint8_t type = code[1] >> 3 & 7;
			// ESP as the base has another form; from 4 on the registers are AH and so on.
			if (base == 4 || type > 3) return 0;
			// What the jump takes the place of: up to the comparison with another register if one comes soon, and at least its size.
			std::size_t size = ReadSize;
			std::size_t compareAt = 0;
			std::size_t compareSize = 0;
			constexpr int LookAhead = 3;
			for (int i = 0; i < LookAhead && compareSize == 0; ++i) {
				const auto next = InstructionDecoder::Decode(site + size);
				if (next.length == 0 || next.branch != Instruction::Branch::None || next.endsFlow) break;
				const auto opcode = code[size];
				const auto operands = code[size + 1];
				if (opcode >= 0x38 && opcode <= 0x3B && operands >= 0xC0 && ((operands & 7) == type || (operands >> 3 & 7) == type)) {
					compareAt = size;
					compareSize = next.length;
				}
				size += next.length;
			}
			if (compareSize == 0) size = ReadSize;
			while (size < 5) {
				const auto next = InstructionDecoder::Decode(site + size);
				if (next.length == 0 || next.branch != Instruction::Branch::None || next.endsFlow) return 0;
				size += next.length;
			}
			// Room for the stub's own code besides the instructions moved.
			if (size > ReadStubSize - 56) return 0;
			std::uint8_t scratch = 0;
			while (scratch == base || scratch == type) ++scratch;
			Emitter out{ stub };
			const auto copy = [&](std::size_t from, std::size_t to) { for (; from < to; ++from) out.Byte(code[from]); };
			const auto keptAddress = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(kept));
			out.Byte(0x9C);                                                                          // pushfd
			out.Byte(static_cast<std::uint8_t>(0x50 + scratch));                                     // push scratch
			out.Byte(0x0F); out.Byte(0xB6); out.Byte(static_cast<std::uint8_t>(0x40 | scratch << 3 | base)); out.Byte(0x18); // movzx scratch, byte [base + 0x18]
			out.Byte(0x81); out.Byte(static_cast<std::uint8_t>(0x78 | base)); out.Byte(0x00);        // cmp dword [base], room vtable
			out.Dword(static_cast<std::uint32_t>(Game::Resolve(Game::Address::RoomVtable)));
			out.Byte(0x75); out.Byte(0x06);                                                          // jne past the mapping
			out.Byte(0x8A); out.Byte(static_cast<std::uint8_t>(0x80 | scratch << 3 | scratch));      // mov scratch8, [scratch + effectiveType]
			out.Dword(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(effectiveType.data())));
			if (compareSize == 0) {
				out.Byte(0x8A); out.Byte(static_cast<std::uint8_t>(0xC0 | type << 3 | scratch));     // mov type8, scratch8
			}
			else {
				out.Byte(0x88); out.Byte(static_cast<std::uint8_t>(0x05 | scratch << 3)); out.Dword(keptAddress); // mov [kept], scratch8
			}
			out.Byte(static_cast<std::uint8_t>(0x58 + scratch));                                     // pop scratch
			out.Byte(0x9D);                                                                          // popfd
			if (compareSize == 0) copy(ReadSize, size);
			else {
				copy(0, compareAt + compareSize);                                                    // the read as it is, up to the comparison
				out.Byte(0x74); out.Byte(static_cast<std::uint8_t>(6 + compareSize));                // je past the second try
				out.Byte(0x8A); out.Byte(static_cast<std::uint8_t>(0x05 | type << 3)); out.Dword(keptAddress); // mov type8, [kept]
				copy(compareAt, compareAt + compareSize);
				copy(compareAt + compareSize, size);
			}
			out.Byte(0xE9); out.Relative(site + size);
			return size;
		}
		void MapTypeReads() {
			constexpr std::size_t SiteCount = std::size(Game::Address::RoomTypeReads);
			static std::array<std::uint8_t, SiteCount> kept{};
			auto* stubs = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, SiteCount * ReadStubSize, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
			if (stubs == nullptr) {
				Logger::Warning("Room registry: no memory for the room type reads; added rooms lack some of what the rooms they copy do.");
				return;
			}
			std::size_t mapped = 0;
			for (std::size_t i = 0; i < SiteCount; ++i) {
				const auto site = Game::Resolve(Game::Address::RoomTypeReads[i]);
				auto* stub = stubs + i * ReadStubSize;
				const auto size = MakeReadStub(site, stub, &kept[i]);
				if (size == 0) {
					Logger::Debug("Room registry: the room type read at " + StringUtils::ToHex(Game::Address::RoomTypeReads[i]) + " is not as expected; left alone.");
					continue;
				}
				std::vector<std::uint8_t> patch(size, 0x90);
				patch[0] = 0xE9;
				const auto relative = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(stub) - (site + 5));
				std::memcpy(patch.data() + 1, &relative, sizeof(relative));
				Memory::Patch(site, patch);
				++mapped;
			}
			FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
			Logger::Info("Room registry: " + std::to_string(mapped) + " of " + std::to_string(SiteCount)
				+ " room type reads take an added room for the room it copies (its objects, its own rules, searches).");
		}
		void MapTypeComparisons() {
			for (std::size_t i = 0; i < effectiveType.size(); ++i) effectiveType[i] = static_cast<std::uint8_t>(i);
			for (const auto& room : added) if (room->behavesLike != 0) effectiveType[room->id] = room->behavesLike;
			constexpr std::size_t SiteCount = std::size(Game::Address::RoomTypeComparisons);
			auto* stubs = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, SiteCount * StubSize, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
			if (stubs == nullptr) {
				Logger::Warning("Room registry: no memory for the room type stubs; creatures do not take added rooms for the rooms they copy.");
				return;
			}
			std::size_t mapped = 0;
			for (std::size_t i = 0; i < SiteCount; ++i) {
				if (std::ranges::find(Game::Address::RoomTypeComparisonsExact, Game::Address::RoomTypeComparisons[i])
					!= std::end(Game::Address::RoomTypeComparisonsExact)) continue;
				const auto site = Game::Resolve(Game::Address::RoomTypeComparisons[i]);
				auto* stub = stubs + i * StubSize;
				const auto size = MakeTypeStub(site, stub);
				if (size < 5) {
					Logger::Debug("Room registry: the room type comparison at " + StringUtils::ToHex(Game::Address::RoomTypeComparisons[i]) + " is not as expected; left alone.");
					continue;
				}
				std::vector<std::uint8_t> patch(size, 0x90);
				patch[0] = 0xE9;
				const auto relative = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(stub) - (site + 5));
				std::memcpy(patch.data() + 1, &relative, sizeof(relative));
				Memory::Patch(site, patch);
				++mapped;
			}
			FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
			Logger::Info("Room registry: " + std::to_string(mapped) + " of " + std::to_string(SiteCount)
				+ " room type comparisons take an added room for the room it copies (creature jobs, the player's room searches and counts).");
		}
		constexpr std::array<SlotFn, 5> Dispatchers = { &Dispatch<RoomEvent::Tick, 0>, &Dispatch<RoomEvent::SizeChanged, 1>, &Dispatch<RoomEvent::Damaged, 2>,
			&Dispatch<RoomEvent::AfterLoad, 3>, &Dispatch<RoomEvent::Removed, 4> };
		// A player's availability for an added room still at "not available" (1, what a level that does not name it leaves) is
		// its original's for that player, in the campaign only: in skirmish and multiplayer the game settings' room list gives
		// every keeper each room's state, the added room's own row included, so its own state stands (switched off there,
		// it stays off whatever its original's is).
		using AvailabilityFn = std::int32_t(__fastcall*)(void* player, void* unused, std::uint32_t type);
		AvailabilityFn originalAvailability = nullptr;
		constexpr std::int32_t NotAvailable = 1;
		std::int32_t __fastcall AvailabilityDetour(void* player, void* unused, std::uint32_t type) {
			const std::int32_t state = originalAvailability(player, unused, type);
			if (state != NotAvailable) return state;
			const auto mode = Memory::Read<std::int32_t>(Game::Resolve(Game::Address::PlayMode));
			if (mode == Game::PlayModeSkirmish || mode == Game::PlayModeMultiplayer) return state;
			const auto* room = FindAdded(static_cast<std::uint8_t>(type));
			if (room == nullptr || room->behavesLike == 0) return state;
			return originalAvailability(player, unused, room->behavesLike);
		}
	}

	namespace {
		// ---- The line about a room in the panel's text bar is one text a type, with the original's name written in it, and its
		// "owned" counts rooms as the game's rules do, a room's copies with it. In that line each room has its own name and counts
		// rooms of its very type. Only text: nothing of it goes into the simulation.
		using RoomTextFn = std::int32_t(__fastcall*)(std::uint8_t* room, void* unused, wchar_t* out);
		using RoomCountFn = std::int32_t(__fastcall*)(std::uint8_t* player, void* unused, std::uint32_t type);
		RoomTextFn originalRoomText = nullptr;
		RoomCountFn originalRoomCount = nullptr;
		// The room whose line is being written.
		const std::uint8_t* textRoom = nullptr;
		constexpr std::size_t TextCharacters = 0x200;

		std::int32_t __fastcall RoomCountDetour(std::uint8_t* player, void* unused, std::uint32_t type) {
			if (textRoom == nullptr) return originalRoomCount(player, unused, type);
			const auto wanted = textRoom[Game::Offset::RoomType];
			const auto* things = reinterpret_cast<const std::uint8_t* const*>(Game::Resolve(Game::Address::ThingTable));
			std::int32_t count = 0;
			for (const auto* room = things[Load<std::uint16_t>(player + Game::Offset::PlayerFirstRoom)]; room != nullptr; room = things[Load<std::uint16_t>(room + Game::Offset::RoomNextOwned)]) {
				if (room[Game::Offset::RoomType] == wanted) ++count;
			}
			return count;
		}
		std::wstring RoomName(const std::uint8_t* data) {
			using TextByIdFn = const char*(__cdecl*)(std::uint32_t id);
			using TextToWideFn = std::int32_t(__cdecl*)(const char* text, wchar_t* out, std::int32_t size);
			if (data == nullptr) return {};
			const auto* text = reinterpret_cast<TextByIdFn>(Game::Resolve(Game::Address::TextById))(Load<std::uint16_t>(data + Game::Offset::RoomDataNameText));
			wchar_t wide[TextCharacters] = {};
			if (text == nullptr) return {};
			reinterpret_cast<TextToWideFn>(Game::Resolve(Game::Address::TextToWide))(text, wide, static_cast<std::int32_t>(TextCharacters));
			wide[TextCharacters - 1] = 0;
			return wide;
		}
		std::int32_t __fastcall RoomTextDetour(std::uint8_t* room, void* unused, wchar_t* out) {
			textRoom = room;
			const auto result = originalRoomText(room, unused, out);
			textRoom = nullptr;
			const auto* own = FindAdded(room[Game::Offset::RoomType]);
			auto* world = Memory::Read<std::uint8_t*>(Game::Resolve(Game::Address::WorldPointer));
			if (own == nullptr || own->behavesLike == 0 || out == nullptr || world == nullptr) return result;
			using RoomDataFn = const std::uint8_t*(__fastcall*)(void* world, void* unused, std::uint32_t type);
			const auto roomData = Memory::Read<RoomDataFn>(Load<std::uintptr_t>(world) + Game::Offset::WorldRoomData);
			const auto from = RoomName(roomData(world, nullptr, own->behavesLike));
			const auto to = RoomName(Load<const std::uint8_t*>(room + Game::Offset::RoomData));
			if (from.empty() || to.empty() || from == to) return result;
			std::wstring line(out, wcsnlen(out, TextCharacters - 1));
			// The line may write it in other capitals than the name's own text.
			const auto at = FindStringOrdinal(FIND_FROMSTART, line.c_str(), static_cast<int>(line.size()), from.c_str(), static_cast<int>(from.size()), TRUE);
			if (at < 0) return result;
			line.replace(static_cast<std::size_t>(at), from.size(), to);
			if (line.size() >= TextCharacters) line.resize(TextCharacters - 1);
			std::memcpy(out, line.c_str(), (line.size() + 1) * sizeof(wchar_t));
			return result;
		}
		// ---- A Library keeps two books for each of its Book Cases, the object it stands on its middle tiles. A room copied from it
		// with another object there had no room for any: Imps carried a book to it, were refused, and tried again for good. Its own
		// object counts instead.
		constexpr std::size_t MiddleObjects = 0x39A;
		constexpr std::size_t MiddleObjectCount = 3;
		constexpr std::uint8_t BookCase = 64;
		std::array<std::uint8_t, 256> bookHolder{};
		void InstallBookHolders() {
			bookHolder.fill(BookCase);
			bool needed = false;
			for (const auto& room : added) {
				if (room->behavesLike != Game::Room::Library || room->record.size() < MiddleObjects + MiddleObjectCount) continue;
				// The first one there is; with none, as in the Library.
				for (std::size_t i = 0; i < MiddleObjectCount; ++i) {
					const auto object = room->record[MiddleObjects + i];
					if (object == 0) continue;
					bookHolder[room->id] = object;
					needed = needed || object != BookCase;
					break;
				}
			}
			if (!needed) return;
			const auto site = Game::Resolve(Game::Address::LibraryBookCases);
			constexpr std::size_t StubBytes = 32;
			auto* stub = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, StubBytes, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
			if (stub == nullptr || !Memory::Matches(site, { 0x85, 0xC0, 0x74, 0x1F, 0xB1, BookCase })) {
				Logger::Warning("Room registry: unexpected game code at the Library's books; rooms copied from it with other objects keep none.");
				return;
			}
			Emitter out{ stub };
			out.Byte(0x85); out.Byte(0xC0);                                                              // test eax, eax
			out.Byte(0x0F); out.Byte(0x84); out.Relative(Game::Resolve(Game::Address::LibraryBooksCounted)); // jz: no objects
			out.Byte(0x0F); out.Byte(0xB6); out.Byte(0x4B); out.Byte(static_cast<std::uint8_t>(Game::Offset::RoomType)); // movzx ecx, byte [ebx + type]
			out.Byte(0x8A); out.Byte(0x89); out.Dword(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(bookHolder.data()))); // mov cl, [ecx + bookHolder]
			out.Byte(0xE9); out.Relative(Game::Resolve(Game::Address::LibraryBookCasesLoop));
			FlushInstructionCache(GetCurrentProcess(), stub, StubBytes);
			std::vector<std::uint8_t> patch(6, 0x90);
			patch[0] = 0xE9;
			const auto relative = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(stub) - (site + 5));
			std::memcpy(patch.data() + 1, &relative, sizeof(relative));
			Memory::Patch(site, patch);
			Logger::Info("Room registry: rooms copied from the Library keep books at their own objects.");
		}

		void InstallRoomText() {
			const auto text = Game::Resolve(Game::Address::RoomTextLine);
			const auto count = Game::Resolve(Game::Address::PlayerRoomCount);
			// push -1; push 0x64CE41; mov eax, fs:[0]
			const bool hooked = Memory::Matches(text, { 0x6A, 0xFF, 0x68, 0x41, 0xCE, 0x64, 0x00 })
				// xor edx, edx; xor eax, eax; mov dx, [ecx + 0x36]
				&& Memory::Matches(count, { 0x33, 0xD2, 0x33, 0xC0, 0x66, 0x8B, 0x51, 0x36 })
				&& HookManager::CreateHook(text, reinterpret_cast<void*>(&RoomTextDetour), reinterpret_cast<void**>(&originalRoomText))
				&& HookManager::CreateHook(count, reinterpret_cast<void*>(&RoomCountDetour), reinterpret_cast<void**>(&originalRoomCount))
				&& HookManager::EnableHook(count) && HookManager::EnableHook(text);
			if (hooked) return;
			HookManager::RemoveHook(text);
			HookManager::RemoveHook(count);
			Logger::Warning("Room registry: unexpected game code at a room's text; the mods' rooms are called what they copy in the text bar.");
		}
	}

	IRoomRegistry& RoomRegistry::Api() { return registry; }

	void RoomRegistry::SetCurrentMod(const std::string& name) { currentMod = name; }

	fs::path RoomRegistry::ListFor(const std::string& underData) {
		if (added.empty()) return {};
		const auto lower = StringUtils::ToLower(underData);
		const bool rooms = lower == StringUtils::ToLower(RoomsPath);
		if (!rooms && lower != StringUtils::ToLower(TerrainPath)) return {};
		if (!mergedTried) MakeMerged();
		return rooms ? mergedRooms : mergedTerrain;
	}

	fs::path RoomRegistry::LevelListFor(const fs::path& path) {
		if (added.empty()) return {};
		if (!StringUtils::ToLower(path.filename().string()).ends_with("globals.kld")) return {};
		std::string error;
		auto file = LevelFiles::ReadFile(path, error);
		auto* roomsSection = file ? file->Find(RoomsSection) : nullptr;
		auto* terrainSection = file ? file->Find(TerrainSection) : nullptr;
		if (roomsSection == nullptr || terrainSection == nullptr) return {};
		auto rooms = LevelFiles::DecodeList(*roomsSection, RoomRecordSize, error);
		auto terrain = LevelFiles::DecodeList(*terrainSection, TerrainRecordSize, error);
		if (!rooms || !terrain) {
			Logger::Warning("Room registry: could not read the level's room lists in " + path.string() + " (" + error + "); it is read without the mods' rooms.");
			return {};
		}
		if (AddTo(*rooms, *terrain, path.string()) == 0) return {};
		LevelFiles::EncodeList(*rooms, *roomsSection);
		LevelFiles::EncodeList(*terrain, *terrainSection);
		// One cache file per level list, by the order they were first opened.
		static std::vector<std::string> seen;
		const auto key = StringUtils::ToLower(path.lexically_normal().string());
		auto place = std::ranges::find(seen, key);
		if (place == seen.end()) place = seen.insert(seen.end(), key);
		const auto target = WriteCache(Paths::Root() / "cache" / "levels", "rooms-" + std::to_string(place - seen.begin()) + "-" + path.filename().string(), *file);
		if (!target.empty()) Logger::Info("Room registry: the level's lists " + path.string() + " are read with the mods' rooms added.");
		return target;
	}

	void RoomRegistry::InstallBehavior() {
		if (added.empty() || !Bases()) return;
		const auto total = baseRooms->list.records.size() + added.size();
		const auto table = Game::Resolve(Game::Address::RoomHandlerTable);
		// Each site: "cmp al, 0x1A; ja +0x15" at - 0x10, and "lea eax, [eax + ecx*8 + 0x6A1E9F]", or the same with edx.
		const auto displacement = static_cast<std::uint32_t>(table - HandlerEntrySize);
		const std::uint8_t* d = reinterpret_cast<const std::uint8_t*>(&displacement);
		bool sitesMatch = true;
		for (const auto site : Game::Address::RoomHandlerSites) {
			const auto at = Game::Resolve(site);
			sitesMatch = sitesMatch && Memory::Matches(at - 0x10, { 0x3C, 0x1A, 0x77, 0x15 })
				&& (Memory::Matches(at, { 0x8D, 0x84, 0xC8, d[0], d[1], d[2], d[3] }) || Memory::Matches(at, { 0x8D, 0x84, 0xD0, d[0], d[1], d[2], d[3] }));
		}
		if (!sitesMatch || Memory::Read<std::uint8_t>(table) != 1) {
			Logger::Warning("Room registry: unexpected game code; the mods' rooms are in the lists but do nothing of their own.");
			return;
		}
		handlerTable.assign(total * HandlerEntrySize, 0);
		const auto stock = (std::min)(StockHandlerTypes, baseRooms->list.records.size());
		std::memcpy(handlerTable.data(), reinterpret_cast<const void*>(table), stock * HandlerEntrySize);
		for (const auto& room : added) {
			auto* entry = handlerTable.data() + (room->id - 1u) * HandlerEntrySize;
			if (room->behavesLike >= 1 && room->behavesLike <= stock) std::memcpy(entry, reinterpret_cast<const void*>(table + (room->behavesLike - 1u) * HandlerEntrySize), HandlerEntrySize);
			entry[0] = room->id;
			// Its five event functions: the original's kept, ours in their place.
			for (std::size_t i = 0; i < EventSlots.size(); ++i) {
				std::memcpy(&room->originals[i], entry + EventSlots[i], sizeof(std::uint32_t));
				const auto dispatcher = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(Dispatchers[i]));
				std::memcpy(entry + EventSlots[i], &dispatcher, sizeof(dispatcher));
			}
		}
		const auto ours = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(handlerTable.data()) - HandlerEntrySize);
		for (const auto site : Game::Address::RoomHandlerSites) {
			const auto at = Game::Resolve(site);
			Memory::Write<std::uint8_t>(at - 0x0F, static_cast<std::uint8_t>(total));
			Memory::Write<std::uint32_t>(at + 3, ours);
		}
		MapTypeComparisons();
		MapTypeReads();
		InstallRoomText();
		InstallBookHolders();
		// "mov eax, [ecx + 0x56]; push ebx; mov ebx, [esp + 8]"
		const auto availability = Game::Resolve(Game::Address::PlayerRoomAvailability);
		const bool hooked = Memory::Matches(availability, { 0x8B, 0x41, 0x56, 0x53, 0x8B, 0x5C, 0x24, 0x08 })
			&& HookManager::CreateHook(availability, reinterpret_cast<void*>(&AvailabilityDetour), reinterpret_cast<void**>(&originalAvailability))
			&& HookManager::EnableHook(availability);
		if (!hooked) {
			HookManager::RemoveHook(availability);
			Logger::Warning("Room registry: unexpected game code; the mods' rooms are only available where a level names them.");
		}
		Logger::Info("Room registry: " + std::to_string(added.size()) + " added room(s) behave as the rooms they were copied from (" + std::to_string(total) + " room types).");
	}

	std::vector<std::vector<std::uint8_t>> RoomRegistry::AddedTerrainRecords() {
		std::vector<std::vector<std::uint8_t>> records;
		for (const auto& room : added) records.push_back(room->terrain);
		return records;
	}

	std::uint8_t RoomRegistry::BehavesAs(std::uint8_t type) {
		const auto* room = FindAdded(type);
		return room != nullptr && room->behavesLike != 0 ? room->behavesLike : type;
	}

	std::uint8_t RoomRegistry::TypeByName(const std::string& name) {
		if (!name.empty() && name.size() <= 3 && std::ranges::all_of(name, [](char c) { return c >= '0' && c <= '9'; })) {
			const auto number = std::stoul(name);
			return number <= MostIds ? static_cast<std::uint8_t>(number) : std::uint8_t{ 0 };
		}
		if (!Bases()) return 0;
		const auto wanted = StringUtils::ToLower(name);
		const auto& rooms = baseRooms->list.records;
		for (std::size_t i = 0; i < rooms.size(); ++i) if (StringUtils::ToLower(NameOf(rooms[i])) == wanted) return static_cast<std::uint8_t>(i + 1);
		for (const auto& room : added) if (StringUtils::ToLower(NameOf(room->record)) == wanted) return room->id;
		return 0;
	}

	std::uint8_t RoomRegistry::CopiedFrom(const std::string& name) {
		const auto wanted = StringUtils::ToLower(name);
		for (const auto& room : added) if (StringUtils::ToLower(NameOf(room->record)) == wanted) return room->behavesLike;
		return 0;
	}
}
