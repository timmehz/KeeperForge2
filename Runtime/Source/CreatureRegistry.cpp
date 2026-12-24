#include "CreatureRegistry.h"
#include "CreatureTransform.h"
#include "EffectRegistry.h"
#include "LevelFiles.h"
#include "Logger.h"
#include "ModData.h"
#include "Paths.h"
#include "ModTexts.h"
#include "ObjectRegistry.h"
#include "TrapRegistry.h"
#include "RoomRegistry.h"
#include "StringUtils.h"
#include <algorithm>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;

namespace KeeperForge2 {
	namespace {
		// The shared list, as a path under the game's Data folder.
		constexpr const char* SharedListPath = "editor\\Creatures.kwd";
		// Type ids are bytes; 0 is no type.
		constexpr std::size_t MostTypes = 255;
		constexpr std::size_t NameSize = LevelFiles::CreatureOffset::NameLength;

		class AddedType final : public ICreatureType {
			public:
				std::uint8_t id = 0;
				// The stock type it is a copy of (through copies of copies), 0 if it is not a copy.
				std::uint8_t copiedFrom = 0;
				// Its id in the list the game read last (LevelType).
				std::uint8_t levelId = 0;
				std::string mod;
				std::vector<std::uint8_t> record;
				std::uint8_t GetId() const override { return id; }
				std::uint8_t* GetRecord() override { return record.data(); }
				std::size_t GetRecordSize() const override { return record.size(); }
				std::string Name() const {
					const auto* text = reinterpret_cast<const char*>(record.data() + LevelFiles::CreatureOffset::Name);
					return std::string(text, strnlen(text, NameSize));
				}
		};

		// The shared list the game would read, read once when the first type is added.
		struct BaseList {
			fs::path path;
			LevelFiles::File file;
			LevelFiles::ListData list;
		};
		std::optional<BaseList> base;
		bool baseTried = false;
		std::vector<std::unique_ptr<AddedType>> added;
		std::string currentMod = "a mod";
		fs::path mergedPath;
		bool mergedTried = false;
		// Set once any list with the added types has been made: a type added after that would be missing from it.
		bool listsInUse = false;

		const BaseList* Base() {
			if (baseTried) return base ? &*base : nullptr;
			baseTried = true;
			const auto path = ModData::Find(SharedListPath);
			if (path.empty()) {
				Logger::Warning("Creature registry: the game's creature list (Data\\editor\\Creatures.kwd) was not found; mods cannot add creature types.");
				return nullptr;
			}
			std::string error;
			auto file = LevelFiles::ReadFile(path, error);
			const auto* section = file ? file->Find(LevelFiles::CreaturesSection) : nullptr;
			auto list = section ? LevelFiles::DecodeList(*section, LevelFiles::GameCreatureRecordSize, error) : std::nullopt;
			if (!list) {
				Logger::Warning("Creature registry: could not read the creature list " + path.string() + " (" + (error.empty() ? "no creature section" : error)
					+ "); mods cannot add creature types.");
				return nullptr;
			}
			base = BaseList{ path, std::move(*file), std::move(*list) };
			return &*base;
		}

		// The record of a type by id: a base type or one added before.
		const std::vector<std::uint8_t>* RecordOf(std::uint8_t id) {
			const auto* list = Base();
			if (list == nullptr || id == 0) return nullptr;
			if (id <= list->list.records.size()) return &list->list.records[id - 1u];
			for (const auto& type : added) if (type->id == id) return &type->record;
			return nullptr;
		}

