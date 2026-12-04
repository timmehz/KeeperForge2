#include "GameRegistry.h"
#include "Config.h"
#include "Logger.h"
#include "Memory.h"
#include "Paths.h"
#include "StringUtils.h"
#include <Windows.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// Ported from Flame: patches/registry_to_config.cpp (the game's registry settings kept in a file instead). Flame swaps in
// its rebuilt registry key wrapper and maps each known value to its own toml options; here the game's six registry calls
// (its import slots) are answered for the Bullfrog part of the registry, every value as it is, from a file of our own.
namespace KeeperForge2 {
	namespace {
		namespace fs = std::filesystem;

		using CreateKeyExFn = LSTATUS(WINAPI*)(HKEY, LPCSTR, DWORD, LPSTR, DWORD, REGSAM, const LPSECURITY_ATTRIBUTES, PHKEY, LPDWORD);
		using OpenKeyExFn = LSTATUS(WINAPI*)(HKEY, LPCSTR, DWORD, REGSAM, PHKEY);
		using OpenKeyFn = LSTATUS(WINAPI*)(HKEY, LPCSTR, PHKEY);
		using QueryValueExFn = LSTATUS(WINAPI*)(HKEY, LPCSTR, LPDWORD, LPDWORD, LPBYTE, LPDWORD);
		using SetValueExFn = LSTATUS(WINAPI*)(HKEY, LPCSTR, DWORD, DWORD, const BYTE*, DWORD);
		using CloseKeyFn = LSTATUS(WINAPI*)(HKEY);
		CreateKeyExFn realCreateKeyEx = nullptr;
		OpenKeyExFn realOpenKeyEx = nullptr;
		OpenKeyFn realOpenKey = nullptr;
		QueryValueExFn realQueryValueEx = nullptr;
		SetValueExFn realSetValueEx = nullptr;
		CloseKeyFn realCloseKey = nullptr;

		// The part of the registry the game keeps its settings in (0x6BD6C8, opened by 0x5620E0 under the local machine
		// or the current user, then "Dungeon Keeper II" and its subkeys).
		constexpr std::string_view RootPath = "software\\bullfrog productions ltd";
		constexpr std::string_view MachineRoot = "Machine";
		constexpr std::string_view UserRoot = "User";
		constexpr const wchar_t* FileName = L"game-registry-config.yml";

		struct Value {
			std::string name;
			DWORD type = REG_NONE;
			std::vector<std::uint8_t> data;
		};
		struct Key {
			std::string path;
			// By lowercase name (registry names ignore case).
			std::map<std::string, Value> values;
		};
		std::mutex mutex;
		// By lowercase path, so the file is written in a stable order.
		std::map<std::string, Key> keys;
		fs::path file;

		// Our handles: numbers no real registry handle reaches, each standing for a key path (lowercase).
		constexpr std::uintptr_t HandleBase = 0x6B460000;
		constexpr std::uint32_t HandleCount = 0x4000;
		std::unordered_map<std::uintptr_t, std::string> handles;
		std::uint32_t nextHandle = 0;

		std::string Lower(std::string_view text) { return StringUtils::ToLower(std::string(text)); }
		// "a\\b\" -> "a\b": empty parts dropped.
		std::string Normalize(std::string_view path) {
			std::string result;
			std::size_t start = 0;
			while (start <= path.size()) {
				const std::size_t end = (std::min)(path.find('\\', start), path.size());
				if (end > start) {
					if (!result.empty()) result += '\\';
					result.append(path.substr(start, end - start));
				}
				start = end + 1;
			}
			return result;
		}
		std::string Join(std::string_view parent, std::string_view child) {
			const std::string tail = Normalize(child);
			if (tail.empty()) return std::string(parent);
			return std::string(parent) + "\\" + tail;
		}
		// Makes the key and the keys above it (under mutex). Returns its lowercase path.
		std::string MakeKey(const std::string& path) {
			std::size_t at = 0;
			while (true) {
				at = path.find('\\', at);
				const std::string part = path.substr(0, at);
				const std::string lower = Lower(part);
				if (!keys.contains(lower)) keys[lower].path = part;
				if (at == std::string::npos) return lower;
				++at;
			}
		}

