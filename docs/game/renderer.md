# Renderer (DirectX 11, DirectX 12, Vulkan)

KeeperForge2 can draw the game with a modern graphics API instead of the game's
own Direct3D 6. It does this by giving the game its own DirectDraw and Direct3D
(Runtime/Source/Renderer/DirectDrawLayer.cpp), which hand the work to a backend
(BackendD3D11/D3D12/Vulkan.cpp). Set with `renderer:` in config.yml: `vulkan` by
default, `dx11` or `dx12`. The game's own Direct3D through patch.dll (`original`)
is no longer offered (user's choice, 2026-11-05): that word or an unknown one
gives Vulkan, which is written back to config.yml.

## How the game reaches DirectDraw
- The game calls `DirectDrawCreate` and `DirectDrawEnumerateA` through its import
  table: 0x66C020 and 0x66C024, which point at PATCH.DLL's exports (GOG/Steam
  release). The thunks are 0x5B29F6 and 0x5B29F0. Calls: 0x5574CF and 0x5579B4
  (device and mode lists at startup), 0x5B4DEC (the real one). [verified]
- The real one (0x5B4DE0, called from the screen setup) runs only while the
  game's DirectDraw pointer 0x79D3D0 is 0; 0x5B4050 hands it out with AddRef.
  So the game makes its DirectDraw once and keeps it. [verified]
- KeeperForge2 writes its own functions into the two import slots when a new
  renderer is chosen, before 0x79D3D0 is set. If it is already set (the runtime
  started late, not through the launcher), that session draws with patch.dll's
  Direct3D, as nothing else can take over. [verified mechanism]

## DDrawCompat (the game folder's ddraw.dll) [verified]
- The Steam release's ddraw.dll is DDrawCompat, a third-party DirectDraw
  compatibility layer (its strings in our export, its license and its log
  DDrawCompat-DKII-DX.log in the game folder). patch.dll imports it, so it
  is loaded at start even when the game uses our DirectDraw.
- At load it hooks display modes, the registry and the graphics driver (the
  NVIDIA user mode driver). On the first call of any of its exports it also
  installs DirectDraw, Direct3D and GDI hooks (each export calls the install
  routine first). [unverified: that it is what blacks out our renderers]
- With those hooks in, D3DIM700/D3DIM are loaded and our DirectX 11 picture
  never reached the window (its pixels read back black) [verified].
- It installs them on its own while loading, before a late-injected runtime
  starts (its "installed" byte was already set when the runtime looked;
  setting it first was tried and was too late) [verified]. So the launcher
  loads KeeperForge2 with the game's DLLs (see
  [api/launcher.md](../api/launcher.md)), and when one of our renderers is
  chosen Renderer::BeforeDllsStart turns DDrawCompat's start routine into
  "return TRUE" before it runs (only if it really is DDrawCompat, found by
  its "DDrawCompat loaded successfully" string). Its two TLS callbacks are
  the compiler's thread-local init/cleanup with nothing to do then
  [verified in the export]. patch.dll's ddraw.dll imports are then pointed
  at Windows' own ddraw.dll, so nothing reaches the DDrawCompat that never
  started. A start through the launcher always keeps it out now.
  Tested: DirectX 11, DirectX 12 and Vulkan all show the game with this.

## What the game uses (as patch.dll's wrapper answers it) [reference]
Flame rebuilt patch.dll's DirectDraw/Direct3D wrapper; which of its methods do
real work tells what the game calls. In plain terms:
- DirectDraw 1: CreateSurface, EnumDisplayModes, GetCaps, SetCooperativeLevel,
  SetDisplayMode, RestoreDisplayMode, QueryInterface for DirectDraw 2/4 and
  Direct3D 1/2. DirectDraw 2: CreateSurface (FourCC video surfaces only), GetCaps,
  GetFourCCCodes, GetAvailableVidMem. DirectDraw 4: CreateSurface (textures),
  GetCaps, GetDeviceIdentifier, QueryInterface for Direct3D 3.
- Surfaces (version 2 table): Blt, BltFast, Flip, GetAttachedSurface (back
  buffer), Lock/Unlock, SetColorKey, GetSurfaceDesc, GetPixelFormat,
  AddAttachedSurface (depth buffer), QueryInterface for version 4. Version 4:
  Lock/Unlock, BltFast, QueryInterface for IDirect3DTexture2 and the gamma
  control.
- Direct3D 1/2: EnumDevices. Direct3D 3: CreateDevice (on the back buffer, HAL
  device), CreateViewport.
- Device 3: GetCaps, EnumTextureFormats, BeginScene/EndScene, SetRenderState,
  SetTexture, SetTextureStageState (stage 0; stages 1-2 with bump mapping),
  DrawIndexedPrimitive: triangle lists only, flags 0x1C, vertex format 0x144
  (XYZRHW, diffuse, 1 texture coordinate: 28 bytes) or 0x344 (3 coordinates, 44
  bytes), z between 0 and 1.
- Everything is 32 bits: display modes, surfaces, and the texture formats
  offered (XRGB and ARGB 8888).
- Gamma ramps are ignored. Viewport SetViewport2 does nothing; the depth buffer
  is cleared at the first BeginScene after each Flip.
- The device test 0x557820 needs the HAL description's triangle texture caps
  bit 0 (perspective) and filter caps bit 1 (linear), plus three fields of the
  device's 3D info (+0x182/+0x186/+0x18A) set. [verified] What sets those three
  is not known (likely the texture format list). [unverified]

## The layer
- Every surface lives in memory, so locks and blits work as the game expects.
  The 3D render target is also the backend's "frame"; a flag says which copy
  is newer, and the other is brought up to date only when needed (a lock or
  2D blit reads the frame back; a draw after 2D work uploads it).
- The primary surface shows a surface without copying it (after Flip, or a
  whole-frame Blt onto it); the copy is taken only if the game then locks or
  blits onto the primary. Drawing onto the primary shows it at once.
- Triangle culling is done on the CPU (the vertices are already in screen
  space), so no backend culls and winding never depends on the API.
- The texture stages run in one shader (ShaderSources.h): D3DTOP operations on
  D3DTA arguments for up to three stages, then the alpha test. Direct3D 5 render
  states (TEXTUREMAPBLEND, TEXTUREHANDLE and so on) are turned into stage 0
  states as Direct3D 6 does.
- Display modes reported: 640x480 up to 1600x1200 and the desktop size, all 32
  bits; SetDisplayMode accepts any size (Widescreen adds its size as with
  patch.dll). The window is left as the game made it; the picture is scaled
  into it keeping its shape (videos stretch, as with patch.dll).
- The game calls SetCooperativeLevel with more than one window: its mode list
  (0x5B4E20) makes a hidden "ModeList" window, uses it and destroys it. The
  layer draws into the latest window and starts the backend again when it
  changes. [verified in the code; the black screen it explains is unverified]
- All calls take one lock: the game plays videos from a thread of its own.
  The lock records its owner; a watchdog thread logs where the threads are
  when the lock is held over 5 s or nothing is shown for 10 s in front.
- Flip: when both copies of the 3D frame match, the screen and the back
  buffer swap their memory, so the screen keeps the frame just shown (as a
  real flip). The lazy copy (mirror) is used otherwise.
- The game's window is taken out of always-on-top (a hung game covered
  everything).
- The game's window: the layer subclasses it. It drops WM_ERASEBKGND and
  WM_PAINT and removes the class's black brush: Windows painting that black
  covered what Vulkan showed (tested: black until this, then the picture).
  It minimizes the window when the game loses focus and shows nothing while
  the game is in the background (as patch.dll does); without that, Vulkan
  waited forever for a window image and the game froze (tested).
- DirectX 11 and 12 (flip and blit swap chains alike) showed nothing while
  DDrawCompat's hooks were in, with every call succeeding; with DDrawCompat
  kept out all three renderers show the game (tested). DirectX 11 is back to
  flip first, blit only before Windows 10.
- DirectX 12 and Vulkan send each frame's uploads (textures, the CPU copy
  of the frame, vertices) through a buffer per frame, 32 MB to start. When it
  is full, the work so far is sent and waited for in the middle of the frame.
  A 4K frame alone is 33 MB, and busy scenes upload many textures, so with
  DirectX 12 this happened in busy moments: fps drops for a few seconds,
  never while idle (tested: DirectX 11, which never waits there, did not
  stutter). DirectX 12's buffer now doubles when it fills, up to 128 MB per
  frame (the game is 32-bit), and the log says when it grows, when it still
  waits mid-frame, and when a new kind of draw takes 20 ms or more to make
  its pipeline. Vulkan is unchanged.
