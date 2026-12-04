#include "ModTextures.h"
#include "GameAddresses.h"
#include "HookManager.h"
#include "Logger.h"
#include "Memory.h"
#include "WildcardMatch.h"
#include <algorithm>
#include <cstring>
#include <exception>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace KeeperForge2 {
	namespace {
		template<typename T> T Load(const std::uint8_t* at) { T value{}; std::memcpy(&value, at, sizeof(T)); return value; }

		// docs/game/mod-textures.md. A texture handle: + 0 its surface (null until loaded), + 0x24 its number in the texture
		// names (0xC bytes each, the name first), + 0x3C flags whose low 3 bits are its size level (the load names the
		// cached copy "<name>MM<level>").
		constexpr std::uintptr_t HandleNumber = 0x24;
		constexpr std::uintptr_t HandleFlags = 0x3C;
		constexpr std::uint32_t HandleLevelMask = 7;
		constexpr std::size_t TextureNameBytes = 0xC;
		// Surfaces: + 0 vtable (+ 0x18 lock, + 0x1C unlock), + 4 width, + 8 height, + 0xC pitch (set by the lock), + 0x10 the
		// pixel format (+ 8 bytes a pixel, + 0x1C to + 0x28 red, green, blue and alpha masks).
		constexpr std::uintptr_t SurfaceWidth = 0x4;
		constexpr std::uintptr_t SurfaceHeight = 0x8;
		constexpr std::uintptr_t SurfacePitch = 0xC;
		constexpr std::uintptr_t SurfaceFormat = 0x10;
		constexpr std::uintptr_t SurfaceLock = 0x18;
		constexpr std::uintptr_t SurfaceUnlock = 0x1C;
		constexpr std::uintptr_t FormatBytesPerPixel = 0x8;
		constexpr std::uintptr_t FormatMasks = 0x1C;
		// The scaler's work surfaces (pointers at SurfaceScaler + 1 and + 5): what is painted there is painted again into the
		// cache, and changed then.
		constexpr std::uintptr_t ScalerFirstSurface = 0x1;
		constexpr std::uintptr_t ScalerSecondSurface = 0x5;
		// Larger than the game's textures can be (255 a side), so a wrong surface is not read.
		constexpr std::int32_t MaxSide = 1024;
		constexpr std::size_t MaxLoggedChanges = 200;

		using PaintFn = void(__fastcall*)(std::uint8_t* destination, void* unused, std::uint8_t* source, std::int32_t x, std::int32_t y);
		using HandleLoadFn = void(__fastcall*)(std::uint8_t* handle);
		using LockFn = std::uint8_t*(__fastcall*)(void* surface, void* unused);
		using UnlockFn = void(__fastcall*)(void* surface, void* unused, void* pixels);
		PaintFn originalPaint = nullptr;
		HandleLoadFn originalHandleLoad = nullptr;
		bool installed = false;
		ModTextures::AfterPaintFn keeperRecolor = nullptr;

		struct Callback {
			const void* owner = nullptr;
			std::string modName;
			std::string pattern;
			ModTextureFn function = nullptr;
			void* context = nullptr;
			bool failed = false;
		};
		// Recursive: a callback may ask for more textures.
		std::recursive_mutex lock;
		std::vector<Callback> callbacks;
		// Each loaded surface's handle, noted at each load; checked again (the handle's surface) before it is used.
		std::unordered_map<const std::uint8_t*, std::uint8_t*> surfaceHandles;
		std::set<std::pair<std::string, std::string>> logged;

		struct Channel {
			std::uint32_t mask = 0;
			std::uint32_t shift = 0;
			std::uint32_t maximum = 0;
			explicit Channel(std::uint32_t m) : mask(m) {
				if (mask == 0) return;
				while (((mask >> shift) & 1) == 0) ++shift;
				maximum = mask >> shift;
			}
			std::uint8_t Get(std::uint32_t pixel, std::uint8_t none) const {
				if (maximum == 0) return none;
				return static_cast<std::uint8_t>((((pixel & mask) >> shift) * 255 + maximum / 2) / maximum);
			}
			std::uint32_t Put(std::uint8_t value) const {
				if (maximum == 0) return 0;
				return (((static_cast<std::uint32_t>(value) * maximum + 127) / 255) << shift) & mask;
			}
		};

		const char* TextureName(const std::uint8_t* handle) {
			const auto* names = Memory::Read<const std::uint8_t*>(Game::Resolve(Game::Address::TextureNames));
			if (names == nullptr) return nullptr;
			const auto number = Load<std::int32_t>(handle + HandleNumber);
			if (number < 0) return nullptr;
			return Load<const char*>(names + static_cast<std::size_t>(number) * TextureNameBytes);
		}

		void __fastcall HandleLoadDetour(std::uint8_t* handle) {
			originalHandleLoad(handle);
			if (handle == nullptr) return;
			const auto* surface = Load<const std::uint8_t*>(handle);
			if (surface == nullptr) return;
			std::lock_guard guard(lock);
			if (!callbacks.empty()) surfaceHandles[surface] = handle;
		}

		// The mods' callbacks for the texture just painted at x, y of destination.
		void RunMods(std::uint8_t* destination, std::uint8_t* source, std::int32_t x, std::int32_t y) {
			std::lock_guard guard(lock);
			if (callbacks.empty()) return;
			const auto found = surfaceHandles.find(source);
			if (found == surfaceHandles.end()) return;
			const auto* handle = found->second;
			if (Load<const std::uint8_t*>(handle) != source) {
				surfaceHandles.erase(found);
				return;
			}
			const char* name = TextureName(handle);
			if (name == nullptr || *name == 0) return;
			std::vector<std::size_t> matching;
			for (std::size_t at = 0; at < callbacks.size(); ++at) {
				if (!callbacks[at].failed && WildcardMatch(callbacks[at].pattern.c_str(), name)) matching.push_back(at);
			}
			if (matching.empty()) return;

			const auto width = Load<std::int32_t>(source + SurfaceWidth);
			const auto height = Load<std::int32_t>(source + SurfaceHeight);
			if (width <= 0 || height <= 0 || width > MaxSide || height > MaxSide) return;
			const auto* vtable = Load<const std::uint8_t*>(destination);
			const auto* format = Load<const std::uint8_t*>(destination + SurfaceFormat);
			if (vtable == nullptr || format == nullptr) return;
			const auto bytes = Load<std::int32_t>(format + FormatBytesPerPixel);
			if (bytes != 2 && bytes != 4) return;
			if (x < 0 || y < 0 || x + width > Load<std::int32_t>(destination + SurfaceWidth) || y + height > Load<std::int32_t>(destination + SurfaceHeight)) return;
			const Channel channels[4] = { Channel(Load<std::uint32_t>(format + FormatMasks)), Channel(Load<std::uint32_t>(format + FormatMasks + 4)),
				Channel(Load<std::uint32_t>(format + FormatMasks + 8)), Channel(Load<std::uint32_t>(format + FormatMasks + 12)) };
			auto* pixels = reinterpret_cast<LockFn>(Load<std::uintptr_t>(vtable + SurfaceLock))(destination, nullptr);
			if (pixels == nullptr) return;
			const auto pitch = Load<std::int32_t>(destination + SurfacePitch);
			const auto at = [&](std::int32_t column, std::int32_t row) {
				return pixels + static_cast<std::ptrdiff_t>(y + row) * pitch + static_cast<std::ptrdiff_t>(x + column) * bytes;
			};
			std::vector<std::uint8_t> rgba(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4);
			for (std::int32_t row = 0; row < height; ++row) {
				for (std::int32_t column = 0; column < width; ++column) {
					std::uint32_t pixel = 0;
					std::memcpy(&pixel, at(column, row), static_cast<std::size_t>(bytes));
					auto* out = rgba.data() + (static_cast<std::size_t>(row) * static_cast<std::size_t>(width) + static_cast<std::size_t>(column)) * 4;
					for (int c = 0; c < 4; ++c) out[c] = channels[c].Get(pixel, 255);
				}
			}
			const auto original = rgba;
			ModTexture texture;
			texture.name = name;
			texture.width = static_cast<std::uint32_t>(width);
			texture.height = static_cast<std::uint32_t>(height);
			texture.level = Load<std::uint32_t>(handle + HandleFlags) & HandleLevelMask;
			texture.pixels = rgba.data();
			for (const auto index : matching) {
				// A copy: a callback may ask for more textures, which can move the list.
				const Callback callback = callbacks[index];
				bool failed = false;
				try {
					callback.function(texture, callback.context);
				}
				catch (const std::exception& error) {
					failed = true;
					Logger::ErrorAndContinue("Mod textures: " + callback.modName + "'s texture callback failed (" + error.what() + "); it is not called again.");
				}
				catch (...) {
					failed = true;
					Logger::ErrorAndContinue("Mod textures: " + callback.modName + "'s texture callback failed; it is not called again.");
				}
				if (failed) callbacks[index].failed = true;
				if (logged.size() < MaxLoggedChanges && logged.insert({ callback.modName, name }).second) {
					Logger::Debug("Mod textures: " + callback.modName + " is given " + name + " (" + callback.pattern + ", " + std::to_string(width) + "x"
						+ std::to_string(height) + ", " + std::to_string(bytes * 8) + " bits a pixel).");
				}
			}
			if (rgba != original) {
				for (std::int32_t row = 0; row < height; ++row) {
					for (std::int32_t column = 0; column < width; ++column) {
						const auto* in = rgba.data() + (static_cast<std::size_t>(row) * static_cast<std::size_t>(width) + static_cast<std::size_t>(column)) * 4;
						std::uint32_t pixel = 0;
						std::memcpy(&pixel, at(column, row), static_cast<std::size_t>(bytes));
						// Bits outside the four masks are kept as they were.
						std::uint32_t kept = pixel;
						for (const auto& channel : channels) kept &= ~channel.mask;
						std::uint32_t value = kept;
						for (int c = 0; c < 4; ++c) value |= channels[c].Put(in[c]);
						std::memcpy(at(column, row), &value, static_cast<std::size_t>(bytes));
					}
				}
			}
			reinterpret_cast<UnlockFn>(Load<std::uintptr_t>(vtable + SurfaceUnlock))(destination, nullptr, pixels);
		}

		void __fastcall PaintDetour(std::uint8_t* destination, void* unused, std::uint8_t* source, std::int32_t x, std::int32_t y) {
			originalPaint(destination, unused, source, x, y);
			if (destination == nullptr || source == nullptr) return;
			const auto scaler = Game::Resolve(Game::Address::SurfaceScaler);
			if (destination == Memory::Read<std::uint8_t*>(scaler + ScalerFirstSurface) || destination == Memory::Read<std::uint8_t*>(scaler + ScalerSecondSurface)) return;
			if (keeperRecolor != nullptr) keeperRecolor(destination, source, x, y);
			RunMods(destination, source, x, y);
		}

		bool Hook(std::uintptr_t target, void* detour, void** original) {
			if (HookManager::CreateHook(target, detour, original) && HookManager::EnableHook(target)) return true;
			HookManager::RemoveHook(target);
			return false;
		}
	}

	void ModTextures::Install() {
		const auto paint = Game::Resolve(Game::Address::EngineSurfacePaint);
		if (!Memory::Matches(paint, { 0x83, 0xEC, 0x08, 0x53, 0x8B, 0x5C, 0x24, 0x10, 0x55 })
			|| !Hook(paint, reinterpret_cast<void*>(&PaintDetour), reinterpret_cast<void**>(&originalPaint))) {
			originalPaint = nullptr;
			Logger::Warning("Mod textures: unexpected code at the texture painting; keeper colors on claimed floors and mods' texture changes are off.");
			return;
		}
		// The paint hook stays for KeeperColors even without this one; mods get nothing without knowing which texture is painted.
		const auto load = Game::Resolve(Game::Address::TextureHandleLoad);
		if (!Memory::Matches(load, { 0x81, 0xEC, 0x08, 0x01, 0x00, 0x00, 0x53, 0x56, 0x8B, 0xF1, 0x57, 0x83, 0x3E, 0x00 })
			|| !Hook(load, reinterpret_cast<void*>(&HandleLoadDetour), reinterpret_cast<void**>(&originalHandleLoad))) {
			Logger::Warning("Mod textures: unexpected code at the texture loading; mods' texture changes are off.");
			return;
		}
		installed = true;
	}

	bool ModTextures::IsInstalled() { return installed; }

	void ModTextures::SetKeeperRecolor(AfterPaintFn function) { keeperRecolor = function; }

	void ModTextures::GamePaint(std::uint8_t* destination, std::uint8_t* source, std::int32_t x, std::int32_t y) {
		if (originalPaint != nullptr) originalPaint(destination, nullptr, source, x, y);
		else reinterpret_cast<PaintFn>(Game::Resolve(Game::Address::EngineSurfacePaint))(destination, nullptr, source, x, y);
	}

	bool ModTextures::Add(const void* owner, const char* modName, const char* pattern, ModTextureFn callback, void* context) {
		const std::string name = modName != nullptr ? modName : "";
		if (pattern == nullptr || *pattern == 0 || callback == nullptr) {
			Logger::Warning("Mod textures: " + name + " asked for textures with no name pattern or no callback.");
			return false;
		}
		if (!installed) {
			Logger::Warning("Mod textures: " + name + " asked for textures \"" + pattern + "\", but texture changes are off (see the start-up log).");
			return false;
		}
		std::lock_guard guard(lock);
		callbacks.push_back({ owner, name, pattern, callback, context, false });
		Logger::Debug("Mod textures: " + name + " changes textures \"" + pattern + "\".");
		return true;
	}

	void ModTextures::Remove(const void* owner) {
		std::lock_guard guard(lock);
		std::erase_if(callbacks, [owner](const Callback& callback) { return callback.owner == owner; });
		if (callbacks.empty()) surfaceHandles.clear();
	}
}
