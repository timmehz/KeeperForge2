#include "EffectRegistry.h"
#include "GameAddresses.h"
#include "LevelFiles.h"
#include "Logger.h"
#include "Memory.h"
#include "ModData.h"
#include "Paths.h"
#include "StringUtils.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;

// The game makes its tables as long as the lists and finds a record by its id, so added ones need nothing else. Their ids are given
// as they are added and stay the same in every level, as records name each other by id (a spell its shot, a shot its effects, an
// effect its elements).
namespace KeeperForge2 {
	namespace {
		constexpr std::size_t NameSize = 32;
		// An art resource: its name, 64 characters, then flags, width, height (12 bits of fraction), frames and, a byte, the kind.
		constexpr std::size_t ResourceNameSize = 64;
		constexpr std::size_t ResourceFlags = 0x40;
		constexpr std::size_t ResourceWidth = 0x44;
		constexpr std::size_t ResourceHeight = 0x48;
		constexpr std::size_t ResourceFrames = 0x4C;
		constexpr std::size_t ResourceKind = 0x50;
		constexpr std::size_t ResourceSize = 0x54;
		constexpr std::uint32_t FlagThere = 0x1;
		constexpr std::uint32_t FlagAnimated = 0x4;
		constexpr std::uint32_t FlagOnce = 0x80;
		constexpr std::uint8_t KindAlpha = 2;
		constexpr std::uint8_t KindAdditive = 3;
		constexpr unsigned MostFrames = 32;
		// A light: x, y, z and radius (12 bits of fraction), flags (these add 256 to a color), red, green, blue.
		constexpr std::size_t Light = 0x74;
		constexpr std::size_t LightRadius = Light + 0xC;
		constexpr std::size_t LightFlags = Light + 0x10;
		constexpr std::size_t LightColor = Light + 0x14;
		constexpr std::uint32_t LightBrighter[3] = { 0x800, 0x1000, 0x2000 };
		constexpr std::size_t LightSize = 0x18;

		struct ListInfo {
			const char* what;
			// Under the game's Data folder, and how a level's own file of it ends (null: the game reads the shared list in every level,
			// and a level's own only changes records of it).
			const char* path;
			const char* levelEnding;
			std::uint32_t section;
			std::size_t recordSize;
			std::size_t idOffset;
			// 1 or 2 bytes.
			std::size_t idSize;
			// Its art resource (a spell's second, its picture on the panel), and whether it has a sprite and a light.
			std::size_t look;
			bool sprite;
			bool light;
		};
		// In the order of EffectRegistry::List. Sizes and ids [verified: stock files and the game's converters 0x56A560, 0x56E690,
		// 0x56AFE0, 0x56B570].
		constexpr std::array<ListInfo, 4> Infos = { {
			{ "creature spell", "editor\\CreatureSpells.kwd", "creaturespells.kld", 0xA0, 0x10A, 0xE6, 1, 0x74, false, false },
			{ "shot", "editor\\Shots.kwd", "shots.kld", 0x104, 0xEF, 0xBE, 1, 0x20, true, true },
			{ "effect", "editor\\Effects.kwd", nullptr, 0x10E, 0xF6, 0xB8, 2, 0x20, true, true },
			{ "effect element", "editor\\EffectElements.kwd", nullptr, 0xFA, 0xB6, 0xA0, 2, 0x20, true, false },
		} };

		std::string currentMod = "a mod";

		std::string NameOf(const std::vector<std::uint8_t>& record) {
			const auto* text = reinterpret_cast<const char*>(record.data());
			std::string name(text, strnlen(text, (std::min)(record.size(), NameSize)));
			// Some stock names end in a space.
			while (!name.empty() && name.back() == ' ') name.pop_back();
			return name;
		}
		std::size_t IdOf(const ListInfo& info, const std::vector<std::uint8_t>& record) {
			if (record.size() < info.idOffset + info.idSize) return 0;
			std::uint16_t id = record[info.idOffset];
			if (info.idSize == 2) id = static_cast<std::uint16_t>(id | (record[info.idOffset + 1] << 8));
			return id;
		}
		void SetId(const ListInfo& info, std::vector<std::uint8_t>& record, std::size_t id) {
			if (record.size() < info.idOffset + info.idSize) return;
			record[info.idOffset] = static_cast<std::uint8_t>(id);
			if (info.idSize == 2) record[info.idOffset + 1] = static_cast<std::uint8_t>(id >> 8);
		}

