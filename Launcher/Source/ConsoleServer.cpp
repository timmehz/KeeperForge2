#include "ConsoleServer.h"
#include "ConsolePipe.h"
#include "Logger.h"
#include <atomic>
#include <mutex>
#include <thread>
#include <vector>
#include <Windows.h>

namespace KeeperForge2 {
	namespace {
		constexpr DWORD PipeBuffer = 64 * 1024;
		void (*onText)(int, std::string_view) = nullptr;
		void (*onStats)(std::string_view) = nullptr;
		std::wstring outName;
		// The pipe the game reads commands from, once it is connected.
		std::mutex commandMutex;
		HANDLE commandPipe = INVALID_HANDLE_VALUE;
		std::atomic<bool> commandConnected = false;
		// A thread is waiting for a game to connect to the command pipe.
		std::atomic<bool> commandListening = false;

		HANDLE MakeOutPipe() {
			return CreateNamedPipeW(outName.c_str(), PIPE_ACCESS_INBOUND, PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT,
				PIPE_UNLIMITED_INSTANCES, 0, PipeBuffer, 0, nullptr);
		}
		void Deliver(const std::string& message) {
			if (message.empty()) return;
			const auto kind = static_cast<std::uint8_t>(message[0]);
			const std::string_view text(message.data() + 1, message.size() - 1);
			if (kind == ConsolePipe::Stats) {
				if (onStats) onStats(text);
			}
			else if (onText) {
				const bool level = kind >= ConsolePipe::LevelFirst && kind <= ConsolePipe::LevelLast;
				onText(level ? kind - ConsolePipe::LevelFirst : -1, text);
			}
		}
		// One process's lines, until it closes its end.
		void ReadClient(HANDLE pipe) {
			std::vector<char> buffer(PipeBuffer);
			std::string message;
			for (;;) {
				DWORD read = 0;
				const BOOL whole = ReadFile(pipe, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr);
				if (!whole && GetLastError() != ERROR_MORE_DATA) break;
				message.append(buffer.data(), read);
				if (!whole) continue;
				Deliver(message);
				message.clear();
			}
			DisconnectNamedPipe(pipe);
			CloseHandle(pipe);
		}
		// Each process that connects gets a pipe of its own; a new one waits for the next.
		void ListenOut(HANDLE pipe) {
			while (pipe != INVALID_HANDLE_VALUE) {
				const bool connected = ConnectNamedPipe(pipe, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED;
				if (connected) std::thread(ReadClient, pipe).detach();
				else CloseHandle(pipe);
				pipe = MakeOutPipe();
			}
			Logger::Warning("Console: could not make a pipe for the game's lines (error " + std::to_string(GetLastError()) + ").");
		}
		void ListenCommands(HANDLE pipe) {
			commandListening = true;
			if (ConnectNamedPipe(pipe, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED) commandConnected = true;
			commandListening = false;
		}
	}

	bool ConsoleServer::Start(void (*text)(int, std::string_view), void (*stats)(std::string_view)) {
		onText = text;
		onStats = stats;
		const std::wstring base = ConsolePipe::BaseName(GetCurrentProcessId());
		outName = ConsolePipe::OutName(base);
		// Both made now, so they are there before the game looks for them.
		const HANDLE out = MakeOutPipe();
		const HANDLE in = CreateNamedPipeW(ConsolePipe::InName(base).c_str(), PIPE_ACCESS_OUTBOUND, PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT,
			1, 4096, 0, 0, nullptr);
		if (out == INVALID_HANDLE_VALUE || in == INVALID_HANDLE_VALUE) {
			Logger::Warning("Console: could not make the pipes to the game (error " + std::to_string(GetLastError()) + "); its lines are only in its own log.");
			if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
			if (in != INVALID_HANDLE_VALUE) CloseHandle(in);
			return false;
		}
		commandPipe = in;
		ConsolePipe::SetForChildren(base);
		std::thread(ListenOut, out).detach();
		std::thread(ListenCommands, in).detach();
		return true;
	}

	void ConsoleServer::GameEnded() {
		std::lock_guard lock(commandMutex);
		commandConnected = false;
		// Still waiting (the game ended before it connected): the same wait serves the next game.
		if (commandPipe == INVALID_HANDLE_VALUE || commandListening) return;
		commandListening = true;
		DisconnectNamedPipe(commandPipe);
		std::thread(ListenCommands, commandPipe).detach();
	}

	bool ConsoleServer::SendCommand(const std::string& line) {
		if (!commandConnected) return false;
		std::lock_guard lock(commandMutex);
		DWORD written = 0;
		if (WriteFile(commandPipe, line.data(), static_cast<DWORD>(line.size()), &written, nullptr)) return true;
		commandConnected = false;
		return false;
	}
}
