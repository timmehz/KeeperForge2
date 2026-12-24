# Console commands

The launcher's window takes commands. It shows the game's figures on the left, the console (the launcher's, the
game's and the renderer process's log lines) in the middle, and a box for commands below it. Type a command and press
Enter or click Send; Up and Down bring back earlier commands. The answer is printed in the console and added to the
runtime's log, whatever `log_level` is.

| Command | What it shows |
|---|---|
| `ping` | latency in ms to Steam's nearest servers, and to each player in your Steam lobby |
| `help` | the list |

Commands are not case sensitive. Nothing here touches the simulation, so it changes nothing in multiplayer.

The game's figures are not commands: they are always in the window's side panel (below). The commands `cpu`, `ram`,
`memory`, `gpu`, `vram`, `fps`, `ms`, `frametime`, `stats`, `all` and `reset` were removed for it. So were `online`
(and the invisible "online" Steam lobby every machine kept for it), `ranks` and `clear`.

## The launcher's window (LauncherWindow.cpp)
- The Stats tab: the figures for FPS, frame time, CPU, GPU load, VRAM and RAM (current, minimum, maximum,
  average, measured once a second since the game started or since the last reset), sent by the game once a second
  (PerformanceStats::Panel). Also: the seconds counted and left out of the FPS figures and the `frame_rate` set, the
  share of one core and of the whole PC, the logical processors, shared video memory, the VRAM budget and the card's
  memory, committed memory, the 32-bit address space used and its largest free block, the whole PC's RAM, and the
  graphics card's name. Under it, Reset figures starts every figure again from now (it sends the game a command of
  its own, ConsolePipe::ResetStatsCommand, whose first byte cannot be typed). Its text grows with the window. The figures are drawn by a window of our own, off
  screen first and then copied in one go, so they change in place without flashing (a read-only edit box blanked
  itself at every update); it keeps where it was scrolled to.
  [user, 2026-12-17] It was a side panel beside the console (dragged wider, hidden with an arrow button, its width in
  config.yml's launcher_panel_width and launcher_panel_hidden); it showed through when switching to the Settings tab
  and back, so it became a tab of its own and those two settings are gone.
- The Console tab: the console. Each log level has its own color, as the console window had them: Trace light blue, Debug dark
  gray, Info white, Warning yellow, Error red, Critical white on red. Text printed as it is (answers to commands) is
  light gray, and the commands typed are shown in cyan. It follows new lines while scrolled to the end, and stays put
  while scrolled up. It keeps the last 5000 to 6000 lines; the log files keep everything.
- Below: the command box and Send. While typing, a list above the box shows every command that starts with what is
  typed, with a few words on each. Up and Down choose one (round from end to end), Tab or a click puts it in the box,
  Escape closes the list, Enter sends what is typed. Without the list, Up and Down bring back earlier commands. The
  list's commands are written in LauncherWindow.cpp (Commands), by hand in step with ConsoleCommands.cpp's.
- Text sizes follow the room: the console's text from 10 points when the console is about 900x640 (at 100% display
  scale, the window's first size), growing and shrinking with the smaller of its width and height; the panel's from
  10 points at 270 wide, with its width. Each stays between 0.9 and 2.5 times that, in half points. The command box,
  the suggestions and the buttons follow the console, and the command row grows to fit its text.
- The window closes by itself when the game ends normally. When the launcher stops early (the game not found, for
  example) or the game ends with an error code, it stays open so what happened can be read. Closing it while the game
  runs asks first, as it closes the game too (the launcher's job object).

## How it works
- ConsolePipe (Shared): the launcher makes two named pipes, `\\.\pipe\KeeperForge2-<launcher's process id>-out` (to
  the launcher, any number of writers) and `...-in` (to the game, one reader), and names them in an environment
  variable that the game and the renderer process inherit.
- Each message to the launcher is one line or text, its first byte saying what it is: text as it is, a log level, or
  the side panel's figures. The Logger sends its lines there when the variable is set (otherwise it uses a console
  window, when there is one); a crash report goes too, in parts, without the heap.
- ConsoleServer.cpp (launcher) reads each process's messages on a thread of its own and hands them to the window.
- ConsoleCommands.cpp (runtime) reads the `-in` pipe on a thread of its own, one message a command. With no launcher
  (no variable) it reads a console window's input instead, if there is one.
- PerformanceStats.cpp samples every second on a thread of its own, at below-normal priority, and sends the side
  panel's figures after each sample.
- Sampling uses local clocks. That is fine here, since none of it is simulation code.

## What each figure measures
- **CPU**: the game's processor time over the time passed, as a share of every logical processor (as Task Manager
  shows it). Also the current share of one logical processor (the game does most of its work on one thread, see
  [cpu-threads.md](../game/cpu-threads.md)) and the whole PC's current use.