- `frame_rate: vsync` makes presents wait for the vertical blank; otherwise
  FrameRate paces the game and presents do not wait.

## Videos (the game's .tgq player) [verified in the export]
- 0x53BCD0 plays a video. Its settings block is at 0x73EDC8 (flags at +4,
  DirectDraw at +0xC, DirectDraw 2 at +0x10, the screen and back buffer as
  IDirectDrawSurface2 at +0x14/+0x18).
- 0x5AA0B0 picks how frames are shown from DirectDraw 2's GetCaps: blit FourCC
  + stretch (caps 0x100 and 0x200) gives 4, overlay FourCC + stretch gives 2,
  otherwise 1. With 1 and the flags the game uses, each frame is decoded
  straight into the locked back buffer (0x5AA670) and the screen is flipped
  (0x5A9050), on the player's own thread.
- 0x5AABF0 places the film on the screen: shown size = the film's size from
  its header (+0x64 width, +0x60 height), doubled across with flag 0x40 and
  down with 0x30; centered across / down with flags 4 / 8; +0x68 / +0x6C added
  with flags 1 / 2; +0x70 / +0x74 replace the size with 0x80 / 0x100. The
  game plays with flags 0xB05064C (| 0x800000): width doubled, height not,
  centered, so the film is a band of the 640x480 screen. [verified in the
  export]
- So with our DirectDraw the film covered only part of the stretched screen
  (tested: Bullfrog logo and intro not full screen). While a video plays,
  Widescreen gives the renderer the film's area worked out as above, and only
  that area is shown: over the whole window with fullscreen_videos: stretch,
  in its shape with bars.
- The width doubling (flag 0x40) is done by writing each film pixel as 4
  bytes, two 16-bit pixels; on our 32-bit screen that is one pixel, so the
  film covers only its own width (320 for the intro and Bullfrog logo,
  tested: they showed in the left half). The renderer shows that width in
  the doubled (4:3) shape. [unverified: in game]
- 0x53C2E0 handles the game's activate events while a video plays: on each one
  0x5A8FF0 toggles the player between playing (3) and paused (4), stopping or
  starting its sound buffer. It is a toggle, so the events must alternate.
  They come from 0x558C70 (WM_ACTIVATE, WM_ACTIVATEAPP and WM_NCACTIVATE: event 0
  for focus coming, 1 for focus lost), three each way per switch but not always,
  so a video could stay paused. GameFixes now plays or pauses it as the event
  says (see game-fixes.md). [verified in the export]
- patch.dll minimizes the game's window when it loses focus, and sends the
  window WM_ACTIVATE when the first DirectDraw 2 surface is made. [reference]

## Switching
- Among DirectX 11, DirectX 12 and Vulkan, at once: the layer reads
  the frame back into memory, drops the old backend, starts the new one on the
  same window and gives it the frame; textures are uploaded again as they are
  used. If the new one cannot start, the old one comes back.
- If the chosen API cannot run (tried on a hidden window at startup), the others
  are tried there in turn (DirectX 11, Vulkan, DirectX 12). If it fails later on
  the game's window, they are tried again in that order. With none, the log has an
  error and the game shows nothing: there is no fall back to patch.dll's Direct3D.
- Vulkan needs its SPIR-V: RendererCore/Source/VulkanShaders.h, written by
  RendererCore/Shaders/compile_vulkan_shaders.bat (Vulkan SDK). Until then Vulkan
  reports that its shaders are missing. The anti-aliasing shaders come from the
  same script; a VulkanShaders.h without them (placeholders whose first word is
  0) runs Vulkan without anti-aliasing and says so in the log.

## Borderless window (window_mode) [tested in game 2026-12-23, 3840x2160, switching away and back]
- With `window_mode: borderless` the layer restyles the game's
  `_BullfrogLibScreen` window to a plain popup (no caption, frame or topmost
  flag) over the whole monitor it is on, and puts it back there after the game
  or Windows moves it (WM_WINDOWPOSCHANGED, WM_DISPLAYCHANGE, activation).
- It is not minimized when focus goes elsewhere; the layer already shows
  nothing while the game is inactive. `fullscreen` keeps the old behavior
  (minimized on focus loss, as patch.dll does).

## Windowed (window_mode: windowed) [written; not built or tested]
[reference: Flame control_windowed_mode, remember_window_location_and_size]
- [verified in the export] The game never moves or sizes its window itself:
  0x5B4260 makes the `_BullfrogLibScreen` popup the size of the screen, and
  later it only sets it on top or not (SetWindowPos with SWP_NOMOVE |
  SWP_NOSIZE). So once our layer gives it a frame (WS_OVERLAPPEDWINDOW, not on
  top), every later move or resize is the player's.
- It opens at `window_place` (x,y,width,height of the outer rectangle) or, for
  auto or a place on no monitor, 5/6 of the monitor's work area, centered. A
  drag's end (WM_EXITSIZEMOVE) and any other change outside a drag (a snap, a
  restore) are written back to `window_place`; a maximized or minimized window
  is not.
- The picture already scales to any client size (keeping its shape), and the
  mouse is mapped the same way, so nothing else in the layer changes. Like
  borderless, it is not minimized on focus loss.
- Edge scrolling is off (as Flame does when windowed): the four jumps in the
  interface's key tick (0x406E71 jge, 0x406E83 jle, 0x406E97 jge, 0x406EAD
  jle, after the x < 5, x > width - 5, y < 5, y > height - 5 tests) become
  jmp. In a window the pointer reaches the edge whenever it leaves for the
  frame.
- windows_mouse lets the pointer go instead of holding it to the window, so the
  frame can be reached.

## Windows' pointer and the window coming to the front [tested in game]
[reference: Flame hide_mouse_cursor_in_window, bring_to_foreground]
- The game's window class has no pointer of its own and the game draws its
  own, so over the game Windows kept whatever shape it last had (a resize arrow
  from the frame). When the game's own window procedure leaves WM_SETCURSOR
  unanswered over the client area with the game in front, ours sets none. The
  editor's own arrow (LevelEditor) answers it first and is left alone.
- Windowed, the pointer was gone over the frame too, so the window could not be
  sized [user]: the game calls ShowCursor(FALSE) whenever it comes to the front
  (0x5BC280) [verified in the assembly]. Over the frame the show count is now
  raised to just shown; over the game the pointer has no shape. [tested in game]
- When our layer first takes the window it is brought to the front, as it
  could open behind the launcher. [tested in game]

## Wireframe (wireframe_key) [written; not built or tested]
[reference: Flame show_wireframe]
- off by default; f1 to f12 switches the 3D draws (MakeState's, not the 2D
  copies) between filled and wireframe. Each backend: DirectX 11 a second
  rasterizer state, DirectX 12 and Vulkan pipelines keyed with it (Vulkan
  turns on fillModeNonSolid, feature 13, when the card has it). Flame's third
  mode, points, has no DirectX 11 or 12 counterpart and is left out.

## DPI awareness [tested in game 2026-12-23: a 3840x2160 window]
- The game is not DPI-aware. On a 4K desktop at 300% scaling Windows reported
  its window and monitor as 1280x720, so the 3840x2160 frame went into a
  1280x720 swap chain and Windows stretched that up (seen in our logs) [verified].