		// ---- The file: one line a value, "<key path>\<value name>: <type> <data>"; a key with no values and no keys
		// under it on a line of its own, "<key path>\". Types: dword (a number), string ("text", \" \\ and \xHH for other
		// characters), binary (hex bytes), type <n> (hex bytes) for anything else.
		std::string Hex(const std::vector<std::uint8_t>& data) {
			std::string text;
			char byte[4];
			for (const std::uint8_t b : data) {
				std::snprintf(byte, sizeof(byte), text.empty() ? "%02X" : " %02X", b);
				text += byte;
			}
			return text;
		}
		std::optional<std::vector<std::uint8_t>> ParseHex(std::string_view text) {
			std::vector<std::uint8_t> data;
			std::size_t i = 0;
			auto digit = [](char c) -> int {
				if (c >= '0' && c <= '9') return c - '0';
				if (c >= 'a' && c <= 'f') return c - 'a' + 10;
				if (c >= 'A' && c <= 'F') return c - 'A' + 10;
				return -1;
			};
			while (i < text.size()) {
				if (text[i] == ' ' || text[i] == '\t') { ++i; continue; }
				if (i + 1 >= text.size() || digit(text[i]) < 0 || digit(text[i + 1]) < 0) return std::nullopt;
				data.push_back(static_cast<std::uint8_t>(digit(text[i]) * 16 + digit(text[i + 1])));
				i += 2;
			}
			return data;
		}
		bool IsPlainString(const Value& value) {
			if ((value.type != REG_SZ && value.type != REG_EXPAND_SZ) || value.data.empty() || value.data.back() != 0) return false;
			return std::memchr(value.data.data(), 0, value.data.size() - 1) == nullptr;
		}
		std::string Encode(const Value& value) {
			if (value.type == REG_DWORD && value.data.size() == 4) {
				std::uint32_t number = 0;
				std::memcpy(&number, value.data.data(), 4);
				return "dword " + std::to_string(number);
			}
			if (value.type == REG_SZ && IsPlainString(value)) {
				std::string text = "string \"";
				char escaped[8];
				for (std::size_t i = 0; i + 1 < value.data.size(); ++i) {
					const auto c = value.data[i];
					if (c == '"' || c == '\\') { text += '\\'; text += static_cast<char>(c); }
					else if (c < 0x20 || c >= 0x7F) { std::snprintf(escaped, sizeof(escaped), "\\x%02X", c); text += escaped; }
					else text += static_cast<char>(c);
				}
				return text + "\"";
			}
			if (value.type == REG_BINARY) return value.data.empty() ? "binary" : "binary " + Hex(value.data);
			return "type " + std::to_string(value.type) + (value.data.empty() ? "" : " " + Hex(value.data));
		}
		std::optional<Value> Decode(std::string_view text) {
			Value value;
			auto rest = [&](std::string_view word) -> std::optional<std::string_view> {
				if (text == word) return std::string_view{};
				if (text.size() > word.size() && text.starts_with(word) && text[word.size()] == ' ') return text.substr(word.size() + 1);
				return std::nullopt;
			};
			if (const auto data = rest("dword")) {
				std::uint32_t number = 0;
				const std::string digits(*data);
				char* end = nullptr;
				number = static_cast<std::uint32_t>(std::strtoul(digits.c_str(), &end, 10));
				if (digits.empty() || end == nullptr || *end != '\0') return std::nullopt;
				value.type = REG_DWORD;
				value.data.resize(4);
				std::memcpy(value.data.data(), &number, 4);
				return value;
			}
			if (const auto data = rest("string")) {
				const std::string_view quoted = *data;
				if (quoted.size() < 2 || quoted.front() != '"' || quoted.back() != '"') return std::nullopt;
				for (std::size_t i = 1; i + 1 < quoted.size(); ++i) {
					char c = quoted[i];
					if (c == '\\' && i + 2 < quoted.size()) {
						const char next = quoted[i + 1];
						if (next == 'x' && i + 4 < quoted.size()) {
							const auto byte = ParseHex(quoted.substr(i + 2, 2));
							if (!byte || byte->size() != 1) return std::nullopt;
							value.data.push_back((*byte)[0]);
							i += 3;
							continue;
						}
						c = next;
						++i;
					}
					value.data.push_back(static_cast<std::uint8_t>(c));
				}
				value.data.push_back(0);
				value.type = REG_SZ;
				return value;
			}
			if (const auto data = rest("binary")) {
				const auto bytes = ParseHex(*data);
				if (!bytes) return std::nullopt;
				value.type = REG_BINARY;
				value.data = *bytes;
				return value;
			}
			if (const auto data = rest("type")) {
				const std::string_view body = *data;
				const std::size_t space = body.find(' ');
				const std::string number(body.substr(0, space));
				char* end = nullptr;
				const auto type = std::strtoul(number.c_str(), &end, 10);
				if (number.empty() || *end != '\0') return std::nullopt;
				const auto bytes = ParseHex(space == std::string_view::npos ? std::string_view{} : body.substr(space + 1));
				if (!bytes) return std::nullopt;
				value.type = static_cast<DWORD>(type);
				value.data = *bytes;
				return value;
			}
			return std::nullopt;
		}

