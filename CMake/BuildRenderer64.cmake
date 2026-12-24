# Builds the 64-bit renderer process (KeeperForge2Renderer.exe) as part of the x86 build (the root CMakeLists.txt runs
# this with cmake -P on every build). Its own cache in BINARY_DIR is deleted and made again when it is missing or does
# not match (another CMake version, generator or settings, or a Visual Studio update); otherwise it is only built, which
# also reconfigures it by itself when a CMakeLists.txt changed. If a build on an existing cache fails, the cache is
# deleted, made again and the build tried once more, so a stale cache never needs clearing by hand.
#
# Takes: SOURCE_DIR (this repository), BINARY_DIR (out/build/<preset>/Renderer64), GENERATOR (a Visual Studio one),
# CONFIGURATION (Release, Debug...), OUTPUT_DIR (where KeeperForge2.dll is built).

# Bump this to make every machine start the 64-bit build from a fresh cache once.
set(CacheEpoch 1)

foreach(required SOURCE_DIR BINARY_DIR GENERATOR CONFIGURATION OUTPUT_DIR)
	if(NOT DEFINED ${required})
		message(FATAL_ERROR "BuildRenderer64.cmake: ${required} is not set.")
	endif()
endforeach()

# The x86 developer environment's variables (Platform=x86, its INCLUDE and LIB folders) would mislead the 64-bit build.
foreach(variable Platform INCLUDE LIB LIBPATH)
	unset(ENV{${variable}})
endforeach()

# What the cache depends on. The Visual Studio instance is part of it, so an update of Visual Studio (a new compiler)
# starts a fresh cache.
set(studio "")
set(programFiles86 "ProgramFiles(x86)")
set(vswhere "$ENV{${programFiles86}}/Microsoft Visual Studio/Installer/vswhere.exe")
if(EXISTS "${vswhere}")
	execute_process(
		COMMAND "${vswhere}" -latest -property catalog_productDisplayVersion
		OUTPUT_VARIABLE studio OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
endif()
set(fingerprint "epoch ${CacheEpoch}; CMake ${CMAKE_VERSION}; ${GENERATOR}; Visual Studio ${studio}; ${SOURCE_DIR}; ${OUTPUT_DIR}")
set(fingerprintFile "${BINARY_DIR}/KeeperForge2-Renderer64-fingerprint.txt")

function(configure_fresh why)
	message(STATUS "KeeperForge2Renderer (64-bit): ${why}; deleting its cache and configuring again.")
	file(REMOVE_RECURSE "${BINARY_DIR}")
	execute_process(
		COMMAND "${CMAKE_COMMAND}" -S "${SOURCE_DIR}" -B "${BINARY_DIR}" "-G${GENERATOR}" -A x64
			-DKEEPERFORGE2_BUILD_RENDERER64=OFF
			"-DCMAKE_RUNTIME_OUTPUT_DIRECTORY_DEBUG=${OUTPUT_DIR}"
			"-DCMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE=${OUTPUT_DIR}"
			"-DCMAKE_RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO=${OUTPUT_DIR}"
			"-DCMAKE_RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL=${OUTPUT_DIR}"
		RESULT_VARIABLE result)
	if(NOT result EQUAL 0)
		message(FATAL_ERROR "KeeperForge2Renderer (64-bit): configuring failed (${result}).")
	endif()
	file(WRITE "${fingerprintFile}" "${fingerprint}")
endfunction()

function(build result)
	execute_process(
		COMMAND "${CMAKE_COMMAND}" --build "${BINARY_DIR}" --config "${CONFIGURATION}" --target KeeperForge2Renderer --parallel
		RESULT_VARIABLE code)
	set(${result} ${code} PARENT_SCOPE)
endfunction()

# Is a fresh cache needed?
set(fresh "")
if(NOT EXISTS "${BINARY_DIR}/CMakeCache.txt")
	set(fresh "no cache yet")
elseif(NOT EXISTS "${fingerprintFile}")
	set(fresh "its cache was made before this check")
else()
	file(READ "${fingerprintFile}" old)
	if(NOT old STREQUAL fingerprint)
		set(fresh "its cache was made for something else (${old})")
	endif()
endif()

if(fresh)
	configure_fresh("${fresh}")
	build(result)
else()
	message(STATUS "KeeperForge2Renderer (64-bit): its cache is current; building.")
	build(result)
	if(NOT result EQUAL 0)
		# Perhaps a stale cache: once more from a fresh one. A real compile error fails again and is reported below.
		configure_fresh("the build failed on the existing cache")
		build(result)
	endif()
endif()
if(NOT result EQUAL 0)
	message(FATAL_ERROR "KeeperForge2Renderer (64-bit): the build failed (${result}); see the errors above.")
endif()
