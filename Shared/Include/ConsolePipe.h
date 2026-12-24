#pragma once
#include <cstdint>
#include <string>
namespace KeeperForge2::ConsolePipe {
	// The launcher's window takes the place of a console. The game (and the renderer process it starts) send it their
	// lines through one named pipe, and it sends the commands typed there to the game through another. The launcher
	// puts the pipes' base name in an environment variable, which the game and its children inherit; without it (a game
	// not started by the launcher) there is no window to talk to.
	// To the launcher: any number of writers, one message a line. The first byte of each says what it is.
	enum Kind : std::uint8_t {
		// Text as it is (answers to commands, crash reports).
		Text = 0,
		// A log line: 1 Trace, 2 Debug, 3 Info, 4 Warning, 5 Error, 6 Critical.
		LevelFirst = 1,
		LevelLast = 6,
		// The figures for the window's side panel (PerformanceStats), replacing the last.
		Stats = 7,
	};
	// To the game: a command typed in the window as it is, or one of these the window's buttons send (a first byte no one
	// can type there).
	constexpr char ResetStatsCommand[] = "\x01reset-stats";
	// The settings page's "Save and apply": the game reads config.yml again and applies what it can while it runs.
	constexpr char ReloadConfigCommand[] = "\x01reload-config";
	// The base name for the launcher's own process ("\\.\pipe\KeeperForge2-<id>").
	std::wstring BaseName(std::uint32_t launcherProcessId);
	// Puts the base name where the processes the launcher starts find it. The launcher, before starting the game.
	void SetForChildren(const std::wstring& base);
	// The base name the launcher gave this process ("" when it was not started by the launcher).
	std::wstring FromEnvironment();
	// Lines to the launcher, and commands to the game.
	std::wstring OutName(const std::wstring& base);
	std::wstring InName(const std::wstring& base);
	// Opens a pipe the launcher made (GENERIC_WRITE for OutName, GENERIC_READ for InName, read in whole messages), waiting
	// up to `waitMilliseconds` while it is busy. INVALID_HANDLE_VALUE (as a pointer-sized number) when it cannot.
	void* Open(const std::wstring& name, bool forReading, std::uint32_t waitMilliseconds);
}
