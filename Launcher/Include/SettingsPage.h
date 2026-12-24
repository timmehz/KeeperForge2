#pragma once
#include <Windows.h>
namespace KeeperForge2 {
	// The launcher window's Settings tab: every setting of config.yml (Config::Options, in the file's order, in sections),
	// each with its description and a control of its own in large type, none of them typed in: a check box for on/off, a
	// slider for a number (its words, such as off or vsync, at its ends), a swatch with Windows' color picker for a color,
	// and a list to pick from for anything else (only the lobby password is typed). Settings the game only reads as it starts say "needs a restart".
	// After them, each mod's own config.yml (KeeperForge2\mods\<folder>), a section each, saved back into that file; a mod's
	// "Values:" or "Range:" comment line picks the control (a range too wide for a slider, a seed, is a box for digits).
	// Save writes the changed values to config.yml (the rest of the file is kept); "Save and apply" also tells a running
	// game to read it again (ConsolePipe::ReloadConfigCommand), which applies the settings that can change while it runs.
	// Undo puts every control back to what config.yml holds. "Reset to defaults" (after a warning) writes every setting's
	// default; "Restart the game" closes the game and starts it again, so the settings that need a restart take effect. The main thread only.
	class SettingsPage {
		public:
			// Makes the page (hidden) inside parent. gameRunning says whether there is a game to apply settings to; restart
			// closes the game (if it runs) and starts it again ("Restart the game").
			static bool Create(HWND parent, int dpi, bool (*gameRunning)(), void (*restart)());
			static void Place(int x, int y, int width, int height);
			// Shown: config.yml is read again first when nothing is waiting to be saved (the game may have changed it).
			static void Show(bool shown);
			// Changes not saved yet.
			static bool HasChanges();
			// Saves (and with apply, sends to the game). False when nothing could be saved (a value a setting cannot take).
			static bool Save(bool apply);
			// The message loop's own look at each message: the mouse wheel over the page scrolls it, instead of changing
			// the list or slider under the pointer, and Ctrl+F goes to the search box. True when it took the message.
			static bool PreTranslate(MSG& message);
			// Middle-click scrolling (AutoScroll): whether a window is the page's list or inside it, and the list scrolled by
			// pixels (down when positive; it only scrolls up and down).
			static bool OwnsWindow(HWND window);
			static void ScrollBy(int dx, int dy);
	};
}
