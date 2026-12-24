#pragma once
#include <string>
#include <string_view>
#include <Windows.h>
namespace KeeperForge2 {
	// The launcher's window, in place of a console, with three tabs along the top. Console: the console with each level
	// in its own color, and below it a box for commands with a Send button (Enter sends too; Up and Down
	// bring back earlier commands). Commands go to the game (ConsoleServer); "clear" empties the console here.
	// Stats: the game's figures (PerformanceStats) and their Reset button. Settings (SettingsPage): config.yml's settings in
	// large type, saved and applied to a running game. The window opens maximized when it was left so (launcher_maximized).
	class LauncherWindow {
		public:
			// Makes and shows the window. The main thread, which then runs Run.
			static bool Create(HINSTANCE instance, int show);
			// The message loop, until the window closes. Returns the process's exit code.
			static int Run();
			// A line or text for the console: level 0 Trace to 5 Critical, -1 for text as it is. Any thread.
			static void AddText(int level, std::string_view text);
			// The Stats tab's figures, replacing the last. Any thread.
			static void SetStats(std::string_view text);
			// The game is running (closing the window asks first, as it closes the game too). Any thread.
			static void GameStarted();
			// What the settings page's "Restart the game" calls (main.cpp: closes the game and starts it again). Before Create.
			static void SetRestart(void (*restart)());
			// The launcher's work is over: the game exited with this code, or never started. The window closes by itself
			// after a game that ended normally; otherwise it stays, so what happened can be read. Any thread.
			static void Finished(unsigned long exitCode);
	};
}
