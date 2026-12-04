#include "TrapRegistry.h"
#include "GameAddresses.h"
#include "HookManager.h"
#include "LevelFiles.h"
#include "Logger.h"
#include "Memory.h"
#include "ModData.h"
#include "ModTexts.h"
#include "Paths.h"
#include "StringUtils.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <intrin.h>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;

// The list is built as ObjectRegistry builds its own. The game sizes its trap table from the list's count and finds a type by its
// number, and the side panel finds one by its place, so those need no hooks.
namespace KeeperForge2 {
	namespace {
		constexpr const char* TrapsPath = "editor\\Traps.kwd";
		constexpr std::uint32_t TrapsSection = 0x82;
		constexpr std::size_t TrapRecordSize = 0x243;
		constexpr std::size_t NameSize = 32;
		constexpr std::size_t MostIds = 255;
		// Art resources: the mesh while it stands, its picture on the Traps tab, the mesh while it fires. A resource has its name
		// (64 bytes), numbers, and its kind at + 0x50 (5 a still mesh).
		constexpr std::size_t MeshResource = 0x20;
		constexpr std::size_t IconResource = 0x74;
		constexpr std::size_t FiringMeshResource = 0x170;
		constexpr std::size_t ResourceNameSize = 64;
		constexpr std::size_t ResourceSize = 0x54;
		constexpr std::size_t ResourceScale = 0x44;
		constexpr std::size_t ResourceKind = 0x50;
		constexpr std::uint8_t StillMeshKind = 5;
		// Values (docs/game/trap-types.md).
		constexpr std::size_t ManaToFire = 0x1D4;
		constexpr std::size_t IdleEffectDelay = 0x1D8;
		constexpr std::size_t FlagsOffset = 0x1EC;
		constexpr std::size_t ThreatOffset = 0x1EA;
		constexpr std::size_t CostOffset = 0x1F2;
		constexpr std::size_t FiringEffect = 0x1F4;
		constexpr std::size_t IdleEffect = 0x1F6;
		constexpr std::size_t ManaUse = 0x202;
		constexpr std::size_t TriggerOffset = 0x20B;
		constexpr std::size_t IdOffset = 0x20C;
		constexpr std::size_t ShotOffset = 0x20D;
		constexpr std::size_t PlaceOffset = 0x230;
		// Hidden until it fires, and paying mana for each shot.
		constexpr std::uint32_t HiddenFlag = 0x20;
		constexpr std::uint32_t ManaShotFlag = 0x100;
		// Not in the game settings' trap list, nor in what a cheat unlocks. The settings' rows are counted without such types, but
		// each row's state goes to the type of the row's number (0x50CAE9), so a type after them would change another's state.
		constexpr std::uint32_t NotInSettingsFlag = 0x8000;

		template<typename T> T Load(const std::uint8_t* at) {
			T value{};
			std::memcpy(&value, at, sizeof(T));
			return value;
		}
		template<typename T> void Put(std::vector<std::uint8_t>& record, std::size_t at, T value) {
			if (record.size() >= at + sizeof(T)) std::memcpy(record.data() + at, &value, sizeof(T));
		}

