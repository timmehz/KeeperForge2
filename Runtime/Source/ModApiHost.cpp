#include "ModApiHost.h"
#include "ComputerKeepers.h"
#include "CreatureFlight.h"
#include "CreatureRegistry.h"
#include "CreatureSlide.h"
#include "CreatureSpells.h"
#include "CreatureTransform.h"
#include "GameAddresses.h"
#include "HookManager.h"
#include "Logger.h"
#include "Memory.h"
#include "ModMeshes.h"
#include "ModPictures.h"
#include "ModTextures.h"
#include "Notices.h"
#include "PatternScanner.h"
#include "SessionOptions.h"
#include "TexturePrepass.h"
#include "TileTexts.h"
#include "TrapRegistry.h"
#include <algorithm>
#include <cstring>
#include <exception>
#include <filesystem>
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
					if (world == nullptr || player == nullptr || x < 0 || y < 0 || static_cast<std::uint32_t>(x) >> 12 >= GetMapWidth() || static_cast<std::uint32_t>(y) >> 12 >= GetMapHeight()) return false;
					using EffectFn = std::int32_t(__fastcall*)(std::uint8_t* world, void* unused, std::uint32_t effect, std::uint32_t ownerTag, const std::int32_t* position,
						const std::uint16_t* angle, std::uint8_t** made);
					// Positions are from below the floor, which is one tile up.
					const std::int32_t position[3] = { x, y, 4096 + z };
					const std::uint16_t angle = 0;
					// An id with no effect record (one from a modded Effects.kwd, say) would crash the game's maker: refused.
					const auto* engine = Load<const std::uint8_t*>(world + Game::Offset::WorldEngine);
					auto* bridge = engine != nullptr ? Load<std::uint8_t*>(engine + Game::Offset::EngineBridge) : nullptr;
					if (bridge == nullptr) return false;
					using EffectDataFn = const std::uint8_t*(__fastcall*)(std::uint8_t* bridge, void* unused, std::uint32_t effect);
					if (WorldMethod<EffectDataFn>(bridge, Game::Offset::BridgeEffectData)(bridge, nullptr, effect) == nullptr) {
						static std::uint16_t warned = 0;
						if (warned != effect) {
							warned = effect;
							Logger::Warning("Mod API: AddEffect: there is no effect " + std::to_string(effect) + " (not in Effects.kwd or added by a mod); none made.");
						}
						return false;
					}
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
				bool WalkCreatureTo(std::uint16_t tag, std::int32_t x, std::int32_t y) override {
					auto* creature = LivingCreature(tag);
					if (creature == nullptr || Load<std::int32_t>(creature + Game::Offset::ThingPlaced) == Game::Offset::ThingPlacedNowhere) return false;
					if (x < 0 || y < 0 || static_cast<std::uint32_t>(x >> 12) >= GetMapWidth() || static_cast<std::uint32_t>(y >> 12) >= GetMapHeight()) return false;
					// A possessed creature goes where its keeper steers it.
					for (const auto* player = FirstPlayer(World()); player != nullptr; player = NextPlayer(player)) {
						if (Load<std::uint16_t>(player + Game::Offset::PlayerPossessed) == tag) return false;
					}
					const auto walk = Game::Resolve(Game::Address::StateBlockWalkTo);
					// push ebx; push ebp; mov ebp, [esp + 0xC]; push esi; push edi; mov edi, ecx; push ebp (as PossessionActions checks it)
					static const bool usable = Memory::Matches(walk, { 0x53, 0x55, 0x8B, 0x6C, 0x24, 0x0C, 0x56, 0x57, 0x8B, 0xF9, 0x55 });
					if (!usable) return false;
					// Idle on arrival, and the walking rules most of the game's own walks use (as PossessionActions).
					constexpr std::int32_t StateIdle = 1;
					constexpr std::uint32_t WalkFlags = 0x80;
					std::int32_t position[3] = { x, y, 0 };
					using WalkFn = std::int32_t(__fastcall*)(std::uint8_t* block, void* unused, std::int32_t* position, std::int32_t arrival, std::uint32_t flags);
					if (reinterpret_cast<WalkFn>(walk)(creature + Game::Offset::CreatureStateBlock, nullptr, position, StateIdle, WalkFlags) == 0) return false;
					// A held creature is let go to walk; one with no way there stays held.
					CreatureSlide::Release(tag);
					return true;
				}
				bool HoldCreature(std::uint16_t tag) override {
					auto* creature = LivingCreature(tag);
					if (creature == nullptr || Load<std::int32_t>(creature + Game::Offset::ThingPlaced) == Game::Offset::ThingPlacedNowhere) return false;
					return CreatureSlide::Hold(creature);
				}
				void ReleaseCreature(std::uint16_t tag) override { CreatureSlide::Release(tag); }
				bool IsCreatureHeld(std::uint16_t tag) const override { return CreatureSlide::IsHeld(tag); }
				bool StopComputerPlayer(std::uint8_t number) override {
					// As the co-op campaign stops the computer player of a keeper a person plays (CoopCampaign.cpp).
					auto* player = PlayerByNumber(number);
					if (player == nullptr) return false;
					player[Game::Offset::PlayerAiActive] = 0;
					return true;
				}
				std::uint16_t AddCreature(std::uint8_t type, std::uint8_t owner, std::int32_t x, std::int32_t y) override {
					auto* world = World();
					if (world == nullptr || type == 0 || x < 0 || y < 0) return 0;
					if (static_cast<std::uint32_t>(x >> 12) >= GetMapWidth() || static_cast<std::uint32_t>(y >> 12) >= GetMapHeight()) return 0;
					// The game reads the type's data from its creature list, so only types the list has.
					constexpr std::size_t StockTypeCount = 31;
					const auto typeCount = CreatureRegistry::SharedTypeCount();
					if (type > (typeCount != 0 ? typeCount : StockTypeCount)) return 0;
					const auto* player = PlayerByNumber(owner);
					if (player == nullptr) return 0;
					// As the "Receive Imps" special makes its workers (0x4A4ADA): the world's creature list, the type, the owner's
					// tag, a position on the floor and the creature out. Fails when the world has its most creatures (448).
					// GoodPlayer hooks it (a jump at its start), so either its own first bytes or our hook's jump.
					const auto create = Game::Resolve(Game::Address::CreateCreature);
					// mov eax, [esp + 0x10]; mov edx, [esp + 0xC]; push eax
					static const bool usable = Memory::Matches(create, { 0x8B, 0x44, 0x24, 0x10, 0x8B, 0x54, 0x24, 0x0C, 0x50 })
						|| Memory::Read<std::uint8_t>(create) == 0xE9;
					if (!usable) return 0;
					std::int32_t position[3] = { x, y, 0 };
					std::uint8_t* creature = nullptr;
					using CreateFn = std::int32_t(__fastcall*)(std::uint8_t* creatures, void* unused, std::uint32_t type, std::uint32_t owner, std::int32_t* position, std::uint8_t** out);
					if (reinterpret_cast<CreateFn>(create)(world + Game::Offset::WorldCreatures, nullptr, type, Load<std::uint16_t>(player + ThingTag), position, &creature) == 0
						|| creature == nullptr) return 0;
					return Load<std::uint16_t>(creature + ThingTag);
				}
				bool RemoveCreature(std::uint16_t tag) override {
					auto* creature = LivingCreature(tag);
					if (creature == nullptr) return false;
					for (const auto* player = FirstPlayer(World()); player != nullptr; player = NextPlayer(player)) {
						if (Load<std::uint16_t>(player + Game::Offset::PlayerPossessed) == tag) return false;
					}
					const auto remove = Game::Resolve(Game::Address::CreatureRemove);
					// mov eax, [esp + 4]; push esi (as the level editor checks it)
					static const bool usable = Memory::Matches(remove, { 0x8B, 0x44, 0x24, 0x04, 0x56 });
					if (!usable) return false;
					CreatureSlide::Release(tag);
					// As the level editor deletes one: no death (no body, sound, effect, counts or score), then the game's removal.
					constexpr std::uint32_t LeavesNothing = 0x40;
					constexpr std::uint32_t DeathEffects = 0x20 | 0x80;
					const auto flags = (Load<std::uint32_t>(creature + Game::Offset::CreatureFlags) | LeavesNothing) & ~DeathEffects;
					std::memcpy(creature + Game::Offset::CreatureFlags, &flags, sizeof(flags));
					using RemoveFn = void(__fastcall*)(std::uint8_t* creatures, void* unused, std::uint32_t tag);
					reinterpret_cast<RemoveFn>(remove)(World() + Game::Offset::WorldCreatures, nullptr, tag);
					return true;
				}
				bool SetAvailable(ModAvailable what, std::uint8_t number, std::uint8_t type, bool available) override {
					auto* player = PlayerByNumber(number);
					if (player == nullptr || type == 0) return false;
					// The game's setters (as the world's set-up gives the lobby's lists): each starts "mov reg, [ecx + count]; push ebx;
					// mov ebx, [esp + 8]". A type the player's list does not have is left alone by the game.
					std::uintptr_t setter = 0;
					std::uint8_t count = 0;
					switch (what) {
						case ModAvailable::Room: setter = Game::Address::SetPlayerRoomState; count = 0x56; break;
						case ModAvailable::Trap: setter = Game::Address::SetPlayerTrapState; count = 0x5E; break;
						case ModAvailable::Door: setter = Game::Address::SetPlayerDoorState; count = 0x66; break;
						case ModAvailable::Spell: setter = Game::Address::SetPlayerSpellState; count = 0x6E; break;
						default: return false;
					}
					const auto address = Game::Resolve(setter);
					const auto first = Memory::Read<std::uint8_t>(address);
					if ((first != 0x8B) || Memory::Read<std::uint8_t>(address + 2) != count || !Memory::Matches(address + 3, { 0x53, 0x8B, 0x5C, 0x24, 0x08 })) return false;
					constexpr std::uint32_t NotAvailable = 1;
					constexpr std::uint32_t Available = 3;
					using SetFn = void(__fastcall*)(std::uint8_t* player, void* unused, std::uint32_t type, std::uint32_t state);
					reinterpret_cast<SetFn>(address)(player, nullptr, type, available ? Available : NotAvailable);
					return true;
				}
				bool SetAllied(std::uint8_t number, std::uint8_t otherNumber, bool allied) override {
					auto* player = PlayerByNumber(number);
					auto* other = PlayerByNumber(otherNumber);
					constexpr std::uint8_t MostPlayers = 8;
					if (player == nullptr || other == nullptr || player == other || number > MostPlayers || otherNumber > MostPlayers) return false;
					player[Game::Offset::PlayerAllies + otherNumber] = allied ? 1 : 0;
					other[Game::Offset::PlayerAllies + number] = allied ? 1 : 0;
					return true;
				}
				bool SetTile(std::uint32_t x, std::uint32_t y, std::uint8_t terrain, std::uint8_t number) override {
					auto* world = World();
					const auto* player = PlayerByNumber(number);
					if (world == nullptr || player == nullptr || terrain == 0 || x >= GetMapWidth() || y >= GetMapHeight()) return false;
					auto* tile = WorldMethod<TileAtFn>(world, Game::Offset::WorldTileAt)(world, nullptr, static_cast<std::int32_t>(x), static_cast<std::int32_t>(y));
					if (tile == nullptr) return false;
					using TerrainDataFn = const std::uint8_t*(__fastcall*)(std::uint8_t* world, void* unused, std::int32_t terrain);
					const auto* data = WorldMethod<TerrainDataFn>(world, Game::Offset::WorldTerrainData)(world, nullptr, terrain);
					if (data == nullptr || (data[Game::Offset::TerrainFlags] & Game::TerrainIsRoomFlag) != 0) return false;
					// A room's tile is taken out of its room first, as the level editor does (LevelEditor.cpp PaintTile): the rooms'
					// before and after, the owner's own removal between, with the sale price set to nothing so nobody is paid for it.
					if (Thing(static_cast<std::uint16_t>(Load<std::uint16_t>(tile + Game::Offset::TileRoom) & Game::TagMask)) != nullptr) {
						const auto before = Game::Resolve(Game::Address::RoomsBeforeRemoveTile);
						const auto after = Game::Resolve(Game::Address::RoomsAfterRemoveTile);
						const auto removeOwn = Game::Resolve(Game::Address::PlayerRemoveRoomTile);
						// push ecx; mov eax, [esp + 0xC] / mov eax, fs:[0]; push -1; push 0x64CF40 / sub esp, 0xC; push ebx; mov ebx, [esp + 0x14]
						static const bool roomsUsable = Memory::Matches(before, { 0x51, 0x8B, 0x44, 0x24, 0x0C })
							&& Memory::Matches(after, { 0x64, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x6A, 0xFF, 0x68, 0x40, 0xCF, 0x64, 0x00 })
							&& Memory::Matches(removeOwn, { 0x83, 0xEC, 0x0C, 0x53, 0x8B, 0x5C, 0x24, 0x14 });
						if (!roomsUsable) return false;
						using RoomsTileFn = void(__fastcall*)(std::uint8_t* rooms, void* unused, std::int32_t x, std::int32_t y, std::int32_t x2, std::int32_t y2);
						using PlayerRemoveFn = void(__fastcall*)(std::uint8_t* player, void* unused, std::int32_t x, std::int32_t y, std::int32_t zero);
						auto* percent = reinterpret_cast<std::uint8_t*>(Game::Resolve(Game::Address::SellPercent));
						const auto kept = *percent;
						*percent = 0;
						const auto tx = static_cast<std::int32_t>(x), ty = static_cast<std::int32_t>(y);
						auto* rooms = world + Game::Offset::WorldRooms;
						auto* roomOwner = Thing(static_cast<std::uint16_t>(Load<std::uint16_t>(tile + Game::Offset::TileOwner) & Game::TagMask));
						reinterpret_cast<RoomsTileFn>(before)(rooms, nullptr, tx, ty, tx, ty);
						if (roomOwner != nullptr) reinterpret_cast<PlayerRemoveFn>(removeOwn)(roomOwner, nullptr, tx, ty, 0);
						reinterpret_cast<RoomsTileFn>(after)(rooms, nullptr, tx, ty, tx, ty);
						*percent = kept;
					}
					// As the level editor paints a tile (LevelEditor.cpp PaintTile): the map's own setter, then the game's refresh of the
					// rooms beside it, as after digging. The setter starts with its exception frame: mov eax, fs:[0]; push -1; push 0x64ACE8.
					const auto set = Game::Resolve(Game::Address::MapSetTile);
					static const bool usable = Memory::Matches(set, { 0x64, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x6A, 0xFF, 0x68, 0xE8, 0xAC, 0x64, 0x00 });
					if (!usable) return false;
					using SetTileFn = void(__fastcall*)(std::uint8_t* map, void* unused, std::int32_t x, std::int32_t y, std::int32_t terrain, std::int32_t ownerTag, std::int32_t first, std::int32_t second);
					reinterpret_cast<SetTileFn>(set)(world + Game::Offset::WorldMap, nullptr, static_cast<std::int32_t>(x), static_cast<std::int32_t>(y), terrain,
						Load<std::uint16_t>(player + ThingTag), 1, 1);
					const auto refresh = Game::Resolve(Game::Address::RoomsRefreshAround);
					// push ebx, ebp, esi, edi; mov ebx, ecx; mov ebp, 0x6BC354 (as the level editor checks it)
					static const bool refreshUsable = Memory::Matches(refresh, { 0x53, 0x55, 0x56, 0x57, 0x8B, 0xD9, 0xBD, 0x54, 0xC3, 0x6B, 0x00 });
					using RefreshFn = void(__fastcall*)(std::uint8_t* rooms, void* unused, std::int32_t x, std::int32_t y);
					if (refreshUsable) reinterpret_cast<RefreshFn>(refresh)(world + Game::Offset::WorldRooms, nullptr, static_cast<std::int32_t>(x), static_cast<std::int32_t>(y));
					return true;
				}
				bool CalmCreature(std::uint16_t tag) override {
					auto* creature = LivingCreature(tag);
					if (creature == nullptr) return false;
					const std::int32_t none = 0;
					for (std::size_t i = 0; i < Game::Offset::CreatureAngerCount; ++i) std::memcpy(creature + Game::Offset::CreatureAnger + i * sizeof(none), &none, sizeof(none));
					std::memcpy(creature + Game::Offset::CreatureMood, &none, sizeof(none));
					return true;
				}
				bool IsTileOpen(std::uint32_t x, std::uint32_t y) const override { return OpenTile(x, y) != nullptr; }
				// The tile, if a creature could stand on it: not solid, water or lava, and no door on it.
				std::uint8_t* OpenTile(std::uint32_t x, std::uint32_t y) const {
					auto* world = World();
					if (world == nullptr || x >= GetMapWidth() || y >= GetMapHeight()) return nullptr;
					auto* tile = WorldMethod<TileAtFn>(world, Game::Offset::WorldTileAt)(world, nullptr, static_cast<std::int32_t>(x), static_cast<std::int32_t>(y));
					if (tile == nullptr) return nullptr;
					using TerrainDataFn = const std::uint8_t*(__fastcall*)(std::uint8_t* world, void* unused, std::int32_t terrain);
					const auto* data = WorldMethod<TerrainDataFn>(world, Game::Offset::WorldTerrainData)(world, nullptr, tile[Game::Offset::TileTerrain]);
					// Terrain flags (+ 0x17B): 1 solid, 0x80 water, 0x100 lava (docs/game/level-editor.md).
					constexpr std::uint32_t Closed = 0x1 | 0x80 | 0x100;
					if (data == nullptr || (Load<std::uint32_t>(data + Game::Offset::TerrainFlags) & Closed) != 0) return nullptr;
					// A door's tile: doors are things standing on it (the editor finds them the same way).
					const auto doorVtable = Game::Resolve(Game::Address::DoorVtable);
					const auto* inUse = reinterpret_cast<const std::uint8_t*>(Game::Resolve(Game::Address::ThingInUse));
					for (std::uint32_t tag = 1; tag <= Game::TagMask; ++tag) {
						if (inUse[tag] == 0) continue;
						const auto* thing = Thing(static_cast<std::uint16_t>(tag));
						if (thing == nullptr || Load<std::uintptr_t>(thing) != doorVtable) continue;
						if (static_cast<std::uint32_t>(Load<std::int32_t>(thing + Game::Offset::ThingX) >> 12) == x
							&& static_cast<std::uint32_t>(Load<std::int32_t>(thing + Game::Offset::ThingY) >> 12) == y) return nullptr;
					}
					return tile;
				}
				bool TeleportCreature(std::uint16_t tag, std::int32_t x, std::int32_t y, bool newPath) override {
					auto* creature = LivingCreature(tag);
					if (creature == nullptr || Load<std::int32_t>(creature + Game::Offset::ThingPlaced) == Game::Offset::ThingPlacedNowhere || x < 0 || y < 0) return false;
					for (const auto* player = FirstPlayer(World()); player != nullptr; player = NextPlayer(player)) {
						if (Load<std::uint16_t>(player + Game::Offset::PlayerPossessed) == tag) return false;
					}
					auto* tile = OpenTile(static_cast<std::uint32_t>(x) >> 12, static_cast<std::uint32_t>(y) >> 12);
					if (tile == nullptr) return false;
					const auto set = Game::Resolve(Game::Address::ThingSetPosition);
					const auto floor = Game::Resolve(Game::Address::TileFloorHeight);
					const auto path = Game::Resolve(Game::Address::CreatureNewPath);
					// mov eax, [esp + 4]; push eax; call 0x4B5020 / mov edx, [ecx + 0x3E6]; push ecx (the new path)
					static const bool usable = Memory::Matches(set, { 0x8B, 0x44, 0x24, 0x04, 0x50, 0xE8 })
						&& Memory::Matches(path, { 0x8B, 0x91, 0xE6, 0x03, 0x00, 0x00, 0x51 });
					if (!usable) return false;
					// As Scorpio's vampire jumps: on the tile's floor, moved by the game's own setter (which relinks it to its tile),
					// its speed stopped, then a new way worked out.
					std::int32_t position[3] = { x, y, 0 };
					using FloorFn = std::int32_t(__fastcall*)(std::uint8_t* tile, void* unused, std::int32_t* position);
					position[2] = static_cast<std::int16_t>(reinterpret_cast<FloorFn>(floor)(tile, nullptr, position));
					using SetPositionFn = void(__fastcall*)(std::uint8_t* thing, void* unused, std::int32_t* position);
					reinterpret_cast<SetPositionFn>(set)(creature, nullptr, position);
					const std::int32_t still = 0;
					std::memcpy(creature + Game::Offset::ThingVelocityX, &still, sizeof(still));
					std::memcpy(creature + Game::Offset::ThingVelocityY, &still, sizeof(still));
					if (newPath) {
						using PathFn = void(__fastcall*)(std::uint8_t* creature);
						reinterpret_cast<PathFn>(path)(creature);
					}
					return true;
				}
				bool SetCreatureFlying(std::uint16_t tag, bool flying) override {
					if (flying && LivingCreature(tag) == nullptr) return false;
					return CreatureFlight::Set(tag, flying);
				}
				bool IsCreatureWalking(std::uint16_t tag) const override {
					constexpr std::int32_t StateWalking = 6;
					const auto* creature = LivingCreature(tag);
					return creature != nullptr && Load<std::int32_t>(creature + Game::Offset::CreatureState) == StateWalking;
				}
				bool IsAvailable(ModAvailable what, std::uint8_t number, std::uint8_t type) const override {
					const auto* player = PlayerByNumber(number);
					if (player == nullptr || type == 0) return false;
					// The player's sorted lists the setters (SetPlayerRoomState and the others) change: a count, then entries of the
					// type (a byte) and its state (a dword at + 1); 9 bytes for rooms, traps and doors, 17 for spells [verified in
					// 0x4BAAD0 and 0x4BAF40].
					std::size_t countAt = 0, listAt = 0, entry = 9;
					switch (what) {
						case ModAvailable::Room: countAt = 0x56; listAt = 0x5A; break;
						case ModAvailable::Trap: countAt = 0x5E; listAt = 0x62; break;
						case ModAvailable::Door: countAt = 0x66; listAt = 0x6A; break;
						case ModAvailable::Spell: countAt = 0x6E; listAt = 0x72; entry = 0x11; break;
						default: return false;
					}
					const auto count = Load<std::int32_t>(player + countAt);
					const auto* list = Load<const std::uint8_t*>(player + listAt);
					if (list == nullptr || count <= 0 || count > 255) return false;
					for (std::int32_t i = 0; i < count; ++i) {
						const auto* at = list + static_cast<std::size_t>(i) * entry;
						if (at[0] == type) return Load<std::uint32_t>(at + 1) == 3;
					}
					return false;
				}
				std::uint8_t RaiseCreatureLevel(std::uint16_t tag, std::uint8_t levels) override {
					auto* creature = LivingCreature(tag);
					if (creature == nullptr) return 0;
					const auto levelUp = Game::Resolve(Game::Address::CreatureLevelUp);
					// mov eax, fs:[0]; push -1 (as CreatureTransform checks it)
					static const bool usable = Memory::Matches(levelUp, { 0x64, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x6A, 0xFF });
					std::int32_t level = Load<std::uint8_t>(creature + Game::Offset::CreatureLevel);
					if (!usable) return static_cast<std::uint8_t>(level);
					using LevelUpFn = std::int32_t(__fastcall*)(std::uint8_t* creature);
					for (std::uint8_t i = 0; i < levels && level < 10; ++i) level = reinterpret_cast<LevelUpFn>(levelUp)(creature);
					return static_cast<std::uint8_t>(level);
				}
				std::uint32_t GetTurnsPerSecond() const override {
					const auto* world = World();
					if (world == nullptr) return 20;
					const auto* session = Load<const std::uint8_t*>(world + Game::Offset::WorldSession);
					const auto turns = session != nullptr ? Load<std::uint32_t>(session + Game::Offset::SessionTurnsPerSecond) : 0u;
					return turns != 0 ? turns : 20;
				}
				bool DigComputerPlayerTo(std::uint8_t number, std::uint32_t x, std::uint32_t y) override {
					const auto* player = PlayerByNumber(number);
					if (player == nullptr || player[Game::Offset::PlayerAiActive] == 0 || x >= GetMapWidth() || y >= GetMapHeight()) return false;
					return ComputerKeepers::RequestDig(player, static_cast<std::int32_t>(x), static_cast<std::int32_t>(y));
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

		// ---- Results that mods keep players from getting.
		struct ResultCheck {
			ModApiImpl* owner = nullptr;
			ModResultFn allowed = nullptr;
			void* context = nullptr;
		};
		std::vector<ResultCheck> resultChecks;

		// ---- Levels about to be loaded: mods may write the level's files first (IModEvents::OnLevelLoad).
		struct LevelLoadCallback {
			ModApiImpl* owner = nullptr;
			std::string modName;
			ModLevelLoadFn function = nullptr;
			void* context = nullptr;
		};
		std::vector<LevelLoadCallback> levelLoadCallbacks;
		using LoadLevelFn = std::int32_t(__fastcall*)(void* world, void* unused, const char* level);
		LoadLevelFn originalLoadLevel = nullptr;
		std::int32_t __fastcall LoadLevelDetour(void* world, void* unused, const char* level) {
			// A copy: a callback may register another.
			const auto callbacks = levelLoadCallbacks;
			for (const auto& callback : callbacks) {
				try {
					callback.function(level != nullptr ? level : "", callback.context);
				}
				catch (const std::exception& error) {
					Logger::ErrorAndContinue("Mod API: " + callback.modName + "'s level load callback failed: " + error.what());
				}
				catch (...) {
					Logger::ErrorAndContinue("Mod API: " + callback.modName + "'s level load callback failed.");
				}
			}
			return originalLoadLevel(world, unused, level);
		}
		// Hooked the first time a mod asks.
		void HookLevelLoad() {
			static bool tried = false;
			if (tried) return;
			tried = true;
			const auto target = Game::Resolve(Game::Address::WorldLoadLevel);
			const bool hooked = Memory::Matches(target, { 0x81, 0xEC, 0x0C, 0x01, 0x00, 0x00, 0x53, 0x55, 0x8B, 0xD9, 0x56 })
				&& HookManager::CreateHook(target, reinterpret_cast<void*>(&LoadLevelDetour), reinterpret_cast<void**>(&originalLoadLevel))
				&& HookManager::EnableHook(target);
			if (hooked) return;
			HookManager::RemoveHook(target);
			Logger::Warning("Mod API: unexpected game code; mods are not told when a level loads.");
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
				void OnPlayerResult(ModResultFn allowed, void* context) override {
					if (allowed != nullptr) resultChecks.push_back({ owner, allowed, context });
				}
				void OnLevelLoad(ModLevelLoadFn callback, void* context) override {
					if (callback == nullptr) return;
					HookLevelLoad();
					levelLoadCallbacks.push_back({ owner, modName, callback, context });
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
				bool Read(const char* name, ModTextureFn callback, void* context) override {
					if (name == nullptr || *name == 0 || callback == nullptr) return false;
					std::vector<std::uint8_t> pixels;
					ModTexture texture;
					if (!TexturePrepass::ReadTexture(name, pixels, texture.width, texture.height)) return false;
					texture.name = name;
					texture.pixels = pixels.data();
					callback(texture, context);
					return true;
				}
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
				bool Preload(const char* mesh) override { return ModMeshes::Preload(modName.c_str(), mesh); }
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
				bool PlaySound(const char* category, std::uint32_t sound, std::int32_t x, std::int32_t y, std::int32_t z) override {
					if (category == nullptr) return false;
					auto* system = Memory::Read<std::uint8_t*>(Game::Resolve(Game::Address::SoundSystem));
					if (system == nullptr) return false;
					const std::string full(category);
					const auto slash = full.find('/');
					const auto bank = slash == std::string::npos ? std::string("GLOBAL") : full.substr(0, slash);
					const auto name = slash == std::string::npos ? full : full.substr(slash + 1);
					// Through the object's own table, as the game calls it (the sound log sees these too).
					const auto table = Memory::Read<std::uintptr_t>(reinterpret_cast<std::uintptr_t>(system));
					using LookupFn = std::int32_t(__fastcall*)(void* system, void* unused, const char* bank, const char* name);
					using PlayAtFn = std::int32_t(__fastcall*)(void* system, void* unused, std::int32_t handle, std::int32_t category, std::int32_t sound, const std::int32_t* position);
					const auto id = reinterpret_cast<LookupFn>(Memory::Read<std::uintptr_t>(table + 0x1C))(system, nullptr, bank.c_str(), name.c_str());
					if (id < 0) return false;
					const std::int32_t position[3] = { x, y, z };
					reinterpret_cast<PlayAtFn>(Memory::Read<std::uintptr_t>(table + 0x20))(system, nullptr, 0, id, static_cast<std::int32_t>(sound), position);
					return true;
				}
				void ShowHint(const char* label, const char* text) override {
					if (label == nullptr || text == nullptr) return;
					// UTF-8 to wide by way of a path, which converts it on Windows.
					Notices::ShowHint(std::filesystem::path(reinterpret_cast<const char8_t*>(label)).wstring(), text);
				}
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
			CreatureFlight::Forget();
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
		std::erase_if(resultChecks, [impl](const ResultCheck& check) { return check.owner == impl; });
		std::erase_if(levelLoadCallbacks, [impl](const LevelLoadCallback& callback) { return callback.owner == impl; });
		std::erase_if(gameTurnCallbacks, [impl](const Callback& callback) { return callback.owner == impl; });
		apis.erase(place);
	}

	bool ModApiHost::AllowPlayerResult(const std::uint8_t* player, std::int32_t result) {
		if (player == nullptr || resultChecks.empty()) return true;
		const auto number = player[Game::Offset::PlayerNumber];
		bool allowed = true;
		for (const auto& check : resultChecks) {
			try {
				if (!check.allowed(number, result, check.context)) allowed = false;
			}
			catch (...) {
				Logger::ErrorAndContinue("Mod API: a mod's result check failed.");
			}
		}
		return allowed;
	}
	std::vector<std::uint8_t*> ModApiHost::PlayersWithoutResult() {
		std::vector<std::uint8_t*> players;
		const auto* world = World();
		if (world == nullptr) return players;
		for (auto* player = FirstPlayer(world); player != nullptr; player = NextPlayer(player)) {
			if (Load<std::int32_t>(player + Game::Offset::PlayerStatus) == 0) players.push_back(player);
		}
		return players;
	}
	void ModApiHost::BeforeGameTurn() {
		StartRandom();
		CreatureSlide::PruneHeld();
		CreatureFlight::Prune();
		CreatureSpells::BeforeGameTurn();
		CreatureTransform::BeforeGameTurn(gameData);
		if (gameTurnCallbacks.empty()) return;
		const auto callbacks = gameTurnCallbacks;
		CreatureSlide::BeforeCallbacks();
		for (const auto& callback : callbacks) Run(callback, "game turn");
		CreatureSlide::AfterCallbacks();
	}
}