- Renderer::Install now makes the process per-monitor DPI-aware (v2, falling
  back to the older calls) before the test window and the game's window are
  made, so window and monitor sizes are real pixels. If something already set
  the awareness (Windows' compatibility settings), it is left alone and logged.
  The borderless window is placed again on WM_DPICHANGED.

## Anti-aliasing (anti_aliasing) [verified on Vulkan, SMAA x4; others not yet tested]
- Set on the backend before Init (Backend::SetAntiAliasing); the hidden test
  window never gets any. Each backend logs what it uses, and turns the setting
  down or off when the card or the shaders cannot do it.
- MSAA x2/x4/x8: the draws go into a multisampled color and depth (all three
  APIs check the sample count for BGRA8 and the depth format and halve it until
  it is supported). The single-sample frame then only holds the frame resolved:
  it is resolved before Present and ReadFrame, only when draws happened since.
  UploadFrame fills the single-sample frame and draws it pixel for pixel into
  every sample (a copy shader, as a multisampled image cannot be copied into).
  Alpha-tested edges are not smoothed (no alpha to coverage).
- FXAA and SMAA run at Present on PresentSource::Frame only, from the frame into
  a picture of the frame's size, which is then shown instead. ReadFrame (what
  the game reads back, screenshots) is never smoothed. The game's 2D panels and
  text are in the same picture, so they are softened too: by ui_anti_aliasing
  percent (default 80) [written 2026-12-21; not built or tested].
  - [user, 2026-12-21] The world-only smoothing (the unmerged branch's
    SmoothFrame, 2026-12-14) is not used: the player wants the panels smoothed,
    only less.
  - At the end of a scene that drew the world (EndScene, after ambient occlusion
    and bloom), the layer asks the backend to keep a copy of the frame
    (KeepWorld: CopyResource, or a same-size blit in Vulkan). At Present a last
    pass after FXAA or SMAA (UiMixHlsl, Shaders/ui_mix.frag) compares the frame
    with that copy: a pixel that changed since, or is next to one that did, was
    drawn over the world (a panel, text, a menu) and gets the sharp frame mixed
    with the smoothed one by the percentage; the rest gets all of the smoothing.
    Pixels go through memory and back unchanged (8 bits a channel), so a world
    read back and uploaded again still matches.
  - The copy is never thrown away between frames: a stale one simply differs
    everywhere, so that frame is treated as all 2D (the menus' screens, which
    draw no world, are). It goes when the frame changes size.
  - 100 skips the pass (as before); MSAA never smooths the panels. With the
    renderer process the copy and the amount are commands (protocol 9). Vulkan
    needs ui_mix.frag built (compile_vulkan_shaders.bat); without it the panels
    are smoothed fully and the log says so.
  - FXAA is our own shader (ShaderSources.h, Runtime/Shaders/fxaa.frag): finds
    the edge direction from brightness, walks along it to both ends and reads
    across it by the distance to the nearer end. x2/x4/x8 change the contrast
    thresholds, the extra softening of lone pixels and the walk length (4, 8, 12
    steps).
  - "smaa" is our own morphological anti-aliasing (SmaaHlsl in ShaderSources.h,
    Runtime/Shaders/smaa.frag), three passes drawn with PostVertex/post.vert
    that read whole pixels (Load/texelFetch; no lookup textures):
    1. Edges (R8G8): luma difference to the left and top neighbor above a
       threshold, dropped where it is less than half the strongest difference
       around it.
    2. Weights (RGBA8): each edge is followed both ways (up to 8/16/32 pixels)
       to its ends. An edge crossing an end on one side means the outline steps
       that way: it is taken to run from half a pixel to that side at the end to
       the middle of the edge. The share of the pixel's column (row) the outline
       cuts off is worked out exactly (straight lines, so no area table).
       x/y = this pixel takes from the one above / the one above takes from this
       one; z/w = the same for the left neighbor.
    3. Blend: each pixel mixes in its four neighbors by those amounts (scaled
       down when they add up to more than 1).
    x2/x4/x8 change the threshold (0.15, 0.1, 0.05) and search length; they come
    in the post constants (params), so each pass is one shader for all presets.
    [unverified: not yet seen in game]
- Not done: MSAA + SMAA together, diagonal edges in SMAA (only horizontal and
  vertical outlines are followed).