		AddedType* Add(std::vector<std::uint8_t> record, const std::string& how) {
			const auto* list = Base();
			if (list == nullptr) return nullptr;
			if (listsInUse) {
				Logger::Warning("Creature registry: " + currentMod + " added a creature type after the game read its creature list; it is left out.");
				return nullptr;
			}
			const auto total = list->list.records.size() + added.size();
			if (total >= MostTypes) {
				Logger::Warning("Creature registry: " + currentMod + " could not add a creature type, there are already " + std::to_string(total) + ".");
				return nullptr;
			}
			record.resize(list->list.recordSize, 0);
			auto type = std::make_unique<AddedType>();
			type->id = static_cast<std::uint8_t>(total + 1);
			type->levelId = type->id;
			type->mod = currentMod;
			type->record = std::move(record);
			type->record[LevelFiles::CreatureOffset::TypeId] = type->id;
			Logger::Info("Creature registry: " + currentMod + " added creature type " + std::to_string(type->id) + " \"" + type->Name() + "\" (" + how + ").");
			added.push_back(std::move(type));
			return added.back().get();
		}

		// ---- Spells mods give creature types (CreatureSpells). A record has three: 0x18 bytes each, the spell at + 0x16.
		constexpr std::size_t RecordSpells = 0xDC4;
		constexpr std::size_t RecordSpellSize = 0x18;
		constexpr std::size_t RecordSpellId = 0x16;
		constexpr std::size_t RecordSpellCount = 3;
		std::map<std::uint8_t, CreatureRegistry::SpellChanges> spellChanges;
		// Whether the type and the spell exist (spell 0: none to check); warns when not.
		bool CanChange(std::uint8_t creatureType, std::uint8_t spell) {
			const std::string what = "Creature registry: " + currentMod + " could not change creature type " + std::to_string(creatureType) + "'s spells: ";
			if (RecordOf(creatureType) == nullptr) {
				Logger::Warning(what + "there is no such type.");
				return false;
			}
			if (spell != 0 && EffectRegistry::Api(EffectRegistry::List::Spells).FindId(std::to_string(spell).c_str()) == 0) {
				Logger::Warning(what + "there is no creature spell " + std::to_string(spell) + ".");
				return false;
			}
			return true;
		}

