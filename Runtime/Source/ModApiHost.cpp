#include "ModApiHost.h"
#include "CreatureSlide.h"
#include "CreatureSpells.h"
#include "GameAddresses.h"
#include "HookManager.h"
#include "Logger.h"
#include "Memory.h"
#include "ModMeshes.h"
#include "ModPictures.h"
#include "ModTextures.h"
#include "PatternScanner.h"
#include "SessionOptions.h"
#include "TileTexts.h"
#include "TrapRegistry.h"
#include <algorithm>
#include <cstring>
#include <exception>
#include <memory>
#include <string>
#include <vector>

namespace KeeperForge2 {
	namespace {
		template<typename T> T Load(const std::uint8_t* at) {
			T value{};
			std::memcpy(&value, at, sizeof(T));
			return value;
		}
		std::uint8_t* World() { return *reinterpret_cast<std::uint8_t**>(Game::Resolve(Game::Address::WorldPointer)); }
		// A thing by its tag (players, creatures and rooms are all things), or null.
		std::uint8_t* Thing(std::uint16_t tag) {
			tag &= Game::TagMask;
			if (tag == 0) return nullptr;
			return reinterpret_cast<std::uint8_t* const*>(Game::Resolve(Game::Address::ThingTable))[tag];
		}
		template<typename T> T WorldMethod(const std::uint8_t* world, std::uintptr_t slot) {
			return reinterpret_cast<T>((*reinterpret_cast<const std::uintptr_t* const*>(world))[slot / sizeof(std::uintptr_t)]);
		}
		using WorldIntFn = std::int32_t(__fastcall*)(const std::uint8_t* world);
		using TileAtFn = std::uint8_t*(__fastcall*)(std::uint8_t* world, void* unused, std::int32_t x, std::int32_t y);
		using ObjectCreateFn = std::int32_t(__fastcall*)(std::uint8_t* things, void* unused, std::uint32_t type, std::uint32_t ownerTag, const std::int32_t* position, std::uint8_t** made);
		using GameTurnFn = std::uint32_t(__fastcall*)(const std::uint8_t* world);
		// The first player in the world's list, and the next.
		std::uint8_t* FirstPlayer(const std::uint8_t* world) { return Thing(Load<std::uint16_t>(world + Game::Offset::WorldPlayers)); }
		std::uint8_t* NextPlayer(const std::uint8_t* player) { return Thing(Load<std::uint16_t>(player + Game::Offset::PlayerNext)); }
		std::uint8_t PlayerNumberOfTag(std::uint16_t tag) {
			const auto* player = Thing(tag);
			return player != nullptr ? player[Game::Offset::PlayerNumber] : std::uint8_t{ 0 };
		}
		// A thing's tag is at + 4; ThingKind (0 a creature) is also which world list it is on (9 none: a removed creature in
		// the pool, still marked in use).
		constexpr std::uintptr_t ThingTag = 0x4;
		void FillCreature(const std::uint8_t* creature, ModCreature& out) {
			out.tag = Load<std::uint16_t>(creature + ThingTag);
			out.type = creature[Game::Offset::CreatureType];
			out.level = creature[Game::Offset::CreatureLevel];
			out.owner = PlayerNumberOfTag(Load<std::uint16_t>(creature + Game::Offset::CreatureOwner));
			out.health = Load<std::int32_t>(creature + Game::Offset::CreatureHealth);
			out.x = Load<std::int32_t>(creature + Game::Offset::ThingX);
			out.y = Load<std::int32_t>(creature + Game::Offset::ThingY);
		}

		// ---- The shared random number. At each game turn (and level start) it starts from the game's synced seed and the
		// turn, so it is the same on every machine; it never steps the game's own seed.
		std::uint32_t randomState = 0;
		void StartRandom() {
			const auto* world = World();
			if (world == nullptr) return;
			const auto seed = Load<std::uint32_t>(world + Game::Offset::WorldGameSeed);
			const auto turn = reinterpret_cast<GameTurnFn>(Game::Resolve(Game::Address::WorldGameTurn))(world);
			randomState = seed ^ (turn * 0x9E3779B9u) ^ 0x4B463252u;
		}
		std::uint32_t NextRandom() {
			randomState += 0x9E3779B9u;
			std::uint32_t z = randomState;
			z = (z ^ (z >> 16)) * 0x85EBCA6Bu;
			z = (z ^ (z >> 13)) * 0xC2B2AE35u;
			return z ^ (z >> 16);
		}