## CRT effect (crt_effect, default off) [written 2026-12-14; not built or tested]
- An old tube screen's look over the whole picture: the last pass before it is shown, after the anti-aliasing (over
  what FXAA or SMAA made, or the frame as it is), so it covers everything the game drew, its panels and text included.
  Over the screen pictures too (PresentSource::Screen: videos, loading screens). [tested] The game shows those between
  frames at times (every other picture as the menus start and as a level loads, seen in the log's "now showing" lines);
  with the effect on the frame only, those flashed without it.
- One pass at the size the picture is shown at in the window (its own picture, made again when that size changes),
  reading the frame's picture, which is then shown in its place 1:1. [tested] At the frame's size the menus (854x480,
  scaled up to a 4K window) had scanlines and grille columns several screen pixels wide; now the grille's columns are
  the screen's pixels, and the lines at least 3 screen pixels apart (MakeCrtConstants). Set up through
  Backend::SetCrtEffect (set before Init; MakeCrtConstants and CrtHlsl in Backend.h, the HLSL in ShaderSources.h,
  Vulkan's RendererCore/Shaders/crt.frag, kept in step). DirectX 11 and 12 compile the HLSL at start; Vulkan needs
  crt.frag built into VulkanShaders.h (compile_vulkan_shaders.bat). Until then VulkanShaders.h has an empty
  CrtFragment, which the backend sees is not built: it logs that and shows the frame without the effect.
- What it does: the picture bulges a little (params.y, crt_curvature / 1000: 0.04 by default; black outside the bent
  edges); each point is blended with its neighbors to the side (the beam's spread); dark lines between scanlines, one
  every two rows of the frame (240 on the 480-line menus, 540 at 1080 lines, at most 540; params.x), lined up so
  alternate rows are lit and dark (params.w, crt_scanlines percent, 35 by default, how dark); each column of the frame is
  one of an aperture grille's red, green and blue, the other two dimmed by params.z (crt_grille percent, 15); brightened
  by about what those take away; the edges and corners darken.
- config.yml: crt_effect (on, off), crt_scanlines, crt_grille, crt_curvature (0 to 100 each). Backend::SetCrtEffect takes
  them as CrtSettings; the renderer process gets them in InitData.
- The number of lines still follows the frame: the menus (480 lines) get 240 lines across the screen, as a
  television's, and the game at 1080 or more lines 540.
- The renderer process gets the setting in its start message (InitData::crtEffect).
- DirectX 12: its picture has render target 7 and texture view 5 of the fixed ones (TargetCount 8, FixedViews 6), and
  the post passes' root signature (MakePostSignature, now shared). Vulkan: its own pass (left ready to copy from), with
  the post passes' samplers and layouts (MakePostLayout, now also made without anti-aliasing).
- Vulkan: the anti-aliasing's picture (aaOutput) must be made with the sampled usage, as the CRT pass reads it.
  [tested] Without it (SMAA x4, renderer process) the screen stayed black after the videos, with no error logged. Made
  sampled since; not yet retested.

## Ambient occlusion (ambient_occlusion, default off) [written 2026-12-17; tested 2026-12-18: on in every frame of the main menu and a level at 3840x2160 after the robust fit, and it looks right [user]]
- Corners, creases and the ground under things darkened where light hardly reaches, worked out from the depth buffer
  alone (GTAO, ground truth ambient occlusion), so it works without ray_tracing and costs far less than its traced
  ambient occlusion (ray-tracing.md); while that one is on, this one is not laid over the world (logged once).
- When: at the game's EndScene, after the ray tracer's light and before bloom, for a scene that drew the world (as
  bloom); the frame is multiplied by the result (blend zero, source color), so the 2D panels and text drawn after it are
  never darkened.
- The distance: the depth buffer holds the game's z, not the distance. Each frame the layer keeps up to 1024 of the
  world's solid triangles (2 a draw, so up to 512 draws) with each corner's z and 1/w, and fits 1/w = a z + b or
  w = a z + b. [verified, 2026-12-18, main menu] 1/w = -4.32 z + 4.43, exact (0.00%).
  [verified, 2026-12-18, a level at 3840x2160] One line through every corner was off by 28% to 148% in every frame
  (debug counts every 10 s), so no frame got it: some solid draws use a depth rule of their own ([unverified]: the
  keeper's hand and what it holds, drawn with a near range of their own). The fit is now robust: lines through 64 pairs
  of corners, the one most corners follow within 1.5%, fitted again on those; used when at least 60% follow it and
  they are within 2% (else the frame is shown without it, logged once). The corners left out are logged once (their
  z and distance), to tell what they are. Their pixels may be shaded wrongly.
  [verified, 2026-12-18, a level at 3840x2160] With it, every frame had it (600 of 600 each 10 s): 1/w = -4.38 z + 4.44,
  0.00% off over the corners that follow it. Left out once: 8 of 117 corners at z 0.977 to 0.979, distance 4.6 to 4.7,
  the farthest things drawn (not the hand, as guessed).
  [log, 2026-12-19, another level] Up to a third of frames went without it: only 55 to 59% of corners on one line. Now
  40% is enough, and a frame whose own corners settle no rule uses the last good one at the same screen size (the rule
  is the camera's projection); the 10 s counts say how many frames did. [verified, 2026-12-19: every drawn frame had
  it, 0 without, and the last good rule was never needed; it looked right] A
  point's place in the camera's space is then ((pixel - middle) * w / focal, w), the engine's own projection (as the
  ray tracer reads it; WidescreenCamera's focal length and the frame's middle without it). The same triangles' longest
  sides give the scene's typical edge (their median, about a tile), the unit of the radius.
- The passes (Backend::MakeScreenAo; AoSettings in Backend.h; AoHlsl.h for DirectX 11 and 12, RendererCore/Shaders/ao.comp
  for Vulkan, kept in step), at half the frame's size: 1. for each pixel, its point and its normal (from the nearer
  neighbour each way, so an edge does not bend it); 2, 3 or 4 slices through the view (low, medium, high), each searched
  4, 6 or 8 steps both ways out to the radius on screen (at most 15% of the frame's height), denser near; the highest
  horizon each way, faded out toward the radius, and the cosine-weighted share of the half circle above the surface it
  leaves open (GTAO's formula); a fixed pattern per pixel turns the slices (nothing crawls). 2. A 5x5 blur that only
  mixes pixels at nearly the same distance (2%), then strength: 1 - strength * (1 - open), gray into the texture.
- Reading the depth: DirectX 11 makes the depth typeless (R32) with a depth view (D32) and a shader view (R32, multisampled
  with MSAA; a card that will not gets plain depth and no such occlusion); DirectX 12 the same, its shader view made in
  the frame's descriptors each time and the depth lent to the passes as a non-pixel shader resource; Vulkan makes the
  depth sampled too when the card can (checked for its format and samples), read through a view of its depth alone in
  the depth read-only layout. With MSAA the shaders read the first sample (AO_MULTISAMPLED; ao.comp built twice).
  Vulkan needs compile_vulkan_shaders.bat run again (placeholders until then, logged). With the renderer process: a
  command (MakeScreenAo, protocol 8), CanScreenAo in Init's reply; a pass it cannot make there leaves the texture white.
- config.yml: ambient_occlusion (off, low, medium, high), ambient_occlusion_strength (70), ambient_occlusion_radius (50:
  0 is a quarter of the typical edge, 100 two).
- Log: "screen-space ambient occlusion is ready" from the backend, then (debug) the first time it is laid over the
  world: sizes, the depth's fit and error, the projection, the typical edge and radius.

## Bloom (bloom, default off) [draws in game on Vulkan, 2026-12-23; DirectX 11 and 12 not tested]
- A soft glow around the bright parts of the 3D world (torches, lava, lit spells). Only the world: it is made and laid
  over the frame at the game's EndScene (after the ray tracer's light, when that is on), before the game draws its 2D
  panels and text, so those never glow. A scene glows only if it drew the world (a depth tested and written draw that is
  not blended); the menus' 2D screens have none.
- The backend (Backend::MakeBloom; BloomSettings in Backend.h) makes the glow at a quarter of the frame's size each way
  with three compute passes: the bright parts (each result pixel the average of the 4x4 frame pixels under it, from four
  linear reads; kept by how far its brightest channel is over the threshold, with a soft knee of 0.15), a Gaussian blur
  across and one down (up to 16 result pixels each way), the last scaled by the strength into the texture. The layer
  then draws that texture over the whole frame with linear sampling and screen blending (source one, destination one
  minus source color: glow + frame * (1 - glow)), which brightens without going past white.
- DirectX 11 and 12: BloomHlsl.h (cs_5_0, compiled when it is first used), the last pass writing straight into the
  texture, turned into an RGBA picture as the ray tracer's results are; DirectX 12 has its own root signature (b0; t0 the
  frame, u0-u2; s0 linear clamped) and the three passes' settings in the frame's upload buffer. Vulkan: one pipeline
  from RendererCore/Shaders/bloom.comp run three times (the pass in the push constants), into a buffer copied into the
  texture; until compile_vulkan_shaders.bat is run again VulkanShaders.h has a placeholder, and the log says bloom
  cannot be made there. With the renderer process: a command (MakeBloom, protocol 7), CanBloom in Init's reply.
- config.yml: bloom (on, off), bloom_strength (50), bloom_threshold (65: the brightest channel's share of white where
  the glow starts), bloom_size (50: the blur's sigma from 1 to 6.4 result pixels), 0 to 100 each.
- Log: "bloom is ready" from the backend, then (debug) the first time it is laid over the world, with its sizes.
- Not done: true HDR (the frame is 8 bits a channel, so the glow comes from what is near white, not from light
  brighter than white), and a glow made from several sizes.

## Bump mapping of water and lava (bump_mapping) [verified in the export; crash found in game, fixed, retest]
- The game has its own environment bump mapping for water and lava, off unless its setting (video settings 0x759A78 +
  0x98, "BumpMappingConfig"; 1 du/dv, 2 du/dv with luminance; the -ENABLEBUMPMAPPING and -ENABLEBUMPLUMINANCE switches
  set it) is on. [reference: Flame offers it as an option]
- With the setting on, the engine loads BumpWater, BumpWaterBumpMap, BumpWaterEnvMap, BumpLava, BumpLavaBumpMap and
  BumpLavaEnvMap (0x59856B), and starts with engine flag 0x10 (du/dv) or 0x20 (luminance) (0x59D951). It then only
  uses bump mapping if the device offers a 16-bit texture format with DDPF_BUMPDUDV (flag 0x10) or DDPF_BUMPLUMINANCE
  (0x20), keeping the last one offered [reference: Flame; our export's enumeration callback agrees].
- Drawing (0x5895xx, render flag 0x8000 du/dv, 0x10000 luminance): stage 0 texture * diffuse (color and alpha);
  stage 1 BUMPENVMAP (0x16) or BUMPENVMAPLUMINANCE (0x17) on its texture and the current color, alpha off, matrix
  1, 0, 0, 1 (BUMPENVMAT00..11, states 7-10), luminance scale 1 and offset 0 (states 0x16, 0x17); stage 2 its
  texture added to the current color (ADD), alpha off. The vertex format is 0x344 (3 texture coordinates).
- Our layer (bump_mapping: all, water, lava or off, all by default; bump_luminance: on or off, off by default; the
  old words on and luminance become all, luminance also turning bump_luminance on):
  - Renderer.cpp turns the two reads of the game's setting (mov eax, [0x759B10]) into mov eax, mode, so the game's
    saved setting is not changed.
  - [verified in the export] Water tiles (0x5A2570) and lava tiles (0x5A2BE0) each test engine flag 0x10 and jump past
    their bump values when it is off (short jz at 0x5A2B0D and 0x5A2E54). For water only or lava only, the other's jz
    is made a jmp, so it is drawn as with bump off (plain texture and its own opacity). The Temple's pool counts as
    water: its redirect (below) is only installed when water is bumped. [unverified in game]
  - The device reports D3DTEXOPCAPS_BUMPENVMAP and BUMPENVMAPLUMINANCE and offers L6V5U5 then V8U8 after the 32-bit
    formats (so du/dv mode keeps V8U8). A surface made with a bump format keeps 16-bit texels (pitch width * 2) in
    its memory; copies between bump surfaces are 16-bit (no keys); it is sent to the card as 32-bit texels: du + 128
    in red, dv + 128 in green, luminance in blue (L6V5U5's 5-bit du/dv times 8, its 6-bit luminance to 0-255).
  - The shaders (HLSL in ShaderSources.h, GLSL in Shaders/draw.frag) treat a bump stage as: color and alpha unchanged;
    offset = (du * M00 + dv * M10, du * M01 + dv * M11) added to the next stage's texture coordinates, and for the
    luminance kind the next stage's texel color times clamp(L * scale + offset). The matrix and luminance values are
    two rows added at the end of the draw constants (208 bytes).
  - [verified in the export and in game] The game's bump-map maker (0x591820) turns a height texture into 16-bit
    du/dv texels in a buffer of width * height * 2 bytes (0x590580), then writes one row past its end (and reads one
    row past the height texture). With Widescreen's engine heap (a Windows heap) that broke the heap and every later
    allocation failed ("Out of memory allocating 8192 bytes"), about 20 s after the menu. Widescreen.cpp now asks for
    one more row at that allocation (0x5905D8, row size in EDI), for every texture buffer made there.
  - [verified in the export] Which liquids get bump: terrain is drawn per tile (0x43CC30). Water terrain (flag 0x80 at
    terrain + 0x17B) goes through engine method + 0xF8 (0x5A2570), lava (0x100) through + 0xFC (0x5A2BE0), and a room's
    own liquid through + 0x100 (0x5A2F10; textures in the room's type record, filled with "Water" for room type 13,
    the Temple, at 0x4EB151). All make a liquid surface with 0x5873A0. Water uses the engine's BumpWater, bump and
    environment maps (engine + 0x72, + 0x76, + 0x7A), flag 0x8000 and full opacity when the engine's bump flag (0x10 in
    0x764BB8) is on and video setting + 0x68 is 0; lava adds 0x8000 with its own maps (+ 0x82, + 0x86). The room liquid
    never did, so the Temple's pool stayed flat. Renderer.cpp now redirects its surface call (0x5A31E0, engine in EBP)
    to give it the water tiles' bump values under the same conditions. [unverified] That only the Temple has a room
    liquid in the stock game (rooms with bit 1 at room data + 0x261).
  - bump_temple (on or off, on by default): with off, that redirect is not installed, so the Temple's pool stays flat
    (the game's own look) while water tiles are bumped. Only matters when water is bumped (all or water).
  - Vulkan needs VulkanShaders.h made again from the GLSL (compile_vulkan_shaders.bat); until then its shader passes
    the bump stage through without moving anything.

## Model detail (model_detail) [verified in the export; not tested in game]
- The game's models are progressive meshes. Its video settings (0x759A78) hold "PMesh Reduction Level" at + 0xA4
  (0x759B1C; 0 when not saved). The engine start reads it once ("mov eax, [0x759B1C]" at 0x59864C) and keeps it at
  0x760AB0 (0x5747C0); in play mode 5 it is given 16 instead.
- Each mesh's detail is worked out where it is set up to be drawn (0x580FC5 and 0x584A05, the same code):
  v = (460 / focal * depth - t) / (10 - t) - level / 16, t = 1 + 6 * min(radius, 0.5), kept to 0..1 and times 12
  (mesh + 0x70 or + 0x7C). It grows with depth and shrinks with size, and a mesh with flag 0x4000 skips the sum and
  gets 0, so 0 is the whole mesh and 12 the fewest triangles. A level of 16 or more makes every v 0.
- model_detail: full patches that one read into "mov eax, 16", so every model is whole at any distance, as the game
  does itself in play mode 5. The saved setting is not changed. game keeps the game's own way (ModelDetail.cpp).
- model_detail: auto (the default, 2026-11-30) [tested 2026-12-01: it switches as the view zooms]: the engine's level at 0x760AB0 (32 bit,
  written once at engine start at 0x5747C4, read for every model as it is set up, 0x58100E and 0x584A4E [verified]) is
  set each Direct3D scene from the view's zoom: 16 (every model whole) up close, the game's saved level once a tile at
  the middle of the view is under 75 pixels wide (at 1080 lines), back to 16 only above 85. (With one line at 80, a
  zoom held near it flipped the level many times a second, seen in the first test.) The game's own level keeps near models whole and thins
  out the far ones, so a zoomed-out view of a full dungeon draws far fewer triangles (and model smoothing has fewer to
  round).
- The view's zoom (DirectDrawLayer, each BeginScene): from the engine's camera (as the ray tracer reads it) the ray
  through the view's middle meets the floor (height 1, world z -1) at distance t; a tile there is focal / t pixels wide,
  scaled to 1080 lines. Logged once (debug); model_detail logs each switch (debug).
- The other video settings, for the record: View Distance (+ 0x50, default 12) is only written (0x566320) and never
  read in this build, so it changes nothing. Shadow Level (+ 0x54, 0 to 3, the in-game slider, default 3) goes to
  0x764BDC; the engine only tests it below 3. High Res Textures (+ 0x78, default on) and Texture Reduction Level
  (+ 0x7C, 0 to 2, default 0) already default to the best.

## Texture filtering (texture_filtering) [written; not built or tested]
- The game makes no mip levels, so far textures shimmer and slanted floors blur or alias. With texture_filtering
  trilinear or anisotropic x2/x4/x8/x16 (x16 by default):
  - The layer gives each of the game's textures (texture surfaces, not bump maps) every mip level down to 1x1
    (MipLevelCount), made on the CPU with our own 2x2 box filter (HalveMip) each time the texture is uploaded.
    Colors are weighted by alpha so see-through texels do not bleed in. A texture whose alpha is only 0 or 255
    (cut-outs for the alpha test) keeps it so: a texel is opaque when at least half of what it covers is, so
    cut-outs do not thin out far away.
  - Backend::CreateTexture takes a level count and UpdateTexture a level (DirectX 11 UpdateSubresource of that
    subresource; DirectX 12 CopyTextureRegion into that subresource; Vulkan a copy into that level, barriers over
    every level). Other textures (the frame's copies, blit pictures, the ray tracer's) keep one level.
  - Samplers: linear ones are anisotropic at the chosen level (DirectX FILTER_ANISOTROPIC, Vulkan anisotropyEnable
    with samplerAnisotropy turned on for the device when it has it; a device with it allows at least 16). Vulkan's
    samplers now use mip levels (mipmap mode as the filter, maxLod VK_LOD_CLAMP_NONE; before, maxLod was 0).
    DirectX samplers already had MIP_LINEAR / MIP_POINT and no level limit.
  - off: one level and no anisotropy, as before.
- Watch for: textures that are pages of several pictures could bleed into each other at the smallest levels; text or
  panels drawn smaller than their texture now look smoother (they were sampled from the full picture before).

## Texture upscaling (texture_upscale) [first version written; the 2026-12-16 changes not built or tested; the piece cache tested 2026-12-17]
- The 3D world's textures made larger, from the game's own pictures as they reach the layer, by our own filter
  (RendererCore: Include/TextureUpscale.h, Source/TextureUpscale.cpp): nothing is redrawn or invented, and no
  third-party code or trained model is used. Off leaves every texture as the game gives it.
- Sizes ([user, 2026-12-18], replacing the 2026-12-16 rule of at least 64 and at most 512 a side): x2, x4 (the
  default) and x8 make every texture exactly that many times as large, an 8x8 one 16x16, 32x32 or 64x64; no factor is
  raised or lowered for a texture's size. Only a texture with a side under 8, or one whose result would pass 4096 a
  side, is left as it is. The game's are mostly 16 to 128 a side, so x8 makes its 128x128 pages 1024x1024 (4 MB each
  with no mip levels): heavy on graphics memory in the game's 32-bit process, best with renderer_process.
- Which: a texture the first time a depth-tested draw (the world) uses it; menus, panels, text and the 2D surfaces are
  never touched. Bump maps (water, lava) are left alone. A texture the game changes more than twice after it was
  upscaled (one it draws on or animates by rewriting) is left as it is from then on.
- When: the picture is copied and handed to a worker thread (below the game's priority); the game's own picture is drawn
  until the sharper one is ready, then it takes its place with its mip levels made from it. Finished pictures are kept
  in memory by a key of their texels, how they are sampled, the factor and the filter's version (up to about 256 MB,
  oldest dropped first), so a texture made again (a new level, another renderer) gets its copy at once. The game's
  texture coordinates are 0 to 1, so a larger texture is drawn in the same place.
- Pages [verified, 2026-12-17, the cache's pictures]: the game packs many small textures (sprites, cut-outs, pieces of
  wall) into shared 128x128 pictures in squares of 16, 32 and 64, packed differently each game, so a whole picture rarely
  came back the same (a game's second run read 137 of 400 from the first cache). A picture whose sides are multiples of
  16 (and at least 32) is therefore made in 16x16 pieces: each is upscaled with 6 texels of what is around it (fetched
  as the picture is sampled, wrapped or clamped; the filter reaches about that far, so a large texture has no seams),
  then cut to its own place. A piece is kept under a key of its own 16x16 texels, the factor and the filter's version,
  so the same small texture finds its piece wherever it is packed. Its edge texels were made beside whatever was next
  to it the first time; the range clamp keeps any difference to the outermost half texel. A piece of one texel
  throughout (empty space, a flat color) is filled in, not kept. Other pictures are made whole, under their own key.
- Kept on disk: every piece made goes into the pack file of its factor ([user, 2026-12-18]: one a factor, so changing
  the setting loses nothing), KeeperForge2\cache\textures\pieces_x2.kfp, pieces_x4.kfp or pieces_x8.kfp, that only grows:
  a header ("KFP2" and the filter version), then records of a marker ("KFPR"), key, width, height, length and the
  CRC-32 of the bytes that follow, then the piece compressed (its BGRA as four planes, each byte the difference from
  the one before it in its row, deflated with Windows' compression API, MSZIP: the same as a PNG's, lossless). Each
  record is added with one write in append mode, so the game's side and the renderer process can share the file. Its
  index is read at the first use and read on whenever a key is missing and the file has grown (the other process adds
  to it too); a later record of the same key wins. A piece whose bytes do not match their CRC when read is made again.
  Pieces made or read in a game are also kept in memory (64 MB). [2026-12-17] The "KFP1" form (no marker, no CRC) is
  started again once. [user, 2026-12-17] The first forms, one file a picture (raw .kfu, then .png: 3,178 files after
  three short games, 8 times smaller as PNG), are not read; delete them. [2026-12-18] The one pack of before, pieces.kfp,
  held x4's pieces (the pages are 128x128, made x4 under the old rule too): at the start it is renamed pieces_x4.kfp, or
  removed when that file is there already. The start's repair and the main menu's check go through each factor's pack.
- Repair at the start (RepairUpscaleCache, the game's Renderer::Install, before anything has the file open): every
  record's header is read; what is damaged (a record cut short when the game closed while writing, or garbage) is
  skipped to the next marker, and the file is written again without it and without records of pieces made again
  (when those take a tenth of it). The log says what it did.
- The filter: the picture is doubled once (x2), twice (x4) or three times (x8). The edges are found once, on the picture
  as it came: the brightness slopes around each texel, smoothed over 5 by 5 (1-4-6-4-1), say which way an edge runs and
  how clearly; only a clear one (the slopes leaning one way by at least 0.45, fully from 0.85) steers the kernel, so
  grain and noise, whose slopes run every way, are smoothed plainly. [user, 2026-12-17] Before, every doubling found
  edges again in what the one before made and followed every slight leaning: grainy stone turned to worm-like streaks
  at x4. Each doubling: each new texel mixes the 4 by 4 texels around its place with a kernel stretched along the edge
  and narrowed across it (round where the picture is flat), color weighted by alpha (see-through texels give no color),
  kept between the darkest and lightest of its 2 by 2 nearest texels (no halos). Then two rounds of back-projection: the
  doubled picture shrunk again (each 2 by 2 averaged by alpha) is compared with the picture it came from, the difference
  is spread back over it (bilinear) and added, and each texel is kept in its range again; so the larger picture gives
  back the original when shrunk, keeping fine detail the kernel alone softens. Last, a light sharpening (0.25), kept
  within its 3 by 3 neighbourhood. Alpha that is only on or off stays so (cut-outs stay crisp). Wrapped textures mix
  across their edges.
- Upscaling ahead (TexturePrepass, [user, 2026-12-17]: every texture upscaled in the main menu with a progress window)
  [the check of the cache and its end seen in game 2026-12-23, all 5,826 textures; no damaged piece came up]: in the main menu (each frame the game draws its version text there), with
  one of our renderers:
  1. The cache is checked: every kept piece's bytes against its CRC on a thread of its own; a damaged one is
     forgotten, so it is made again.
  2. Every texture of the game's texture file whose sides are 16 to 128 and multiples of 16 (what the game reads whole
     and packs into its 128x128 pages) is decoded with the game's own decoder on the game's thread, a few milliseconds
     a frame, into the pages' format, and its pieces looked up with the setting's factor (x2, x4 or x8). Those with pieces
     missing are listed.
  3. The listed textures are decoded again as worker threads (all CPU threads but two, at most 8, below normal
     priority) need them, and their missing pieces made and kept. A piece is keyed by its own texels only, so the
     page's piece is the same wherever the game packs the texture (its outermost texels were made beside its own
     other side, wrapped, instead of its page neighbours).
  A window at the top right of the game's screen (over the game, never taking its focus; Hide closes it) shows how far
  it is: the textures ready of all, the one being made, a bar by pieces, and the time left from the rate so far. Out
  of the main menu it hides and the decoding pauses (the workers finish what they hold). Closing the game stops it;
  a record half written then is cut out at the next start and the piece made again. The log has a line at the start,
  every tenth and the end.
  - [unverified] That the decoded texels match the pages' exactly (the same decoder and format; KeeperColors and mods
    change some textures as they are painted, and those are made when drawn). To check: after the pass, the in-game
    log line "pieces: R read from the cache, M made" should show few made.
  - The game's decoder draws one rand() a call at 32 bits a pixel; the pass only runs in the main menu.
- Mods' textures ([user, 2026-12-18]: "it would be weird having base textures be upscaled but not modded stuff").
  - While playing they were always covered: the upscaler works on what is drawn, and a mod's texture (a loose PNG in its
    data\EngineTextures, loaded by the game's own loader into the same pages) is drawn as the game's are. Mods painting
    over the game's textures as they load (IModTextures) are covered the same way.
  - The main-menu pass now does them ahead too: after the texture file's entries it reads every PNG in the mods' and Flame
    packs' data\EngineTextures (the highest priority of each name, as the game loads it) with Windows' imaging component,
    32 bits with alpha (full alpha for pages without it), and makes the pieces of those 16 to 128 a side in multiples of
    16 (as the game's own). [unverified] That the game's PNG loader (libpng 1.0.2) gives the pages the same texels; those
    that do not match are made when drawn, as before. Textures painted over by mods' code cannot be done ahead.
  - Kept apart ([user, 2026-12-18]): mods' pieces go into modded_pieces_x2.kfp, _x4 and _x8, the game's stay in
    pieces_x<n>.kfp. At the game's start TexturePrepass::ModSignature lists every mod folder (its DLLs and .yml files and
    its EngineTextures, each by name, size and last write) and every Flame pack in use with textures; when it is not the
    one in cache\textures\modded_pieces.signature, the mods' packs are removed and made again from nothing (a mod removed
    leaves none of its pieces behind), and the new one is written. No mods: the packs and the signature are removed.
    [user, 2026-12-21] The signature is only the names of the mods and of the Flame packs with textures, so the mods'
    packs start again when a mod is added or removed, as asked. Until then it held when each file was written, the mods'
    DLLs and .yml files, and (briefly) their textures' contents: reinstalling a mod, a mod writing its settings or
    progress, or Endless Keeper writing its gold and gem pictures while the game runs (its copy ships 70-byte stand-ins)
    threw the packs away at every start (seen in five logs; the packs themselves were whole). Pieces are found by the
    picture they come from, so a changed texture only adds pieces; the old ones are never shown and go at the next
    change of mods.
  - With mods, pieces made while playing go into the mods' packs (the game's own were made in the main menu, so what is
    new is a mod's, or a keeper color's), and pieces are looked for in both. Without mods the mods' packs are never opened.
    The renderer process learns which from the signature file (the game writes it before starting it).
