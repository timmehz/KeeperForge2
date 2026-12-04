# RendererShaping: the game's draws reshaped before they are drawn: model smoothing (round models, walls, highlights) and
# fog shaping (the fog of war, and seen rock, gold and gems), and the DrawShaper that runs them for one draw; and the ray
# tracer's scene made from the game's draws (RayScene). Unlike
# RendererCore it knows the game's world (the fog's tiles and heights), but nothing of the game's process: it works only
# on the data it is given. Built for x86 (linked into the runtime, for drawing in the game's own process) and for x64
# (the 64-bit renderer process does it there, docs/game/renderer-process.md).
add_library(KFRendererShaping STATIC)
target_sources(
	KFRendererShaping
	PRIVATE
		Source/DrawShaper.cpp
		Source/FogShaping.cpp
		Source/ModelSmoothing.cpp
		Source/RayScene.cpp
)
target_include_directories(
	KFRendererShaping
	PUBLIC
		Include
)
target_link_libraries(
	KFRendererShaping
	PUBLIC
		# The Vertex and DrawState it works on (Backend.h), and Logger.
		KFRendererCore
		KFShared
)
