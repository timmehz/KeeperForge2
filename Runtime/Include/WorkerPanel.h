#pragma once
namespace KeeperForge2 {
	// [user, 2026-12-23] The creature panel's tall Imp picture (one for each of its Total, Jobs, Fights and Moods views) has
	// the lines between its four rows painted in. They are taken off the pictures as the game loads them and drawn over the
	// panel as boxes of their own, so they are not part of the portrait. docs/game/worker-panel.md.
	class WorkerPanel {
		public:
			static void Install();
	};
}