		class AddedTrap final : public ITrapType {
			public:
				std::uint8_t id = 0;
				std::string modName;
				std::vector<std::uint8_t> record;
				bool builtAtOnce = false;
				ModTrapPlaceFn allowed = nullptr;
				void* context = nullptr;
				bool failedLogged = false;
				std::uint8_t GetId() const override { return id; }
				std::uint8_t* GetRecord() override { return record.data(); }
				std::size_t GetRecordSize() const override { return record.size(); }
				void SetMesh(const char* name) override {
					for (const auto resource : { MeshResource, FiringMeshResource }) {
						if (!SetResource(resource, name)) return;
						// A still mesh: no frames, of its own size.
						std::fill_n(record.begin() + resource + ResourceNameSize, ResourceSize - ResourceNameSize, std::uint8_t{ 0 });
						Put(record, resource + ResourceScale, std::uint32_t{ 0x1000 });
						record[resource + ResourceKind] = StillMeshKind;
					}
				}
				void SetIcon(const char* name) override { SetResource(IconResource, name); }
				void SetShownName(const char* name) override { SetText(name, { 0x1FE, 0x208 }); }
				void SetDescription(const char* description) override { SetText(description, { 0x1FC, 0x200 }); }
				void SetCost(std::uint16_t gold) override { Put(record, CostOffset, gold); }
				void SetHarmless() override {
					if (record.size() < TrapRecordSize) return;
					record[TriggerOffset] = 0;
					record[ShotOffset] = 0;
					for (const auto at : { ManaToFire, IdleEffectDelay }) Put(record, at, std::uint32_t{ 0 });
					for (const auto at : { ThreatOffset, FiringEffect, IdleEffect, ManaUse }) Put(record, at, std::uint16_t{ 0 });
					Put(record, FlagsOffset, Load<std::uint32_t>(record.data() + FlagsOffset) & ~(HiddenFlag | ManaShotFlag));
				}
				void SetBuiltAtOnce() override { builtAtOnce = true; }
				void SetPlacement(ModTrapPlaceFn function, void* functionContext) override {
					allowed = function;
					context = functionContext;
				}
				bool Allows(std::int32_t x, std::int32_t y, std::uint8_t owner) {
					if (allowed == nullptr) return true;
					try {
						return allowed(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y), owner, context);
					}
					catch (...) {
						if (!failedLogged) Logger::ErrorAndContinue("Trap registry: " + modName + "'s placement check failed; the trap cannot be placed where it does.");
						failedLogged = true;
						return false;
					}
				}
			private:
				bool SetResource(std::size_t resource, const char* name) {
					if (name == nullptr || record.size() < resource + ResourceSize) return false;
					std::fill_n(record.begin() + resource, ResourceNameSize, std::uint8_t{ 0 });
					std::memcpy(record.data() + resource, name, (std::min)(std::strlen(name), ResourceNameSize - 1));
					return true;
				}
				void SetText(const char* text, std::initializer_list<std::size_t> places) {
					if (text == nullptr) return;
					const auto textId = ModTexts::Add(text);
					if (textId == 0) return;
					for (const auto place : places) Put(record, place, textId);
				}
		};
		std::string NameOf(const std::vector<std::uint8_t>& record) {
			const auto* text = reinterpret_cast<const char*>(record.data());
			return std::string(text, strnlen(text, (std::min)(record.size(), NameSize)));
		}

		std::vector<std::unique_ptr<AddedTrap>> added;
		std::string currentMod = "a mod";
		std::optional<LevelFiles::File> baseFile;
		std::optional<LevelFiles::ListData> baseList;
		bool baseTried = false;
		bool listsInUse = false;

		AddedTrap* FindAdded(std::uint8_t type) {
			if (type == 0) return nullptr;
			const auto place = std::ranges::find_if(added, [type](const auto& trap) { return trap->id == type; });
			return place != added.end() ? place->get() : nullptr;
		}

		bool Base() {
			if (baseTried) return baseList.has_value();
			baseTried = true;
			const auto path = ModData::Find(TrapsPath);
			std::string error = "it was not found";
			if (!path.empty()) {
				baseFile = LevelFiles::ReadFile(path, error);
				const auto* section = baseFile ? baseFile->Find(TrapsSection) : nullptr;
				if (section != nullptr) baseList = LevelFiles::DecodeList(*section, TrapRecordSize, error);
				else if (baseFile) error = "it has no trap list";
			}
			if (!baseList) Logger::Warning("Trap registry: could not read the game's " + std::string(TrapsPath) + " (" + error + "); mods cannot add traps.");
			return baseList.has_value();
		}

		class Registry final : public ITrapRegistry {
			public:
				ITrapType* AddCopy(std::uint8_t from, const char* name) override {
					if (!Base()) return nullptr;
					if (listsInUse) {
						Logger::Warning("Trap registry: " + currentMod + " added a trap type after the game read its trap list; it is left out.");
						return nullptr;
					}
					const auto source = std::ranges::find_if(baseList->records, [from](const auto& record) { return record.size() >= TrapRecordSize && record[IdOffset] == from; });
					if (name == nullptr || *name == 0 || source == baseList->records.end()) {
						Logger::Warning("Trap registry: " + currentMod + " asked to copy trap type " + std::to_string(from) + ", which does not exist, or gave no name.");
						return nullptr;
					}
					if (baseList->records.size() + added.size() >= MostIds) {
						Logger::Warning("Trap registry: " + currentMod + " could not add a trap type, there are already " + std::to_string(MostIds) + ".");
						return nullptr;
					}
					auto trap = std::make_unique<AddedTrap>();
					trap->modName = currentMod;
					trap->record = *source;
					std::fill_n(trap->record.begin(), NameSize, std::uint8_t{ 0 });
					std::memcpy(trap->record.data(), name, (std::min)(std::strlen(name), NameSize - 1));
					Logger::Info("Trap registry: " + currentMod + " added the trap type \"" + NameOf(trap->record) + "\", a copy of type " + std::to_string(from) + ".");
					added.push_back(std::move(trap));
					return added.back().get();
				}
		};
		Registry registry;

