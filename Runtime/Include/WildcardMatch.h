#pragma once
namespace KeeperForge2 {
	// Whether name matches pattern: case ignored, * any run of characters, ? any one.
	inline bool WildcardMatch(const char* pattern, const char* name) {
		const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
		const char* star = nullptr;
		const char* resume = nullptr;
		while (*name != 0) {
			if (*pattern == '*') {
				star = pattern++;
				resume = name;
			}
			else if (*pattern == '?' || lower(*pattern) == lower(*name)) {
				++pattern;
				++name;
			}
			else if (star != nullptr) {
				pattern = star + 1;
				name = ++resume;
			}
			else return false;
		}
		while (*pattern == '*') ++pattern;
		return *pattern == 0;
	}
}