		class AddedRecord final : public IRecord {
			public:
				explicit AddedRecord(const ListInfo& about) : info(about) {}
				const ListInfo& info;
				std::uint16_t id = 0;
				// The one of the game's it was copied from, through copies of copies.
				std::uint16_t copiedFrom = 0;
				std::vector<std::uint8_t> record;
				std::uint16_t GetId() const override { return id; }
				std::uint8_t* GetRecord() override { return record.data(); }
				std::size_t GetRecordSize() const override { return record.size(); }
				void SetLook(const char* name) override {
					if (name == nullptr || record.size() < info.look + ResourceSize) return;
					std::fill_n(record.begin() + static_cast<std::ptrdiff_t>(info.look), ResourceNameSize, std::uint8_t{ 0 });
					std::memcpy(record.data() + info.look, name, (std::min)(std::strlen(name), ResourceNameSize - 1));
				}
				void SetSprite(const char* name, float size, unsigned frames, bool alpha, bool once) override {
					if (name == nullptr || !info.sprite || record.size() < info.look + ResourceSize) return;
					SetLook(name);
					frames = std::clamp(frames, 1u, MostFrames);
					const bool animated = frames > 1;
					auto* resource = record.data() + info.look;
					std::fill(resource + ResourceNameSize, resource + ResourceSize, std::uint8_t{ 0 });
					Put32(resource + ResourceFlags, FlagThere | (animated ? FlagAnimated : 0) | (animated && once ? FlagOnce : 0));
					const auto tiles = static_cast<std::uint32_t>(std::clamp(size, 0.0f, 16.0f) * 4096.0f);
					Put32(resource + ResourceWidth, tiles);
					Put32(resource + ResourceHeight, tiles);
					Put32(resource + ResourceFrames, animated ? frames : 0);
					resource[ResourceKind] = alpha ? KindAlpha : KindAdditive;
				}
				void SetLight(unsigned red, unsigned green, unsigned blue, float radius) override {
					if (!info.light || record.size() < Light + LightSize) return;
					Put32(record.data() + LightRadius, static_cast<std::uint32_t>(std::clamp(radius, 0.0f, 16.0f) * 4096.0f));
					std::uint32_t flags = 0;
					std::memcpy(&flags, record.data() + LightFlags, sizeof(flags));
					const unsigned colors[3] = { red, green, blue };
					for (std::size_t i = 0; i < 3; ++i) {
						const unsigned color = (std::min)(colors[i], 511u);
						flags = color > 255 ? flags | LightBrighter[i] : flags & ~LightBrighter[i];
						record[LightColor + i] = static_cast<std::uint8_t>(color > 255 ? color - 256 : color);
					}
					Put32(record.data() + LightFlags, flags);
				}
				static void Put32(std::uint8_t* at, std::uint32_t value) { std::memcpy(at, &value, sizeof(value)); }
		};

