#pragma once
#include <string>
#include <string_view>
namespace KeeperForge2 {
	// The launcher's end of ConsolePipe: the lines the game and the renderer process send (to the launcher's window),
	// and the commands typed there (to the game).
	class ConsoleServer {
		public:
			// Makes the pipes and names them for the processes the launcher starts. Before the game starts. `text` gets
			// each line with its level (0 Trace to 5 Critical, -1 for text as it is), `stats` the Stats tab's figures;
			// both on the pipes' own threads.
			static bool Start(void (*text)(int level, std::string_view line), void (*stats)(std::string_view figures));
			// Sends a typed command to the game; false while the game is not listening.
			static bool SendCommand(const std::string& line);
			// The game has ended: the command pipe waits for the next game (a restart) to connect.
			static void GameEnded();
	};
}
