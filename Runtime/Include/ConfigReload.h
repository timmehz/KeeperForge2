#pragma once
namespace KeeperForge2 {
	// config.yml read again while the game runs: the launcher's settings page sends ConsolePipe::ReloadConfigCommand
	// ("Save and apply"), and the game applies the settings Config::IsLive lists (log_level, frame_rate, ambient_occlusion,
	// bloom, highlight_bulge, ray_tracing's parts, autosave, the panel keys, editor_dark_windows). The log says which
	// changed settings took effect and which wait for the next start.
	class ConfigReload {
		public:
			// After FrameRate (the reload runs on the game's thread, right after a frame is shown).
			static void Install();
			// From any thread: config.yml is read again after the next frame.
			static void Request();
	};
}