		class RecordList final : public IRecordList {
			public:
				explicit RecordList(const ListInfo& about) : info(about) {}
				std::uint16_t FindId(const char* name) override {
					if (name == nullptr || *name == 0 || !Base()) return 0;
					const std::string_view text = name;
					if (text.size() <= 5 && std::ranges::all_of(text, [](char c) { return c >= '0' && c <= '9'; })) {
						const auto number = std::stoul(std::string(text));
						return Record(number) != nullptr ? static_cast<std::uint16_t>(number) : std::uint16_t{ 0 };
					}
					const auto wanted = StringUtils::ToLower(std::string(text));
					for (const auto& record : baseList->records) if (StringUtils::ToLower(NameOf(record)) == wanted) return static_cast<std::uint16_t>(IdOf(info, record));
					for (const auto& one : added) if (StringUtils::ToLower(NameOf(one->record)) == wanted) return one->id;
					return 0;
				}
				IRecord* Find(const char* name) override {
					if (name == nullptr) return nullptr;
					const auto wanted = StringUtils::ToLower(name);
					for (const auto& one : added) if (StringUtils::ToLower(NameOf(one->record)) == wanted) return one.get();
					return nullptr;
				}
				IRecord* AddCopy(std::uint16_t from, const char* name) override {
					if (!Base()) return nullptr;
					const std::string what = std::string("Effect registry: ") + currentMod + " could not add a " + info.what + ": ";
					if (inUse) {
						Logger::Warning(what + "the game has read its list already.");
						return nullptr;
					}
					const auto* source = Record(from);
					if (source == nullptr || name == nullptr || *name == 0) {
						Logger::Warning(what + "there is no " + std::to_string(from) + " to copy, or it has no name.");
						return nullptr;
					}
					if (FindId(name) != 0) {
						Logger::Warning(what + "there is one called " + name + " already.");
						return nullptr;
					}
					const std::size_t id = highest + added.size() + 1;
					if (id > (info.idSize == 1 ? 0xFFu : 0xFFFFu)) {
						Logger::Warning(what + "there are " + std::to_string(id - 1) + " already.");
						return nullptr;
					}
					auto one = std::make_unique<AddedRecord>(info);
					one->id = static_cast<std::uint16_t>(id);
					one->record = *source;
					one->copiedFrom = from;
					for (const auto& other : added) if (other->id == from) one->copiedFrom = other->copiedFrom;
					std::fill_n(one->record.begin(), NameSize, std::uint8_t{ 0 });
					std::memcpy(one->record.data(), name, (std::min)(std::strlen(name), NameSize - 1));
					SetId(info, one->record, id);
					Logger::Info(std::string("Effect registry: ") + currentMod + " added the " + info.what + " \"" + NameOf(one->record) + "\" (" + std::to_string(id) + ", a copy of "
						+ std::to_string(from) + ").");
					added.push_back(std::move(one));
					return added.back().get();
				}

				std::vector<std::string> Names() {
					std::vector<std::string> names;
					if (!Base()) return names;
					names.resize(highest);
					for (const auto& record : baseList->records) if (const auto id = IdOf(info, record); id != 0) names[id - 1] = NameOf(record);
					for (const auto& one : added) names.push_back(NameOf(one->record));
					return names;
				}
				const std::vector<std::unique_ptr<AddedRecord>>& Added() const { return added; }
				const std::vector<std::uint8_t>* Record(std::size_t id) const {
					if (id == 0 || !baseList) return nullptr;
					for (const auto& record : baseList->records) if (IdOf(info, record) == id) return &record;
					for (const auto& one : added) if (one->id == id) return &one->record;
					return nullptr;
				}

				// The shared list with the added ones, made once.
				fs::path Merged(const std::string& underData) {
					if (added.empty() || StringUtils::ToLower(underData) != StringUtils::ToLower(info.path)) return {};
					inUse = true;
					if (mergedTried || !Base()) return merged;
					mergedTried = true;
					auto list = *baseList;
					auto file = *baseFile;
					auto* section = file.Find(info.section);
					if (section == nullptr) return {};
					AddTo(list);
					LevelFiles::EncodeList(list, *section);
					merged = Write(Paths::Root() / "cache", fs::path(info.path).filename().string(), file);
					if (!merged.empty()) {
						Logger::Info(std::string("Effect registry: the game's ") + info.what + " list has " + std::to_string(baseList->records.size()) + " and " + std::to_string(added.size())
							+ " added by mods.");
					}
					return merged;
				}
				// A level's own list with the added ones.
				fs::path ForLevel(const fs::path& path) {
					if (added.empty() || info.levelEnding == nullptr) return {};
					const auto name = StringUtils::ToLower(path.filename().string());
					if (!name.ends_with("globals.kld") && !name.ends_with(info.levelEnding)) return {};
					std::string error;
					auto file = LevelFiles::ReadFile(path, error);
					auto* section = file ? file->Find(info.section) : nullptr;
					if (section == nullptr) return {};
					auto list = LevelFiles::DecodeList(*section, info.recordSize, error);
					if (!list) {
						Logger::Warning("Effect registry: could not read the " + std::string(info.what) + " list in " + path.string() + " (" + error + "); it is read without the mods' ones.");
						return {};
					}
					std::size_t most = 0;
					for (const auto& record : list->records) most = (std::max)(most, IdOf(info, record));
					// Copies the level's editor saved, or the level's own: ids must stay what the other records say.
					if (most >= added.front()->id) {
						const bool same = std::ranges::all_of(added, [&](const auto& one) {
							return std::ranges::any_of(list->records, [&](const auto& record) { return IdOf(info, record) == one->id && NameOf(record) == NameOf(one->record); });
						});
						if (!same) {
							Logger::Warning("Effect registry: " + path.string() + " has a " + info.what + " of its own with the number " + std::to_string(most)
								+ ", which a mod's has; the mods' ones are missing in this level.");
						}
						return {};
					}
					AddTo(*list);
					LevelFiles::EncodeList(*list, *section);
					return Write(Paths::Root() / "cache" / "levels", std::string("effects") + std::to_string(info.section) + "-" + path.filename().string(), *file);
				}

