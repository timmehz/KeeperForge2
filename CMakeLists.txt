cmake_minimum_required(VERSION 3.20)
project(
	KeeperForge2
	VERSION 0.4.0
	LANGUAGES CXX RC
)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# For MSVC, CMake turns C++23 into /std:c++latest, which moves on to newer drafts with compiler updates. Ask for C++23.
# Visual Studio 2026's compiler (19.50 on) has /std:c++23 and warns that /std:c++23preview is going away (D9048); the
# 2022 ones (19.43 to 19.4x) only have the preview.
if(MSVC AND CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 19.50)
	set(CMAKE_CXX23_STANDARD_COMPILE_OPTION "-std:c++23")
	set(CMAKE_CXX23_EXTENSION_COMPILE_OPTION "-std:c++23")
elseif(MSVC AND CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 19.43)
	set(CMAKE_CXX23_STANDARD_COMPILE_OPTION "-std:c++23preview")
	set(CMAKE_CXX23_EXTENSION_COMPILE_OPTION "-std:c++23preview")
endif()

# Build speed: Visual Studio's own builds (the 64-bit renderer process's, below) compile a project's files one at a time
# unless told otherwise; /MP compiles them on every core. Ninja (the presets) already runs files side by side.
if(MSVC AND CMAKE_GENERATOR MATCHES "Visual Studio")
	add_compile_options(/MP)
endif()

# The game is 32-bit: the x86 presets build the launcher, the runtime and everything they use. The x64 presets build
# only the 64-bit renderer process (docs/game/renderer-process.md): KeeperForge2Renderer.exe and the three libraries it
# is made from, Shared, RendererCore and RendererShaping.
add_subdirectory(Shared)
add_subdirectory(RendererCore)
add_subdirectory(RendererShaping)
if(CMAKE_SIZEOF_VOID_P EQUAL 4)
	add_subdirectory(Runtime)
	add_subdirectory(Launcher)
	# The x86 build also builds the 64-bit renderer process, so one build makes every file the game folder needs:
	# KeeperForge2Renderer.exe lands beside KeeperForge2.dll (out/build/<preset>/Runtime). It is a second CMake build of
	# this same folder for x64 (out/build/<preset>/Renderer64), with the Visual Studio generator, which finds the 64-bit
	# compiler by itself; the x86 environment's own settings are cleared for it. Turn this off to build x86 alone.
	option(KEEPERFORGE2_BUILD_RENDERER64 "Also build the 64-bit renderer process (KeeperForge2Renderer.exe) with the x86 build" ON)
	if(KEEPERFORGE2_BUILD_RENDERER64)
		include(ExternalProject)
		if(CMAKE_VERSION VERSION_GREATER_EQUAL 4.2)
			set(renderer64Generator "Visual Studio 18 2026")
		else()
			set(renderer64Generator "Visual Studio 17 2022")
		endif()
		set(KEEPERFORGE2_RENDERER64_GENERATOR "${renderer64Generator}" CACHE STRING "CMake generator for the 64-bit renderer process's build (a Visual Studio one)")
		set(renderer64Configuration "${CMAKE_BUILD_TYPE}")
		if(NOT renderer64Configuration)
			set(renderer64Configuration Release)
		endif()
		set(renderer64Output "${CMAKE_BINARY_DIR}/Runtime")
		# Every build runs CMake/BuildRenderer64.cmake: it configures the 64-bit build from a fresh cache when its cache is
		# missing or does not match (CMake, generator, Visual Studio, settings), else only builds; and if a build on an old
		# cache fails, it starts over from a fresh one once. So its cache never needs deleting by hand.
		ExternalProject_Add(
			KeeperForge2Renderer64
			SOURCE_DIR "${CMAKE_SOURCE_DIR}"
			BINARY_DIR "${CMAKE_BINARY_DIR}/Renderer64"
			CONFIGURE_COMMAND ""
			BUILD_COMMAND "${CMAKE_COMMAND}"
				"-DSOURCE_DIR=${CMAKE_SOURCE_DIR}"
				"-DBINARY_DIR=${CMAKE_BINARY_DIR}/Renderer64"
				"-DGENERATOR=${KEEPERFORGE2_RENDERER64_GENERATOR}"
				"-DCONFIGURATION=${renderer64Configuration}"
				"-DOUTPUT_DIR=${renderer64Output}"
				-P "${CMAKE_SOURCE_DIR}/CMake/BuildRenderer64.cmake"
			INSTALL_COMMAND ""
			BUILD_ALWAYS ON
		)
	endif()
else()
	add_subdirectory(RendererProcess)
	message(STATUS "KeeperForge2: 64-bit build: only the renderer process (KeeperForge2Renderer.exe); the game's runtime and launcher are built by the x86 presets.")
endif()
