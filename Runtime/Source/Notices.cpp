#include "Notices.h"
#include "Logger.h"
#include <cwchar>
#include <deque>
#include <mutex>
#include <Windows.h>

namespace KeeperForge2 {
	namespace {
		// Waiting to be shown: dropped when nothing showed them for this long (no lobby or level on screen).
		constexpr ULONGLONG WaitMilliseconds = 5 * 60 * 1000;
		constexpr std::size_t MaxShownKept = 20;

		struct Waiting {
			Notices::Notice notice;
			ULONGLONG until = 0;
		};
		std::mutex noticesMutex;
		std::deque<Waiting> waiting;
		// Shown notices' lines ("<label>: <text>"), for their color while they stay in the chat.
		std::deque<std::pair<std::wstring, bool>> shown;
		std::wstring Wide(std::string_view utf8) {
			if (utf8.empty()) return {};
			const int length = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
			std::wstring wide(static_cast<std::size_t>(length > 0 ? length : 0), L'\0');
			if (length > 0) MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), length);
			return wide;
		}
	}

	void Notices::ShowLocal(bool alert, std::string_view message) {
		{
			std::lock_guard lock(noticesMutex);
			waiting.push_back({ Notices::Notice{ alert, alert ? L"ALERT" : L"SYSTEM", Wide(message) }, GetTickCount64() + WaitMilliseconds });
		}
		Logger::Print(std::string(alert ? "ALERT" : "SYSTEM") + ": " + std::string(message) + "\n");
	}

	void Notices::ShowHint(std::wstring_view label, std::string_view message) {
		std::lock_guard lock(noticesMutex);
		// A hint is only worth showing now: dropped if no chat shows it within 10 s.
		waiting.push_back({ Notices::Notice{ false, std::wstring(label), Wide(message) }, GetTickCount64() + 10 * 1000 });
	}

	std::optional<Notices::Notice> Notices::Next() {
		std::lock_guard lock(noticesMutex);
		const ULONGLONG now = GetTickCount64();
		while (!waiting.empty() && now > waiting.front().until) waiting.pop_front();
		if (waiting.empty()) return std::nullopt;
		return waiting.front().notice;
	}
	void Notices::Pop() {
		std::lock_guard lock(noticesMutex);
		if (waiting.empty()) return;
		const auto& notice = waiting.front().notice;
		shown.emplace_back(notice.label + L": " + notice.text, notice.alert);
		if (shown.size() > MaxShownKept) shown.pop_front();
		waiting.pop_front();
	}
	std::optional<bool> Notices::ShownLine(const wchar_t* line) {
		if (line == nullptr) return std::nullopt;
		std::lock_guard lock(noticesMutex);
		for (const auto& [text, alert] : shown) {
			if (std::wcsncmp(line, text.c_str(), text.size()) != 0) continue;
			// The line ends there (0, or the lobby chat's 0xFFFF line end).
			const wchar_t after = line[text.size()];
			if (after == 0 || after == static_cast<wchar_t>(0xFFFF)) return alert;
		}
		return std::nullopt;
	}
}
