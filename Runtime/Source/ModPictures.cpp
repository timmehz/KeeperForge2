#include "ModPictures.h"
#include "GameAddresses.h"
#include "HookManager.h"
#include "Logger.h"
#include "Memory.h"
#include "ModData.h"
#include "Paths.h"
#include "PictureFiles.h"
#include "StringUtils.h"
#include "TexturePrepass.h"
#include <cstdint>
#include <cstring>
#include <string>
#include <system_error>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;

namespace KeeperForge2 {
	namespace {
		struct Replacement {
			const void* owner = nullptr;
			std::string modName;
			// In lower case, as the game's data names it ("gui\creatures\evil\imp").
			std::string picture;
			std::string texture;
		};
		std::vector<Replacement> replacements;
		// For each name the game asked for that is replaced: the name to open instead, empty when that did not work. Picture files
		// and textures apart: the same name can have another size in each.
		std::unordered_map<std::string, std::string> opened;
		std::unordered_map<std::string, std::string> textures;
		// UseForBank: a texture's name in lower case, and the one its bank 1 look is taken from.
		std::unordered_map<std::string, std::string> bankTextures;
		// CleanTexture: by the texture's name in lower case, what cleans it and the name of the PNG it made (empty: the game's own).
		struct Cleaner {
			ModPictures::CleanFn clean = nullptr;
			bool tried = false;
			std::string own;
		};
		std::unordered_map<std::string, Cleaner> cleaners;

		// The game's file object (an empty one is 8 bytes), and a picture as its readers describe it: masks and bits, then pixels,
		// width, height and bytes a row.
		struct GameFile {
			std::uint32_t vtable = 0;
			std::uint32_t handle = 0;
		};
		struct PictureRecord {
			std::uint32_t format[6] = {};
			void* pixels = nullptr;
			std::int32_t width = 0;
			std::int32_t height = 0;
			std::int32_t pitch = 0;
		};
		static_assert(sizeof(PictureRecord) == 40);
		using OpenPictureFn = void*(__cdecl*)(GameFile* file, void* manager, const char* name, std::uint32_t kinds);
		using FileFn = void(__fastcall*)(GameFile* file);
		using ReadHeaderFn = void(__fastcall*)(void* reader, void* unused, std::int32_t* status, GameFile* file, PictureRecord* picture);
		OpenPictureFn originalOpenPicture = nullptr;
		constexpr std::int32_t MostSide = 2048;
		using ResolveTextureFn = std::int32_t(__cdecl*)(char* resolved, const char* name, std::uint32_t flags);
		using FindNameFn = std::int32_t(__fastcall*)(void* list, void* unused, const char* name);
		using SeekFn = std::int32_t(__cdecl*)(void* file, std::int32_t offset, std::int32_t origin);
		using ReadFn = std::uint32_t(__cdecl*)(void* into, std::uint32_t size, std::uint32_t count, void* file);
		ResolveTextureFn originalResolveTexture = nullptr;
		// The game makes its textures at most this big a side; what it takes for one it has no size of.
		constexpr std::int32_t TextureSide = 128;

		fs::path CacheFolder() {
			std::error_code error;
			return fs::absolute(Paths::Root() / "cache" / "pictures", error);
		}
		// The game's picture's size. False if it has no such picture.
		bool Measure(void* manager, const char* name, std::uint32_t kinds, std::int32_t& width, std::int32_t& height) {
			GameFile file;
			reinterpret_cast<FileFn>(Game::Resolve(Game::Address::GameFileInit))(&file);
			bool found = false;
			if (auto* reader = originalOpenPicture(&file, manager, name, kinds)) {
				PictureRecord picture;
				std::int32_t status = -1;
				reinterpret_cast<ReadHeaderFn>(Game::Resolve(Game::Address::PictureReadHeader))(reader, nullptr, &status, &file, &picture);
				found = status >= 0 && picture.width > 0 && picture.height > 0 && picture.width <= MostSide && picture.height <= MostSide;
				width = picture.width;
				height = picture.height;
			}
			reinterpret_cast<FileFn>(Game::Resolve(Game::Address::GameFileClose))(&file);
			return found;
		}
		// The mod's picture at that size, written into the cache folder: its name, or empty.
		std::string MakeOwn(const Replacement& replacement, const char* name, std::int32_t width, std::int32_t height) {
			const auto source = ModData::Find("EngineTextures\\" + replacement.texture + ".png");
			const auto own = replacement.texture + "_" + std::to_string(width) + "x" + std::to_string(height);
			const auto target = CacheFolder() / "EngineTextures" / (own + ".png");
			if (source.empty() || !Render::WriteResizedPng(source.wstring(), target.wstring(), width, height)) {
				Logger::Warning("Mod pictures: " + replacement.modName + "'s " + replacement.texture + ".png is missing or could not be made " + std::to_string(width) + " by "
					+ std::to_string(height) + "; the game's " + name + " stays.");
				return {};
			}
			Logger::Debug("Mod pictures: " + std::string(name) + " (" + std::to_string(width) + " by " + std::to_string(height) + ") is " + replacement.modName + "'s " + replacement.texture + ".");
			return own;
		}
		const Replacement* Find(const std::string& name) {
			for (const auto& replacement : replacements) {
				// Also with a folder before it: the game may look for a version for its picture size first.
				if (name == replacement.picture || name.ends_with("\\" + replacement.picture)) return &replacement;
			}
			return nullptr;
		}
		void* __cdecl OpenPictureDetour(GameFile* file, void* manager, const char* name, std::uint32_t kinds) {
			if (name == nullptr || replacements.empty()) return originalOpenPicture(file, manager, name, kinds);
			const auto lower = StringUtils::ToLower(name);
			const auto* replacement = Find(lower);
			if (replacement == nullptr) return originalOpenPicture(file, manager, name, kinds);
			auto known = opened.find(lower);
			if (known == opened.end()) {
				std::int32_t width = 0;
				std::int32_t height = 0;
				known = opened.emplace(lower, Measure(manager, name, kinds, width, height) ? MakeOwn(*replacement, name, width, height) : std::string{}).first;
			}
			if (!known->second.empty()) {
				if (auto* reader = originalOpenPicture(file, manager, known->second.c_str(), kinds)) return reader;
			}
			return originalOpenPicture(file, manager, name, kinds);
		}

