#include "ModelDetail.h"
#include "Config.h"
#include "GameAddresses.h"
#include "HookManager.h"
#include "Logger.h"
#include "Memory.h"
#include "StringUtils.h"
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace KeeperForge2 {
	namespace {
		// The engine's mesh reduction from 16 up makes every mesh's detail sum 0 (the whole mesh), as the game does itself
		// in play mode 5 (see GameAddresses.h, MeshReductionEngineRead).
		constexpr std::uint8_t FullDetailReduction = 16;
		// model_detail auto: SetViewScale switches the engine's level to the game's own below AutoDetailPixels a tile (at
		// 1080 lines), and back to whole only above AutoWholePixels: a zoom held near one line flipped it many times a second
		// (seen at 75 to 81 pixels).
		bool autoDetail = false;
		bool autoZoomedOut = false;
		constexpr float AutoDetailPixels = 75.0f;
		constexpr float AutoWholePixels = 85.0f;
		std::vector<std::uint8_t> ReadOf(std::uintptr_t address) {
			return { 0xA1, static_cast<std::uint8_t>(address), static_cast<std::uint8_t>(address >> 8), static_cast<std::uint8_t>(address >> 16),
				static_cast<std::uint8_t>(address >> 24) };
		}

		// ---- Which batches are models (see GameAddresses.h, EngineBatchBegin). Set when a creature's or object's mesh adds
		// its triangles, cleared when a batch starts and after it is drawn.
		bool drawingModels = false;
		// All four hooks are in, so drawingModels can be trusted.
		bool modelBatchesReady = false;
		// The same for the terrain's meshes (floors, walls; see GameAddresses.h, StaticMeshAddTriangles), for
		// wall_smoothing. Trusted only with the batch hooks in too.
		bool drawingTerrain = false;
		bool terrainBatchesReady = false;
		// wall_smoothing itself (the static mesh hook is also made for fog_smoothing alone).
		bool wallsWanted = false;

		// ---- Fog of war (fog_smoothing; see GameAddresses.h, TileMeshes). While a tile's meshes are made: whether it is
		// drawn as fog (the terrain getter asked for terrain 0x1B inside the list maker) or gets the dark lid (asked again
		// after it). Each static mesh made then is remembered by its address, and its add records which of the batch's
		// vertices it wrote.
		bool fogReady = false;
		bool inTileMeshes = false;
		bool inTileList = false;
		bool tileFog = false;
		bool tileLidAsked = false;
		std::int32_t tileX = -1;
		std::int32_t tileY = -1;
		std::unordered_map<const void*, std::uint8_t> fogMeshes;
		std::vector<ModelDetail::FogRange> fogRanges;
		// Batches with flag 0x200 are gathered and drawn later from another buffer: their vertices are not counted from 0.
		bool batchCounted = true;
		constexpr std::int32_t GridSize = ModelDetail::FogGridSize;
		std::vector<std::uint8_t> fogGrid(static_cast<std::size_t>(GridSize) * GridSize, 0);
		std::uint32_t fogGridVersion = 0;
		void SetTile(std::int32_t x, std::int32_t y, std::uint8_t state, std::uint8_t keep) {
			if (x < 0 || y < 0 || x >= GridSize || y >= GridSize) return;
			auto& cell = fogGrid[static_cast<std::size_t>(y) * GridSize + x];
			const std::uint8_t before = cell;
			cell = static_cast<std::uint8_t>((cell & keep) | state);
			if (cell != before) ++fogGridVersion;
		}
		using TileMeshesFn = std::uint32_t(__fastcall*)(void* drawer, void* unused, std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d);
		using TileMeshListFn = void(__fastcall*)(void* drawer, void* unused, std::int32_t x, std::int32_t y, const std::uint8_t* terrain, void* lists);
		using TerrainDataFn = const std::uint8_t*(__fastcall*)(void* world, void* unused, std::uint32_t id);
		using StaticMeshConstructFn = void*(__fastcall*)(void* mesh, void* unused, void* place, void* data, std::uint32_t texture, std::uint32_t flags,
			void* color, std::uint32_t scale, std::uint32_t zero, void* highlight);
		TileMeshesFn originalTileMeshes = nullptr;
		TileMeshListFn originalTileMeshList = nullptr;
		TerrainDataFn originalTerrainData = nullptr;
		StaticMeshConstructFn originalStaticMeshConstruct = nullptr;
		std::uint32_t __fastcall TileMeshesDetour(void* drawer, void* unused, std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d) {
			inTileMeshes = true;
			tileFog = false;
			tileLidAsked = false;
			tileX = tileY = -1;
			const std::uint32_t result = originalTileMeshes(drawer, unused, a, b, c, d);
			inTileMeshes = false;
			tileFog = false;
			tileLidAsked = false;
			return result;
		}
		// rock_smoothing: seen Rock, Gold and Gems shaped as the fog's blocks.
		bool rockWanted = false;
		// fog_smoothing itself (the watching is also made for rock_smoothing alone).
		bool fogWanted = false;
		// The terrain id of a tile's terrain data (see GameAddresses.h, RockTerrainId), or -1.
		std::int32_t TerrainId(const void* drawer, const std::uint8_t* terrain) {
			if (drawer == nullptr || terrain == nullptr) return -1;
			const auto bridge = Memory::Read<std::uintptr_t>(reinterpret_cast<std::uintptr_t>(drawer) + Game::Address::DrawerBridge);
			if (bridge == 0) return -1;
			const auto world = Memory::Read<std::uintptr_t>(bridge + Game::Address::BridgeWorld);
			if (world == 0) return -1;
			const auto table = Memory::Read<std::uintptr_t>(world + Game::Address::WorldTerrainTable);
			const auto at = reinterpret_cast<std::uintptr_t>(terrain);
			if (table == 0 || at < table || (at - table) % Game::Address::TerrainDataSize != 0) return -1;
			const auto id = (at - table) / Game::Address::TerrainDataSize;
			return id < 256 ? static_cast<std::int32_t>(id) : -1;
		}
		void __fastcall TileMeshListDetour(void* drawer, void* unused, std::int32_t x, std::int32_t y, const std::uint8_t* terrain, void* lists) {
			inTileList = true;
			tileFog = false;
			originalTileMeshList(drawer, unused, x, y, terrain, lists);
			inTileList = false;
			if (!inTileMeshes) return;
			tileX = x;
			tileY = y;
			// Seen Rock, Gold and Gems: shaped as fog, so they look the same and nothing changes when a tile is seen.
			if (!tileFog && rockWanted) {
				const std::int32_t id = TerrainId(drawer, terrain);
				tileFog = id == static_cast<std::int32_t>(Game::Address::RockTerrainId) || id == static_cast<std::int32_t>(Game::Address::GoldTerrainId)
					|| id == static_cast<std::int32_t>(Game::Address::GemsTerrainId);
			}
			// The tile as this frame draws it: fog, or open or solid ground (terrain flag 0x01: solid). A lid comes later.
			std::uint8_t state = ModelDetail::TileFog;
			if (!tileFog) {
				const bool solid = terrain != nullptr
					&& (Memory::Read<std::uint32_t>(reinterpret_cast<std::uintptr_t>(terrain) + Game::Offset::TerrainFlags) & 1) != 0;
				state = solid ? ModelDetail::TileSolid : ModelDetail::TileOpen;
			}
			SetTile(x, y, state, 0);
		}
		const std::uint8_t* __fastcall TerrainDataDetour(void* world, void* unused, std::uint32_t id) {
			if (inTileMeshes && fogWanted && (id & 0xFF) == Game::Address::FogTerrainId) {
				if (inTileList) tileFog = true;
				else tileLidAsked = true;
			}
			return originalTerrainData(world, unused, id);
		}
		void* __fastcall StaticMeshConstructDetour(void* mesh, void* unused, void* place, void* data, std::uint32_t texture, std::uint32_t flags,
			void* color, std::uint32_t scale, std::uint32_t zero, void* highlight) {
			void* made = originalStaticMeshConstruct(mesh, unused, place, data, texture, flags, color, scale, zero, highlight);
			std::uint8_t kind = 0;
			if (inTileMeshes && !inTileList) {
				if (tileLidAsked && (flags & 0x2090) == 0x2090) {
					kind = ModelDetail::FogLid;
					SetTile(tileX, tileY, ModelDetail::TileLid, 0xFF);
				}
				else if (tileFog) kind = ModelDetail::FogBlock;
			}
			// Every static mesh made sets or clears its entry, so an address used again never keeps an old one.
			if (kind != 0) fogMeshes[mesh] = kind;
			else if (!fogMeshes.empty()) fogMeshes.erase(mesh);
			return made;
		}
		using BatchBeginFn = void(__cdecl*)(void* batch);
		using BatchDrawFn = void(__cdecl*)();
		using AddTrianglesFn = std::uint32_t(__fastcall*)(void* primitive, void* unused, std::uint32_t index, void* entry);
		BatchBeginFn originalBatchBegin = nullptr;
		BatchDrawFn originalBatchDraw = nullptr;
		AddTrianglesFn originalAnimMeshAdd = nullptr;
		AddTrianglesFn originalDynamicMeshAdd = nullptr;
		AddTrianglesFn originalStaticMeshAdd = nullptr;
		void __cdecl BatchBeginDetour(void* batch) {
			drawingModels = false;
			drawingTerrain = false;
			fogRanges.clear();
			batchCounted = batch == nullptr || (Memory::Read<std::uint32_t>(reinterpret_cast<std::uintptr_t>(batch) + 0x10) & 0x200) == 0;
			originalBatchBegin(batch);
		}
		void __cdecl BatchDrawDetour() {
			originalBatchDraw();
			drawingModels = false;
			drawingTerrain = false;
			fogRanges.clear();
		}
		std::uint32_t __fastcall AnimMeshAddDetour(void* primitive, void* unused, std::uint32_t index, void* entry) {
			drawingModels = true;
			return originalAnimMeshAdd(primitive, unused, index, entry);
		}
		std::uint32_t __fastcall DynamicMeshAddDetour(void* primitive, void* unused, std::uint32_t index, void* entry) {
			drawingModels = true;
			return originalDynamicMeshAdd(primitive, unused, index, entry);
		}
		std::uint32_t __fastcall StaticMeshAddDetour(void* primitive, void* unused, std::uint32_t index, void* entry) {
			drawingTerrain = true;
			if (!fogReady || !batchCounted || fogMeshes.empty()) return originalStaticMeshAdd(primitive, unused, index, entry);
			const auto found = fogMeshes.find(primitive);
			if (found == fogMeshes.end()) return originalStaticMeshAdd(primitive, unused, index, entry);
			const std::uint8_t kind = found->second;
			const auto count = Game::Resolve(Game::Address::EngineBatchVertexCount);
			const std::uint32_t before = Memory::Read<std::uint32_t>(count);
			const std::uint32_t result = originalStaticMeshAdd(primitive, unused, index, entry);
			const std::uint32_t after = Memory::Read<std::uint32_t>(count);
			if (after >= before) {
				if (after > before) fogRanges.push_back({ before, after, kind });
			}
			else {
				// The batch was full and drawn inside the add: what came before is gone, and this mesh's vertices start at 0.
				fogRanges.clear();
				if (after > 0) fogRanges.push_back({ 0, after, kind });
			}
			return result;
		}
		bool Hook(std::uintptr_t target, const std::vector<std::uint8_t>& expected, void* detour, void** original) {
			if (!Memory::Matches(target, expected)) return false;
			if (!HookManager::CreateHook(target, detour, original) || !HookManager::EnableHook(target)) {
				HookManager::RemoveHook(target);
				return false;
			}
			return true;
		}
		void InstallModelBatches() {
			if (StringUtils::ToLower(Config::GetString("model_smoothing", "medium")) == "off") return;
			const bool walls = StringUtils::ToLower(Config::GetString("wall_smoothing", "on")) != "off";
			const bool fogOnly = StringUtils::ToLower(Config::GetString("fog_smoothing", "on")) != "off";
			rockWanted = StringUtils::ToLower(Config::GetString("rock_smoothing", "on")) != "off";
			fogWanted = fogOnly;
			// Rock, gold and gems use the same watching and shaping as the fog.
			const bool fog = fogOnly || rockWanted;
			// mov eax, [esp+4]; mov edx, [0x76F338] / push ebp; mov ebp, esp; sub esp, 0xC; mov eax, [0x76C2F0] /
			// mov eax, [esp+4]; cmp eax, 0x7D0 (both adds) [verified in the assembly].
			const std::vector<std::uint8_t> add = { 0x8B, 0x44, 0x24, 0x04, 0x3D, 0xD0, 0x07, 0x00, 0x00 };
			const bool hooked = Hook(Game::Resolve(Game::Address::EngineBatchBegin), { 0x8B, 0x44, 0x24, 0x04, 0x8B, 0x15, 0x38, 0xF3, 0x76, 0x00 },
					reinterpret_cast<void*>(&BatchBeginDetour), reinterpret_cast<void**>(&originalBatchBegin))
				&& Hook(Game::Resolve(Game::Address::EngineBatchDraw), { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x0C, 0xA1, 0xF0, 0xC2, 0x76, 0x00 },
					reinterpret_cast<void*>(&BatchDrawDetour), reinterpret_cast<void**>(&originalBatchDraw))
				&& Hook(Game::Resolve(Game::Address::AnimMeshAddTriangles), add,
					reinterpret_cast<void*>(&AnimMeshAddDetour), reinterpret_cast<void**>(&originalAnimMeshAdd))
				&& Hook(Game::Resolve(Game::Address::DynamicMeshAddTriangles), add,
					reinterpret_cast<void*>(&DynamicMeshAddDetour), reinterpret_cast<void**>(&originalDynamicMeshAdd));
			modelBatchesReady = hooked;
			if (!hooked) {
				// Whatever was hooked stays harmless: without all four, the flag is never trusted.
				Logger::Warning("Model detail: unexpected game code; models cannot be told from terrain, so model_smoothing does nothing.");
				return;
			}
			if (!walls && !fog) return;
			wallsWanted = walls;
			// mov eax, [ecx+0x2C]; xor edx, edx; mov dx, [ecx+0x1A] [verified in the assembly].
			terrainBatchesReady = Hook(Game::Resolve(Game::Address::StaticMeshAddTriangles), { 0x8B, 0x41, 0x2C, 0x33, 0xD2, 0x66, 0x8B, 0x51, 0x1A },
				reinterpret_cast<void*>(&StaticMeshAddDetour), reinterpret_cast<void**>(&originalStaticMeshAdd));
			if (!terrainBatchesReady) {
				Logger::Warning("Model detail: unexpected game code; walls and fog cannot be found, so wall_smoothing and fog_smoothing do nothing.");
				return;
			}
			if (!fog) return;
			// See GameAddresses.h, TileMeshes: push -1; push 0x64A824 / sub esp, 8; push ebx; push ebp; push esi;
			// mov ebx, [esp+0x1C] / mov eax, [esp+4]; mov ecx, [ecx+0x15A4] / push -1; push 0x64FBF3 [verified in the assembly].
			fogReady = Hook(Game::Resolve(Game::Address::TileMeshes), { 0x6A, 0xFF, 0x68, 0x24, 0xA8, 0x64, 0x00 },
					reinterpret_cast<void*>(&TileMeshesDetour), reinterpret_cast<void**>(&originalTileMeshes))
				&& Hook(Game::Resolve(Game::Address::TileMeshList), { 0x83, 0xEC, 0x08, 0x53, 0x55, 0x56, 0x8B, 0x5C, 0x24, 0x1C },
					reinterpret_cast<void*>(&TileMeshListDetour), reinterpret_cast<void**>(&originalTileMeshList))
				&& Hook(Game::Resolve(Game::Address::WorldTerrainData), { 0x8B, 0x44, 0x24, 0x04, 0x8B, 0x89, 0xA4, 0x15, 0x00, 0x00 },
					reinterpret_cast<void*>(&TerrainDataDetour), reinterpret_cast<void**>(&originalTerrainData))
				&& Hook(Game::Resolve(Game::Address::StaticMeshConstruct), { 0x6A, 0xFF, 0x68, 0xF3, 0xFB, 0x64, 0x00 },
					reinterpret_cast<void*>(&StaticMeshConstructDetour), reinterpret_cast<void**>(&originalStaticMeshConstruct));
			if (!fogReady) {
				// The hooks that were made only watch (each calls the game's own and records), so they stay harmless.
				fogMeshes.clear();
				Logger::Warning("Model detail: unexpected game code; fog of war cannot be found, so fog_smoothing and rock_smoothing do nothing.");
			}
		}
	}

	bool ModelDetail::DrawingModels() { return drawingModels && modelBatchesReady; }
	bool ModelDetail::DrawingTerrain() { return drawingTerrain && wallsWanted && terrainBatchesReady && modelBatchesReady; }
	const std::vector<ModelDetail::FogRange>& ModelDetail::FogRanges() {
		static const std::vector<FogRange> none;
		return fogReady && terrainBatchesReady && modelBatchesReady ? fogRanges : none;
	}
	std::uint8_t ModelDetail::FogTileState(std::int32_t x, std::int32_t y) {
		if (x < 0 || y < 0 || x >= GridSize || y >= GridSize) return 0;
		return fogGrid[static_cast<std::size_t>(y) * GridSize + x];
	}

	const std::uint8_t* ModelDetail::FogGrid() { return fogGrid.data(); }
	std::uint32_t ModelDetail::FogGridVersion() { return fogGridVersion; }

	void ModelDetail::SetViewScale(float tilePixels) {
		if (!autoDetail) return;
		// Up close (or not known yet): every model whole. Zoomed out past AutoDetailPixels: the game's own level, which keeps
		// the nearer models whole and thins out the far ones (a whole crowd at full detail was much of the zoomed-out cost).
		if (tilePixels <= 0.0f) autoZoomedOut = false;
		else if (tilePixels < AutoDetailPixels) autoZoomedOut = true;
		else if (tilePixels > AutoWholePixels) autoZoomedOut = false;
		const bool zoomedOut = autoZoomedOut;
		const std::int32_t level = zoomedOut ? Memory::Read<std::int32_t>(Game::Resolve(Game::Address::MeshReductionSetting)) : FullDetailReduction;
		const auto engine = Game::Resolve(Game::Address::EngineMeshReduction);
		if (Memory::Read<std::int32_t>(engine) == level) return;
		Memory::Write<std::int32_t>(engine, level);
		Logger::Debug(std::string("Model detail: ") + (zoomedOut ? "zoomed out, the game's own detail (level " + std::to_string(level) + ")" : "every model whole")
			+ " (a tile " + std::to_string(static_cast<int>(tilePixels)) + " pixels wide at 1080 lines).");
	}

	void ModelDetail::Install() {
		InstallModelBatches();
		auto word = StringUtils::ToLower(Config::GetString("model_detail", "auto"));
		if (word != "full" && word != "game" && word != "auto") {
			Logger::Warning("Model detail: \"" + word + "\" in config.yml is not auto, full or game; using auto and writing that to config.yml.");
			Config::SetString("model_detail", "auto");
			word = "auto";
		}
		if (word == "game") return;
		if (word == "auto") {
			// The engine's level (EngineMeshReduction, read for every model as it is set up to be drawn) is set from the view's
			// zoom each frame by SetViewScale; the start-up read is left as the game's.
			autoDetail = true;
			Logger::Info("Model detail: every model drawn whole up close, the game's own detail when zoomed out (model_detail: auto).");
			return;
		}
		const auto read = Game::Resolve(Game::Address::MeshReductionEngineRead);
		if (!Memory::Matches(read, ReadOf(Game::Resolve(Game::Address::MeshReductionSetting)))) {
			Logger::Warning("Model detail: unexpected game code, models keep the game's own detail.");
			return;
		}
		// mov eax, 16 in place of mov eax, [setting]: the engine is handed full detail; the saved setting stays as it was.
		Memory::Patch(read, { 0xB8, FullDetailReduction, 0x00, 0x00, 0x00 });
		Logger::Info("Model detail: every model is drawn whole at any distance (model_detail: full).");
	}
}
