# KeeperForge2Renderer.exe: the 64-bit renderer process (docs/game/renderer-process.md). Built only by the x64 presets;
# it goes beside KeeperForge2.dll, which starts it when config.yml has renderer_process: on.
add_executable(KeeperForge2Renderer WIN32)
target_sources(
	KeeperForge2Renderer
	PRIVATE
		Source/Main.cpp
)
target_link_libraries(
	KeeperForge2Renderer
	PRIVATE
		KFRendererCore
		# Model smoothing and fog shaping, done here for the game's draws.
		KFRendererShaping
		# CommandLineToArgvW.
		shell32
)
