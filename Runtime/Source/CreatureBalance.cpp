#include "CreatureBalance.h"
#include "GameAddresses.h"
#include "HookManager.h"
#include "Logger.h"
#include "Memory.h"
#include "SessionOptions.h"
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace KeeperForge2 {
	namespace {
		using WorldCountFn = std::uint32_t(__fastcall*)(void* world, void* unused);
		using WorldTypeAtFn = std::uint8_t(__fastcall*)(void* world, void* unused, std::uint32_t index);
		using WorldDataFn = std::uint8_t*(__fastcall*)(void* world, void* unused, std::uint32_t type);
		using ShotAreaFn = void(__fastcall*)(std::uint8_t* shot, void* unused);
		using ShotDirectFn = void(__fastcall*)(std::uint8_t* shot, void* unused, void* target, std::uint32_t ownerTag);

		template<typename Fn> Fn WorldMethod(void* world, std::uintptr_t offset) {
			return reinterpret_cast<Fn>((*reinterpret_cast<std::uintptr_t**>(world))[offset / sizeof(std::uintptr_t)]);
		}

		// ---- slow-creatures-faster ----

		// What this machine last wrote into a type's speed, to tell its own value from the game's (the live data is copied
		// again at level load, but a saved game's load may find it as it was left).
		struct Raised {
			std::int32_t original;
			std::int32_t raised;
		};
		std::map<std::uint32_t, Raised> raisedWalk;
		std::map<std::uint32_t, Raised> raisedRun;

		// The value most types have (on a tie, the larger): the speed the slow ones are brought toward.
		std::int32_t MostCommon(const std::vector<std::int32_t>& values) {
			std::map<std::int32_t, int> counts;
			for (const auto value : values) if (value > 0) ++counts[value];
			std::int32_t best = 0;
			int bestCount = 0;
			for (const auto& [value, count] : counts) {
				if (count > bestCount || (count == bestCount && value > best)) { best = value; bestCount = count; }
			}
			return best;
		}

		// The game's own value of one speed field (undoing this machine's earlier raise when it is still there).
		std::int32_t OwnValue(std::map<std::uint32_t, Raised>& raised, std::uint32_t type, std::int32_t now) {
			const auto found = raised.find(type);
			if (found != raised.end() && found->second.raised == now) return found->second.original;
			return now;
		}

		void SetSpeeds(void* world) {
			if (world == nullptr) return;
			const bool on = SessionOptions::Get(SessionOption::SlowCreaturesFaster);
			const auto count = WorldMethod<WorldCountFn>(world, Game::Offset::WorldCreatureTypeCount)(world, nullptr);
			struct Type {
				std::uint32_t type;
				std::uint8_t* data;
				std::int32_t walk;
				std::int32_t run;
			};
			std::vector<Type> types;
			std::vector<std::int32_t> walks;
			std::vector<std::int32_t> runs;
			for (std::uint32_t index = 0; index < count; ++index) {
				const auto type = WorldMethod<WorldTypeAtFn>(world, Game::Offset::WorldCreatureTypeAt)(world, nullptr, index);
				auto* data = WorldMethod<WorldDataFn>(world, Game::Offset::WorldCreatureData)(world, nullptr, type);
				if (data == nullptr) continue;
				auto& walkField = *reinterpret_cast<std::int32_t*>(data + Game::Offset::CreatureDataWalkSpeed);
				auto& runField = *reinterpret_cast<std::int32_t*>(data + Game::Offset::CreatureDataRunSpeed);
				const auto walk = OwnValue(raisedWalk, type, walkField);
				const auto run = OwnValue(raisedRun, type, runField);
				types.push_back({ type, data, walk, run });
				walks.push_back(walk);
				runs.push_back(run);
			}
			raisedWalk.clear();
			raisedRun.clear();
			const auto usualWalk = MostCommon(walks);
			const auto usualRun = MostCommon(runs);
			int changed = 0;
			std::string list;
			for (const auto& type : types) {
				auto& walkField = *reinterpret_cast<std::int32_t*>(type.data + Game::Offset::CreatureDataWalkSpeed);
				auto& runField = *reinterpret_cast<std::int32_t*>(type.data + Game::Offset::CreatureDataRunSpeed);
				// Half of the difference to the usual speed; types at or above it keep their own.
				const auto walk = on && type.walk > 0 && type.walk < usualWalk ? type.walk + (usualWalk - type.walk) / 2 : type.walk;
				const auto run = on && type.run > 0 && type.run < usualRun ? type.run + (usualRun - type.run) / 2 : type.run;
				walkField = walk;
				runField = run;
				if (walk != type.walk) raisedWalk[type.type] = { type.walk, walk };
				if (run != type.run) raisedRun[type.type] = { type.run, run };
				if (walk != type.walk || run != type.run) {
					++changed;
					if (!list.empty()) list += ", ";
					list += std::to_string(type.type);
				}
			}
			if (on) {
				Logger::Info("Creature balance: " + std::to_string(changed) + " slower creature types are faster (types " + (list.empty() ? std::string("none") : list)
					+ "; usual walk " + std::to_string(usualWalk) + ", run " + std::to_string(usualRun) + " a game turn).");
			} else {
				Logger::Debug("Creature balance: creature speeds are the game's own (slow-creatures-faster off).");
			}
		}

		// ---- ranged-level-damage ----

		ShotAreaFn originalArea = nullptr;
		ShotDirectFn originalDirect = nullptr;
		// While one of the two runs with the damage changed (the area handlers may lead to a direct hit): never twice.
		bool scaling = false;
		bool rangedLogged = false;

		// The caster creature of a shot, or null (traps, keepers' spells, a creature gone since).
		std::uint8_t* Caster(const std::uint8_t* shot) {
			const auto tag = *reinterpret_cast<const std::uint16_t*>(shot + Game::Offset::ShotCastBy);
			if (tag == 0) return nullptr;
			if (Memory::Read<std::uint8_t>(Game::Resolve(Game::Address::ThingInUse) + tag) == 0) return nullptr;
			auto* thing = reinterpret_cast<std::uint8_t**>(Game::Resolve(Game::Address::ThingTable))[tag];
			if (thing == nullptr) return nullptr;
			if (*reinterpret_cast<const std::uintptr_t*>(thing) != Game::Resolve(Game::Address::CreatureVtable)) return nullptr;
			return thing;
		}

		// The shot's damage for its caster's level (as melee: level 1 the base, higher levels the settings' percent / 100).
		// Returns false when it stays as it is.
		bool ScaledDamage(std::uint8_t* shot, std::int32_t& damage) {
			if (scaling || !SessionOptions::Get(SessionOption::RangedLevelDamage)) return false;
			const auto* caster = Caster(shot);
			if (caster == nullptr) return false;
			const auto level = caster[Game::Offset::CreatureLevel];
			if (level <= 1 || level > 10) return false;
			const auto* settings = Memory::Read<const std::uint8_t*>(Game::Resolve(Game::Address::GlobalSettingsPointer));
			if (settings == nullptr) return false;
			const auto percent = *reinterpret_cast<const std::int16_t*>(settings + Game::Offset::SettingsLevelMeleePercent + level * 2);
			damage = *reinterpret_cast<const std::int32_t*>(shot + Game::Offset::ShotDamage);
			if (percent <= 0 || damage <= 0) return false;
			const auto scaled = static_cast<std::int32_t>(static_cast<std::int64_t>(damage) * percent / 100);
			if (scaled == damage) return false;
			if (!rangedLogged) {
				rangedLogged = true;
				Logger::Info("Creature balance: a level " + std::to_string(level) + " creature's shot does " + std::to_string(scaled) + " damage instead of "
					+ std::to_string(damage) + " (" + std::to_string(percent) + "%, ranged-level-damage; logged once).");
			}
			*reinterpret_cast<std::int32_t*>(shot + Game::Offset::ShotDamage) = scaled;
			return true;
		}

		void __fastcall AreaDetour(std::uint8_t* shot, void* unused) {
			std::int32_t damage = 0;
			if (shot == nullptr || !ScaledDamage(shot, damage)) { originalArea(shot, unused); return; }
			scaling = true;
			originalArea(shot, unused);
			scaling = false;
			*reinterpret_cast<std::int32_t*>(shot + Game::Offset::ShotDamage) = damage;
		}

		void __fastcall DirectDetour(std::uint8_t* shot, void* unused, void* target, std::uint32_t ownerTag) {
			std::int32_t damage = 0;
			if (shot == nullptr || !ScaledDamage(shot, damage)) { originalDirect(shot, unused, target, ownerTag); return; }
			scaling = true;
			originalDirect(shot, unused, target, ownerTag);
			scaling = false;
			*reinterpret_cast<std::int32_t*>(shot + Game::Offset::ShotDamage) = damage;
		}

		bool HookRanged() {
			const auto area = Game::Resolve(Game::Address::ShotAreaDamage);
			const auto direct = Game::Resolve(Game::Address::ShotDirectHit);
			if (!Memory::Matches(area, { 0x8B, 0x81, 0x25, 0x01, 0x00, 0x00, 0x33, 0xD2, 0x8A, 0x50, 0x6B, 0x8B, 0xC2, 0x83, 0xF8, 0x08, 0x77, 0x20 })
				|| !Memory::Matches(direct, { 0x53, 0x55, 0x8B, 0xE9, 0x56, 0x57, 0x8B, 0x85, 0x65, 0x01, 0x00, 0x00, 0x8B, 0x9D, 0x3D, 0x01, 0x00, 0x00 })) return false;
			if (!HookManager::CreateHook(area, reinterpret_cast<void*>(&AreaDetour), reinterpret_cast<void**>(&originalArea))
				|| !HookManager::CreateHook(direct, reinterpret_cast<void*>(&DirectDetour), reinterpret_cast<void**>(&originalDirect))
				|| !HookManager::EnableHook(area) || !HookManager::EnableHook(direct)) {
				HookManager::RemoveHook(area);
				HookManager::RemoveHook(direct);
				return false;
			}
			return true;
		}
	}

	void CreatureBalance::Install() {
		SessionOptions::OnWorldReady(&SetSpeeds);
		SessionOptions::OnLevelStart([] { rangedLogged = false; });
		if (HookRanged()) Logger::Debug("Creature balance: shots' damage by the caster's level is hooked.");
		else Logger::Warning("Creature balance: the shot damage code is not as expected; ranged-level-damage does nothing.");
	}
}
