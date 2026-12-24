# RendererCore: the renderer's parts that talk to the graphics card, with no game-specific code: the Backend interface
# and its DirectX 11, DirectX 12 and Vulkan backends, their shaders, our own Vulkan declarations, and the texture
# upscaler. Built for x86 (linked into the runtime, the game's own process) and for x64 (for the 64-bit renderer process,
# docs/game/renderer-process.md). Include/ is what its users see; Source/ is its own.
add_library(KFRendererCore STATIC)
target_sources(
	KFRendererCore
	PRIVATE
		Source/Backend.cpp
		Source/BackendD3D11.cpp
		Source/BackendD3D12.cpp
		Source/BackendVulkan.cpp
		Source/PictureFiles.cpp
		Source/RemoteBackend.cpp
		Source/TextureUpscale.cpp
)
target_include_directories(
	KFRendererCore
	PUBLIC
		Include
	PRIVATE
		Source
)
target_link_libraries(
	KFRendererCore
	PUBLIC
		# Logger, Config and StringUtils.
		KFShared
		# DirectX 12, the shader compiler and Vulkan are loaded at run time, so a program using this still starts where
		# they are missing.
		d3d11
		dxgi
		dxguid
		# PictureFiles: pictures saved as PNG with Windows' imaging component.
		ole32
		windowscodecs
		# TextureUpscale: its cache's pieces deflated with Windows' compression API.
		Cabinet
)
