#pragma once
#include <optional>
#include <string>
#include <string_view>
namespace KeeperForge2 {
	// Lines shown on this machine only, in the multiplayer lobby's chat or the in-game chat, whichever is on screen first:
	// "SYSTEM: <message>" in white or "ALERT: <message>" in red (CreatorName draws them), and game hints. Nothing is sent.
	class Notices {
		public:
			// A notice shown only on this machine, and printed in the console.
			static void ShowLocal(bool alert, std::string_view message);
			// A game hint for this machine's player in the chat, "<label>: <message>" in white (not printed in the console):
			// for things only this player should see, such as their possessed creature's hunger.
			static void ShowHint(std::wstring_view label, std::string_view message);
			struct Notice {
				bool alert = false;
				// "SYSTEM" or "ALERT".
				std::wstring label;
				std::wstring text;
			};
			// The oldest notice waiting to be shown; Pop once it is shown. Game's thread.
			static std::optional<Notice> Next();
			static void Pop();
			// Whether a chat line's text ("<label>: <text>") is a notice that was shown: nullopt if not, else whether it
			// is an alert.
			static std::optional<bool> ShownLine(const wchar_t* line);
	};
}
