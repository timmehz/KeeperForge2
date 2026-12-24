#include "ConsoleServer.h"
#include "FolderLayout.h"
#include "Launcher.h"
#include "LauncherWindow.h"
#include "Logger.h"
#include "StringUtils.h"
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {
	using KeeperForge2::Logger;
	using KeeperForge2::LauncherWindow;

	// The settings page's "Restart the game": the running game, and whether it is to be started again when it ends.
	std::mutex gameMutex;
	HANDLE runningGame = nullptr;
	std::atomic<bool> restartWanted = false;
	// A thread is running games (PlayLoop); when none is (the last one ended with an error and the window stayed), a
	// restart starts one.
	std::atomic<bool> loopRunning = false;

	// Finds, starts and watches the game once. Returns the code the window shows when it is not 0.
	unsigned long PlayOnce() {
		std::filesystem::path gamePath;
		if (!KeeperForge2::Launcher::FindGame(gamePath)) { return 1; }
		PROCESS_INFORMATION processInfo{};
		if (!KeeperForge2::Launcher::LaunchGame(gamePath, processInfo)) { return 1; }
		{
			std::lock_guard lock(gameMutex);
			runningGame = processInfo.hProcess;
		}
		LauncherWindow::GameStarted();
		Logger::Info("Launched DKII-DX.exe successfully.");
		std::filesystem::path dllPath = std::filesystem::current_path() / "KeeperForge2.dll";
		// Loaded with the game's own DLLs, the runtime starts itself on the game's main thread before the game's code.
		if (const auto loadedFirst = KeeperForge2::Launcher::LoadRuntimeFirst(processInfo.hProcess, gamePath, dllPath)) {
			ResumeThread(processInfo.hThread);
		}
		else {
			Logger::Warning(loadedFirst.error());
			// The older way: into the running game, which then races the runtime (see docs/research-log.md).
			ResumeThread(processInfo.hThread);
			uintptr_t remoteModule = 0;
			if (!KeeperForge2::Launcher::InjectDLL(processInfo.hProcess, dllPath, remoteModule)) {
				Logger::Error("KeeperForge2.dll failed to inject into DKII-DX.exe");
			}
			Logger::Info("KeeperForge2.dll successfully injected into DKII-DX.exe");
			Logger::Debug("KeeperForge2.dll loaded at " + KeeperForge2::StringUtils::ToHex(remoteModule));
			if (!KeeperForge2::Launcher::InitializeRuntime(processInfo.hProcess, remoteModule)) {
				{
					std::lock_guard lock(gameMutex);
					runningGame = nullptr;
				}
				CloseHandle(processInfo.hThread);
				CloseHandle(processInfo.hProcess);
				return 1;
			}
		}
		CloseHandle(processInfo.hThread);
		// The runtime's crash report sets this event. Writing a minidump pauses the game's other threads, so if that hangs
		// nothing inside the game can close it. The name must match CrashHandler.cpp in the runtime.
		const std::wstring crashEventName = L"Local\\KeeperForge2Crash-" + std::to_wstring(processInfo.dwProcessId);
		if (const HANDLE crashEvent = CreateEventW(nullptr, TRUE, FALSE, crashEventName.c_str())) {
			const HANDLE waits[] = { processInfo.hProcess, crashEvent };
			if (WaitForMultipleObjects(2, waits, FALSE, INFINITE) == WAIT_OBJECT_0 + 1 && WaitForSingleObject(processInfo.hProcess, 20000) == WAIT_TIMEOUT) {
				Logger::Warning("The game's crash report did not finish, so the launcher is closing the game.");
				TerminateProcess(processInfo.hProcess, 1);
			}
			CloseHandle(crashEvent);
		}
		WaitForSingleObject(processInfo.hProcess, INFINITE);
		DWORD exitCode = 0;
		GetExitCodeProcess(processInfo.hProcess, &exitCode);
		Logger::Info("DKII-DX.exe exited with code " + std::to_string(exitCode) + ".");
		{
			std::lock_guard lock(gameMutex);
			runningGame = nullptr;
		}
		CloseHandle(processInfo.hProcess);
		return exitCode;
	}
	// Games one after another while a restart is asked for; the last one's code.
	unsigned long PlayLoop() {
		for (;;) {
			const unsigned long code = PlayOnce();
			{
				// With RestartGame's lock, so a restart asked for just now is not lost.
				std::lock_guard lock(gameMutex);
				if (!restartWanted.exchange(false)) {
					loopRunning = false;
					return code;
				}
			}
			KeeperForge2::ConsoleServer::GameEnded();
			Logger::Info("Starting the game again with the settings in config.yml.");
		}
	}
	// The settings page's "Restart the game" (the window's thread): the game is closed and the loop starts it again; with
	// no game running, one is started.
	void RestartGame() {
		std::lock_guard lock(gameMutex);
		if (loopRunning) {
			restartWanted = true;
			if (runningGame != nullptr) {
				Logger::Info("Restarting the game (the launcher's settings page).");
				TerminateProcess(runningGame, 0);
			}
			return;
		}
		loopRunning = true;
		KeeperForge2::ConsoleServer::GameEnded();
		std::thread([] { LauncherWindow::Finished(PlayLoop()); }).detach();
	}

	// Off the window's thread: the start-up's report, the pipes and Steam once, then the games.
	unsigned long RunGame(std::vector<std::string> layoutReport) {
		for (const auto& line : layoutReport) { Logger::Info(line); }
		// The game's lines come to this window; without the pipes they are only in its own log.
		KeeperForge2::ConsoleServer::Start(&LauncherWindow::AddText, &LauncherWindow::SetStats);
		KeeperForge2::Launcher::CheckSteamRunning();
		return PlayLoop();
	}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
	// The window takes the console's place: every line the launcher logs goes there (and to its log file).
	Logger::SetConsoleSink(&LauncherWindow::AddText);
	// Before the logger: it opens its file in the KeeperForge2 folder and reads config.yml from there. Both before the
	// window, which takes its panel's settings from config.yml; the lines logged meanwhile wait for it.
	auto layoutReport = KeeperForge2::FolderLayout::Prepare();
	if (!Logger::Initialize("KeeperForge2Launcher")) { return 1; }
	LauncherWindow::SetRestart(&RestartGame);
	if (!LauncherWindow::Create(instance, show)) {
		MessageBoxW(nullptr, L"The launcher's window could not be made.", L"KeeperForge2 Launcher", MB_OK | MB_ICONERROR);
		return 1;
	}
	loopRunning = true;
	std::thread([report = std::move(layoutReport)]() mutable { LauncherWindow::Finished(RunGame(std::move(report))); }).detach();
	const int code = LauncherWindow::Run();
	Logger::Shutdown();
	return code;
}