		// The size of a texture in the game's texture file, which starts with it.
		bool MeasureTexture(const char* resolved, std::int32_t& width, std::int32_t& height) {
			const auto name = std::string(resolved) + "MM0";
			const auto index = reinterpret_cast<FindNameFn>(Game::Resolve(Game::Address::NameListFind))(
				reinterpret_cast<void*>(Game::Resolve(Game::Address::TextureFileNames)), nullptr, name.c_str());
			const auto* entries = *reinterpret_cast<std::int32_t**>(Game::Resolve(Game::Address::TextureFileEntries));
			auto* file = *reinterpret_cast<void**>(Game::Resolve(Game::Address::TextureFile));
			if (index < 0 || entries == nullptr || file == nullptr) return false;
			const auto read = reinterpret_cast<ReadFn>(Game::Resolve(Game::Address::GameFread));
			if (reinterpret_cast<SeekFn>(Game::Resolve(Game::Address::GameFseek))(file, entries[index * 3 + 1], 0) != 0) return false;
			return read(&width, 4, 1, file) == 1 && read(&height, 4, 1, file) == 1 && width > 0 && height > 0 && width <= TextureSide && height <= TextureSide;
		}
		// The panel's pictures are textures, asked for here by name before the game looks for one it has already made: it gets the
		// name of ours, a loose PNG.
		std::string MakeCleaned(const char* name, ModPictures::CleanFn clean) {
			std::vector<std::uint8_t> rgba;
			std::uint32_t width = 0, height = 0;
			if (!TexturePrepass::ReadTexture(name, rgba, width, height) || rgba.size() < static_cast<std::size_t>(width) * height * 4) {
				Logger::Warning(std::string("Mod pictures: the game's ") + name + " could not be read; it stays as it is.");
				return {};
			}
			std::vector<std::uint32_t> pixels(static_cast<std::size_t>(width) * height);
			for (std::size_t i = 0; i < pixels.size(); ++i) {
				pixels[i] = static_cast<std::uint32_t>(rgba[i * 4 + 3]) << 24 | static_cast<std::uint32_t>(rgba[i * 4]) << 16
					| static_cast<std::uint32_t>(rgba[i * 4 + 1]) << 8 | rgba[i * 4 + 2];
			}
			if (!clean(name, pixels, width, height)) return {};
			std::string base = name;
			if (const auto slash = base.find_last_of("\\/"); slash != std::string::npos) base = base.substr(slash + 1);
			const auto own = "kf2_" + base + "_clean";
			std::error_code error;
			fs::create_directories(CacheFolder() / "EngineTextures", error);
			const auto target = CacheFolder() / "EngineTextures" / (own + ".png");
			if (!Render::WritePng(target.wstring(), width, height, pixels)) {
				Logger::Warning(std::string("Mod pictures: the cleaned ") + name + " could not be written; the game's own stays.");
				return {};
			}
			Logger::Debug(std::string("Mod pictures: ") + name + " (" + std::to_string(width) + " by " + std::to_string(height) + ") is used cleaned, as " + own + ".");
			return own;
		}

