#include "CreatureSlide.h"
#include "GameAddresses.h"
#include "HookManager.h"
#include "Logger.h"
#include "Memory.h"
#include <algorithm>
#include <cstring>
#include <initializer_list>
#include <vector>

namespace KeeperForge2 {
	namespace {
		using CreatureFn = std::int32_t(__fastcall*)(std::uint8_t* creature);
		using LookFn = void(__fastcall*)(std::uint8_t* look);
		CreatureFn originalSkipsWalking = nullptr;
		LookFn originalLookAdvance = nullptr;
		// Those gliding in the coming turn (the turn being run, once it runs), and in the one before.
		std::vector<std::uint16_t> gliding;
		std::vector<std::uint16_t> glidedLast;
		constexpr std::size_t ThingTag = 0x4;
		// A thing's speed is moved by a 16th a turn (0x4B2030).
		constexpr std::int32_t SpeedPerUnit = 16;
		constexpr std::int32_t MostGlide = 2048;

		std::uint16_t TagOf(const std::uint8_t* creature) {
			std::uint16_t tag = 0;
			std::memcpy(&tag, creature + ThingTag, sizeof(tag));
			return tag;
		}
		void SetSpeed(std::uint8_t* creature, std::int32_t x, std::int32_t y) {
			std::memcpy(creature + Game::Offset::ThingVelocityX, &x, sizeof(x));
			std::memcpy(creature + Game::Offset::ThingVelocityY, &y, sizeof(y));
		}
		std::uint8_t* CreatureOfTag(std::uint16_t tag) {
			if (tag == 0 || tag > Game::TagMask || Memory::Read<std::uint8_t>(Game::Resolve(Game::Address::ThingInUse) + tag) == 0) return nullptr;
			auto* thing = reinterpret_cast<std::uint8_t* const*>(Game::Resolve(Game::Address::ThingTable))[tag];
			std::int32_t kind = -1;
			if (thing != nullptr) std::memcpy(&kind, thing + Game::Offset::ThingKind, sizeof(kind));
			return kind == 0 ? thing : nullptr;
		}

		std::int32_t __fastcall SkipsWalkingDetour(std::uint8_t* creature) {
			if (!gliding.empty() && std::ranges::find(gliding, TagOf(creature)) != gliding.end()) return 1;
			return originalSkipsWalking(creature);
		}
		void __fastcall LookAdvanceDetour(std::uint8_t* look) {
			if (!gliding.empty()) {
				// Every thing's look comes here; a creature's is one whose thing is in the table as itself.
				const auto* thing = look - Game::Offset::ThingLook;
				for (const auto tag : gliding) {
					if (CreatureOfTag(tag) != thing) continue;
					// The same frame again, so nothing is blended between two either.
					std::memcpy(look + Game::Offset::LookLastFrame, look + Game::Offset::LookFrame, sizeof(std::uint32_t));
					return;
				}
			}
			originalLookAdvance(look);
		}

		bool Hook(std::uintptr_t address, std::initializer_list<std::uint8_t> bytes, void* detour, void** original) {
			const auto target = Game::Resolve(address);
			if (Memory::Matches(target, bytes) && HookManager::CreateHook(target, detour, original) && HookManager::EnableHook(target)) return true;
			HookManager::RemoveHook(target);
			return false;
		}
		// At the first slide: most players have no mod that needs them.
		bool Ready() {
			static const bool ready = [] {
				const bool hooked = Hook(Game::Address::CreatureSkipsWalking, { 0x83, 0xB9, 0x5E, 0x02, 0x00, 0x00, 0x74, 0x75, 0x10 },
						reinterpret_cast<void*>(&SkipsWalkingDetour), reinterpret_cast<void**>(&originalSkipsWalking))
					&& Hook(Game::Address::ThingLookAdvance, { 0x56, 0x8B, 0xF1, 0x8B, 0x46, 0x28, 0x85, 0xC0, 0x74, 0x5A },
						reinterpret_cast<void*>(&LookAdvanceDetour), reinterpret_cast<void**>(&originalLookAdvance));
				if (!hooked) Logger::Warning("Creature slide: unexpected game code; creatures cannot slide.");
				return hooked;
			}();
			return ready;
		}
	}

	bool CreatureSlide::Add(std::uint8_t* creature, std::int32_t x, std::int32_t y) {
		if (creature == nullptr || !Ready()) return false;
		const auto tag = TagOf(creature);
		if (std::ranges::find(gliding, tag) == gliding.end()) gliding.push_back(tag);
		SetSpeed(creature, std::clamp(x, -MostGlide, MostGlide) * SpeedPerUnit, std::clamp(y, -MostGlide, MostGlide) * SpeedPerUnit);
		return true;
	}

	void CreatureSlide::BeforeCallbacks() {
		glidedLast.swap(gliding);
		gliding.clear();
	}

	void CreatureSlide::AfterCallbacks() {
		for (const auto tag : glidedLast) {
			if (std::ranges::find(gliding, tag) != gliding.end()) continue;
			// It has stopped gliding: what is left of its speed goes, so it walks on from where it is.
			if (auto* creature = CreatureOfTag(tag)) SetSpeed(creature, 0, 0);
		}
		glidedLast.clear();
	}

	void CreatureSlide::Forget() {
		gliding.clear();
		glidedLast.clear();
	}
}