		constexpr const char* FileHeader =
			"# Dungeon Keeper 2's own settings (video, sound, keys, player name and the rest), which the game keeps in the\n"
			"# Windows registry under Software\\Bullfrog Productions Ltd. KeeperForge2 keeps them here instead (from Flame).\n"
			"# Machine\\ is the local machine's part, User\\ the current user's. Each line: <key>\\<value name>: <type> <data>,\n"
			"# where the type is dword (a number), string (\"text\"), binary (hex bytes) or type <n> (hex bytes). A line\n"
			"# \"<key>\\\" alone is a key with nothing in it. The game rewrites this file when it saves its settings.\n"
			"# game_registry_file: off in config.yml goes back to the registry.\n";

		bool LoadFile() {
			std::ifstream input(file, std::ios::binary);
			if (!input.is_open()) return false;
			std::string line;
			std::size_t number = 0;
			std::size_t loaded = 0;
			while (std::getline(input, line)) {
				++number;
				if (!line.empty() && line.back() == '\r') line.pop_back();
				const auto first = line.find_first_not_of(" \t");
				if (first == std::string::npos || line[first] == '#') continue;
				const std::string_view content = std::string_view(line).substr(first);
				// The first ": " followed by a value that reads.
				std::optional<Value> value;
				std::size_t colon = content.find(": ");
				while (colon != std::string_view::npos && !(value = Decode(content.substr(colon + 2)))) colon = content.find(": ", colon + 1);
				if (!value) {
					if (content.find(": ") != std::string_view::npos || content.back() != '\\') {
						Logger::Warning("Game settings: line " + std::to_string(number) + " of game-registry-config.yml cannot be read and is left out.");
						continue;
					}
					MakeKey(Normalize(content));
					continue;
				}
				const std::string_view where = content.substr(0, colon);
				const std::size_t slash = where.rfind('\\');
				if (slash == std::string_view::npos) {
					Logger::Warning("Game settings: line " + std::to_string(number) + " of game-registry-config.yml has no key and is left out.");
					continue;
				}
				value->name = std::string(where.substr(slash + 1));
				const std::string keyPath = MakeKey(Normalize(where.substr(0, slash)));
				keys[keyPath].values[Lower(value->name)] = std::move(*value);
				++loaded;
			}
			Logger::Info("Game settings: " + std::to_string(loaded) + " values read from KeeperForge2\\game-registry-config.yml (the game's registry settings).");
			return true;
		}
		// Under mutex. Written whole to a new file that then takes the old one's place.
		void SaveFile() {
			std::ostringstream text;
			text << FileHeader;
			for (const auto& [lower, key] : keys) {
				if (key.values.empty()) {
					// Only a key nothing is under (others come back from the values' paths).
					const auto next = keys.upper_bound(lower);
					if (next == keys.end() || !next->first.starts_with(lower + "\\")) text << key.path << "\\\n";
					continue;
				}
				for (const auto& [name, value] : key.values) text << key.path << "\\" << value.name << ": " << Encode(value) << "\n";
			}
			fs::path temporary = file;
			temporary += L".new";
			{
				std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
				if (!output.is_open()) {
					Logger::Warning("Game settings: game-registry-config.yml could not be written.");
					return;
				}
				output << text.str();
				if (!output) {
					Logger::Warning("Game settings: game-registry-config.yml could not be written.");
					return;
				}
			}
			if (!MoveFileExW(temporary.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING)) Logger::Warning("Game settings: game-registry-config.yml could not be replaced.");
		}