		class Registry final : public ICreatureRegistry {
			public:
				std::size_t GetBaseTypeCount() const override {
					const auto* list = Base();
					return list != nullptr ? list->list.records.size() : 0;
				}
				ICreatureType* AddCopy(std::uint8_t from, const char* name) override {
					const auto* source = RecordOf(from);
					if (source == nullptr) {
						Logger::Warning("Creature registry: " + currentMod + " asked to copy creature type " + std::to_string(from) + ", which does not exist.");
						return nullptr;
					}
					auto record = *source;
					if (name != nullptr) {
						std::fill_n(record.begin() + LevelFiles::CreatureOffset::Name, NameSize, std::uint8_t{ 0 });
						const auto length = std::min<std::size_t>(std::strlen(name), NameSize - 1);
						std::memcpy(record.data() + LevelFiles::CreatureOffset::Name, name, length);
					}
					auto* type = Add(std::move(record), "a copy of type " + std::to_string(from));
					if (type != nullptr) {
						type->copiedFrom = from;
						for (const auto& other : added) if (other->id == from) type->copiedFrom = other->copiedFrom;
					}
					return type;
				}
				ICreatureType* AddRecord(const void* record, std::size_t size) override {
					if (record == nullptr || size == 0) return nullptr;
					const auto* bytes = static_cast<const std::uint8_t*>(record);
					return Add(std::vector<std::uint8_t>(bytes, bytes + size), "its own record");
				}
				ICreatureType* Find(const char* name) override {
					if (name == nullptr) return nullptr;
					const auto wanted = StringUtils::ToLower(name);
					for (const auto& type : added) if (StringUtils::ToLower(type->Name()) == wanted) return type.get();
					return nullptr;
				}
				bool AddPowers(std::uint8_t creatureType, const CreaturePower* powers, std::size_t count) override {
					if (powers == nullptr || count == 0) return false;
					const std::string what = "Creature registry: " + currentMod + " could not give creature type " + std::to_string(creatureType) + " spells: ";
					if (RecordOf(creatureType) == nullptr) {
						Logger::Warning(what + "there is no such type.");
						return false;
					}
					for (std::size_t i = 0; i < count; ++i) {
						if (EffectRegistry::Api(EffectRegistry::List::Spells).FindId(std::to_string(powers[i].spellId).c_str()) == 0) {
							Logger::Warning(what + "there is no creature spell " + std::to_string(powers[i].spellId) + ".");
							return false;
						}
					}
					const auto have = spellChanges.find(creatureType);
					const auto before = CreatureRegistry::OwnPowerCount(creatureType) + (have != spellChanges.end() ? have->second.powers.size() : 0);
					if (count > CreatureRegistry::MostPowers || before + count > CreatureRegistry::MostPowers) {
						Logger::Warning(what + "it has " + std::to_string(before) + " and " + std::to_string(CreatureRegistry::MostPowers) + " is the most.");
						return false;
					}
					auto& kept = spellChanges[creatureType].powers;
					kept.insert(kept.end(), powers, powers + count);
					Logger::Info("Creature registry: " + currentMod + " gave creature type " + std::to_string(creatureType) + " " + std::to_string(count) + " spell(s).");
					return true;
				}
				bool SetPowerSelection(std::uint8_t creatureType, PowerSelection selection) override {
					if (!CanChange(creatureType, 0)) return false;
					spellChanges[creatureType].choice = selection;
					return true;
				}
				bool SetOwnPower(std::uint8_t creatureType, std::uint8_t place, CreaturePower power) override {
					if (place < 1 || place > RecordSpellCount || !CanChange(creatureType, power.spellId)) return false;
					spellChanges[creatureType].own[place - 1u] = power;
					return true;
				}
				bool SetSpecialAbility(std::uint8_t creatureType, std::uint8_t number, SpecialAbility ability) override {
					if (number < 1 || number > 2 || !CanChange(creatureType, 0)) return false;
					// The second key only knows Hypnotise, the first all the others.
					if (ability != SpecialAbility::None && (number == 2) != (ability == SpecialAbility::Hypnotise)) {
						Logger::Warning("Creature registry: " + currentMod + " gave creature type " + std::to_string(creatureType) + " a special ability that does not work as number "
							+ std::to_string(number) + "; it is left out.");
						return false;
					}
					spellChanges[creatureType].specials[number - 1u] = CreatureRegistry::SpellChanges::Special{ ability, {} };
					return true;
				}
				bool SetSpecialPower(std::uint8_t creatureType, std::uint8_t number, CreaturePower power) override {
					if (number < 1 || number > 2 || power.spellId == 0 || !CanChange(creatureType, power.spellId)) return false;
					spellChanges[creatureType].specials[number - 1u] = CreatureRegistry::SpellChanges::Special{ SpecialAbility::None, power };
					return true;
				}
				bool SetTransformation(std::uint8_t creatureType, std::uint8_t atLevel, std::uint8_t intoType) override {
					if (RecordOf(creatureType) == nullptr || RecordOf(intoType) == nullptr) {
						Logger::Warning("Creature registry: " + currentMod + " asked for creature type " + std::to_string(creatureType) + " to become type "
							+ std::to_string(intoType) + ", and one of them does not exist.");
						return false;
					}
					return CreatureTransform::Add(creatureType, atLevel, intoType, currentMod);
				}
		};
		Registry registry;

		class ModContentImpl final : public IModContent {
			public:
				ICreatureRegistry& Creatures() override { return registry; }
				IRoomRegistry& Rooms() override { return RoomRegistry::Api(); }
				std::uint16_t AddText(const char* text) override { return text != nullptr ? ModTexts::Add(text) : std::uint16_t{ 0 }; }
				IObjectRegistry& Objects() override { return ObjectRegistry::Api(); }
				ITrapRegistry& Traps() override { return TrapRegistry::Api(); }
				bool ReplaceWords(const char* words, const char* with) override { return words != nullptr && *words != 0 && with != nullptr && ModTexts::ReplaceWords(words, with); }
				IRecordList& CreatureSpells() override { return EffectRegistry::Api(EffectRegistry::List::Spells); }
				IRecordList& Shots() override { return EffectRegistry::Api(EffectRegistry::List::Shots); }
				IRecordList& Effects() override { return EffectRegistry::Api(EffectRegistry::List::Effects); }
				IRecordList& EffectElements() override { return EffectRegistry::Api(EffectRegistry::List::Elements); }
		};
		ModContentImpl content;

