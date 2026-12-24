#pragma once
namespace KeeperForge2 {
	// Reads commands typed into the launcher's window (through ConsolePipe; or a console window, when there is one and
	// no launcher) on a thread of its own and answers there: cpu, ram, gpu, fps, stats, reset, online, ping, ranks,
	// help. See docs/api/console-commands.md.
	class ConsoleCommands {
		public:
			// After the logger has its console.
			static void Install();
	};
}
