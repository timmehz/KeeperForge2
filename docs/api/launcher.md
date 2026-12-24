# Launcher

## Icon
Launcher/Resources/KeeperForge2Launcher.ico, built into the exe by Launcher.rc. Sizes 16,
20, 24, 32, 40, 48 and 64 as 32-bit bitmaps and 256 as PNG, each cropped from one sheet
made with Google's Gemini, with the corners made transparent.

## The window's tabs (LauncherWindow, SettingsPage) [written 2026-12-17; Restart the game seen working in the logs of 2026-12-23]
- Three tabs along the top: Console (the console and the command box), Stats (the game's figures and their Reset
  button, [console-commands.md](console-commands.md)) and Settings.
- Settings lists every setting of config.yml in the file's order (Config::Options), under headings, in large type:
  its name, its key, its description (the comment config.yml has above it) and a control. [user, 2026-12-17] Nothing is
  typed: a large check box for on/off; a slider for a number, with its value beside it and its words at its ends
  (frame_rate: VSync and No limit at the left; autosave: Off; cpu_threads: the game's own at the left, All at the
  right; a setting with no top gets one: logs_kept 100, menu_height 2160, cpu_threads the PC's threads; a larger value
  set by hand widens it); a swatch for a color, whose menu has Windows' color picker and the game's own; and a list to pick from for everything else: renderer, anti_aliasing
  (FXAA, SMAA, MSAA x2, x4, x8), resolution (your screen's own modes and the usual sizes, largest first), the keys,
  flame_packs (all, off, or one of the packs found), window_place (auto, or where the window was left). A value config.yml has that a list does not offer is added to it as it is. Only the lobby password
  is typed. What a setting can take comes from the same checks config.yml's loading uses (ConfigCheck: words, number
  range; the keys now have their list there too). The launcher's own setting (launcher_maximized) is left out.
- A setting the game reads only as it starts says "needs a restart" beside its name (Config::IsLive lists the others).
  A changed one shows its name in another color with a dot; a value it cannot take turns it red and nothing is saved.
