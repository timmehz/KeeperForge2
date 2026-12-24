# Flame port

[Flame](https://github.com/DiaLight/Flame) by DiaLight fixes the game's bugs and adds features. On 2026-11-18
DiaLight allowed KeeperForge2 to fork and embed Flame. The goal is to bring every Flame fix and feature over. This page
lists them all and tracks the port.

How we port:
- Flame works by rebuilding many of the game's own functions and swapping them in. We do **not** copy those rebuilt game
  functions (LICENSE.md section 5.2: no decompiled game code). Instead we hook the original function through
  HookManager and add only what Flame changes: code before or after it, or a small stub over the faulty part.
- Flame's own code (its fixes, features and tools) may be ported as it is, marked `// Ported from Flame: <name>`.
- Flame's bundled libraries (imgui, toml11, CImg, lodepng, stb, lzma2, d3dx) need the project owner's OK first.
- Every address is checked against our DKII-DX.exe export before use; Flame's struct offsets can differ from ours
  (for creatures, Flame's are 4 lower).

Status: **done** (in KeeperForge2, see the linked doc), **covered** (a KeeperForge2 feature already does the job),
**todo** (to port), **ask** (needs a decision first), **skip** (not needed here, with the reason).
Names are Flame's switch names, so each one can be found in Flame's code.

## Game bug fixes

| Flame name | What it fixes | Status | How we do it / notes |
|---|---|---|---|
| backstab_fix | Melee bonus damage used the map direction, not the target's facing | done | game/game-fixes.md |
| workshop_manufacture_build_time_fix | Workshop read the first item's build time, not the current one | done | game/game-fixes.md |
| response_to_threat_fix | Computer keeper never dropped creatures to defend | done | game/game-fixes.md |
| blocking_response_to_threat_fix | Computer keeps picking a creature it cannot drop | done | game/game-fixes.md ("Computer player stuck on one creature") |
| creatures_setup_lair_fix | Creatures on their way to make a home were sent back after map changes | done | game/creature-behavior.md |
| wooden_bridge_burn_fix | Selling one tile of a burning Wooden Bridge put the fire out | done | game/game-fixes.md |
| sleeping_possession_fix | A possessed sleeping creature could not be attacked | done | game/game-fixes.md |
| drop_thing_from_hand_fix | Drop rules only checked on the clicking machine | done | game/game-fixes.md |
| hero_party_spawn_limit_fix | Hero party spawn crashes at the creature limit (no leader made) | done | game/game-fixes.md. Also skips the leader effect, which Flame leaves |
| fix_chat_buffer_invalid_memory_access | Chat message copied past its end | done | game/game-fixes.md |
| buffer_overrun_fix | Exit function list too small | done | game/game-fixes.md |
| while_without_syscall_fix | Network wait loop spins without yielding | done | game/game-fixes.md. Flame's sound thread stop wait is still todo (below) |
| (sound thread stop) | Sound list thread waits in a loop without yielding | done | game/game-fixes.md ("Sound thread stop wait") |
| null_surf_fix | A missing picture gives no surface and crashes | done | game/game-fixes.md. Also logs the missing file's name |
| max_host_port_number_fix | Port number box takes one character too few | done | game/game-fixes.md ("Host port box") |
| override_max_room_count | Room limit of 96 crashes when splitting rooms; raise the limit | done | Crash: game/game-fixes.md. Raising it: `room_limit` (96 to 252, default 100, the host's in multiplayer), game/game-fixes.md ("Room limit option"). Tested in game |
| (bridge without room) | Drawing a room tile with no room crashes | done | game/game-fixes.md ("Room tile with no room") |
| (save path) | Long save path overflows a 64-byte buffer when loading | done | game/game-fixes.md ("Long save path") |
| fix_keyboard_state_on_alt_tab | Keys stay held after alt-tab | done | game/game-fixes.md |
| fix_close_window | Closing the window mid-game ends it abruptly | done | game/game-fixes.md ("Closing the window during a game") |
| multi_interface_fix | LAN games pick the wrong address with several network adapters | done | game/game-fixes.md ("Several network adapters"), `lan_address` (LanAddress). Not tested yet. Off while Steam multiplayer is on |
| display_incompatible_reason | The session list does not say why a game cannot be joined | done | game/game-fixes.md ("Why a game cannot be joined") |
| print_game_start_errors | Start-up failures close without a message | done | game/game-fixes.md ("Start-up errors") |

## Features and options

| Flame name | What it does | Status | How we do it / notes |
|---|---|---|---|
| big_resolution_fix, screen_resolution, expand_surf_idx_array | Resolutions above 1024x768 | covered | Widescreen (game/screen-resolution.md) |
| increase_zoom_level | Zoom out further and in closer | done | game/camera-controls.md ("Wider zoom"), `wide_zoom` |
| use_wheel_to_zoom | Mouse wheel zoom | covered | CameraControls |
| use_wasd_by_default_patch | WASD camera keys | covered | CameraControls |
| hide_mouse_cursor_in_window | Hide Windows' pointer over the game | done | game/renderer.md ("Windows' pointer") |
| bring_to_foreground | Window comes to the front at start | done | game/renderer.md ("Windows' pointer") |
| control_windowed_mode, windowed | Windowed mode, edge scrolling off | done | `window_mode: windowed`, game/renderer.md ("Windowed"). Not tested yet |
| remember_window_location_and_size | Window keeps its place and size | done | `window_place`, game/renderer.md ("Windowed"). Not tested yet |
| limit_tps | Cap the game loop at a rate for fast displays | covered | FrameRate (frame_rate) |
| single core | Run on one CPU | covered | CpuThreads (cpu_threads) |
| force_32bit_everything | 32-bit textures, depth and display | covered | Our DirectDraw only offers 32-bit display and texture formats (DirectDrawLayer) |
| use_cwd_as_dk2_home_dir | Use the working folder as the game folder | skip | The game finds its folder from its exe's path; our launcher starts the real DKII-DX.exe in the game folder, so they are the same |
| modern_windows_support | The game's Windows version check | done | game/game-fixes.md ("Windows version check") |
| notify_another_instance_is_running | Message when the game is already running | done | game/game-fixes.md ("Start-up errors") |
| skippable_title_screen | Skip the title screen with a key | done | game/game-fixes.md ("Title screen wait"), `title_screen_ms` |
| autosave | Saves every few minutes, with switches in the save menu | done | game/autosave.md, with the Save window's two buttons (not tested yet) |
| custom_campaign | Single Player menu button to play a custom campaign (folder of levels) | done (our own) | Flame's is switched off and unfinished; ours: game/custom-campaign.md (approved 2026-11-18, phases 1 and 2 written, not tested) |
| alternative_resources | Load data folders (Flame packs) before the game's own | covered | ModData (flame_packs) |
| registry_to_config | Game settings in a file instead of the registry | done | KeeperForge2\game-registry-config.yml (the owner's choice), `game_registry_file`, game/game-registry.md. Reading tested in game (2026-12-23), saving not checked |
| replace_gog_config | patch.dll's Config.ini in our config | covered | Our renderer replaces patch.dll's display wrapper; its settings are in config.yml |
| replace_mouse_dinput_to_user32 | Mouse from Windows messages instead of DirectInput | done | game/mouse.md, `windows_mouse` (WindowsMouse). Tested in game (2026-12-23, a 26 minute game). Adds holding the pointer to the window; drops Flame's modifier tracking (the game sets those bits itself) |
| disable_bonus_damage | Option: no melee bonus damage | done | `melee-bonus-damage: off`, a session option, game/game-fixes.md ("No melee bonus"). Not tested yet |
| auto_network | Start straight into a network menu | skip | Developer shortcut |
| original_compatible | Turns off fixes that break play with the original 1.7 | skip | All KeeperForge2 players run the same build (ModCheck) |
| game_version_patch | Shows Flame's version | covered | MenuVersionText |
| welcome_window | Start-up window with options (imgui) | skip | Our launcher and config.yml do this; imgui not allowed |
| wine_support | Sets Wine's video memory size | covered | Wine's VideoMemorySize is for Wine's own DirectDraw; our DirectDraw answers the game's video memory question itself (512 MB) |

## Developer tools

| Flame name | What it does | Status | Notes |
|---|---|---|---|
| console, logging | Console window and log channels | covered | Launcher console, Logger, log_level |
| bug_hunter, ExceptionWindow | Stack walk and crash window | done | CrashHandler: function names from Flame's mapping (GameFunctionNames.h), frame chain, all threads, modules. game/game-fixes.md ("Crash reports"). Flame's frame-size walker needs its build tools: not ported. Its crash message window: skip (the report is in the log) |
| replace_heap | Own heap, zeroed blocks; guard pages (off in Flame) | done | `debug_heap: off/zero/guard`, game/game-fixes.md ("Debug heap"). Tested in game (zero) |
| protocol_dump | Logs the network packets | done | log_level trace, game/steam-multiplayer.md ("Packet log"). Its decoding of whole lobby messages: not ported |
| show_wireframe | Key cycles wireframe | done | `wireframe_key`, game/renderer.md ("Wireframe"); solid and wireframe only (no points in DirectX 11/12). Tested in game |
| inspect_tools | Socket logging, debug info | covered | Packet log and LanAddress's log lines |
| visual_debug | Dumps surfaces as pictures | skip | Built on CImg (a bundled library); not asked for |
| scheduler | Run a function later | skip | Helper; we use our own events |

## Flame's open issues

Bug reports on Flame's GitHub (78 to 102, its first two pages, read 2026-12-11). All were still open there, so there
is no Flame fix to port: each is ours to find and fix. Status: todo unless noted.

| Issue | Area | Report (in short) | Status / notes |
|---|---|---|---|
| 102 | Computer player | Does not defend its Dungeon Heart | done, new behavior (computer-keepers.md, heart defense; game-fixes.md, "Computer player defends its heart") |
| 101 | Computer player | Drops creatures into rooms every second without checks (training past level 4, Workshop with no orders, Library with nothing to research) | done (game-fixes.md, "Computer player training past the cap") |
| 100 | Computer player | Breaches (digging and bridging to attack) only once; its attack check ignores its creatures' number and level | done (game-fixes.md, "Computer player attacks only once") |
| 99 | Computer player | A defense flag never ends while corpses or doors are in its area, and the rest of the computer stops | done (game-fixes.md, "Computer player frozen by one threat response") |
| 98 | Computer player | Never rebuilds destroyed rooms | done (game-fixes.md, "Computer player rebuilds rooms it lost") |
| 97 | Computer player | Never sells enemy rooms | done, new behavior: the computer sells captured room tiles when short of gold (game-fixes.md, "Computer player sells captured rooms") |
| 96 | Computer player | Digs only to neutral Portals, never other neutral rooms or special objects | neutral rooms done, new behavior (game-fixes.md, "Computer player digs to neutral rooms"); special objects not |
| 95 | Computer player | Never heals tortured prisoners, so they always die; the editor's prisoner choices make no difference | done, a new feature (game-fixes.md, "Computer player heals its prisoners"; computer-keepers.md, prisoners) |
| 94 | Creatures | The Horned Reaper gets stuck and cannot be summoned again | todo: cause needs a game where it happens; game-fixes.md (Todo) |
| 93 | Creatures | Creatures locked in a room jerk about when a need (sleep, food, pay) cannot be met | todo: needs the game running |
| 92 | Level data | Bile Demon's idle animation fires the Heal effect | todo; findings in game-fixes.md (Todo) |
| 91 | Workers | Imps keep digging a tile whose dig mark was taken off; cannot then reinforce it | done: digging (creature-behavior.md, "Workers and untagged tiles"), repairing (game-fixes.md, "Wall repair task left behind") |
| 89 | Display | Widescreen | covered: Widescreen (game/screen-resolution.md) |
| 88 | Level data | Small mistakes in stock levels (MPD5 bridge, MPD3 rock tile, Royal Guard intro speech, Siege map, level 6a trap) | todo: needs the game running (level files) |
| 87 | Spells | Possession's own mana per second is not charged, only the creature's | done (game-fixes.md, "Possession's own mana") |
| 86 | Game speed | The lowest and highest speeds (numpad - and +) only take effect after a load | done (game-fixes.md, "Game speed keys") |
| 85 | Level data | Goblin's no-Lair message names a Salamander | todo; findings in game-fixes.md (Todo) |
| 84 | Creatures | Imprison mark does nothing, and stays after the creature converts | done (game-fixes.md, "Imprison mark after a change of owner") |
| 83 | Level data | Chickens have no shadow (a chicken from the spell does) | done (game-fixes.md, "Chickens' shadows") |
| 82 | Graphics | Possessing a chicken being eaten shows a Knight's helmet | todo: needs the game running |
| 81 | Graphics | Texture glitches in some animations (Fairy praying, Stone Knight slapped) | todo: needs the game running (mesh data) |
| 80 | Traps | Traps' Obstacle settings are ignored: every trap can be walked through | done (game-fixes.md, "Traps as obstacles") |
| 79 | Torture | The bonus for creatures of the type being tortured never applies | done (game-fixes.md, "Workshop work bonuses") |
| 78 | Creatures | Creatures (often Vampires) stranded in the Temple pool | todo: needs the game running |

## Not ported

- Flame's rebuilt game functions (most of its `src/dk2`): game code, LICENSE.md 5.2. Covered by hooks as listed above.
- Flame's rebuilt GOG patch.dll and network dll (`gog_patch_dll`, `weanetr_dll`): rebuilt from other programs. Our
  Renderer and SteamMultiplayer take their place.
- The level editor patches by Quuz shipped in Flame's `Data` folder: someone else's work, not covered by the permission.

## Order

1. Crash fixes: hero party spawn (done), missing picture (done), bridge without room (done), save path (done), sound thread wait (done), close window (done).
2. Small fixes: port box (done), incompatible reason (done), start-up errors (done), Windows version check (done), blocking threat response (done), several network adapters (done).
   With that, every Flame bug fix is in (checked 2026-11-24 against all of Flame's switches in micro_patches and the
   unnamed fixes in its rebuilt functions).
3. Features: autosave (done, with its buttons), zoom range (done), skippable title (done), custom campaign (done), mouse from Windows messages (done, not tested), settings out of the
   registry (done), windowed mode (done), room limit (done), no melee bonus (done).
4. Developer tools (done): debug heap, packet log, wireframe key, crash report names.
   With that, every Flame feature is ported, covered or skipped for a reason (checked 2026-11-24).
