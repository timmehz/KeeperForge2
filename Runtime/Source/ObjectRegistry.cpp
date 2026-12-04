#include "ObjectRegistry.h"
#include "LevelFiles.h"
#include "Logger.h"
#include "ModData.h"
#include "Paths.h"
#include "StringUtils.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;

// Built the way CreatureRegistry and RoomRegistry are. The game sizes its object table from the list's own count and finds a
// type by its number, so the added ones need nothing else.
namespace KeeperForge2 {
	namespace {
		constexpr const char* ObjectsPath = "editor\\Objects.kwd";
		constexpr std::uint32_t ObjectsSection = 0xF0;
		constexpr std::size_t ObjectRecordSize = 0x37E;
		constexpr std::size_t ObjectIdOffset = 0x35A;
		// The first art resource: its name (64 bytes), and its kind at + 0x50 (5 for an object's still mesh).
		constexpr std::size_t MeshResource = 0x20;
		constexpr std::size_t ResourceNameSize = 64;
		constexpr std::size_t ResourceKind = 0x50;
		constexpr std::uint8_t StillMeshKind = 5;
		constexpr std::size_t NameSize = 32;
		constexpr std::size_t MostIds = 255;

		class AddedObject final : public IObjectType {
			public:
				std::uint8_t id = 0;
				std::vector<std::uint8_t> record;
				std::uint8_t GetId() const override { return id; }
				std::uint8_t* GetRecord() override { return record.data(); }
				std::size_t GetRecordSize() const override { return record.size(); }
				void SetMesh(const char* name) override {
					if (name == nullptr || record.size() <= MeshResource + ResourceKind) return;
					std::fill_n(record.begin() + MeshResource, ResourceNameSize, std::uint8_t{ 0 });
					std::memcpy(record.data() + MeshResource, name, (std::min)(std::strlen(name), ResourceNameSize - 1));
					record[MeshResource + ResourceKind] = StillMeshKind;
				}
		};
		std::string NameOf(const std::vector<std::uint8_t>& record) {
			const auto* text = reinterpret_cast<const char*>(record.data());
			return std::string(text, strnlen(text, (std::min)(record.size(), NameSize)));
		}

		std::vector<std::unique_ptr<AddedObject>> added;
		std::string currentMod = "a mod";
		std::optional<LevelFiles::File> baseFile;
		std::optional<LevelFiles::ListData> baseList;
		bool baseTried = false;
		bool listsInUse = false;

		bool Base() {
			if (baseTried) return baseList.has_value();
			baseTried = true;
			const auto path = ModData::Find(ObjectsPath);
			std::string error = "it was not found";
			if (!path.empty()) {
				baseFile = LevelFiles::ReadFile(path, error);
				const auto* section = baseFile ? baseFile->Find(ObjectsSection) : nullptr;
				if (section != nullptr) baseList = LevelFiles::DecodeList(*section, ObjectRecordSize, error);
				else if (baseFile) error = "it has no object list";
			}
			if (!baseList) Logger::Warning("Object registry: could not read the game's " + std::string(ObjectsPath) + " (" + error + "); mods cannot add objects.");
			return baseList.has_value();
		}

		class Registry final : public IObjectRegistry {
			public:
				IObjectType* AddCopy(std::uint8_t from, const char* name) override {
					if (!Base()) return nullptr;
					if (listsInUse) {
						Logger::Warning("Object registry: " + currentMod + " added an object type after the game read its object list; it is left out.");
						return nullptr;
					}
					const auto source = std::ranges::find_if(baseList->records, [from](const auto& record) { return record.size() > ObjectIdOffset && record[ObjectIdOffset] == from; });
					if (name == nullptr || *name == 0 || source == baseList->records.end()) {
						Logger::Warning("Object registry: " + currentMod + " asked to copy object type " + std::to_string(from) + ", which does not exist, or gave no name.");
						return nullptr;
					}
					if (baseList->records.size() + added.size() >= MostIds) {
						Logger::Warning("Object registry: " + currentMod + " could not add an object type, there are already " + std::to_string(MostIds) + ".");
						return nullptr;
					}
					auto object = std::make_unique<AddedObject>();
					object->record = *source;
					std::fill_n(object->record.begin(), NameSize, std::uint8_t{ 0 });
					std::memcpy(object->record.data(), name, (std::min)(std::strlen(name), NameSize - 1));
					Logger::Info("Object registry: " + currentMod + " added the object type \"" + NameOf(object->record) + "\", a copy of type " + std::to_string(from) + ".");
					added.push_back(std::move(object));
					return added.back().get();
				}
		};
		Registry registry;