		std::int32_t __cdecl ResolveTextureDetour(char* resolved, const char* name, std::uint32_t flags) {
			if (name != nullptr && !cleaners.empty()) {
				const auto cleaner = cleaners.find(StringUtils::ToLower(name));
				if (cleaner != cleaners.end()) {
					if (!cleaner->second.tried) {
						cleaner->second.tried = true;
						cleaner->second.own = MakeCleaned(name, cleaner->second.clean);
					}
					if (!cleaner->second.own.empty()) {
						std::memcpy(resolved, cleaner->second.own.c_str(), cleaner->second.own.size() + 1);
						return 1;
					}
				}
			}
			// The bank 1 look from another texture (UseForBank); the game's own name when the file does not have that one.
			if ((flags & 1) != 0 && name != nullptr && !bankTextures.empty()) {
				const auto other = bankTextures.find(StringUtils::ToLower(name));
				if (other != bankTextures.end() && originalResolveTexture(resolved, other->second.c_str(), flags & ~1u) != 0) return 1;
			}
			const auto found = originalResolveTexture(resolved, name, flags);
			if (name == nullptr || replacements.empty()) return found;
			const auto lower = StringUtils::ToLower(name);
			const auto* replacement = Find(lower);
			if (replacement == nullptr) return found;
			auto known = textures.find(lower);
			if (known == textures.end()) {
				std::int32_t width = TextureSide;
				std::int32_t height = TextureSide;
				if (!MeasureTexture(resolved, width, height)) width = height = TextureSide;
				known = textures.emplace(lower, MakeOwn(*replacement, name, width, height)).first;
			}
			if (known->second.empty()) return found;
			// The game's buffer takes 2048; a name of ours is a file's.
			std::memcpy(resolved, known->second.c_str(), known->second.size() + 1);
			return 1;
		}

		bool Install() {
			static const bool installed = [] {
				const auto open = Game::Resolve(Game::Address::OpenPicture);
				// push ecx; push ebx; mov ebx, [esp + 0x10]; push ebp; mov ebp, [esp + 0x10]
				const bool hooked = Memory::Matches(open, { 0x51, 0x53, 0x8B, 0x5C, 0x24, 0x10, 0x55, 0x8B, 0x6C, 0x24, 0x10 })
					&& HookManager::CreateHook(open, reinterpret_cast<void*>(&OpenPictureDetour), reinterpret_cast<void**>(&originalOpenPicture))
					&& HookManager::EnableHook(open);
				if (!hooked) {
					HookManager::RemoveHook(open);
					Logger::Warning("Mod pictures: unexpected game code; mods cannot change the menus' pictures.");
				}
				const auto resolve = Game::Resolve(Game::Address::ResolveTextureName);
				// mov al, [esp + 0xC]; sub esp, 0x104; test al, 1
				const bool texturesHooked = Memory::Matches(resolve, { 0x8A, 0x44, 0x24, 0x0C, 0x81, 0xEC, 0x04, 0x01, 0x00, 0x00, 0xA8, 0x01 })
					&& HookManager::CreateHook(resolve, reinterpret_cast<void*>(&ResolveTextureDetour), reinterpret_cast<void**>(&originalResolveTexture))
					&& HookManager::EnableHook(resolve);
				if (!texturesHooked) {
					HookManager::RemoveHook(resolve);
					Logger::Warning("Mod pictures: unexpected game code; mods cannot change the pictures of the panel in a level.");
				}
				return hooked || texturesHooked;
			}();
			return installed;
		}
	}

	bool ModPictures::Add(const void* owner, const char* modName, const char* picture, const char* texture) {
		if (picture == nullptr || *picture == 0 || texture == nullptr || *texture == 0 || !Install()) return false;
		// The game adds the folder to its list at its start, so it has to be there then.
		std::error_code error;
		fs::create_directories(CacheFolder() / "EngineTextures", error);
		replacements.push_back({ owner, modName != nullptr ? modName : "", StringUtils::ToLower(picture), texture });
		return true;
	}

	void ModPictures::Remove(const void* owner) {
		std::erase_if(replacements, [owner](const Replacement& replacement) { return replacement.owner == owner; });
		opened.clear();
		textures.clear();
	}

	fs::path ModPictures::FileFor(const std::string& picture, int width, int height) {
		const auto* replacement = Find(StringUtils::ToLower(picture));
		if (replacement == nullptr) return {};
		const auto own = MakeOwn(*replacement, picture.c_str(), width, height);
		return own.empty() ? fs::path{} : CacheFolder() / "EngineTextures" / (own + ".png");
	}

	bool ModPictures::UseForBank(const char* name, const char* bankTexture) {
		if (name == nullptr || *name == 0 || bankTexture == nullptr || *bankTexture == 0 || !Install()) return false;
		bankTextures[StringUtils::ToLower(name)] = bankTexture;
		return true;
	}

	bool ModPictures::CleanTexture(const char* name, CleanFn clean) {
		if (name == nullptr || *name == 0 || clean == nullptr || !Install()) return false;
		// The game adds the folder to its list at its start, so it has to be there then.
		std::error_code error;
		fs::create_directories(CacheFolder() / "EngineTextures", error);
		cleaners[StringUtils::ToLower(name)] = Cleaner{ clean };
		return true;
	}

	fs::path ModPictures::DataFolder() { return replacements.empty() && cleaners.empty() ? fs::path{} : CacheFolder(); }
}