		// The base list with the added types after it, written to KeeperForge2\cache\Creatures.kwd.
		fs::path MakeMerged() {
			mergedTried = true;
			listsInUse = true;
			const auto* list = Base();
			if (list == nullptr) return {};
			auto merged = list->list;
			for (const auto& type : added) merged.records.push_back(type->record);
			auto file = list->file;
			auto* section = file.Find(LevelFiles::CreaturesSection);
			if (section == nullptr) return {};
			LevelFiles::EncodeList(merged, *section);
			std::error_code error;
			const auto folder = fs::absolute(Paths::Root() / "cache", error);
			fs::create_directories(folder, error);
			const auto path = folder / "Creatures.kwd";
			std::string writeError;
			if (!LevelFiles::WriteFile(path, file, writeError)) {
				Logger::Warning("Creature registry: could not write " + path.string() + " (" + writeError + "); the game reads its creature list without the added types.");
				return {};
			}
			Logger::Info("Creature registry: the game's creature list has " + std::to_string(list->list.records.size()) + " types and " + std::to_string(added.size())
				+ " added by mods (from " + list->path.string() + ").");
			return path;
		}
	}

	IModContent& CreatureRegistry::Content() { return content; }

	void CreatureRegistry::SetCurrentMod(const std::string& name) { currentMod = name; }

	fs::path CreatureRegistry::ListFor(const std::string& underData) {
		if (added.empty()) return {};
		if (StringUtils::ToLower(underData) != StringUtils::ToLower(SharedListPath)) return {};
		if (!mergedTried) mergedPath = MakeMerged();
		for (const auto& type : added) type->levelId = type->id;
		return mergedPath;
	}

	std::size_t CreatureRegistry::AddTo(LevelFiles::ListData& list, const std::string& what) {
		listsInUse = true;
		std::size_t count = 0;
		for (const auto& type : added) {
			const auto name = StringUtils::ToLower(type->Name());
			// Already there: a list our editor saved with the mods' types in it (or a type of the level's own by that name).
			const auto present = std::ranges::find_if(list.records, [&name](const std::vector<std::uint8_t>& record) {
				const auto* text = reinterpret_cast<const char*>(record.data());
				return StringUtils::ToLower(std::string(text, strnlen(text, (std::min)(record.size(), NameSize)))) == name;
			});
			if (present != list.records.end()) {
				type->levelId = static_cast<std::uint8_t>(present - list.records.begin() + 1);
				continue;
			}
			if (list.records.size() >= MostTypes) {
				Logger::Warning("Creature registry: " + what + " already has " + std::to_string(list.records.size()) + " creature types; \"" + type->Name()
					+ "\" and the mods' types after it are left out.");
				break;
			}
			auto record = type->record;
			if (list.recordSize != 0) record.resize(list.recordSize, 0);
			if (record.size() <= LevelFiles::CreatureOffset::TypeId) continue;
			const auto id = static_cast<std::uint8_t>(list.records.size() + 1);
			record[LevelFiles::CreatureOffset::TypeId] = id;
			type->levelId = id;
			// Ids follow the list's own types. A level with types of its own past the shared ones moves the mods' types on.
			if (id != type->id) {
				Logger::Warning("Creature registry: in " + what + " the mod type \"" + type->Name() + "\" is type " + std::to_string(id) + " (it is "
					+ std::to_string(type->id) + " elsewhere), as that list has creature types of its own.");
			}
			list.records.push_back(std::move(record));
			++count;
		}
		return count;
	}

