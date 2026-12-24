# A window of its own in place of a console (LauncherWindow).
add_executable(KeeperForge2Launcher WIN32)
target_sources(KeeperForge2Launcher PRIVATE
	Source/main.cpp
	Source/AutoScroll.cpp
	Source/ConsoleServer.cpp
	Source/FolderLayout.cpp
	Source/GameFiles.cpp
	Source/Launcher.cpp
	Source/LauncherWindow.cpp
	Source/PEUtils.cpp
	Source/SettingsPage.cpp
	Resources/Launcher.rc
)
# So a new icon rebuilds the resource.
set_source_files_properties(Resources/Launcher.rc PROPERTIES
	OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Resources/KeeperForge2Launcher.ico"
)
target_link_libraries(KeeperForge2Launcher PRIVATE
	KFShared
	bcrypt
	advapi32
	# The window's dark title bar.
	dwmapi
	# The settings page: sliders (common controls) and dark lists and buttons (themes).
	comctl32
	uxtheme
	# The settings page's color picker.
	comdlg32
)
# DK2 runs elevated, so the launcher must too (UAC prompt on start)
if(MSVC)
	target_link_options(KeeperForge2Launcher PRIVATE
		"/MANIFESTUAC:level='requireAdministrator'"
	)
endif()
target_include_directories(KeeperForge2Launcher PUBLIC
	Include
	../Shared/Include
)