- **RAM**: the game's working set (its memory in RAM, minimum to average). Also its committed private memory, its
  32-bit address space (used, limit, largest free block; from MemoryWatch: a 32-bit game runs out of address space
  before it runs out of RAM), and the whole PC's RAM in use.
- **GPU**: the graphics card the game uses most (by name).
  - The game's use counts the 64-bit renderer process too (KeeperForge2Renderer.exe, renderer_process), which does
    nearly all the drawing when it runs: RemoteBackend gives its process id (RendererProcessId).
  - load: the busiest GPU engine, the game's and the renderer process's use of each added up, from Windows' "GPU
    Engine" performance counters, which Task Manager reads too.
  - VRAM (minimum to average): the card's own memory both processes use, from Windows' "GPU Process Memory"
    counters (Dedicated Usage, Shared Usage), which give any process's figures. Where they are missing, DXGI's
    figures for the game's own process are used instead. Those only see this process, so with the renderer process
    they showed 0 MB, and the load showed "not known here" [verified: in game, 2026-12-14]. The card is the one
    with the most use, matched to DXGI's list by its LUID (in the counter's instance name) for its name and memory.
  - Also the shared system memory the card uses for the game, and the VRAM budget Windows gives the game now, beside
    the card's own memory.
  - Both need Windows 10 or later; where one is missing, the panel says so.
- **FPS**: frames shown in each second, counted in FrameRate's present hook. Seconds when the player cannot see the
  game are left out, as it may run at 1 fps then (BackgroundRunning). So are seconds without any frame (loading). The
  panel says how many were left out, and the `frame_rate` set in config.yml. Without the present hook (unexpected
  game code) there are no figures.
  Frame time is the time from one frame shown to the next, so a frame limiter's wait is part of it:
  - minimum and maximum: the shortest and longest single frame. The maximum shows a stutter that a whole second's
    fps hides. Frames of a second or more (loading, a pause) are not counted.
  - current: the last second's average.
  - average: all time counted over all frames counted.
  - It is the whole frame (the game's work, drawing, the wait), not the graphics card's own time. That would need
    timing queries in each renderer.

## Ranks (PlayerRanks.cpp)
- Ranks, lowest first: None, Friend, Creator, from the built-in lists of Steam accounts in PlayerRanks.cpp (the Admin
  rank was removed, [user, 2026-12-18]). A rank only changes the name's color in multiplayer (CreatorName: the
  creator's rainbow, friends' gold); it gives no rights.
- Ranks only work with Steam multiplayer: Steam vouches for who is in the lobby. There is no command listing them.
- There are no moderation commands (rank changes, notices to everyone, kicks, bans): they were removed.

## The ping command (SteamMultiplayer::RequestPing)
- It prints the round trip time in ms to Steam's 5 nearest data centers, and to each other member of your Steam lobby.
- Steam's relay network (Steam Datagram Relay, started with `InitRelayNetworkAccess` when Steam multiplayer starts)
  measures its ping to each of Steam's data centers itself. `ping` asks it to measure again now
  (`CheckPingDataUpToDate(0)`), waits on the Steam thread until the measurement has run (at most 15 s; after that
  the last figures are shown and marked so), then reads `GetPingToDataCenter` for each data center.
- Each line is the data center's short code (such as ams or iad) and the best route's time. When the best route goes
  in through another data center, that one is named. When Steam also measured the straight route and it differs,
  that time is shown too.
- Lobby members: Steam's own ping figure for our networking session with each (`GetSessionConnectionInfo`); "no
  connection yet" before any packets have gone between you.

The launcher's window is not built or tested yet. [unverified]