	fs::path CreatureRegistry::LevelListFor(const fs::path& path) {
		if (added.empty()) return {};
		const auto fileName = StringUtils::ToLower(path.filename().string());
		if (!fileName.ends_with("creatures.kld") && !fileName.ends_with("globals.kld")) return {};
		std::string error;
		auto file = LevelFiles::ReadFile(path, error);
		auto* section = file ? file->Find(LevelFiles::CreaturesSection) : nullptr;
		if (section == nullptr) return {};
		auto list = LevelFiles::DecodeList(*section, LevelFiles::GameCreatureRecordSize, error);
		if (!list) {
			Logger::Warning("Creature registry: could not read the level's creature list " + path.string() + " (" + error + "); it is read without the mods' types.");
			return {};
		}
		if (AddTo(*list, path.string()) == 0) return {};
		LevelFiles::EncodeList(*list, *section);
		// One cache file per level list, by the order they were first opened, so two levels' lists of the same name do not meet.
		static std::vector<std::string> seen;
		const auto key = StringUtils::ToLower(path.lexically_normal().string());
		auto place = std::ranges::find(seen, key);
		if (place == seen.end()) place = seen.insert(seen.end(), key);
		std::error_code fsError;
		const auto folder = fs::absolute(Paths::Root() / "cache" / "levels", fsError);
		fs::create_directories(folder, fsError);
		const auto target = folder / (std::to_string(place - seen.begin()) + "-" + path.filename().string());
		if (!LevelFiles::WriteFile(target, *file, error)) {
			Logger::Warning("Creature registry: could not write " + target.string() + " (" + error + "); the level reads its creature list without the mods' types.");
			return {};
		}
		Logger::Info("Creature registry: the level's creature list " + path.string() + " is read with the mods' creature types added.");
		return target;
	}

	std::size_t CreatureRegistry::SharedTypeCount() {
		const auto* list = Base();
		return list != nullptr ? list->list.records.size() + added.size() : 0;
	}

	std::uint8_t CreatureRegistry::TypeByName(const std::string& name) {
		if (!name.empty() && name.size() <= 3 && std::ranges::all_of(name, [](char c) { return c >= '0' && c <= '9'; })) {
			const auto number = std::stoul(name);
			return number <= MostTypes ? static_cast<std::uint8_t>(number) : std::uint8_t{ 0 };
		}
		const auto* list = Base();
		if (list == nullptr) return 0;
		const auto wanted = StringUtils::ToLower(name);
		for (std::size_t i = 0; i < list->list.records.size(); ++i) {
			const auto* text = reinterpret_cast<const char*>(list->list.records[i].data());
			if (StringUtils::ToLower(std::string(text, strnlen(text, NameSize))) == wanted) return static_cast<std::uint8_t>(i + 1);
		}
		for (const auto& type : added) if (StringUtils::ToLower(type->Name()) == wanted) return type->id;
		return 0;
	}

	const std::map<std::uint8_t, CreatureRegistry::SpellChanges>& CreatureRegistry::TypesWithSpellChanges() { return spellChanges; }
	std::size_t CreatureRegistry::OwnPowerCount(std::uint8_t type) {
		const auto* record = RecordOf(type);
		if (record == nullptr || record->size() < RecordSpells + RecordSpellCount * RecordSpellSize) return 0;
		std::size_t count = 0;
		for (std::size_t i = 0; i < RecordSpellCount; ++i) if ((*record)[RecordSpells + i * RecordSpellSize + RecordSpellId] != 0) ++count;
		return count;
	}
	std::uint8_t CreatureRegistry::SpellByName(const std::string& name) {
		return static_cast<std::uint8_t>(EffectRegistry::Api(EffectRegistry::List::Spells).FindId(name.c_str()));
	}
	std::uint8_t CreatureRegistry::LevelType(std::uint8_t sharedType) {
		for (const auto& type : added) if (type->id == sharedType) return type->levelId;
		return sharedType;
	}

	std::uint8_t CreatureRegistry::CopiedFrom(const std::string& name) {
		const auto wanted = StringUtils::ToLower(name);
		for (const auto& type : added) if (StringUtils::ToLower(type->Name()) == wanted) return type->copiedFrom;
		return 0;
	}
}
