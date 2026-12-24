#include "CreatureFlight.h"
#include "GameAddresses.h"
#include "HookManager.h"
#include "Logger.h"
#include "Memory.h"
#include <algorithm>
#include <cstring>
#include <vector>

namespace KeeperForge2 {
	namespace {
		// The flying creatures' tags (few, so a list).
		std::vector<std::uint16_t> flying;
		constexpr std::uint32_t CanFly = 0x2000;

		std::uint16_t TagOf(const std::uint8_t* creature) {
			std::uint16_t tag = 0;
			std::memcpy(&tag, creature + Game::Offset::ThingTag, sizeof(tag));
			return tag;
		}

		using IsFlyingFn = std::uint32_t(__fastcall*)(std::uint8_t* creature);
		IsFlyingFn originalIsFlying = nullptr;
		// For one of ours: the game's own answer with Can Fly set on its type for the call (the game runs on one thread, and the
		// flag is put back at once), so a creature asleep, knocked out or in a hand is still not in the air.
		std::uint32_t __fastcall IsFlyingDetour(std::uint8_t* creature) {
			const auto answer = originalIsFlying(creature);
			if (answer != 0 || creature == nullptr || flying.empty() || std::find(flying.begin(), flying.end(), TagOf(creature)) == flying.end()) return answer;
			auto* data = Memory::Read<std::uint8_t*>(reinterpret_cast<std::uintptr_t>(creature + Game::Offset::CreatureData));
			if (data == nullptr) return answer;
			std::uint32_t flags = 0;
			std::memcpy(&flags, data + Game::Offset::CreatureDataFlags, sizeof(flags));
			const auto with = flags | CanFly;
			std::memcpy(data + Game::Offset::CreatureDataFlags, &with, sizeof(with));
			const auto flies = originalIsFlying(creature);
			std::memcpy(data + Game::Offset::CreatureDataFlags, &flags, sizeof(flags));
			return flies;
		}
		bool Install() {
			static int state = 0;
			if (state != 0) return state > 0;
			const auto test = Game::Resolve(Game::Address::CreatureIsFlying);
			// push esi; mov esi, ecx; mov ecx, [esi + 0x370] (as IModGame::IsOnGround checks it)
			const bool hooked = Memory::Matches(test, { 0x56, 0x8B, 0xF1, 0x8B, 0x8E, 0x70, 0x03, 0x00, 0x00 })
				&& HookManager::CreateHook(test, reinterpret_cast<void*>(&IsFlyingDetour), reinterpret_cast<void**>(&originalIsFlying))
				&& HookManager::EnableHook(test);
			if (!hooked) {
				HookManager::RemoveHook(test);
				Logger::Warning("Creature flight: unexpected game code; mods cannot make creatures fly.");
			}
			state = hooked ? 1 : -1;
			return hooked;
		}
	}

	bool CreatureFlight::Set(std::uint16_t tag, bool on) {
		if (tag == 0) return false;
		if (on && !Install()) return false;
		const auto it = std::find(flying.begin(), flying.end(), tag);
		if (on && it == flying.end()) flying.push_back(tag);
		if (!on && it != flying.end()) flying.erase(it);
		return true;
	}
	bool CreatureFlight::Has(std::uint16_t tag) { return std::find(flying.begin(), flying.end(), tag) != flying.end(); }
	void CreatureFlight::Forget() { flying.clear(); }
	void CreatureFlight::Prune() {
		if (flying.empty()) return;
		const auto inUse = Game::Resolve(Game::Address::ThingInUse);
		const auto table = Game::Resolve(Game::Address::ThingTable);
		const auto creatureVtable = Game::Resolve(Game::Address::CreatureVtable);
		std::erase_if(flying, [&](std::uint16_t tag) {
			if (tag > Game::TagMask || Memory::Read<std::uint8_t>(inUse + tag) == 0) return true;
			const auto* thing = reinterpret_cast<const std::uint8_t* const*>(table)[tag];
			if (thing == nullptr || Memory::Read<std::uintptr_t>(reinterpret_cast<std::uintptr_t>(thing)) != creatureVtable) return true;
			std::int32_t list = 0;
			std::memcpy(&list, thing + Game::Offset::ThingList, sizeof(list));
			// A removed creature waits in the pool with its tag (its list is no longer 0).
			return list != 0;
		});
	}
}