			private:
				const ListInfo& info;
				std::optional<LevelFiles::File> baseFile;
				std::optional<LevelFiles::ListData> baseList;
				bool baseTried = false;
				std::size_t highest = 0;
				std::vector<std::unique_ptr<AddedRecord>> added;
				bool inUse = false;
				bool mergedTried = false;
				fs::path merged;

				bool Base() {
					if (baseTried) return baseList.has_value();
					baseTried = true;
					const auto path = ModData::Find(info.path);
					std::string error = "it was not found";
					if (!path.empty()) {
						baseFile = LevelFiles::ReadFile(path, error);
						const auto* section = baseFile ? baseFile->Find(info.section) : nullptr;
						if (section != nullptr) baseList = LevelFiles::DecodeList(*section, info.recordSize, error);
						else if (baseFile) error = "it has no such list";
					}
					if (baseList && baseList->recordSize < info.recordSize) {
						error = "its records are shorter than the game's";
						baseList.reset();
					}
					if (!baseList) {
						Logger::Warning("Effect registry: could not read the game's " + std::string(info.path) + " (" + error + "); mods cannot add to it.");
						return false;
					}
					for (const auto& record : baseList->records) highest = (std::max)(highest, IdOf(info, record));
					return true;
				}
				void AddTo(LevelFiles::ListData& list) const {
					for (const auto& one : added) {
						auto record = one->record;
						record.resize(list.recordSize, 0);
						// Whatever the mod wrote over it.
						SetId(info, record, one->id);
						list.records.push_back(std::move(record));
					}
				}
				fs::path Write(const fs::path& folder, const std::string& name, const LevelFiles::File& file) const {
					std::error_code error;
					const auto absolute = fs::absolute(folder, error);
					fs::create_directories(absolute, error);
					const auto path = absolute / name;
					std::string writeError;
					if (LevelFiles::WriteFile(path, file, writeError)) return path;
					Logger::Warning("Effect registry: could not write " + path.string() + " (" + writeError + "); the game reads it without the mods' ones.");
					return {};
				}
		};

		std::array<RecordList, 4>& Lists() {
			static std::array<RecordList, 4> lists = { RecordList(Infos[0]), RecordList(Infos[1]), RecordList(Infos[2]), RecordList(Infos[3]) };
			return lists;
		}

