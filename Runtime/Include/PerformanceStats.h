#pragma once
#include <string>
namespace KeeperForge2 {
	// Measures what the game uses, once a second on a thread of its own: processor, memory, graphics card (load and
	// video memory) and frames per second. Each keeps its minimum, maximum, current and average since the runtime
	// started or since it was last reset. Shown in the launcher window's side panel. Nothing here touches the simulation.
	class PerformanceStats {
		public:
			static void Install();
			// All of them, short, for the launcher window's side panel; sent there after each sample (Logger::SendStats).
			static std::string Panel();
			// Every figure starts again from now (the panel's Reset button).
			static void Reset();
	};
}
