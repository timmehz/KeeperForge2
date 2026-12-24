#include "ConsoleCommands.h"
#include "ConfigReload.h"
#include "ConsolePipe.h"
#include "Logger.h"
#include "PerformanceStats.h"
#include "SteamMultiplayer.h"
#include "StringUtils.h"
#include <exception>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include <Windows.h>

namespace KeeperForge2 {
	namespace {
		constexpr const char* HelpText =
			"Console commands (type one in the box below, then press Enter or Send; Up and Down bring back earlier ones).\n"
			"The game's figures (FPS, frame time, CPU, GPU, VRAM, RAM) are in the Stats tab; its Reset button starts them again.\n"
			"  ping    your latency in ms to Steam's servers (and to the players in your Steam lobby)\n"
			"  help    this list\n";

		// The ping command's answer, from the Steam thread.
		void PrintPing(const SteamMultiplayer::PingReport& report) {
			std::string text;
			if (report.servers.empty()) {
				text = "Ping: Steam's servers could not be measured"
					+ std::string(report.relayReady ? "" : " (Steam's relay network is not ready: is Steam online?)") + ".\n";
			}
			else {
				text = "Ping to Steam's nearest servers" + std::string(report.timedOut ? " (last measured; the new measurement took too long)" : "") + ":\n";
				for (const auto& server : report.servers) {
					text += "  " + server.code + "  " + std::to_string(server.ping) + " ms";
					if (!server.via.empty()) text += " (through " + server.via + ")";
					if (server.direct >= 0 && server.direct != server.ping) text += ", straight there " + std::to_string(server.direct) + " ms";
					text += "\n";
				}
			}
			if (!report.members.empty()) {
				text += "Ping to the players in your Steam lobby:\n";
				for (const auto& player : report.members) {
					text += "  " + player.name + " (" + std::to_string(player.steamId) + ")  "
						+ (player.ping >= 0 ? std::to_string(player.ping) + " ms" : std::string("no connection yet")) + "\n";
				}
			}
			Logger::Print(text);
		}

		std::vector<std::string> Words(std::string_view line) {
			std::vector<std::string> words;
			std::string word;
			for (const char c : line) {
				if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
					if (!word.empty()) words.push_back(std::move(word));
					word.clear();
				}
				else word += c;
			}
			if (!word.empty()) words.push_back(std::move(word));
			return words;
		}

		void Run(std::string_view line) {
			// The panel's Reset button.
			if (line == ConsolePipe::ResetStatsCommand) {
				PerformanceStats::Reset();
				Logger::Print("The figures start again from now.\n");
				return;
			}
			// The launcher's settings page: "Save and apply".
			if (line == ConsolePipe::ReloadConfigCommand) {
				ConfigReload::Request();
				return;
			}
			const auto words = Words(StringUtils::ToLower(line));
			if (words.empty()) return;
			const std::string& first = words[0];
			if (words.size() <= 2 && (first == "help" || first == "?")) {
				Logger::Print(HelpText);
				return;
			}
			if (words.size() == 1 && first == "ping") {
				if (SteamMultiplayer::RequestPing(&PrintPing)) Logger::Print("Measuring the ping to Steam's servers...\n");
				else Logger::Print("ping: Steam multiplayer is not running, so Steam's servers cannot be measured.\n");
				return;
			}
			Logger::Print("Unknown command '" + std::string(line) + "'. Type help for the list.\n");
		}

		std::string ToUtf8(const wchar_t* text, int length) {
			const int size = WideCharToMultiByte(CP_UTF8, 0, text, length, nullptr, 0, nullptr, nullptr);
			std::string result(static_cast<std::size_t>(size > 0 ? size : 0), '\0');
			if (size > 0) WideCharToMultiByte(CP_UTF8, 0, text, length, result.data(), size, nullptr, nullptr);
			return result;
		}
		std::string Trimmed(std::string text) {
			const auto first = text.find_first_not_of(" \t\r\n");
			if (first == std::string::npos) return {};
			const auto last = text.find_last_not_of(" \t\r\n");
			return text.substr(first, last - first + 1);
		}

		void RunLine(const std::string& line) {
			if (line.empty()) return;
			try { Run(line); }
			catch (const std::exception& error) { Logger::Warning(std::string("Console commands: '") + line + "' failed: " + error.what()); }
		}
		// Blocks in ReadConsoleW until a line is entered; ends when the console goes (the launcher closed). The game
		// closing ends the thread with it.
		void ReadLoop(HANDLE input) {
			std::wstring pending;
			wchar_t buffer[256];
			for (;;) {
				DWORD read = 0;
				if (!ReadConsoleW(input, buffer, static_cast<DWORD>(std::size(buffer)), &read, nullptr)) {
					Logger::Debug("Console commands: the console can no longer be read (error " + std::to_string(GetLastError()) + "), stopping.");
					break;
				}
				if (read == 0) continue;
				pending.append(buffer, read);
				// A line longer than the buffer arrives in parts; act once its end is in.
				std::size_t end = 0;
				while ((end = pending.find(L'\n')) != std::wstring::npos) {
					const std::string line = Trimmed(ToUtf8(pending.data(), static_cast<int>(end)));
					pending.erase(0, end + 1);
					RunLine(line);
				}
				if (pending.size() > 4096) pending.clear();
			}
			CloseHandle(input);
		}

		// The launcher window's commands: one message each (UTF-8). Ends when the launcher closes, which closes the game
		// too (its job object).
		void PipeLoop(HANDLE input) {
			std::string message;
			char buffer[1024];
			for (;;) {
				DWORD read = 0;
				const BOOL whole = ReadFile(input, buffer, static_cast<DWORD>(sizeof(buffer)), &read, nullptr);
				if (!whole && GetLastError() != ERROR_MORE_DATA) {
					Logger::Debug("Console commands: the launcher's window can no longer be read (error " + std::to_string(GetLastError()) + "), stopping.");
					break;
				}
				message.append(buffer, read);
				if (!whole) {
					// The rest of a long message comes next.
					if (message.size() > 4096) message.clear();
					continue;
				}
				RunLine(Trimmed(std::move(message)));
				message.clear();
			}
			CloseHandle(input);
		}
	}

	void ConsoleCommands::Install() {
		// The launcher's window, when the launcher started the game.
		if (const std::wstring base = ConsolePipe::FromEnvironment(); !base.empty()) {
			const HANDLE pipe = ConsolePipe::Open(ConsolePipe::InName(base), true, 3000);
			if (pipe != INVALID_HANDLE_VALUE) {
				std::thread(PipeLoop, pipe).detach();
				Logger::Info("Console commands: type help in the launcher's window for the list.");
				return;
			}
			Logger::Debug("Console commands: the launcher's window could not be reached (error " + std::to_string(GetLastError()) + ").");
		}
		// Otherwise a console window, if there is one.
		const HANDLE input = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
		DWORD mode = 0;
		if (input == INVALID_HANDLE_VALUE || !GetConsoleMode(input, &mode)) {
			if (input != INVALID_HANDLE_VALUE) CloseHandle(input);
			Logger::Debug("Console commands: no console to read from (the game was not started by the launcher), so none.");
			return;
		}
		// Whole lines, shown as they are typed.
		SetConsoleMode(input, mode | ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT | ENABLE_PROCESSED_INPUT);
		// Keys pressed in the window before now are not commands.
		FlushConsoleInputBuffer(input);
		std::thread(ReadLoop, input).detach();
		Logger::Info("Console commands: type help in this window for the list.");
	}
}
