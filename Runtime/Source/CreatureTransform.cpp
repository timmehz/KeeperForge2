#include "CreatureTransform.h"
#include "CreatureRegistry.h"
#include "GameAddresses.h"
#include "Logger.h"
#include "Memory.h"
#include <algorithm>
#include <cstring>
#include <map>
#include <vector>

// [Scorpio, KeeperKlan Discord, 2026-12-19] Creatures turning into another type at a level, for mods (KeeperFX has it as
// GrowUp). Our own code: the game has no such thing, so a creature is swapped for a new one, made as the game makes a
// reborn creature (0x487C70: 0x4B78D0, then 0x48B120 once a level) and the old one taken off as the level editor deletes one.
namespace KeeperForge2 {
	namespace {
		struct Rule {
			std::uint8_t atLevel = 0;
			std::uint8_t into = 0;
			std::string mod;
		};
		// By the shared list's id of the type that changes.
		std::map<std::uint8_t, Rule> rules;
		bool warnedFailure = false;

		template<typename T> T Load(const std::uint8_t* at) {
			T value{};
			std::memcpy(&value, at, sizeof(T));
			return value;
		}
		std::uint8_t* Thing(std::uint16_t tag) {
			tag &= Game::TagMask;
			if (tag == 0) return nullptr;
			return reinterpret_cast<std::uint8_t* const*>(Game::Resolve(Game::Address::ThingTable))[tag];
		}
		std::uint8_t* World() { return *reinterpret_cast<std::uint8_t**>(Game::Resolve(Game::Address::WorldPointer)); }
		bool Possessed(std::uint16_t tag) {
			const auto* world = World();
			if (world == nullptr) return false;
			for (const auto* player = Thing(Load<std::uint16_t>(world + Game::Offset::WorldPlayers)); player != nullptr;
				player = Thing(Load<std::uint16_t>(player + Game::Offset::PlayerNext))) {
				if ((Load<std::uint16_t>(player + Game::Offset::PlayerPossessed) & Game::TagMask) == (tag & Game::TagMask)) return true;
			}
			return false;
		}
		// A creature's most hit points at its level, as 0x48B120 works them out: its type's health at level 1, else the
		// settings' percent for the level times it / 100.
		std::int64_t MostHealth(const std::uint8_t* creature) {
			const auto* data = Load<const std::uint8_t*>(creature + Game::Offset::CreatureData);
			if (data == nullptr) return 0;
			const std::int64_t health = Load<std::uint16_t>(data + Game::Offset::CreatureDataHealth);
			const auto level = creature[Game::Offset::CreatureLevel];
			if (level <= 1) return health;
			const auto settings = Memory::Read<std::uintptr_t>(Game::Resolve(Game::Address::GlobalSettingsPointer));
			if (settings == 0) return health;
			const auto percent = Memory::Read<std::int16_t>(settings + Game::Offset::SettingsLevelHealthPercent + level * 2u);
			return percent > 0 ? health * percent / 100 : health;
		}
		// Whether the creature can be swapped now: on the map, not possessed, not held in a prison and alive. One that is not
		// is tried again at the next turn.
		bool Free(const ModCreature& creature) {
			const auto* thing = Thing(creature.tag);
			if (thing == nullptr || creature.health <= 0) return false;
			if (Load<std::int32_t>(thing + Game::Offset::ThingPlaced) == Game::Offset::ThingPlacedNowhere) return false;
			if (Load<std::uint16_t>(thing + Game::Offset::CreaturePrisonHolder) != 0) return false;
			return !Possessed(creature.tag);
		}
	}

