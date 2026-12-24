#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>
namespace KeeperForge2 {
	// One setting as the launcher's settings page shows it: what it can take (the listed words, any case, and with number
	// a whole number from minimum to maximum; neither: any text), and whether the game applies it while it runs (live) or
	// at its next start.
	struct ConfigOption {
		std::string key;
		std::string defaultValue;
		std::string comment;
		std::vector<std::string> words;
		bool number = false;
		std::uint32_t minimum = 0;
		std::uint32_t maximum = 0;
		bool live = false;
	};

	// All of it may be used from any thread.
	class Config {
		public:
			// Reads KeeperForge2\config.yml (in the working directory, the game folder), creating it with defaults if
			// it does not exist and bringing its list of settings up to date (see ConfigFile::Load): unknown keys are
			// removed and values a setting cannot take go back to its default. Called again, it reads the file again
			// (the game, when the launcher's "Save and apply" asks it to).
			static bool Load();
			// One line for each key the last Load removed and each value it set back to the default (for the log).
			static std::vector<std::string> LoadChanges();
			static std::string GetString(const std::string& key, const std::string& defaultValue);
			// Changes a value and saves it to config.yml straight away (the rest of the file is kept as it is).
			static bool SetString(const std::string& key, const std::string& value);
			// The same for several values, written at once. Values as they go in the file (see Quoted).
			static bool SetStrings(const std::vector<std::pair<std::string, std::string>>& values);
			// Every value as last read or set (quotes removed).
			static std::unordered_map<std::string, std::string> Values();
			// Every setting, in the file's order.
			static std::vector<ConfigOption> Options();
			// Whether the game applies the setting while it runs (Runtime's ConfigReload), or only at its next start.
			static bool IsLive(std::string_view key);
			// Whether the setting can take the value (quotes removed); false for a key that is not a setting.
			static bool IsValid(const std::string& key, const std::string& value);
			// The value as it must be written in the file: in quotes when it has a '#' or spaces at either end.
			static std::string Quoted(const std::string& value);
	};
}
