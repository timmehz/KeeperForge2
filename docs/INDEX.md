# Docs index

## api
- [api/logging-and-config.md](api/logging-and-config.md): KeeperForge2 folder layout, log levels, config.yml and its automatic updating, fatal Error/Critical behavior
- [api/mods.md](api/mods.md): mods folder, game data from mods and Flame packs (data folders, flame_packs), adding creature types and rooms (ModContent.h), rooms and creatures with no code (content.yml), the mod API (ModApi.h: log, hooks, events, game state, shared random number), writing a mod (IMod, KeeperForge2_CreateMod), mod config.yml header
- [api/console-commands.md](api/console-commands.md): commands typed in the launcher's console (cpu, ram, gpu, fps, stats, reset, help) and how each figure is measured
- [api/launcher.md](api/launcher.md): launcher start-up order, game file checks (name, size, SHA-256)

## game
- [game/screen-resolution.md](game/screen-resolution.md): how DK2 picks its resolution, what overflows above 1024x768
- [game/frame-timing-and-screenshots.md](game/frame-timing-and-screenshots.md): game turns vs frames, running while minimized (1 fps, muted), patch.dll vsync, panel text cost and its cache, the pointer in screenshots, screenshot saving
- [game/skirmish-lobby.md](game/skirmish-lobby.md): skirmish player slots, how the local keeper is chosen, text buttons, Swap Keeper, the multiplayer lobby and its Swap Keeper
- [game/mercenary-portal.md](game/mercenary-portal.md): portal creature choice (requirements, weights, cap), our hero room rules and the one-royal-per-keeper rule
- [game/session-options.md](game/session-options.md): settings every player must share, play mode, lobby packed options and how the host's values reach every player, the lobby options window (creature sliders, numbers) and typing the creature counts
- [game/keeper-colors.md](game/keeper-colors.md): keeper colors: the game's player color table (three shades a player), the color boxes beside the skirmish list, the color picker, and claimed floors and wall tops (their textures recolored)
- [game/ray-tracing.md](game/ray-tracing.md): ray traced lighting (ray_tracing): the 32-bit driver question, the card's ray tracing hardware in the renderer process (ray_tracing_hardware), our own compute-shader tracer, ambient occlusion, shadows, reflections, bounce light, and making it lighter (ray_tracing_rate, checkerboard, fewer shadow rays)
- [game/renderer.md](game/renderer.md): our DirectDraw/Direct3D 6 for DirectX 11/12 and Vulkan: what the game calls, the import slots, switching, the borderless window, windowed mode (window_place, edge scrolling off), Windows' pointer over the game, wireframe_key, anti-aliasing (FXAA and SMAA, both our own; MSAA), bump mapping of water and lava, model detail (progressive meshes, model_detail), texture filtering (our own mip levels, anisotropic), texture upscaling (texture_upscale, our own edge-keeping filter on a worker thread), model smoothing (PN triangles, model_smoothing; walls too, wall_smoothing; highlights following them, highlight_bulge), fog of war (terrain 27, its lid, fog_smoothing)
- [game/renderer-process.md](game/renderer-process.md): the 64-bit renderer process (being built; steps 1 to 8 tested, steps 10 to 12 tested: model smoothing and fog shaping, the ray tracer's scene and screenshots' PNG done there; steps 13 and 14 written: textures' conversion and mip levels there, frame pacing): why the game itself stays 32-bit, RemoteBackend and the renderer process, the command ring, the window, falling back, building for x86 and x64, the steps
- [game/cpu-threads.md](game/cpu-threads.md): why the game stays on one CPU thread (patch.dll), the cpu_threads setting, what it can and cannot speed up
- [game/panel-keys.md](game/panel-keys.md): keys for the side panel's tabs, the tab buttons, the interface's key event
- [game/game-fixes.md](game/game-fixes.md): the game's own bugs fixed by Flame/Ember, verified and done here, and the list still to do; LAN address with several adapters, room limit and melee bonus options, the debug heap, crash report names
- [game/game-registry.md](game/game-registry.md): the game's own settings kept in KeeperForge2\game-registry-config.yml instead of the registry (game_registry_file): the six registry calls, the file's format, the first-time copy
- [game/creature-behavior.md](game/creature-behavior.md): creature states, the walk reset after map changes and the make-a-home fix, worker task list and the untagged-tile digging fix
- [game/custom-campaign.md](game/custom-campaign.md): custom campaigns, a design waiting for the owner's OK (Flame's is unfinished): folders, campaign.yml, starting and chaining levels, open questions
- [game/autosave.md](game/autosave.md): autosave every few minutes of play in single player (game turns, not the clock), keeping the last few, the world's save function, the saves folder and the in-game save list, the Save window's two autosave buttons
- [game/possession.md](game/possession.md): the possessed creature's attack (what a melee hit does to each thing), experience and the Training Room's rate, sleep and beds, leaving a creature, followers, the Prison's door and imprisoning, Combat Pit states and pairing, knock out or die; what PossessionActions adds (training hits, bed, chickens, Prison door, pit fights)
- [game/mouse.md](game/mouse.md): the game's DirectInput mouse (set-up, input events, the control keys object, the position object), the mouse from Windows' messages (windows_mouse, from Flame), relative movement in a creature, holding the pointer to the window
- [game/camera-controls.md](game/camera-controls.md): key actions and how they are read, WASD movement, mouse wheel zoom, middle click camera reset (camera fields, the smooth view move)
- [game/coop-campaign.md](game/coop-campaign.md): campaign levels over multiplayer: shared keeper, Good player and second keeper parts, campaign rules, scripted camera sync, lobby rows, what is not done yet
- [game/steam-multiplayer.md](game/steam-multiplayer.md): the game's UDP network library, the packet log (log_level trace), Steam lobby and invites, carrying the game's packets over Steam, public lobbies (hosted games listed in the session list), lobby passwords, the creator's rainbow name, friends' gold names, lobby chat join/leave notices
- [game/creatures.md](game/creatures.md): every creature type: id, code name, how it is known, where the game keeps creature data
- [game/creature-types.md](game/creature-types.md): a creature type's record in a creature list (Creatures.kwd or a level's own): fields, flags, the record size the game reads, fixed tables that limit types past 46
- [game/creature-spells.md](game/creature-spells.md): creatures with up to a hundred spells in pages, own spells and special abilities changed (mods' AddPowers, content.yml, creature_spell_limit): how the game keeps three, the AI's choice, choosing them while possessing
- [game/effects.md](game/effects.md): creature spells, shots, effects and particles mods add: the four lists and their records, how they name each other, why the game has no limit of types, how many can be alive at once
- [game/room-meshes.md](game/room-meshes.md): how a room's look is made: the ten pieces of a room, Meshes.WAD and its packing, the mesh file (KMF) format, textures as loose PNG files, the room's objects, giving a mod room art of its own
- [game/rooms.md](game/rooms.md): every room type: id, code name
- [game/room-types.md](game/room-types.md): room and terrain records, the per-type handler table, panel and availability, the game settings' room list, the room button's right click: research and plan for custom rooms
- [game/good-player-in-game.md](game/good-player-in-game.md): Good player tick, workers (Workers row, Dwarf), Create Imp spell data and casting, per-player spell states, text lookup
- [game/level-files.md](game/level-files.md): the level file format: sections, a level's file list, the map's tiles, a level's own creature list, shared lists, saved copies and the check over all stock levels
- [game/sound.md](game/sound.md): the game's sound system (category lookup, play, handles, commands) and the sound log (log_level debug)
- [game/mod-textures.md](game/mod-textures.md): mods drawing over the game's textures as they load (IModTextures): the texture handle, its load and the paint into the texture cache, the stock texture names (floors, walls, tops, Imp, Dwarf), the Christmas mod's snow
- [game/mod-meshes.md](game/mod-meshes.md): parts mods add to the game's meshes (IModMeshes, Santa hats): made at start from the player's own files, the animated mesh format (keys, tables, blending), finding a creature's head in every file, always bright and glowing parts (material flags), the reinforced wall's mesh and the Christmas lights, meshes drawn on tiles (OnTile, snow drifts), a whole new model for a creature (Horny as Santa)
- [game/mod-objects.md](game/mod-objects.md): object types mods add (IModContent::Objects, snowmen): the game's object list and type table, making an object, what a copied type keeps
- [game/trap-types.md](game/trap-types.md): a trap type's record (Traps.kwd), how a trap is placed, made and finished, traps mods add (IModContent::Traps, the Firepit), fire, poison, giving gold
- [game/creature-sliding.md](game/creature-sliding.md): a moving thing's speed and friction, how a creature is made to glide without walking (IModGame::SlideCreature), the Christmas mod's ice
- [game/tile-texts.md](game/tile-texts.md): the name beside the cursor and the text bar's line for what is under the hand, changing them for a tile (IModEvents::OnTileText)
- [game/level-editor.md](game/level-editor.md): in-game editor: stages, Single Player menu buttons and its click handler, holding the simulation, restarting a level in place, level files and sections, changing tiles at run time, how the hand's box is drawn and the action point outlines, the Rooms tab order and placing whole Hero Gates, what is still to find

## symbols
- [symbols/DKII-DX-addresses.md](symbols/DKII-DX-addresses.md): addresses the runtime uses

## port
- [flame-port.md](flame-port.md): every Flame fix, feature and tool, what KeeperForge2 already has, how each is ported (hooks, not Flame's rebuilt game functions), and the order

## log
- [research-log.md](research-log.md): findings and dead ends