		class GameData final : public IModGame {
			public:
				bool InLevel() const override { return World() != nullptr; }
				std::int32_t GetPlayMode() const override { return Memory::Read<std::int32_t>(Game::Resolve(Game::Address::PlayMode)); }
				std::uint32_t GetGameTurn() const override {
					const auto* world = World();
					return world != nullptr ? reinterpret_cast<GameTurnFn>(Game::Resolve(Game::Address::WorldGameTurn))(world) : 0;
				}
				std::uint8_t GetLocalPlayer() const override {
					return World() != nullptr ? Memory::Read<std::uint8_t>(Game::Resolve(Game::Address::LocalPlayerNumber)) : std::uint8_t{ 0 };
				}
				std::uint8_t* PlayerByNumber(std::uint8_t number) const {
					const auto* world = World();
					if (world == nullptr) return nullptr;
					for (const auto* player = FirstPlayer(world); player != nullptr; player = NextPlayer(player)) {
						if (player[Game::Offset::PlayerNumber] == number) return const_cast<std::uint8_t*>(player);
					}
					return nullptr;
				}
				std::int32_t GetMaxMana(std::uint8_t number) const override {
					const auto* player = PlayerByNumber(number);
					return player != nullptr ? Load<std::int32_t>(player + Game::Offset::PlayerMaxMana) : 0;
				}
				std::int32_t AddMana(std::uint8_t number, std::int32_t amount) override {
					auto* player = PlayerByNumber(number);
					if (player == nullptr) return 0;
					const auto before = Load<std::int32_t>(player + Game::Offset::PlayerMana);
					const auto most = Load<std::int32_t>(player + Game::Offset::PlayerMaxMana);
					// As the game's own income keeps it (0x4C10E0): not below 0, not above the most (a player already over it,
					// such as the Good player's endless mana, is not brought down by a gain).
					std::int64_t after = static_cast<std::int64_t>(before) + amount;
					if (after < 0) after = 0;
					if (amount > 0 && after > most) after = (std::max)(static_cast<std::int64_t>(most), static_cast<std::int64_t>(before));
					const auto value = static_cast<std::int32_t>(after);
					std::memcpy(player + Game::Offset::PlayerMana, &value, sizeof(value));
					return value - before;
				}
				bool GetPlayer(std::uint8_t number, ModPlayer& out) const override {
					const auto* world = World();
					if (world == nullptr) return false;
					for (const auto* player = FirstPlayer(world); player != nullptr; player = NextPlayer(player)) {
						if (player[Game::Offset::PlayerNumber] != number) continue;
						out.number = number;
						out.mana = Load<std::int32_t>(player + Game::Offset::PlayerMana);
						out.heartX = Load<std::uint16_t>(player + Game::Offset::PlayerHeartX);
						out.heartY = Load<std::uint16_t>(player + Game::Offset::PlayerHeartY);
						return true;
					}
					return false;
				}
				std::uint32_t GetMapWidth() const override {
					const auto* world = World();
					return world != nullptr ? static_cast<std::uint32_t>(WorldMethod<WorldIntFn>(world, Game::Offset::WorldMapWidth)(world)) : 0;
				}
				std::uint32_t GetMapHeight() const override {
					const auto* world = World();
					return world != nullptr ? static_cast<std::uint32_t>(WorldMethod<WorldIntFn>(world, Game::Offset::WorldMapHeight)(world)) : 0;
				}
				bool GetTile(std::uint32_t x, std::uint32_t y, ModTile& out) const override {
					auto* world = World();
					if (world == nullptr || x >= GetMapWidth() || y >= GetMapHeight()) return false;
					const auto* tile = WorldMethod<TileAtFn>(world, Game::Offset::WorldTileAt)(world, nullptr, static_cast<std::int32_t>(x), static_cast<std::int32_t>(y));
					if (tile == nullptr) return false;
					out.terrain = tile[Game::Offset::TileTerrain];
					out.owner = PlayerNumberOfTag(Load<std::uint16_t>(tile + Game::Offset::TileOwner));
					const auto* room = Thing(Load<std::uint16_t>(tile + Game::Offset::TileRoom));
					out.roomType = room != nullptr ? room[Game::Offset::RoomType] : std::uint8_t{ 0 };
					return true;
				}
				void ForEachCreature(std::uint8_t owner, ModCreatureFn callback, void* context) const override {
					const auto* world = World();
					if (world == nullptr || callback == nullptr) return;
					for (const auto* player = FirstPlayer(world); player != nullptr; player = NextPlayer(player)) {
						if (owner != 0 && player[Game::Offset::PlayerNumber] != owner) continue;
						for (const auto* creature = Thing(Load<std::uint16_t>(player + Game::Offset::PlayerFirstCreature)); creature != nullptr;
							creature = Thing(Load<std::uint16_t>(creature + Game::Offset::CreatureNextOwned))) {
							ModCreature found;
							FillCreature(creature, found);
							callback(found, context);
						}
					}
				}
				bool GetCreature(std::uint16_t tag, ModCreature& out) const override {
					if (World() == nullptr || tag == 0 || tag > Game::TagMask) return false;
					if (Memory::Read<std::uint8_t>(Game::Resolve(Game::Address::ThingInUse) + tag) == 0) return false;
					const auto* thing = Thing(tag);
					if (thing == nullptr || Load<std::int32_t>(thing + Game::Offset::ThingKind) != 0) return false;
					FillCreature(thing, out);
					return true;
				}
				bool AddObject(std::uint8_t type, std::uint8_t owner, std::int32_t x, std::int32_t y, std::uint16_t angle) override {
					auto* world = World();
					if (world == nullptr || type == 0 || x < 0 || y < 0) return false;
					const auto tileX = static_cast<std::uint32_t>(x) >> 12;
					const auto tileY = static_cast<std::uint32_t>(y) >> 12;
					if (tileX >= GetMapWidth() || tileY >= GetMapHeight()) return false;
					const auto* player = PlayerByNumber(owner);
					if (player == nullptr) return false;
					const auto create = Game::Resolve(Game::Address::ObjectCreate);
					// push ebx; mov ebx, [esp + 8]; push esi; push edi; mov edi, ecx; push ebx; mov ecx, [edi + 0x14]
					static const bool usable = Memory::Matches(create, { 0x53, 0x8B, 0x5C, 0x24, 0x08, 0x56, 0x57, 0x8B, 0xF9, 0x53, 0x8B, 0x4F, 0x14 });
					if (!usable) return false;
					std::int32_t position[3] = { x, y, 0 };
					std::uint8_t* object = nullptr;
					const auto ownerTag = Load<std::uint16_t>(player + ThingTag);
					if (reinterpret_cast<ObjectCreateFn>(create)(world + Game::Offset::WorldCreatures, nullptr, type, ownerTag, position, &object) == 0 || object == nullptr) return false;
					const auto turn = static_cast<std::uint16_t>(angle & 0x7FF);
					std::memcpy(object + Game::Offset::ObjectAngle, &turn, sizeof(turn));
					return true;
				}
				std::uint32_t CountObjects(std::uint8_t type) const override {
					if (World() == nullptr || type == 0) return 0;
					const auto* inUse = reinterpret_cast<const std::uint8_t*>(Game::Resolve(Game::Address::ThingInUse));
					const auto vtable = Game::Resolve(Game::Address::ObjectVtable);
					std::uint32_t count = 0;
					for (std::uint32_t tag = 1; tag <= Game::TagMask; ++tag) {
						if (inUse[tag] == 0) continue;
						const auto* thing = Thing(static_cast<std::uint16_t>(tag));
						if (thing != nullptr && Load<std::uintptr_t>(thing) == vtable && thing[Game::Offset::ObjectType] == type) ++count;
					}
					return count;
				}
				bool RemoveOldestObject(std::uint8_t type) override {
					auto* world = World();
					if (world == nullptr || type == 0) return false;
					const auto vtable = Game::Resolve(Game::Address::ObjectVtable);
					std::uint8_t* oldest = nullptr;
					auto* object = Thing(Load<std::uint16_t>(world + Game::Offset::WorldCreatures + Game::Offset::ObjectsNewest));
					// No more steps than there are tags, whatever the list holds.
					for (std::uint32_t steps = 0; object != nullptr && steps <= Game::TagMask; ++steps) {
						if (Load<std::uintptr_t>(object) == vtable && object[Game::Offset::ObjectType] == type) oldest = object;
						object = Thing(Load<std::uint16_t>(object + Game::Offset::ThingNextOlder));
					}
					if (oldest == nullptr) return false;
					// The game's own way to take an object away.
					using RemoveFn = void(__fastcall*)(std::uint8_t* object);
					reinterpret_cast<RemoveFn>(Load<std::uintptr_t>(reinterpret_cast<const std::uint8_t*>(vtable) + Game::Offset::ThingRemoveSlot))(oldest);
					return true;
				}
				std::uint32_t Random(std::uint32_t bound) override { return bound == 0 ? 0 : NextRandom() % bound; }
				// A thing of a tag, when it is in use and of that class, else null.
				static std::uint8_t* ThingOfClass(std::uint16_t tag, std::uintptr_t vtable) {
					if (World() == nullptr || tag == 0 || tag > Game::TagMask || Memory::Read<std::uint8_t>(Game::Resolve(Game::Address::ThingInUse) + tag) == 0) return nullptr;
					auto* thing = Thing(tag);
					return thing != nullptr && Load<std::uintptr_t>(thing) == Game::Resolve(vtable) ? thing : nullptr;
				}
				static std::uint8_t* LivingCreature(std::uint16_t tag) {
					if (World() == nullptr || tag == 0 || tag > Game::TagMask || Memory::Read<std::uint8_t>(Game::Resolve(Game::Address::ThingInUse) + tag) == 0) return nullptr;
					auto* thing = Thing(tag);
					return thing != nullptr && Load<std::int32_t>(thing + Game::Offset::ThingKind) == 0 && Load<std::int32_t>(thing + Game::Offset::CreatureHealth) > 0 ? thing : nullptr;
				}
				void ForEachObject(std::uint8_t type, ModThingFn callback, void* context) const override {
					const auto* world = World();
					if (world == nullptr || type == 0 || callback == nullptr) return;
					const auto vtable = Game::Resolve(Game::Address::ObjectVtable);
					const auto* object = Thing(Load<std::uint16_t>(world + Game::Offset::WorldCreatures + Game::Offset::ObjectsNewest));
					// No more steps than there are tags, whatever the list holds.
					for (std::uint32_t steps = 0; object != nullptr && steps <= Game::TagMask; ++steps) {
						const auto* next = Thing(Load<std::uint16_t>(object + Game::Offset::ThingNextOlder));
						if (Load<std::uintptr_t>(object) == vtable && object[Game::Offset::ObjectType] == type) {
							ModThing found;
							FillThing(object, type, found);
							callback(found, context);
						}
						object = next;
					}
				}
				bool RemoveObject(std::uint16_t tag) override {
					auto* object = ThingOfClass(tag, Game::Address::ObjectVtable);
					if (object == nullptr) return false;
					CallSlot(object, Game::Offset::ThingRemoveSlot);
					return true;
				}
				void ForEachTrap(std::uint8_t type, ModThingFn callback, void* context) const override {
					const auto* world = World();
					if (world == nullptr || type == 0 || callback == nullptr) return;
					for (const auto* player = FirstPlayer(world); player != nullptr; player = NextPlayer(player)) {
						const auto* trap = Thing(Load<std::uint16_t>(player + Game::Offset::PlayerFirstTrap));
						for (std::uint32_t steps = 0; trap != nullptr && steps <= Game::TagMask; ++steps) {
							const auto* next = Thing(Load<std::uint16_t>(trap + Game::Offset::CreatureNextOwned));
							// Not one being made, nor one being destroyed.
							if (trap[Game::Offset::TrapDoorType] == type && (trap[Game::Offset::TrapFlags] & Game::Offset::TrapUnfinishedFlag) == 0
								&& Load<std::int32_t>(trap + Game::Offset::CreatureHealth) > 0) {
								ModThing found;
								FillThing(trap, type, found);
								found.madeTurn = Load<std::uint32_t>(trap + Game::Offset::TrapMadeTurn);
								callback(found, context);
							}
							trap = next;
						}
					}
				}
				bool DestroyTrap(std::uint16_t tag) override {
					auto* trap = ThingOfClass(tag, Game::Address::TrapVtable);
					if (trap == nullptr) return false;
					CallSlot(trap, Game::Offset::ThingDestroySlot);
					return true;
				}
				bool AddGold(std::uint8_t number, std::int32_t amount, std::uint32_t tileX, std::uint32_t tileY) override {
					auto* world = World();
					auto* player = PlayerByNumber(number);
					if (player == nullptr || amount <= 0 || tileX >= GetMapWidth() || tileY >= GetMapHeight()) return false;
					const auto change = Game::Resolve(Game::Address::PlayerChangeGold);
					// sub esp, 0x1C; push ebx; push ebp; mov ebp, [esp + 0x28]; mov ebx, ecx
					static const bool usable = Memory::Matches(change, { 0x83, 0xEC, 0x1C, 0x53, 0x55, 0x8B, 0x6C, 0x24, 0x28, 0x8B, 0xD9 });
					if (!usable) return false;
					using ChangeGoldFn = std::uint32_t(__fastcall*)(std::uint8_t* player, void* unused, std::int32_t amount, std::int32_t countOnly, std::uint32_t x, std::uint32_t y);
					using ShowMoneyFn = void(__fastcall*)(std::uint8_t* world, void* unused, std::uint32_t playerTag, const std::int32_t* position, std::int32_t amount, std::int32_t last);
					const std::int32_t position[3] = { static_cast<std::int32_t>(tileX * 4096 + 2048), static_cast<std::int32_t>(tileY * 4096 + 2048), 4096 };
					reinterpret_cast<ShowMoneyFn>(Game::Resolve(Game::Address::ShowMoneyText))(world, nullptr, Load<std::uint16_t>(player + ThingTag), position, amount, 0);
					reinterpret_cast<ChangeGoldFn>(change)(player, nullptr, amount, 0, tileX, tileY);
					return true;
				}
				bool AreEnemies(std::uint8_t number, std::uint8_t otherNumber) const override {
					auto* player = PlayerByNumber(number);
					const auto* other = PlayerByNumber(otherNumber);
					if (player == nullptr || other == nullptr || player == other) return false;
					const auto test = Game::Resolve(Game::Address::PlayerIsEnemy);
					// mov eax, [esp + 4]; cmp ax, [ecx + 4]
					static const bool usable = Memory::Matches(test, { 0x8B, 0x44, 0x24, 0x04, 0x66, 0x3B, 0x41, 0x04 });
					using EnemyFn = std::int32_t(__fastcall*)(std::uint8_t* player, void* unused, std::uint32_t otherTag);
					return usable && reinterpret_cast<EnemyFn>(test)(player, nullptr, Load<std::uint16_t>(other + ThingTag)) != 0;
				}
				bool IsOnGround(std::uint16_t tag) const override {
					auto* creature = LivingCreature(tag);
					if (creature == nullptr || Load<std::int32_t>(creature + Game::Offset::ThingPlaced) == Game::Offset::ThingPlacedNowhere) return false;
					const auto test = Game::Resolve(Game::Address::CreatureIsFlying);
					// push esi; mov esi, ecx; mov ecx, [esi + 0x370]
					static const bool usable = Memory::Matches(test, { 0x56, 0x8B, 0xF1, 0x8B, 0x8E, 0x70, 0x03, 0x00, 0x00 });
					using FlyingFn = std::uint32_t(__fastcall*)(const std::uint8_t* creature);
					return !usable || reinterpret_cast<FlyingFn>(test)(creature) == 0;
				}
				bool SlideCreature(std::uint16_t tag, std::int32_t x, std::int32_t y) override { return CreatureSlide::Add(LivingCreature(tag), x, y); }
				bool BurnCreature(std::uint16_t tag, std::uint8_t byPlayer, std::uint16_t turns, std::uint16_t damageEachTurn) override {
					auto* creature = LivingCreature(tag);
					const auto* player = PlayerByNumber(byPlayer);
					if (creature == nullptr || player == nullptr || turns == 0) return false;
					const auto store = [creature](std::uintptr_t at, std::uint16_t value) { std::memcpy(creature + at, &value, sizeof(value)); };
					const auto ownerTag = Load<std::uint16_t>(player + ThingTag);
					if (Load<std::uint16_t>(creature + Game::Offset::CreatureFireTurns) < turns) {
						store(Game::Offset::CreatureFireTurns, turns);
						store(Game::Offset::CreatureFirePlayer, ownerTag);
					}
					// The game's fire is only flames and a sound; its poison does the damage, counted down the same way and saved.
					const auto left = static_cast<std::uint32_t>(Load<std::uint16_t>(creature + Game::Offset::CreaturePoisonTurns)) * Load<std::uint16_t>(creature + Game::Offset::CreaturePoisonDamage);
					if (damageEachTurn != 0 && left < static_cast<std::uint32_t>(turns) * damageEachTurn) {
						store(Game::Offset::CreaturePoisonTurns, turns);
						store(Game::Offset::CreaturePoisonDamage, damageEachTurn);
						store(Game::Offset::CreaturePoisonPlayer, ownerTag);
					}
					return true;
				}
				bool AddEffect(std::uint16_t effect, std::uint8_t owner, std::int32_t x, std::int32_t y, std::int32_t z) override {
					auto* world = World();
					const auto* player = PlayerByNumber(owner);
					if (player == nullptr || x < 0 || y < 0 || static_cast<std::uint32_t>(x) >> 12 >= GetMapWidth() || static_cast<std::uint32_t>(y) >> 12 >= GetMapHeight()) return false;
					using EffectFn = std::int32_t(__fastcall*)(std::uint8_t* world, void* unused, std::uint32_t effect, std::uint32_t ownerTag, const std::int32_t* position,
						const std::uint16_t* angle, std::uint8_t** made);
					// Positions are from below the floor, which is one tile up.
					const std::int32_t position[3] = { x, y, 4096 + z };
					const std::uint16_t angle = 0;
					std::uint8_t* made = nullptr;
					return WorldMethod<EffectFn>(world, Game::Offset::WorldMakeEffect)(world, nullptr, effect, Load<std::uint16_t>(player + ThingTag), position, &angle, &made) != 0;
				}
				bool IsComputerPlayer(std::uint8_t number) const override {
					const auto* player = PlayerByNumber(number);
					return player != nullptr && player[Game::Offset::PlayerAiActive] != 0;
				}
				std::int32_t GetGold(std::uint8_t number) const override {
					const auto* player = PlayerByNumber(number);
					return player != nullptr ? Load<std::int32_t>(player + Game::Offset::PlayerGold) : 0;
				}
				std::uint32_t CountRooms(std::uint8_t number, std::uint8_t roomType) const override {
					auto* player = PlayerByNumber(number);
					const auto count = Game::Resolve(Game::Address::PlayerRoomCount);
					// mov ecx, [edx * 4 + thing table], past the first 8 bytes, which RoomRegistry's hook takes
					static const bool usable = Memory::Matches(count + 8, { 0x8B, 0x0C, 0x95 });
					using CountFn = std::uint32_t(__fastcall*)(std::uint8_t* player, void* unused, std::uint32_t type);
					return usable && player != nullptr ? reinterpret_cast<CountFn>(count)(player, nullptr, roomType) : 0;
				}
				bool PlaceTrap(std::uint8_t number, std::uint8_t type, std::uint32_t tileX, std::uint32_t tileY) override {
					if (tileX >= GetMapWidth() || tileY >= GetMapHeight()) return false;
					return TrapRegistry::Place(PlayerByNumber(number), type, static_cast<std::int32_t>(tileX), static_cast<std::int32_t>(tileY));
				}
			private:
				static void FillThing(const std::uint8_t* thing, std::uint8_t type, ModThing& out) {
					out.tag = Load<std::uint16_t>(thing + ThingTag);
					out.type = type;
					out.owner = PlayerNumberOfTag(Load<std::uint16_t>(thing + Game::Offset::ThingOwnerTag));
					out.x = Load<std::int32_t>(thing + Game::Offset::ThingX);
					out.y = Load<std::int32_t>(thing + Game::Offset::ThingY);
				}
				static void CallSlot(std::uint8_t* thing, std::uintptr_t slot) {
					using SlotFn = void(__fastcall*)(std::uint8_t* thing);
					reinterpret_cast<SlotFn>(Memory::Read<std::uintptr_t>(Load<std::uintptr_t>(thing) + slot))(thing);
				}
		};
		GameData gameData;