- Log (debug): the first texture drawn upscaled, its size before and after; how many pieces the cache holds at its
  first use; then for the first picture and every 100th: pictures so far and their time, pieces read from the cache,
  made (and their time) and plain. A warning once if the cache cannot be opened or added to.
- With renderer_process: on, the upscaling is done in the renderer process instead (renderer-process.md, step 5):
  the layer hands each picture over, and the game's memory holds neither the worker's pictures nor the larger textures.
- Watch for: the first time through a level, textures turn sharp a little after they appear (the filter is slower than
  before: three doublings for x8, each with back-projection); hitches when many new textures appear (the copy and key are
  made on the game's thread); textures that look washed or oily (the filter's strength); seams on tiles that do not wrap.

## Model smoothing (model_smoothing) [draws in game on Vulkan, 2026-12-23; DirectX 11 and 12 not tested]
- More triangles for round shapes, made by our own code (RendererShaping/, ModelSmoothing.* and DrawShaper.*; in the
  renderer process when it draws, renderer-process.md step 10) from the game's triangles
  as they reach the layer; no game file or model is read or changed. low, medium (the default) or high cut each curved
  edge into 2, 3 or 4; off draws the game's triangles as they come.
- Zoomed out (2026-12-01) [written; not built or tested]: model_smoothing's own pieces while a tile is at least 100
  pixels wide at 1080 lines, the fewest (2) from 40, and none below 40 (models, walls and the highlights over them are
  then drawn as the game makes them: a creature is a few pixels tall there). Zoomed out over a busy dungeon, shaping
  had taken 11 to 19 ms a frame in the renderer process (renderer-process.md step 14), the slower side then.
