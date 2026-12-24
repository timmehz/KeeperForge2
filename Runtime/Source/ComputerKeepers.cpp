#include "ComputerKeepers.h"
#include "GameAddresses.h"
#include "HookManager.h"
#include "Logger.h"
#include "Memory.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace KeeperForge2 {
	namespace {
		template<typename T> T Load(const std::uint8_t* at) { T value{}; std::memcpy(&value, at, sizeof(T)); return value; }
		template<typename T> void Store(std::uint8_t* at, T value) { std::memcpy(at, &value, sizeof(T)); }

		// ---- The numbers the user asked for (docs/game/computer-keepers.md).
		constexpr std::int32_t HeartAreaTiles = 3;     // how far from the Dungeon Heart room an enemy counts, in steps
		constexpr std::uint32_t HeartQuietSeconds = 5; // seconds with no enemy there before the defense ends
		constexpr std::uint32_t RedropSeconds = 3;     // a dropped creature is not picked up again sooner
		constexpr int DropsPerSecond = 8;              // creatures dropped at the heart each second, at most
		constexpr int DropSpots = 4;                   // drops go round the open tiles nearest the enemies
		constexpr std::uint32_t BodyWorkerSeconds = 8; // a body gets another worker dropped beside it no sooner
		constexpr std::uint32_t PrisonerHealSeconds = 4;
		constexpr std::uint32_t PrisonChance = 50;     // a knocked out enemy goes to the Prison (else left for the Graveyard)
		constexpr std::uint32_t TortureChance = 50;    // a prisoner goes to the Torture Chamber (else left to rot)

		constexpr std::uint32_t CallToArmsSpell = 3;
		constexpr std::uint32_t HealSpell = 10;
		constexpr std::int32_t Available = 3; // a spell's or room's state when the player may use it
		constexpr std::uint8_t RoomLair = 2;
		constexpr std::uint8_t RoomHeart = 5;
		constexpr std::uint8_t RoomPrison = 11;
		constexpr std::uint8_t RoomTorture = 12;
		constexpr std::uint8_t RoomTemple = 13;
		constexpr std::uint8_t RoomGraveyard = 14;
		constexpr std::uint8_t RoomCombatPit = 16;
		constexpr std::uint32_t TerrainSolid = 0x1;
		constexpr std::uint32_t TerrainWater = 0x80;
		constexpr std::uint32_t TerrainLava = 0x100;
		constexpr std::uint8_t Outside = 0xFF;
		constexpr std::uint32_t ActionRemoveCallToArms = 0x3F;
		constexpr std::size_t TileBytes = 16;
		constexpr std::size_t StateInfoBytes = 0x19;
		constexpr std::int32_t StateBeingLifted = 0x4C;
		constexpr std::uint32_t CreatureNoDefendFlag = 0x4000; // data flag the threat response also passes over
		constexpr std::uintptr_t CreatureSinceMoved = 0x46D;   // the prisoner step leaves creatures with less than 301 here
		constexpr std::uintptr_t CreatureHeldBy = 0x3B9;       // the worker searches pass over a creature with this set

		bool ready = false;

		void LogOnce(bool& logged, const std::string& text) {
			if (logged) return;
			logged = true;
			Logger::Debug("Computer keepers: " + text + " (first time).");
		}

		// ---- Game state.
		std::uint8_t* Thing(std::uint16_t tag) {
			tag &= Game::TagMask;
			if (tag == 0) return nullptr;
			return reinterpret_cast<std::uint8_t* const*>(Game::Resolve(Game::Address::ThingTable))[tag];
		}
		// A creature or body: also in use.
		std::uint8_t* LiveThing(std::uint16_t tag) {
			tag &= Game::TagMask;
			if (tag == 0 || reinterpret_cast<const std::uint8_t*>(Game::Resolve(Game::Address::ThingInUse))[tag] == 0) return nullptr;
			return Thing(tag);
		}
		std::uint16_t TagOf(const std::uint8_t* thing) { return Load<std::uint16_t>(thing + Game::Offset::ThingTag); }
		std::uint8_t NumberOf(const std::uint8_t* player) { return player[Game::Offset::PlayerNumber]; }
		std::uint32_t TurnsPerSecond() {
			const auto turns = *reinterpret_cast<const std::uint32_t*>(Game::Resolve(Game::Address::TurnsPerSecond));
			return turns != 0 ? turns : 1;
		}
		std::uint32_t GameTurn() {
			auto* world = *reinterpret_cast<void**>(Game::Resolve(Game::Address::WorldPointer));
			return world != nullptr ? reinterpret_cast<std::uint32_t(__fastcall*)(void*)>(Game::Resolve(Game::Address::WorldGameTurn))(world) : 0;
		}
		std::int32_t TileX(const std::uint8_t* thing) { return Load<std::int32_t>(thing + Game::Offset::ThingX) >> 12; }
		std::int32_t TileY(const std::uint8_t* thing) { return Load<std::int32_t>(thing + Game::Offset::ThingY) >> 12; }

		// Every player of the world's list (the keeper's + 0x10FD, given by 0x4B8640 from world + 0x7A), and the Good player
		// (the heroes) by its own tag should it not be there, so heroes always count as enemies.
		template<typename Fn> void ForEachPlayer(const std::uint8_t* keeper, Fn fn) {
			const auto* first = Load<const std::uint16_t*>(keeper + Game::Offset::PlayerFirstPlayer);
			const std::uint16_t goodTag = *reinterpret_cast<const std::uint16_t*>(Game::Resolve(Game::Address::GoodPlayerTag)) & Game::TagMask;
			bool goodSeen = false;
			int count = 0;
			for (std::uint16_t tag = first != nullptr ? *first : 0; tag != 0 && count < 64; ++count) {
				auto* player = Thing(tag);
				if (player == nullptr) break;
				goodSeen = goodSeen || (tag & Game::TagMask) == goodTag;
				fn(player);
				tag = Load<std::uint16_t>(player + Game::Offset::PlayerNext);
			}
			if (!goodSeen && goodTag != 0) {
				if (auto* good = Thing(goodTag); good != nullptr) fn(good);
			}
		}
		// Not this keeper and not its ally (as 0x4BF390).
		bool IsEnemy(const std::uint8_t* keeper, const std::uint8_t* player) {
			return TagOf(player) != TagOf(keeper) && keeper[Game::Offset::PlayerAllies + NumberOf(player)] == 0;
		}
		bool IsEnemyTag(const std::uint8_t* keeper, std::uint16_t ownerTag) {
			const auto* player = Thing(ownerTag);
			return player != nullptr && IsEnemy(keeper, player);
		}
		template<typename Fn> void ForEachCreature(const std::uint8_t* player, Fn fn) {
			int count = 0;
			for (std::uint16_t tag = Load<std::uint16_t>(player + Game::Offset::PlayerFirstCreature); tag != 0 && count < 4096; ++count) {
				auto* creature = LiveThing(tag);
				if (creature == nullptr) break;
				tag = Load<std::uint16_t>(creature + Game::Offset::CreatureNextOwned);
				fn(creature);
			}
		}
		template<typename Fn> void ForEachRoom(const std::uint8_t* keeper, Fn fn) {
			int count = 0;
			for (std::uint16_t tag = Load<std::uint16_t>(keeper + Game::Offset::PlayerFirstRoom); tag != 0 && count < 4096; ++count) {
				auto* room = Thing(tag);
				if (room == nullptr) break;
				tag = Load<std::uint16_t>(room + Game::Offset::RoomNextOwned);
				fn(room);
			}
		}
		// The keeper's first room of a type, its rooms walked in order (0x4C6460 would draw a random number).
		std::uint8_t* FirstRoom(const std::uint8_t* keeper, std::uint8_t type) {
			std::uint8_t* found = nullptr;
			ForEachRoom(keeper, [&](std::uint8_t* room) { if (found == nullptr && room[Game::Offset::RoomType] == type) found = room; });
			return found;
		}
		std::int32_t RoomCount(const std::uint8_t* keeper, std::uint8_t type) {
			using CountFn = std::int32_t(__fastcall*)(const std::uint8_t* player, void* unused, std::uint32_t type);
			return reinterpret_cast<CountFn>(Game::Resolve(Game::Address::PlayerRoomCount))(keeper, nullptr, type);
		}
		std::int32_t RoomState(const std::uint8_t* keeper, std::uint8_t type) {
			using StateFn = std::int32_t(__fastcall*)(const std::uint8_t* player, void* unused, std::uint32_t type);
			return reinterpret_cast<StateFn>(Game::Resolve(Game::Address::PlayerRoomAvailability))(keeper, nullptr, type);
		}
		std::int32_t SpellState(std::uint8_t* keeper, std::uint32_t spell) {
			using StateFn = std::int32_t(__fastcall*)(std::uint8_t* player, void* unused, std::uint32_t spell);
			return reinterpret_cast<StateFn>(Game::Resolve(Game::Address::PlayerSpellState))(keeper, nullptr, spell);
		}
		std::int32_t CreatureMostHealth(const std::uint8_t* creature) {
			const auto* data = Load<const std::uint8_t*>(creature + Game::Offset::CreatureData);
			if (data == nullptr) return 0;
			const std::int32_t base = Load<std::uint16_t>(data + Game::Offset::CreatureDataHealth);
			const std::uint8_t level = creature[Game::Offset::CreatureLevel];
			if (level <= 1) return base;
			const auto* settings = *reinterpret_cast<const std::uint8_t* const*>(Game::Resolve(Game::Address::GlobalSettingsPointer));
			if (settings == nullptr) return base;
			return Load<std::int16_t>(settings + Game::Offset::SettingsLevelHealthPercent + level * 2) * base / 100;
		}
		bool Unconscious(const std::uint8_t* creature) { return (Load<std::uint32_t>(creature + Game::Offset::CreatureFlags) & Game::Offset::CreatureUnconsciousFlag) != 0; }
		bool Placed(const std::uint8_t* thing) { return Load<std::int32_t>(thing + Game::Offset::ThingPlaced) != Game::Offset::ThingPlacedNowhere; }
		bool IsWorker(const std::uint8_t* creature) {
			const auto* data = Load<const std::uint8_t*>(creature + Game::Offset::CreatureData);
			return data != nullptr && (Load<std::uint32_t>(data + Game::Offset::CreatureDataFlags) & Game::CreatureWorkerFlag) != 0;
		}

		// ---- The map.
		struct Map {
			std::uint8_t* world = nullptr;
			std::uint8_t* tiles = nullptr;
			std::int32_t width = 0;
			std::int32_t height = 0;
			std::array<std::uint32_t, 256> flags{};
			std::array<bool, 256> known{};
			explicit Map(std::uint8_t* w) : world(w) {
				if (world == nullptr) return;
				auto* map = world + Game::Offset::WorldMap;
				tiles = Load<std::uint8_t*>(map + Game::Offset::MapTileArray);
				width = Load<std::int32_t>(map + Game::Offset::MapWidth);
				height = Load<std::int32_t>(map + Game::Offset::MapHeight);
			}
			bool Usable() const { return tiles != nullptr && width > 0 && height > 0 && width <= 1024 && height <= 1024; }
			bool Inside(std::int32_t x, std::int32_t y) const { return x >= 0 && y >= 0 && x < width && y < height; }
			std::uint8_t* Tile(std::int32_t x, std::int32_t y) const { return tiles + (static_cast<std::size_t>(y) * width + x) * TileBytes; }
			// The tile's terrain flags (+ 0x17B of the world's terrain data, through world vtable + 0x70).
			std::uint32_t Flags(std::int32_t x, std::int32_t y) {
				const std::uint8_t terrain = Tile(x, y)[Game::Offset::TileTerrain];
				if (!known[terrain]) {
					using TerrainDataFn = const std::uint8_t*(__fastcall*)(std::uint8_t* world, void* unused, std::int32_t terrain);
					const auto fn = reinterpret_cast<TerrainDataFn>((*reinterpret_cast<std::uintptr_t**>(world))[Game::Offset::WorldTerrainData / sizeof(std::uintptr_t)]);
					const auto* data = fn(world, nullptr, terrain);
					flags[terrain] = data != nullptr ? Load<std::uint32_t>(data + Game::Offset::TerrainFlags) : TerrainSolid;
					known[terrain] = true;
				}
				return flags[terrain];
			}
			// Where a creature can go: not rock, earth or a wall. Water and lava count.
			bool Walkable(std::int32_t x, std::int32_t y) { return Inside(x, y) && (Flags(x, y) & TerrainSolid) == 0; }
			std::uint16_t Owner(std::int32_t x, std::int32_t y) const { return Load<std::uint16_t>(Tile(x, y) + Game::Offset::TileOwner) & Game::TagMask; }
			std::uint8_t RoomTypeAt(std::int32_t x, std::int32_t y) const {
				const auto* room = Thing(Load<std::uint16_t>(Tile(x, y) + Game::Offset::TileRoom) & Game::TagMask);
				return room != nullptr ? room[Game::Offset::RoomType] : 0;
			}
			// A tile the keeper may drop a creature on: its own, open floor (not water or lava), not a room that takes
			// creatures in (Prison, Torture Chamber, Temple, Combat Pit).
			bool DropTile(std::int32_t x, std::int32_t y, std::uint16_t keeperTag) {
				if (!Inside(x, y) || Owner(x, y) != keeperTag) return false;
				if ((Flags(x, y) & (TerrainSolid | TerrainWater | TerrainLava)) != 0) return false;
				const std::uint8_t room = RoomTypeAt(x, y);
				return room != RoomPrison && room != RoomTorture && room != RoomTemple && room != RoomCombatPit;
			}
		};

		// ---- The heart's area: the Dungeon Heart room's tiles, then up to HeartAreaTiles steps from them over tiles a
		// creature can go (a diagonal step only when both tiles beside it are open, so never round a wall's corner).
		struct HeartArea {
			std::vector<std::uint8_t> steps;  // by tile; Outside when not in the area
			std::vector<std::uint32_t> order; // y * width + x, nearest first
			std::int32_t width = 0;
			std::int32_t height = 0;
			bool Contains(std::int32_t x, std::int32_t y) const {
				return x >= 0 && y >= 0 && x < width && y < height && steps[static_cast<std::size_t>(y) * width + x] != Outside;
			}
		};
		void BuildHeartArea(Map& map, const std::uint8_t* heart, HeartArea& area) {
			area.width = map.width;
			area.height = map.height;
			area.steps.assign(static_cast<std::size_t>(map.width) * map.height, Outside);
			area.order.clear();
			const auto add = [&](std::int32_t x, std::int32_t y, std::uint8_t steps) {
				const auto at = static_cast<std::size_t>(y) * map.width + x;
				if (area.steps[at] != Outside) return;
				area.steps[at] = steps;
				area.order.push_back(static_cast<std::uint32_t>(at));
			};
			// The room's tiles: a chain from its first tile (x, y bytes), each tile naming the next.
			std::int32_t x = heart[Game::Offset::RoomFirstTile];
			std::int32_t y = heart[Game::Offset::RoomFirstTile + 1];
			for (int count = 0; (x != 0 || y != 0) && map.Inside(x, y) && count < 4096; ++count) {
				add(x, y, 0);
				const auto* tile = map.Tile(x, y);
				x = tile[Game::Offset::TileNextInRoom];
				y = tile[Game::Offset::TileNextInRoom + 1];
			}
			if (area.order.empty()) {
				const std::int32_t px = Load<std::uint16_t>(heart + Game::Offset::RoomPlaceX);
				const std::int32_t py = Load<std::uint16_t>(heart + Game::Offset::RoomPlaceY);
				if (map.Inside(px, py)) add(px, py, 0);
			}
			for (std::size_t i = 0; i < area.order.size(); ++i) {
				const auto at = area.order[i];
				const std::uint8_t steps = area.steps[at];
				if (steps >= HeartAreaTiles) continue;
				const std::int32_t cx = static_cast<std::int32_t>(at % map.width);
				const std::int32_t cy = static_cast<std::int32_t>(at / map.width);
				for (std::int32_t dy = -1; dy <= 1; ++dy) {
					for (std::int32_t dx = -1; dx <= 1; ++dx) {
						if (dx == 0 && dy == 0) continue;
						const std::int32_t nx = cx + dx;
						const std::int32_t ny = cy + dy;
						if (!map.Walkable(nx, ny)) continue;
						if (dx != 0 && dy != 0 && (!map.Walkable(cx + dx, cy) || !map.Walkable(cx, cy + dy))) continue;
						add(nx, ny, static_cast<std::uint8_t>(steps + 1));
					}
				}
			}
		}

		// ---- Moving a creature by hand, as the computer's threat response does (0x4FE860..0x4FE8AD).
		using ReadyToLiftFn = std::int32_t(__fastcall*)(std::uint8_t* player, void* unused, std::uint8_t* creature);
		using TagFn = std::int32_t(__fastcall*)(std::uint8_t* player, void* unused, std::uint32_t tag);
		using DropFn = std::int32_t(__fastcall*)(std::uint8_t* player, void* unused, std::int32_t* position, std::uint16_t* direction);
		using LiftableFn = std::int32_t(__fastcall*)(const std::uint8_t* creature, void* unused, std::uint32_t playerTag);
		using StateKindFn = std::uint8_t(__fastcall*)(const std::uint8_t* stateBlock);
		using SpellOnCreatureFn = std::int32_t(__fastcall*)(std::uint8_t* player, void* unused, std::uint32_t spell, std::uint32_t tag, std::int32_t flag);
		using CastAtFn = std::int32_t(__fastcall*)(std::uint8_t* player, void* unused, std::uint32_t spell, std::int32_t* position, std::int32_t flag);
		using RunActionFn = std::int32_t(__fastcall*)(std::uint8_t* world, void* unused, std::uint8_t* action);

		bool InHand(std::uint8_t* keeper, const std::uint8_t* creature) {
			return reinterpret_cast<TagFn>(Game::Resolve(Game::Address::PlayerHasThing))(keeper, nullptr, TagOf(creature)) != 0;
		}
		bool Liftable(const std::uint8_t* keeper, const std::uint8_t* creature) {
			return reinterpret_cast<LiftableFn>(Game::Resolve(Game::Address::CreatureLiftableBy))(creature, nullptr, TagOf(keeper)) != 0;
		}
		bool MoveByHand(std::uint8_t* keeper, std::uint8_t* creature, std::int32_t x, std::int32_t y) {
			const std::uint16_t tag = TagOf(creature);
			reinterpret_cast<ReadyToLiftFn>(Game::Resolve(Game::Address::PlayerReadyToLift))(keeper, nullptr, creature);
			reinterpret_cast<TagFn>(Game::Resolve(Game::Address::PlayerTakeThing))(keeper, nullptr, tag);
			if (!InHand(keeper, creature)) return false;
			std::int32_t position[3] = { x, y, 0 };
			std::uint16_t direction = 0;
			reinterpret_cast<DropFn>(Game::Resolve(Game::Address::PlayerDropAt))(keeper, nullptr, position, &direction);
			return true;
		}
		// The threat response's tests for a creature it may drop at a threat (0x4FE3B6..0x4FE504), but half health is not
		// needed (a quarter is), and its Call to Arms test (0x4888C0, which passes over every creature while a Call to
		// Arms is out) is left out.
		bool CanDefend(std::uint8_t* keeper, const std::uint8_t* creature) {
			const auto* data = Load<const std::uint8_t*>(creature + Game::Offset::CreatureData);
			if (data == nullptr) return false;
			if ((Load<std::uint32_t>(data + Game::Offset::CreatureDataFlags) & (Game::CreatureWorkerFlag | CreatureNoDefendFlag)) != 0) return false;
			if (!Placed(creature) || Unconscious(creature) || Load<std::uint16_t>(creature + Game::Offset::CreaturePrisonHolder) != 0) return false;
			if (Load<std::int32_t>(creature + Game::Offset::CreatureHealth) * 4 <= CreatureMostHealth(creature)) return false;
			const std::int32_t state = Load<std::int32_t>(creature + Game::Offset::CreatureState);
			if (state < 0 || state >= 0x200) return false;
			const std::uint8_t group = reinterpret_cast<const std::uint8_t*>(Game::Resolve(Game::Address::CreatureStateInfo))[state * StateInfoBytes];
			if (group == 7 || group == 3) return false;
			if (state == StateBeingLifted || state == 0xD1 || (state >= 0xFF && state <= 0x101)) return false;
			if (reinterpret_cast<StateKindFn>(Game::Resolve(Game::Address::CreatureStateKind))(creature + Game::Offset::CreatureStateBlock) == 0x16) return false;
			if (Load<std::uint16_t>(keeper + Game::Offset::PlayerPossessed) == TagOf(creature)) return false;
			if (InHand(keeper, creature)) return false;
			return Liftable(keeper, creature);
		}
		// A worker that may be dropped beside a body: not one already taking a body somewhere (states 0x28 to 0x2B, the
		// walks to a body the worker searches set, and 0xE8 after them [unverified: which states carry]).
		bool CanFetch(std::uint8_t* keeper, const std::uint8_t* creature) {
			if (!IsWorker(creature) || !Placed(creature) || Unconscious(creature)) return false;
			const std::int32_t state = Load<std::int32_t>(creature + Game::Offset::CreatureState);
			if (state == StateBeingLifted || (state >= 0x28 && state <= 0x2B) || state == 0xE8) return false;
			if (Load<std::uint16_t>(keeper + Game::Offset::PlayerPossessed) == TagOf(creature)) return false;
			if (InHand(keeper, creature)) return false;
			return Liftable(keeper, creature);
		}

		// A number 0..99 from the synced seed as it was when the creature was first seen, its tag and the keeper: the same on
		// every machine, and not drawn from the game's own sequence.
		std::uint8_t Roll(std::uint32_t seed, std::uint16_t tag, std::uint8_t keeper, std::uint32_t salt) {
			std::uint32_t z = seed ^ (tag * 0x9E3779B9u) ^ (keeper * 0x85EBCA6Bu) ^ salt;
			z ^= z >> 16;
			z *= 0x7FEB352Du;
			z ^= z >> 15;
			z *= 0x846CA68Bu;
			z ^= z >> 16;
			return static_cast<std::uint8_t>(z % 100);
		}
		std::uint32_t Seed(const std::uint8_t* world) { return world != nullptr ? Load<std::uint32_t>(world + Game::Offset::WorldGameSeed) : 0; }

		// ======== Heart defense.
		struct Defense {
			std::uint32_t ticks = 0;
			std::uint32_t seconds = 0;
			bool active = false;
			std::uint32_t quietSeconds = 0;
			bool ourCallToArms = false;
			std::uint32_t dropTurn = 0;
			std::uint32_t dropped = 0;
			std::uint32_t startedAt = 0;
			std::unordered_map<std::uint16_t, std::uint32_t> droppedAt; // creature tag -> second it was dropped
		};
		std::unordered_map<std::uint8_t, Defense> defenses;
		HeartArea heartArea; // made again each second for the keeper being looked at

		bool CallToArmsOut(const std::uint8_t* keeper) { return (Load<std::uint32_t>(keeper + Game::Offset::PlayerFlags) & Game::Offset::PlayerCallToArmsFlag) != 0; }
		bool CallToArmsIn(const std::uint8_t* keeper, const HeartArea& area) {
			return CallToArmsOut(keeper) && area.Contains(Load<std::uint16_t>(keeper + Game::Offset::PlayerCallToArmsX), Load<std::uint16_t>(keeper + Game::Offset::PlayerCallToArmsY));
		}
		// Takes the keeper's Call to Arms back as the computer's own code does (0x4FF1F4..0x4FF22C).
		void RemoveCallToArms(std::uint8_t* computer, std::uint8_t* keeper) {
			auto* world = Load<std::uint8_t*>(computer + Game::Offset::ComputerWorld);
			if (world == nullptr) return;
			std::uint8_t action[0x20] = {};
			Store<std::uint32_t>(action + 0x0, Load<std::uint16_t>(keeper + Game::Offset::PlayerCallToArmsObject));
			Store<std::uint32_t>(action + 0xC, ActionRemoveCallToArms);
			Store<std::uint16_t>(action + 0x10, TagOf(keeper));
			reinterpret_cast<RunActionFn>(Game::Resolve(Game::Address::WorldRunAction))(world, nullptr, action);
		}
		void EndDefense(std::uint8_t* computer, std::uint8_t* keeper, Defense& defense, const char* why, bool callToArmsHere) {
			if (defense.ourCallToArms && CallToArmsOut(keeper) && callToArmsHere) RemoveCallToArms(computer, keeper);
			Logger::Debug("Computer keepers: player " + std::to_string(NumberOf(keeper)) + " stops defending its heart (" + why + "; "
				+ std::to_string(defense.dropped) + " creature drops in " + std::to_string(defense.seconds - defense.startedAt) + " seconds).");
			defense.active = false;
			defense.ourCallToArms = false;
			defense.quietSeconds = 0;
			defense.dropped = 0;
			defense.droppedAt.clear();
		}
		void DefendHeart(std::uint8_t* computer, std::uint8_t* keeper, Defense& defense) {
			const std::uint8_t* heart = FirstRoom(keeper, RoomHeart);
			if (heart == nullptr) {
				if (defense.active) EndDefense(computer, keeper, defense, "no Dungeon Heart", true);
				return;
			}
			Map map(Load<std::uint8_t*>(computer + Game::Offset::ComputerWorld));
			if (!map.Usable()) return;
			BuildHeartArea(map, heart, heartArea);
			const std::uint16_t keeperTag = TagOf(keeper);

			// Enemies in the area: placed, awake, not anyone's prisoner or pit fighter.
			int enemies = 0;
			std::int64_t sumX = 0;
			std::int64_t sumY = 0;
			ForEachPlayer(keeper, [&](const std::uint8_t* player) {
				if (!IsEnemy(keeper, player)) return;
				ForEachCreature(player, [&](const std::uint8_t* creature) {
					if (!Placed(creature) || Unconscious(creature) || Load<std::uint16_t>(creature + Game::Offset::CreaturePrisonHolder) != 0) return;
					if (!heartArea.Contains(TileX(creature), TileY(creature))) return;
					++enemies;
					sumX += Load<std::int32_t>(creature + Game::Offset::ThingX);
					sumY += Load<std::int32_t>(creature + Game::Offset::ThingY);
				});
			});
			if (enemies > 0) {
				if (!defense.active) {
					defense.active = true;
					defense.startedAt = defense.seconds;
					defense.dropped = 0;
					defense.droppedAt.clear();
					Logger::Debug("Computer keepers: player " + std::to_string(NumberOf(keeper)) + " defends its heart: " + std::to_string(enemies)
						+ " enemies within " + std::to_string(HeartAreaTiles) + " tiles of it (" + std::to_string(heartArea.order.size()) + " tiles reachable).");
				}
				defense.quietSeconds = 0;
			} else if (defense.active && ++defense.quietSeconds >= HeartQuietSeconds) {
				EndDefense(computer, keeper, defense, "no enemy near it for 5 seconds", CallToArmsIn(keeper, heartArea));
				return;
			}
			if (!defense.active) return;

			// Where creatures are dropped: the keeper's open tiles in the area, nearest to the enemies first (to the heart
			// once they are gone), then their order in the area.
			const std::int64_t targetX = enemies > 0 ? sumX / enemies : Load<std::uint16_t>(heart + Game::Offset::RoomPlaceX) * 4096LL + 2048;
			const std::int64_t targetY = enemies > 0 ? sumY / enemies : Load<std::uint16_t>(heart + Game::Offset::RoomPlaceY) * 4096LL + 2048;
			struct Spot { std::int64_t distance; std::uint32_t at; };
			std::vector<Spot> spots;
			for (const auto at : heartArea.order) {
				const std::int32_t x = static_cast<std::int32_t>(at % map.width);
				const std::int32_t y = static_cast<std::int32_t>(at / map.width);
				if (!map.DropTile(x, y, keeperTag)) continue;
				const std::int64_t dx = x * 4096LL + 2048 - targetX;
				const std::int64_t dy = y * 4096LL + 2048 - targetY;
				spots.push_back({ dx * dx + dy * dy, at });
			}
			if (spots.empty()) {
				static bool logged = false;
				LogOnce(logged, "a keeper's heart area has no tile of its own to drop creatures on");
				return;
			}
			std::stable_sort(spots.begin(), spots.end(), [](const Spot& a, const Spot& b) { return a.distance < b.distance; });

			// The Call to Arms at the heart, so creatures stay there. Another of the keeper's own (an attack) is taken back
			// first; a second later ours goes down at the heart.
			if (!CallToArmsIn(keeper, heartArea)) {
				if (CallToArmsOut(keeper)) {
					RemoveCallToArms(computer, keeper);
					auto& flags = *reinterpret_cast<std::uint32_t*>(computer);
					flags &= ~Game::Offset::ComputerOwnCallToArms;
				}
				else if (SpellState(keeper, CallToArmsSpell) != Available) {
					static bool logged = false;
					LogOnce(logged, "a keeper defending its heart has no Call to Arms to cast (spell state " + std::to_string(SpellState(keeper, CallToArmsSpell)) + ")");
				}
				else {
					// The open tile nearest the heart's own place.
					const std::int32_t hx = Load<std::uint16_t>(heart + Game::Offset::RoomPlaceX);
					const std::int32_t hy = Load<std::uint16_t>(heart + Game::Offset::RoomPlaceY);
					std::uint32_t best = spots.front().at;
					std::int64_t bestDistance = -1;
					for (const auto& spot : spots) {
						const std::int64_t dx = static_cast<std::int32_t>(spot.at % map.width) - hx;
						const std::int64_t dy = static_cast<std::int32_t>(spot.at / map.width) - hy;
						if (bestDistance < 0 || dx * dx + dy * dy < bestDistance) {
							bestDistance = dx * dx + dy * dy;
							best = spot.at;
						}
					}
					std::int32_t position[3] = { static_cast<std::int32_t>(best % map.width) * 4096 + 2048, static_cast<std::int32_t>(best / map.width) * 4096 + 2048, 0 };
					const auto cast = reinterpret_cast<CastAtFn>(Game::Resolve(Game::Address::CastKeeperSpell))(keeper, nullptr, CallToArmsSpell, position, 0);
					if (cast != 0) {
						defense.ourCallToArms = true;
						Logger::Debug("Computer keepers: player " + std::to_string(NumberOf(keeper)) + " put its Call to Arms at its heart.");
					}
					else {
						static bool logged = false;
						LogOnce(logged, "a keeper's Call to Arms at its heart was refused by the game (mana " + std::to_string(Load<std::int32_t>(keeper + Game::Offset::PlayerMana)) + ")");
					}
				}
			}

			// Every creature that can fight and is not in the area is dropped there, at most DropsPerSecond a second; one
			// dropped is not taken again for RedropSeconds (it may be walking to a fight just outside).
			if (enemies == 0) return;
			int dropped = 0;
			const auto spotCount = static_cast<std::uint32_t>((std::min)(spots.size(), static_cast<std::size_t>(DropSpots)));
			ForEachCreature(keeper, [&](std::uint8_t* creature) {
				if (dropped >= DropsPerSecond) return;
				if (heartArea.Contains(TileX(creature), TileY(creature))) return;
				const std::uint16_t tag = TagOf(creature);
				if (const auto found = defense.droppedAt.find(tag); found != defense.droppedAt.end() && defense.seconds - found->second < RedropSeconds) return;
				if (!CanDefend(keeper, creature)) return;
				const std::uint32_t at = spots[defense.dropTurn++ % spotCount].at;
				const std::int32_t x = static_cast<std::int32_t>(at % map.width) * 4096 + 0x900;
				const std::int32_t y = static_cast<std::int32_t>(at / map.width) * 4096 + 0x900;
				if (!MoveByHand(keeper, creature, x, y)) return;
				defense.droppedAt[tag] = defense.seconds;
				++defense.dropped;
				++dropped;
			});
			if (dropped > 0) {
				static bool logged = false;
				LogOnce(logged, "a keeper dropped " + std::to_string(dropped) + " creatures into its heart's area");
			}
		}

		// ======== Knocked out enemies, dead bodies and prisoners.
		struct Captives {
			std::uint32_t ticks = 0;
			std::uint32_t seconds = 0;
			std::unordered_map<std::uint16_t, std::uint8_t> knockedOutRolls; // creature tag -> 0..99
			std::unordered_map<std::uint16_t, std::uint8_t> prisonerRolls;
			std::unordered_map<std::uint16_t, std::uint32_t> workerSentAt;   // body or creature tag -> second
		};
		std::unordered_map<std::uint8_t, Captives> captives;
		std::array<bool, 256> tortureChamberWanted{};

		enum class Fate { Game, Prison, Graveyard };
		Fate KnockedOutFate(std::uint8_t roll, bool prison, bool graveyard) {
			if (prison && graveyard) return roll < PrisonChance ? Fate::Prison : Fate::Graveyard;
			if (prison) return Fate::Prison;
			if (graveyard) return Fate::Graveyard;
			return Fate::Game;
		}

		// Every tick, after the computer's own (its events mark each enemy for the Prison by chance, again and again,
		// 0x4F9B90 and 0x4FA000): each knocked out enemy on the keeper's land keeps the mark its fate gives it.
		void KeepMarks(std::uint8_t* keeper, Captives& state, bool prison, bool graveyard, Map& map, std::vector<std::uint8_t*>* toPrison) {
			const std::uint16_t keeperTag = TagOf(keeper);
			const std::uint8_t number = NumberOf(keeper);
			if (number == 0 || number > 16) return;
			const auto bit = static_cast<std::uint16_t>(1u << (number - 1));
			ForEachPlayer(keeper, [&](const std::uint8_t* player) {
				if (!IsEnemy(keeper, player)) return;
				ForEachCreature(player, [&](std::uint8_t* creature) {
					if (!Unconscious(creature) || !Placed(creature)) return;
					const std::int32_t x = TileX(creature);
					const std::int32_t y = TileY(creature);
					if (!map.Inside(x, y) || map.Owner(x, y) != keeperTag) return;
					const std::uint16_t tag = TagOf(creature);
					auto found = state.knockedOutRolls.find(tag);
					if (found == state.knockedOutRolls.end()) {
						found = state.knockedOutRolls.emplace(tag, Roll(Seed(map.world), tag, number, 0x50524953u)).first;
						static bool logged = false;
						LogOnce(logged, "an enemy was knocked out on a keeper's land; its roll " + std::to_string(found->second) + " sends it to the "
							+ (KnockedOutFate(found->second, true, true) == Fate::Prison ? "Prison" : "Graveyard") + " when the keeper has both");
					}
					const Fate fate = KnockedOutFate(found->second, prison, graveyard);
					auto marks = Load<std::uint16_t>(creature + Game::Offset::CreatureHighPriorityBody);
					if (fate == Fate::Prison) marks |= bit;
					else if (fate == Fate::Graveyard) marks &= static_cast<std::uint16_t>(~bit);
					Store<std::uint16_t>(creature + Game::Offset::CreatureHighPriorityBody, marks);
					if (fate == Fate::Prison && toPrison != nullptr) toPrison->push_back(creature);
				});
			});
		}

		// The keeper's own knocked out creatures on its land that a worker may carry to a Lair: the second loop of the
		// worker search by tile (0x46D810) takes them, not held (+ 0x3B9 0), to their bed (+ 0x3B7) or a Lair with room.
		// Only when it has a Lair or the creature has a bed.
		std::vector<std::uint8_t*> OwnKnockedOut(const std::uint8_t* keeper, Map& map) {
			std::vector<std::uint8_t*> down;
			const std::uint16_t keeperTag = TagOf(keeper);
			const bool lair = RoomCount(keeper, RoomLair) > 0;
			ForEachCreature(keeper, [&](std::uint8_t* creature) {
				if (!Unconscious(creature) || !Placed(creature) || Load<std::uint16_t>(creature + CreatureHeldBy) != 0) return;
				if (!lair && Load<std::uint16_t>(creature + Game::Offset::CreatureBed) == 0) return;
				const std::int32_t x = TileX(creature);
				const std::int32_t y = TileY(creature);
				if (map.Inside(x, y) && map.Owner(x, y) == keeperTag) down.push_back(creature);
			});
			return down;
		}

		// Once a second: one worker (an Imp, or a Dwarf: any creature whose type has the worker flag, as the worker job
		// code 0x468520 runs for all of them) dropped beside the first body that needs one: the keeper's own knocked out
		// creatures first (to a Lair to heal), then Prison-bound enemies (heroes too), then dead bodies when there is a
		// Graveyard; unless a worker of the keeper is already within two tiles of it.
		void SendWorker(std::uint8_t* keeper, Captives& state, const std::vector<std::uint8_t*>& toPrison, bool graveyard, Map& map) {
			const std::uint16_t keeperTag = TagOf(keeper);
			std::vector<std::uint8_t*> bodies = OwnKnockedOut(keeper, map);
			const std::size_t ownDown = bodies.size();
			bodies.insert(bodies.end(), toPrison.begin(), toPrison.end());
			const std::size_t prisonBound = bodies.size();
			if (graveyard) {
				const auto holderTag = *reinterpret_cast<const std::uint16_t*>(Game::Resolve(Game::Address::DeadBodyListHolder));
				if (const auto* holder = Thing(holderTag); holder != nullptr) {
					int count = 0;
					for (std::uint16_t tag = Load<std::uint16_t>(holder + 0x12); tag != 0 && count < 4096; ++count) {
						auto* body = LiveThing(tag);
						if (body == nullptr) break;
						tag = Load<std::uint16_t>(body + 0x10);
						// As the Graveyard's search (0x46D41D): not carried (+ 0x132), its vtable + 0x74 test 0.
						if (Load<std::uint16_t>(body + 0x132) != 0) continue;
						using BodyTestFn = std::int32_t(__fastcall*)(std::uint8_t* body);
						const auto test = reinterpret_cast<BodyTestFn>((*reinterpret_cast<std::uintptr_t**>(body))[0x74 / sizeof(std::uintptr_t)]);
						if (test(body) != 0) continue;
						const std::int32_t x = TileX(body);
						const std::int32_t y = TileY(body);
						if (!map.Inside(x, y) || map.Owner(x, y) != keeperTag || map.RoomTypeAt(x, y) == RoomGraveyard) continue;
						bodies.push_back(body);
					}
				}
			}
			for (std::size_t i = 0; i < bodies.size(); ++i) {
				auto* body = bodies[i];
				const std::uint16_t tag = TagOf(body);
				if (const auto found = state.workerSentAt.find(tag); found != state.workerSentAt.end() && state.seconds - found->second < BodyWorkerSeconds) continue;
				const std::int32_t bx = Load<std::int32_t>(body + Game::Offset::ThingX);
				const std::int32_t by = Load<std::int32_t>(body + Game::Offset::ThingY);
				if (!map.DropTile(bx >> 12, by >> 12, keeperTag)) continue;
				bool covered = false;
				std::uint8_t* worker = nullptr;
				ForEachCreature(keeper, [&](std::uint8_t* creature) {
					if (covered || !IsWorker(creature) || !Placed(creature)) return;
					const std::int32_t dx = std::abs(Load<std::int32_t>(creature + Game::Offset::ThingX) - bx);
					const std::int32_t dy = std::abs(Load<std::int32_t>(creature + Game::Offset::ThingY) - by);
					if (dx <= 2 * 4096 && dy <= 2 * 4096) {
						covered = true;
						return;
					}
					if (worker == nullptr && CanFetch(keeper, creature)) worker = creature;
				});
				if (covered || worker == nullptr) continue;
				if (!MoveByHand(keeper, worker, bx + 0x400, by + 0x400)) continue;
				state.workerSentAt[tag] = state.seconds;
				if (i < ownDown) {
					static bool logged = false;
					LogOnce(logged, "a keeper dropped a worker beside one of its own knocked out creatures to take it to a Lair");
				}
				else if (i < prisonBound) {
					static bool logged = false;
					LogOnce(logged, "a keeper dropped a worker beside a knocked out enemy to take it to the Prison");
				}
				else {
					static bool logged = false;
					LogOnce(logged, "a keeper dropped a worker beside a dead body to take it to the Graveyard");
				}
				return;
			}
		}

		// Once a second: the keeper's prisoners. Half (by roll) are left to rot, half go to the Torture Chamber, one a
		// second. With none built but one it may build, those are healed when below half health and the planner builds a
		// Torture Chamber first. With none it may build, all are left to rot.
		void TendPrisoners(std::uint8_t* computer, std::uint8_t* keeper, Captives& state, Map& map) {
			const std::uint8_t number = NumberOf(keeper);
			tortureChamberWanted[number] = false;
			std::uint8_t* tortureRoom = FirstRoom(keeper, RoomTorture);
			const bool tortureAvailable = RoomState(keeper, RoomTorture) == Available;
			const bool torturePossible = tortureRoom != nullptr || tortureAvailable;
			const std::uint32_t turn = GameTurn();
			bool moved = false;
			bool waiting = false;
			std::uint8_t* hurt = nullptr;
			std::int64_t hurtShare = 0;
			std::unordered_set<std::uint16_t> seen;
			ForEachRoom(keeper, [&](std::uint8_t* room) {
				if (room[Game::Offset::RoomType] != RoomPrison) return;
				int count = 0;
				for (std::uint16_t tag = Load<std::uint16_t>(room + Game::Offset::RoomFirstCreature); tag != 0 && count < 256; ++count) {
					auto* creature = LiveThing(tag);
					if (creature == nullptr) break;
					tag = Load<std::uint16_t>(creature + Game::Offset::CreatureNextInRoom);
					if (!IsEnemyTag(keeper, Load<std::uint16_t>(creature + Game::Offset::CreatureOwner))) continue; // its own: the game's step
					const std::uint16_t own = TagOf(creature);
					seen.insert(own);
					auto found = state.prisonerRolls.find(own);
					if (found == state.prisonerRolls.end()) {
						found = state.prisonerRolls.emplace(own, Roll(Seed(map.world), own, number, 0x544F5254u)).first;
						static bool logged = false;
						LogOnce(logged, "a keeper has a new prisoner; its roll " + std::to_string(found->second) + (found->second < TortureChance
							? " sends it to the Torture Chamber" : " leaves it to rot") + " when the keeper can have one");
					}
					if (!torturePossible || found->second >= TortureChance) continue;
					if (tortureRoom == nullptr) {
						waiting = true;
						const std::int32_t most = CreatureMostHealth(creature);
						const std::int32_t health = Load<std::int32_t>(creature + Game::Offset::CreatureHealth);
						if (most > 0 && health > 0 && health * 2 < most) {
							const std::int64_t share = static_cast<std::int64_t>(health) * 1000000 / most;
							if (hurt == nullptr || share < hurtShare) {
								hurt = creature;
								hurtShare = share;
							}
						}
						continue;
					}
					// The prisoner step's own tests (0x5006D0) before it lifts one.
					if (moved || !Placed(creature) || InHand(keeper, creature)) continue;
					if (Load<std::uint16_t>(creature + CreatureSinceMoved) < 0x12D && turn > 300) continue;
					const std::int32_t s = Load<std::int32_t>(creature + Game::Offset::CreatureState);
					if (s == StateBeingLifted || s == 0xD1 || (s >= 0xFF && s <= 0x101) || !Liftable(keeper, creature)) continue;
					const std::int32_t x = Load<std::uint16_t>(tortureRoom + Game::Offset::RoomPlaceX) * 4096 + 0x900;
					const std::int32_t y = Load<std::uint16_t>(tortureRoom + Game::Offset::RoomPlaceY) * 4096 + 0x900;
					if (MoveByHand(keeper, creature, x, y)) {
						moved = true;
						static bool logged = false;
						LogOnce(logged, "a keeper took a prisoner from its Prison to its Torture Chamber");
					}
				}
			});
			for (auto it = state.prisonerRolls.begin(); it != state.prisonerRolls.end();) {
				if (seen.contains(it->first)) ++it;
				else it = state.prisonerRolls.erase(it);
			}
			if (!waiting) return;
			// The planner passes over every other available type, but only when the Torture Chamber is in its room order and is
			// not the type it passes over itself (else it would find nothing to build).
			bool inOrder = false;
			for (std::size_t i = 0; i < Game::Offset::ComputerRoomOrderCount; ++i) inOrder = inOrder || computer[Game::Offset::ComputerRoomOrder + i] == RoomTorture;
			if (tortureAvailable && inOrder && (computer[Game::Offset::ComputerPassedRoom] & 0x7F) != RoomTorture) {
				tortureChamberWanted[number] = true;
				static bool logged = false;
				LogOnce(logged, "a keeper with prisoners for torture and no Torture Chamber builds one first");
			}
			else {
				static bool logged = false;
				LogOnce(logged, std::string("a keeper wants a Torture Chamber but its planner cannot be steered to one (")
					+ (inOrder ? "it passes over that type" : "not in its room order") + ")");
			}
			if (hurt != nullptr && state.seconds % PrisonerHealSeconds == 0) {
				const auto result = ComputerKeepers::CastHeal(keeper, hurt);
				if (result == ComputerKeepers::HealResult::Cast) {
					static bool logged = false;
					LogOnce(logged, "a keeper with no Torture Chamber healed a prisoner kept for torture");
				}
				else if (result == ComputerKeepers::HealResult::Refused) {
					static bool logged = false;
					LogOnce(logged, "a keeper's Heal on a prisoner kept for torture was refused by the game's target rules");
				}
			}
		}

		// ---- The game's prisoner step runs with the level's prisoner choice off (+ 0x4B6 >> 28 & 3 = 0): it still sends the
		// keeper's own creatures from its Prison to a Lair; enemies are TendPrisoners' now.
		using PrisonerStepFn = std::uint32_t(__fastcall*)(std::uint8_t* computer, void* unused, std::uint32_t budget);
		PrisonerStepFn originalPrisonerStep = nullptr;
		std::uint32_t __fastcall PrisonerStepDetour(std::uint8_t* computer, void* unused, std::uint32_t budget) {
			auto* level = computer + Game::Offset::ComputerLevelFlags;
			const auto kept = Load<std::uint32_t>(level);
			Store<std::uint32_t>(level, kept & ~0x30000000u);
			const auto left = originalPrisonerStep(computer, unused, budget);
			Store<std::uint32_t>(level, kept);
			return left;
		}
	}

	namespace {
		// ---- A dig a mod asked for. The computer chooses its next job in the planner, called from its tick's state 0. A
		// waiting dig is started there in place of one choice, the way the planner starts its own dig to a neutral Portal:
		// state 7 (plan the dig, tagging tiles and bridging) with sub state 4 (then back to choosing), the target at + 0x72
		// and the start at + 0x76. The planner's own next choice is only put off until the dig is planned.
		constexpr std::uint32_t DigRequestSeconds = 60;
		constexpr std::uintptr_t ComputerTimer = 0x4;
		constexpr std::uintptr_t ComputerKeeper = 0xE;
		constexpr std::uintptr_t ComputerAreaLeft = 0x12;
		constexpr std::uintptr_t ComputerAreaTop = 0x16;
		constexpr std::uintptr_t ComputerAreaRight = 0x1A;
		constexpr std::uintptr_t ComputerAreaBottom = 0x1E;
		constexpr std::uintptr_t ComputerDigTarget = 0x72;
		constexpr std::uintptr_t ComputerDigFrom = 0x76;
		constexpr std::uintptr_t ComputerNextRoom = 0x98;
		constexpr std::uint32_t DigStateKept = 0xD1FFFFFD;
		constexpr std::uint32_t DigStateSet = 0x11C00000;
		struct DigRequest {
			std::int32_t x = 0;
			std::int32_t y = 0;
			std::uint32_t ticksLeft = 0;
		};
		std::array<DigRequest, 256> digRequests{};
		bool digRequestsReady = false;
		using PlannerFn = void(__fastcall*)(std::uint8_t* computer);
		PlannerFn originalPlanner = nullptr;
		bool StartRequestedDig(std::uint8_t* computer) {
			const auto* keeper = Load<const std::uint8_t*>(computer + ComputerKeeper);
			if (keeper == nullptr) return false;
			auto& request = digRequests[NumberOf(keeper)];
			if (request.ticksLeft == 0) return false;
			request.ticksLeft = 0;
			const std::int32_t x = request.x, y = request.y;
			if (x < Load<std::int32_t>(computer + ComputerAreaLeft) || x > Load<std::int32_t>(computer + ComputerAreaRight)
				|| y < Load<std::int32_t>(computer + ComputerAreaTop) || y > Load<std::int32_t>(computer + ComputerAreaBottom)) return false;
			Map map(Load<std::uint8_t*>(computer + Game::Offset::ComputerWorld));
			if (!map.Usable() || !map.Inside(x, y)) return false;
			// From its own open floor nearest the place (the first found of equals, the same on every machine).
			const auto keeperTag = TagOf(keeper);
			std::int32_t fromX = -1, fromY = -1, nearest = 0;
			for (std::int32_t ty = 0; ty < map.height; ++ty) {
				for (std::int32_t tx = 0; tx < map.width; ++tx) {
					if (map.Owner(tx, ty) != keeperTag || (map.Flags(tx, ty) & (TerrainSolid | TerrainWater | TerrainLava)) != 0) continue;
					const std::int32_t distance = (tx - x) * (tx - x) + (ty - y) * (ty - y);
					if (fromX >= 0 && distance >= nearest) continue;
					fromX = tx;
					fromY = ty;
					nearest = distance;
				}
			}
			if (fromX < 0 || nearest == 0) return false;
			Store<std::uint16_t>(computer + ComputerDigTarget, static_cast<std::uint16_t>(x));
			Store<std::uint16_t>(computer + ComputerDigTarget + 2, static_cast<std::uint16_t>(y));
			Store<std::uint16_t>(computer + ComputerDigFrom, static_cast<std::uint16_t>(fromX));
			Store<std::uint16_t>(computer + ComputerDigFrom + 2, static_cast<std::uint16_t>(fromY));
			Store<std::uint32_t>(computer + ComputerTimer, 0);
			Store<std::uint32_t>(computer, (Load<std::uint32_t>(computer) & DigStateKept) | DigStateSet);
			Logger::Debug("Computer keepers: player " + std::to_string(NumberOf(keeper)) + " digs from " + std::to_string(fromX) + "," + std::to_string(fromY)
				+ " to " + std::to_string(x) + "," + std::to_string(y) + " for a mod.");
			return true;
		}
		void __fastcall PlannerCall(std::uint8_t* computer) {
			if (!StartRequestedDig(computer)) originalPlanner(computer);
		}
		// ---- A job that never ends. A computer building a room (state 3, 0x4FD2B0) waits on each tile until it can build
		// there, and a dig waits for free dig marks, both with no limit: a tile its Imps never dig or claim (none left, no way
		// there, taken by another) stopped all its building and digging for the rest of the level. A job at the same tile for
		// JobStuckSeconds is ended the way the game ends one (state 4, then its next choice), looking another way next time.
		constexpr std::uint32_t JobStuckSeconds = 240;
		constexpr std::uint32_t ComputerResponseSlots = 0x3C0000;
		struct JobWatch {
			std::uint32_t state = 0;
			std::uint32_t target = 0;
			std::uint32_t at = 0;
			std::uint32_t seconds = 0;
		};
		std::array<JobWatch, 256> jobWatches{};
		// Once a second, after the computer's tick.
		void WatchJob(std::uint8_t* computer, const std::uint8_t* keeper, Map& map) {
			auto& watch = jobWatches[NumberOf(keeper)];
			const auto flags = Load<std::uint32_t>(computer);
			// Its jobs wait while it answers a threat.
			if ((flags & ComputerResponseSlots) != 0) return;
			const std::uint32_t state = flags >> 22 & 0xF;
			const auto target = Load<std::uint32_t>(computer + ComputerDigTarget);
			const auto at = Load<std::uint32_t>(computer + ComputerDigFrom);
			const bool job = state == 2 || state == 3 || (state >= 5 && state <= 7);
			if (!job || watch.state != state || watch.target != target || watch.at != at) {
				watch = { state, target, at, 0 };
				return;
			}
			if (++watch.seconds < JobStuckSeconds) return;
			watch = {};
			const std::int32_t x = static_cast<std::int32_t>(at & 0xFFFF), y = static_cast<std::int32_t>(at >> 16);
			std::string text = "Computer keepers: player " + std::to_string(NumberOf(keeper)) + " gives up a job that got nowhere for " + std::to_string(JobStuckSeconds)
				+ " seconds (state " + std::to_string(state) + ", room type " + std::to_string(computer[ComputerNextRoom] & 0x7F) + ", at tile " + std::to_string(x) + "," + std::to_string(y);
			if (map.Inside(x, y)) {
				const auto* owner = Thing(map.Owner(x, y));
				text += ": terrain " + std::to_string(map.Tile(x, y)[Game::Offset::TileTerrain]) + ", owner " + std::to_string(owner != nullptr ? NumberOf(owner) : 0)
					+ ", room " + std::to_string(map.RoomTypeAt(x, y));
			}
			int workers = 0, creatures = 0;
			for (const auto* creature = Thing(Load<std::uint16_t>(keeper + Game::Offset::PlayerFirstCreature) & Game::TagMask); creature != nullptr && creatures < 4096;
				creature = Thing(Load<std::uint16_t>(creature + Game::Offset::CreatureNextOwned) & Game::TagMask)) {
				++creatures;
				if (IsWorker(creature)) ++workers;
			}
			Logger::Debug(text + "; it has " + std::to_string(workers) + " workers of " + std::to_string(creatures) + " creatures).");
			// As the tick ends an unknown state (0x50122F), and the way it looks for a room's place (flags >> 8 & 3) turned.
			const std::uint32_t way = ((flags >> 8 & 3) + 1) & 3;
			Store<std::uint32_t>(computer + ComputerTimer, 0);
			Store<std::uint32_t>(computer, (flags & 0xFD3FFCFF) | 0x1000000 | way << 8);
		}
		// ---- A way through a blockade. When one of the keeper's rooms or creatures is walled off from its Dungeon Heart by
		// rock, earth, gold or its own walls (no way over open floor), the fewest tiles between them, BlockadeMostTiles at
		// most, are marked for digging; its Imps (or Dwarfs) do the rest. Never an enemy's wall, and never toward an enemy's land.
		constexpr std::uint32_t BlockadeCheckSeconds = 10;
		constexpr std::uint32_t BlockadeAgainSeconds = 60;
		constexpr std::uint8_t BlockadeMostTiles = 3;
		constexpr std::uint32_t TerrainImpenetrable = 0x2;
		constexpr std::uint32_t TerrainDiggable = 0x8;
		constexpr std::uint32_t ActionMarkDig = 0x28;
		constexpr std::uintptr_t PlayerBridge = 0x1105;
		constexpr std::uintptr_t BridgeFreeDigMarks = 0x4650;
		constexpr std::uint16_t DigMarksKept = 20; // the game's own room digging stops marking at this many free
		constexpr std::uintptr_t ComputerMarkTimer = 0x4F7;
		constexpr std::uint16_t MarkTimerTicks = 0xF0;
		std::array<std::uint32_t, 256> blockadeWaits{};
		void OpenBlockade(std::uint8_t* computer, std::uint8_t* keeper, std::uint32_t second, Map& map) {
			auto& wait = blockadeWaits[NumberOf(keeper)];
			if (wait > 0) --wait;
			if (wait > 0 || second % BlockadeCheckSeconds != 0) return;
			const auto* heart = FirstRoom(keeper, RoomHeart);
			const auto* bridge = Load<const std::uint8_t*>(keeper + PlayerBridge);
			if (heart == nullptr || bridge == nullptr || Load<std::uint16_t>(bridge + BridgeFreeDigMarks) <= DigMarksKept + BlockadeMostTiles) return;
			bool worker = false;
			ForEachCreature(keeper, [&](const std::uint8_t* creature) { worker = worker || (IsWorker(creature) && Placed(creature) && !Unconscious(creature)); });
			if (!worker) return;
			const auto keeperTag = TagOf(keeper);
			// How many tiles must be dug to come to each tile from the heart, and from where (a search that takes open tiles first).
			constexpr std::uint8_t Unreached = 0xFF;
			const auto tiles = static_cast<std::size_t>(map.width) * map.height;
			std::vector<std::uint8_t> digs(tiles, Unreached);
			std::vector<std::uint32_t> from(tiles, 0);
			std::array<std::vector<std::uint32_t>, BlockadeMostTiles + 1> open;
			const std::int32_t heartX = Load<std::uint16_t>(heart + Game::Offset::RoomPlaceX), heartY = Load<std::uint16_t>(heart + Game::Offset::RoomPlaceY);
			if (!map.Inside(heartX, heartY)) return;
			const auto start = static_cast<std::uint32_t>(heartY * map.width + heartX);
			digs[start] = 0;
			from[start] = start;
			open[0].push_back(start);
			for (std::uint8_t cost = 0; cost <= BlockadeMostTiles; ++cost) {
				for (std::size_t i = 0; i < open[cost].size(); ++i) {
					const auto at = open[cost][i];
					if (digs[at] != cost) continue;
					const auto x = static_cast<std::int32_t>(at % map.width), y = static_cast<std::int32_t>(at / map.width);
					constexpr std::int32_t Steps[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
					for (const auto& step : Steps) {
						const auto nx = x + step[0], ny = y + step[1];
						if (!map.Inside(nx, ny)) continue;
						const auto flags = map.Flags(nx, ny);
						if ((flags & (TerrainWater | TerrainLava)) != 0) continue;
						std::uint8_t next = cost;
						if ((flags & TerrainSolid) != 0) {
							const auto owner = map.Owner(nx, ny);
							if ((flags & TerrainDiggable) == 0 || (flags & TerrainImpenetrable) != 0 || (owner != keeperTag && IsEnemyTag(keeper, owner) && NumberOf(Thing(owner)) != 2)) continue;
							++next;
						}
						const auto to = static_cast<std::uint32_t>(ny * map.width + nx);
						if (next > BlockadeMostTiles || digs[to] <= next) continue;
						digs[to] = next;
						from[to] = at;
						open[next].push_back(to);
					}
				}
			}
			// The one that takes the fewest tiles: its rooms, then its creatures.
			std::uint8_t fewest = Unreached;
			std::uint32_t target = 0;
			std::string what;
			const auto consider = [&](std::int32_t x, std::int32_t y, const char* name) {
				if (!map.Inside(x, y) || (map.Flags(x, y) & TerrainSolid) != 0) return;
				const auto owner = map.Owner(x, y);
				if (owner != keeperTag && IsEnemyTag(keeper, owner) && NumberOf(Thing(owner)) != 2) return;
				const auto at = static_cast<std::uint32_t>(y * map.width + x);
				if (digs[at] == 0 || digs[at] >= fewest) return;
				fewest = digs[at];
				target = at;
				what = name;
			};
			ForEachRoom(keeper, [&](const std::uint8_t* room) {
				if (room != heart) consider(room[Game::Offset::RoomFirstTile], room[Game::Offset::RoomFirstTile + 1], "one of its rooms");
			});
			ForEachCreature(keeper, [&](const std::uint8_t* creature) {
				if (Placed(creature) && !Unconscious(creature) && Load<std::uint16_t>(creature + CreatureHeldBy) == 0) consider(TileX(creature), TileY(creature), "one of its creatures");
			});
			if (fewest == Unreached) return;
			wait = BlockadeAgainSeconds;
			std::string marked;
			for (auto at = target; at != start; at = from[at]) {
				const auto x = static_cast<std::int32_t>(at % map.width), y = static_cast<std::int32_t>(at / map.width);
				if ((map.Flags(x, y) & TerrainSolid) == 0) continue;
				// As the computer marks a room's tiles (0x4FD0B0 on): from and to the tile, the kind, the player's tag.
				const auto tile = static_cast<std::uint32_t>(x) | static_cast<std::uint32_t>(y) << 16;
				std::uint8_t action[0x20] = {};
				Store<std::uint32_t>(action + 0x0, tile);
				Store<std::uint32_t>(action + 0x4, tile);
				Store<std::uint32_t>(action + 0xC, ActionMarkDig);
				Store<std::uint16_t>(action + 0x10, keeperTag);
				reinterpret_cast<RunActionFn>(Game::Resolve(Game::Address::WorldRunAction))(map.world, nullptr, action);
				Store<std::uint16_t>(computer + ComputerMarkTimer, MarkTimerTicks);
				marked += (marked.empty() ? "" : " ") + std::to_string(x) + "," + std::to_string(y);
			}
			Logger::Debug("Computer keepers: player " + std::to_string(NumberOf(keeper)) + " digs through a blockade: " + what + " at "
				+ std::to_string(target % map.width) + "," + std::to_string(target / map.width) + " is cut off from its heart (marked " + marked + ").");
		}
		void InstallDigRequests() {
			// The call (rel32 -0x4A94) in "mov ecx, esi; call 0x4FC690; test dword [esi], 0x3C00000", and the planner's start.
			const auto call = Game::Resolve(Game::Address::ComputerPlannerCall);
			const auto planner = Game::Resolve(Game::Address::ComputerPlanner);
			originalPlanner = reinterpret_cast<PlannerFn>(planner);
			digRequestsReady = Memory::Matches(call - 2, { 0x8B, 0xCE, 0xE8, 0x6C, 0xB5, 0xFF, 0xFF, 0xF7, 0x06, 0x00, 0x00, 0xC0, 0x03 })
				&& Memory::Matches(planner, { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x40, 0x53, 0x56, 0x8B, 0xF1 })
				&& Memory::WriteCall(call, reinterpret_cast<const void*>(&PlannerCall));
			if (!digRequestsReady) Logger::Warning("Computer keepers: unexpected game code in the planner's call; mods cannot send computer keepers digging.");
		}
	}

	bool ComputerKeepers::RequestDig(const std::uint8_t* keeper, std::int32_t x, std::int32_t y) {
		if (!digRequestsReady || keeper == nullptr || x < 1 || y < 1) return false;
		digRequests[NumberOf(keeper)] = { x, y, DigRequestSeconds * TurnsPerSecond() };
		return true;
	}

	void ComputerKeepers::BeforeTick(std::uint8_t* computer, std::uint8_t* keeper) {
		if (!ready || computer == nullptr || keeper == nullptr) return;
		if (auto& request = digRequests[NumberOf(keeper)]; request.ticksLeft != 0) --request.ticksLeft;
		auto& defense = defenses[NumberOf(keeper)];
		// While defending, the computer casts no Call to Arms of its own (it casts only while this is 0) and starts no attack.
		if (defense.active) {
			auto* wait = computer + Game::Offset::ComputerAttackWait;
			if (Load<std::uint32_t>(wait) < 2) Store<std::uint32_t>(wait, 2);
		}
		if (++defense.ticks % TurnsPerSecond() != 0) return;
		++defense.seconds;
		DefendHeart(computer, keeper, defense);
	}

	void ComputerKeepers::AfterTick(std::uint8_t* computer, std::uint8_t* keeper) {
		if (!ready || computer == nullptr || keeper == nullptr) return;
		auto& state = captives[NumberOf(keeper)];
		Map map(Load<std::uint8_t*>(computer + Game::Offset::ComputerWorld));
		if (!map.Usable()) return;
		const bool prison = RoomCount(keeper, RoomPrison) > 0;
		const bool graveyard = RoomCount(keeper, RoomGraveyard) > 0;
		const bool second = ++state.ticks % TurnsPerSecond() == 0;
		std::vector<std::uint8_t*> toPrison;
		KeepMarks(keeper, state, prison, graveyard, map, second ? &toPrison : nullptr);
		if (!second) return;
		++state.seconds;
		WatchJob(computer, keeper, map);
		OpenBlockade(computer, keeper, state.seconds, map);
		// Rolls of creatures no longer knocked out (woken, dead, taken) are forgotten.
		for (auto it = state.knockedOutRolls.begin(); it != state.knockedOutRolls.end();) {
			const auto* creature = LiveThing(it->first);
			if (creature != nullptr && Unconscious(creature)) ++it;
			else it = state.knockedOutRolls.erase(it);
		}
		for (auto it = state.workerSentAt.begin(); it != state.workerSentAt.end();) {
			if (state.seconds - it->second >= BodyWorkerSeconds) it = state.workerSentAt.erase(it);
			else ++it;
		}
		SendWorker(keeper, state, toPrison, graveyard, map);
		TendPrisoners(computer, keeper, state, map);
	}

	bool ComputerKeepers::PassOverForTortureChamber(const std::uint8_t* keeper, std::uint32_t type) {
		if (!ready || keeper == nullptr) return false;
		return tortureChamberWanted[NumberOf(keeper)] && (type & 0xFF) != RoomTorture;
	}

	ComputerKeepers::HealResult ComputerKeepers::CastHeal(std::uint8_t* keeper, const std::uint8_t* creature, std::uint32_t* turnsLeft) {
		if (turnsLeft != nullptr) *turnsLeft = 0;
		if (keeper == nullptr || creature == nullptr || SpellState(keeper, HealSpell) != Available) return HealResult::NotAvailable;
		// As 0x4BBA40: the spell's data (world vtable + 0x110): recharge in game turns at + 0x3E, price at + 0x58; the turn it
		// was last cast at + 5 of the keeper's spell entry (0x11 bytes each from + 0x72, count + 0x6E, the id first).
		auto* world = *reinterpret_cast<std::uint8_t**>(Game::Resolve(Game::Address::WorldPointer));
		if (world == nullptr) return HealResult::NotAvailable;
		using SpellDataFn = const std::uint8_t*(__fastcall*)(std::uint8_t* world, void* unused, std::uint32_t spell);
		const auto spellData = reinterpret_cast<SpellDataFn>((*reinterpret_cast<std::uintptr_t**>(world))[Game::Offset::WorldGetSpellData / sizeof(std::uintptr_t)]);
		if (const auto* data = spellData(world, nullptr, HealSpell); data != nullptr) {
			const std::int32_t recharge = Load<std::int32_t>(data + 0x3E);
			const auto count = Load<std::int32_t>(keeper + Game::Offset::PlayerSpellCount);
			const auto* spells = Load<const std::uint8_t*>(keeper + Game::Offset::PlayerSpells);
			for (std::int32_t i = 0; spells != nullptr && i < count; ++i) {
				if (spells[i * 0x11] != HealSpell) continue;
				const auto last = Load<std::uint32_t>(spells + i * 0x11 + 5);
				const auto since = static_cast<std::int32_t>(GameTurn() - last);
				if (last != 0 && since < recharge) {
					if (turnsLeft != nullptr) *turnsLeft = static_cast<std::uint32_t>(recharge - since);
					return HealResult::Recharging;
				}
			}
			if (Load<std::int32_t>(keeper + Game::Offset::PlayerMana) < Load<std::int32_t>(data + 0x58)) return HealResult::TooLittleMana;
		}
		const std::uint16_t tag = TagOf(creature);
		if (reinterpret_cast<SpellOnCreatureFn>(Game::Resolve(Game::Address::SpellOnCreatureAllowed))(keeper, nullptr, HealSpell, tag, 0) == 0) return HealResult::Refused;
		return reinterpret_cast<SpellOnCreatureFn>(Game::Resolve(Game::Address::CastSpellOnCreature))(keeper, nullptr, HealSpell, tag, 0) != 0
			? HealResult::Cast : HealResult::Refused;
	}

	void ComputerKeepers::Clear() {
		defenses.clear();
		captives.clear();
		tortureChamberWanted.fill(false);
		digRequests.fill({});
		jobWatches.fill({});
		blockadeWaits.fill(0);
	}

	bool ComputerKeepers::Install() {
		// The game functions called, as the export has them (their first bytes). These are only called, never hooked here,
		// so an entry another module has hooked already (HookManager's "jmp rel32", E9, over those bytes: CoopHands hooks
		// PlayerTakeThing and PlayerHasThing, RoomRegistry PlayerRoomCount and PlayerRoomAvailability) is fine: calling it
		// runs that module's detour and then the game's code, as the game's own callers do.
		struct Entry { const char* name; std::uintptr_t address; std::vector<std::uint8_t> bytes; };
		const Entry entries[] = {
			{ "PlayerReadyToLift", Game::Address::PlayerReadyToLift, { 0x64, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x6A, 0xFF, 0x68, 0x08, 0xC6, 0x64, 0x00 } },
			{ "PlayerTakeThing", Game::Address::PlayerTakeThing, { 0x83, 0xEC, 0x0C, 0x33, 0xC0, 0x53, 0x55, 0x56, 0x57 } },
			{ "PlayerHasThing", Game::Address::PlayerHasThing, { 0x33, 0xD2, 0x33, 0xC0, 0x8A, 0x91, 0xBF, 0x01, 0x00, 0x00 } },
			{ "PlayerDropAt", Game::Address::PlayerDropAt, { 0x51, 0x53, 0x8B, 0xD9, 0x8A, 0x83, 0xBF, 0x01, 0x00, 0x00 } },
			{ "CreatureLiftableBy", Game::Address::CreatureLiftableBy, { 0x56, 0x8B, 0xF1, 0x57, 0x8B, 0x86, 0xE6, 0x03, 0x00, 0x00 } },
			{ "CreatureStateKind", Game::Address::CreatureStateKind, { 0x8B, 0x41, 0x10, 0x33, 0xD2, 0x8D, 0x04, 0x80 } },
			{ "SpellOnCreatureAllowed", Game::Address::SpellOnCreatureAllowed, { 0x53, 0x8B, 0x5C, 0x24, 0x08, 0x55, 0x8B, 0xE9 } },
			{ "CastSpellOnCreature", Game::Address::CastSpellOnCreature, { 0x83, 0xEC, 0x1C, 0x53, 0x8B, 0x5C, 0x24, 0x24 } },
			{ "WorldRunAction", Game::Address::WorldRunAction, { 0x53, 0x56, 0x57, 0x8B, 0xF9, 0x8B, 0x5C, 0x24, 0x10 } },
			{ "PlayerRoomAvailability", Game::Address::PlayerRoomAvailability, { 0x8B, 0x41, 0x56, 0x53, 0x8B, 0x5C, 0x24, 0x08 } },
			{ "PlayerRoomCount", Game::Address::PlayerRoomCount, { 0x33, 0xD2, 0x33, 0xC0, 0x66, 0x8B, 0x51, 0x36 } },
		};
		std::string failed;
		for (const auto& entry : entries) {
			const auto address = Game::Resolve(entry.address);
			if (Memory::Matches(address, entry.bytes)) continue;
			if (Memory::Matches(address, { 0xE9 })) {
				Logger::Debug(std::string("Computer keepers: ") + entry.name + " is hooked by another module; called through its hook.");
				continue;
			}
			failed += failed.empty() ? entry.name : std::string(", ") + entry.name;
		}
		if (!failed.empty()) {
			Logger::Warning("Computer keepers: unexpected game code in " + failed + "; heart defense and the new prisoner handling are off.");
			return false;
		}
		// sub esp, 0x20; lea eax, [esp+8]; push ebx; push ebp; push esi; mov esi, ecx; push edi; push eax
		const auto step = Game::Resolve(Game::Address::ComputerPrisonerStep);
		const bool hooked = Memory::Matches(step, { 0x83, 0xEC, 0x20, 0x8D, 0x44, 0x24, 0x08, 0x53, 0x55, 0x56, 0x8B, 0xF1, 0x57, 0x50 })
			&& HookManager::CreateHook(step, reinterpret_cast<void*>(&PrisonerStepDetour), reinterpret_cast<void**>(&originalPrisonerStep))
			&& HookManager::EnableHook(step);
		if (!hooked) {
			HookManager::RemoveHook(step);
			Logger::Warning("Computer keepers: unexpected game code in the prisoner step; heart defense and the new prisoner handling are off.");
			return false;
		}
		ready = true;
		InstallDigRequests();
		return true;
	}
}