		class ModApiImpl;
		struct Callback {
			ModApiImpl* owner = nullptr;
			ModEventFn function = nullptr;
			void* context = nullptr;
		};
		std::vector<Callback> levelStartCallbacks;
		std::vector<Callback> gameTurnCallbacks;

		class ModLog final : public IModLog {
			public:
				std::string prefix;
				void Trace(const char* message) override { Logger::Trace(prefix + Text(message)); }
				void Debug(const char* message) override { Logger::Debug(prefix + Text(message)); }
				void Info(const char* message) override { Logger::Info(prefix + Text(message)); }
				void Warning(const char* message) override { Logger::Warning(prefix + Text(message)); }
				void Error(const char* message) override { Logger::ErrorAndContinue(prefix + Text(message)); }
			private:
				static std::string Text(const char* message) { return message != nullptr ? message : ""; }
		};

		class ModHooks final : public IModHooks {
			public:
				std::string modName;
				std::vector<std::uintptr_t> targets;
				std::uintptr_t FindPattern(const char* pattern) override {
					if (pattern == nullptr) return 0;
					const auto found = PatternScanner::FindUnique(pattern);
					if (found == 0) Logger::Debug("Mod API: " + modName + "'s pattern \"" + pattern + "\" matches no single place in the game.");
					return found;
				}
				bool Hook(std::uintptr_t target, void* detour, void** original) override {
					const auto base = Memory::GetModuleBase();
					if (target < base || target >= base + Memory::GetModuleSize()) {
						Logger::Warning("Mod API: " + modName + " asked to hook a place outside the game's exe; only the game's own code can be hooked.");
						return false;
					}
					const auto where = " at game offset 0x" + Hex(target - base);
					if (!HookManager::CreateHook(target, detour, original)) {
						Logger::Warning("Mod API: " + modName + " could not hook" + where + " (already hooked by KeeperForge2 or a mod, or not code that can be hooked).");
						return false;
					}
					if (!HookManager::EnableHook(target)) {
						HookManager::RemoveHook(target);
						Logger::Warning("Mod API: " + modName + " could not turn on its hook" + where + ".");
						return false;
					}
					targets.push_back(target);
					Logger::Debug("Mod API: " + modName + " hooked" + where + ".");
					return true;
				}
				bool Unhook(std::uintptr_t target) override {
					const auto place = std::ranges::find(targets, target);
					if (place == targets.end()) return false;
					targets.erase(place);
					return HookManager::RemoveHook(target);
				}
				void UnhookAll() {
					for (auto it = targets.rbegin(); it != targets.rend(); ++it) {
						if (!HookManager::RemoveHook(*it)) Logger::Warning("Mod API: could not take back " + modName + "'s hook at game offset 0x" + Hex(*it - Memory::GetModuleBase()) + ".");
					}
					targets.clear();
				}
			private:
				static std::string Hex(std::uintptr_t value) {
					constexpr const char* Digits = "0123456789ABCDEF";
					std::string text;
					do {
						text.insert(text.begin(), Digits[value & 15]);
						value >>= 4;
					} while (value != 0);
					return text;
				}
		};

