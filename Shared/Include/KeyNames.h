#pragma once
#include <cstdint>
#include <string_view>

namespace KeeperForge2 {
	// The keys config.yml's key settings take (panel_key_*, sell_key, options_key): the name written in config.yml, what
	// the launcher's list shows, and the DirectInput key code the game's key event gets. [user, 2026-12-18] Every key of a
	// standard 100% QWERTY keyboard, in its order: row by row from the top, left to right, each row through the
	// navigation keys to the numpad. Left out: Shift, Ctrl, Alt and the Windows keys (pressed with another key they change
	// it; Ctrl and Alt presses are not taken as key presses, and Shift with a panel key pins the panel).
	struct KeyNameEntry {
		std::string_view name;
		std::wstring_view label;
		std::int32_t code;
	};
	inline constexpr KeyNameEntry KeyNameList[] = {
		// Function row.
		{ "escape", L"Esc", 0x01 },
		{ "f1", L"F1", 0x3B }, { "f2", L"F2", 0x3C }, { "f3", L"F3", 0x3D }, { "f4", L"F4", 0x3E },
		{ "f5", L"F5", 0x3F }, { "f6", L"F6", 0x40 }, { "f7", L"F7", 0x41 }, { "f8", L"F8", 0x42 },
		{ "f9", L"F9", 0x43 }, { "f10", L"F10", 0x44 }, { "f11", L"F11", 0x57 }, { "f12", L"F12", 0x58 },
		{ "printscreen", L"Print Screen", 0xB7 }, { "scrolllock", L"Scroll Lock", 0x46 }, { "pause", L"Pause", 0xC5 },
		// Number row.
		{ "grave", L"` (grave)", 0x29 },
		{ "1", L"1", 0x02 }, { "2", L"2", 0x03 }, { "3", L"3", 0x04 }, { "4", L"4", 0x05 }, { "5", L"5", 0x06 },
		{ "6", L"6", 0x07 }, { "7", L"7", 0x08 }, { "8", L"8", 0x09 }, { "9", L"9", 0x0A }, { "0", L"0", 0x0B },
		{ "minus", L"- (minus)", 0x0C }, { "equals", L"= (equals)", 0x0D }, { "backspace", L"Backspace", 0x0E },
		{ "insert", L"Insert", 0xD2 }, { "home", L"Home", 0xC7 }, { "pageup", L"Page Up", 0xC9 },
		{ "numlock", L"Num Lock", 0x45 }, { "numpaddivide", L"Numpad /", 0xB5 }, { "numpadmultiply", L"Numpad *", 0x37 },
		{ "numpadminus", L"Numpad -", 0x4A },
		// Top letter row.
		{ "tab", L"Tab", 0x0F },
		{ "q", L"Q", 0x10 }, { "w", L"W", 0x11 }, { "e", L"E", 0x12 }, { "r", L"R", 0x13 }, { "t", L"T", 0x14 },
		{ "y", L"Y", 0x15 }, { "u", L"U", 0x16 }, { "i", L"I", 0x17 }, { "o", L"O", 0x18 }, { "p", L"P", 0x19 },
		{ "leftbracket", L"[ (left bracket)", 0x1A }, { "rightbracket", L"] (right bracket)", 0x1B }, { "backslash", L"\\ (backslash)", 0x2B },
		{ "delete", L"Delete", 0xD3 }, { "end", L"End", 0xCF }, { "pagedown", L"Page Down", 0xD1 },
		{ "numpad7", L"Numpad 7", 0x47 }, { "numpad8", L"Numpad 8", 0x48 }, { "numpad9", L"Numpad 9", 0x49 },
		{ "numpadplus", L"Numpad +", 0x4E },
		// Home row.
		{ "capslock", L"Caps Lock", 0x3A },
		{ "a", L"A", 0x1E }, { "s", L"S", 0x1F }, { "d", L"D", 0x20 }, { "f", L"F", 0x21 }, { "g", L"G", 0x22 },
		{ "h", L"H", 0x23 }, { "j", L"J", 0x24 }, { "k", L"K", 0x25 }, { "l", L"L", 0x26 },
		{ "semicolon", L"; (semicolon)", 0x27 }, { "apostrophe", L"' (apostrophe)", 0x28 }, { "enter", L"Enter", 0x1C },
		{ "numpad4", L"Numpad 4", 0x4B }, { "numpad5", L"Numpad 5", 0x4C }, { "numpad6", L"Numpad 6", 0x4D },
		// Bottom letter row.
		{ "z", L"Z", 0x2C }, { "x", L"X", 0x2D }, { "c", L"C", 0x2E }, { "v", L"V", 0x2F }, { "b", L"B", 0x30 },
		{ "n", L"N", 0x31 }, { "m", L"M", 0x32 },
		{ "comma", L", (comma)", 0x33 }, { "period", L". (period)", 0x34 }, { "slash", L"/ (slash)", 0x35 },
		{ "up", L"Up arrow", 0xC8 },
		{ "numpad1", L"Numpad 1", 0x4F }, { "numpad2", L"Numpad 2", 0x50 }, { "numpad3", L"Numpad 3", 0x51 },
		{ "numpadenter", L"Numpad Enter", 0x9C },
		// Space row.
		{ "space", L"Space", 0x39 }, { "apps", L"Menu (the context menu key)", 0xDD },
		{ "left", L"Left arrow", 0xCB }, { "down", L"Down arrow", 0xD0 }, { "right", L"Right arrow", 0xCD },
		{ "numpad0", L"Numpad 0", 0x52 }, { "numpaddecimal", L"Numpad . (decimal)", 0x53 },
	};
	// Other names config.yml may hold for a key (older or shorter ones), and the name they stand for.
	struct KeyNameAlias {
		std::string_view alias;
		std::string_view name;
	};
	inline constexpr KeyNameAlias KeyNameAliases[] = { { "`", "grave" }, { "~", "grave" }, { "esc", "escape" } };

	// The key code for a name (lower case; an alias too), or 0 for none.
	inline std::int32_t KeyCodeOf(std::string_view lower) {
		for (const auto& alias : KeyNameAliases) {
			if (alias.alias == lower) lower = alias.name;
		}
		for (const auto& key : KeyNameList) {
			if (key.name == lower) return key.code;
		}
		return 0;
	}
}