	bool CreatureTransform::Add(std::uint8_t from, std::uint8_t atLevel, std::uint8_t into, const std::string& mod) {
		const std::string what = "Creature transform: " + mod + " asked for type " + std::to_string(from) + " to become type " + std::to_string(into)
			+ " at level " + std::to_string(atLevel) + ", ";
		if (from == 0 || into == 0 || from == into) {
			Logger::Warning(what + "which is not two different creature types; it is left out.");
			return false;
		}
		if (atLevel < 1 || atLevel > 10) {
			Logger::Warning(what + "and levels go from 1 to 10; it is left out.");
			return false;
		}
		if (const auto have = rules.find(from); have != rules.end()) {
			Logger::Warning(what + "but " + have->second.mod + " already turns it into type " + std::to_string(have->second.into) + "; it is left out.");
			return false;
		}
		// Following what each type becomes from `into`: back at `from` would make creatures turn forever.
		std::uint8_t next = into;
		for (std::size_t steps = 0; steps <= rules.size(); ++steps) {
			if (next == from) {
				Logger::Warning(what + "and that leads back to type " + std::to_string(from) + ", so creatures would keep turning; it is left out.");
				return false;
			}
			const auto found = rules.find(next);
			if (found == rules.end()) break;
			next = found->second.into;
		}
		rules[from] = Rule{ atLevel, into, mod };
		Logger::Info(what + "set.");
		return true;
	}

	void CreatureTransform::BeforeGameTurn(IModGame& game) {
		if (rules.empty() || !game.InLevel()) return;
		// The rules by the ids of the creature list the game read (an added type has another id in a level with types of its own).
		std::map<std::uint8_t, Rule> live;
		for (const auto& [from, rule] : rules) {
			const auto levelFrom = CreatureRegistry::LevelType(from);
			const auto levelInto = CreatureRegistry::LevelType(rule.into);
			if (levelFrom != 0 && levelInto != 0) live[levelFrom] = Rule{ rule.atLevel, levelInto, rule.mod };
		}
		// Found first: making and taking off creatures changes the lists being walked.
		std::vector<ModCreature> due;
		struct Search {
			const std::map<std::uint8_t, Rule>* live;
			std::vector<ModCreature>* due;
		} search{ &live, &due };
		game.ForEachCreature(0, [](const ModCreature& creature, void* context) {
			auto& found = *static_cast<Search*>(context);
			const auto rule = found.live->find(creature.type);
			if (rule != found.live->end() && creature.level >= rule->second.atLevel) found.due->push_back(creature);
		}, &search);
		const auto levelUp = Game::Resolve(Game::Address::CreatureLevelUp);
		// mov eax, fs:[0]; push -1
		static const bool levelUpUsable = Memory::Matches(levelUp, { 0x64, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x6A, 0xFF });
		for (const auto& creature : due) {
			if (!Free(creature)) continue;
			const auto& rule = live[creature.type];
			auto* old = Thing(creature.tag);
			const auto oldMost = MostHealth(old);
			const auto made = game.AddCreature(rule.into, creature.owner, creature.x, creature.y);
			auto* fresh = Thing(made);
			if (made == 0 || fresh == nullptr) {
				if (!warnedFailure) Logger::Warning("Creature transform: a type " + std::to_string(rule.into) + " creature could not be made (the most the level holds, "
					"or no such type); the creature is left as it is and tried again at the next turn. Said once.");
				warnedFailure = true;
				continue;
			}
			// Up to the old one's level, a level at a time as the game raises reborn creatures (each with its effect).
			if (levelUpUsable) {
				using LevelUpFn = std::uint8_t(__fastcall*)(std::uint8_t* creature);
				for (std::uint8_t level = fresh[Game::Offset::CreatureLevel]; level < creature.level; ++level) {
					if (reinterpret_cast<LevelUpFn>(levelUp)(fresh) <= level) break;
				}
			}
			// The same share of its health.
			const auto newMost = MostHealth(fresh);
			if (oldMost > 0 && newMost > 0) {
				const auto health = static_cast<std::int32_t>(std::clamp<std::int64_t>(creature.health * newMost / oldMost, 1, newMost));
				std::memcpy(fresh + Game::Offset::CreatureHealth, &health, sizeof(health));
			}
			if (!game.RemoveCreature(creature.tag)) {
				// Never two: the new one goes again.
				game.RemoveCreature(made);
				continue;
			}
			Logger::Info("Creature transform: player " + std::to_string(creature.owner) + "'s level " + std::to_string(creature.level) + " type "
				+ std::to_string(creature.type) + " became type " + std::to_string(rule.into) + " (" + rule.mod + ").");
		}
	}
}