		// ---- Walls that mods do not let anyone reinforce.
		struct ReinforceCheck {
			ModApiImpl* owner = nullptr;
			ModReinforceFn allowed = nullptr;
			void* context = nullptr;
		};
		std::vector<ReinforceCheck> reinforceChecks;
		using TileTestFn = std::int32_t(__fastcall*)(const std::uint8_t* tile, void* unused, std::uint32_t playerTag);
		TileTestFn originalWantsReinforcing = nullptr;
		TileTestFn originalCanBeReinforced = nullptr;
		bool MayReinforce(const std::uint8_t* tile) {
			constexpr std::size_t TileBytes = 16;
			const auto width = Memory::Read<std::uint32_t>(Game::Resolve(Game::Address::MapTilesWidth));
			const auto tiles = Memory::Read<const std::uint8_t*>(Game::Resolve(Game::Address::MapTiles));
			if (width == 0 || tiles == nullptr || tile < tiles) return true;
			const auto place = static_cast<std::uint32_t>(static_cast<std::size_t>(tile - tiles) / TileBytes);
			return std::ranges::all_of(reinforceChecks, [&](const auto& check) { return check.allowed(place % width, place / width, check.context); });
		}
		std::int32_t __fastcall WantsReinforcingDetour(const std::uint8_t* tile, void* unused, std::uint32_t playerTag) {
			const auto wants = originalWantsReinforcing(tile, unused, playerTag);
			return wants != 0 && !MayReinforce(tile) ? 0 : wants;
		}
		std::int32_t __fastcall CanBeReinforcedDetour(const std::uint8_t* tile, void* unused, std::uint32_t playerTag) {
			const auto can = originalCanBeReinforced(tile, unused, playerTag);
			return can != 0 && !MayReinforce(tile) ? 0 : can;
		}
		// Both or neither: with one alone Imps would walk to walls they then may not touch.
		void HookReinforcing() {
			static bool tried = false;
			if (tried) return;
			tried = true;
			const auto wants = Game::Resolve(Game::Address::TileWantsReinforcing);
			const auto can = Game::Resolve(Game::Address::TileCanBeReinforced);
			const bool hooked = Memory::Matches(wants, { 0x33, 0xC0, 0x56, 0x8A, 0x41, 0x0A, 0x66, 0x8B, 0x71, 0x08, 0x57, 0x8B, 0x7C, 0x24, 0x0C })
				&& Memory::Matches(can, { 0x33, 0xC0, 0x8A, 0x41, 0x0A, 0x8B, 0x04, 0x85 })
				&& HookManager::CreateHook(wants, reinterpret_cast<void*>(&WantsReinforcingDetour), reinterpret_cast<void**>(&originalWantsReinforcing))
				&& HookManager::CreateHook(can, reinterpret_cast<void*>(&CanBeReinforcedDetour), reinterpret_cast<void**>(&originalCanBeReinforced))
				&& HookManager::EnableHook(wants) && HookManager::EnableHook(can);
			if (hooked) return;
			HookManager::RemoveHook(wants);
			HookManager::RemoveHook(can);
			Logger::Warning("Mod API: unexpected game code; mods cannot keep walls from being reinforced.");
		}