		// The added types after a list's own, with ids and places on the Traps tab from its count on.
		bool AddTo(LevelFiles::ListData& list, const std::string& what) {
			listsInUse = true;
			for (const auto& trap : added) trap->id = 0;
			std::size_t mostId = 0;
			std::size_t mostPlace = 0;
			for (const auto& record : list.records) {
				if (record.size() < TrapRecordSize) continue;
				mostId = (std::max)(mostId, static_cast<std::size_t>(record[IdOffset]));
				mostPlace = (std::max)(mostPlace, static_cast<std::size_t>(record[PlaceOffset]));
			}
			// The game finds types by number and place in a table as long as the list, so both have to be 1 to the count.
			if (mostId != list.records.size() || mostPlace != list.records.size()) {
				Logger::Warning("Trap registry: the types in " + what + " are not numbered 1 to " + std::to_string(list.records.size()) + "; mods' traps are left out of it.");
				return false;
			}
			bool changed = false;
			for (const auto& trap : added) {
				const auto own = std::ranges::find_if(list.records, [&](const auto& record) { return NameOf(record) == NameOf(trap->record); });
				if (own != list.records.end()) {
					if (own->size() >= TrapRecordSize) trap->id = (*own)[IdOffset];
					continue;
				}
				const auto id = list.records.size() + 1;
				if (id > MostIds) {
					Logger::Warning("Trap registry: " + what + " has no room for \"" + NameOf(trap->record) + "\".");
					continue;
				}
				auto record = trap->record;
				if (list.recordSize != 0) record.resize(list.recordSize, 0);
				if (record.size() < TrapRecordSize) continue;
				record[IdOffset] = static_cast<std::uint8_t>(id);
				record[PlaceOffset] = static_cast<std::uint8_t>(id);
				Put(record, FlagsOffset, Load<std::uint32_t>(record.data() + FlagsOffset) | NotInSettingsFlag);
				trap->id = static_cast<std::uint8_t>(id);
				list.records.push_back(std::move(record));
				changed = true;
			}
			return changed;
		}
		fs::path WriteCache(const fs::path& folder, const std::string& name, const LevelFiles::File& file) {
			std::error_code error;
			const auto absolute = fs::absolute(folder, error);
			fs::create_directories(absolute, error);
			const auto path = absolute / name;
			std::string writeError;
			if (LevelFiles::WriteFile(path, file, writeError)) return path;
			Logger::Warning("Trap registry: could not write " + path.string() + " (" + writeError + "); the game reads it without the mods' traps.");
			for (const auto& trap : added) trap->id = 0;
			return {};
		}

		// ---- The hooks.
		using PlaceTrapFn = std::int32_t(__fastcall*)(std::uint8_t* player, void* unused, std::int32_t x, std::int32_t y, std::uint32_t type);
		using CanPlaceFn = std::int32_t(__fastcall*)(std::uint8_t* world, void* unused, std::int32_t x, std::int32_t y, std::uint32_t playerTag);
		using CursorFn = std::int32_t(__fastcall*)(std::uint8_t* interfaceObject);
		using AvailabilityFn = std::uint32_t(__fastcall*)(std::uint8_t* player, void* unused, std::uint32_t type);
		using FinishFn = void(__fastcall*)(std::uint8_t* trap);
		using ManufactureRemoveFn = std::int32_t(__fastcall*)(std::uint8_t* list, void* unused, std::uint32_t kind, std::uint32_t type);
		using BlueprintRemoveFn = std::int32_t(__fastcall*)(std::uint8_t* list, void* unused, std::uint32_t tag);
		PlaceTrapFn originalPlaceTrap = nullptr;
		CanPlaceFn originalCanPlace = nullptr;
		CursorFn originalCursor = nullptr;
		AvailabilityFn originalAvailability = nullptr;
		constexpr std::uint32_t NotAvailable = 1;
		constexpr std::uint32_t TrapToMake = 1;
		constexpr std::size_t ThingTag = 0x4;

		std::uint8_t* Thing(std::uint16_t tag) {
			tag &= Game::TagMask;
			return tag != 0 ? reinterpret_cast<std::uint8_t* const*>(Game::Resolve(Game::Address::ThingTable))[tag] : nullptr;
		}
		// The trap type the placement test is about, 0 when not known.
		std::uint8_t asked = 0;
		// Every hook is in.
		bool ready = false;