		// ---- The first time: everything under the Bullfrog key, machine and user, copied from the registry.
		std::size_t CopyFromRegistry(HKEY key, const std::string& path) {
			DWORD subkeys = 0, longestSubkey = 0, valueCount = 0, longestName = 0, longestData = 0;
			if (RegQueryInfoKeyA(key, nullptr, nullptr, nullptr, &subkeys, &longestSubkey, nullptr, &valueCount, &longestName, &longestData, nullptr, nullptr) != ERROR_SUCCESS) return 0;
			std::size_t copied = 0;
			MakeKey(path);
			const std::string lower = Lower(path);
			std::vector<char> name(longestName + 2);
			std::vector<std::uint8_t> data(longestData + 2);
			for (DWORD i = 0; i < valueCount; ++i) {
				DWORD nameSize = static_cast<DWORD>(name.size());
				DWORD dataSize = static_cast<DWORD>(data.size());
				DWORD type = 0;
				if (RegEnumValueA(key, i, name.data(), &nameSize, nullptr, &type, data.data(), &dataSize) != ERROR_SUCCESS) continue;
				Value value;
				value.name.assign(name.data(), nameSize);
				value.type = type;
				value.data.assign(data.begin(), data.begin() + dataSize);
				keys[lower].values[Lower(value.name)] = std::move(value);
				++copied;
			}
			std::vector<char> child(longestSubkey + 2);
			for (DWORD i = 0; i < subkeys; ++i) {
				DWORD childSize = static_cast<DWORD>(child.size());
				if (RegEnumKeyExA(key, i, child.data(), &childSize, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) continue;
				const std::string childName(child.data(), childSize);
				HKEY opened = nullptr;
				if (realOpenKeyEx(key, childName.c_str(), 0, KEY_READ, &opened) != ERROR_SUCCESS) continue;
				copied += CopyFromRegistry(opened, path + "\\" + childName);
				realCloseKey(opened);
			}
			return copied;
		}
		void ImportRegistry() {
			std::size_t copied = 0;
			for (const auto& [root, name] : { std::pair{ HKEY_LOCAL_MACHINE, MachineRoot }, std::pair{ HKEY_CURRENT_USER, UserRoot } }) {
				HKEY key = nullptr;
				if (realOpenKeyEx(root, "Software\\Bullfrog Productions Ltd", 0, KEY_READ, &key) != ERROR_SUCCESS) continue;
				copied += CopyFromRegistry(key, std::string(name));
				realCloseKey(key);
			}
			SaveFile();
			Logger::Info("Game settings: copied " + std::to_string(copied) + " values from the registry into KeeperForge2\\game-registry-config.yml; "
				"the game uses that file from now on (the registry is left as it was).");
		}

		// ---- The game's calls.
		std::optional<std::string> Ours(HKEY key) {
			const auto found = handles.find(reinterpret_cast<std::uintptr_t>(key));
			if (found == handles.end()) return std::nullopt;
			return found->second;
		}
		// The path (display form) a call names, when it is in our part: from our own key, or from the machine or user root
		// with the Bullfrog path.
		std::optional<std::string> PathFor(HKEY parent, LPCSTR subKey) {
			const std::string_view sub = subKey != nullptr ? std::string_view(subKey) : std::string_view{};
			if (const auto lower = Ours(parent)) return Join(keys.at(*lower).path, sub);
			if (parent != HKEY_LOCAL_MACHINE && parent != HKEY_CURRENT_USER) return std::nullopt;
			const std::string normal = Normalize(sub);
			const std::string lower = Lower(normal);
			if (!lower.starts_with(RootPath) || (lower.size() > RootPath.size() && lower[RootPath.size()] != '\\')) return std::nullopt;
			return Join(parent == HKEY_LOCAL_MACHINE ? MachineRoot : UserRoot, std::string_view(normal).substr(RootPath.size()));
		}
		HKEY NewHandle(const std::string& lowerPath) {
			for (std::uint32_t tries = 0; tries < HandleCount; ++tries) {
				const std::uintptr_t handle = HandleBase + static_cast<std::uintptr_t>(nextHandle++ % HandleCount) * 4;
				if (handles.contains(handle)) continue;
				handles[handle] = lowerPath;
				return reinterpret_cast<HKEY>(handle);
			}
			return nullptr;
		}

		LSTATUS WINAPI CreateKeyExDetour(HKEY parent, LPCSTR subKey, DWORD reserved, LPSTR keyClass, DWORD options, REGSAM access, const LPSECURITY_ATTRIBUTES security,
			PHKEY result, LPDWORD disposition) {
			std::unique_lock lock(mutex);
			const auto path = PathFor(parent, subKey);
			if (!path) {
				lock.unlock();
				return realCreateKeyEx(parent, subKey, reserved, keyClass, options, access, security, result, disposition);
			}
			if (result == nullptr) return ERROR_INVALID_PARAMETER;
			const bool existed = keys.contains(Lower(*path));
			const std::string lower = MakeKey(*path);
			*result = NewHandle(lower);
			if (*result == nullptr) return ERROR_NO_SYSTEM_RESOURCES;
			if (disposition != nullptr) *disposition = existed ? REG_OPENED_EXISTING_KEY : REG_CREATED_NEW_KEY;
			if (!existed) SaveFile();
			return ERROR_SUCCESS;
		}
		LSTATUS Open(HKEY parent, LPCSTR subKey, PHKEY result, bool& handled) {
			const auto path = PathFor(parent, subKey);
			handled = path.has_value();
			if (!handled) return ERROR_SUCCESS;
			if (result == nullptr) return ERROR_INVALID_PARAMETER;
			const std::string lower = Lower(*path);
			if (!keys.contains(lower)) return ERROR_FILE_NOT_FOUND;
			*result = NewHandle(lower);
			return *result != nullptr ? ERROR_SUCCESS : ERROR_NO_SYSTEM_RESOURCES;
		}
		LSTATUS WINAPI OpenKeyExDetour(HKEY parent, LPCSTR subKey, DWORD options, REGSAM access, PHKEY result) {
			{
				std::lock_guard lock(mutex);
				bool handled = false;
				const LSTATUS status = Open(parent, subKey, result, handled);
				if (handled) return status;
			}
			return realOpenKeyEx(parent, subKey, options, access, result);
		}
		LSTATUS WINAPI OpenKeyDetour(HKEY parent, LPCSTR subKey, PHKEY result) {
			{
				std::lock_guard lock(mutex);
				bool handled = false;
				const LSTATUS status = Open(parent, subKey, result, handled);
				if (handled) return status;
			}
			return realOpenKey(parent, subKey, result);
		}
		LSTATUS WINAPI QueryValueExDetour(HKEY key, LPCSTR name, LPDWORD reserved, LPDWORD type, LPBYTE data, LPDWORD size) {
			std::unique_lock lock(mutex);
			const auto lower = Ours(key);
			if (!lower) {
				lock.unlock();
				return realQueryValueEx(key, name, reserved, type, data, size);
			}
			const auto& values = keys.at(*lower).values;
			const auto found = values.find(Lower(name != nullptr ? name : ""));
			if (found == values.end()) return ERROR_FILE_NOT_FOUND;
			const auto& value = found->second;
			if (type != nullptr) *type = value.type;
			const DWORD needed = static_cast<DWORD>(value.data.size());
			if (data == nullptr) {
				if (size != nullptr) *size = needed;
				return ERROR_SUCCESS;
			}
			if (size == nullptr) return ERROR_INVALID_PARAMETER;
			if (*size < needed) {
				*size = needed;
				return ERROR_MORE_DATA;
			}
			if (needed != 0) std::memcpy(data, value.data.data(), needed);
			*size = needed;
			return ERROR_SUCCESS;
		}
		LSTATUS WINAPI SetValueExDetour(HKEY key, LPCSTR name, DWORD reserved, DWORD type, const BYTE* data, DWORD size) {
			std::unique_lock lock(mutex);
			const auto lower = Ours(key);
			if (!lower) {
				lock.unlock();
				return realSetValueEx(key, name, reserved, type, data, size);
			}
			if (data == nullptr && size != 0) return ERROR_INVALID_PARAMETER;
			Value value;
			value.name = name != nullptr ? name : "";
			value.type = type;
			if (size != 0) value.data.assign(data, data + size);
			auto& values = keys.at(*lower).values;
			const std::string valueKey = Lower(value.name);
			const auto old = values.find(valueKey);
			if (old != values.end() && old->second.type == value.type && old->second.data == value.data) return ERROR_SUCCESS;
			values[valueKey] = std::move(value);
			SaveFile();
			return ERROR_SUCCESS;
		}
		LSTATUS WINAPI CloseKeyDetour(HKEY key) {
			{
				std::lock_guard lock(mutex);
				if (handles.erase(reinterpret_cast<std::uintptr_t>(key)) != 0) return ERROR_SUCCESS;
			}
			return realCloseKey(key);
		}
	}