		class ModEvents final : public IModEvents {
			public:
				ModApiImpl* owner = nullptr;
				std::string modName;
				void OnTileText(ModTileTextFn callback, void* context) override { TileTexts::Add(owner, modName.c_str(), callback, context); }
				void OnLevelStart(ModEventFn callback, void* context) override {
					if (callback != nullptr) levelStartCallbacks.push_back({ owner, callback, context });
				}
				void OnGameTurn(ModEventFn callback, void* context) override {
					if (callback != nullptr) gameTurnCallbacks.push_back({ owner, callback, context });
				}
				void OnReinforce(ModReinforceFn allowed, void* context) override {
					if (allowed == nullptr) return;
					HookReinforcing();
					reinforceChecks.push_back({ owner, allowed, context });
				}
		};

		class ModTexturesApi final : public IModTextures {
			public:
				const void* owner = nullptr;
				std::string modName;
				bool OnTexture(const char* pattern, ModTextureFn callback, void* context) override {
					return ModTextures::Add(owner, modName.c_str(), pattern, callback, context);
				}
				bool ReplacePicture(const char* picture, const char* texture) override { return ModPictures::Add(owner, modName.c_str(), picture, texture); }
		};

		class ModMeshesApi final : public IModMeshes {
			public:
				const void* owner = nullptr;
				std::string modName;
				bool OnMesh(const char* pattern, ModMeshFn callback, void* context) override {
					return ModMeshes::Add(owner, modName.c_str(), pattern, callback, context);
				}
				const IModMesh* Find(const char* name) override { return ModMeshes::Find(name); }
				bool OnTile(const char* tileMesh, ModTileFn callback, void* context) override {
					return ModMeshes::AddTile(owner, modName.c_str(), tileMesh, callback, context, false);
				}
				bool ReplaceTile(const char* tileMesh, ModTileFn callback, void* context) override {
					return ModMeshes::AddTile(owner, modName.c_str(), tileMesh, callback, context, true);
				}
		};

