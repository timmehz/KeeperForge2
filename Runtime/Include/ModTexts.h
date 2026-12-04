#pragma once
#include <cstdint>
#include <string>
namespace KeeperForge2 {
	// The game's text lookup (0x62D960, thiscall (text manager, id)), hooked once for everything that changes texts:
	// texts mods add (IModContent::AddText, content.yml's name and description) get ids of their own from 0xF000, which it
	// answers past the game's own texts, and a filter may change the game's own texts (GoodPlayer's Create Dwarf names).
	// docs/api/mods.md.
	class ModTexts {
		public:
			// Changes one of the game's own texts: given its id and the game's text (never null), returns the text to show
			// (the game's own, or an entry the filter keeps alive in the game's text form, see Entry).
			using Filter = const std::uint8_t* (*)(std::uint32_t id, const std::uint8_t* text);
			// Hooks the lookup if it is not yet; false if the game's code is not as expected. Safe to call more than once.
			static bool Hook();
			// The filter for the game's own texts (one; null for none). Hook() must have succeeded for it to run.
			static void SetFilter(Filter filter);
			// A new text (UTF-8): its id, or 0 when there are too many or the lookup could not be hooked (so nothing is
			// ever given an id the game cannot answer).
			static std::uint16_t Add(const std::string& text);
			// Other words wherever the game's texts have these (IModContent::ReplaceWords).
			static bool ReplaceWords(const std::string& words, const std::string& with);
			// The same for a text of ours shown beside the game's (the level editor's names).
			static std::string Reworded(std::string text);
			// Logs how many texts mods added. After the mods have registered.
			static void Install();
			// The game's text form of `converted` (its multibyte text, zero-ended): a word holding 1 and the text's length
			// without its zero (in bits 8 and up), the text, zeros up to a whole word, and a zero word (the end). The lookup
			// gives the address just after the first word.
			static void MakeEntry(const std::uint8_t* converted, std::string& entry);
	};
}
