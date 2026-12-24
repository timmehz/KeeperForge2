#include "ModMeshes.h"
#include "GameAddresses.h"
#include "HookManager.h"
#include "Logger.h"
#include "Memory.h"
#include "MeshFile.h"
#include "ModData.h"
#include "Paths.h"
#include "StringUtils.h"
#include "WildcardMatch.h"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <exception>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace KeeperForge2 {
	namespace {
		struct Callback {
			const void* owner = nullptr;
			std::string modName;
			std::string pattern;
			ModMeshFn function = nullptr;
			void* context = nullptr;
			std::size_t changed = 0;
			bool failed = false;
		};
		std::vector<Callback> callbacks;
		bool building = false;
		bool built = false;
		fs::path dataFolder;
		MeshArchive archive;

		class Mesh final : public IModMesh {
			public:
				Mesh(std::string name_, MeshFile file_) : name(std::move(name_)), file(std::move(file_)) {}
				std::string modName;
				std::size_t added = 0;
				const char* GetName() const override { return name.c_str(); }
				std::size_t GetFrameCount() const override { return file.FrameCount(); }
				std::size_t GetPositionCount() const override { return file.PositionCount(); }
				bool GetPosition(std::size_t frame, std::size_t index, float out[3]) const override {
					if (out == nullptr || frame >= file.FrameCount() || index >= file.PositionCount()) return false;
					const auto position = file.Position(frame, index);
					std::copy(position.begin(), position.end(), out);
					return true;
				}
				bool UsesTexture(const char* texture) const override {
					if (texture == nullptr) return false;
					const auto wanted = StringUtils::ToLower(texture);
					return std::ranges::any_of(file.Textures(), [&](const auto& used) { return StringUtils::ToLower(used) == wanted; });
				}
				bool AddPart(const ModMeshPart& given) override {
					std::string error = "it names no texture, corners, triangles or positions";
					if (given.texture != nullptr && given.corners != nullptr && given.triangles != nullptr && given.positions != nullptr) {
						MeshPart part;
						part.texture = given.texture;
						part.look = given.look == ModMeshLook::Glow ? MeshPart::Look::Glow : given.look == ModMeshLook::Bright ? MeshPart::Look::Bright : MeshPart::Look::Lit;
						part.farTriangles = given.farTriangleCount;
						for (std::size_t i = 0; i < given.cornerCount; ++i) {
							const auto& corner = given.corners[i];
							part.corners.push_back({ corner.position, corner.u, corner.v, { corner.normal[0], corner.normal[1], corner.normal[2] } });
						}
						part.triangles.assign(given.triangles, given.triangles + given.triangleCount * 3);
						part.positionCount = given.positionCount;
						const auto count = file.FrameCount() * given.positionCount;
						part.positions.reserve(count);
						for (std::size_t i = 0; i < count; ++i) part.positions.push_back({ given.positions[i * 3], given.positions[i * 3 + 1], given.positions[i * 3 + 2] });
						if (file.AddPart(part, error)) {
							++added;
							return true;
						}
					}
					Logger::Warning("Mod meshes: " + modName + "'s part was not added to " + name + ": " + error + ".");
					return false;
				}
				std::size_t RemoveParts(const char* texture) override {
					if (texture == nullptr) return 0;
					const auto removed = file.RemoveParts(StringUtils::ToLower(texture));
					// Written again for this too.
					if (removed > 0) ++added;
					return removed;
				}
				std::vector<std::uint8_t> Bytes() const { return file.Serialize(); }
			private:
				std::string name;
				MeshFile file;
		};
		// The unchanged meshes mods looked at, kept until Build ends.
		std::unordered_map<std::string, std::unique_ptr<Mesh>> looked;

		std::vector<std::uint8_t> ReadWhole(const fs::path& path) {
			std::ifstream in(path, std::ios::binary);
			return { std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>() };
		}
		// A mesh as the game would read it: a mod's or Flame pack's copy, else the archive's. Null if it cannot be read.
		std::unique_ptr<Mesh> Load(const std::string& name) {
			const auto fileName = name + ".kmf";
			const auto loose = ModData::Find("Meshes\\" + fileName);
			const auto bytes = loose.empty() ? archive.Read(fileName) : ReadWhole(loose);
			if (bytes.empty()) return nullptr;
			std::string error;
			auto file = MeshFile::Parse(bytes, error);
			if (!file) {
				Logger::Debug("Mod meshes: " + fileName + " is left as it is: " + error + ".");
				return nullptr;
			}
			return std::make_unique<Mesh>(name, std::move(*file));
		}
		// ---- Meshes drawn on tiles as well. The game makes every tile's pieces again each frame; after a piece that a mod asked
		// about, the mesh the mod names is made the same way at the same tile.
		struct TileCallback {
			const void* owner = nullptr;
			std::string modName;
			std::string tileMesh;
			ModTileFn function = nullptr;
			void* context = nullptr;
			// In place of the game's mesh, not as well as it.
			bool replace = false;
			bool failed = false;
		};
		std::vector<TileCallback> tileCallbacks;
		// What is known of a mesh a mod named, by its name. This is asked for every such piece in every frame, so a name is
		// found without making a string of it.
		struct TileMesh {
			// The game would not cope with a mesh that has no file.
			bool found = false;
			std::int32_t number = -1;
		};
		struct NameHash {
			using is_transparent = void;
			std::size_t operator()(std::string_view name) const { return std::hash<std::string_view>{}(name); }
		};
		std::unordered_map<std::string, TileMesh, NameHash, std::equal_to<>> tileMeshes;
		TileMesh& KnownMesh(const TileCallback& callback, const char* name) {
			const auto known = tileMeshes.find(std::string_view(name));
			if (known != tileMeshes.end()) return known->second;
			const auto fileName = std::string(name) + ".kmf";
			const bool found = !ModData::Find("Meshes\\" + fileName).empty();
			if (!found) Logger::Warning("Mod meshes: " + callback.modName + "'s " + fileName + " is not in a mod's data\\Meshes folder, so it is not drawn.");
			return tileMeshes.emplace(name, TileMesh{ found, -1 }).first->second;
		}
		constexpr std::size_t MeshNameBytes = 0xC;
		// The game's name for a mesh number, or null when it has no such number (now).
		const char* MeshNameOf(std::uint32_t mesh) {
			const auto names = Memory::Read<std::uintptr_t>(Game::Resolve(Game::Address::MeshNames));
			if (names == 0 || mesh >= Memory::Read<std::uint32_t>(Game::Resolve(Game::Address::MeshNameCount))) return nullptr;
			return Memory::Read<const char*>(names + mesh * MeshNameBytes);
		}
		using TilePieceFn = std::int32_t(__fastcall*)(void* engine, void* unused, std::uint32_t x, std::uint32_t y, std::uint32_t mesh, std::uint32_t turn,
			const std::uint8_t* color, std::uint32_t flags, std::uint32_t seventh, const std::int32_t* scale, std::uint32_t tint);
		using MeshNumberFn = std::int32_t(__cdecl*)(const char* name, std::uint32_t loadNow, std::uint32_t third, std::uint32_t kind);
		TilePieceFn originalTilePiece = nullptr;
		// Whether this machine's player has seen a tile.
		bool Seen(std::uint32_t x, std::uint32_t y) {
			using TileAtFn = const std::uint8_t*(__fastcall*)(void* world, void* unused, std::int32_t x, std::int32_t y);
			auto* world = Memory::Read<void*>(Game::Resolve(Game::Address::WorldPointer));
			if (world == nullptr) return false;
			const auto vtable = Memory::Read<std::uintptr_t>(reinterpret_cast<std::uintptr_t>(world));
			const auto* tile = Memory::Read<TileAtFn>(vtable + Game::Offset::WorldTileAt)(world, nullptr, static_cast<std::int32_t>(x), static_cast<std::int32_t>(y));
			return tile != nullptr && ((tile[Game::Offset::TileSeen] & Game::Offset::TileSeenBit) != 0 || (tile[Game::Offset::TileScanned] & Game::Offset::TileScannedBit) != 0);
		}
		std::int32_t __fastcall TilePieceDetour(void* engine, void* unused, std::uint32_t x, std::uint32_t y, std::uint32_t mesh, std::uint32_t turn,
			const std::uint8_t* color, std::uint32_t flags, std::uint32_t seventh, const std::int32_t* scale, std::uint32_t tint) {
			// The mesh a mod names for this tile, or below 0. The list of names may grow, and move, while it is asked.
			const auto wanted = [x, y](TileCallback& callback) -> std::int32_t {
				const char* own = nullptr;
				try {
					own = callback.function(x, y, callback.context);
				}
				catch (...) {
					callback.failed = true;
					Logger::ErrorAndContinue("Mod meshes: " + callback.modName + "'s tile callback for " + callback.tileMesh + " failed; it is not called again.");
				}
				if (own == nullptr || *own == 0) return -1;
				auto& known = KnownMesh(callback, own);
				if (!known.found) return -1;
				// The number from last time, if it is still this mesh's: the game may empty its list of meshes between levels.
				const auto* now = known.number >= 0 ? MeshNameOf(static_cast<std::uint32_t>(known.number)) : nullptr;
				if (now == nullptr || std::strcmp(now, own) != 0) {
					known.number = reinterpret_cast<MeshNumberFn>(Game::Resolve(Game::Address::MeshNumberByName))(own, 0, 1, 2);
				}
				return known.number;
			};
			const auto* name = MeshNameOf(mesh);
			const auto applies = [&name](const TileCallback& callback) {
				return name != nullptr && !callback.failed && _stricmp(callback.tileMesh.c_str(), name) == 0;
			};
			auto drawn = mesh;
			for (auto& callback : tileCallbacks) {
				// The first mod that has one for the tile. Unseen tiles are drawn with Rock's meshes, so they would give away what is there.
				if (!callback.replace || !applies(callback) || !Seen(x, y)) continue;
				if (const auto number = wanted(callback); number >= 0) {
					drawn = static_cast<std::uint32_t>(number);
					break;
				}
			}
			const auto result = originalTilePiece(engine, unused, x, y, drawn, turn, color, flags, seventh, scale, tint);
			name = MeshNameOf(mesh);
			for (auto& callback : tileCallbacks) {
				if (callback.replace || !applies(callback)) continue;
				if (const auto number = wanted(callback); number >= 0) originalTilePiece(engine, unused, x, y, static_cast<std::uint32_t>(number), 0, color, flags, seventh, scale, tint);
			}
			return result;
		}
		void InstallTiles() {
			if (tileCallbacks.empty()) return;
			const auto piece = Game::Resolve(Game::Address::TilePieceMake);
			// push -1; push 0x6500DB / mov eax, fs:[0]; push -1; push 0x64FB4B
			if (Memory::Matches(piece, { 0x6A, 0xFF, 0x68, 0xDB, 0x00, 0x65, 0x00 })
				&& Memory::Matches(Game::Resolve(Game::Address::MeshNumberByName), { 0x64, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x6A, 0xFF, 0x68, 0x4B, 0xFB, 0x64, 0x00 })
				&& HookManager::CreateHook(piece, reinterpret_cast<void*>(&TilePieceDetour), reinterpret_cast<void**>(&originalTilePiece))
				&& HookManager::EnableHook(piece)) return;
			HookManager::RemoveHook(piece);
			Logger::Warning("Mod meshes: unexpected game code; mods cannot draw on tiles.");
		}

		std::string WithoutExtension(const std::string& name) {
			return StringUtils::ToLower(name).ends_with(".kmf") ? name.substr(0, name.size() - 4) : name;
		}
		bool WriteIfNew(const fs::path& path, const std::vector<std::uint8_t>& bytes) {
			std::error_code error;
			if (fs::file_size(path, error) == bytes.size() && !error && ReadWhole(path) == bytes) return true;
			std::ofstream out(path, std::ios::binary | std::ios::trunc);
			out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
			return static_cast<bool>(out);
		}
	}

	bool ModMeshes::Add(const void* owner, const char* modName, const char* pattern, ModMeshFn callback, void* context) {
		const std::string name = modName != nullptr ? modName : "";
		if (pattern == nullptr || *pattern == 0 || callback == nullptr) {
			Logger::Warning("Mod meshes: " + name + " asked for meshes with no name pattern or no callback.");
			return false;
		}
		if (building || built) {
			Logger::Warning("Mod meshes: " + name + " asked for meshes \"" + pattern + "\" too late; ask in Initialize.");
			return false;
		}
		callbacks.push_back({ owner, name, pattern, callback, context });
		return true;
	}

	void ModMeshes::Remove(const void* owner) {
		std::erase_if(callbacks, [owner](const Callback& callback) { return callback.owner == owner; });
		std::erase_if(tileCallbacks, [owner](const TileCallback& callback) { return callback.owner == owner; });
	}

	bool ModMeshes::AddTile(const void* owner, const char* modName, const char* tileMesh, ModTileFn callback, void* context, bool replace) {
		const std::string name = modName != nullptr ? modName : "";
		if (tileMesh == nullptr || *tileMesh == 0 || callback == nullptr) {
			Logger::Warning("Mod meshes: " + name + " asked to draw on tiles with no mesh name or no callback.");
			return false;
		}
		if (building || built) {
			Logger::Warning("Mod meshes: " + name + " asked to draw on the tiles of \"" + tileMesh + "\" too late; ask in Initialize.");
			return false;
		}
		tileCallbacks.push_back({ owner, name, tileMesh, callback, context, replace });
		Logger::Debug("Mod meshes: " + name + " draws " + (replace ? "in place of" : "on the tiles of") + " \"" + tileMesh + "\".");
		return true;
	}

	bool ModMeshes::Preload(const char* modName, const char* mesh) {
		if (mesh == nullptr || *mesh == 0 || ModData::Find(std::string("Meshes\\") + mesh + ".kmf").empty()) return false;
		const auto number = Game::Resolve(Game::Address::MeshNumberByName);
		// mov eax, fs:[0]; push -1; push 0x64FB4B (its exception frame) [verified in the assembly at 0x57EF30]
		static const bool usable = Memory::Matches(number, { 0x64, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x6A, 0xFF, 0x68, 0x4B, 0xFB, 0x64, 0x00 });
		if (!usable) {
			static bool told = false;
			if (!told) Logger::Warning(std::string("Mod meshes: unexpected game code at the mesh list; ") + (modName != nullptr ? modName : "a mod") + "'s meshes are read as they are first drawn.");
			told = true;
			return false;
		}
		// The name's number, with "load now": a name the game does not know yet is added and its file read at once (0x57D270);
		// one it knows is left as it is.
		using MeshNumberFn = std::int32_t(__cdecl*)(const char* name, std::uint32_t loadNow, std::uint32_t third, std::uint32_t kind);
		return reinterpret_cast<MeshNumberFn>(number)(mesh, 1, 1, 2) >= 0;
	}
	const IModMesh* ModMeshes::Find(const char* name) {
		if (!building || name == nullptr) return nullptr;
		const auto key = StringUtils::ToLower(name);
		const auto found = looked.find(key);
		if (found != looked.end()) return found->second.get();
		return (looked[key] = Load(name)).get();
	}

	fs::path ModMeshes::DataFolder() { return dataFolder; }

	void ModMeshes::Build() {
		if (built) return;
		InstallTiles();
		std::error_code error;
		const auto root = fs::absolute(Paths::Root() / "cache" / "meshes", error);
		const auto folder = root / "Meshes";
		if (callbacks.empty()) {
			built = true;
			return;
		}
		std::string problem;
		if (!archive.Open(fs::path("Data") / "Meshes.WAD", problem)) {
			built = true;
			Logger::Warning("Mod meshes: the game's Data\\Meshes.WAD cannot be used (" + problem + "); mods add nothing to its meshes.");
			return;
		}
		building = true;
		const auto start = std::chrono::steady_clock::now();
		fs::create_directories(folder, error);
		std::set<std::string> written;
		for (const auto& fileName : archive.Names()) {
			const auto name = WithoutExtension(fileName);
			std::unique_ptr<Mesh> mesh;
			for (auto& callback : callbacks) {
				if (callback.failed || !WildcardMatch(callback.pattern.c_str(), name.c_str())) continue;
				if (mesh == nullptr && (mesh = Load(name)) == nullptr) break;
				mesh->modName = callback.modName;
				const auto before = mesh->added;
				try {
					callback.function(*mesh, callback.context);
				}
				catch (const std::exception& thrown) {
					callback.failed = true;
					Logger::ErrorAndContinue("Mod meshes: " + callback.modName + "'s mesh callback failed at " + name + " (" + thrown.what() + "); it is not called again.");
				}
				catch (...) {
					callback.failed = true;
					Logger::ErrorAndContinue("Mod meshes: " + callback.modName + "'s mesh callback failed at " + name + "; it is not called again.");
				}
				if (mesh->added > before) ++callback.changed;
			}
			if (mesh == nullptr || mesh->added == 0) continue;
			if (!WriteIfNew(folder / fileName, mesh->Bytes())) {
				fs::remove(folder / fileName, error);
				Logger::Warning("Mod meshes: could not write " + (folder / fileName).string() + "; that mesh stays the game's.");
				continue;
			}
			written.insert(StringUtils::ToLower(fileName));
		}
		// What an earlier start made and this one did not.
		std::vector<fs::path> old;
		for (const auto& entry : fs::directory_iterator(folder, error)) {
			if (!written.contains(StringUtils::ToLower(entry.path().filename().string()))) old.push_back(entry.path());
		}
		for (const auto& path : old) fs::remove(path, error);
		looked.clear();
		building = false;
		built = true;
		if (!written.empty()) dataFolder = root;
		const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
		for (const auto& callback : callbacks) {
			Logger::Info("Mod meshes: " + callback.modName + " added parts to " + std::to_string(callback.changed) + " meshes (\"" + callback.pattern + "\").");
		}
		Logger::Debug("Mod meshes: " + std::to_string(written.size()) + " meshes made in " + std::to_string(took) + " ms.");
	}
}