		// ---- Mods' shared settings. The host's travel as our own do (SessionOptions, docs/game/session-options.md), in the
		// lobby's creature list: the last free byte of row 8 and each row after it, one a setting in the order the mods shared
		// them (the same on every machine with the same mods). It holds the value + 1, as 0 is a byte never written.
		constexpr std::size_t FirstSettingRow = 8;
		constexpr std::size_t SettingByte = Game::CreatureListFreeByte + 2;
		constexpr std::uint8_t MostSettingValue = 254;
		struct SharedSetting {
			std::string name;
			std::uint8_t local = 0;
			std::uint8_t fallback = 0;
			// The host's, + 1; 0 when it did not arrive.
			std::uint8_t host = 0;
		};
		std::vector<SharedSetting> sharedSettings;
		bool noRoomLogged = false;
		// A setting's byte, or null when the list is too short for it.
		std::uint8_t* SettingCell(const std::uint8_t* frontEnd, std::size_t setting) {
			const auto rows = Load<std::uint32_t>(frontEnd + Game::Offset::LobbyCreatureCount);
			auto* list = Load<std::uint8_t*>(frontEnd + Game::Offset::LobbyCreatureList);
			const auto row = FirstSettingRow + setting;
			return list != nullptr && row < rows ? list + row * Game::CreatureListEntrySize + SettingByte : nullptr;
		}
		void WriteSettings(std::uint8_t* frontEnd) {
			for (std::size_t i = 0; i < sharedSettings.size(); ++i) {
				if (auto* cell = SettingCell(frontEnd, i)) *cell = static_cast<std::uint8_t>(sharedSettings[i].local + 1);
				else if (!noRoomLogged) {
					noRoomLogged = true;
					Logger::Warning("Mod API: the lobby has no room for " + sharedSettings[i].name + " and the mod settings after it; in multiplayer everyone uses their defaults.");
				}
			}
		}
		void ReadSettings(const std::uint8_t* frontEnd) {
			for (std::size_t i = 0; i < sharedSettings.size(); ++i) {
				const auto* cell = SettingCell(frontEnd, i);
				sharedSettings[i].host = cell != nullptr ? *cell : std::uint8_t{ 0 };
			}
		}
		bool IsMultiplayer() { return gameData.GetPlayMode() == Game::PlayModeMultiplayer; }
		bool HostValueKnown(const SharedSetting& setting) { return SessionOptions::UsesSessionValues() && setting.host != 0; }
		std::uint8_t ValueInUse(const SharedSetting& setting) {
			if (!IsMultiplayer()) return setting.local;
			return HostValueKnown(setting) ? static_cast<std::uint8_t>(setting.host - 1) : setting.fallback;
		}
		void LogSettings() {
			for (const auto& setting : sharedSettings) {
				Logger::Info("Mod API: " + setting.name + " is " + std::to_string(ValueInUse(setting))
					+ (!IsMultiplayer() ? "." : HostValueKnown(setting) ? " (the host's)." : " (the default; the host's was not received)."));
			}
		}
		class ModSessionApi final : public IModSession {
			public:
				std::string modName;
				std::size_t ShareSetting(const char* name, std::uint8_t value, std::uint8_t fallback) override {
					sharedSettings.push_back({ modName + "'s " + (name != nullptr ? name : "setting"), (std::min)(value, MostSettingValue), (std::min)(fallback, MostSettingValue) });
					return sharedSettings.size() - 1;
				}
				std::uint8_t GetSetting(std::size_t number) const override {
					return number < sharedSettings.size() ? ValueInUse(sharedSettings[number]) : std::uint8_t{ 0 };
				}
		};