		void Finish(std::uint8_t* player, std::int32_t x, std::int32_t y, std::uint8_t type) {
			for (auto* trap = Thing(Load<std::uint16_t>(player + Game::Offset::PlayerFirstTrap)); trap != nullptr;
				trap = Thing(Load<std::uint16_t>(trap + Game::Offset::CreatureNextOwned))) {
				if (trap[Game::Offset::TrapDoorType] != type || (trap[Game::Offset::TrapFlags] & Game::Offset::TrapUnfinishedFlag) == 0) continue;
				if (Load<std::int32_t>(trap + Game::Offset::ThingX) >> 12 != x || Load<std::int32_t>(trap + Game::Offset::ThingY) >> 12 != y) continue;
				// Out of the Workshop's work, as when one that is not finished is sold (0x4C3A20), then finished.
				const bool current = reinterpret_cast<ManufactureRemoveFn>(Game::Resolve(Game::Address::ManufactureListRemove))(
					player + Game::Offset::PlayerManufactureList, nullptr, TrapToMake, type) != 0;
				if (current) std::memset(player + Game::Offset::PlayerManufactureProgress, 0, sizeof(std::uint16_t));
				reinterpret_cast<BlueprintRemoveFn>(Game::Resolve(Game::Address::BlueprintListRemove))(
					player + Game::Offset::PlayerBlueprints, nullptr, Load<std::uint16_t>(trap + ThingTag));
				reinterpret_cast<FinishFn>(Game::Resolve(Game::Address::TrapFinish))(trap);
				return;
			}
		}
		std::int32_t __fastcall PlaceTrapDetour(std::uint8_t* player, void* unused, std::int32_t x, std::int32_t y, std::uint32_t typeArgument) {
			const auto type = static_cast<std::uint8_t>(typeArgument);
			auto* trap = FindAdded(type);
			if (trap == nullptr) return originalPlaceTrap(player, unused, x, y, typeArgument);
			const auto before = asked;
			asked = type;
			const auto placed = originalPlaceTrap(player, unused, x, y, typeArgument);
			asked = before;
			if (placed != 0 && trap->builtAtOnce) Finish(player, x, y, type);
			return placed;
		}
		std::int32_t __fastcall CanPlaceDetour(std::uint8_t* world, void* unused, std::int32_t x, std::int32_t y, std::uint32_t playerTag) {
			const auto allowed = originalCanPlace(world, unused, x, y, playerTag);
			if (allowed == 0 || asked == 0) return allowed;
			auto* trap = FindAdded(asked);
			const auto* player = Thing(static_cast<std::uint16_t>(playerTag));
			return trap == nullptr || (player != nullptr && trap->Allows(x, y, player[Game::Offset::PlayerNumber])) ? allowed : 0;
		}
		std::int32_t __fastcall CursorDetour(std::uint8_t* interfaceObject) {
			const auto before = asked;
			asked = interfaceObject[Game::Offset::InterfaceHeldTrap];
			const auto result = originalCursor(interfaceObject);
			asked = before;
			return result;
		}
		std::uint32_t __fastcall AvailabilityDetour(std::uint8_t* player, void* unused, std::uint32_t type) {
			if (FindAdded(static_cast<std::uint8_t>(type)) == nullptr) return originalAvailability(player, unused, type);
			// The computer's keepers choose by chance among what they have; where a mod's trap belongs they cannot know
			// (the mod can have them place it).
			const auto caller = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
			for (const auto ai : Game::Address::AiTrapAvailabilityReturns) if (caller == Game::Resolve(ai)) return NotAvailable;
			return Game::StateAvailable;
		}

