#include "ModTexts.h"
#include "GameAddresses.h"
#include "HookManager.h"
#include "Logger.h"
#include "Memory.h"
#include <Windows.h>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace KeeperForge2 {
	namespace {
		// The game's texts are numbered from 0 to the text manager's count (manager + 8), a few thousand; past it the lookup
		// gives none. Ours start well above.
		constexpr std::uint16_t FirstId = 0xF000;
		constexpr std::size_t MostTexts = 0x0FFF;
		struct Text {
			std::wstring wide;
			// In the game's text form (MakeEntry), made the first time it is asked for (the game's converter needs its
			// text system).
			std::string entry;
			bool made = false;
		};
		std::vector<Text> texts;
		std::mutex textsMutex;
		ModTexts::Filter filter = nullptr;
		enum class HookState { NotTried, Hooked, Failed };
		HookState hookState = HookState::NotTried;

		using LookupFn = const std::uint8_t*(__fastcall*)(void* manager, void* unused, std::uint32_t id);
		using FormatFn = std::int32_t(__fastcall*)(void* manager, void* unused, void* formatter, std::uint32_t id, void* arguments);
		using ConvertFn = std::int32_t(__cdecl*)(const wchar_t* text, void* out, std::int32_t size);
		LookupFn originalLookup = nullptr;
		FormatFn originalFormat = nullptr;
		// Each text's entry, by its place (FirstId on).
		std::vector<const char*> entryTable;

		// Makes every text's entry not made yet (textsMutex held). The game's converter needs its text system, so this is
		// done when the game first asks for one of ours.
		void MakeEntries() {
			if (entryTable.size() == texts.size()) return;
			const auto convert = reinterpret_cast<ConvertFn>(Game::Resolve(Game::Address::ConvertText));
			for (std::size_t index = 0; index < texts.size(); ++index) {
				auto& text = texts[index];
				if (text.made) continue;
				text.made = true;
				// Up to 4 bytes a character in the game's multibyte form, with room to spare.
				std::vector<std::uint8_t> converted((text.wide.size() + 1) * 4 + 16, 0);
				if (convert(text.wide.c_str(), converted.data(), static_cast<std::int32_t>(converted.size() - 1)) != 1) {
					Logger::Warning("Mod texts: the game could not take text " + std::to_string(FirstId + index) + "; it shows empty.");
					converted.assign(converted.size(), 0);
				}
				ModTexts::MakeEntry(converted.data(), text.entry);
			}
			entryTable.clear();
			for (const auto& text : texts) entryTable.push_back(text.entry.data());
		}

		// The entry of one of our texts, or null when the id is not ours: ids from FirstId that the text list does not have
		// itself (at or past its count, manager + 8).
		const char* OurEntry(void* manager, std::uint32_t id) {
			if (id < FirstId || manager == nullptr) return nullptr;
			if (id < Memory::Read<std::uint32_t>(reinterpret_cast<std::uintptr_t>(manager) + 8)) return nullptr;
			std::lock_guard lock(textsMutex);
			const std::size_t index = id - FirstId;
			if (index >= texts.size()) return nullptr;
			MakeEntries();
			return entryTable[index];
		}

		// ---- Words changed in the game's own texts.
		struct Words {
			std::wstring from, to;
			std::string plainFrom, plainTo;
			// In the game's characters, made the first time a text is read.
			std::string gameFrom, gameTo;
		};
		std::vector<Words> words;
		bool wordsMade = false;
		std::wstring Wide(const std::string& text) {
			const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
			std::wstring wide(length > 0 ? static_cast<std::size_t>(length) : 0, L'\0');
			if (length > 0) MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), length);
			return wide;
		}
		void MakeWords() {
			if (wordsMade) return;
			wordsMade = true;
			const auto convert = reinterpret_cast<ConvertFn>(Game::Resolve(Game::Address::ConvertText));
			const auto inGame = [convert](const std::wstring& text) {
				std::vector<char> converted((text.size() + 1) * 4 + 16, 0);
				return convert(text.c_str(), converted.data(), static_cast<std::int32_t>(converted.size() - 1)) == 1 ? std::string(converted.data()) : std::string{};
			};
			for (auto& word : words) {
				word.gameFrom = inGame(word.from);
				word.gameTo = inGame(word.to);
			}
			std::erase_if(words, [](const Words& word) { return word.gameFrom.empty(); });
		}
		// True when something was changed.
		bool Reword(std::string& text) {
			bool changed = false;
			for (const auto& word : words) {
				for (auto at = text.find(word.gameFrom); at != std::string::npos; at = text.find(word.gameFrom, at + word.gameTo.size())) {
					text.replace(at, word.gameFrom.size(), word.gameTo);
					changed = true;
				}
			}
			return changed;
		}
		// Changed texts by the game's, kept: the game holds on to what it is given. A null entry: nothing to change in it.
		std::unordered_map<std::string, std::unique_ptr<std::string>> rewordedTexts;
		const std::uint8_t* RewordText(const std::uint8_t* text) {
			std::lock_guard lock(textsMutex);
			MakeWords();
			const std::string own = reinterpret_cast<const char*>(text);
			auto known = rewordedTexts.find(own);
			if (known == rewordedTexts.end()) {
				auto changed = own;
				std::unique_ptr<std::string> entry;
				if (Reword(changed)) {
					entry = std::make_unique<std::string>();
					ModTexts::MakeEntry(reinterpret_cast<const std::uint8_t*>(changed.c_str()), *entry);
				}
				known = rewordedTexts.emplace(own, std::move(entry)).first;
			}
			return known->second != nullptr ? reinterpret_cast<const std::uint8_t*>(known->second->data() + 4) : text;
		}
		// A text with arguments in it is a row of parts, each a word with its kind in the low byte: 0 the end, 1 a text of the length
		// above it, 3 with that many words after it, 2, 4, 5 and 6 alone [verified in the assembly of 0x62D6F0]. Empty: as it is.
		std::string RewordParts(const std::uint8_t* entry) {
			std::string out;
			bool changed = false;
			const auto add = [&out](std::uint32_t word) { out.append(reinterpret_cast<const char*>(&word), sizeof(word)); };
			constexpr int MostParts = 200;
			for (int part = 0; part < MostParts; ++part) {
				std::uint32_t head = 0;
				std::memcpy(&head, entry, sizeof(head));
				entry += sizeof(head);
				const auto kind = head & 0xFF;
				const auto size = head >> 8;
				if (kind == 1) {
					std::string text(reinterpret_cast<const char*>(entry), size);
					changed = Reword(text) || changed;
					add(1u | static_cast<std::uint32_t>(text.size() << 8));
					out += text;
					out.append((4 - text.size() % 4) % 4, '\0');
					entry += (size + 3) & ~std::size_t{ 3 };
					continue;
				}
				if (kind > 6) return {};
				add(head);
				if (kind == 0) return changed ? out : std::string{};
				if (kind == 3) {
					out.append(reinterpret_cast<const char*>(entry), size * sizeof(std::uint32_t));
					entry += size * sizeof(std::uint32_t);
				}
			}
			return {};
		}

		const std::uint8_t* __fastcall LookupDetour(void* manager, void* unused, std::uint32_t id) {
			if (const char* entry = OurEntry(manager, id)) return reinterpret_cast<const std::uint8_t*>(entry + 4);
			const std::uint8_t* text = originalLookup(manager, unused, id);
			if (text != nullptr && !words.empty()) text = RewordText(text);
			const auto changer = filter;
			if (text != nullptr && changer != nullptr) return changer(id, text);
			return text;
		}

		// The formatter's methods used for a text entry [verified in the assembly of 0x62D6F0]: + 8 takes one text part
		// (thiscall (formatter, text, length) ret 8), + 0 ends the text (thiscall (formatter)).
		using FormatterTextFn = void(__fastcall*)(void* formatter, void* unused, const char* text, std::uint32_t length);
		using FormatterEndFn = void(__fastcall*)(void* formatter, void* unused);

		std::int32_t __fastcall FormatDetour(void* manager, void* unused, void* formatter, std::uint32_t id, void* arguments) {
			const char* entry = OurEntry(manager, id);
			if (entry == nullptr) {
				if (words.empty() || manager == nullptr || id >= Memory::Read<std::uint32_t>(reinterpret_cast<std::uintptr_t>(manager) + 8)) return originalFormat(manager, unused, formatter, id, arguments);
				auto* place = Memory::Read<const std::uint8_t**>(reinterpret_cast<std::uintptr_t>(manager) + 0xC) + id;
				std::string changed;
				{
					std::lock_guard lock(textsMutex);
					MakeWords();
					if (*place != nullptr) changed = RewordParts(*place);
				}
				if (changed.empty()) return originalFormat(manager, unused, formatter, id, arguments);
				// The game's formatter reads the changed text for this one call.
				const auto* own = *place;
				*place = reinterpret_cast<const std::uint8_t*>(changed.data());
				const auto result = originalFormat(manager, unused, formatter, id, arguments);
				*place = own;
				return result;
			}
			// Our entries are one text part and the end, so this does what the game's formatter does for them, without
			// touching the text list (the formatter reads characters through tables reached from the same objects, so
			// moving the list's table for the call crashed).
			std::uint32_t head = 0;
			std::memcpy(&head, entry, sizeof(head));
			auto** vtable = *static_cast<void***>(formatter);
			reinterpret_cast<FormatterTextFn>(vtable[2])(formatter, nullptr, entry + 4, head >> 8);
			reinterpret_cast<FormatterEndFn>(vtable[0])(formatter, nullptr);
			// The game's formatter gives 0 when a text ends well.
			return 0;
		}
	}

	void ModTexts::MakeEntry(const std::uint8_t* converted, std::string& entry) {
		// The length leaves out the zero: the formatter reads exactly that many bytes, and the zero padding (or, for a
		// length of whole words, the end word) ends the text for those that read it as a string.
		const std::size_t length = std::strlen(reinterpret_cast<const char*>(converted));
		entry.assign(4 + ((length + 3) & ~std::size_t{ 3 }) + 4, '\0');
		const std::uint32_t head = 1u | static_cast<std::uint32_t>(length << 8);
		std::memcpy(entry.data(), &head, sizeof(head));
		std::memcpy(entry.data() + 4, converted, length);
	}

	bool ModTexts::Hook() {
		std::lock_guard lock(textsMutex);
		if (hookState != HookState::NotTried) return hookState == HookState::Hooked;
		// "mov eax, [esp + 4]; mov edx, [ecx + 8]; cmp eax, edx; jb +5"
		const auto lookup = Game::Resolve(Game::Address::TextLookup);
		// "sub esp, 0x14; mov eax, [ecx + 0xC]; mov edx, [esp + 0x1C]; push ebx"
		const auto format = Game::Resolve(Game::Address::TextFormat);
		const bool hooked = Memory::Matches(lookup, { 0x8B, 0x44, 0x24, 0x04, 0x8B, 0x51, 0x08, 0x3B, 0xC2, 0x72, 0x05 })
			&& Memory::Matches(format, { 0x83, 0xEC, 0x14, 0x8B, 0x41, 0x0C, 0x8B, 0x54, 0x24, 0x1C, 0x53 })
			&& HookManager::CreateHook(lookup, reinterpret_cast<void*>(&LookupDetour), reinterpret_cast<void**>(&originalLookup))
			&& HookManager::CreateHook(format, reinterpret_cast<void*>(&FormatDetour), reinterpret_cast<void**>(&originalFormat))
			&& HookManager::EnableHook(lookup)
			&& HookManager::EnableHook(format);
		if (!hooked) {
			HookManager::RemoveHook(lookup);
			HookManager::RemoveHook(format);
			hookState = HookState::Failed;
			Logger::Warning("Mod texts: unexpected game code at the text lookup; mods' texts (room names and descriptions) and the Create Dwarf names are not shown.");
			return false;
		}
		hookState = HookState::Hooked;
		return true;
	}

	void ModTexts::SetFilter(Filter changer) {
		std::lock_guard lock(textsMutex);
		filter = changer;
	}

	std::uint16_t ModTexts::Add(const std::string& text) {
		// Only ids the game can answer: a room record must never name a text the lookup does not have (the game draws
		// from a null text and crashes).
		if (!Hook()) return 0;
		std::lock_guard lock(textsMutex);
		if (texts.size() >= MostTexts) {
			Logger::Warning("Mod texts: too many texts added; this one is left out.");
			return 0;
		}
		// Room for every text at once: entries never move once the game has been given them.
		if (texts.capacity() < MostTexts) texts.reserve(MostTexts);
		Text added;
		const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
		added.wide.resize(length > 0 ? static_cast<std::size_t>(length) : 0);
		if (length > 0) MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), added.wide.data(), length);
		texts.push_back(std::move(added));
		return static_cast<std::uint16_t>(FirstId + texts.size() - 1);
	}

	bool ModTexts::ReplaceWords(const std::string& from, const std::string& to) {
		if (!Hook()) return false;
		std::lock_guard lock(textsMutex);
		Words word;
		word.from = Wide(from);
		word.to = Wide(to);
		word.plainFrom = from;
		word.plainTo = to;
		words.push_back(std::move(word));
		wordsMade = false;
		rewordedTexts.clear();
		return true;
	}

	std::string ModTexts::Reworded(std::string text) {
		std::lock_guard lock(textsMutex);
		for (const auto& word : words) {
			for (auto at = text.find(word.plainFrom); at != std::string::npos; at = text.find(word.plainFrom, at + word.plainTo.size())) text.replace(at, word.plainFrom.size(), word.plainTo);
		}
		return text;
	}

	void ModTexts::Install() {
		std::lock_guard lock(textsMutex);
		if (!texts.empty()) Logger::Info("Mod texts: " + std::to_string(texts.size()) + " text(s) added by mods.");
	}
}