- Save writes the changed values with one write (ConfigFile::SetMany reads the file again first, so values the game
  changed meanwhile, such as window_place, are kept; values with a '#' or spaces at an end are quoted). "Save and
  apply" also sends ConsolePipe::ReloadConfigCommand to a running game, which reads config.yml again and applies the
  live settings (Runtime's ConfigReload, [logging-and-config.md](logging-and-config.md)); its console says what took
  effect and what waits for the next start. Undo puts every control back to the file. Closing the window with changes
  not saved asks first.
- "Reset to defaults" (left of the status): after a warning ("are you sure", default No), every setting on the page
  is written back to its default and saved.
- "Restart the game": changes not saved are offered to be saved first; then, after a warning that anything not saved
  in the game is lost, the launcher ends the game (TerminateProcess) and starts it again (main.cpp's PlayLoop; the
  command pipe waits for the new game, ConsoleServer::GameEnded; the last game's job is let go, ending its renderer
  process). With no game running (the last one ended with an error and the window stayed), it starts one.
- The page reads config.yml again each time it is shown with nothing waiting to be saved.
- The mouse wheel over the page scrolls it, never the list or slider under the pointer (the message loop hands it to
  the page).
- Middle-click scrolling in all three tabs (AutoScroll.cpp, our own): a middle click or press over the console, the
  figures or the settings shows a round sign there, and the box scrolls toward the pointer, faster the further away;
  the pointer is an arrow showing which way (drawn by the launcher, no cursor files). A press held a third of a second or
  more ends with its release; a click ends with the next button, key or wheel turn. Escape ends it too. [user,
  2026-12-18] A quick click with the pointer moved fast at once used to count as a drag, so the release ended it.
  The sign and pointer are 56 pixels at 100% display scale, drawn smooth-edged; each step moves by the time really
  gone, and the console scrolls by pixels, not lines. The steps come once a screen refresh (a thread of its own waits on
  DwmFlush and asks for each), not from a timer, which was uneven and looked laggy. A step is skipped while a click or key is waiting
  ([user, 2026-12-18]: posted messages come before input, so with a step always waiting a second middle click was never
  seen and did not stop it); any click in the launcher while it scrolls ends it and is used up.
- [user, 2026-12-18] A setting that only does something while another is on is hidden while that one is off, so the
  page shows only what matters: the CRT, bloom and ambient occlusion amounts, the ray tracing parts, wall, fog and rock
  smoothing (model_smoothing), the bump mapping extras, window_place (window_mode windowed), menu_height
  (widescreen_menus), autosave_keep, the Steam settings (steam_multiplayer on) and lan_address (steam_multiplayer off).
  It follows the control as it is set, saved or not; a hidden setting keeps its value. A heading with nothing under it
  is hidden too (SettingsPage.cpp's Parents list).
- Names keep short forms in capitals (CRT, GPU, CPU, LAN, WASD, GUI). The descriptions are 13.5 points, the section
  lines 4 pixels (at 100% display scale).
- A status too long for the bar ends in "..." at a word; with the mouse over it, the whole of it shows in a box above
  the bar, drawn inside the launcher's window (a child window of the page, which the mouse passes through), gone when
  the mouse leaves.
- The settings page draws off screen and copies the result in one go (its rows, the status bar, the check boxes and
  colors), so changing a value or scrolling does not flash.
- Scrolling the settings page moves only the controls in or coming into sight, without drawing them, then draws the
  page once: its rows window is WS_EX_COMPOSITED, so the text and every control are painted together off screen and
  shown in one go. [user, 2026-12-17] Moving and redrawing every control at each step made it choppy; [user,
  2026-12-18] sliding it with ScrollWindowEx left each control to paint its own background and then itself, which
  flashed.
- The lists' open drop-downs have dark scroll bars too.
- [user, 2026-12-18] Search bar at the top of the Settings tab: what is typed jumps to the first setting whose name or
  key holds it (case ignored) and marks that row green (a green band with a brighter stripe at its left); Enter goes
  to the next match, Escape empties the box, Ctrl+F anywhere on the page goes to it. With "Search categories" ticked it
  searches the headings instead. Hidden settings are not found; a hidden one that matches says which setting shows it.
- The names, keys and descriptions are read-only edit boxes without borders (in the page's colors), so they can be
  selected and copied the usual Windows way: drag, double click, Ctrl+C, or right click > Copy. They are controls,
  placed and shown with the rest as the page scrolls; the notices ("needs a restart") are still painted beside them.
- [2026-12-19] Mods' own settings (written, not tested): after config.yml's, a section for each `KeeperForge2\mods\<folder>`
  with a config.yml ("Mod: <folder>", in name order), its settings with their comments. Each setting's control comes from a
  `Values:` or `Range:` line in its comment (docs/api/mods.md, "A mod's config.yml"); a range too wide for a slider, such as
  the Endless Keeper mod's seed, is a box that takes digits only, the one other typed setting beside the lobby password.
  Save writes each changed value into its own file (ConfigFile::SetMany, the rest of the file kept); a value outside its
  list or range is shown in red and nothing is saved. Mods read their file at start, so all are "needs a restart".
  "Reset to defaults" leaves them alone.
- The key settings list every key of a 100% keyboard but Shift, Ctrl, Alt and Windows, in the keyboard's order
  (Shared's KeyNames.h, which config.yml's check and the game's PanelKeys use too).
- The console's and the figures' scroll bars are dark, as the settings page's are.
- launcher_maximized: on when the window was last left maximized, and it opens so again.

## Start-up order
1. FolderLayout::Prepare: create the KeeperForge2 folders and move old
   files in (see [logging-and-config.md](logging-and-config.md)).
2. The logger starts (reads `KeeperForge2\config.yml`).
3. With `steam_multiplayer` on and steam_api.dll present: when Steam is not running, start it (from Steam's own
   registry entry, as the signed-in user) and wait until it has signed in, at most `steam_start_wait` seconds; an
   error and stop only when Steam cannot be found
   ([game/steam-multiplayer.md](../game/steam-multiplayer.md)). Then
   GameFiles::Verify (below).
4. Start DKII-DX.exe paused, in a kill-on-close job object, with the
   chosen renderer in the environment variable `KEEPERFORGE2_RENDERER`.
5. Load KeeperForge2 first (below), then resume the game. If that cannot be
   done, resume the game and inject KeeperForge2.dll the older way
   (LoadLibrary in a remote thread, then call `KeeperForge2_Initialize`);
   the runtime then races the game's start.
6. Wait for the game to close. If the game's crash report starts and the game
   is still open 20 seconds later, close it (see
   [logging-and-config.md](logging-and-config.md)).

## 4 GB memory (memory_4gb)
- With `memory_4gb: on` (the default), after the file checks the launcher writes
  `KeeperForge2-DKII-DX.exe` into the game folder: DKII-DX.exe with only the
  large address aware flag set. It rewrites it only if it differs, and starts it
  instead of DKII-DX.exe. The original is not changed. Off removes the copy.
- The copy is made on each player's PC and is never shared. Its code is the
  same, so all addresses still apply. It stays in the game folder because
  Windows looks for the game's DLLs (ddraw.dll) next to the exe first.
- [unverified] Setting the flag on the paused game is too late, as Windows
  should read it from the file when creating the process.
- [verified in export] The game reads total memory as a signed number in one
  place and adds two free memory figures in another, which large values break.
  So MemoryWatch keeps what GlobalMemoryStatus reports at 2 GB, as without the flag.
- [verified in export] The lobby's Ram column is the only use of 0x543820, which
  was stuck at 2048 for that reason. With the flag it now shows the PC's memory, up
  to 4096. Each player's number is their own, sent to the others in the slot data.
- Not tested yet. Pointers above 2 GB may break the game or its DLLs. A new exe
  name may also need a new Windows firewall rule for direct TCP/IP games.

## Loading KeeperForge2 with the game's DLLs (LoadRuntimeFirst)
- While the game is paused only the exe and ntdll are in memory. The launcher
  writes a new import table into the game, above the exe: an entry for
  KeeperForge2.dll (importing `KeeperForge2_Initialize`) first, then the
  game's own entries. The exe's header in memory is pointed at it and its
  pre-bound import list is dropped. The exe file is not changed.
- Windows then loads KeeperForge2.dll with the game's DLLs (it has to be in
  the game folder, as it is found by name) and starts it before patch.dll
  and what patch.dll brings in (ddraw.dll).
- In DllMain, `reserved` is set for such a load. The runtime then
  (StartEarly): lets the Renderer act on the other DLLs while none has
  started (it keeps DDrawCompat from starting when a new renderer is chosen,
  see [game/renderer.md](../game/renderer.md)), and hooks the exe's start
  routine through HookManager, so `Initialize` runs on the game's main
  thread before any game code. This also ends the race where the game could
  set up its display before the runtime was in.
- Tested: the launcher logs that KeeperForge2.dll loads with the game's
  DLLs, the runtime starts before the game sets up its display, and
  DDrawCompat is kept from starting.

## Game file checks (GameFiles)
- Each required file is checked by name. The game's own files are also
  checked by size and SHA-256 (Windows BCrypt): Aweman32.dll, ddraw.dll,
  dinput.dll, DKII.EXE, DKII-DX.exe, patch.dll, QMIXER.DLL, SFMAN32.DLL
  and WEANETR.dll.
- KeeperForge2.dll is checked by name only, since it changes with every
  build.
- Each file can list several known original copies (size + checksum), for
  example for other store builds. A file matches if one copy matches both.
- Known copies so far: the Steam release (v1.70), taken from the user's
  install on 2026-10-26. The GOG release is the same game: it passes these
  checks and starts with KeeperForge2 [user, 2026-12-04].
- A file with no known copies listed yet is not checked. The launcher logs
  a warning with its size and checksum, so the values can be added to the
  table in Launcher/Source/GameFiles.cpp.
- Anything missing, unreadable or not matching is listed in one message,
  with the expected and found values, and the launcher stops
  (Logger::Error).