		bool Hook(std::uintptr_t address, std::initializer_list<std::uint8_t> bytes, void* detour, void** original) {
			const auto target = Game::Resolve(address);
			if (Memory::Matches(target, bytes) && HookManager::CreateHook(target, detour, original) && HookManager::EnableHook(target)) return true;
			HookManager::RemoveHook(target);
			return false;
		}
		bool EndsWith(const std::string& text, const char* end) { return text.ends_with(end); }
	}

	ITrapRegistry& TrapRegistry::Api() { return registry; }
	void TrapRegistry::SetCurrentMod(const std::string& name) { currentMod = name; }

	fs::path TrapRegistry::ListFor(const std::string& underData) {
		if (added.empty() || StringUtils::ToLower(underData) != StringUtils::ToLower(TrapsPath) || !Base()) return {};
		// Each time it is read, so the ids are this list's again after a level with a list of its own.
		auto list = *baseList;
		if (!AddTo(list, "the shared list")) return {};
		static fs::path merged;
		if (!merged.empty()) return merged;
		auto file = *baseFile;
		auto* section = file.Find(TrapsSection);
		if (section == nullptr) return {};
		LevelFiles::EncodeList(list, *section);
		merged = WriteCache(Paths::Root() / "cache", "Traps.kwd", file);
		if (!merged.empty()) Logger::Info("Trap registry: the game's trap list has " + std::to_string(baseList->records.size()) + " types and " + std::to_string(added.size()) + " added by mods.");
		return merged;
	}

	fs::path TrapRegistry::LevelListFor(const fs::path& path) {
		if (added.empty()) return {};
		const auto name = StringUtils::ToLower(path.filename().string());
		if (!EndsWith(name, "globals.kld") && !EndsWith(name, "traps.kld")) return {};
		std::string error;
		auto file = LevelFiles::ReadFile(path, error);
		auto* section = file ? file->Find(TrapsSection) : nullptr;
		if (section == nullptr) return {};
		auto list = LevelFiles::DecodeList(*section, TrapRecordSize, error);
		if (!list) {
			Logger::Warning("Trap registry: could not read the trap list in " + path.string() + " (" + error + "); it is read without the mods' traps.");
			return {};
		}
		if (!AddTo(*list, path.string())) return {};
		LevelFiles::EncodeList(*list, *section);
		const auto target = WriteCache(Paths::Root() / "cache" / "levels", "traps-" + path.filename().string(), *file);
		if (!target.empty()) Logger::Info("Trap registry: the level's trap list " + path.string() + " is read with the mods' traps added.");
		return target;
	}

	bool TrapRegistry::Place(std::uint8_t* player, std::uint8_t type, std::int32_t x, std::int32_t y) {
		return ready && player != nullptr && FindAdded(type) != nullptr && PlaceTrapDetour(player, nullptr, x, y, type) != 0;
	}

	void TrapRegistry::Install() {
		if (added.empty()) return;
		const auto code = [](std::uintptr_t address, std::initializer_list<std::uint8_t> bytes) { return Memory::Matches(Game::Resolve(address), bytes); };
		// and byte [esi + 0x10C], 0xDF in the finisher; the two lists' removals start by taking their list from ecx.
		const bool known = code(Game::Address::TrapFinish, { 0x56, 0x8B, 0xF1, 0x80, 0xA6, 0x0C, 0x01, 0x00, 0x00, 0xDF })
			&& code(Game::Address::ManufactureListRemove, { 0x83, 0xEC, 0x08, 0x53, 0x55, 0x56, 0x57, 0x8B, 0xF9, 0x33, 0xD2, 0x33, 0xDB, 0x8A, 0x87, 0x01, 0x08, 0x00, 0x00 })
			&& code(Game::Address::BlueprintListRemove, { 0x56, 0x57, 0x8B, 0xF9, 0x8A, 0x87, 0x03, 0x01, 0x00, 0x00 });
		// Placement first: without it the types stay unavailable, so no trap of a mod's can end up where it must not.
		ready = known
			&& Hook(Game::Address::PlayerPlaceTrap, { 0x83, 0xEC, 0x0C, 0x53, 0x8B, 0x5C, 0x24, 0x18, 0x55 }, reinterpret_cast<void*>(&PlaceTrapDetour), reinterpret_cast<void**>(&originalPlaceTrap))
			&& Hook(Game::Address::WorldCanPlaceTrap, { 0x8B, 0x44, 0x24, 0x0C, 0x8B, 0x54, 0x24, 0x08, 0x50 }, reinterpret_cast<void*>(&CanPlaceDetour), reinterpret_cast<void**>(&originalCanPlace))
			&& Hook(Game::Address::InterfaceTrapCursor, { 0x56, 0x8B, 0xF1, 0x57, 0x8B, 0x4E, 0x53 }, reinterpret_cast<void*>(&CursorDetour), reinterpret_cast<void**>(&originalCursor))
			&& Hook(Game::Address::PlayerTrapAvailability, { 0x8B, 0x41, 0x66, 0x53, 0x8B, 0x5C, 0x24, 0x08 }, reinterpret_cast<void*>(&AvailabilityDetour), reinterpret_cast<void**>(&originalAvailability));
		if (!ready) Logger::Warning("Trap registry: unexpected game code; the mods' traps are in the lists but nobody can build them.");
	}
}