- Which draws: creatures' and objects' meshes, and the terrain's walls (below). The engine draws the world in batches (0x58F640: 0x589D90 starts
  one, each queued primitive adds its triangles through its vtable + 4, 0x58A150 draws it); ModelDetail.cpp hooks the
  start and the draw and the adds of CEngineAnimMesh (0x5848B0) and CEngineDynamicMesh (0x582CE0) [class names
  reference: Flame's mapping], and a batch they added to is a model batch. Of those, only draws that are depth tested
  and written, not blended, and without a bump mapping stage.
- Tested first on every depth-written draw (2026-11-22): the terrain was curved too. Its floors are slightly uneven, so
  they bulged, and the overlays the game draws again over the same tiles (the dig selection, highlights) were cut up
  differently or not at all, and the floor showed through them in triangles. So terrain was left out after that.
- Walls back in (wall_smoothing, on by default, with model_smoothing's detail) [draws in game on Vulkan, 2026-12-23]: each
  tile's meshes (floors, walls, wall tops) are the engine's static meshes (CEngineStaticMesh [reference: Flame's
  mapping], vtable 0x66FD8C, made by the engine interface's + 0xF0 and + 0xF4 per tile from 0x43C310), added to a batch
  by 0x586150 [verified in the assembly]. ModelDetail.cpp hooks that add too, and a batch it added to is a terrain
  batch. In a terrain batch every face that lies flat (its normal within 35 degrees of the world's up, taken from the
  engine camera's rotation, as the ray tracer reads it) keeps its corners sharp, so floors and wall tops never curve and
  what is drawn over them still fits; only the walls' sides round off. Their edges with the floor are a draw's border
  (another texture, another draw), so they stay straight and no gaps open.
- The dig and highlight colors: + 0xF0's last byte 1 (blue) or 2 (red) tints a tile's mesh and sets its flag 0x200
  [verified in the assembly: 0x59A200]. How that tint is drawn (in the same draw, or again blended over it) is not
  read yet; a blended second draw is not smoothed, so watch tagged walls for the highlight not fitting the rounded wall.
- Highlights (highlight_bulge: small, medium (the default) or large, 1, 2 or 3 pixels at 1080 lines; off) [written; not
  built or tested]: with a tile mesh's flag 0x300, the static mesh's queue step (vtable + 8, 0x586190) queues the same
  mesh a second time with the highlight's look (its + 0x24, from 0x59A200's blue or red) [verified in the assembly: the
  flag test at 0x58639E and the second queue]; the hand's box piece is drawn through a thing's render info (0x59BB80),
  which makes static meshes too [verified: its two constructor calls]. Those second draws are blended or not depth
  written, so they were never smoothed and sank inside the rounded shape. Now a draw in a model or terrain batch that is
  depth tested but blended or not depth written is smoothed the same way (the flat rule too, on terrain), and every
  corner is first moved out along its normal by the bulge as seen at its depth, so the highlight follows the shape and
  stands a little outside it, a steady width at any distance. Out is the side the cull mode keeps facing the camera
  (counter-clockwise culling keeps triangles clockwise on screen, whose cross product points away, so out is the other
  way); with no culling, away from the draw's middle for a bulky shape, and toward the camera for a flat or open one.
- A thing's highlight drawn outside the model and terrain batches (2026-12-01) [built]: see-through triangles are
  collected and drawn later, sorted by depth (0x588D00), outside the batches our hooks mark [verified in the assembly].
  This was written for the Warlock's bed not being highlighted, which had another cause: the game leaves its highlight
  out (game-fixes.md). Such a draw (depth tested, blended or
  not depth written, not a liquid) is shaped as a highlight when at least half its vertices are corners a smoothed solid
  draw remembered this scene or the one before (the same mesh at the same places), checked before any other work;
  effects and shadows match none and are left as they are (ModelSmoothing's reuseRequired, ShapeRequest::ReuseOnly).
  The renderer's log names it once: "highlight of a thing drawn on its own".
- First test (2026-11-28): tagged tiles showed in a purple instead of the game's blue. Tile highlights are drawn with no
  culling, and "away from the middle" of a flat tile is a coin toss, so the highlight pass was often pushed under the
  tile and only the tagged tile's own texture showed. Now flat draws go toward the camera. Not tested yet.
- Second test (2026-11-28): a picked creature's highlight (an Imp) had pink shards sticking out of it. The highlight pass
  worked out its own corner normals, which at thin, two-sided parts (faces that cancel) point anywhere, and its edges
  curved by up to half their length where the creature under it did not. Now every solid smoothed draw remembers each
  corner's normal and whether it is smooth, by its place on the screen (x, y and rhw, bit for bit), for the scene and
  the one before; a highlight pass takes those instead of its own, and a corner it cannot find stays straight (only
  moved out by the bulge). So the highlight curves exactly where and as the creature does. Not tested yet.
- Third test (2026-11-28): still wrong on Imps: the flat parts (ears, claws, the pick) showed the highlight, the rounded
  body and head did not, so on curved parts the highlight was behind the smoothed body. Likely its corners are not the
  body's (the game may draw the highlight scaled or at another detail level), so the reuse finds nothing there. Now a
  highlight's depth is also brought 0.5% nearer the camera (from the draw's own z = a + b * rhw, x, y and rhw kept), so
  it stays in front where the shapes do not line up. The first highlight draw logs (debug) how many of its corners were
  found under it, its cull mode, blending and depth states. Not tested yet. A moved corner's depth comes from the draw's own z = a + b * rhw,
  fitted from its two vertices farthest apart in rhw.
- Watch for: models that are see-through for other reasons (fading, ghostly) now grow by the bulge too; a highlight
  that shows inside out (out taken the wrong way); a highlight hidden behind its wall anyway.

## Fog of war (fog_smoothing) [draws in game on Vulkan, 2026-12-23, its positions check out]
- What the game draws [verified in the assembly unless marked]: a tile the player has not seen is drawn as terrain 27
  (0x1B, Fog Of War; its record in Terrain.kwd names the Rock meshes, ROCK WALL and ROCK TOP), so unseen ground looks
  like solid rock. The tile drawer's 0x43C310 makes one tile's meshes; its list maker 0x43E320 asks the world's
  terrain getter (0x508DD0, world vtable 0x66E3EC + 0x70; terrain data = world + 0x15A4 + id * 0x1CC) for terrain 0x1B
  in place of the tile's own when the tile's flag + 9 bit 0x20 is clear, the drawer's + 0xDC and 0x44DB70 say no, and
  flag + 0xB bit 0x40 is clear (with that bit, terrain 0x26 Claim Scan). After the pieces, 0x43C310 asks for 0x1B again
  and, on some open tiles, makes a dark lid from its mesh through + 0xF4 (0x59A050) with flags 0x2090, its color by the
  tile's distance from the view's middle (which tiles get it exactly is not read). 0x59A050 places a piece at
  (x + 0.5, y + 0.5): tile (x, y) covers world x to x + 1; tile pieces run from height 1 (floor) to 2 (top), up being
  -z (room-meshes.md). Every static mesh is made by 0x585F90 (flags at mesh + 0x10).
- Finding the fog's triangles: ModelDetail.cpp watches 0x43C310, 0x43E320, the getter and 0x585F90, and remembers each
  static mesh made for a fog tile (a block) or a lid (flags 0x2090). When such a mesh adds its triangles, the batch's
  vertex count (0x76F314, which the draw 0x58A000 hands to DrawIndexedPrimitive, vertices from 0) before and after
  gives its vertices. Fog and rock share textures and so draws; the layer parts each draw's triangles by those ranges.
  Batches with flag 0x200 (gathered and drawn later from another buffer) are left alone. It also keeps how each tile was
  last drawn (fog, open, solid, lid) in a 256 by 256 grid.
- Zoomed out, the grid is coarser (2026-11-30): model_smoothing's pieces plus one while a tile is at least 100 pixels
  wide at 1080 lines, 2 from 40 (2026-12-21; one fewer than full from 70 before), and below 40 (2026-12-01) 1: no new
  points, only the corners moved by the banks and lumps. The same for every draw of a frame (shared edges still match).
- A block's point is reshaped once a draw (2026-12-21) [written; not built or tested]: neighbouring triangles share most
  of theirs, found again by their exact position, so the result is the same.
- Shaping (RendererShaping/, FogShaping.*; in the renderer process when it draws): each fog triangle goes back into the world with the engine's camera (as the
  ray tracer reads it), is cut into a grid (model_smoothing's pieces plus one an edge: low 3, medium 4, high 5) and
  each point is moved by where it is in the world alone, so pieces in different draws meet exactly:
  - a block's top edge facing seen open ground becomes a quarter circle of 0.3 tile (a soft bank), drawn a little
    darker as it turns down;
  - its top gets low lumps (up to 0.07 tile, a fixed noise pattern, slightly lighter and darker);
  - both fade out within half a tile of seen solid rock (so fog stays flush with rock beside it) and never reach floor
    height (so it meets the floor where it did);
  - a lid's color is averaged where neighbouring tiles' lids meet (no steps tile by tile), and it fades out over its
    last half tile, by its blending (alpha, added light or darkening).
- A check: after 2000 fog triangles, at least 80% must lie on (or within 0.05 of) tiles the grid has as fog, and the
  blocks' heights must run about 1 to 2, or fog smoothing turns itself off and says so in the log, with the share found
  with x and y swapped and half a tile over (to tell which way the positions are off). Log at debug: the first shaped
  draw, the check's figures.
- First test (2026-11-28): the check turned fog smoothing off at 50%. The first check took each triangle's middle, and a
  block's side faces stand on the line between two tiles, so half of them counted on the open tile beside. The engine's
  own screen-to-world code takes a tile as floor(x), floor(y) [verified in the export near 0x5729xx], as the shaping
  does. Not tested yet.
- Seen Rock, Gold and Gems (rock_smoothing, on) [written; not built or tested]: shaped the same way, so they match the
  fog and nothing changes when a tile is seen. The tile's terrain id comes from its terrain data: (data - *(world +
  0x15A4)) / 0x1CC, the world being *(*(drawer + 4) + 0x14) [verified in 0x43E320 and 0x508DD0]; ids 2, 6 and 7
  [verified: Terrain.kwd record + 0x1D6, where Fog Of War is 27, the id the game asks for]. A tagged tile's highlight
  pass comes from the same mesh, so it is shaped the same and brought 0.3% nearer the camera along each point's line of
  sight (same place on screen, nearer in depth), so the shaped tile under it does not hide it.
- Watch for: cracks between fog and rock or floor, fog that rises out of the floor, banks on the wrong side, the cost
  (every fog triangle becomes 9 to 25), and the log's check.
- How (PN triangles): each corner goes back into the camera's space with the engine's projection (as the ray tracer
  reads it: 0x760AE8 focal, 0x760AFC/0x760B00 middle; WidescreenCamera's focal and the frame's middle when there is
  none): z = 1 / rhw, x and y undone from screen = middle + focal * view / z. Corners at the same screen place (x, y
  and rhw, bit for bit) are one corner, so texture seams do not split a model. A corner's normal is the size-weighted
  average of its faces; it is smooth when every face is within 60 degrees of it.
- An edge curves only when it has exactly two triangles in the draw, running opposite ways, both corners are smooth,
  and its curve's middle moves at least 0.35 pixel (and no more than half the edge's length). Its curve depends on its
  two corners and their normals alone, and its points are worked out once and shared by both triangles, so they meet
  exactly. Every other edge (a crease, a draw's border, an outline drawn by another draw) stays straight and uncut, so
  no cracks open between draws. Flat surfaces have normals square to their edges, so nothing on them curves.
- A triangle with three curved edges is cut into a grid of segments² triangles on its curved patch; one with one or
  two is a fan from the patch's middle through every point of its edges; one with none stays as it was. Colors and
  texture coordinates are mixed by the patch's weights (as the card would across the flat triangle); depth comes from
  the triangle's own z = a + b * rhw.
- It runs on every triangle before back faces are culled (the layer culls on the CPU), so an outline's far side is
  known and outlines round off too; the result is culled after. The ray tracer still gets the game's own triangles.
- More than 65535 vertices in one draw: that draw is left as it was.
- Watch for: thin dark lines or gaps along a model's or wall's edges, floors that bulge (the flat test missed them), shapes that swell where they should not (a box's sides),
  the cost on the CPU in busy scenes (log at debug: the first smoothed draw's triangles before and after). First test
  (4K, Vulkan): 60 fps, the first smoothed draw 50 triangles into 190.

## Not done
- Gamma (ignored, as by patch.dll), flat shading (drawn smooth).
- The frame is read back whenever the game blits its 2D panels onto it, which
  costs a GPU wait each frame. If that is slow, the next step is doing those
  blits on the GPU. At 3840x2160 that is 33 MB read back and 33 MB uploaded
  per frame, with the CPU waiting for the GPU in between; about 42 fps there
  without anti-aliasing (limit 60) [verified, our logs].
- Done so far: a fill or Direct3D clear of the whole frame is done on the card
  (Backend::ClearFrame) instead of reading the frame back, filling it in memory
  and uploading it again [verified: 1 per frame in a level, 35 to 56 fps at 4K].
- Measured in a level at 3840x2160 (26 min): every read back came from a blit
  onto the frame, none from a lock, about 8 ms each, plus 3 ms to upload the
  frame again [verified]. So blits onto the frame are now drawn on the card
  (BlitOnCard) while the card has the newest frame: the source surface's memory
  picture becomes a texture (made again only when it changes or its color key
  does; keyed pixels get alpha 0 and the alpha test drops them) and is drawn as
  two triangles with point sampling, no blending and no depth. Falls back to the
  blit in memory for the screen surface, a source read outside its edges, a
  source that is the frame itself, or while a video plays [unverified].
- Tested with gpu_blits on: DirectX 11 fine; DirectX 12 "device removed" and
  Vulkan "device lost" on the first loading screen frame [verified]. Cause: a
  texture dropped between a present and the next frame's first command went on
  the slot about to start, whose list is freed when it starts, so it was freed
  while the frame just sent still used it. The loading screen makes and drops a
  picture every frame, which with gpu_blits is a texture each time. Fixed by
  starting the frame before queueing the texture [unverified]. gpu_blits: off
  in config.yml goes back to blits in memory.
- After the fix, gpu_blits on (4K, SMAA x4): Vulkan 59.6 fps on average over
  7 min, DirectX 12 58.5, no frame uploads left [verified]. One read back per
  frame remained (about 9 ms at 4K), caused by a blit that reads from the frame
  into another surface (nothing uploaded after it, so the frame was the
  source). Such a blit now reads back only the area it copies
  (Backend::ReadFrameArea) when that is less than half the frame; the memory
  copy stays marked out of date. The first 5 are logged with their size
  ("a blit read WxH at x,y out of the frame") [unverified].
- Tested (DirectX 12, 7.5 min, 4K): 59.6 fps, 2 of 42 stretches below 59 (level
  start, and a 939 ms freeze from saving two 4K screenshots) [verified]. The
  copies out of the frame were 79x38 at 423,240 (menu, 854x480) and 492x238 at
  1908,1003 (level, 4K), some minutes every frame, later none. Read back by
  area they still cost about 12 ms each on DirectX 12: the time is the wait for
  the card to finish, not the copying [verified].
- So a blit out of the frame into a whole surface (unscaled, unkeyed, the
  surface exactly the copied size) is now done on the card
  (Backend::CopyFrameToTexture into the surface's blit texture): the surface is
  then "card only". Blitted unkeyed onto the frame, it is drawn from there; any
  other use reads its texture back first (Backend::ReadTexture, counted as
  "copy" in the timing), as the frame is. Before the backend changes, such
  pictures are read into memory. Other copies out of the frame still read back
  their area [unverified].
- A flip with the frame only on the card: the old trick of swapping the two
  memory copies needs the frame in memory, so the card keeps a copy of the
  picture just shown (Backend::SaveShownFrame) and the screen surface reads it
  back only if the game uses it before the next flip (in a level it was used
  once, at the start). Those read backs count as "screen" in the frame timing
  [unverified].
- Frame timing in the log every 10 s ("Renderer: WxH, last 10 s: ..."): fps,
  slowest frame, frames over 25 ms, and per frame the read backs (time, and
  whether a lock, blit, clear or other caused them), uploads, clears on the
  card and the present's time. Use it to see what to move to the GPU next.

## Overlay bars (Renderer::SetOverlay)
- A feature can hand the renderer a function that fills up to four bars (an icon, how full, a color); they are drawn
  at the left, 60% down, over each finished game frame, just before it is shown, with blending and no depth, sized from the
  frame's height. The icons (a drumstick for hunger, Zz for sleep) are 16-pixel textures drawn in code, made again
  when the graphics API changes. PossessionActions uses it for a possessed creature's hunger and tiredness. Only our
  renderers draw it, not the original Direct3D. [unverified in game]
