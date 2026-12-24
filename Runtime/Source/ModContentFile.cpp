#include "ModContentFile.h"
#include "CreatureRegistry.h"
#include "EffectRegistry.h"
#include "Logger.h"
#include "RoomRegistry.h"
#include "StringUtils.h"
#include <algorithm>
#include <charconv>
#include <initializer_list>
#include <iterator>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;

// The no-code way to add rooms and creature types. Lines, in order:
//   room.<Name>.copy: <room name or number>          a new room, a copy of that one (and of its terrain), behaving as it does
//   room.<Name>.name: <text>                         its name as the game shows it
//   room.<Name>.description: <text>                  its description as the game shows it
//   room.<Name>.cost: <gold>                         its price per tile
//   room.<Name>.resource.<0 to 10>: <file name>      the name of one of its 11 art resources
//   room.<Name>.set.<offset>: <hex bytes>            bytes of its room record (Rooms.kwd layout)
//   room.<Name>.terrain.set.<offset>: <hex bytes>    bytes of its terrain record (Terrain.kwd layout)
//   creature.<Name>.copy: <creature name or number>  a new creature type, a copy of that one
//   creature.<Name>.spells: <spell> at <level>, ...  spells for it, one of the game's or a new one (docs/game/creature-spells.md)
//   creature.<Name>.spell-choice: <in turn or random>  which of its ready spells it uses
//   creature.<Name>.spell.<1 to 3>: <spell> at <level>, or none   in place of one of its own three
//   creature.<Name>.special.<1 or 2>: <ability>, <spell> at <level>, or none   its special ability on key 5 or 6
//   creature.<Name>.set.<offset>: <hex bytes>        bytes of its record (Creatures.kwd layout, docs/game/creature-types.md)
//   creature.<Name>.transform: <creature> at <level>  it becomes that creature at that level (docs/game/creature-transform.md)
//   spell, shot, effect or element .<Name>.copy: <name or number>   a new creature spell, shot, effect or effect element
//   <the same>.<Name>.<field>: <value>               one of its fields (RecordFields below)
//   <the same>.<Name>.set.<offset>: <hex bytes>      bytes of its record (docs/game/effects.md)
// Offsets are decimal or 0x hex. '#' starts a comment at the start of a line or after a space.
namespace KeeperForge2 {
	namespace {
		// The room record's 11 art resources (0x54 bytes each, the name the first 64 characters): docs/game/room-types.md.
		constexpr std::size_t RoomResources[] = { 0x20, 0x74, 0xC8, 0x11C, 0x170, 0x1C4, 0x218, 0x26C, 0x2C0, 0x314, 0x3C7 };
		constexpr std::size_t ResourceNameSize = 64;
		// Names are the first 32 characters of a record, so none of the ids or other fields.
		constexpr std::size_t NameSize = 32;