		// ---- Rules the game ties to a shot's number: a Lightning Shot strikes its target at once instead of flying, and does nothing
		// without one; Disruption kills at once. A copy has them while it still works as that shot does (the record's process). The
		// shot's number as these rules see it, by its real one.
		constexpr std::uint8_t LightningShot = 0x1E;
		constexpr std::uint8_t DisruptionShot = 0x2B;
		constexpr std::size_t ShotProcess = 0xC7;
		std::uint8_t ruleOf[256]{};
		// Each in place of reading the number and comparing it: only the flags are what the rule sees.
		// mov al, [ebx + 0x44]; cmp al, 0x1E (a spell cast by the AI)
		__declspec(naked) void CastRuleStub() {
			__asm {
				push ecx
				movzx ecx, byte ptr [ebx + 44h]
				mov al, cl
				cmp byte ptr ruleOf[ecx], 1Eh
				pop ecx
				ret
			}
		}
		// mov al, [ecx + 0x44]; push 0; cmp al, 0x1E (a possessed creature's, with a target)
		__declspec(naked) void PossessedTargetRuleStub() {
			__asm {
				push dword ptr [esp]
				mov dword ptr [esp + 4], 0
				push edx
				movzx edx, byte ptr [ecx + 44h]
				mov al, dl
				cmp byte ptr ruleOf[edx], 1Eh
				pop edx
				ret
			}
		}
		// mov cl, [eax + 0x44]; cmp cl, 0x1E (a possessed creature's, with none)
		__declspec(naked) void PossessedNoTargetRuleStub() {
			__asm {
				push edx
				movzx edx, byte ptr [eax + 44h]
				mov cl, dl
				cmp byte ptr ruleOf[edx], 1Eh
				pop edx
				ret
			}
		}
		// cmp byte [ebx + 0x124], 0x2B (a shot hitting a creature)
		__declspec(naked) void HitRuleStub() {
			__asm {
				push eax
				movzx eax, byte ptr [ebx + 124h]
				cmp byte ptr ruleOf[eax], 2Bh
				pop eax
				ret
			}
		}
	}

	std::vector<std::string> EffectRegistry::Names(List list) { return Lists()[static_cast<std::size_t>(list)].Names(); }

	void EffectRegistry::Install() {
		auto& shots = Lists()[static_cast<std::size_t>(List::Shots)];
		for (std::size_t i = 0; i < std::size(ruleOf); ++i) ruleOf[i] = static_cast<std::uint8_t>(i);
		bool needed = false;
		for (const auto& one : shots.Added()) {
			if (one->copiedFrom != LightningShot && one->copiedFrom != DisruptionShot) continue;
			const auto* original = shots.Record(one->copiedFrom);
			if (original == nullptr || (*original)[ShotProcess] != one->record[ShotProcess]) continue;
			ruleOf[one->id] = static_cast<std::uint8_t>(one->copiedFrom);
			needed = true;
		}
		if (!needed) return;
		struct Site {
			std::uintptr_t address;
			std::vector<std::uint8_t> expected;
			void (*stub)();
		};
		// [verified in the assembly]
		const Site sites[] = {
			{ Game::Address::SpellCastShotRule, { 0x8A, 0x43, 0x44, 0x3C, 0x1E }, &CastRuleStub },
			{ Game::Address::PossessedTargetShotRule, { 0x8A, 0x41, 0x44, 0x6A, 0x00, 0x3C, 0x1E }, &PossessedTargetRuleStub },
			{ Game::Address::PossessedNoTargetShotRule, { 0x8A, 0x48, 0x44, 0x80, 0xF9, 0x1E }, &PossessedNoTargetRuleStub },
			{ Game::Address::ShotHitRule, { 0x80, 0xBB, 0x24, 0x01, 0x00, 0x00, 0x2B }, &HitRuleStub },
		};
		for (const auto& site : sites) {
			if (Memory::Matches(Game::Resolve(site.address), site.expected)) continue;
			Logger::Warning("Effect registry: unexpected game code; copies of the Lightning Shot and Disruption lack their special rules.");
			return;
		}
		for (const auto& site : sites) {
			const auto at = Game::Resolve(site.address);
			Memory::WriteCall(at, reinterpret_cast<const void*>(site.stub));
			if (site.expected.size() > 5) Memory::Fill(at + 5, 0x90, site.expected.size() - 5);
		}
		Logger::Info("Effect registry: copies of the Lightning Shot and Disruption keep their special rules.");
	}

	IRecordList& EffectRegistry::Api(List list) { return Lists()[static_cast<std::size_t>(list)]; }
	void EffectRegistry::SetCurrentMod(const std::string& name) { currentMod = name; }

	fs::path EffectRegistry::ListFor(const std::string& underData) {
		for (auto& list : Lists()) {
			if (auto merged = list.Merged(underData); !merged.empty()) return merged;
		}
		return {};
	}

	fs::path EffectRegistry::LevelListFor(const fs::path& path) {
		// A Globals file holds both lists: each adds to what the one before made.
		fs::path made;
		for (auto& list : Lists()) {
			if (auto next = list.ForLevel(made.empty() ? path : made); !next.empty()) made = std::move(next);
		}
		return made;
	}
}