		// The added types after a list's own, with ids from its count on. From now on these are their ids.
		bool AddTo(LevelFiles::ListData& list, const std::string& what) {
			listsInUse = true;
			for (const auto& object : added) object->id = 0;
			std::size_t most = 0;
			for (const auto& record : list.records) if (record.size() > ObjectIdOffset) most = (std::max)(most, static_cast<std::size_t>(record[ObjectIdOffset]));
			// The game finds a type by its number in a table as long as the list, so the numbers have to be 1 to the count.
			if (most != list.records.size()) {
				Logger::Warning("Object registry: the types in " + what + " are not numbered 1 to " + std::to_string(list.records.size()) + "; mods' objects are left out of it.");
				return false;
			}
			bool changed = false;
			for (const auto& object : added) {
				const auto own = std::ranges::find_if(list.records, [&](const auto& record) { return NameOf(record) == NameOf(object->record); });
				if (own != list.records.end()) {
					object->id = (*own)[ObjectIdOffset];
					continue;
				}
				const auto id = list.records.size() + 1;
				if (id > MostIds) {
					Logger::Warning("Object registry: " + what + " has no room for \"" + NameOf(object->record) + "\".");
					continue;
				}
				auto record = object->record;
				if (list.recordSize != 0) record.resize(list.recordSize, 0);
				if (record.size() <= ObjectIdOffset) continue;
				record[ObjectIdOffset] = static_cast<std::uint8_t>(id);
				object->id = static_cast<std::uint8_t>(id);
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
			Logger::Warning("Object registry: could not write " + path.string() + " (" + writeError + "); the game reads it without the mods' objects.");
			for (const auto& object : added) object->id = 0;
			return {};
		}
		bool EndsWith(const std::string& text, const char* end) { return text.ends_with(end); }
	}

	IObjectRegistry& ObjectRegistry::Api() { return registry; }
	void ObjectRegistry::SetCurrentMod(const std::string& name) { currentMod = name; }

	fs::path ObjectRegistry::ListFor(const std::string& underData) {
		if (added.empty() || StringUtils::ToLower(underData) != StringUtils::ToLower(ObjectsPath) || !Base()) return {};
		// Each time it is read, so the ids are this list's again after a level with a list of its own.
		auto list = *baseList;
		if (!AddTo(list, "the shared list")) return {};
		static fs::path merged;
		if (!merged.empty()) return merged;
		auto file = *baseFile;
		auto* section = file.Find(ObjectsSection);
		if (section == nullptr) return {};
		LevelFiles::EncodeList(list, *section);
		merged = WriteCache(Paths::Root() / "cache", "Objects.kwd", file);
		if (!merged.empty()) Logger::Info("Object registry: the game's object list has " + std::to_string(baseList->records.size()) + " types and " + std::to_string(added.size()) + " added by mods.");
		return merged;
	}

	fs::path ObjectRegistry::LevelListFor(const fs::path& path) {
		if (added.empty()) return {};
		const auto name = StringUtils::ToLower(path.filename().string());
		if (!EndsWith(name, "globals.kld") && !EndsWith(name, "objects.kld")) return {};
		std::string error;
		auto file = LevelFiles::ReadFile(path, error);
		auto* section = file ? file->Find(ObjectsSection) : nullptr;
		if (section == nullptr) return {};
		auto list = LevelFiles::DecodeList(*section, ObjectRecordSize, error);
		if (!list) {
			Logger::Warning("Object registry: could not read the object list in " + path.string() + " (" + error + "); it is read without the mods' objects.");
			return {};
		}
		if (!AddTo(*list, path.string())) return {};
		LevelFiles::EncodeList(*list, *section);
		const auto target = WriteCache(Paths::Root() / "cache" / "levels", "objects-" + path.filename().string(), *file);
		if (!target.empty()) Logger::Info("Object registry: the level's object list " + path.string() + " is read with the mods' objects added.");
		return target;
	}
}