	void GameRegistry::Install() {
		if (StringUtils::ToLower(Config::GetString("game_registry_file", "on")) == "off") {
			Logger::Info("Game settings: game_registry_file is off, the game keeps its settings in the registry.");
			return;
		}
		const HMODULE game = GetModuleHandleW(nullptr);
		const HMODULE advapi = GetModuleHandleW(L"advapi32.dll");
		if (advapi == nullptr) {
			Logger::Warning("Game settings: advapi32.dll is not loaded, the game keeps its settings in the registry.");
			return;
		}
		struct Slot {
			const char* name;
			void* replacement;
			void** original;
		};
		const Slot slots[] = {
			{ "RegCreateKeyExA", reinterpret_cast<void*>(&CreateKeyExDetour), reinterpret_cast<void**>(&realCreateKeyEx) },
			{ "RegOpenKeyExA", reinterpret_cast<void*>(&OpenKeyExDetour), reinterpret_cast<void**>(&realOpenKeyEx) },
			{ "RegOpenKeyA", reinterpret_cast<void*>(&OpenKeyDetour), reinterpret_cast<void**>(&realOpenKey) },
			{ "RegQueryValueExA", reinterpret_cast<void*>(&QueryValueExDetour), reinterpret_cast<void**>(&realQueryValueEx) },
			{ "RegSetValueExA", reinterpret_cast<void*>(&SetValueExDetour), reinterpret_cast<void**>(&realSetValueEx) },
			{ "RegCloseKey", reinterpret_cast<void*>(&CloseKeyDetour), reinterpret_cast<void**>(&realCloseKey) },
		};
		// Every slot must be there before any is changed (patching a slot with its own function only finds it).
		for (const auto& slot : slots) {
			void* function = reinterpret_cast<void*>(GetProcAddress(advapi, slot.name));
			void* same = nullptr;
			if (!Memory::PatchImport(game, function, function, &same)) {
				Logger::Warning(std::string("Game settings: the game's ") + slot.name + " was not found, the game keeps its settings in the registry.");
				return;
			}
			*slot.original = function;
		}
		file = Paths::Root() / FileName;
		{
			std::lock_guard lock(mutex);
			std::error_code error;
			if (!fs::exists(file, error)) ImportRegistry();
			else if (!LoadFile()) {
				// Never written over: it may only be locked for a moment, or open in an editor.
				Logger::Warning("Game settings: KeeperForge2\\game-registry-config.yml could not be read, the game keeps its settings in the registry this time.");
				return;
			}
		}
		for (const auto& slot : slots) {
			void* found = nullptr;
			Memory::PatchImport(game, *slot.original, slot.replacement, &found);
		}
	}
}