		std::string Trim(std::string_view text) {
			const auto first = text.find_first_not_of(" \t\r");
			if (first == std::string_view::npos) return {};
			const auto last = text.find_last_not_of(" \t\r");
			return std::string(text.substr(first, last - first + 1));
		}
		std::optional<std::size_t> ParseOffset(std::string_view text);
		// "<spell> at <level>"; without a level it comes at 1.
		std::optional<CreaturePower> ParsePower(const std::string& item, std::string& problem) {
			const auto at = StringUtils::ToLower(item).rfind(" at ");
			const auto level = at == std::string::npos ? std::optional<std::size_t>{ 1 } : ParseOffset(Trim(std::string_view(item).substr(at + 4)));
			const auto name = at == std::string::npos ? item : Trim(std::string_view(item).substr(0, at));
			const auto spell = CreatureRegistry::SpellByName(name);
			if (spell == 0) problem = "no creature spell called \"" + name + "\"";
			else if (!level || *level < 1 || *level > 10) problem = "the level of " + name + " is a number from 1 to 10";
			else return CreaturePower{ spell, static_cast<std::uint8_t>(*level) };
			return std::nullopt;
		}
		struct AbilityName {
			const char* name;
			SpecialAbility ability;
		};
		constexpr AbilityName AbilityNames[] = {
			{ "none", SpecialAbility::None },
			{ "pick up workers", SpecialAbility::PickUpWorkers },
			{ "turn to bat", SpecialAbility::TurnToBat },
			{ "hypnotise", SpecialAbility::Hypnotise },
			{ "disguise", SpecialAbility::Disguise },
			{ "pray", SpecialAbility::Pray },
			{ "fear attack", SpecialAbility::FearAttack },
		};
		std::optional<std::size_t> ParseOffset(std::string_view text) {
			std::size_t value = 0;
			int base = 10;
			if (text.starts_with("0x") || text.starts_with("0X")) {
				text.remove_prefix(2);
				base = 16;
			}
			const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value, base);
			if (text.empty() || error != std::errc{} || end != text.data() + text.size()) return std::nullopt;
			return value;
		}
		std::optional<std::vector<std::uint8_t>> ParseBytes(std::string_view text) {
			std::vector<std::uint8_t> bytes;
			std::size_t at = 0;
			while (at < text.size()) {
				if (text[at] == ' ' || text[at] == '\t') { ++at; continue; }
				unsigned value = 0;
				const auto [end, error] = std::from_chars(text.data() + at, text.data() + (std::min)(at + 2, text.size()), value, 16);
				if (error != std::errc{} || end != text.data() + (std::min)(at + 2, text.size())) return std::nullopt;
				bytes.push_back(static_cast<std::uint8_t>(value));
				at += 2;
			}
			if (bytes.empty()) return std::nullopt;
			return bytes;
		}
		// Ids KeeperForge2 sets: a room record's type and terrain, a terrain record's id, a creature record's type.
		constexpr std::initializer_list<std::size_t> RoomIds = { 0x392, 0x394, 0x3C2 };
		constexpr std::initializer_list<std::size_t> TerrainIds = { 0x1D6 };
		constexpr std::initializer_list<std::size_t> CreatureIds = { 0xF4B };
		// The fields of spells, shots, effects and elements by name. A field holds the id of another record, or a number. Numbers with
		// fixed set are tiles, kept in 1/4096ths. [offsets verified in the game's converters, meanings from the stock files]
		struct RecordField {
			const char* kind;
			const char* name;
			std::size_t offset;
			std::size_t size;
			// The kind of record it names, or null for a number.
			const char* names;
			bool fixed = false;
			// Where its most goes when the record has a least and a most: both get the value.
			std::size_t most = 0;
		};
		constexpr RecordField RecordFields[] = {
			{ "spell", "shot", 0xE7, 1, "shot" },
			{ "shot", "damage", 0x98, 4, nullptr },
			{ "shot", "speed", 0x94, 4, nullptr, true },
			{ "shot", "lifetime", 0xBC, 2, nullptr },
			{ "shot", "effect-flying", 0xAC, 2, "effect" },
			{ "shot", "effect-start", 0xAE, 2, "effect" },
			{ "shot", "effect-end", 0xB0, 2, "effect" },
			{ "shot", "effect-hit-wall", 0xB4, 2, "effect" },
			{ "shot", "effect-hit-lava", 0xB6, 2, "effect" },
			{ "shot", "effect-hit-water", 0xB8, 2, "effect" },
			{ "shot", "effect-hit-thing", 0xBA, 2, "effect" },
			{ "shot", "shot-end", 0xBF, 1, "shot" },
			{ "shot", "shot-hit-wall", 0xC1, 1, "shot" },
			{ "shot", "shot-hit-lava", 0xC2, 1, "shot" },
			{ "shot", "shot-hit-water", 0xC3, 1, "shot" },
			{ "shot", "shot-hit-thing", 0xC4, 1, "shot" },
			{ "effect", "lifetime", 0xBA, 2, nullptr, false, 0xBC },
			{ "effect", "effect-next", 0xC0, 2, "effect" },
			{ "effect", "effect-end", 0xC2, 2, "effect" },
			{ "effect", "amount", 0xF3, 1, nullptr },
			{ "element", "lifetime", 0xA2, 2, nullptr, false, 0xA4 },
			{ "element", "size", 0x90, 4, nullptr, true, 0x94 },
		};
		// An effect's elements: up to eight ids.
		constexpr std::size_t EffectElementIds = 0xCA;
		constexpr std::size_t MostEffectElements = 8;
		IRecordList* RecordListOf(std::string_view kind) {
			if (kind == "spell") return &EffectRegistry::Api(EffectRegistry::List::Spells);
			if (kind == "shot") return &EffectRegistry::Api(EffectRegistry::List::Shots);
			if (kind == "effect") return &EffectRegistry::Api(EffectRegistry::List::Effects);
			if (kind == "element") return &EffectRegistry::Api(EffectRegistry::List::Elements);
			return nullptr;
		}
		// A number such as 50 or 0.9 (an id's field: the record's name, its number, or none).
		std::optional<std::uint32_t> FieldValue(const RecordField& field, const std::string& value, std::string& problem) {
			if (field.names != nullptr) {
				if (StringUtils::ToLower(value) == "none") return 0u;
				const auto id = RecordListOf(field.names)->FindId(value.c_str());
				if (id == 0) {
					problem = std::string("no ") + field.names + " called " + value;
					return std::nullopt;
				}
				return id;
			}
			double number = 0;
			const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), number);
			const double most = field.size == 1 ? 255.0 : field.size == 2 ? 65535.0 : 2147483647.0;
			if (field.fixed) number *= 4096.0;
			if (error != std::errc{} || end != value.data() + value.size() || !(number >= 0 && number <= most)) {
				problem = std::string(field.name) + " is a number from 0 up that fits the record";
				return std::nullopt;
			}
			return static_cast<std::uint32_t>(number + 0.5);
		}
		// The words of a value, split at spaces.
		std::vector<std::string> Words(const std::string& value) {
			std::vector<std::string> words;
			std::size_t at = 0;
			while ((at = value.find_first_not_of(" \t", at)) != std::string::npos) {
				const auto end = (std::min)(value.find_first_of(" \t", at), value.size());
				words.push_back(value.substr(at, end - at));
				at = end;
			}
			return words;
		}
		std::optional<float> Number(const std::string& word) {
			float number = 0;
			const auto [end, error] = std::from_chars(word.data(), word.data() + word.size(), number);
			if (word.empty() || error != std::errc{} || end != word.data() + word.size() || !(number >= 0 && number <= 100000.0f)) return std::nullopt;
			return number;
		}
		// "<name> <size> [frames] [alpha] [once]"
		bool PutSprite(IRecord& record, const std::string& value) {
			const auto words = Words(value);
			if (words.size() < 2 || words[0].size() >= ResourceNameSize) return false;
			const auto size = Number(words[1]);
			if (!size) return false;
			unsigned frames = 1;
			bool alpha = false;
			bool once = false;
			for (std::size_t i = 2; i < words.size(); ++i) {
				const auto word = StringUtils::ToLower(words[i]);
				if (word == "alpha") alpha = true;
				else if (word == "once") once = true;
				else if (const auto number = Number(word); number && i == 2 && *number >= 1 && *number <= 32) frames = static_cast<unsigned>(*number);
				else return false;
			}
			record.SetSprite(words[0].c_str(), *size, frames, alpha, once);
			return true;
		}
		// "<red> <green> <blue> <radius>"
		bool PutLight(IRecord& record, const std::string& value) {
			const auto words = Words(value);
			if (words.size() != 4) return false;
			float numbers[4]{};
			for (std::size_t i = 0; i < 4; ++i) {
				const auto number = Number(words[i]);
				if (!number || (i < 3 && *number > 511)) return false;
				numbers[i] = *number;
			}
			record.SetLight(static_cast<unsigned>(numbers[0]), static_cast<unsigned>(numbers[1]), static_cast<unsigned>(numbers[2]), numbers[3]);
			return true;
		}
		// Writes bytes into a record, if they fit and do not touch its name (the key's) or ids KeeperForge2 sets.
		bool Put(std::uint8_t* record, std::size_t size, std::size_t offset, const std::vector<std::uint8_t>& bytes, std::initializer_list<std::size_t> ids,
			std::string& problem) {
			if (offset < NameSize) {
				problem = "the first 32 bytes are the name, given by the line's key";
				return false;
			}
			for (const auto id : ids) {
				if (id >= offset && id < offset + bytes.size()) {
					problem = "it would change an id KeeperForge2 gives (offset " + std::to_string(id) + ")";
					return false;
				}
			}
			if (offset + bytes.size() > size) {
				problem = "it runs past the record's " + std::to_string(size) + " bytes";
				return false;
			}
			std::memcpy(record + offset, bytes.data(), bytes.size());
			return true;
		}
	}

	void ModContentFile::Apply(const fs::path& path, const std::string& mod) {
		std::error_code error;
		if (!fs::is_regular_file(path, error)) return;
		std::ifstream input(path, std::ios::binary);
		if (!input.is_open()) {
			Logger::Warning("Mod content: could not read " + path.string() + ".");
			return;
		}
		const std::string who = mod + " (content.yml)";
		CreatureRegistry::SetCurrentMod(who);
		EffectRegistry::SetCurrentMod(who);
		RoomRegistry::SetCurrentMod(who);
		auto& content = CreatureRegistry::Content();
		std::string line;
		std::size_t number = 0;
		std::size_t made = 0;
		std::size_t changes = 0;
		const auto warn = [&](const std::string& why) { Logger::Warning("Mod content: " + path.string() + " line " + std::to_string(number) + ": " + why + "; the line is left out."); };
		while (std::getline(input, line)) {
			++number;
			// A comment: at the start, or a '#' after whitespace.
			for (std::size_t i = 0; i < line.size(); ++i) {
				if (line[i] == '#' && (i == 0 || line[i - 1] == ' ' || line[i - 1] == '\t')) {
					line.resize(i);
					break;
				}
			}
			const auto content_ = Trim(line);
			if (content_.empty()) continue;
			const auto colon = content_.find(':');
			if (colon == std::string::npos) {
				warn("no ':' between what and value");
				continue;
			}
			const std::string key = Trim(std::string_view(content_).substr(0, colon));
			const std::string value = Trim(std::string_view(content_).substr(colon + 1));
			const auto firstDot = key.find('.');
			const std::string kind = StringUtils::ToLower(key.substr(0, firstDot == std::string::npos ? key.size() : firstDot));
			if (firstDot == std::string::npos || (kind != "room" && kind != "creature" && RecordListOf(kind) == nullptr)) {
				warn("it must start with room., creature., spell., shot., effect. or element.");
				continue;
			}
			// Spells, shots, effects and elements: <kind>.<Name>.<field>, with set.<offset> the one field with a dot in it.
			if (auto* records = RecordListOf(kind)) {
				const auto lower = StringUtils::ToLower(key);
				auto fieldDot = lower.rfind(".set.");
				if (fieldDot == std::string::npos || fieldDot < firstDot) fieldDot = lower.rfind('.');
				if (fieldDot <= firstDot + 1) {
					warn("no field after the name");
					continue;
				}
				const std::string name = key.substr(firstDot + 1, fieldDot - firstDot - 1);
				const std::string field = lower.substr(fieldDot + 1);
				if (name.size() >= NameSize) {
					warn("the name is longer than 31 characters");
					continue;
				}
				if (field == "copy") {
					const auto from = records->FindId(value.c_str());
					if (from == 0) warn("no " + kind + " called " + value);
					else if (records->AddCopy(from, name.c_str()) != nullptr) ++made;
					continue;
				}
				auto* one = records->Find(name.c_str());
				if (one == nullptr) {
					warn(name + " was not made yet (its copy line comes first)");
					continue;
				}
				std::string problem;
				if (field == "sprite" && kind != "spell") {
					if (!PutSprite(*one, value)) problem = "sprite is a picture's name, its size in tiles, and then, if wanted, its number of frames (2 to 32), alpha, once";
				}
				else if (field == "light" && (kind == "shot" || kind == "effect")) {
					if (!PutLight(*one, value)) problem = "light is red, green, blue (0 to 511) and the radius in tiles";
				}
				else if (field == "look") {
					if (value.size() >= ResourceNameSize) problem = "the file name is longer than 63 characters";
					else one->SetLook(value.c_str());
				}
				else if (field == "elements" && kind == "effect") {
					std::vector<std::uint8_t> ids;
					for (std::size_t start = 0; start <= value.size() && problem.empty();) {
						const auto comma = (std::min)(value.find(',', start), value.size());
						const auto item = Trim(std::string_view(value).substr(start, comma - start));
						start = comma + 1;
						const auto id = RecordListOf("element")->FindId(item.c_str());
						if (id == 0) problem = "no element called " + item;
						ids.push_back(static_cast<std::uint8_t>(id));
						ids.push_back(static_cast<std::uint8_t>(id >> 8));
					}
					if (problem.empty() && ids.size() > MostEffectElements * 2) problem = "an effect has eight elements at most";
					if (problem.empty()) {
						ids.resize(MostEffectElements * 2, 0);
						std::memcpy(one->GetRecord() + EffectElementIds, ids.data(), ids.size());
					}
				}
				else if (field.starts_with("set.")) {
					const auto offset = ParseOffset(std::string_view(field).substr(4));
					const auto bytes = ParseBytes(value);
					if (!offset || !bytes) problem = "set needs an offset (such as 0x98) and hex bytes (such as 2C 01)";
					// The id is put right when the list is written.
					else Put(one->GetRecord(), one->GetRecordSize(), *offset, *bytes, {}, problem);
				}
				else {
					const auto known = std::ranges::find_if(RecordFields, [&](const RecordField& each) { return kind == each.kind && field == each.name; });
					if (known == std::end(RecordFields)) problem = "a " + kind + " has no field called " + field;
					else if (const auto raw = FieldValue(*known, value, problem)) {
						std::memcpy(one->GetRecord() + known->offset, &*raw, known->size);
						if (known->most != 0) std::memcpy(one->GetRecord() + known->most, &*raw, known->size);
					}
				}
				if (problem.empty()) ++changes;
				else warn(problem);
				continue;
			}
			// What the line changes: found from the end, as a name may hold dots.
			const auto lowerKey = StringUtils::ToLower(key);
			std::string field;
			std::size_t nameEnd = std::string::npos;
			for (const char* marker : { ".terrain.set.", ".resource.", ".set." }) {
				const auto at = lowerKey.rfind(marker);
				if (at != std::string::npos && at > firstDot) {
					nameEnd = at;
					field = lowerKey.substr(at + 1);
					break;
				}
			}
			// The whole-word fields: copy, for rooms name, description and cost, for creatures their spells and special abilities.
			for (const char* word : { "copy", "name", "description", "cost", "spells", "spell-choice", "spell.1", "spell.2", "spell.3", "special.1", "special.2", "transform" }) {
				const std::string ending = std::string(".") + word;
				if (nameEnd == std::string::npos && lowerKey.ends_with(ending)) {
					nameEnd = lowerKey.size() - ending.size();
					field = word;
				}
			}
			if (nameEnd == std::string::npos || nameEnd <= firstDot + 1) {
				warn("no copy, name, description, cost, spells, spell-choice, spell.1 to 3, special.1 or 2, transform, resource, set or terrain.set after the name");
				continue;
			}
			const std::string name = key.substr(firstDot + 1, nameEnd - firstDot - 1);
			if (name.size() >= NameSize) {
				warn("the name is longer than 31 characters");
				continue;
			}
			if (field == "copy") {
				if (kind == "room") {
					const auto from = RoomRegistry::TypeByName(value);
					if (from == 0) warn("no room called " + value);
					else if (content.Rooms().Find(name.c_str()) != nullptr) warn("a room called " + name + " was added already");
					else if (content.Rooms().AddCopy(from, name.c_str()) != nullptr) ++made;
				}
				else {
					const auto from = CreatureRegistry::TypeByName(value);
					if (from == 0) warn("no creature called " + value);
					else if (content.Creatures().Find(name.c_str()) != nullptr) warn("a creature called " + name + " was added already");
					else if (content.Creatures().AddCopy(from, name.c_str()) != nullptr) ++made;
				}
				continue;
			}
			// What it becomes at a level: for the game's own creatures too.
			if (field == "transform") {
				const auto type = kind == "creature" ? CreatureRegistry::TypeByName(name) : std::uint8_t{ 0 };
				if (type == 0) {
					warn(kind == "creature" ? "no creature called " + name : "transform is for creatures");
					continue;
				}
				const auto at = StringUtils::ToLower(value).rfind(" at ");
				const auto level = at == std::string::npos ? std::optional<std::size_t>{} : ParseOffset(Trim(std::string_view(value).substr(at + 4)));
				const auto into = at == std::string::npos ? std::uint8_t{ 0 } : CreatureRegistry::TypeByName(Trim(std::string_view(value).substr(0, at)));
				if (!level || *level < 1 || *level > 10) {
					warn("transform is <creature> at <level>, the level 1 to 10");
					continue;
				}
				if (into == 0) {
					warn("no creature called " + Trim(std::string_view(value).substr(0, at)));
					continue;
				}
				if (content.Creatures().SetTransformation(type, static_cast<std::uint8_t>(*level), into)) ++changes;
				continue;
			}
			// Spells: for the game's own creatures too.
			if (field == "spells" || field == "spell-choice" || field.starts_with("spell.") || field.starts_with("special.")) {
				const auto type = kind == "creature" ? CreatureRegistry::TypeByName(name) : std::uint8_t{ 0 };
				if (type == 0) {
					warn(kind == "creature" ? "no creature called " + name : "spells, spell-choice, spell and special are for creatures");
					continue;
				}
				if (field == "spell-choice") {
					const auto choice = StringUtils::ToLower(value);
					if (choice != "in turn" && choice != "random") {
						warn("spell-choice is in turn or random");
						continue;
					}
					if (content.Creatures().SetPowerSelection(type, choice == "random" ? PowerSelection::Random : PowerSelection::Rotation)) ++changes;
					continue;
				}
				std::string problem;
				if (field.starts_with("spell.") || field.starts_with("special.")) {
					const bool special = field.starts_with("special.");
					const auto number = static_cast<std::uint8_t>(field.back() - '0');
					const auto wanted = StringUtils::ToLower(value);
					const auto known = std::ranges::find_if(AbilityNames, [&wanted](const AbilityName& each) { return wanted == each.name; });
					bool done = false;
					if (special && known != std::end(AbilityNames)) done = content.Creatures().SetSpecialAbility(type, number, known->ability);
					else if (!special && wanted == "none") done = content.Creatures().SetOwnPower(type, number, {});
					else if (const auto power = ParsePower(value, problem)) {
						done = special ? content.Creatures().SetSpecialPower(type, number, *power) : content.Creatures().SetOwnPower(type, number, *power);
					}
					if (!problem.empty()) warn(problem);
					if (done) ++changes;
					continue;
				}
				std::vector<CreaturePower> powers;
				for (std::size_t start = 0; start <= value.size() && problem.empty();) {
					const auto comma = (std::min)(value.find(',', start), value.size());
					const auto item = Trim(std::string_view(value).substr(start, comma - start));
					start = comma + 1;
					if (const auto power = ParsePower(item, problem)) powers.push_back(*power);
				}
				if (!problem.empty()) warn(problem);
				else if (content.Creatures().AddPowers(type, powers.data(), powers.size())) ++changes;
				continue;
			}
			// A change: to a thing this file (or a mod before it) added.
			std::uint8_t* record = nullptr;
			std::size_t size = 0;
			IRoomType* room = kind == "room" ? content.Rooms().Find(name.c_str()) : nullptr;
			ICreatureType* creature = kind == "creature" ? content.Creatures().Find(name.c_str()) : nullptr;
			if (room == nullptr && creature == nullptr) {
				warn(name + " was not made yet (its copy line comes first)");
				continue;
			}
			std::string problem;
			if (field == "name" || field == "description" || field == "cost") {
				if (room == nullptr) {
					warn("name, description and cost are for rooms");
					continue;
				}
				if (field == "name") room->SetShownName(value.c_str());
				else if (field == "description") room->SetDescription(value.c_str());
				else {
					const auto gold = ParseOffset(value);
					if (!gold || *gold > 0xFFFF) {
						warn("cost is a whole number of gold, 0 to 65535");
						continue;
					}
					room->SetCost(static_cast<std::uint16_t>(*gold));
				}
				++changes;
				continue;
			}
			if (field.starts_with("resource.")) {
				const auto index = ParseOffset(std::string_view(field).substr(9));
				if (room == nullptr || !index || *index >= std::size(RoomResources)) {
					warn("resource.0 to resource.10 are for rooms");
					continue;
				}
				if (value.size() >= ResourceNameSize) {
					warn("the file name is longer than 63 characters");
					continue;
				}
				auto* at = room->GetRecord() + RoomResources[*index];
				std::memset(at, 0, ResourceNameSize);
				std::memcpy(at, value.data(), value.size());
				++changes;
				continue;
			}
			const bool terrain = field.starts_with("terrain.set.");
			if (terrain && room == nullptr) {
				warn("terrain.set is for rooms");
				continue;
			}
			const auto offset = ParseOffset(std::string_view(field).substr(terrain ? 12 : 4));
			const auto bytes = ParseBytes(value);
			if (!offset || !bytes) {
				warn("set needs an offset (such as 0x374) and hex bytes (such as 2C 01)");
				continue;
			}
			if (room != nullptr) {
				record = terrain ? room->GetTerrainRecord() : room->GetRecord();
				size = terrain ? room->GetTerrainRecordSize() : room->GetRecordSize();
			}
			else {
				record = creature->GetRecord();
				size = creature->GetRecordSize();
			}
			const auto ids = room == nullptr ? CreatureIds : terrain ? TerrainIds : RoomIds;
			if (Put(record, size, *offset, *bytes, ids, problem)) ++changes;
			else warn(problem);
		}
		Logger::Info("Mod content: " + who + " made " + std::to_string(made) + " thing(s), with " + std::to_string(changes) + " change(s).");
	}
}
