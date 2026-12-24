# The 64-bit renderer process (being built)

The plan, and how far it has got, for moving KeeperForge2's renderer out of the 32-bit game into a 64-bit process of
its own, so the graphics card's memory, the drivers' own memory and the sharper textures stop sharing the game's 2 to
4 GB of address space.

## Why not make the game itself 64-bit
- A 64-bit process cannot run 32-bit code, so a 64-bit game means every one of the game's functions rebuilt as new
  code (what the DK2-64 project did, "function by function"). That is decompiled game code, which LICENSE.md section
  5.2 forbids sharing, and the same reason Flame's rebuilt game functions are not copied (CLAUDE.md).
- The DK2-64 repository holds only its launcher, installer, overlay and network helpers (C#); its 64-bit engine is
  shipped compiled only, and the repository has no license (all rights reserved). Nothing of it is ported; facts from
  it (which game bugs it patches) may be checked against the game like any other reference.

## The idea
- The game and our runtime stay 32-bit, as now. Everything the game asks of DirectDraw and Direct3D 6 is still
  answered by our layer in the game's process (Source/Renderer/DirectDrawLayer.cpp), with model smoothing, fog
  shaping, highlights and the rest.
- The layer already talks to the graphics card only through one interface, Backend (Backend.h): about 20 calls
  (textures made, filled, read and dropped; the frame cleared, filled, read; draws; present; the ray tracer). A new
  backend, RemoteBackend, answers that interface by writing each call into shared memory; a new 64-bit program,
  KeeperForge2Renderer (the renderer process), reads them and runs the real backends (DirectX 11, DirectX 12, Vulkan:
  the same source, built for 64-bit).
- What moves out of the game's address space: the devices and their drivers, every texture and buffer on the card
  and the drivers' copies of them, the swap chain, the ray tracer's buffers, and the texture upscaling worker and its
  kept pictures. What stays: the game's own surfaces (memory pictures the game locks and writes), which are small.
- A side gain: the drivers' work (often the heaviest CPU part of drawing) runs on another thread in another process,
  so the game's own thread waits less.

## The parts
1. **RemoteBackend (32-bit, in the runtime).** Implements Backend. Calls that need no answer (draws, texture fills,
   clears, present) go into a ring in shared memory and return at once. Texture numbers are handed out here, not by
   the other side, so making a texture needs no wait. Calls that need an answer (reading the frame or a texture back,
   Init, SetFrameSize, CanRayTrace) wait for it; large answers (a 4K frame is 33 MB) come back through a second shared
   area sized for the largest frame.
2. **The renderer process (64-bit, new).** A plain console-less program: opens the shared memory, runs a loop that
   reads commands and calls a real Backend, and answers the waiting ones. It writes its own log into
   KeeperForge2\Logs. It ends when the game ends (it is put in a job that closes with the game, and it also watches the
   game's process handle).
3. **The command ring.** One writer (the game's thread), one reader. Each command: a kind, a size, then its data
   (draw state, vertices and indices copied in, texture texels copied in). A full ring makes the writer wait. Frames in
   flight are capped (2): Present waits if the renderer process is two frames behind, so input does not lag.
4. **The window.** The game's window stays the game's. Two ways to draw into it, picked by the first step below:
   - the renderer process makes its swap chain or Vulkan surface on the game's window directly (Windows allows a
     window to be drawn into from another process; whether each API's swap chain accepts it is the question); or
   - the renderer process draws into a shared texture, and the runtime keeps a very small DirectX 11 device of its own
     that only copies that texture to the window (shared handles work between 32 and 64-bit processes). Costs a copy
     per frame and a little memory in the game, but needs nothing unusual.
5. **Falling back.** If the renderer process cannot start, stops answering or ends, the runtime logs it and switches
   to the in-process backends with the switch it already has (AdoptBackend: every texture is made again from its
   memory picture), so the game keeps running. Setting renderer_process: off always draws in the game's process.

## Building
- CMake builds one target processor at a time, so: a second preset (x64) next to the current one (x86) in
  CMakePresets.json. The x86 build makes the launcher, the runtime and the in-process backends as now; the x64 build
  makes only KeeperForge2Renderer.exe. Building both in Visual Studio is switching the preset and building again.
- The backend sources (BackendD3D11/D3D12/Vulkan, ShaderSources.h, RayHlsl.h, VulkanApi.h, VulkanShaders.h, the
  texture upscaler) move from Runtime/Source/Renderer to a new folder both builds use (RendererCore/), with no
  game-specific code in it. Shared/ already builds for both (Logger, Config, Paths). The command definitions (what
  each command carries) live there too, so both sides read the same layout.
- Every structure that crosses the processes uses fixed-size types only (no pointers, no size_t), and is checked with
  static_assert to be the same size on both builds.
- The release gains one file, KeeperForge2Renderer.exe, beside KeeperForge2.dll.
- One build makes both (2026-11-30): the x86 presets also run a second CMake build of the same folder for x64
  (ExternalProject, the Visual Studio generator, which finds the 64-bit compiler without the x64 developer
  environment; the x86 environment's Platform, INCLUDE, LIB and LIBPATH are cleared for it), building only
  KeeperForge2Renderer.exe into out/build/<preset>/Runtime, beside KeeperForge2.dll. Option
  KEEPERFORGE2_BUILD_RENDERER64 (on) turns it off. The x64 presets still build it alone.
- Its cache looks after itself (2026-11-30): each x86 build runs CMake/BuildRenderer64.cmake, which deletes the
  64-bit build's cache and configures it again when the cache is missing or was made for another CMake version,
  generator, Visual Studio version or settings (a fingerprint file beside it), else only builds (which reconfigures by
  itself when a CMakeLists.txt changed); and when a build on an existing cache fails, it starts over from a fresh cache
  once. A real compile error then fails twice and is reported.

## Steps
1. **Try the window first.** A small test (two programs, not part of the release): a 32-bit window, and a 64-bit
   program that draws into it with DirectX 11, DirectX 12 and Vulkan. Decides between the two ways in part 4. Also
   measures the cost of copying 5 to 20 MB of commands a frame through shared memory, and asks whether DirectX 12
   (DXR) and Vulkan offer hardware ray tracing to a 64-bit program. [done; the test programs, WindowHost.exe (x86)
   and DrawClient.exe (x64), were deleted on 2026-12-02, as the renderer process itself does it all now]
   - Result [verified, 2026-11-29, NVIDIA RTX A4000, Windows 11]: a 64-bit process drew straight into the 32-bit
     process's window with all three APIs: DirectX 11 and 12 flip swap chains made on it, 58 and 60 fps, each followed
     a resize to 960x540 (ResizeBuffers succeeded); Vulkan's surface and swap chain made on it, 60 fps, no failures
     (the resize was not seen in that run: not checked). So the first way in part 4 is taken: the renderer process
     draws into the game's window itself; no copy in the game is needed.
   - The fall back also works: a named shared texture (NT handle, keyed mutex) made in the 64-bit process opened in the
     32-bit one, 243 frames copied and shown at 60 fps. Kept in reserve.
   - Shared memory: 16 MB chunks written by the 32-bit side and read (every word summed) by the 64-bit side, each
     waited on: 5587 MB/s, 2.86 ms per 16 MB on average, 22 ms the slowest; 1048 chunks, none wrong. A frame of a few
     MB of commands costs well under a millisecond.
   - Ray tracing for a 64-bit program on the same card: DirectX 12 DXR tier 1.1 (inline ray queries) with
     ID3D12Device5, and Vulkan's acceleration structures, ray queries and ray tracing pipeline all offered (none of
     them reached the 32-bit game). Step 8 can be done.
   - The report's full figures (kept here; the report itself was not kept): DirectX 11 233 frames in 4.0 s, DirectX 12
     239, Vulkan 240 (its swap chain made at 1280x701, the window's client area at the time); bandwidth 1048 chunks of
     16 MB in 3.00 s, 22.47 ms the slowest; shared texture 243 frames on both sides, 2 of the host's waits for the
     client timed out, none of the client's for the host; every DrawClient ended with 0.
2. **The x64 preset and RendererCore/.** Move the backends, build them for both; the game works exactly as before
   (still in-process). [done, 2026-11-29: built for x86 and x64, after three small fixes] RendererCore/ (a static library, KFRendererCore): Include/
   Backend.h and TextureUpscale.h, Source/ the backends, Backend.cpp, TextureUpscale.cpp, ShaderSources.h,
   RayHlsl.h, VulkanApi.h and VulkanShaders.h, and Shaders/ (the Vulkan GLSL and compile_vulkan_shaders, moved from
   Runtime/Shaders). The runtime links it. The root CMakeLists.txt builds Shared and RendererCore for both; the
   runtime and launcher only when building for x86 (the x64 presets that were already there now build just those
   two). The layer's own parts (DirectDrawLayer, ModelSmoothing, FogShaping, RayScene) stay in
   Runtime/Source/Renderer: they belong to the game's side. (ModelSmoothing and FogShaping moved again in step 10.)
3. **RemoteBackend and the renderer process**, with the ring, texture numbers, the waiting calls and frame pacing.
   renderer_process: off by default until it has been tested. [first test passed, 2026-11-30; still off by default]
   - RendererCore/Include/RemoteProtocol.h: the layout both sides share. The main shared memory is a 64 KB control
     block (the ring's two byte counters, which wrap at 2^32, whether each side sleeps, the last reply, its result and
     numbers, presents done, a text line) and a 32 MB command ring. Each command is a 16-byte header (kind, size,
     sequence number, flags) and its payload, 8-byte aligned; a command that does not fit before the ring's end leaves a
     Wrap header (or under 16 bytes, nothing) and starts again at the beginning. A side is woken by an event only when
     it said it sleeps, so a busy frame costs no system calls.
   - Big payloads (4 MB or more: whole frames, the screen, large textures, very large draws or ray tracing scenes)
     and every read back go through a transfer area, a second shared memory the game's side makes again larger when
     needed (at least the frame's size); those commands wait for the reply.
   - RendererCore/Source/RemoteBackend.cpp (the game's side): starts KeeperForge2Renderer.exe from beside
     KeeperForge2.dll, in the game's working folder, suspended, puts it in a job that kills it when the game's
     handle closes, then resumes it. Texture numbers are made here; the renderer process keeps their real handles.
     Init sends the API, the window (32 bits), anti-aliasing, anisotropy and the sizes of DrawState, Vertex,
     RayTraceSettings and the control block; the reply gives whether it started, FlipsY, CanRayTrace and the backend's
     name. Present waits only while the renderer process is 2 presents behind. A reply missing for 20 s, a full ring
     for 10 s, presents stuck for 10 s, or the process ending: the backend is lost (calls do nothing, reads give
     black; RemoteBackendLost says so; falling back is step 4).
   - RendererProcess/Source/Main.cpp (KeeperForge2Renderer.exe, x64 only, no window or console of its own): its own
     log (KeeperForge2Renderer-<time>.log in KeeperForge2\Logs), opens the memory and events, runs the commands on a
     real backend, and ends on Quit or when the game's process ends.
   - The layer (StartBackend) asks the renderer process first with renderer_process: on, and draws in the game's
     process when it cannot start (the hidden test window always stays in the game's process). Switching window or
     renderer ends the renderer process and starts a new one.
   - Started early (2026-12-14, not yet measured): as soon as the game hands over its main window (SetCooperativeLevel
     with "_BullfrogLibScreen"), the layer starts the renderer process and sends Init without waiting
     (Backend::BeginInit). The renderer process starts its API (about 1 s for Vulkan, seen in its log) while the game
     sets up its screen modes (about 2 s); StartBackend takes that backend when the game first draws and Init only
     waits for the reply. Begun on another window or API, it is ended and started again as before.
   - First test [verified, 2026-11-30, RTX A4000, 4K, Vulkan, a 43 s session]: KeeperForge2Renderer.exe (64-bit)
     started 1.7 s after the game asked and drew everything: the intro video, the front end and a level at 854x480
     and 3840x2160, with model, wall and fog smoothing (fog check 100%, heights 1.00 to 2.00), texture upscaling and
     SMAA. Ray tracing got VK_KHR_acceleration_structure and VK_KHR_ray_query there; the compute tracer started.
     Frame rate in the level's first 20 s: 50.2 and 48.7 fps (20 and 43 frames over 25 ms, slowest 468 ms); the
     in-process sessions before showed 42 to 57 fps in their first 20 s, then 60 (their loading time), so a longer
     session is needed to compare. The game's own memory figure was taken only at the start (70 MB). The renderer
     process's log ends at its start-up lines: the game closed without telling it to stop, so the job ended it.
4. **Starting, watching and falling back**, and the log lines on both sides (start, the backend chosen, its name and
   the card, a lost process and the fall back). [starting tested in game 2026-12-23; losing the process and falling back not]
   - Watching: the game's side takes the renderer process as lost when it ends, when a reply is missing for 20 s, when
     the ring stays full for 10 s, or when presents stop for 10 s. A crash is found within two frames: Present then
     waits on the process. The "lost" line gives its exit code (a crash's exception code).
   - Falling back: EnsureBackend (called before every draw, upload and present) finds the lost backend, drops it
     (ending the process if still there), and starts the same API in the game's process for the rest of the session;
     AdoptBackend hands it the frame's memory copy and every texture's picture again. The picture on the card is lost,
     so a frame or two may show black or old until the game draws again. renderer_process is tried again the next
     time the game starts.
   - Stopping: the runtime's shutdown asks a renderer process to stop (Quit, up to 3 s, then it is ended), so it
     closes its log; an in-process backend is still left alone at shutdown, as before.
   - The renderer process logs its own crash (exception code, module and offset) before it ends.
   - Tested [verified, 2026-11-30, 26 min at 4K, Vulkan]: 60 fps after the first 20 s of a level; at quit the renderer
     process logged "asked to stop" and "ended". The game's own committed memory was about 1040 MB two minutes in,
     against 1102 MB in a comparable in-process session: the drivers moved out, but the 32 MB ring and the frame-sized
     transfer area moved in. The texture upscaler's kept pictures (up to 256 MB, step 5) are the larger part left.
     The fall back was not tried yet.
   - Step 7 and the fall back tested [verified, 2026-11-30]: with renderer_process: auto the start-up API check was
     skipped and the game's own memory settled at 754 to 770 MB (about 1040 to 1100 MB drawing in its own process);
     ending KeeperForge2Renderer.exe from Task Manager mid-level (exit code 1) was found in the next frame and the game
     drew with Vulkan in its own process 0.8 s later, one black frame, then on; its memory then rose to 1183 to 1242 MB.
     renderer_process's default is now auto.
   - To test the fall back: with renderer_process: on, end KeeperForge2Renderer.exe in Task Manager during a level.
     The game should go on drawing, and its log show the lost line and "drawing with ... in the game's process".
5. **The texture upscaler moves to the renderer process**: the layer sends the game's picture once, the renderer
   process upscales it on its own thread, keeps it and swaps it in. [done, 2026-11-30: tested 12 min at 4K, the game's
   own memory 925 MB a minute in (about 1040 MB before), 60 fps after loading]
   - Backend has two optional calls: UpscalesTextures (only RemoteBackend says yes) and UpscaleTexture (a texture's
     number and its picture as just uploaded). The layer still decides which textures (world draws, sizes, factor,
     wrap) and when; with the renderer process it hands the picture over (command UpscaleTexture, protocol 2) instead of
     upscaling and uploading the copy itself, so neither the worker nor its kept pictures are in the game's memory.
   - The renderer process runs the same worker (TextureUpscale, RendererCore), and when a copy is ready (checked at
     every Present, and every 20 ms while any is pending) makes a texture of the copy's size with its mip levels
     (HalveMip, moved into RendererCore for this), swaps it in under the same number and drops the old one.
   - The game changing the picture (level 0 again) or copying the frame into it brings the card's copy back to the
     game's size first; past two changes after a hand-over a texture is not upscaled again (as in-process). Reading
     such a texture back gives every scale-th texel, at the game's size. With the room gained: x4 by default, larger
   textures allowed, the kept pictures limited by the card's memory, not the game's.
6. **The ray tracer's scene across** (built in the layer as now, sent each frame as one block). [done in step 3 (the
   Trace command); verified 2026-11-30: scenes of 900 to 4,400 triangles traced through the renderer process]
7. **Settings and switching:** renderer_process (auto, on, off; auto: on when the renderer process starts and answers),
   and the in-game renderer switch (DirectX 11/12, Vulkan) sends a command instead of making a backend here.
   [written, 2026-11-30; not built or tested]
   - renderer_process: on, auto (on when KeeperForge2Renderer.exe is beside KeeperForge2.dll) or off; still off by
     default until the fall back has been tried.
   - The start-up check that an API works (Layer::Select, a hidden test window) is skipped with the renderer process:
     it loaded the API's 32-bit driver into the game for good (seen: Vulkan's ray tracing probe ran as a 32-bit
     process). The API starts in the renderer process on the game's window, and in the game's process only if that
     fails.
   - The in-game renderer switch needs nothing new: Switch goes through StartBackend, which ends the renderer process
     and starts one for the new API.
8. **Hardware ray tracing (the cards' ray tracing cores, RTX and others).** [written, 2026-11-30, Vulkan; not built or
   tested; ray-tracing.md, "The card's ray tracing hardware"] Not offered to the 32-bit game (Vulkan
   checked on an RTX A4000: no ray tracing extensions; ray-tracing.md); if step 1 finds it offered to a 64-bit
   program, the renderer process builds the card's own acceleration structures from the scene the layer sends (step 6)
   and traces with inline ray queries (DXR 1.1 on DirectX 12, VK_KHR_ray_query on Vulkan) in place of our compute
   tracer, which stays for cards without it and for the in-process fall back. Same effects (occlusion, shadows,
   reflections, bounce light), faster and with more rays.
10. **Model smoothing and fog shaping move to the renderer process** [done, 2026-11-30; tested: model, wall, terrain
   highlight and fog shaping logged as drawing in the renderer process, the fog check 100%, heights 1.00 to 2.00].
   They ran on the game's thread for every draw of the 3D world (most of the layer's own work zoomed out over a busy
   dungeon), and their working memory was in the game's address space.
   - RendererShaping/ (a static library, KFRendererShaping, built for x86 and x64): ModelSmoothing and FogShaping,
     moved from Runtime/Source/Renderer, and DrawShaper, which shapes one draw: what the layer's DoDraw did after
     deciding what a draw needs (the fog's triangles parted from the rest, the rest smoothed, the fog shaped, the fog
     positions check, the first-draw log lines), then the culling. It knows the game's world (the fog's tiles and
     heights), so it is not part of RendererCore, which stays free of game code; it reads nothing of the game's
     process, only the data it is given.
   - The layer still works out what a draw needs, as a ShapeRequest (108 bytes, no pointers: which parts, the
     projection, the world's up for the terrain, the bulge, the engine's camera for the fog, the cull mode), from the
     game's render states and ModelDetail. With the renderer process (Backend::ShapesDraws) it sends the request, the
     draw's own vertices, its triangles before culling and the fog kinds (ShapedDraw, protocol 3); the renderer
     process shapes, culls and draws it. In the game's own process the layer's own DrawShaper does the same.
   - The fog's tile grid (256 x 256 bytes, ModelDetail) is sent (ShapeData) before a fog draw when it changed since
     it was last sent: a version number that moves with every tile's change, then a compare (a lid's tile is cleared
     and set again each frame, so the version moves while the grid stays the same). A new scene is sent too, so the
     corners a solid draw remembers for the highlights over it are kept per scene there as here.
   - The ray tracer keeps the game's own triangles (culled), as before; it never took the shaped ones.
   - The log: the game logs once that shaping is done in the renderer process; the first-draw lines (model smoothing,
     wall smoothing, highlights, fog) and the fog positions check are in KeeperForge2Renderer's log, which also logs
     the first shaped draw.
   - Falling back to the game's process: the layer's own DrawShaper takes over from the next draw (its remembered
     corners and the fog check start afresh).
11. **The ray tracer's scene made in the renderer process** [done, 2026-11-30; tested on an RTX A4000, Vulkan, 4K: scenes
   of 293 to 14,300 triangles made there in 0.02 to 0.46 ms, the game about 58 fps on average; ending the renderer
   process fell back to the game's process]. Step 6 sent
   the scene the layer made: every solid triangle put back into camera space on the game's thread, then (without the
   card's ray tracing hardware) the tree built there too, and all of it copied through the ring each frame (about 900
   KB for 18,700 triangles). The renderer process already gets every draw, so it makes the scene itself:
   - RayScene moved to RendererShaping. The layer still decides which draws go in and as what (solid, or mirror for
     water and lava), keeps ray_tracing_rate's skipping, reads the engine's camera and the lights, and counts the
     triangles (for the 64-triangle least).
   - Protocol 4: RayBegin (the frame's size and projection) with the frame's first such draw; RayCollectNext (the
     material) right before each draw that goes in, so the renderer process adds that draw's own triangles (culled as
     the game would draw them; for a shaped draw it culls the game's own triangles itself, never the shaped ones);
     TraceCollected once a frame with the settings and the lights. The reaches go in typical edges and are measured
     there, the tree is built there when the backend needs it, and the trace is logged there (the first three, then
     every 600th). RayDrop when the layer throws a scene away.
   - The textures are always written: when nothing could be traced there, the lighting is filled white and the
     reflections and bounce light clear, so the overlay the layer draws changes nothing.
   - A scene begun with a backend that has since been replaced (falling back) is dropped, never finished on the
     other one.
12. **Screenshots saved as PNG in the renderer process** [done, 2026-11-30; tested: three screenshots saved there]. The game writes
   its bitmap; turning it into a PNG (Windows' imaging component) took a long moment on the game's thread at 4K. Now
   it is done off that thread: in the renderer process (ConvertPicture, protocol 4) on a thread of its own there, or
   on a thread of its own in the game without one (RendererCore's PictureFiles). "Screenshot saved" is then logged by
   whichever did it. The path handed over is a full one (the renderer process has a folder of its own).
13. **Textures converted and their mip levels made in the renderer process** [done, 2026-12-01; tested in game]. The layer turned each texture into the card's form (the alpha made 255 where the texture has none; bump
   maps' 16-bit texels into 32-bit ones) and made every mip level on the game's thread, then sent them all. Now, with
   the renderer process (Backend::PreparesTextures), it sends level 0 once as the game has it (UpdateTextureWhole,
   protocol 5: the texels and their format, TexelFormat in Backend.h, and whether to make mips); the renderer process
   converts them (ConvertTexels, BumpTexel: RendererCore's, which the layer uses too) and makes the levels with the
   same HalveMip as before. Bump maps go as 16-bit texels: half the bytes. Level loads and textures the game changes
   cost the game's thread less, and about a third less is sent for a texture with mips.
14. **The game's wait at its present** [written, 2026-12-01; not built or tested]. Zoomed out over a busy dungeon the
   game waited 3.7 ms a frame at its present (FramesInFlight 2) for the renderer process. FramesInFlight is now 3, so
   uneven frames there no longer hold the game back (at most one frame more of delay to the screen). The renderer
   process now logs (log_level debug) every 10 s where its time goes a frame: shaping, drawing, ray tracing, presenting
   (its backend's present, which waits when the card is behind), textures, read backs, other and waiting for the
   game. If it is still the slower side, that line says which part to work on next.
   First test [verified, 2026-12-01, RTX A4000, 4K]: up close the renderer process waits about 11 ms a frame for the
   game (shaping 3 to 5 ms, drawing 0.3, textures 0.5 to 0.9, presenting 0.4, ray tracing under 0.1). Zoomed out over a
   busy dungeon (about 19,000 traced triangles) shaping takes 11 to 19 ms a frame and it never waits for the game, so
   it is the slower side there: the game ran at 44 to 54 fps with 2 to 6 ms a frame at its present. Model smoothing and
   fog shaping are what to make lighter zoomed out next: done (2026-12-01, renderer.md: model smoothing's pieces 2
   from 100 pixels a tile down and none below 40, fog shaping's 1 below 40) [not built or tested].
15. **Testing:** every renderer, windowed and borderless, alt-tab, minimize, resolution change, screenshots, videos,
   the level editor's windows, multiplayer, a long session's memory (MemoryWatch's figures should drop), and killing
   the renderer process mid-game (the fall back).

## Memory
- The game already runs with 4 GB of address space (memory_4gb, on by default; the most a 32-bit program can have),
  and a level at 4K logs about 1 GB of it committed. The rest of the 4 GB is where the drivers and our textures go
  today; moving them to the renderer process is how the game gets more room. The renderer process itself has no such
  limit (it can use as much of the PC's memory and the card's as it needs).

## Costs and risks
- Copying every draw's vertices into shared memory: a few MB a frame, small next to what the card is sent anyway.
- Reading back (screenshots, the 2D blits that need the frame) waits for the other process: a little slower than now.
- Two programs to build and ship; an antivirus may look harder at a game starting a helper program (it is an ordinary
  program started by our runtime, signed the same way the release is).
- The window question (step 1) is the one unknown that could change the design; everything else follows patterns the
  code already uses (a worker thread, AdoptBackend's switch, the Backend interface).
- Rendering only: nothing here touches the simulation, so multiplayer and determinism are unaffected.