		class ModApiImpl final : public IModApi {
			public:
				std::string modName;
				ModLog log;
				ModHooks hooks;
				ModEvents events;
				ModTexturesApi textures;
				ModMeshesApi meshes;
				ModSessionApi session;
				explicit ModApiImpl(const std::string& name) : modName(name) {
					log.prefix = name + ": ";
					hooks.modName = name;
					events.owner = this;
					events.modName = name;
					textures.owner = this;
					textures.modName = name;
					meshes.owner = this;
					meshes.modName = name;
					session.modName = name;
				}
				IModLog& Log() override { return log; }
				IModHooks& Hooks() override { return hooks; }
				IModEvents& Events() override { return events; }
				IModGame& Game() override { return gameData; }
				const char* GetVersion() const override { return KEEPERFORGE2_VERSION; }
				IModTextures& Textures() override { return textures; }
				IModMeshes& Meshes() override { return meshes; }
				IModSession& Session() override { return session; }
		};
		std::vector<std::unique_ptr<ModApiImpl>> apis;

		// A mod's callback; what it throws is logged and the game goes on.
		void Run(const Callback& callback, const char* what) {
			try {
				callback.function(callback.context);
			}
			catch (const std::exception& error) {
				Logger::ErrorAndContinue("Mod API: " + callback.owner->modName + "'s " + what + " callback failed: " + error.what());
			}
			catch (...) {
				Logger::ErrorAndContinue("Mod API: " + callback.owner->modName + "'s " + what + " callback failed.");
			}
		}
		void OnLevelStart() {
			StartRandom();
			CreatureSlide::Forget();
			LogSettings();
			// A copy: a callback may register another.
			const auto callbacks = levelStartCallbacks;
			for (const auto& callback : callbacks) Run(callback, "level start");
		}
	}

