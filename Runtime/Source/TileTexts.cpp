#include "TileTexts.h"
#include "GameAddresses.h"
#include "HookManager.h"
#include "Logger.h"
#include "Memory.h"
#include <Windows.h>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace KeeperForge2 {
	namespace {
		struct Callback {
			const void* owner = nullptr;
			std::string modName;
			ModTileTextFn function = nullptr;
			void* context = nullptr;
			bool failed = false;
		};
		std::vector<Callback> callbacks;
		// Both write into the same wide text and say whether there is one.
		using HoverTextFn = std::int32_t(__fastcall*)(std::uint8_t* interfaceObject);
		HoverTextFn originalLine = nullptr;
		HoverTextFn originalName = nullptr;
		// The game's own callers give 0x200.
		constexpr int MostCharacters = 0x1FF;

		template<typename T> T Load(const std::uint8_t* at) {
			T value{};
			std::memcpy(&value, at, sizeof(T));
			return value;
		}
		// Whether the text just written is about the tile itself, not about a room or something standing there. The game keeps
		// what it was about: the tag of a thing or room, or x + y + 1 for a tile.
		bool AboutTile(const std::uint8_t* interfaceObject, std::int32_t x, std::int32_t y) {
			const auto subject = Load<std::uint16_t>(interfaceObject + Game::Offset::InterfaceHoverSubject);
			if (x < 0 || y < 0 || subject != static_cast<std::uint16_t>(x + y + 1)) return false;
			auto* world = Memory::Read<std::uint8_t*>(Game::Resolve(Game::Address::WorldPointer));
			if (world == nullptr) return false;
			using TileAtFn = const std::uint8_t*(__fastcall*)(void* world, void* unused, std::int32_t x, std::int32_t y);
			const auto tileAt = Memory::Read<TileAtFn>(Load<std::uintptr_t>(world) + Game::Offset::WorldTileAt);
			const auto* tile = tileAt(world, nullptr, x, y);
			if (tile == nullptr || (tile[Game::Offset::TileSeen] & Game::Offset::TileSeenBit) == 0) return false;
			if ((Load<std::uint16_t>(tile + Game::Offset::TileRoom) & Game::TagMask) != 0) return false;
			// A creature, object, door or trap whose tag happens to be that number.
			constexpr std::int32_t FirstThingKind = 2;
			constexpr std::int32_t LastThingKind = 7;
			const auto* under = interfaceObject + Game::Offset::InterfaceUnderHand;
			const auto kind = Load<std::int32_t>(under + Game::Offset::UnderHandKind);
			return kind < FirstThingKind || kind > LastThingKind || Load<std::uint16_t>(under + Game::Offset::UnderHandTag) != subject;
		}
		void Replace(const std::uint8_t* interfaceObject, const char* ModTileText::* which) {
			const auto* under = interfaceObject + Game::Offset::InterfaceUnderHand;
			const auto x = Load<std::int32_t>(under + Game::Offset::UnderHandTileX);
			const auto y = Load<std::int32_t>(under + Game::Offset::UnderHandTileY);
			if (!AboutTile(interfaceObject, x, y)) return;
			for (auto& callback : callbacks) {
				if (callback.failed) continue;
				ModTileText text;
				try {
					callback.function(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y), text, callback.context);
				}
				catch (...) {
					callback.failed = true;
					Logger::ErrorAndContinue("Tile texts: " + callback.modName + "'s callback failed; it is not called again.");
					continue;
				}
				const char* own = text.*which;
				if (own == nullptr || *own == 0) continue;
				wchar_t wide[MostCharacters + 1] = {};
				if (MultiByteToWideChar(CP_UTF8, 0, own, -1, wide, MostCharacters) == 0) continue;
				std::memcpy(reinterpret_cast<void*>(Game::Resolve(Game::Address::HoverText)), wide, sizeof(wide));
				return;
			}
		}
		std::int32_t __fastcall LineDetour(std::uint8_t* interfaceObject) {
			const auto result = originalLine(interfaceObject);
			if (result != 0) Replace(interfaceObject, &ModTileText::description);
			return result;
		}
		std::int32_t __fastcall NameDetour(std::uint8_t* interfaceObject) {
			const auto result = originalName(interfaceObject);
			if (result != 0) Replace(interfaceObject, &ModTileText::name);
			return result;
		}
		void InstallHooks() {
			static bool tried = false;
			if (tried) return;
			tried = true;
			const auto line = Game::Resolve(Game::Address::HoverLine);
			const auto name = Game::Resolve(Game::Address::HoverName);
			// push ebx, ebp, esi; mov esi, ecx; push edi; mov eax, [esi + 0x1084] (both start alike)
			const std::vector<std::uint8_t> bytes = { 0x53, 0x55, 0x56, 0x8B, 0xF1, 0x57, 0x8B, 0x86, 0x84, 0x10, 0x00, 0x00 };
			const bool hooked = Memory::Matches(line, bytes) && Memory::Matches(name, bytes)
				&& HookManager::CreateHook(line, reinterpret_cast<void*>(&LineDetour), reinterpret_cast<void**>(&originalLine))
				&& HookManager::CreateHook(name, reinterpret_cast<void*>(&NameDetour), reinterpret_cast<void**>(&originalName))
				&& HookManager::EnableHook(line) && HookManager::EnableHook(name);
			if (hooked) return;
			HookManager::RemoveHook(line);
			HookManager::RemoveHook(name);
			Logger::Warning("Tile texts: unexpected game code; mods cannot change what is said about tiles.");
		}
	}

	void TileTexts::Add(const void* owner, const char* modName, ModTileTextFn callback, void* context) {
		if (callback == nullptr) return;
		InstallHooks();
		callbacks.push_back({ owner, modName != nullptr ? modName : "", callback, context });
	}

	void TileTexts::Remove(const void* owner) {
		std::erase_if(callbacks, [owner](const Callback& callback) { return callback.owner == owner; });
	}
}
