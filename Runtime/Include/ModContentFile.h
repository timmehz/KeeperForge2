#pragma once
#include <filesystem>
#include <string>
namespace KeeperForge2 {
	// A mod's content.yml: rooms, creature types, creature spells, shots, effects and effect elements made with no code, as
	// KeeperForge2_RegisterContent would make them. Each line is "<kind>.<Name>.<what>: <value>"; a thing's first line copies one
	// there is, the others change it. The format is in docs/api/mods.md ("Rooms and creatures with no code").
	class ModContentFile {
		public:
			static constexpr const wchar_t* FileName = L"content.yml";
			// Reads the file, if the folder has one, and registers what it makes. `mod` names it in the log.
			static void Apply(const std::filesystem::path& path, const std::string& mod);
	};
}