	void ModApiHost::Install() {
		SessionOptions::OnLevelStart(&OnLevelStart);
		SessionOptions::OnLobbyWrite(&WriteSettings);
		SessionOptions::OnLobbyRead(&ReadSettings);
	}

	IModApi& ModApiHost::Create(const std::string& modName) {
		apis.push_back(std::make_unique<ModApiImpl>(modName));
		return *apis.back();
	}

	void ModApiHost::Release(IModApi& api) {
		const auto place = std::ranges::find_if(apis, [&api](const auto& kept) { return kept.get() == &api; });
		if (place == apis.end()) return;
		auto* impl = place->get();
		impl->hooks.UnhookAll();
		ModTextures::Remove(impl);
		ModMeshes::Remove(impl);
		TileTexts::Remove(impl);
		ModPictures::Remove(impl);
		std::erase_if(levelStartCallbacks, [impl](const Callback& callback) { return callback.owner == impl; });
		std::erase_if(reinforceChecks, [impl](const ReinforceCheck& check) { return check.owner == impl; });
		std::erase_if(gameTurnCallbacks, [impl](const Callback& callback) { return callback.owner == impl; });
		apis.erase(place);
	}

	void ModApiHost::BeforeGameTurn() {
		StartRandom();
		CreatureSpells::BeforeGameTurn();
		if (gameTurnCallbacks.empty()) return;
		const auto callbacks = gameTurnCallbacks;
		CreatureSlide::BeforeCallbacks();
		for (const auto& callback : callbacks) Run(callback, "game turn");
		CreatureSlide::AfterCallbacks();
	}
}
