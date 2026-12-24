#include "ConsolePipe.h"
#include <iterator>
#include <Windows.h>
namespace KeeperForge2::ConsolePipe {
	namespace {
		constexpr const wchar_t* EnvironmentName = L"KEEPERFORGE2_CONSOLE_PIPE";
	}
	std::wstring BaseName(std::uint32_t launcherProcessId) { return L"\\\\.\\pipe\\KeeperForge2-" + std::to_wstring(launcherProcessId); }
	void SetForChildren(const std::wstring& base) { SetEnvironmentVariableW(EnvironmentName, base.c_str()); }
	std::wstring FromEnvironment() {
		wchar_t buffer[256]{};
		const DWORD length = GetEnvironmentVariableW(EnvironmentName, buffer, static_cast<DWORD>(std::size(buffer)));
		if (length == 0 || length >= std::size(buffer)) return {};
		return std::wstring(buffer, length);
	}
	std::wstring OutName(const std::wstring& base) { return base + L"-out"; }
	std::wstring InName(const std::wstring& base) { return base + L"-in"; }
	void* Open(const std::wstring& name, bool forReading, std::uint32_t waitMilliseconds) {
		const ULONGLONG until = GetTickCount64() + waitMilliseconds;
		for (;;) {
			const HANDLE pipe = CreateFileW(name.c_str(), forReading ? GENERIC_READ | FILE_WRITE_ATTRIBUTES : GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
			if (pipe != INVALID_HANDLE_VALUE) {
				if (forReading) {
					DWORD mode = PIPE_READMODE_MESSAGE;
					SetNamedPipeHandleState(pipe, &mode, nullptr, nullptr);
				}
				return pipe;
			}
			// Busy (another process is connecting), or between two of the launcher's listening pipes: try again.
			const DWORD error = GetLastError();
			if ((error != ERROR_PIPE_BUSY && error != ERROR_FILE_NOT_FOUND) || GetTickCount64() >= until) return INVALID_HANDLE_VALUE;
			if (error == ERROR_PIPE_BUSY) WaitNamedPipeW(name.c_str(), 50);
			else Sleep(20);
		}
	}
}
