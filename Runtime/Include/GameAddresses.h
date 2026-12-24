#pragma once
#include <cstdint>
#include "Memory.h"
// Addresses inside DKII-DX.exe (v1.70, the GOG/Steam DX build). All verified against our Ghidra export.
// They are virtual addresses for the default image base; use Game::Resolve() to get the live address.
// See docs/symbols/DKII-DX-addresses.md for what each one is.
namespace KeeperForge2::Game {
	constexpr std::uintptr_t ImageBase = 0x00400000;
	inline std::uintptr_t Resolve(std::uintptr_t virtualAddress) { return Memory::GetModuleBase() + (virtualAddress - ImageBase); }
	namespace Address {
		// Video settings (inside the global resources object)
		constexpr std::uintptr_t VideoDisplayWidth = 0x00759A7C;
		constexpr std::uintptr_t VideoDisplayHeight = 0x00759A80;
		constexpr std::uintptr_t VideoBitDepth = 0x00759A84;
		// Graphics devices found at startup, each with the display modes DirectDraw reported for it
		constexpr std::uintptr_t GameObject = 0x00756EE8;
		constexpr std::uintptr_t DisplayDeviceCount = 0x00758048;
		constexpr std::uintptr_t DisplayDevices = 0x00758050;
		// EnumDisplayModes callback that appends a mode to a device's list: stdcall (DDSURFACEDESC*, device index)
		constexpr std::uintptr_t DisplayModeCallback = 0x00557A10;
		// Sets the in-game screen mode from the video settings. One stack argument, ret 4.
		constexpr std::uintptr_t EnterGameScreen = 0x00525D30;
		// Engine heap: cdecl void* alloc(int size) and cdecl void free(void* block)
		constexpr std::uintptr_t EngineHeapAlloc = 0x0057CEB0;
		constexpr std::uintptr_t EngineHeapFree = 0x0057D0B0;
		// The engine heap allocation of a texture buffer (inside 0x590580: width * height * bytes per texel, row size in
		// EDI at the call). Bump-map making (0x591820) writes one row past such a buffer.
		constexpr std::uintptr_t TextureBufferAlloc = 0x005905D8;
		constexpr std::uintptr_t EngineHeapChunkCount = 0x00765B08;
		constexpr std::uintptr_t EngineHeapTotalSize = 0x00765B14;
		constexpr std::uintptr_t EngineHeapChunkBuffers = 0x00765DA0;
		// GUI view tile table (128x32 tiles, 140 inline slots)
		constexpr std::uintptr_t GuiViewTileWrite = 0x0042C8A2;
		constexpr std::uintptr_t GuiViewTileRead = 0x0042CE95;
		constexpr std::uintptr_t GuiViewTileReadSecond = 0x0042CF82;
		// GUI manager conversions between the 2560x1920 layout space and screen pixels (all thiscall, return out)
		constexpr std::uintptr_t GuiBoxToScreen = 0x0052C630;
		constexpr std::uintptr_t GuiPointToScreen = 0x0052C5A0;
		constexpr std::uintptr_t GuiPointToLayout = 0x0052C5F0;
		constexpr std::uintptr_t GuiMouseToLayout = 0x0052C560;
		// GUI windows: build a manager's windows from a table (thiscall (table, owner), ret 8), and a window's layout
		// rectangle and child origin (both thiscall (int* box) returning box, ret 4)
		constexpr std::uintptr_t GuiCreateElements = 0x0052B8F0;
		constexpr std::uintptr_t GuiWindowRect = 0x0052CDC0;
		constexpr std::uintptr_t GuiWindowOrigin = 0x0052CE50;
		// Draws a manager's windows: thiscall (owner), ret 4. The front end calls it from 0x5334C0 after filling in
		// its frame description; the in-game GUI from 0x419F9A.
		constexpr std::uintptr_t GuiRenderWindows = 0x0052BBD0;
		// The front end's 2D pass: fastcall (front end). Fills in the frame description, draws the windows, then
		// window 0x2F's elements (0x547C20).
		constexpr std::uintptr_t FrontEndDraw2D = 0x005334C0;
		// The front end's mouse handler: cdecl (int, int, x, y, front end), screen pixels. It tests slider-type
		// buttons (+0x73 == 8) against their converted boxes itself, and passes the position on to GuiClick.
		constexpr std::uintptr_t FrontEndMouseEvent = 0x0052FBF0;
		// Menu button handlers that test the stored mouse (front end + 0x30FF0, the menu manager's +0xAC) against
		// converted boxes themselves: cdecl (button, front end). List box, horizontal slider, vertical slider.
		constexpr std::uintptr_t MenuListHover = 0x00530440;
		constexpr std::uintptr_t MenuSliderHover = 0x005501F0;
		constexpr std::uintptr_t MenuScrollBarHover = 0x005507E0;
		// DirectDraw copy of one surface onto another: cdecl (int* result, destination, x, y, source, source rect,
		// flags). The loading and title screens use it, and so do menu sliders, previews and small-font text.
		constexpr std::uintptr_t BlitSurface = 0x005B57F0;
		// Mouse pointer drawer (its own thread draws the pointer straight onto the screen): the instance
		// (0x5DBE10 returns it). Its draw-to-surface code is 0x5DC860.
		constexpr std::uintptr_t CursorDrawer = 0x0079F638;
		// The full-screen back buffer surface (what the screenshot reads), and the window's surface in windowed mode:
		// thiscall () on game object + 0xEC9
		constexpr std::uintptr_t BackBufferSurface = 0x0079D364;
		constexpr std::uintptr_t WindowScreenSurface = 0x005565E0;
		// Binds the surface 2D drawing and text go to: cdecl (frame description*). It stores the description at
		// CurrentDrawSurface and caches its pixel pointer.
		constexpr std::uintptr_t SetDrawSurface = 0x005B3710;
		constexpr std::uintptr_t CurrentDrawSurface = 0x0079D060;
		// The in-game window table passed to GuiCreateElements (the main menu uses 0x6AE4E0)
		constexpr std::uintptr_t GameWindowTable = 0x00693EF8;
		// The options menu's Save window (id 0x18, 0x44 bytes; buttons at + 0x3E: title, list, name, Continue, Back), and the
		// font its text buttons (0x428A30) use for a button that is not the window's chosen one.
		constexpr std::uintptr_t SaveWindowConfig = 0x00696C78;
		constexpr std::uintptr_t SaveWindowButtons = 0x00694A28;
		constexpr std::uintptr_t OptionsButtonFont = 0x00741370;
		// Minimap "N" (north) sprite, drawn at a fixed pixel size: "mov eax, 8" (width and height), "sub ecx, 6" (y nudge)
		// and "sub eax, 3" (x nudge)
		constexpr std::uintptr_t MinimapNorthSize = 0x0041EE7D;
		constexpr std::uintptr_t MinimapNorthNudgeY = 0x0041EF2C;
		constexpr std::uintptr_t MinimapNorthNudgeX = 0x0041EF39;
		// Icons of the things held in the hand, drawn next to the cursor (0x40D450, from 0x40CFE0): "mov eax, 0x20"
		// size (32 = 1:1) for each icon and for the "more" icon, and their offsets from the cursor in pixels, 9
		// (x, y) int pairs filled in at startup by 0x40AA40 (two rows of four on a 32 pixel grid, then the "more" icon).
		constexpr std::uintptr_t HandIconSize = 0x0040D4FA;
		constexpr std::uintptr_t HandMoreIconSize = 0x0040D206;
		constexpr std::uintptr_t HandIconOffsets = 0x006CE910;
		// The icon of what the cursor will place or cast (room, spell, trap...), drawn next to the cursor
		// (0x40CB?? and 0x40D310): more "mov eax, 0x20" icon sizes, and "lea edi,[edx+0x1e]" / "lea ebx,[ecx+0xa]"
		// placing the number drawn beside it (8-bit offsets)
		constexpr std::uintptr_t CursorIconSize = 0x0040CE27;
		constexpr std::uintptr_t CursorIconSizeOther = 0x0040CF44;
		constexpr std::uintptr_t CursorIconSizeThird = 0x0040D3D2;
		constexpr std::uintptr_t CursorIconTextOffsetX = 0x0040CE67;
		constexpr std::uintptr_t CursorIconTextOffsetY = 0x0040CE6A;
		// The in-game Define Keys list (0x42A9F0) draws each row's columns at fixed pixels whatever the screen size: the
		// action at 0, the modifier at "push 200", the key at "push 300".
		constexpr std::uintptr_t DefineKeysModifierColumn = 0x0042ACDD;
		constexpr std::uintptr_t DefineKeysKeyColumn = 0x0042AD40;
		// Draws (and updates) one icon that flies to the notification bar with a sparkle trail, thiscall (icon,
		// engine, x, y) ret 0xC. Called from 0x42C390 for the up to four in the player interface (the first at
		// interface + 0x4C6E). Size is a float at icon + 0x18 (0.75 or 0, set by 0x42BC70 / 0x42BE90), blending to
		// + 0x1C; the mesh is drawn at size * 512 (0x579A10).
		constexpr std::uintptr_t FlyingIconDraw = 0x0042F040;
		// GUI hit tests that convert the mouse inline (x*2560/width, y*1920/height with the game object's size):
		// thiscall int () using the manager's stored mouse, and thiscall int (x, y, a, b), ret 0x10
		constexpr std::uintptr_t GuiHoverTest = 0x0052BFC0;
		constexpr std::uintptr_t GuiClick = 0x0052C0A0;
		// Main menu screen mode: "push 480" then "push 640"
		constexpr std::uintptr_t MenuScreenHeightPush = 0x0052F21B;
		constexpr std::uintptr_t MenuScreenWidthPush = 0x0052F220;
		// Game object screen size (game object + 0x4 / + 0x8)
		constexpr std::uintptr_t GameScreenWidth = 0x00756EEC;
		constexpr std::uintptr_t GameScreenHeight = 0x00756EF0;
		// In-game font setup: cdecl int (int screenWidth), and its size table: cdecl id (int size, int screenWidth)
		constexpr std::uintptr_t InGameFontSetup = 0x005534D0;
		constexpr std::uintptr_t InGameFontId = 0x00553690;
		// Font lookup by id: thiscall (int* status, font** slot, int id) on the language object, ret 0xC
		constexpr std::uintptr_t ResolveFont = 0x0062DFF0;
		constexpr std::uintptr_t LanguageObject = 0x007410C0;
		// Global font slots filled once at startup by fixed id (0x44A = 16 px, 0x44B = 18 px, 0x44E = 24 px)
		constexpr std::uintptr_t FontSlotInGame16 = 0x00741578;
		constexpr std::uintptr_t FontSlotInGame18 = 0x0074157C;
		constexpr std::uintptr_t FontSlotInGame24 = 0x00741584;
		// Loading screen: thiscall void (world), loads "LoadingScreen\LoadingScreen%dx%d" and BltFasts it at 0,0
		constexpr std::uintptr_t ShowLoadingScreen = 0x00511020;
		constexpr std::uintptr_t LoadingScreenBlitFront = 0x00511118;
		constexpr std::uintptr_t LoadingScreenBlitBack = 0x00511139;
		// Main menu version text renderer "V%lu.%lu": cdecl (button, menu); version numbers it prints
		constexpr std::uintptr_t MenuRenderVersion = 0x00537E10;
		constexpr std::uintptr_t GameVersionMajor = 0x006BC430;
		constexpr std::uintptr_t GameVersionMinor = 0x006BC434;
		// The creature panel's tall Imp picture's render, cdecl (button, panel): by the panel's view (+ 0x124, 0 to 3) it sets the
		// button's picture (+ 0x2C) to 0x9E to 0xA1 (gui\tabs\t-cp-total, -jobs, -fights, -moods) and draws it with the
		// generic picture render 0x4129E0; a view above 3 draws nothing (Flame's layout: the button at 368, 12, 64 by 264).
		constexpr std::uintptr_t PanelTallPictureRender = 0x004177D0;
		// A button's layout box: thiscall (int* box), ret 4
		constexpr std::uintptr_t GuiButtonRect = 0x00528570;
		// Text drawing as the version renderer does it: a text drawer object (thiscall constructor/destructor), its
		// alignment setters (thiscall (int* status, int align)), its draw (thiscall (int* status, int* box, text,
		// font, flags), ret 0x14), the text conversion (cdecl (const wchar_t*, out, size)) and the font it uses
		constexpr std::uintptr_t TextDrawerConstruct = 0x0062C8F0;
		constexpr std::uintptr_t TextDrawerDestruct = 0x0062C9B0;
		constexpr std::uintptr_t TextDrawerAlignHorizontal = 0x0062CA70;
		constexpr std::uintptr_t TextDrawerAlignVertical = 0x0062CA00;
		constexpr std::uintptr_t TextDrawerDraw = 0x0062CAE0;
		constexpr std::uintptr_t ConvertText = 0x00553B20;
		constexpr std::uintptr_t VersionFont = 0x007413C0;
		// Startup title screen (0x5340F0): the same BltFast-based copy of the "TitleScreen\TitleScreen" image at 0,0
		constexpr std::uintptr_t TitleScreenBlit = 0x005341A9;
		// Its wait: "call 0x5B5E90 (time in ms); mov esi, eax; add esi, 10000", then a loop calling it again until the
		// time is past (0x5341D8 to 0x5341F6, 0x1F bytes, no messages, no sleep); 0x5341F7 goes on.
		constexpr std::uintptr_t TitleScreenWait = 0x005341D8;
		constexpr std::uintptr_t TitleScreenWaitDone = 0x005341F7;
		// The game's clock in milliseconds, cdecl (no arguments).
		constexpr std::uintptr_t GameTimeMs = 0x005B5E90;
		// Shows the finished frame (thiscall on the game object, no arguments); called once per frame
		constexpr std::uintptr_t PresentFrame = 0x005587F0;
		// GUI views (panels' text surfaces, made of 128x32 tiles): put text into a view, thiscall (view, x, y, text,
		// color*, alignment, clear first, font by value, upload), ret 0x70; and draw a view onto the screen,
		// thiscall (view, x, y, flags), ret 0x10
		constexpr std::uintptr_t GuiViewText = 0x0042CB60;
		constexpr std::uintptr_t GuiViewDraw = 0x0042CEE0;
		// Uploads all of a GUI view's 128x32 tiles: thiscall (view), ret 4 (called by GuiViewText when asked to)
		constexpr std::uintptr_t GuiViewUpload = 0x0042CDF0;
		// Clears a whole GUI view: thiscall (view, patterned), ret 8 (patterned: 0x42C9B0's fill, else zeros)
		constexpr std::uintptr_t GuiViewClear = 0x0042CA70;
		// Destructor of the font object GuiViewText takes by value: thiscall ()
		constexpr std::uintptr_t TextFontDestroy = 0x0062C2B0;
		// Screenshot: "%s\SHOT%04d.BMP" name pattern, and the BMP writer it is saved with:
		// thiscall (int* status, const char* fileName, surface description, palette), ret 0x10
		constexpr std::uintptr_t ScreenshotNamePattern = 0x006BC66C;
		// Pointer to the screenshot folder's name, and the "SCRSHOTS" text it points at. The screenshot code
		// (0x558A93 on) reads the name through the pointer every time: folder check, create, file name.
		constexpr std::uintptr_t ScreenshotFolderName = 0x0066F338;
		constexpr std::uintptr_t ScreenshotFolderText = 0x006BC5C8;
		// Takes the screenshot: thiscall int () on the game object, called from the main loop (0x52594B, 0x52596B)
		constexpr std::uintptr_t TakeScreenshot = 0x00558A40;
		// Plays a .tgq video: thiscall void (const char* path), ret 4
		constexpr std::uintptr_t PlayMovie = 0x0053BCD0;
		// The video player's settings block, filled by PlayMovie (flags) and by the player from the film's header (size)
		constexpr std::uintptr_t VideoPlayerConfig = 0x0073EDC8;
		// Focus events while a video plays. The game's window messages go through 0x558C70, which on WM_ACTIVATE,
		// WM_ACTIVATEAPP and WM_NCACTIVATE calls every handler in its list (0x757D71, 8 entries, contexts 0x20 after) as
		// cdecl (event, 0, 0, context): event 0 when the low word of wParam is not 0 (focus coming), 1 when it is (focus
		// lost). A screen mode change calls them with 2 (0x5582FA). PlayMovie adds VideoFocusHandler for as long as it
		// plays: on 0 and on 1 alike it calls VideoTogglePause (cdecl (player), the player at VideoPlayer), which swaps
		// the player's state (+ 0x9C, InterlockedExchange) between 3 playing and 4 paused and stops or plays its sound
		// buffer (+ 0x5C) [verified in the assembly].
		constexpr std::uintptr_t VideoFocusHandler = 0x0053C2E0;
		constexpr std::uintptr_t VideoTogglePause = 0x005A8FF0;
		constexpr std::uintptr_t VideoPlayer = 0x0073F594;
		constexpr std::uintptr_t WriteBitmapFile = 0x005BA650;
		// Screen setup: thiscall int (width, height, bit depth, windowed, two flags) on the game object, ret 0x18
		constexpr std::uintptr_t SetScreenMode = 0x005581B0;
		// "mov [esp+x], 0x140000": the camera focal length (320.0 in 20.12 fixed point) for the player camera and for
		// camera paths. The immediate is the last 4 bytes of each 8-byte instruction.
		constexpr std::uintptr_t PlayerCameraFocal = 0x00598D26;
		constexpr std::uintptr_t PathCameraFocal = 0x0044DA05;
		// "mov eax, [screen width]": the player camera's distance is divided by the screen width, so it moves closer
		// (with a wider angle) the wider the screen is.
		constexpr std::uintptr_t PlayerCameraDistanceWidth = 0x00598CDD;
		// "push 0x18" texture page count passed to the surface cache setup
		constexpr std::uintptr_t SurfaceCachePageCount = 0x00592FAC;
		// The surface cache setup that push feeds (its only caller, at 0x592FB9): thiscall (cache, 0x792D98, page count)
		// ret 8. It makes the 256x256 pages one by one into a linked list; nothing in it is sized by the count.
		constexpr std::uintptr_t SurfaceCacheSetup = 0x00592DB0;
		// That count and setup are only for software rendering. With Direct3D the engine instead makes a pool of 128x128
		// device textures with 0x592BD0 (thiscall (pool, format, minimum, count)), called here with "push 0x200" (512, a
		// 32-bit operand) and "push 0x20": the world's textures and every GUI view tile share it.
		constexpr std::uintptr_t DeviceTextureCountPush = 0x00593247;
		// Skirmish screen (front end window 9): its window config (button list pointer at +0x3E) and button list
		// (0x50 byte entries ending with id -1)
		constexpr std::uintptr_t SkirmishWindowConfig = 0x006AD6A0;
		// The game's import table entries for ddraw.dll's DirectDrawCreate and DirectDrawEnumerateA (patch.dll's on the
		// GOG/Steam release); every call to them goes through these.
		constexpr std::uintptr_t DirectDrawCreateImport = 0x0066C020;
		constexpr std::uintptr_t DirectDrawEnumerateImport = 0x0066C024;
		// The game's DirectDraw (IDirectDraw*), made once at the first screen setup; 0 until then
		constexpr std::uintptr_t GameDirectDraw = 0x0079D3D0;
		constexpr std::uintptr_t SkirmishButtons = 0x006ADD10;
		// Single Player menu (front end window 2): its window config and button list
		constexpr std::uintptr_t SinglePlayerWindowConfig = 0x006AD658;
		constexpr std::uintptr_t SinglePlayerButtons = 0x006ADAE0;
		// Lifts the fog from the whole map and refreshes it, fastcall (map). Level setup calls it for a map revealed in the
		// lobby.
		constexpr std::uintptr_t MapRevealAll = 0x00451EF0;
		// A game text by id, cdecl (id). Returns the text in the game's own drawing format.
		constexpr std::uintptr_t TextById = 0x00553A60;
		// What TextById calls: the text manager's lookup, thiscall (manager, id) ret 4, which gives 0 for an id at or past the
		// manager's count (manager + 8); and the game's text manager (a pointer at this address, which TextById passes).
		// An entry is a word (1, and the text's length with its zero in bits 8 and up), the text, zeros to a whole word and
		// a zero word; the lookup gives the text's address (entry + 4), or 0 when the type or the end word is wrong. Only
		// ModTexts hooks it (GoodPlayer's Create Dwarf names are its filter): HookManager takes one hook per address.
		constexpr std::uintptr_t TextLookup = 0x0062D960;
		constexpr std::uintptr_t TextManager = 0x00741550;
		// The other reader of the text manager's table: formats a text with its arguments, thiscall (manager, formatter, id,
		// arguments) ret 0xC. It takes the entry at [manager + 0xC] + id * 4 with no check of the id, then walks its parts
		// (a word each: the type in the low byte, 0 the end, 1 a text of the length in bits 8 and up).
		constexpr std::uintptr_t TextFormat = 0x0062D6F0;
		// Milliseconds into the current game turn, thiscall (communication). Drawing's blend between turns comes from it.
		constexpr std::uintptr_t TimeIntoTurn = 0x00521C80;
		// The player interface's left and right clicks on the world, thiscall (interface, pressed, what is under the hand),
		// ret 8. The mouse handler 0x406530 only calls them when the click is not on a panel or a menu.
		constexpr std::uintptr_t InterfaceWorldLeftClick = 0x004075E0;
		constexpr std::uintptr_t InterfaceWorldRightClick = 0x00408EE0;
		// A view's making, thiscall (interface, width, height, 0x20, name, view), ret 0x14, and the freeing of its pixels, thiscall
		// (interface, view), ret 4. The game frees all of its views in 0x419C00, fastcall (interface), when the screen changes or the level ends.
		constexpr std::uintptr_t GuiViewCreate = 0x0042C7D0;
		constexpr std::uintptr_t GuiViewFree = 0x0042C980;
		constexpr std::uintptr_t InterfaceReleaseViews = 0x00419C00;
		// A window by id, thiscall (manager, id), ret 4. Opens or closes the side panel, cdecl (0, 0, interface).
		constexpr std::uintptr_t GuiWindowById = 0x0052C540;
		// The side panel's tabs laid out (WidescreenGui, docs/game/screen-resolution.md): the only call of PanelWindowsLayout (below), the
		// width the tabs share in it (`mov eax, 1800`), and one tab's buttons, thiscall (interface, window id) ret 4.
		constexpr std::uintptr_t PanelWindowsLayoutCall = 0x00416FEB;
		constexpr std::uintptr_t PanelSharedWidth = 0x0041735E;
		constexpr std::uintptr_t PanelButtonsLayout = 0x00417470;
		constexpr std::uintptr_t PanelOpenOrClose = 0x004167D0;
		// The interface's mouse button handler, cdecl (button 0xF0 left 0xF1 right, pressed, x, y, interface).
		constexpr std::uintptr_t InterfaceMouseEvent = 0x00406530;
		// Draws the in-game interface, its windows and text, once each frame in every play mode, fastcall (interface). (The
		// chat lines' 0x409F30 is only called in multiplayer, from 0x404034.)
		constexpr std::uintptr_t InterfaceDraw = 0x00419DF0;
		// Wide text into a view: the same arguments as GuiViewText, which it calls. The font the chat lines and options
		// menu use, and a font's copy, thiscall (to, from), ret 4. Where the mouse is on the screen, cdecl () returning
		// { x, y }.
		constexpr std::uintptr_t GuiViewTextWide = 0x0042CAB0;
		constexpr std::uintptr_t ViewTextFont = 0x00741320;
		constexpr std::uintptr_t TextFontCopy = 0x0062C2D0;
		constexpr std::uintptr_t MouseOnScreen = 0x005B2BA0;
		// The neutral player's tag.
		constexpr std::uintptr_t NeutralPlayerTag = 0x006F2548;
		// Changing a tile, as a level script does (case 0x16 of 0x518AD0). Map: set a tile, thiscall (map, x, y, terrain,
		// owner's tag, 1, 1). World's rooms (world + 0x9BE): before and after taking a tile out of its room, thiscall (x, y,
		// x, y); before and after adding one, thiscall (room type, owner's tag, x, y, x, y). Player: take a tile out of its
		// room, thiscall (x, y, 0); add one to a room, thiscall (x, y, room type, game turn, 1, 1, 8). World: the room type a
		// room's terrain is for, thiscall (terrain).
		constexpr std::uintptr_t MapSetTile = 0x0044FC40;
		constexpr std::uintptr_t RoomsBeforeRemoveTile = 0x004F0840;
		constexpr std::uintptr_t RoomsAfterRemoveTile = 0x004F09B0;
		constexpr std::uintptr_t RoomsBeforeAddTile = 0x004F0390;
		constexpr std::uintptr_t RoomsAfterAddTile = 0x004F04F0;
		constexpr std::uintptr_t PlayerRemoveRoomTile = 0x004C5DB0;
		constexpr std::uintptr_t PlayerAddRoomTile = 0x004C5C30;
		// What the game runs after it changes a tile's terrain (digging, reinforcing: 0x453221, 0x4533C0), thiscall (world +
		// WorldRooms, x, y) ret 8. For each room on a tile beside it: takes its wall pieces off (0x4F0D70), works out its walls
		// (0x4ECEB0), clears every object it placed itself (0x4E6BC0) and places them again (0x4EF5E0, 0x4EF1F0, 0x4EDFC0), then puts
		// the wall pieces back (0x4F0E30). MapSetTile alone does none of this.
		constexpr std::uintptr_t RoomsRefreshAround = 0x004ECDB0;
		// Places a room's own objects (Hatchery pens and the like) for the whole room, thiscall (world + WorldRooms, room) ret 4,
		// after 0x4E6BC0 has cleared them; every caller does both. Rooms of type 4, 9, 10, 11, 13, 14, 15 and 26 go to their own
		// placer (0x4DE220 for a Hatchery), which takes the first tiles of the room's chain that fit; then objects one per middle
		// tile, seeded by the tile's x and y. *(this + 6) is the object whose vtable + 0x1D8 gives a tile by x, y [verified].
		constexpr std::uintptr_t RoomsPlaceObjects = 0x004EDFC0;
		// After setting a 3x1 hero gate's direction (room + RoomGateDirection, 0 to 3), the room record's maker (0x521420, for
		// terrain 37 only: record + 0xE 0, 2, 4, 6 give 0 to 3, odd ones nothing) runs this, thiscall (world + WorldRooms, room)
		// ret 4; it walks the room's tile chain. The maker does nothing for 2x2 and Final gates, which are built from their tiles.
		constexpr std::uintptr_t RoomsApplyGateDirection = 0x004EF6C0;
		// A Dungeon Heart room's own objects, thiscall (heart room, health percent) ret 4: clears the room's objects (0x4E6BC0),
		// then walks its tile chain and on the 13th tile (the middle of a 5x5 built row by row) makes the heart (object 13) with
		// that health, its three rings (88) and its Arches (86), and on the 8th, 17th and 19th object 94. Level load runs it from
		// the heart's room record (the record maker 0x521420, terrain 14); a heart built from tiles alone has none of them.
		constexpr std::uintptr_t HeartMakeObjects = 0x004DB700;
		// Clears every object a room holds (its list at room + 0xE): each is taken off the list and destroyed (0x4B7B10). fastcall
		// (room), nothing on the stack. The refresh and HeartMakeObjects run it before placing objects again.
		constexpr std::uintptr_t RoomClearObjects = 0x004E6BC0;
		// What each room type does: 26 entries of RoomHandlerEntrySize bytes from type 1 (type byte, six function pointers, four
		// dwords). Read at these twelve places, each "cmp al, 0x1A; ja" at - 0x10 and "lea eax, [eax + ecx*8 + 0x6A1E9F]" (or edx) here
		// (type * 0x29 + 0x6A1E9F); a type past 26 gets no entry. docs/game/room-types.md.
		constexpr std::uintptr_t RoomHandlerTable = 0x006A1EC8;
		constexpr std::uintptr_t RoomHandlerSites[] = { 0x004E39EA, 0x004E3E00, 0x004E44BE, 0x004E4B23, 0x004E585A, 0x004E6CAC, 0x004E6CEC,
			0x004E6D2C, 0x004E9003, 0x004E905D, 0x004E3993, 0x004E8F48 };
		// A player's state for a room type (1 not available), thiscall (player, type) ret 4; the side panel's Rooms tab asks it.
		constexpr std::uintptr_t PlayerRoomAvailability = 0x004BAB20;
		// Whether a Library (room in EBX here) has room for another book, 0x4E11A0: books kept in it against twice its Book Cases
		// (object 64). Here "test eax, eax; jz LibraryBooksCounted; mov cl, 64" before the loop over its objects.
		constexpr std::uintptr_t LibraryBookCases = 0x004E11F4;
		constexpr std::uintptr_t LibraryBookCasesLoop = 0x004E11FA;
		constexpr std::uintptr_t LibraryBooksCounted = 0x004E1217;
		// The level's drawing (0x43B220) takes the tag of the thing lit up under the hand from the bridge (ESI, + 0x34): "mov bx, [esi +
		// 0x34]; mov dword [esp + 0x9C], 4", 15 bytes, then draws it with no check that there is one or that it has a picture yet.
		constexpr std::uintptr_t DrawLitThing = 0x0043BE40;
		// Further on, the lit thing's highlight is set with 0x4B45B0 (thing + 0x44; look, 0, also see-through parts): "mov eax, [look]",
		// 5 bytes, with the thing in EDI and the last argument in ECX (1 only for one door and one trap type).
		constexpr std::uintptr_t DrawLitThingLook = 0x0043BF1F;
		// The line about a room in the panel's text bar, thiscall (room, wide text of 0x200 characters) ret 4, in its vtable at + 8: a
		// text for each room type with the name written in it, and "owned" from PlayerRoomCount; another player's room has one for all.
		constexpr std::uintptr_t RoomTextLine = 0x004E9250;
		// A room object's vtable (every room of the world's array has it at + 0; its constructor 0x4E3790 sets it).
		constexpr std::uintptr_t RoomVtable = 0x0066DB7C;
		// Every comparison of a room type at room + 0x18 directly followed by a conditional jump: "cmp byte [reg + 0x18], imm8"
		// (80 /7), "cmp byte [reg + 0x18], r8" (38) or "cmp r8, byte [reg + 0x18]" (3A), with a jcc (7x or 0F 8x) right after;
		// the PNG loader's left out. Found by a script over the listing (docs/game/room-types.md, "Step 5").
		constexpr std::uintptr_t RoomTypeComparisons[] = {
			0x004059E4, 0x00407490, 0x00408A64, 0x00408B2D, 0x00409A9E, 0x0040BA28, 0x0040BAFE, 0x0040BF4C,
			0x0041172B, 0x00411837, 0x00415F5F, 0x00415F89, 0x00415FC9, 0x00416007, 0x00416BCE, 0x0041D1D5,
			0x00422FF4, 0x0042DC28, 0x004449D2, 0x00454082, 0x0045731A, 0x004583ED, 0x00459A7A, 0x00459B94,
			0x0045DA3E, 0x0045E352, 0x00460BC8, 0x00462881, 0x0046344C, 0x004679B3, 0x00467C4F, 0x004682CE,
			0x004684A5, 0x0046BE72, 0x0046BFBF, 0x0046E99B, 0x00475336, 0x0047AF8D, 0x0047B16D, 0x0047B56E,
			0x0047B947, 0x00480C9F, 0x00489257, 0x00489346, 0x0049BF1E, 0x004ADE78, 0x004B1130, 0x004B1688,
			0x004BFB0C, 0x004C5FE8, 0x004C647B, 0x004C64CE, 0x004C687D, 0x004C68D9, 0x004C695A, 0x004C6D0D,
			0x004C6D70, 0x004C6DE8, 0x004C6E88, 0x004C6EC8, 0x004C8038, 0x004C809A, 0x004D7645, 0x004D7709,
			0x004D790C, 0x004D855B, 0x004D873F, 0x004D88C3, 0x004D8A83, 0x004DB1D6, 0x004DB9B3, 0x004DBEDF,
			0x004DC05E, 0x004DC074, 0x004DC1AF, 0x004DC779, 0x004DC79A, 0x004DC91E, 0x004DDCC4, 0x004DED3D,
			0x004DEE75, 0x004E04BB, 0x004E066B, 0x004E2557, 0x004E2713, 0x004E3123, 0x004E4616, 0x004E5C4A,
			0x004E5CCD, 0x004E5E0A, 0x004E6386, 0x004E8ADB, 0x004EE0E1, 0x004F1A73, 0x004F1C05, 0x004F29D5,
			0x004F2AEE, 0x004F2BCE, 0x004F2D82, 0x004F35B3, 0x004F3745, 0x004F39A8, 0x004F3CB2, 0x004F3F1B,
			0x004F4040, 0x004F4352, 0x004F43DF, 0x004F46A9, 0x004F4700, 0x004F6254, 0x004F6405, 0x004FCAF2,
			0x004FCB0B, 0x004FCB10, 0x0051443E,
		};
		// Of those, the ones left exact (an added room is not taken for its original there): the side panel's room button
		// right-click (0x415F00, thiscall (panel button, room type), also from the keyboard handler at 0x405C76), which
		// moves the view to the player's next room of the button's type, so it cycles only rooms of that very type.
		constexpr std::uintptr_t RoomTypeComparisonsExact[] = { 0x00415F5F, 0x00415F89, 0x00415FC9, 0x00416007 };
		// Where the game takes a room's type into a register, "mov r8, [reg + 0x18]" (8A), to switch over it or compare it there:
		// what a room does, is drawn as or is searched for. Nothing jumps between it and the next instructions (to 5 bytes and
		// more). Left out of the 141 such reads: other things than rooms, the handler table's, and those that use the type as it
		// is (tiles joined into a room, the interface's and scripts' messages, the room's own dump and sum). room-types.md.
		constexpr std::uintptr_t RoomTypeReads[] = {
			0x00404879, 0x00443F7A, 0x00444886, 0x00444F74, 0x00450CCE, 0x004539FD, 0x00453A37, 0x00453C46,
			0x0045413D, 0x004545EF, 0x00454660, 0x004546F5, 0x00455CB7, 0x00457050, 0x00457163, 0x00464446,
			0x00466B01, 0x00467E61, 0x0046808E, 0x004681E2, 0x0046C2C2, 0x0046C48C, 0x0046F018, 0x0046F28C,
			0x004723CC, 0x00480A66, 0x00480AAC, 0x004892DC, 0x0048B982, 0x004A1310, 0x004A473E, 0x004B1403,
			0x004B14E5, 0x004B2F7E, 0x004B9F71, 0x004BA4F1, 0x004BA69B, 0x004BF634, 0x004C3B80, 0x004C6038,
			0x004C6216, 0x004C6309, 0x004C6413, 0x004C653B, 0x004C6642, 0x004C6782, 0x004C6A2D, 0x004C6B14,
			0x004DA826, 0x004DAAB2, 0x004DAAF1, 0x004DAF11, 0x004DAF5A, 0x004DB335, 0x004DCBE7, 0x004DCE4A,
			0x004DCE7B, 0x004E3ED9, 0x004E4302, 0x004E4362, 0x004E4511, 0x004E45A9, 0x004E53C3, 0x004E5486,
			0x004E5874, 0x004E5A89, 0x004E5B8E, 0x004E5D51, 0x004E6518, 0x004E7F98, 0x004E7FEA, 0x004E8667,
			0x004E8955, 0x004E8DE1, 0x004E8F2B, 0x004E913A, 0x004E937F, 0x004ECEC6, 0x004ED51C, 0x004ED668,
			0x004ED6F4, 0x004EDFE8, 0x004EF5F8, 0x004F3E2D, 0x004F3EC7, 0x004F40E7, 0x004F4264, 0x004F42FE,
			0x004F4455, 0x004F47E3, 0x00505A3D, 0x0050B8D2, 0x0050C1C7, 0x00517C05, 0x00517D30, 0x00517E60,
		};
		// An egg's hatching (object state 0x20, set in the object state table at 0x6E4DBC), fastcall (egg) returning int. It
		// makes a chicken (object type 9) at the egg's position with the egg's owner (+ 0x28), wherever that is. The egg got
		// there from its pen: at 4 seconds old its own state (0x18, 0x4A21C0) throws it off the pen at the pen's facing plus
		// or minus 0x80 (speed 0x6000 across, 0x3000 up), and once it slows below 0x1000 it is put in state 0x20. Nothing
		// keeps that throw inside the room [verified in the assembly].
		constexpr std::uintptr_t EggHatch = 0x004A1CF0;
		// The egg's own state (0x18), fastcall (egg) returning 0 when it removed the egg (not on a pen while young), run
		// every turn while it sits and while it rolls after the throw [verified in the assembly].
		constexpr std::uintptr_t EggTick = 0x004A21C0;
		// An object's turn (object vtable + 0x14), thiscall (object): its state (0x49EED0, the object state table at
		// 0x6E4B3C), then its move (0x4B2030). A chicken's wander state (0x4A24A0) turns it at random (0x4B2C10) and only
		// looks at the room it is in when its walk ends, so chickens walked out of the Hatchery [verified in the assembly].
		constexpr std::uintptr_t ObjectTurn = 0x0049BD20;
		// A thing's move to a position (x, y, z, 12.12 fixed point), thiscall (thing, position) ret 4; it relinks the thing
		// into the new tile's list when the tile changes (0x4B5020) [verified].
		constexpr std::uintptr_t ThingSetPosition = 0x004B5560;
		// A tile's floor height at a position on it, thiscall (tile, position) ret 4 (the egg laying, 0x4DE620, puts eggs
		// 0x800 above it) [verified].
		constexpr std::uintptr_t TileFloorHeight = 0x004545C0;
		constexpr std::uintptr_t WorldRoomTypeOfTerrain = 0x0050B550;
		// The bar text boxes are drawn with (0x411B30) has its sizes fixed in pixels: end pieces 16 wide, all pieces 32 high.
		constexpr std::uintptr_t BarLeftEndWidth = 0x00411BD2;
		constexpr std::uintptr_t BarLeftEndHeight = 0x00411BDA;
		constexpr std::uintptr_t BarMiddleStart = 0x00411C2B;
		constexpr std::uintptr_t BarMiddleShorter = 0x00411C2E;
		constexpr std::uintptr_t BarMiddleHeight = 0x00411C47;
		constexpr std::uintptr_t BarRightEndWidth = 0x00411C95;
		constexpr std::uintptr_t BarRightEndHeight = 0x00411C9D;
		constexpr std::uintptr_t BarRightEndStart = 0x00411CBA;
		// Lobby game options (front end window 0x23): its window config and button list. Creatures tab rows: sliders
		// 0x27E..0x285 (range 0-32, each with its own tick that writes the row's count), number labels 0x286..0x28D
		// (drawn by CreatureCountLabelRender from the text at button + 0x80).
		constexpr std::uintptr_t LobbyOptionsWindowConfig = 0x006B4438;
		constexpr std::uintptr_t LobbyOptionsButtons = 0x006B4480;
		constexpr std::uintptr_t CreatureCountLabelRender = 0x0054A710;
		// Key actions: the table of { key (DirectInput code), modifiers } per action, 8 bytes each. Is an action's key
		// held, thiscall (interface, action, modifiers held, ignore modifiers) ret 0xC (polled for the camera); does a key
		// press match an action, thiscall (interface, key, action, modifiers, ignore modifiers) ret 0x10; neither uses
		// the interface. Is a key held, cdecl (key). Modifiers: 1 Shift, 2 Ctrl, 4 Alt.
		constexpr std::uintptr_t ActionKeyTable = 0x00759D8F;
		constexpr std::uintptr_t IsActionKeyHeld = 0x004097E0;
		constexpr std::uintptr_t ActionKeyMatches = 0x00409740;
		constexpr std::uintptr_t IsKeyHeld = 0x005B2A40;
		// The modifiers held now, cdecl, no arguments: 1 Shift, 2 Ctrl, 4 Alt.
		constexpr std::uintptr_t ModifiersHeld = 0x005B2A50;
		// The game's debug log, cdecl (window, format, ...).
		constexpr std::uintptr_t GameLog = 0x005595C0;
		// A click on a side panel tab, cdecl (button id, panel 1 to 4, interface). With Shift held it pins that panel, so
		// it shares the side panel with each panel chosen after it. Level setup calls it for Creatures with button id 0.
		constexpr std::uintptr_t PanelTabClick = 0x00416C20;
		// The interface's key event, cdecl (key, pressed, modifiers, interface). Keys 1 to 4 are possession's own.
		constexpr std::uintptr_t InterfaceKeyEvent = 0x00405010;
		// Sends the action for a click on a button, thiscall (interface, 0, button id), ret 8.
		constexpr std::uintptr_t InterfaceClickAction = 0x00422600;
		// The Options button's click, cdecl (0, 0, interface): opens or closes the options menu.
		constexpr std::uintptr_t InterfaceToggleOptions = 0x00428710;
		// Sets the state of the hand's cursor, thiscall (cursor, state, now), ret 8.
		constexpr std::uintptr_t CursorSetState = 0x0040ABC0;
		// The DirectInput mouse's buffered data handler, thiscall (mouse, count) ret 4: entries of 16 bytes
		// { offset, data, time, sequence } at the pointer in mouse + 0x30; offset 8 is the wheel.
		constexpr std::uintptr_t MouseHandleData = 0x005DDA90;
		// The input system (0x5B2BA0 loads it). The mouse's motion handler, thiscall (mouse, event) ret 4, event: axis at
		// +0xC (0 x, 4 y, 8 wheel), amount at +0x10. Keeps the mouse inside its bounds and works out its whole numbers,
		// fastcall (mouse). Sets a DirectInput device's cooperative flags, thiscall (device, int* result, flags) ret 8.
		constexpr std::uintptr_t InputSystem = 0x0079CF90;
		constexpr std::uintptr_t MouseMotion = 0x005DD4A0;
		constexpr std::uintptr_t MouseClamp = 0x005DD630;
		constexpr std::uintptr_t InputDeviceSetFlags = 0x005DCE50;
		// Hands a device's wanted cooperative flags (device part +4) to DirectInput, thiscall (device part, int* result) ret 4.
		// Its one caller, 0x5DCCD0, acquires the device straight after [verified].
		constexpr std::uintptr_t InputDeviceApply = 0x005DCBE0;
		// Mouse from Windows messages (WindowsMouse) [verified]. The input system's DirectInput mouse set-up, thiscall
		// (input system, int* result) ret 4: makes the mouse at + 0x5C unless one is there (called from 0x5BB1C0, which
		// hands the possibly empty pointer to 0x5DB6A0; that checks for none). Window (de)activation, thiscall (input
		// system, int* result, active) ret 8: tells the keyboard's and the mouse's device parts (0x5DCCA0, thiscall
		// (device part, active) ret 4, stores it at + 0x10) with no check for a missing mouse, then 0x5BC3A0, thiscall
		// (input system, int* result) ret 4, which does check. The game sets up its mouse (0x557CB0 -> 0x5B2B60) before
		// it makes its DirectDraw.
		constexpr std::uintptr_t InputInitMouse = 0x005BC060;
		constexpr std::uintptr_t InputWindowActivated = 0x005BC210;
		constexpr std::uintptr_t InputDeviceSetActive = 0x005DCCA0;
		constexpr std::uintptr_t InputApplyCooperation = 0x005BC3A0;
		// The vtables of the DirectInput mouse's two input events (0x5DDA90 makes them): movement (0x14 bytes) and a
		// button (0x24 bytes). Their one function hands the event to a listener (its + 0x14 or + 0x18). The control keys
		// object's vtable: + 0x14 passes a movement on (0x5BB660), + 0x18 a button (0x5DD010, which puts its own Shift,
		// Ctrl and Alt bits into the button's flags first).
		constexpr std::uintptr_t MouseMoveEventVtable = 0x00672900;
		constexpr std::uintptr_t MouseButtonEventVtable = 0x006728F8;
		constexpr std::uintptr_t ControlKeysVtable = 0x00672888;
		// What those vtables hold (checked before the mouse is replaced).
		constexpr std::uintptr_t MouseMoveEventSend = 0x005DD8B0;
		constexpr std::uintptr_t MouseButtonEventSend = 0x005DD8C0;
		constexpr std::uintptr_t ControlKeysMouseMove = 0x005BB660;
		constexpr std::uintptr_t ControlKeysMouseButton = 0x005DD010;
		// The options menu's mouse sensitivity (an int; the Options slider 0x9C copies it to front end + 0x31176).
		constexpr std::uintptr_t MouseSensitivity = 0x00759C21;
		// Sets the pointer's image, cdecl (int* result, image, source rect, hot spot); a null image shows no pointer.
		constexpr std::uintptr_t SetPointerImage = 0x005B2BD0;
		// Draws the icons beside the hand (held things, what a click will do), thiscall (interface, x, y) ret 8.
		constexpr std::uintptr_t InterfaceDrawHandIcons = 0x0040CAE0;
		// Things in use, a byte for each tag (ThingTable holds their pointers). A creature's vtable, which tells them apart.
		constexpr std::uintptr_t ThingInUse = 0x006ED540;
		constexpr std::uintptr_t CreatureVtable = 0x0066D524;
		// What level load does with a creature's record in the things file, by kind: neutral, hero, keeper. Sets up the
		// decoded record, fastcall (decoded). Fills it from the file's bytes, thiscall (decoded, bytes) ret 4. Makes the
		// creature from it, cdecl (decoded, world), 0 if it could not.
		constexpr std::uintptr_t NeutralCreatureInit = 0x0056F2D0;
		constexpr std::uintptr_t NeutralCreatureRead = 0x0056F330;
		constexpr std::uintptr_t NeutralCreatureMake = 0x00520180;
		constexpr std::uintptr_t HeroCreatureInit = 0x0056F3A0;
		constexpr std::uintptr_t HeroCreatureRead = 0x0056F430;
		constexpr std::uintptr_t HeroCreatureMake = 0x00520460;
		constexpr std::uintptr_t KeeperCreatureInit = 0x0056F4D0;
		constexpr std::uintptr_t KeeperCreatureRead = 0x0056F540;
		constexpr std::uintptr_t KeeperCreatureMake = 0x005208B0;
		// Pointer to the game's global settings; at +0xE1 + level * 2, a creature's most health at that level as a 16 bit percent of
		// its type's health (level 1 uses the type's health as it is). The creature makers set health to that most health times the
		// record's percent / 100, at least 1 (0x5208B0 from 0x52099B: 1 + trunc(percent * 0.01 * most - 1.0)) [verified].
		constexpr std::uintptr_t GlobalSettingsPointer = 0x006E4154;
		constexpr std::uintptr_t TrapInit = 0x0056F650;
		constexpr std::uintptr_t TrapRead = 0x0056F690;
		constexpr std::uintptr_t TrapMake = 0x00520E50;
		constexpr std::uintptr_t DoorInit = 0x0056F5C0;
		constexpr std::uintptr_t DoorRead = 0x0056F600;
		constexpr std::uintptr_t DoorMake = 0x00520F40;
		// Objects (thing kind 0xC2) the same way: the reader's case 0xC2 in 0x56FA00 runs these two, then the level load's object
		// maker, put in its table at 0x51E13A. The maker makes the object with 0x4B7A90 and returns 0 when the world has no room.
		constexpr std::uintptr_t ObjectInit = 0x0056F6E0;
		constexpr std::uintptr_t ObjectRead = 0x0056F730;
		constexpr std::uintptr_t ObjectMake = 0x00520BB0;
		// Makes an object, thiscall (world + WorldCreatures; type byte, owner's tag, position x y z in 1/4096ths of a tile, object **)
		// ret 0x10: 1 when made. 0 for a type the object list does not have (world vtable + 0x184) or when things run out [verified].
		constexpr std::uintptr_t ObjectCreate = 0x004B7A90;
		// Draws one map tile, thiscall (tile drawer, x, y, pass) ret 0xC, 1 when it went well (vtable 0x66CDC8). On pass 0 it also
		// draws the hand's box: if the tile is on the box's border it moves the drawer's box piece there, sets which sides show
		// and has the renderer draw it. The box is the engine interface's (*(drawer +4) +0x10) +0x10 or +0x4E, x1 y1 x2 y2 with
		// x2 and y2 past the end [verified in the assembly at 0x43D4E3 to 0x43D6A2].
		constexpr std::uintptr_t TileDraw = 0x0043CC30;
		// Level load's makers for a dead body (Things kind 0xCA) and an effect generator (0xCB), cdecl (decoded, world), as its table
		// sets them (0x51E0A0) and the things reader calls them (0x570500, 0x570630) [verified]. The dead body's returns 1 when made,
		// the effect generator's 0 when not.
		constexpr std::uintptr_t DeadBodyMake = 0x005212D0;
		constexpr std::uintptr_t EffectGeneratorMake = 0x00521380;
		// The engine's own things (not ThingTable), pointers by a 16 bit index.
		constexpr std::uintptr_t EngineThingTable = 0x006D6458;
		// Moves an engine thing, thiscall (thing, position) ret 4: x, y, z, 4096 to a tile. It moves it to the new tile's list
		// of things and marks it placed (+0x100 bit 0) [verified in code].
		constexpr std::uintptr_t EngineThingMove = 0x00446C70;
		// Selling what is on a tile, thiscall (player, x, y) ret 8: the player's own door or trap. They price it, pay it, play
		// its sounds and set its health to 0, for its next tick to remove it. Room tiles sell through PlayerRemoveRoomTile.
		constexpr std::uintptr_t PlayerSellDoor = 0x004C3670;
		constexpr std::uintptr_t PlayerSellTrap = 0x004C3A20;
		// ---- Traps mods add (TrapRegistry, docs/game/trap-types.md) [all verified in the assembly].
		// A player places a trap, thiscall (player, tile x, tile y, type in the low byte) ret 0xC: checks the tile, pays, makes it
		// unfinished and asks the Workshop for it. 1 when placed. Called by the player's action 0x34 (0x513270) and the AI (0x4FFF9A).
		constexpr std::uintptr_t PlayerPlaceTrap = 0x004C3860;
		// Whether a player may put a trap on a tile (world vtable + 0x24C), thiscall (world, x, y, player tag) ret 0xC: their own
		// claimed floor with no room, door or trap. It is not told which trap.
		constexpr std::uintptr_t WorldCanPlaceTrap = 0x00509430;
		// The interface's frame while a trap is held, to color the cursor, fastcall (interface).
		constexpr std::uintptr_t InterfaceTrapCursor = 0x0040B4F0;
		// A player's availability of a trap type, thiscall (player, type in the low byte) ret 4 (State... below). The AI asks at two
		// places when it chooses a trap to build; these are where those calls return to.
		constexpr std::uintptr_t PlayerTrapAvailability = 0x004BAE30;
		constexpr std::uintptr_t AiTrapAvailabilityReturns[] = { 0x004FFDCC, 0x004FFE0A };
		// A trap is finished: its unfinished flag goes and its mana use counts, fastcall (trap).
		constexpr std::uintptr_t TrapFinish = 0x004A96D0;
		// Whether a player may reinforce a tile, thiscall (tile, player tag) ret 4: the test an Imp looks for work with (0x46AEF1),
		// and the one it goes on with, works by and finishes by (0x466432, 0x4694EB, 0x49799C, 0x497A42).
		constexpr std::uintptr_t TileWantsReinforcing = 0x00453E90;
		constexpr std::uintptr_t TileCanBeReinforced = 0x00453DC0;
		// The map's tiles (16 bytes each, row by row) and its width in tiles, as the tile functions use them (0x4545C0).
		constexpr std::uintptr_t MapTiles = 0x006DA49C;
		constexpr std::uintptr_t MapTilesWidth = 0x006DA490;
		// How many rooms of a type a player has, thiscall (player, type) ret 4.
		constexpr std::uintptr_t PlayerRoomCount = 0x004C5FD0;
		// What is said about what is under the hand: the line in the text bar and the name beside the cursor, both fastcall
		// (interface), 1 with a wide text (0x200 characters) at HoverText. docs/game/tile-texts.md.
		constexpr std::uintptr_t HoverLine = 0x0042D1F0;
		constexpr std::uintptr_t HoverName = 0x0042D4A0;
		constexpr std::uintptr_t HoverText = 0x00740780;
		// The Workshop's list of things to make, thiscall (player + PlayerManufactureList, kind: 1 a trap, type) ret 8: takes one out;
		// 1 when it was the one being made. The list of unfinished things, thiscall (player + PlayerBlueprints, thing tag) ret 4.
		constexpr std::uintptr_t ManufactureListRemove = 0x005069E0;
		constexpr std::uintptr_t BlueprintListRemove = 0x005056E0;
		// ---- For mods' simulation code (IModGame) [all verified in the assembly].
		// A player's gold changes, thiscall (player, amount, count only, tile x, tile y) ret 0x10. With a place it goes into their
		// Treasuries and Heart; what does not fit falls on that tile.
		constexpr std::uintptr_t PlayerChangeGold = 0x004BA420;
		// Damage (an amount below 0) to a creature, door, trap or object, thiscall (thing, amount, attacking player's tag, flag) ret 0xC.
		constexpr std::uintptr_t ThingTakeDamage = 0x004B2CE0;
		// Whether another player is this one's enemy, thiscall (player, other player's tag) ret 4.
		constexpr std::uintptr_t PlayerIsEnemy = 0x004BF390;
		// Whether a creature is in the air now, fastcall (creature).
		constexpr std::uintptr_t CreatureIsFlying = 0x0048ED40;
		// In a creature's turn right after its speed has moved it (0x48A20B): not 0 when it does not walk this turn, fastcall (creature).
		constexpr std::uintptr_t CreatureSkipsWalking = 0x004739C0;
		// A creature's think, fastcall (state block), returns 1 when it did nothing this turn: the creature's turn calls it at
		// 0x48A030 unless it is possessed.
		constexpr std::uintptr_t CreatureThink = 0x00476FC0;
		// A thing's look moves on a turn (its animation's frame), fastcall (thing + ThingLook).
		constexpr std::uintptr_t ThingLookAdvance = 0x004B3AD0;
		// The percent of its cost that anything sells for (a byte), read by all three prices (0x4A77E0, 0x4AABB0, 0x4EBF20).
		constexpr std::uintptr_t SellPercent = 0x006F28EA;
		// Shows money floating up from a place, thiscall (world, ...4 arguments) ret 0x10.
		constexpr std::uintptr_t ShowMoneyText = 0x0050FB70;
		// Their vtables. Slot +0x30 of each removes the thing, fastcall (thing).
		constexpr std::uintptr_t TrapVtable = 0x0066D754;
		constexpr std::uintptr_t DoorVtable = 0x0066D6EC;
		// An object's (set by its constructor at 0x4B720C). Its slot +0x30 (0x49BEC0) hands it to 0x4B7B10, which destroys and frees it.
		constexpr std::uintptr_t ObjectVtable = 0x0066D654;
		// A dead body (0x140 bytes, made by 0x4B7FC0, its type at +0x128). Its vtable +0x30 (ThingRemoveSlot) calls 0x4B81A0 on
		// the creature collection (0x6E504C) with its tag: unlinked, destroyed, back to the pool [verified].
		constexpr std::uintptr_t DeadBodyVtable = 0x0066D904;
		// An effect generator (made by 0x4B81E0, constructor 0x4B7560, its type at +0x44 from the record's +0x1D). Its vtable +0x30
		// calls 0x4B8250 on the creature collection with its tag: unlinked, destroyed, back to the pool [verified].
		constexpr std::uintptr_t EffectGeneratorVtable = 0x0066D814;
		// Removes a creature and returns it to the pool, thiscall (world + WorldCreatures, tag) ret 4.
		constexpr std::uintptr_t CreatureRemove = 0x004B7A20;
		// Action 0x66's handler, thiscall (world, action) ret 4: tears the level down and loads it again from the level name
		// (GameConfigLevelName) without leaving the game, as for a restart. Refuses in multiplayer.
		constexpr std::uintptr_t ReloadLevelInPlace = 0x00513870;
		// Lays out the side panel's shown windows (ids 1 to 4), fastcall (interface): it divides the panel's width by how many
		// are shown, so with none (the editor hides them) it divides by 0. Called from 0x416FD0 when the panel is out.
		constexpr std::uintptr_t PanelWindowsLayout = 0x00417310;
		// The game turn the minimap last drew for: it only draws again when the turn differs (0x41A9B0).
		constexpr std::uintptr_t MinimapLastTurn = 0x006D394C;
		// Draws a side panel tab button, cdecl (button, interface).
		constexpr std::uintptr_t PanelButtonRender = 0x00412260;
		// The window procedure of the game's window class.
		constexpr std::uintptr_t GameWindowProc = 0x005B5070;
		// A window's live button by id, thiscall (front end, id, window id) ret 8; null when not found
		constexpr std::uintptr_t FindButton = 0x00532170;
		// Where the game's window procedure sends WM_CHAR (as a wide character) for text input: cdecl (message, char)
		constexpr std::uintptr_t GameTypedCharacter = 0x005B2C10;
		// Front end text buttons: renderer, cdecl char (button, front end), drawing text pre-rendered by
		// GuiPrerenderTexts: thiscall (window id, slot, entries, font) on the front end, ret 0x10. Each entry is
		// 0x88 bytes {text id or 0, button id, inline text}; the list ends at button id 0.
		constexpr std::uintptr_t ClickButtonRender = 0x00532670;
		constexpr std::uintptr_t GuiPrerenderTexts = 0x005329A0;
		// Opens the skirmish screen: cdecl void (front end). Puts the player in slot 0 and adds one computer player.
		constexpr std::uintptr_t SkirmishSetup = 0x00538AC0;
		// Lobby player slots (8 x 63 bytes) and their list text (8 x 0x66 bytes), and the selected row of the list
		constexpr std::uintptr_t PlayerSlots = 0x0073F5C8;
		constexpr std::uintptr_t PlayerSlotTexts = 0x0073F858;
		constexpr std::uintptr_t PlayerListSelection = 0x00740340;
		// The player color table: three shades a player number (0-7), 4 bytes each (red, green, blue, 255): bright, dark,
		// middle. Filled by the game's start-up (0x4C04C0; keepers 3-7 red, blue, green, yellow, purple); read through
		// 0x50F830 (player tag, shade) and directly (the lobby's rows, an engine thing's owner tint, 0x436361).
		constexpr std::uintptr_t PlayerColors = 0x006E5058;
		// Claimed floors and wall tops are per-player meshes, not tinted by the table above: at each game's player set-up
		// (0x4C1E20) the game loads "Claimed Floor<d>_<n>" (0x4C2980, into player + 0x10AA + n*4) and "Claimed Top<d>_<n>"
		// (0x4C2A70, into + 0x10BE), n 0-4, for each player object d (0-6, player number d + 1). Both thiscall (players;
		// base name) ret 4; the name being loaded is sprintf'd into MeshNameBuffer before each load. A tile's mesh comes from
		// its owner's arrays (0x43E860). Their colour is in their textures.
		constexpr std::uintptr_t ClaimedFloorMeshesLoad = 0x004C2980;
		constexpr std::uintptr_t ClaimedTopMeshesLoad = 0x004C2A70;
		constexpr std::uintptr_t MeshNameBuffer = 0x00740C20;
		// Engine materials: create-or-find by description, cdecl (description, add now) returning the material's number
		// (the mesh loader's material callback 0x59A650 calls it). The materials (a pointer to an array of pointers) and
		// their count. A material: + 4 its texture entries (0x10 bytes each, the first dword a texture handle), + 0x10
		// flags (0x4000: all of + 0x15 textures * + 0x19 frames are filled, else only the first), + 0x15 / + 0x19 ints.
		constexpr std::uintptr_t MaterialCreate = 0x0057C850;
		constexpr std::uintptr_t Materials = 0x00765B00;
		constexpr std::uintptr_t MaterialCount = 0x00765B04;
		// The texture names: a pointer to entries of 0xC bytes { name, handle, ? } by a handle's number (handle + 0x24).
		// A texture handle: + 0 its surface (null while not loaded), + 0x18 the next smaller version (mip level).
		constexpr std::uintptr_t TextureNames = 0x00792D44;
		// Loads a texture handle's surface when it has none, fastcall (handle): from the texture cache file (a compressed
		// surface, 0x591070), else decoded and rescaled (0x5911E0). The cache placing (0x5941B0) calls it before painting.
		// A handle's + 0x40 / + 0x41 bytes are its width and height in pixels.
		constexpr std::uintptr_t TextureHandleLoad = 0x00590EC0;
		// An engine surface's paint, thiscall (destination; source, x, y) ret 0xC: the source's pixels into the destination
		// at x, y (pixels). Texture handles are painted into the cache pages with it when placed (0x5941B0 and others),
		// and into the scaler's work surfaces (SurfaceScaler + 1 and + 5, pointers) while a texture is rescaled.
		// Surfaces: + 0 vtable (+ 0x18 lock, thiscall () returning the pixels; + 0x1C unlock, thiscall (pixels) ret 4),
		// + 4 width, + 8 height, + 0xC pitch (set by lock), + 0x10 pixel format (+ 8 bytes a pixel, + 0x1C/0x20/0x24/0x28
		// red, green, blue, alpha masks).
		constexpr std::uintptr_t EngineSurfacePaint = 0x00590450;
		constexpr std::uintptr_t SurfaceScaler = 0x00792D48;
		// The minimap's colors from GUI\map\MapColours.png, fastcall (minimap), when a level's interface is set up (called
		// from 0x402F46): into the minimap's table (minimap + 0x138A, a pointer; entries 0xFFBBGGRR, red in the low byte), three a player for
		// players 1-7 (from + 0x48, + 0x6C, + 0x90, 4 bytes a player), each also handed to the minimap's drawer
		// (minimap + 0x53) by its vtable + 0x294, thiscall (player, kind 1 / 0 / 2, color pointer) ret 0xC. The draw reads
		// the table by index (0x41ECE0; the local player's own flash through all the players' entries).
		constexpr std::uintptr_t MinimapColorsLoad = 0x0041E810;
		// Lobby counts of human and computer players (Add Computer Player checks their sum against the map's slots)
		constexpr std::uintptr_t LobbyHumanCount = 0x0073FC18;
		constexpr std::uintptr_t LobbyComputerCount = 0x0073FC10;
		// "mov [local player number], 3" when a skirmish starts (the player number is 3 + keeper slot)
		constexpr std::uintptr_t SkirmishStartLocalPlayer = 0x00531B3E;
		constexpr std::uintptr_t LocalPlayerNumber = 0x0075AD53;
		// Co-op campaign. The game's table of campaign level names (wide text, by level number); the front end's main
		// loop, thiscall (front end), which returns when a game is to start; the game settings it leaves behind.
		constexpr std::uintptr_t CampaignLevelNames = 0x006B83EC;
		constexpr std::uintptr_t GameComponentScreenCall = 0x005253EA;
		constexpr std::uintptr_t GameConfigFrontEnd3d = 0x0075AEAF;
		constexpr std::uintptr_t GameConfigNoGame = 0x0075AEAB;
		// Which level's result gets written: the level's number (byte) and a secret level's number (int).
		constexpr std::uintptr_t PlayerLevelNumber = 0x00759B38;
		constexpr std::uintptr_t PlayerSecretLevel = 0x0075A661;
		constexpr std::uintptr_t LevelLostModeRead = 0x004BEACB;
		constexpr std::uintptr_t LevelWonModeRead = 0x004BEBD6;
		constexpr std::uintptr_t LevelEndingModeRead = 0x004BEDC0;
		// The loaded level's flags byte read by the campaign win branch after 0x4BEDC0: bit 3 unlocks a secret level
		// (0x5615F0), bit 4 another (0x561750), neither: Horny comes for the Portal Gem (0x4BF410). Both in PlayerSetStatus.
		constexpr std::uintptr_t LevelEndingFlags = 0x006F2957;
		constexpr std::uintptr_t GemEndingModeRead = 0x004BF41E;
		constexpr std::uintptr_t OtherEndingModeRead = 0x004BF9EE;
		// The victory cinematic creature's waits (states), thiscall (state), and each one's code past its camera check.
		constexpr std::uintptr_t GemPathWait = 0x00474100;
		constexpr std::uintptr_t GemPathReadyBody = 0x0047413B;
		constexpr std::uintptr_t GemMoveWait = 0x004741D0;
		constexpr std::uintptr_t GemMoveReadyBody = 0x00474211;
		// Saving the world to a file, thiscall (world, name), ret 4; the game's rolling saves use it. File write and read,
		// cdecl (status out, file, data, size, done out).
		constexpr std::uintptr_t WorldSaveFile = 0x0050FD10;
		constexpr std::uintptr_t FileWrite = 0x005B3EE0;
		// A list of files in a folder (0x12 bytes: + 0 the found names, + 4 a flag, + 5 the pattern, + 9 the folder; the
		// last two are kept as pointers). Emptying it, thiscall (list); filling it, thiscall (list, folder, pattern, flag)
		// ret 0xC. The in-game save and load windows' list of saved games (its folder SavesFolder, "*.sav", 1).
		constexpr std::uintptr_t FileListReset = 0x0054F0D0;
		constexpr std::uintptr_t FileListCollect = 0x0054F0F0;
		constexpr std::uintptr_t InGameSaveList = 0x006CE980;
		constexpr std::uintptr_t FileRead = 0x005B3EB0;
		// Two machines on one keeper. Sending an action, thiscall (session, action), ret 4. Handlers run on every machine,
		// stdcall (action): the pick-ups (kinds 57 to 60) and casting a keeper spell.
		constexpr std::uintptr_t SessionPushAction = 0x00527130;
		constexpr std::uintptr_t ActionPickup1 = 0x00513480;
		constexpr std::uintptr_t ActionPickup2 = 0x005134E0;
		constexpr std::uintptr_t ActionPickup3 = 0x005135B0;
		constexpr std::uintptr_t ActionPickup4 = 0x00513600;
		constexpr std::uintptr_t ActionCastSpell = 0x00513340;
		// A player's hand: start a timed action, thiscall (player, type, 3 values), ret 0x10; a thing goes in, ret 4; the
		// timed drop; things in hand as the world asks, thiscall (world, player's tag ...); the player's own.
		constexpr std::uintptr_t PlayerTimedAction = 0x004C09F0;
		constexpr std::uintptr_t PlayerTakeThing = 0x004BC500;
		constexpr std::uintptr_t PlayerDropThing = 0x004C0EE0;
		constexpr std::uintptr_t WorldHasThingsInHand = 0x005094B0;
		constexpr std::uintptr_t WorldThingsInHandCount = 0x005094D0;
		constexpr std::uintptr_t WorldThingInHand = 0x005094F0;
		constexpr std::uintptr_t PlayerThingInHand = 0x004BCAB0;
		constexpr std::uintptr_t PlayerHasThing = 0x004BCAE0;
		// Writing a player into and reading it from a save, thiscall (player, file*), ret 4.
		constexpr std::uintptr_t PlayerSave = 0x004B8D40;
		constexpr std::uintptr_t PlayerLoad = 0x004B9250;
		// Possess: making a shot, thiscall (creature list, type, keeper, position, tag out, shot out, flags), ret 0x18; a
		// shot arriving, thiscall (shot); the two messages that put the camera in a creature, and taking it out, thiscall
		// (bridge, data), ret 4.
		constexpr std::uintptr_t CreatureListMakeShot = 0x004B7CD0;
		constexpr std::uintptr_t ShotReachedTarget = 0x004AEEA0;
		constexpr std::uintptr_t BridgeEnterCreatureA = 0x004483D0;
		constexpr std::uintptr_t BridgeEnterCreatureB = 0x00448440;
		constexpr std::uintptr_t BridgeLeaveCreature = 0x00442820;
		// Local movement in a creature (thiscall (interface)), and the global it changes.
		constexpr std::uintptr_t InterfaceLocalMovement = 0x0040E910;
		constexpr std::uintptr_t PilotNavigation = 0x006EC9E4;
		// "Is the keeper in a creature" where health flowers and a creature's mesh are drawn.
		constexpr std::uintptr_t FlowerPossessedCompare = 0x0048E8E1;
		constexpr std::uintptr_t MeshPossessedCompare = 0x00595416;
		// Possession actions (PossessionActions, docs/game/possession.md). The possessed creature's attack and use action,
		// thiscall (world, action), ret 4: data3 bit 0x8000000 is a melee hit at what is in front. Leaving a creature, an
		// action handler that reads only the action's player tag, thiscall (world, action), ret 4.
		constexpr std::uintptr_t PossessedAttackAction = 0x00514830;
		// Creatures' spells (CreatureSpells, docs/game/creature-spells.md). A type's spell by its place (from 0), thiscall (type's
		// data, place) ret 4: 0x13 bytes, or an empty one past its count. A spell's time to recharge for a creature, thiscall
		// (spell, creature) ret 4.
		constexpr std::uintptr_t CreatureSpellEntry = 0x004943F0;
		// Where the game tests a shot's number (EffectRegistry, docs/game/effects.md): 0x1E, a spell cast by the AI, by a possessed
		// creature with a target and with none (the number is the spell data's + 0x44); 0x2B, a shot (+ 0x124) hitting a creature.
		constexpr std::uintptr_t SpellCastShotRule = 0x004986E3;
		constexpr std::uintptr_t PossessedTargetShotRule = 0x00515287;
		constexpr std::uintptr_t PossessedNoTargetShotRule = 0x0051535C;
		constexpr std::uintptr_t ShotHitRule = 0x004ADC5B;
		constexpr std::uintptr_t SpellRechargeTime = 0x004F7AB0;
		// The AI's choice of a ready spell: the best one's time of use, the candidate's, and the two recharge calls.
		constexpr std::uintptr_t SpellChoiceBestTime = 0x0045CDBE;
		constexpr std::uintptr_t SpellChoiceCandidateTime = 0x0045CDF6;
		constexpr std::uintptr_t SpellChoiceRecharges[] = { 0x0045CDE0, 0x0045CE1B };
		// Every other place that reads or writes a spell's time of use (creature + 0x41B, three of them).
		constexpr std::uintptr_t SpellTimeStores[] = { 0x0045FBE5, 0x004600B2, 0x0046523C, 0x0046533E, 0x00485744, 0x005153B0 };
		constexpr std::uintptr_t SpellTimeSetUp = 0x00487623;
		constexpr std::uintptr_t SpellReadyTime = 0x0048C83F;
		constexpr std::uintptr_t SpellReadyAddTime = 0x0048C886;
		constexpr std::uintptr_t SpellProgressTime = 0x0048C8F8;
		// The loops over a creature's spells, each ending at a fixed 3 (the second is the AI's choice).
		constexpr std::uintptr_t SpellLoops[] = { 0x0045ABFA, 0x0045CE52, 0x0046526B, 0x004F2FCD };
		// Possession: choosing a spell, thiscall (interface, number) ret 4; the key handler before its melee and spell keys and where it ends;
		// the loop for the first spell; the icons' loop; the number after the last spell, which is Group; and the action's reader.
		constexpr std::uintptr_t InterfaceChooseSpell = 0x0040F9E0;
		constexpr std::uintptr_t PossessionKeys = 0x004058D3;
		constexpr std::uintptr_t PossessionKeyHandled = 0x00406514;
		constexpr std::uintptr_t PossessionFirstSpell = 0x0040FE7E;
		constexpr std::uintptr_t PossessionIcons = 0x0042184C;
		// The melee icon: just before it is drawn (the possession icon is, and the place of the next one is known), and after it.
		constexpr std::uintptr_t PossessionMeleeIcon = 0x00421459;
		constexpr std::uintptr_t PossessionMeleeIconEnd = 0x0042161A;
		constexpr std::uintptr_t PossessionGroupKey = 0x00405954;
		constexpr std::uintptr_t PossessionGroupChosen = 0x0040FA04;
		constexpr std::uintptr_t PossessionGroupKept = 0x0040FA23;
		constexpr std::uintptr_t PossessionGroupAim = 0x0040BE38;
		constexpr std::uintptr_t PossessionGroupAttack = 0x004104E7;
		constexpr std::uintptr_t PossessionGroupIcon = 0x00421D4D;
		constexpr std::uintptr_t PossessedActionGroup = 0x0051503F;
		constexpr std::uintptr_t PossessedActionSpell = 0x005148F2;
		// Pages of spells. The interface's own lookups of a spell by its place: aiming, choosing (two), its icon (two); how far it has
		// recharged; whether the chosen one is ready; and where the attack action's three data words are stored.
		constexpr std::uintptr_t PossessionSpellEntries[] = { 0x0040BE48, 0x0040FA3D, 0x0040FA54, 0x00421629, 0x00421646 };
		constexpr std::uintptr_t PossessionSpellProgress = 0x00421679;
		constexpr std::uintptr_t PossessionSpellReady = 0x004104F8;
		constexpr std::uintptr_t PossessedActionWords = 0x0041052E;
		// The AI's chosen spell, four bits of creature + 0x529: the three places that write one, and those that read it (its entry,
		// ready, and starting the cast state).
		constexpr std::uintptr_t ChosenSpellWrites[] = { 0x0045DE66, 0x0045DF9F, 0x0045AC97 };
		constexpr std::uintptr_t ChosenSpellEntry = 0x0045A5FE;
		constexpr std::uintptr_t ChosenSpellReady[] = { 0x0045FB70, 0x0046001C };
		constexpr std::uintptr_t ChosenSpellCast[] = { 0x0045FB96, 0x00460042 };
		// Is a creature's spell ready, thiscall (creature, type's data, place) ret 8; how far it has recharged (0 to 100), the same;
		// starting a state, thiscall (creature, state, frames, spell's place, target, flag) ret 0x14.
		constexpr std::uintptr_t CreatureSpellReady = 0x0048C800;
		constexpr std::uintptr_t CreatureSpellProgress = 0x0048C8B0;
		constexpr std::uintptr_t CreatureStartState = 0x004969D0;
		constexpr std::uintptr_t StopPossessionAction = 0x00514590;
		// Whether a creature's melee is ready, thiscall (creature, creature data), ret 4.
		constexpr std::uintptr_t CreatureMeleeReady = 0x0048C9B0;
		// The thing-in-front search (0x515420, also what the interface highlights, 0x40BE21 and 0x40FCEA) keeps a thing
		// when this says so, thiscall (world, creature, thing, flag), ret 0xC: creatures, and only objects of types 1-3
		// (gold, if the creature can carry more), 9, 14, 15, 16, 46, 64 (and 94 of another keeper), each also in reach
		// (0x5162E0, thiscall (world, creature, thing), ret 8: within 0x80 of its facing and close enough by both sizes).
		constexpr std::uintptr_t PossessedTargetFilter = 0x00516050;
		// The search itself (world vtable + 0x334), thiscall (world, creature, position, angles), ret 0xC: the tag of the
		// nearest thing kept. The game's angle of a direction, cdecl (dx, dy): 0 to 0x7FF, from a table (no floating point).
		constexpr std::uintptr_t PossessedThingInFront = 0x00515420;
		// The ranged abilities' search (world vtable + 0x338), thiscall (world, creature, position, angles, flag), ret 0x10: a tag.
		constexpr std::uintptr_t PossessedRangedInFront = 0x00515520;
		constexpr std::uintptr_t GameAngle = 0x0065FB54;
		constexpr std::uintptr_t PossessedTargetReach = 0x005162E0;
		// Experience: added up to the next level and no further, thiscall (creature, amount), ret 4.
		constexpr std::uintptr_t CreatureAddExperienceCapped = 0x004858B0;
		// A creature up one level (not past 10), fastcall (creature): its most health scaled to the new level, the level-up
		// effect (0x153) and sound; returns the level. The game raises reborn creatures with it (0x487C70) [verified].
		constexpr std::uintptr_t CreatureLevelUp = 0x0048B120;
		// A shot's damage dealt to what it hit or the things around it (CreatureBalance, ranged-level-damage) [verified]:
		// area handlers by the shot data's + 0x6B kind (1, 2, 3, 4, 8), fastcall (shot), no stack arguments; a direct hit,
		// thiscall (shot, target thing, owner tag 16 bit) ret 8, its damage doubled when the shot's + 0x165 is set. Both read
		// the shot's damage (ShotDamage) and deal it through 0x4B2CE0.
		constexpr std::uintptr_t ShotAreaDamage = 0x004AC3C0;
		constexpr std::uintptr_t ShotDirectHit = 0x004AC420;
		// A state block (creature + 0x24E): set its state, thiscall (block, state, value), ret 8; go to bed (when its
		// sleep left is not 0), thiscall (block); follow a possessed creature, thiscall (block, leader tag), ret 4.
		constexpr std::uintptr_t StateBlockSetState = 0x00476D30;
		constexpr std::uintptr_t StateBlockGoToBed = 0x0046F440;
		constexpr std::uintptr_t StateBlockFollow = 0x00461980;
		// Walk somewhere, thiscall (state block, position (x, y, z), state on arrival, walking rules), ret 0xC: state 6 (walking)
		// when a path is found, 0 when not.
		constexpr std::uintptr_t StateBlockWalkTo = 0x00471890;
		// The game's direction tables (32 bit, 16.16, by angle 0 to 0x7FF; they overlap, the second a quarter turn on): a
		// heading's step across is the first's value, its step down the second's negative (as the possessed melee, 0x514830).
		constexpr std::uintptr_t DirectionTableX = 0x006C1488;
		constexpr std::uintptr_t DirectionTableY = 0x006C1C88;
		// A creature's attack target (pit pairs use it): set, thiscall (creature, tag), ret 4; clear, thiscall (creature).
		constexpr std::uintptr_t CreatureSetAttackTarget = 0x0048F390;
		constexpr std::uintptr_t CreatureClearAttackTarget = 0x0048F3F0;
		// A Prison room: open or close its door (by the room's door state), thiscall (room). An object's animation,
		// thiscall (object, animation), ret 4.
		constexpr std::uintptr_t PrisonToggleDoor = 0x004E35C0;
		// Whether a room's tile takes in what the room holds, thiscall (tile): for a Prison, tile + 0xC is -1 (not its fence
		// ring or door tile). The room's add-a-creature (0x4E5A70) needs it before taking a prisoner.
		constexpr std::uintptr_t TileTakesPrisoners = 0x00454110;
		constexpr std::uintptr_t ObjectSetAnimation = 0x0049EF60;
		// Globals: a byte the game uses as game turns per second (the Prison door stays open twice that many room
		// ticks), and the highest level the Training Room trains to (byte).
		constexpr std::uintptr_t TurnsPerSecond = 0x006F2590;
		constexpr std::uintptr_t MaxTrainingLevel = 0x006F28FC;
		// Training costs this much gold a second (signed 16 bit, stored negative). A player's gold change, thiscall (player,
		// amount, direct, tile x, tile y), ret 0x10: a negative amount with direct 0 is taken from its Treasuries and Heart
		// (room types 1 and 5), returning what was taken. Gold shown over a place is ShowMoneyText: (owner tag, position,
		// amount, 0). A player event, thiscall (world + 0x2E54, event, tag, value, value, value), ret 0x14.
		constexpr std::uintptr_t TrainingCostPerSecond = 0x006F291D;
		constexpr std::uintptr_t PlayerTakeGold = 0x004BA420;
		constexpr std::uintptr_t PlayerEvent = 0x004C4600;
		// In a shot's flight (0x4ABxxx): a shot cast by a possessed creature looks for a Training Target near it and, when
		// it finds one, makes an effect there: this is that call, call dword ptr [edx + 0x38C] (6 bytes; the shot in ESI,
		// the world in ECX, its vtable in EDX, five arguments pushed). Nothing else (no experience) [verified].
		constexpr std::uintptr_t PossessedShotTrainingEffect = 0x004ABE54;
		constexpr std::uintptr_t PossessedShotTrainingCheck = 0x004ABE28;
		// Drawing a dig mark and taking one away, thiscall (bridge, action), ret 4.
		constexpr std::uintptr_t BridgeShowDigMark = 0x00442570;
		constexpr std::uintptr_t BridgeHideDigMark = 0x004425C0;
		constexpr std::uintptr_t GameConfigLevelName = 0x0075AD57;
		constexpr std::uintptr_t GameConfigHasSaveFile = 0x0075AE5B;
		constexpr std::uintptr_t GameConfigCreatureCount = 0x0075AECF;
		constexpr std::uintptr_t GameConfigRoomCount = 0x0075AED7;
		constexpr std::uintptr_t GameConfigDoorCount = 0x0075AEDF;
		constexpr std::uintptr_t GameConfigTrapCount = 0x0075AED3;
		constexpr std::uintptr_t GameConfigSpellCount = 0x0075AEDB;
		// Instructions that read the play mode to choose between campaign and multiplayer rules.
		constexpr std::uintptr_t WorldSetupModeRead1 = 0x0050C89D;
		constexpr std::uintptr_t WorldSetupModeRead2 = 0x0050C8FE;
		constexpr std::uintptr_t WorldSetupModeRead3 = 0x0050C982;
		constexpr std::uintptr_t WorldSetupModeRead4 = 0x0050C9C2;
		constexpr std::uintptr_t WorldSetupModeRead5 = 0x0050CB71;
		constexpr std::uintptr_t WorldSetupModeRead6 = 0x0050CBF6;
		constexpr std::uintptr_t TimeLimitModeRead = 0x0050A67A;
		constexpr std::uintptr_t HeartLostModeCompare1 = 0x004BB368;
		constexpr std::uintptr_t HeartLostModeCompare2 = 0x004BB39A;
		constexpr std::uintptr_t PlayerStatusModeRead = 0x004BEF14;
		// Gives a player its result (2 won, 1 and 3 lost), thiscall (player, result), ret 4.
		constexpr std::uintptr_t PlayerSetStatus = 0x004BE630;
		// World: the local player's tag (vtable + 0x264), one turn (thiscall (world, actions), ret 4), one action
		// (thiscall (world, action), ret 4). A player's computer player: make it, thiscall (player); its level, thiscall
		// (player, level), ret 4. Does a level's trigger hold, thiscall (player, trigger), ret 4.
		constexpr std::uintptr_t WorldGetLocalTag = 0x00508C60;
		constexpr std::uintptr_t WorldTick = 0x0050A450;
		constexpr std::uintptr_t WorldAction = 0x0050E5C0;
		constexpr std::uintptr_t PlayerInitAi = 0x004BB800;
		constexpr std::uintptr_t PlayerSetAiLevel = 0x004BB850;
		constexpr std::uintptr_t PlayerCheckTrigger = 0x004C7B20;
		// Camera: load a scripted path, thiscall (camera, path, x, y, flags), ret 0x10, and where that goes on after its
		// checks of the camera's state; end a path, thiscall (camera); end a move, thiscall (camera, 0), ret 4 (with a time
		// in ms instead of 0 it starts a move of that length, towards the camera's move targets).
		constexpr std::uintptr_t CameraLoadPath = 0x0044A370;
		constexpr std::uintptr_t CameraLoadPathBody = 0x0044A3B5;
		constexpr std::uintptr_t CameraFinishPath = 0x0044D8F0;
		constexpr std::uintptr_t CameraFinishTween = 0x0044BD70;
		// The camera's zoom by an amount, thiscall (camera, amount) ret 4 (raw bytes in our export): unless the camera is
		// held (+ 0xD92 bit 8, or a move under way at + 0xDD8), zoom (+ 0xD80) += amount, kept from the minimum
		// (+ 0xD50) to the maximum (+ 0xD54) - 1. The zoom keys and the mouse wheel go through it.
		constexpr std::uintptr_t CameraZoomBy = 0x00449CA0;
		// The camera's change to another view, thiscall (camera, mode, thing's tag) ret 8. Leaving a keeper view it keeps the zoom
		// (CameraKeptZoom); coming back to one it goes to that, but within the game's own limits.
		constexpr std::uintptr_t CameraChangeView = 0x0044ACE0;
		// The network object and its data send, thiscall (network, data, size, target), ret 0xC. Target 0xFFFF is everyone.
		constexpr std::uintptr_t NetworkObject = 0x00758160;
		constexpr std::uintptr_t NetworkSendData = 0x0055AC20;
		// The same for guaranteed data (thiscall (network, data, size, target), ret 0xC), and the network library's message
		// callback, stdcall (sender's slot, message, size, kind, network) ret 0x14: kinds 1, 2, 3, 0xA, 0xC system, 4 data,
		// 5 guaranteed, 6 chat [reference: Flame MLDPlay_HandleMessage_callback].
		constexpr std::uintptr_t NetworkSendGuaranteed = 0x0055AC90;
		constexpr std::uintptr_t NetworkMessageCallback = 0x00559ED0;
		// Multiplayer lobby (front end window 32): its window config and button list (Add Computer Player is id 528
		// there too, the player list selection is PlayerListSelection, the chat is 0x1CD / 0x1CC)
		constexpr std::uintptr_t MultiplayerWindowConfig = 0x006B39A0;
		constexpr std::uintptr_t MultiplayerButtons = 0x006B39E8;
		// This machine's place among the network's players (fastcall on the network object 0x758160), which is the
		// lobby slot the game gave its human. Only used for the local player number (3 + it) when a multiplayer game
		// starts: 0x5430D7, 0x543497 and 0x52824F.
		constexpr std::uintptr_t NetworkLocalIndex = 0x0055AE30;
		// The lobby slot this machine's player is in (int). Its slot is sent to the others as message 0x68 (0x544530)
		// when it changes (ready and so on), and they unpack it into the slot number the message carries.
		constexpr std::uintptr_t MyLobbySlot = 0x00758334;
		// Lobby network messages, cdecl (message, size, sender, front end): sender is the sending player's network slot
		// (or 0xFFFC / 0xFFFE), messages from MyLobbySlot are ignored, and per-player data (message 0x68 = that
		// player's slot, 0x66 ping) is written into the slot numbered sender. For 0x68 a computer player in that slot is
		// first moved to the first empty slot.
		constexpr std::uintptr_t LobbyMessage = 0x00544060;
		// Makes a player from the map: thiscall on world + 0x7A (number, tag out), ret 8. Keepers (3 and up) then get
		// the local player check (0x51F1C5); the Good (1) and neutral (2) players do not (0x51EF99 branches).
		constexpr std::uintptr_t WorldCreatePlayer = 0x004C2340;
		// Player init (0x4B8640, reached from WorldCreatePlayer): "cmp al, 1; jz; cmp al, 2; jz" skips making the
		// task list (player + 0x1105) for the Good and neutral players
		constexpr std::uintptr_t PlayerInitTaskSkip = 0x004B87B5;
		// Per-player game tick, thiscall (player). Returns early for the Good player (only maxes its mana), so the
		// Good player's hand actions (pick up, drop) never finish.
		constexpr std::uintptr_t PlayerTick = 0x004B9EC0;
		// Runs the player's current timed action (player + 0x186) and finishes it when its time is up, thiscall
		// (player). Picking up a creature happens when the action finishes.
		constexpr std::uintptr_t PlayerActionTick = 0x004C0AA0;
		// In the player tick: "cmp ax, [Good player tag]; jnz" (EDI = player). Equal goes to 0x4B9F43 (set mana to the
		// maximum and return); not equal to 0x4B9F57, the rest of the tick (gold count, then the keeper part 0x4BB2A0).
		constexpr std::uintptr_t PlayerTickGoodCheck = 0x004B9F3A;
		constexpr std::uintptr_t PlayerTickGoodReturn = 0x004B9F43;
		constexpr std::uintptr_t PlayerTickKeeperPart = 0x004B9F57;
		// Keeper part (0x4BB2A0): free workers at the heart while the player has fewer Imps than the minimum
		// (byte 0x6F28D7). "mov eax, [eax + 9]; xor ecx, ecx" reads the Imp count (EAX = its entry, ESI = player);
		// it goes on at WorkerTopUpResume ("mov cl, [minimum]").
		constexpr std::uintptr_t WorkerTopUpCount = 0x004BB479;
		constexpr std::uintptr_t WorkerTopUpResume = 0x004BB47E;
		// The world object (pointer), and the table of every thing (creature, player, ...) by tag
		constexpr std::uintptr_t WorldPointer = 0x006E5054;
		// The game turn of the level being played, thiscall (world): world + 4 -> + 4
		constexpr std::uintptr_t WorldGameTurn = 0x00517490;
		constexpr std::uintptr_t ThingTable = 0x006EE540;
		// After the map changes: every creature of the player that is walking (states 3, 4, 7, or 6 heading for state
		// 1) gets a new path and state 1. fastcall (player). Called from three player functions that change the map.
		constexpr std::uintptr_t ResetCreatureWalks = 0x004E8D30;
		// Payday: where a creature goes for its wage (0x472390, thiscall (state block), creature at block + 8). It walks the
		// owner's rooms (player + 0x36, next + 8) for a Treasury (type 1) or a Dungeon Heart (5, room + 0x9A bit 1 clear)
		// holding gold (room + 0x49), each at its middle tile (room + 0x2B, + 0x2C), that 0x471630 says can be reached
		// (flags 0x80), and keeps the one nearest in a straight line: at 0x472446 "mov ecx, [edi+8]; add ecx, 0x1A;
		// call 0x43C260" (11 bytes; squared distance / 4096 from the creature to the place at [ebp-0x30], pushed just
		// before), "cmp eax, ebx; jnc 0x4724A2", then at 0x472455 the same sum again into EBX (best) with the room into
		// [ebp-8], up to 0x4724A2 [verified in the assembly]. Walls are not counted, so a Treasury behind a wall won over a
		// Heart a short walk away.
		constexpr std::uintptr_t PaydayRoomDistance = 0x00472446;
		constexpr std::uintptr_t PaydayKeepBest = 0x00472455;
		constexpr std::uintptr_t PaydayLoopNext = 0x004724A2;
		// The path search, cdecl (result, start x, start y, end x, end y, -2), places in 1/256 tile (12.12 positions >> 4).
		// The result (0x814 bytes): start x, y, end x, y, then at + 0x10 the number of waypoints (0 for no path) and from
		// + 0x14 the waypoints as x, y pairs, the last the end (0x4D0320, 0x4CEF40). The creature's walking rules are
		// globals set by 0x4D0E60 (thiscall (creature, place, flags)), which calls it the same way; the last search is kept
		// and handed back for the same start and end [verified in the assembly].
		constexpr std::uintptr_t PathFind = 0x004D0E10;
		// The straight-line distance, thiscall (from, to) ret 4: squared / 4096 of two 12.12 positions.
		constexpr std::uintptr_t StraightDistance = 0x0043C260;
		// Choices of a room to walk to that measure each room with StraightDistance right after the creature's own
		// reachability check for it passed (0x471630 or 0x471740 with flags 0x80, both through 0x4D0E60, so the path
		// search's walking rules are this creature's), and keep that number as the best [verified in the assembly]:
		// 0x457010 (a Treasury or Heart with more gold than the creature's + 0x3F4; calls at 0x457107 and 0x45711B),
		// 0x464400 (a Treasury or Heart with room for gold; 0x46450C, then the same sum again inline at 0x464515 into
		// EBX and the room into [ebp-4], up to 0x464562), and rooms' own "nearest room of mine for this creature"
		// (0x4D8870, 0x4DED00 the Hatchery, 0x4E0460, 0x4E2500, 0x4F1A20, 0x4F2B80, 0x4F3560, 0x4F6200). Not here: the
		// other StraightDistance calls, which are ranges, "already there" tests or come before any reachability check.
		constexpr std::uintptr_t NearestRoomDistanceCalls[] = { 0x00457107, 0x0045711B, 0x0046450C, 0x004D896C, 0x004DED9A, 0x004E0528,
			0x004E25F0, 0x004F1AEC, 0x004F2C42, 0x004F362C, 0x004F62E0 };
		constexpr std::uintptr_t GoldDropKeepBest = 0x00464515;
		constexpr std::uintptr_t GoldDropLoopNext = 0x00464562;
		// Lair state handlers, thiscall (state block) returning 0 when there is nothing to do: in a Lair with no bed of its
		// own, walk to a free spot with arrival 0x50 ("make a home"); and that arrival, which makes the bed (0x4E03F0 ->
		// 0x48AD50, the object from creature data + 0x771) and on failure walks to another spot with arrival 0x50. Neither
		// checks that the type has a bed (0x46F390, the usual way in, does).
		constexpr std::uintptr_t LairStateInRoom = 0x0046F4F0;
		constexpr std::uintptr_t MakeHomeArrival = 0x0046F6B0;
		// Workshop: whether the item being made is done, thiscall (list, work done) ret 4, and its percent done (same).
		// Both read the build time of item 0 of the list (a ring of 0x80 items of 0x10 bytes, build time a word at
		// + 0); the item being made is at index list + 0x801 (0x506930 reads it, 0x506970 moves on), count at + 0x803.
		constexpr std::uintptr_t ManufactureDone = 0x00506B50;
		constexpr std::uintptr_t ManufacturePercent = 0x00506B70;
		// Computer player, moving creatures to a threat (0x4FE0B0): "jz" past the drop when the threat's tile is the
		// computer's own, so it only tried to drop onto tiles it cannot drop on.
		constexpr std::uintptr_t ThreatDropOwnTileJump = 0x004FE5AA;
		// The same function's pick of a creature to drop at the threat (ESI the computer player, its keeper at + 0xE with
		// the creature count at + 0x16; EBX the creature): every test that rules a creature out goes to 0x4FE50D (next);
		// the last, "test byte [eax+0x686], 1; jz 0x4FE522" (9 bytes at 0x4FE504, not a worker), picks it. Then 0x48E6A0
		// (creature, keeper tag) says whether it is the keeper's: "test eax, eax; jz 0x4FE914" (8 bytes at 0x4FE544)
		// skips the drop when it is not, and the next pass picks the same creature again.
		constexpr std::uintptr_t ThreatPickLastTest = 0x004FE504;
		constexpr std::uintptr_t ThreatPickNext = 0x004FE50D;
		constexpr std::uintptr_t ThreatPicked = 0x004FE522;
		constexpr std::uintptr_t ThreatPickOwnedTest = 0x004FE544;
		constexpr std::uintptr_t ThreatPickOwned = 0x004FE54C;
		constexpr std::uintptr_t ThreatPickNotOwned = 0x004FE914;
		// The same function's other half, pulling creatures back when the slot's threat is below 0 (EDI the creature, ESI
		// the computer player): "cmp dword [edi+0x25E], 0x4C; jnz 0x4FE1D2" (9 bytes at 0x4FE1B4) picks the creature,
		// 0x4FE1BD tries the next. Then "test eax, eax; jz 0x4FE2E7" (8 bytes at 0x4FE1F1) after 0x48E6A0 skips the pick
		// up when it is not the keeper's (one it cannot lift, unconscious ones), and the next pass picks it again.
		constexpr std::uintptr_t ThreatPullLastTest = 0x004FE1B4;
		constexpr std::uintptr_t ThreatPullNext = 0x004FE1BD;
		constexpr std::uintptr_t ThreatPullPicked = 0x004FE1D2;
		constexpr std::uintptr_t ThreatPullOwnedTest = 0x004FE1F1;
		constexpr std::uintptr_t ThreatPullOwned = 0x004FE1F9;
		constexpr std::uintptr_t ThreatPullNotOwned = 0x004FE2E7;
		// The computer player's tick: fastcall (computer player). While a response slot is open (flags & 0x3C0000, the
		// count; slot index at flags >> 14 & 0xF, its state at + 0x22 + slot * 4, its threat at + 0x5A + slot * 8) only
		// the response runs; every other job (Call to Arms, building, digging, attacks) waits.
		constexpr std::uintptr_t ComputerPlayerTick = 0x00500C20;
		// ---- Computer keepers (ComputerKeepers, docs/game/computer-keepers.md) [all verified in the assembly].
		// What the computer's threat response (0x4FE0B0, at 0x4FE860) and prisoner step (0x5006D0) call to move a creature by
		// hand: the player readies it for lifting, thiscall (player, creature) ret 4 (state 0x4B, its action stopped); takes it,
		// PlayerTakeThing; checks it is held, PlayerHasThing; and drops it, PlayerDropAt (position + 0x800 or + 0x900 into
		// the tile, direction 0). Whether a creature may be lifted by a player, thiscall (creature, player tag) ret 4 (not
		// unconscious, its type liftable, the player's own or that player's prisoner, not in states 0x4C or 0xC1).
		constexpr std::uintptr_t PlayerReadyToLift = 0x004BFBD0;
		constexpr std::uintptr_t CreatureLiftableBy = 0x0048E6A0;
		// A creature's state kind, fastcall (state block, creature + 0x24E): the byte at CreatureStateInfo + 1 for its state
		// (that of + 0xDF when it is 2). The state table: 0x19 bytes a state; the response skips states whose first byte is 7
		// or 3 and creatures whose kind is 0x16.
		constexpr std::uintptr_t CreatureStateKind = 0x00478050;
		constexpr std::uintptr_t CreatureStateInfo = 0x006DA8C6;
		// A keeper spell cast on a creature (Heal and the other creature spells: the computer, 0x50361D, and the player's
		// action 0x513340 use these, not CastKeeperSpell): whether it may be cast, then the cast, both thiscall (player, spell,
		// creature tag, flag 0) ret 0xC. The cast refuses Heal on a creature at full health.
		constexpr std::uintptr_t SpellOnCreatureAllowed = 0x004BBA40;
		constexpr std::uintptr_t CastSpellOnCreature = 0x004BBF90;
		// The computer's prisoner step, thiscall (computer, budget byte) ret 4, returns what is left of the budget. It picks
		// one prisoner of a random Prison of its keeper and takes it, by the computer's level setting (+ 0x4B6 >> 28 & 3), to
		// the Torture Chamber (1), Combat Pit (2) or Temple (3), or leaves it (0); its own creatures held there go to a Lair.
		constexpr std::uintptr_t ComputerPrisonerStep = 0x005006D0;
		// Runs a player action at once on this machine, thiscall (world, action) ret 4: the action's kind at + 0xC picks
		// its handler. The computer removes its Call to Arms (0x4FF22C) with kind 0x3F: + 0 the Call to Arms object's tag
		// (player + 0x138), + 0x10 the player's tag; its handler (0x5136E0) has the player lift that object.
		constexpr std::uintptr_t WorldRunAction = 0x0050E5C0;
		// The tag (16 bit) of the thing holding the list of dead bodies: its + 0x12 the first body's tag, a body's + 0x10 the
		// next; + 0x132 set while it is being carried. The Graveyard's worker search walks it (0x46D3C0).
		constexpr std::uintptr_t DeadBodyListHolder = 0x006F2548;
		// Player actions' handlers (the table set up at 0x5124xx, a kind and its handler each), thiscall (world, action) ret 4,
		// the action + 0 the other player's tag, + 4 a value, + 0x10 the acting player's tag. Kind 0x76, an alliance offer
		// (value 1) or taking it back (0): the acting player's + 0x1B6 + other's number. Kind 0x7B, accepting one: both
		// players' offers cleared and both allies (+ 0x1AE + the other's number), with the game's messages (ComputerAllies).
		constexpr std::uintptr_t AllianceOfferAction = 0x00513EE0;
		// The ally window (window 42) opened or closed, cdecl (0, 0, interface): the ally key's (0x40635C) and the window's
		// close button. It only opens the window when the play mode (0x75AD4B) is multiplayer (3).
		constexpr std::uintptr_t AllyWindowToggle = 0x00425070;
		// The ally button beside the objectives button (window 39, its second button, x 88): its tick, cdecl (button,
		// interface), shows it (+ 0x61) only when the play mode is multiplayer; its click (0x4247F0) calls 0x425070.
		constexpr std::uintptr_t AllyButtonTick = 0x00424810;
		// The in-game options menu (Esc, window 22): its window config and button list [verified in the export: id byte 0x16,
		// buttons pointer at + 0x3E]. Buttons [reference: Flame's layout]: title, Level Objective 20,160; Game Options
		// 20,320; Load 20,480; Save 20,640; End Game 1280,160; Restart Level 1280,320; Continue 20,1100 (each 1240x72).
		constexpr std::uintptr_t EscOptionsWindowConfig = 0x00696BE8;
		constexpr std::uintptr_t EscOptionsButtons = 0x006945C8;
		constexpr std::uintptr_t AllianceAcceptAction = 0x00513FF0;
		// A keeper's mana spent each second, fastcall (player): Imps (+ 0x10D2) and traps (+ 0x10D6), the possessed
		// creature (player + 0x134; its type's cost at type data + 0x764, by level), Call to Arms (spell 3's + 0x5C) and
		// the Horned Reaper (spell 5's). The Possession spell's own cost (spell 2's + 0x5C) was never added.
		constexpr std::uintptr_t PlayerManaDrain = 0x004C17A0;
		// Game speed (world + 4, its + 8: game turns a second). The numpad keys send action 0x2D (+1 or -1; handler
		// 0x5127B0) and action 0x2E sets it (0x512800). Each ignores a speed outside 4 to 15 ("cmp eax, 4; jc" and
		// "cmp eax, 0xF; ja", 10 bytes here) and then clamps to 2 to 16, as level start does with the options' speed.
		// Work done for a keeper, thiscall (player, amount, creature) ret 8: research (0x4C2DC0) and manufacture
		// (0x4C3200). On each whole second (game turn % turns a second == 0) research adds bonuses on top of the amount:
		// player + 0x20D set: turns a second * hi word(0x6F2914) * turns a second * amount / 100; the creature's type being
		// tortured (0x4F2300, thiscall (creature, its owner's tag)): (turns a second + lo word(0x6F2914)) * turns a
		// second * amount / 100; the creature slapped (+ 0x4BB, the turn) less than hi word(0x6F2938) seconds ago:
		// turns a second * lo word(0x6F2938) * turns a second * amount / 100 (all unsigned 32 bit). Manufacture makes
		// the same calls but drops the results: it adds the amount alone to player + 0x217.
		// A creature's new owner, thiscall (creature, owner's tag) ret 4 (creature vtable + 0x24). The creature's
		// "high priority body" marks (+ 0x3F7, a bit for each player number, player + 0x10FC; shown as the Imprison
		// icon to that player, action 0x6A toggles it; Imps fetch marked unconscious bodies first, 0x46D3C0) are not
		// touched here; only the Torture Chamber's conversion (0x4F2800) clears its converter's bit.
		constexpr std::uintptr_t CreatureSetOwner = 0x0048D050;
		// Computer player drops creatures to train (0x4FF5C0; EBX's BL the creature's level, ESI the creature): near its
		// next level (+ 0x3FF above 3/4 of what it needs) or at level >= the Training Room's cap (byte 0x6F28FC, a
		// creature only trains below it, 0x485240) and below the computer's pit level (+ 0x4B2 >> 19 & 0xF): to the Combat
		// Pit (0x4FF86B). Otherwise to the Training Room (0x4FF70F), past the cap too. "jc 0x4FF86B" at 0x4FF709 (6
		// bytes) is the last pit test; 0x4FFA23 goes on to the next creature.
		constexpr std::uintptr_t ComputerTrainPitTest = 0x004FF709;
		constexpr std::uintptr_t ComputerTrainToPit = 0x004FF86B;
		constexpr std::uintptr_t ComputerTrainToRoom = 0x004FF70F;
		constexpr std::uintptr_t ComputerTrainNext = 0x004FFA23;
		constexpr std::uintptr_t TrainingLevelCap = 0x006F28FC;
		// The computer's answer to a creature's complaint (0x4F9710), "no work" (case 3): for each job the creature
		// likes, the room for it (table 0x6ED490, 0x11 bytes a job) is looked up with 0x4C6460 (thiscall (player, room
		// type, room **) ret 8: one of the keeper's rooms of that type, picked with the game's random numbers) at 0x4F9948 (ESI the creature), and the creature
		// is dropped there. Nothing checks that the room has work: creatures research only while player + 0x213 (the
		// research) is set (0x4759D0), make things only while the Workshop's list count (player + 0xA1C, a byte) is not 0.
		// Worker states for walls: reinforcing (0x466390, task kind 6, 0x453DC0 "a neutral wall to reinforce") and
		// repairing one's own damaged wall (0x466710, task kind 0x10, 0x453E30). When the wall no longer needs it, each
		// removes its task (0x508040) if the task's tile matches and its kind is right; the repair state compares the
		// kind with 6 ("cmp byte [esp+0x1C], 6" at 0x46680E, 5 bytes), so its task was never removed and the worker came
		// back to it for ever.
		constexpr std::uintptr_t RepairTaskKindTest = 0x0046680E;
		constexpr std::uintptr_t PlayerFirstRoomOfType = 0x004C6460;
		constexpr std::uintptr_t ComputerWorkRoomCall = 0x004F9948;
		// The computer's next room to build (0x4F93B0): the first type of its room list (+ 0x4C6, then every type
		// from 16) that is available and that 0x4C6460 says it has none of, at 0x4F940C and 0x4F94A6 (two "call
		// 0x4C6460", for available and for to-be-researched types). A room sold or claimed down to one tile still
		// counts, so it was never built again.
		// The planner's dig to a neutral Portal (0x4FC690, its "nothing else to build" step): 0x4C61C0 (thiscall
		// (player, room type, int position[3] *, room **, flag) ret 0x10: the player's room of that type nearest the
		// place, by first tile + 0x2D, + 0x2E) on the neutral player for a Portal (3), then at 0x4FCC12 for a Hero Portal
		// (0x19, ESI the computer player). Any other neutral room was only dug to when it was the next type to build
		// (0x4FC799). The computer's "neutral room range from heart" (+ 0x4E0), "special range" (+ 0x4DF), "special
		// search chance" (+ 0x4C5), "special find chance" (+ 0x4D5) and "build lost room after" (+ 0x4DE) are read from
		// the level and never used.
		constexpr std::uintptr_t NearestRoomOfType = 0x004C61C0;
		// The planner itself, fastcall (computer player), called only from the tick's state 0 here ("call", 5 bytes): the
		// computer's choice of its next job. It starts a dig to a place as state 7 with sub state 4 (ComputerDigPlan).
		constexpr std::uintptr_t ComputerPlannerCall = 0x0050111F;
		constexpr std::uintptr_t ComputerPlanner = 0x004FC690;
		constexpr std::uintptr_t NeutralHeroPortalCall = 0x004FCC12;
		constexpr std::uintptr_t NextRoomHasCall = 0x004F940C;
		constexpr std::uintptr_t NextRoomHasCall2 = 0x004F94A6;
		// Flame issue 80: the steering obstacles near a creature (0x4D12B0) take traps (thing + 0x12 == 3) with trap flag
		// 0x10000 only while the local player possesses (0x6ECA78): "test al, al; jz" at 0x4D1447 (84 C0 74 6B).
		constexpr std::uintptr_t TrapObstaclePossessTest = 0x004D1447;
		// Flame issue 97: a capturable room tile (room data + 0x17B & 0x10) that changes owner is added to the new
		// owner's room by "call PlayerAddRoomTile" (thiscall new owner, x, y, room type, game turn, 1, 1, 8) at 0x452D38
		// (0x452BD0, a tile's owner changed) and 0x5195D7 (case 0x16 of 0x518AD0).
		constexpr std::uintptr_t CaptureAddTileCall = 0x00452D38;
		constexpr std::uintptr_t CaptureAddTileCall2 = 0x005195D7;
		constexpr std::uintptr_t PlayerManufactureWork = 0x004C3200;
		constexpr std::uintptr_t CreatureTypeTortured = 0x004F2300;
		constexpr std::uintptr_t WorkBonusTorture = 0x006F2914;
		constexpr std::uintptr_t WorkBonusSlap = 0x006F2938;
		constexpr std::uintptr_t SpeedStepRange = 0x005127BE;
		constexpr std::uintptr_t SpeedSetRange = 0x00512809;
		// Computer player: 16 bit stores of a 32 bit threat total into its response slot (cp + slot * 8 + 0x5A), each
		// "mov word [...], reg" of 5 bytes, followed by its resume address. 0x4F9B90 and 0x4FA000 (two events): enemy
		// threat * cp + 0x4DA / 100 - own threat (DX), and minus own threat (AX after neg); 0x4FE9xx (an attack task):
		// own army's threat / 2 (AX).
		constexpr std::uintptr_t ThreatStoreA = 0x004F9F1E; // [esi + ebp*8 + 0x5A], dx
		constexpr std::uintptr_t ThreatStoreB = 0x004F9F85; // [esi + ebp*8 + 0x5A], ax
		constexpr std::uintptr_t ThreatStoreC = 0x004FA37A; // [esi + ebx*8 + 0x5A], dx
		constexpr std::uintptr_t ThreatStoreD = 0x004FA3B6; // [esi + ebx*8 + 0x5A], ax
		constexpr std::uintptr_t ThreatStoreE = 0x004FEF82; // [ebp + edi*8 + 0x5A], ax
		// Computer player gold [verified in the assembly]. The gold search, thiscall (computer player), plain ret: clears
		// and fills four gold areas at + 0x2E (8 bytes each: x word, y word, gold total dword; nearest to its rooms
		// first). Each area is a flood fill of tiles whose terrain has a gold value (terrain data + 0x185, gems too), its
		// place the nearest tile to the middle that is not impenetrable. + 0x9A, the area in use, is only ever set to 0.
		constexpr std::uintptr_t ComputerGoldSearch = 0x00501C10;
		// The room planner (0x4FC690), when the next room costs more than the keeper has: "xor eax, eax; mov ecx, esi;
		// mov al, [esi + 0x9A]" (10 bytes) starts copying area + 0x9A into the dig target (+ 0x72, + 0x74) with no test
		// that the area holds gold (0x4FD590 tests + 0x32), then rescans and goes to state 5 (dig to gold). Resume at the
		// copy (EAX the area, ECX the computer player); 0x4FC9E9 is its "pop edi; pop esi; pop ebx; mov esp, ebp".
		constexpr std::uintptr_t ComputerPoorDigToGold = 0x004FC9AE;
		constexpr std::uintptr_t ComputerPoorDigResume = 0x004FC9B8;
		constexpr std::uintptr_t ComputerPlannerReturn = 0x004FC9E9;
		// State 7 of the computer player (plan a dig from + 0x76 to the target at + 0x72), thiscall (computer player,
		// budget) ret 4, returning the budget left in AL; called only from the tick's switch, "call" (5 bytes) here.
		// State 5 (0x4FD660) starts a dig to gold as state 7 with sub state 6 (flags 0x19C00000; state is flags >> 22 &
		// 0xF, sub state flags >> 26 & 0xF). It ends in state 6 (tag gold around + 0x76) or, with the target outside
		// the computer's build area, state 4.
		constexpr std::uintptr_t ComputerDigPlanCall = 0x00501226;
		constexpr std::uintptr_t ComputerDigPlan = 0x004FDC50;
		// The computer's search for a room's place (0x5012A0, from state 1 0x4FCE70), each tile of the square: ECX the
		// tile's terrain data, EAX the tile. "test byte [ecx + 0x17B], 8; jnz 0x5015BB" (9 bytes) takes any tile that
		// can be dug as good, gems too (taggable and impenetrable, so never dug away); the build (state 3, 0x4FD2B0)
		// then waits on that tile for ever. 0x501592 goes on with the other tests ("mov dl, [ecx + 0x1CB]"), 0x5015D5
		// is the place refused ("mov [esp + 0x28], ebx").
		constexpr std::uintptr_t ComputerRoomTileDiggable = 0x00501589;
		constexpr std::uintptr_t ComputerRoomTileOtherTests = 0x00501592;
		constexpr std::uintptr_t ComputerRoomTileGood = 0x005015BB;
		constexpr std::uintptr_t ComputerRoomTileBad = 0x005015D5;
		// Creature melee hit (0x498E30): after the angle from target to attacker (0x65FB54, cdecl (dx, dy)), "and eax,
		// 0xFFFF; add esp, 8" (8 bytes), then "and eax, 0x7FF" at the resume address. ESI is the target creature.
		constexpr std::uintptr_t BackstabAngle = 0x004990DB;
		constexpr std::uintptr_t BackstabAngleResume = 0x004990E3;
		// A creature choosing a spell to cast (0x45CB00, skipped for workers: creature data + 0x686 flag 1): for a spell whose flags (spell
		// data + 0x27) have 2 and not 1 or 4, it looks up the spell's shot (spell + 0x44) with the world's getShotTypeData (vtable
		// + 0x1B0) and reads "cmp byte [eax + 0x6A], 4; jnz 0x45CE43" with no null check. A spell with no shot (the Imp's Teleport)
		// on a creature that is not a worker gives null and crashed here. Next spell at CreatureSpellNext, else on at
		// CreatureSpellShotResume.
		constexpr std::uintptr_t CreatureSpellShotTest = 0x0045E148;
		constexpr std::uintptr_t CreatureSpellShotResume = 0x0045E152;
		constexpr std::uintptr_t CreatureSpellNext = 0x0045CE43;
		// Leaving the dungeon (state handler 0x45A000, fastcall (state block)): when the creature stands on its owner's Portal, or
		// its flags (creature + 0x3E6) have 0x4000, it looks up the room under it, "mov ecx, edi; call 0x4559B0" (EDI = the
		// tile; 0x4559B0 gives the room thing of the tile's room tag, null for none), then reads the room's tile at + 0x27 with no
		// check. With the flag set and no room under the creature it crashed (0x45A059). LeavingRoomResume goes on with the room
		// in EAX; LeavingNotThere is the handler's own "not at the Portal yet" return (0).
		constexpr std::uintptr_t LeavingRoomLookup = 0x0045A046;
		constexpr std::uintptr_t LeavingRoomResume = 0x0045A04D;
		constexpr std::uintptr_t LeavingNotThere = 0x0045A0C7;
		constexpr std::uintptr_t TileRoomThing = 0x004559B0;
		// A worker's idle state (0x463DF0, fastcall (state block)) starts "mov eax, [esi + 8]; mov cx, [eax + 0x28]; cmp cx,
		// [neutral player tag]; jnz": a neutral worker goes to state 0xC (ImpIdleNoWork, "push 0; push 0xC; call 0x476D30") and
		// returns. Every other owner goes on to the work search, which reads the owner's task list (player + 0x1105) with no
		// check; the Good player has none (PlayerInitTaskSkip), so a hero worker in this state crashed (0x508210 in multiplayer).
		constexpr std::uintptr_t ImpIdleOwnerTest = 0x00463DF7;
		constexpr std::uintptr_t ImpIdleOwnerResume = 0x00463DFE;
		constexpr std::uintptr_t ImpIdleNoWork = 0x00463E07;
		// Sets the path search's walking rules from a creature, then searches, stdcall (creature, place, flags) ret 0xC (ECX is
		// not read). Reads the creature's owner (creature + 0x2A) and its + 0x10FC with no check; a creature with no owner
		// crashed here (0x4D0EA2, from the computer player's 0x4FE9C0).
		constexpr std::uintptr_t CreaturePathRules = 0x004D0E60;
		// A room's turn, fastcall (room): the type's own tick (if any), then 0x4E7CD0, which reads the room's type data
		// (room + 0x19) with no check (crash at 0x4E7CDC with none).
		constexpr std::uintptr_t RoomTurn = 0x004E4B00;
		// The engine's world (a pointer). At + 0x326 its per-tile lists of engine things: + 4 the heads (16 bit each, row by
		// row), + 8 the width, + 0xC the height. EngineTileList (0x4435E0, thiscall (lists, x, y) ret 8) gives a tile's head,
		// or null outside the grid; EngineThingMove uses it with no check, so an engine thing placed off the map crashed
		// (0x446F65).
		constexpr std::uintptr_t EngineWorld = 0x006DA458;
		// The world's room array: made by RoomsCreate, thiscall (rooms, world) ret 4, as 96 * 7 = 0x2A0 rooms of 0xA9 bytes
		// with the count in front ("push 0x1BBA4" to the allocator, "push 0x2A0" and "mov [eax], 0x2A0" for the
		// constructor loop, "cmp eax, 0x1BBA0" ending its setup loop); a second loop over all of them ends with
		// "cmp ecx, 0x1BBA0" (0x4EC3F7), and making a room stops at "cmp [esi + 0x12], 0x2A0" (0x4EC495). The four
		// byte values sit at these places.
		constexpr std::uintptr_t RoomsCreate = 0x004EC000;
		constexpr std::uintptr_t RoomsAllocSize = 0x004EC01C;
		constexpr std::uintptr_t RoomsConstructCount = 0x004EC044;
		constexpr std::uintptr_t RoomsStoredCount = 0x004EC050;
		constexpr std::uintptr_t RoomsSetupEnd = 0x004EC0F5;
		constexpr std::uintptr_t RoomsResetEnd = 0x004EC3F9;
		constexpr std::uintptr_t RoomsMakeLimit = 0x004EC498;
		// Edge scrolling in the interface's key tick (0x406DF0): the four jumps that skip a move when the pointer is not
		// within 5 pixels of an edge (jge, jle, jge, jle), with their opcodes.
		struct EdgeScrollSkip {
			std::uintptr_t address;
			std::uint8_t opcode;
		};
		constexpr EdgeScrollSkip EdgeScrollSkips[] = { { 0x00406E71, 0x7D }, { 0x00406E83, 0x7E }, { 0x00406E97, 0x7D }, { 0x00406EAD, 0x7E } };
		// "cmp eax, 0xF; jle +0x18": a bonus of 15% or less is none (EDX already holds the plain damage). jmp = never.
		constexpr std::uintptr_t MeleeBonusTest = 0x00499122;
		// Whether a creature can be attacked (0x45A8B0, fastcall (creature)): "mov eax, [esi + 0x25E]" (6 bytes) starts the
		// test of its state's flags (0x6DA8C8 + state * 0x19, bit 4: a sleep-type state); the resume address follows it, and
		// the skip address is past the test's "jnz" (on to the attacker slots).
		constexpr std::uintptr_t AttackableStateTest = 0x0045A93F;
		constexpr std::uintptr_t AttackableStateResume = 0x0045A945;
		constexpr std::uintptr_t AttackableStateSkip = 0x0045A952;
		// Attaching a map tile to a room (0x450770, thiscall (map, x, y, room tag, player, flag, flag) ret 0x18):
		// "push 0; mov ecx, esi; call 0x452B70" (9 bytes) sets the tile's burn level to 0; resume after it. 0x452B70 is
		// thiscall (tile, level) ret 4: tile + 0xB bits 1-4.
		constexpr std::uintptr_t RoomAttachBurnReset = 0x004507B5;
		constexpr std::uintptr_t RoomAttachBurnResume = 0x004507BE;
		constexpr std::uintptr_t TileSetBurnLevel = 0x00452B70;
		// Player builds a room tile: the call to the rooms' add-tile event, thiscall (world + 0x9BE, x, y, room type,
		// player tag, rooms left (byte: 96 - player + 0x10F9), signed byte* rooms made, orientation) ret 0x1C.
		constexpr std::uintptr_t BuildRoomTileCall = 0x004C5CC5;
		constexpr std::uintptr_t RoomsAddTile = 0x004ED1A0;
		// Player sells a room tile: the call to the rooms' remove-tile event, thiscall (world + 0x9BE, x, y, rooms left
		// (byte), signed byte* rooms made) ret 0x10. The room's other tiles are attached again with that many new rooms
		// allowed (0x4ED7B0); a tile that then fits nowhere is left with no room.
		constexpr std::uintptr_t SellRoomTileCall = 0x004C5E3B;
		constexpr std::uintptr_t RoomsRemoveTile = 0x004ED440;
		// The drop action (0x4C0EE0): its call of the player's drop, thiscall (player, int position[3], u16* direction)
		// ret 8. The interface's drop rules, thiscall (interface, thing, tile x, tile y) ret 0xC: of the interface it only
		// reads the player tag (+ 8, 16 bit) and the world (+ 0x53).
		constexpr std::uintptr_t DropActionDropCall = 0x004C0F70;
		constexpr std::uintptr_t PlayerDropAt = 0x004BC710;
		constexpr std::uintptr_t InterfaceDropAllowed = 0x0040D8F0;
		// Dungeon Heart room tick (0x4D9A60, thiscall (room), raw bytes in our export): EAX = heart object health * 100 /
		// the maximum (ECX the health; both 0 with no heart object), then "cmp eax, 50; jnz" (5 bytes) raises event 0x27,
		// and at the next address "cmp eax, 10" raises 0x28, both through the event list (0x4C4600) at 0x4D9AF7.
		constexpr std::uintptr_t HeartWarningCompare = 0x004D9ACB;
		constexpr std::uintptr_t HeartWarningFifty = 0x004D9AD0;
		constexpr std::uintptr_t HeartWarningTen = 0x004D9AE2;
		// Hero party spawn (trigger action 0xE), thiscall (world, party index, action point, invasion flag) ret 0xC, 1 done.
		// Each of up to 16 members is made by 0x519B20 (thiscall, ret 0x10, 0 when no creature could be made); its result is
		// tested at 0x51A274 ("test eax, eax; jz 0x51A756", 8 bytes, 0x51A756 returns 0 with the party half made). After the
		// last member the finish code at 0x51A5E2 (same stack as the loop) counts the party, finds the leader (creature
		// + 0x46F bit 2; pointer kept at [esp + 0x88], tag in DI, both 0 for none), at 0x51A66A ("mov eax, [esp+0x18];
		// test eax, eax; jz 0x51A6CF", 8 bytes) plays effect 0x2B at the leader, links the followers, and at 0x51A73A
		// ("mov eax, [esp+0x88]; mov [eax+0x3E1], bl", 13 bytes) gives the leader its place in the party; 0x51A747 returns 1.
		// Loads a PNG picture by name, cdecl (name), through the bridge object (0x795700) method + 0x11C; returns a picture
		// record of 40 bytes ({ red, green, blue, alpha masks, bits per pixel, bytes-per-pixel flag, pixels, width, height,
		// row pitch }) or 0 when the file is missing. Its one caller (0x5912D3) reads width and height (+ 0x1C, + 0x20) and
		// copies the pixels (0x5914E0) without a check; the record is not freed there.
		constexpr std::uintptr_t LoadPngPicture = 0x0059A4B0;
		// Converts a creature type record as read from a creature list (0x1549 bytes) into the game's own, thiscall
		// (type, record) ret 4; its one caller is the list reader (0x56A41A). Animation n of a record is a 0x54-byte
		// resource at + 0x20 + 0x54 * n, its file name first (10 Stunned, 11 In Hand).
		constexpr std::uintptr_t CreatureRecordConvert = 0x00568E30;
		// Builds the meshes of a room tile drawn by the bridge object (called at 0x43E3E0 for room terrain, terrain flag
		// 0x10), thiscall (bridge, x, y, tile, terrain data, mesh arrays) ret 0x14. It takes the tile's room as 0x4559B0
		// does (ThingTable[(tile + 2, 16 bit) & 0xFFF]) and reads the room's data (+ 0x19) with no check.
		constexpr std::uintptr_t RoomTileMeshes = 0x00443610;
		// The sound list thread's stop (0x60D630, thiscall (thread object), from its destructor 0x60D5C0): sets + 0x39
		// (exit) and + 0x3C (wake, InterlockedExchange), then at 0x60D64A waits for + 0x38 (stopped) in a loop that never
		// gives up the processor ("mov al, [esi+0x38]; test al, al; jnz +7; mov al, [esi+0x38]; test al, al; jz -7",
		// 14 bytes, ESI the object); 0x60D658 goes on.
		// The player interface's push of an action, thiscall (interface, action) ret 4: counts it (+ 0xA) and sends it
		// through its session (+ 4) with SessionPushAction.
		constexpr std::uintptr_t InterfacePushAction = 0x004346E0;
		// A text input button's configure, thiscall (button, config) ret 4: the input's character limit (button + 0x280)
		// is the config's + 0x1A, or 11/16 by keyboard layout when that is -1. The limit counts the closing 0, so it holds
		// one character fewer. The TCP/IP menu's port box is button id 0x212 with a limit of 5 (4 digits).
		constexpr std::uintptr_t TextInputConfigure = 0x0052AA10;
		// The front end component (the menus), and its menu action handler, cdecl (argument, action, front end): 0x58 with
		// argument 0x22 opens the map list (window 34) from the skirmish screen, 0x5A starts the skirmish (play mode 2,
		// local player 3, level name from front end + 0x6580, then the game component), 0x18 leaves the skirmish screen,
		// 0x4E is the map list's tick (keep the clicked map) and 0x4F its cross (back to the map chosen before, + 0x6033).
		constexpr std::uintptr_t FrontEndComponent = 0x0070D6D8;
		constexpr std::uintptr_t FrontEndMenuAction = 0x005306F0;
		// Hides (0) or shows (1) a front end window, cdecl (show, window, front end) (Flame calls it changeGui). Window 7 is
		// the briefing: its tick sends action 0x0C (start the game component with what is set up), its cross 0x0A.
		constexpr std::uintptr_t FrontEndChangeWindow = 0x005391F0;
		// The menu step that shows the skirmish screen once the camera has flown there, cdecl (front end): shows window 9
		// and runs action 0x15 (the skirmish screen's set up, its map list). Reached from the Single Player menu's Skirmish
		// button (click 0x538000) and on the way back from a skirmish. (A menu button's click, 0x528610, calls the button's
		// action with config + 0x16 and + 0x1A, then hides the button's window when config + 0x12 is set, then shows the
		// window config + 0xE names: an action on its own switches no windows.) The same function as SkirmishSetup, which
		// SkirmishSwapKeeper hooks; it calls CustomCampaign from there.
		constexpr std::uintptr_t SkirmishScreenStep = 0x00538AC0;
		// Menu window titles are pictures made once when the front end starts (0x536850, from the text ids at 0x6B8468):
		// TitleBake is thiscall (front end; settings), the settings packed: text, picture, second picture, area {0, 0, 640,
		// 70}, size out (4 ints), colour (5 bytes), 0, byte 3, font 9 (8 when the first try is 630 or more wide), 2.
		// A picture is a 0x28-byte record: ImageCreate thiscall (record; {width, height}, pixel format, 0, 0) sets it up,
		// ImageAllocate thiscall (record; result out, 0 when done) gives it pixels (+ 0x18, + 0x20 * + 0x24 bytes).
		// Draws a picture record into a frame at x, y (frame pixels, no scaling): thiscall (front end + 0x30D3F; out,
		// frame (front end + 0x2DD65), x, y, picture, source area or null, 0), ret 0x1C. The picture's format must be the
		// game's (ImagePixelFormat), as ImageCreate makes it. ImageFree, fastcall (record), frees a record's pixels.
		constexpr std::uintptr_t PictureDraw = 0x0052CF90;
		// The 3D engine's camera as it last drew the world (set by 0x575A00 from the camera it is given): position (3
		// floats, tiles), rotation (9 floats, row major, view to world: 0x594E70 multiplies a view direction by it in the
		// screen-to-world code 0x572920), focal length (pixels), the viewport (left, right, top, bottom) and its middle.
		// The projection (0x575F10): screen = middle + focal * view.xy / view.z. Read by the ray tracer.
		// 0x575A00 itself, cdecl (camera, light scale): the world drawn from that camera (its only caller is 0x5990E5, in the
		// engine interface's frame 0x598880); the tiles in view are found from the camera it sets. MenuCamera hooks it.
		constexpr std::uintptr_t EngineDrawWorld = 0x00575A00;
		constexpr std::uintptr_t EngineCameraPosition = 0x00760AB8;
		constexpr std::uintptr_t EngineCameraRotation = 0x00760AC4;
		constexpr std::uintptr_t EngineCameraFocal = 0x00760AE8;
		constexpr std::uintptr_t EngineCameraCenterX = 0x00760AFC;
		constexpr std::uintptr_t EngineCameraCenterY = 0x00760B00;
		// The bridge's vtable (Flame: CBridge), to check a bridge pointer before reading its lights.
		constexpr std::uintptr_t BridgeVtable = 0x0066CC94;
		// Builds the results screen's table after a game, fastcall (front end): front end + 0x3033C, one row per player
		// (0x370 bytes each), the count by the game type copy 0x75AD4F (2 skirmish: the chosen skirmish map record's
		// players, + 0x80 of record + 0x6608 in + 0x657C; 1 and 4 one row). The skirmish results window (its list at
		// 0x6B1868, widget 195 drawn by 0x53D550) reads the table without a check.
		constexpr std::uintptr_t SkirmishResultsTable = 0x0053C520;
		constexpr std::uintptr_t ImageFree = 0x005B5310;
		// The briefing window (7): its config (first byte the window id, its button list at + 0x3E) and the game's list.
		// The list's boxes take the right of the window from x 764 (2560-wide layout); the left is empty.
		constexpr std::uintptr_t BriefingWindowConfig = 0x006AEF38;
		constexpr std::uintptr_t BriefingButtons = 0x006AEF80;
		constexpr std::uintptr_t TitleBake = 0x00536370;
		// The skirmish map list's background picture (a picture record; its columns, the size column's tinted green),
		// drawn by the list frame widget 231 (0x541940) through the picture draw 0x52CF90, which takes the width from
		// + 0x1C and the height from + 0x20 and steps rows by the pitch (+ 0x24), so a smaller width crops its right side.
		constexpr std::uintptr_t MapListBackground = 0x007401F0;
		// The map list's row highlight picture (the chosen and pointed rows, drawn at the background's left edge by the
		// list's draw 0x5410C0); it also has a green part over the size column.
		constexpr std::uintptr_t MapListRowHighlight = 0x00740218;
		// The chosen map's details (widget 468): the name in a banner, then "Max Players : <second field>" (text 0x5D4,
		// format "%s : %s"), then the third field, each skipped when the chosen row has no such field before the list's
		// 0xFFFF. cdecl (widget, front end); reads the list at SkirmishMapList and the row at MapListChosenRow.
		constexpr std::uintptr_t MapListDetails = 0x00540600;
		constexpr std::uintptr_t ImageCreate = 0x005B5270;
		constexpr std::uintptr_t ImageAllocate = 0x005B52C0;
		constexpr std::uintptr_t ImagePixelFormat = 0x0079D830;
		// A text from the level's briefing table, cdecl (id), game text (an empty one when the table is not loaded). The table
		// is loaded by 0x553800 (level text number; names at 0x6BC100). Ids 0 and 1 are drawn as the level's name, 2 in the
		// briefing's first box and first in the in-game objectives (after main text 0x580), 3 in the briefing's tall box and,
		// with 4 and 5, after main text 0x581 in the objectives (0x4207E0) [unverified: what the stock texts say].
		constexpr std::uintptr_t BriefingText = 0x00553AC0;
		// The skirmish map list (raw bytes in our export): a wide text of 4 fields per map (name, players, size, the map's
		// file field), each ended by 0, the list by 0xFFFF; made from GameAlloc by 0x53FEB0 when the front end starts.
		// Its row count (-1 = count again; 0x540B20 counts the 0s / 4), the clicked row (0x5416E0, cdecl (row, ?, front
		// end), stores it here, then loads that map's preview by its name field).
		constexpr std::uintptr_t SkirmishMapList = 0x00740354;
		constexpr std::uintptr_t SkirmishMapListCount = 0x006B442C;
		constexpr std::uintptr_t MapListChosenRow = 0x00740348;
		constexpr std::uintptr_t MapListClick = 0x005416E0;
		// The game's start-up (0x5A5DA0, cdecl (argc, argv), called once at 0x64780B). It first makes "DKII MUTEX"
		// (0x5BAE70) and quietly stops when the mutex was already there (another copy running). Then each of these calls
		// (a "call rel32", result 0 = failed) ends it without a word: the command line (0x5A63B0, cdecl (argc, argv)),
		// fonts and texts (0x552F10, no arguments), the window (0x557CB0, thiscall on 0x756EE8), speech (0x567F90,
		// thiscall on 0x75B8E8, only with sound), the network library (0x559BE0, thiscall on 0x758160), the Windows check
		// (0x557FB0, thiscall on 0x756EE8) and the components (0x552BE0, no arguments).
		constexpr std::uintptr_t GameStartupCall = 0x0064780B;
		constexpr std::uintptr_t GameStartup = 0x005A5DA0;
		constexpr std::uintptr_t StartupCommandLineCall = 0x005A5FAC;
		constexpr std::uintptr_t StartupCommandLine = 0x005A63B0;
		constexpr std::uintptr_t StartupFontsCall = 0x005A5FBC;
		constexpr std::uintptr_t StartupFonts = 0x00552F10;
		constexpr std::uintptr_t StartupWindowCall = 0x005A60DB;
		constexpr std::uintptr_t StartupWindow = 0x00557CB0;
		constexpr std::uintptr_t StartupSpeechCall = 0x005A6187;
		constexpr std::uintptr_t StartupSpeech = 0x00567F90;
		constexpr std::uintptr_t StartupNetworkCall = 0x005A6199;
		constexpr std::uintptr_t StartupNetwork = 0x00559BE0;
		constexpr std::uintptr_t StartupWindowsCheckCall = 0x005A61D0;
		constexpr std::uintptr_t StartupWindowsCheck = 0x00557FB0;
		// Inside it: "push 0; push 0; push 6; call 0x557FD0" (Windows at least 6.0 by GetVersionExA, stdcall (major,
		// minor, service pack)), then "neg eax; sbb eax, eax; inc eax": the game only passed on Windows before Vista,
		// unless Windows reported an older version to it. The "push 6" is at 0x557FB4.
		constexpr std::uintptr_t WindowsCheckMajorPush = 0x00557FB4;
		constexpr std::uintptr_t StartupComponentsCall = 0x005A61F8;
		constexpr std::uintptr_t StartupComponents = 0x00552BE0;
		// The multiplayer session list (front end 0x54D370, thiscall (front end), raw bytes in our export; disassembled
		// with ml + dumpbin). Sessions: count 0x73FE74, array 0x73FE78 of 0xA4-byte entries (+ 0 version, major << 16 |
		// minor; + 0x28 players in it; + 0x40 map info, 12 bytes: + 0x40 bits 0..6 computer players, + 0x42 (16 bit) the
		// map's players, + 0x41 name length, + 0x44 name hash, + 0x48 file check; + 0x64 name, wide). Each entry's text is
		// name, "#players / max#", map name, "#major.minor" (built in [esp + 0x30], 64 characters, at 0x54D548 every
		// path has it) and the separator. Joinable (front end + 0x602B + index, a byte; written by 0x54D58C) when players
		// < max, the version equals ours (0x6BC430 major, 0x6BC434 minor), the file check equals ours (0x7962A0) and max
		// > 1. At 0x54D548 "mov eax, [0x6BC430]" (5 bytes), at 0x54D58C "test ebp, ebp; jnz +5; mov ebp, 4" (9 bytes).
		constexpr std::uintptr_t SessionListVersionDone = 0x0054D548;
		constexpr std::uintptr_t SessionListVersionResume = 0x0054D54D;
		constexpr std::uintptr_t SessionListJoinableDone = 0x0054D58C;
		constexpr std::uintptr_t SessionListJoinableResume = 0x0054D595;
		constexpr std::uintptr_t SessionCount = 0x0073FE74;
		constexpr std::uintptr_t SessionArray = 0x0073FE78;
		// (The game's version is GameVersionMajor / GameVersionMinor, above.)
		constexpr std::uintptr_t GameFileCheck = 0x007962A0;
		// Finds a session's map among ours, thiscall (front end, map info, wide name out) ret 8: 1 found (its name), 0 not
		// (text 0xC06). Matches by the map info's name length (+ 1) and name hash (+ 4).
		constexpr std::uintptr_t SessionMapLookup = 0x0053ED60;
		constexpr std::uintptr_t SoundThreadStopWait = 0x0060D64A;
		constexpr std::uintptr_t SoundThreadStopResume = 0x0060D658;
		// Loading a saved game (in the game component's loop 0x525370): from 0x52555E to 0x5255AF (0x51 bytes) the save's
		// name (wide, game config 0x75AD47 + 0x90, as 0x55D550 returns it) is copied into a 64-character buffer, turned
		// into the code page's text in a 64-byte one (0x5557E0, WideCharToMultiByte), then "%s%s" of the saves folder
		// (0x758754, a full path) and that name is written into a 64-byte buffer at [esp + 0x114] with no limit. At
		// 0x5255CD "lea eax, [esp+0x114]" (7 bytes) passes it to the save loader (0x50E920); nothing else reads them.
		constexpr std::uintptr_t SaveLoadPathBuild = 0x0052555E;
		constexpr std::uintptr_t SaveLoadPathResume = 0x005255AF;
		constexpr std::uintptr_t SaveLoadPathUse = 0x005255CD;
		constexpr std::uintptr_t GameConfigSaveName = 0x0075ADD7;
		constexpr std::uintptr_t SavesFolder = 0x00758754;
		constexpr std::uintptr_t HeroPartySpawnFailTest = 0x0051A274;
		constexpr std::uintptr_t HeroPartySpawnNext = 0x0051A27C;
		constexpr std::uintptr_t HeroPartyFinish = 0x0051A5E2;
		constexpr std::uintptr_t HeroPartyLeaderEffect = 0x0051A66A;
		constexpr std::uintptr_t HeroPartyLeaderEffectResume = 0x0051A672;
		constexpr std::uintptr_t HeroPartyLeaderEffectSkip = 0x0051A6CF;
		constexpr std::uintptr_t HeroPartyLeaderPlace = 0x0051A73A;
		constexpr std::uintptr_t HeroPartyDone = 0x0051A747;
		// Bump mapping: the game's setting (video settings 0x759A78 + 0x98; 0 off, 1 du/dv, 2 with luminance; written by
		// 0x566860, which also saves it as "BumpMappingConfig"). Read by "mov eax, [0x759B10]" (5 bytes) where the engine
		// loads its textures (0x59856B: when not 0, also BumpWater, BumpWaterBumpMap, BumpWaterEnvMap and the same for
		// lava) and where it starts (0x59D951: 1 gives engine flag 0x10, 2 gives 0x20).
		constexpr std::uintptr_t BumpSetting = 0x00759B10;
		constexpr std::uintptr_t BumpSettingTexturesRead = 0x0059856B;
		constexpr std::uintptr_t BumpSettingEngineRead = 0x0059D951;
		// Model detail. The models are progressive meshes. The game's "PMesh Reduction Level" setting (video settings + 0xA4,
		// 0 when not saved) is read once where the engine starts, "mov eax, [0x759B1C]" (5 bytes) at 0x59864C, and handed to
		// 0x5747C0, which keeps it at 0x760AB0; in play mode 5 the engine is given 16 instead (0x598648, "push 0x10").
		// The two mesh draw set-ups (0x580FC5 and 0x584A05) work out each mesh's detail from its depth and size,
		// v = (460 / focal * depth - t) / (10 - t) - level / 16 with t = 1 + 6 * min(radius, 0.5), kept to 0..1 and times
		// 12 (mesh + 0x70 / + 0x7C). 0 is the whole mesh: a mesh with flag 0x4000 skips the sum and gets 0. A level of 16
		// or more makes every v 0, every mesh whole at any distance [verified in the assembly].
		constexpr std::uintptr_t MeshReductionSetting = 0x00759B1C;
		constexpr std::uintptr_t MeshReductionEngineRead = 0x0059864C;
		constexpr std::uintptr_t EngineMeshReduction = 0x00760AB0;
		// The engine's draw of the world (0x58F640): its queue is grouped into batches of the same textures and states; for
		// each, 0x589D90 starts it (cdecl (batch)), each queued primitive adds its triangles through its vtable + 4
		// (thiscall (primitive, index, entry) ret 8), and 0x58A150 draws it (cdecl ()); the draw calls happen there, or
		// inside an add when the buffer is full (0x58A000) [verified in the assembly]. The models' adds: creatures'
		// meshes (CEngineAnimMesh, vtable 0x66FD64) 0x5848B0 and objects' (CEngineDynamicMesh, vtable 0x66FD1C) 0x582CE0
		// [vtables verified; class names reference: Flame's mapping]. Terrain is drawn by other primitives: each tile's
		// meshes (floors, walls, wall tops) are static meshes (CEngineStaticMesh, vtable 0x66FD8C, made by the engine
		// interface's + 0xF0 0x59A200 and + 0xF4 0x59A050, called per tile from 0x43C310), whose add is 0x586150
		// (mov eax, [ecx+0x2C]; xor edx, edx; mov dx, [ecx+0x1A]) [verified in the assembly]. Its + 0xF0 takes a last
		// byte 1 (blue) or 2 (red) that tints the mesh and sets its flag 0x200 (the dig and highlight colors).
		constexpr std::uintptr_t EngineBatchBegin = 0x00589D90;
		constexpr std::uintptr_t EngineBatchDraw = 0x0058A150;
		constexpr std::uintptr_t AnimMeshAddTriangles = 0x005848B0;
		constexpr std::uintptr_t DynamicMeshAddTriangles = 0x00582CE0;
		constexpr std::uintptr_t StaticMeshAddTriangles = 0x00586150;
		// Fog of war (fog_smoothing) [verified in the assembly]. The tile drawer's 0x43C310 (thiscall (drawer, x, y, ...)
		// ret 0x10; vtable 0x66CDC4; push -1; push 0x64A824) makes one tile's meshes: 0x43E320 (thiscall (drawer, x, y,
		// terrain data, lists) ret 0x10; sub esp, 8; push ebx; push ebp; push esi; mov ebx, [esp+0x1C]) lists them, and
		// for a tile the player has not seen it asks the world's terrain getter 0x508DD0 (thiscall (world, id) ret 4;
		// mov eax, [esp+4]; mov ecx, [ecx+0x15A4]; world vtable 0x66E3EC + 0x70) for terrain 0x1B (Fog Of War, drawn with
		// the Rock meshes) in place of the tile's own. Then 0x43C310 makes each piece through the engine interface's
		// + 0xF0 / + 0xF4, and last, on some open tiles, a dark lid: terrain 0x1B asked for again, its mesh made through
		// + 0xF4 with flags 0x2090, its color by the tile's distance from the view's middle. 0x59A050 places a piece at
		// (x + 0.5, y + 0.5): tile (x, y) covers world x to x + 1. Every static mesh is made by 0x585F90 (thiscall (mesh,
		// place, mesh data, texture, flags, color, scale, 0, highlight) ret 0x20; push -1; push 0x64FBF3), flags kept at
		// mesh + 0x10. A batch's vertex count is 0x76F314 (the draw 0x58A000 hands it to DrawIndexedPrimitive, vertices
		// from 0), its triangle count 0x76C2E4; batches with flag 0x200 (batch + 0x10) are gathered and drawn later.
		// The + 0xF4 itself (0x59A050), thiscall (interface, x, y, mesh number, turn 0 to 3 of the table at 0x795640 (0 none),
		// color (3 bytes), flags, ?, scale (4096 is 1), tint) ret 0x24; push -1; push 0x6500DB. Floors that are one mesh (the dirt
		// path's, terrain data + 0xF) come through here with turn 0, made again every frame. A mesh number is an index of the
		// names at *(0x766A6C) (0xC bytes each, the name first); 0x57EF30, cdecl (name, load now, 1, kind 2), gives a name's
		// number, adding it when new; its file is then read when it is first drawn (0x57ED30) [verified in the assembly].
		constexpr std::uintptr_t TilePieceMake = 0x0059A050;
		constexpr std::uintptr_t MeshNumberByName = 0x0057EF30;
		constexpr std::uintptr_t MeshNames = 0x00766A6C;
		// How many names the list holds (the list object is at 0x766660, its count at +0x400) [verified in the assembly].
		constexpr std::uintptr_t MeshNameCount = 0x00766A60;
		constexpr std::uintptr_t TileMeshes = 0x0043C310;
		constexpr std::uintptr_t TileMeshList = 0x0043E320;
		constexpr std::uintptr_t WorldTerrainData = 0x00508DD0;
		constexpr std::uintptr_t StaticMeshConstruct = 0x00585F90;
		constexpr std::uintptr_t EngineBatchVertexCount = 0x0076F314;
		constexpr std::uintptr_t EngineBatchCurrent = 0x0076C2F0;
		constexpr std::uint32_t FogTerrainId = 0x1B;
		// rock_smoothing: seen Rock (2), Gold (6) and Gems (7) are shaped as the fog's Rock blocks are [verified: the ids in
		// Terrain.kwd, record + 0x1D6; Fog Of War there is 27, the id the game asks for]. A tile's terrain id from its terrain
		// data: (data - *(world + 0x15A4)) / 0x1CC, the world being *(*(drawer + 4) + 0x14) [verified in 0x43E320 and
		// 0x508DD0].
		constexpr std::uint32_t RockTerrainId = 2;
		constexpr std::uint32_t GoldTerrainId = 6;
		constexpr std::uint32_t GemsTerrainId = 7;
		constexpr std::uintptr_t DrawerBridge = 0x4;
		constexpr std::uintptr_t BridgeWorld = 0x14;
		constexpr std::uintptr_t WorldTerrainTable = 0x15A4;
		constexpr std::uintptr_t TerrainDataSize = 0x1CC;
		// The engine's flags (0x10 bump du/dv in use, 0x20 with luminance). Liquid surfaces: thiscall 0x5873A0 makes one
		// (arguments ..., 4 texture, 5 bump map, 6 environment map, 7 flags (0x8000 bump), 8 opacity, ...). Water tiles
		// (engine method 0x5A2570) use the engine's BumpWater textures (engine + 0x72, + 0x76, + 0x7A) when bump is in use
		// and video setting + 0x68 (0x759AE0) is 0, adding 1 to the flags when + 0x60 (0x759AD8) is set. A room's own
		// liquid (method 0x5A2F10, the Temple's "Water") is always plain; its surface is made by the call at 0x5A31E0
		// (engine object in EBP). [unverified] + 0x60 and + 0x68 are the "Translucent Water" and "Sine Wave Water" options.
		constexpr std::uintptr_t EngineBumpFlags = 0x00764BB8;
		constexpr std::uintptr_t LiquidSurfaceCreate = 0x005873A0;
		constexpr std::uintptr_t RoomLiquidSurfaceCreate = 0x005A31E0;
		constexpr std::uintptr_t WaterSettingTranslucent = 0x00759AD8;
		constexpr std::uintptr_t WaterSettingSimple = 0x00759AE0;
		// The jumps that skip bump when engine flag 0x10 is off ("test al, 0x10 / jz", short jz): water tiles (0x5A2570)
		// at 0x5A2B0D (74 27, past BumpWater, its maps' flag and full opacity), lava tiles (0x5A2BE0) at 0x5A2E54 (74 11,
		// past flag 0x8000). Made unconditional (EB) to keep one of them flat.
		constexpr std::uintptr_t WaterBumpSkip = 0x005A2B0D;
		constexpr std::uintptr_t LavaBumpSkip = 0x005A2E54;
		// Chat: a received message (0x409E30, cdecl (message, interface)) shifts the 3-line history and copies the message
		// text (message + 4) into the last line (interface + 0x1E37) with a fixed 0x102 bytes at 0x409E8F ("lea esi, [ebp+4];
		// lea edi, [ebx+0x1E37]; mov ecx, 0x40; rep movsd; movsw", 18 bytes); the resume address follows.
		constexpr std::uintptr_t ChatReceivedCopy = 0x00409E8F;
		constexpr std::uintptr_t ChatReceivedResume = 0x00409EA1;
		// Adds a line to the in-game chat history (3 lines of 0x106 bytes from interface + 0x1C27: { expiry time, sender
		// (16 bit), text }; shown 30 s), thiscall (interface, sender, text) ret 8, copying 0x102 bytes of text. Senders
		// 0x8181, 0x8282 and 0x8383 are drawn in their own colors by the chat drawing code; others in the normal one.
		constexpr std::uintptr_t ChatAddLocalLine = 0x00409EC0;
		// The in-game chat box's drawing, fastcall (interface): it draws its 3 lines into a picture of its own only when
		// + 0x1F39 is set. At 0x40A00C each line's color ({ blue, green, red, alpha, palette index }, chosen by sender)
		// is at [esp + 0x18] with the line in EDI ("lea eax, [esp+0x20]; lea ecx, [esp+0x28]", 8 bytes).
		constexpr std::uintptr_t ChatDraw = 0x00409F30;
		constexpr std::uintptr_t ChatLineColorChosen = 0x0040A00C;
		// The in-game player list (0x40A0F0, multiplayer, while shown): each row "number: name" (player + 0xEEA) is drawn
		// with a color pushed at 0x40A1FB ("add eax, 0x14; push eax; mov eax, [esp+0x7C]", 8 bytes), the row's player in ESI.
		constexpr std::uintptr_t PlayerListColorPush = 0x0040A1FB;
		// The multiplayer lobby's player list (0x5445F0): each slot's row color { blue, green, red, alpha, palette index }
		// is set by the call at 0x544C1D to 0x62C3C0 (thiscall on 0x7413C0: out, color), the slot's number in the
		// caller's [esp + 0x10]. Slots: 0x3F bytes each at 0x73F5C8 (human player's wide name at + 0, kind in + 0x3A).
		constexpr std::uintptr_t LobbySlotColorSet = 0x00544C1D;
		// The lobby's chat (button 0x1CD, drawn by 0x544FA0): each line is the sender's slot as a digit, then the text; the
		// line's color (sender's player color + 0x20 each) is set by this call to TextColorSet, the text in ESI.
		constexpr std::uintptr_t LobbyChatColorSet = 0x005451D1;
		constexpr std::uintptr_t TextColorSet = 0x0062C3C0;
		constexpr std::uintptr_t LobbySlots = 0x0073F5C8;
		// The lobby chat handler, cdecl (sender, message, front end): adds "<sender slot><slot name>: <text>" to the chat
		// (front end + 0x30CAB, lines ended by 0xFFFF; rows per line at + 0x2E5F). Message: a digit n, n digits of the
		// sender's screen (must equal FrontEndScreen), then the text. Sender below the player count (front end + 0x5AAC).
		constexpr std::uintptr_t LobbyChatReceive = 0x00542BF0;
		// The network's chat callback (network 0x758160 + 0x60, called at 0x559F01 with (sender, message, + 0x64)), and its
		// context at + 4. The multiplayer lobby sets them to LobbyChatReceive and its front end at 0x542647.
		constexpr std::uintptr_t NetworkChatCallback = 0x007581C0;
		// A 16-bit number every lobby chat message carries; the receiver drops messages whose number is not its own.
		// [unverified] That it is the current screen or state (9 and 0x11 are among the values the game tests).
		constexpr std::uintptr_t FrontEndScreen = 0x00759C35;
		// The lobby chat's drawing, cdecl (button, front end), returns with ret.
		constexpr std::uintptr_t LobbyChatDraw = 0x00544FA0;
		// Network wait poll, thiscall: returns [this + 0xC] & 2; spun on without yielding.
		constexpr std::uintptr_t NetworkWaitPoll = 0x0061C090;
		// The game's text input window procedure (0x430F40, set with SetWindowLongA at 0x430D0E, the previous one kept
		// at + 0x4C) calls the previous procedure directly in two places; the resume address follows each.
		constexpr std::uintptr_t TextInputOldProcCall1 = 0x0043032C;
		constexpr std::uintptr_t TextInputOldProcResume1 = 0x0043033F;
		constexpr std::uintptr_t TextInputOldProcCall2 = 0x004305DD;
		constexpr std::uintptr_t TextInputOldProcResume2 = 0x004305E6;
		// C runtime start-up: "push 0x80" is the size of the exit function list (32 entries).
		constexpr std::uintptr_t ExitListSizePush = 0x00634860;
		// The game's resources (0x55C020 makes them): one file manager per kind of data, each a list of WAD files and
		// folders searched first to last; a folder or WAD added goes to the front. 0x55C700 (fastcall (resources), called
		// at the end of the command line's reading) adds the loose Data\Meshes, EngineTextures, sprite, frontend and paths
		// folders after the WADs. 0x55BF40 (cdecl (int* status, manager, format, ...)) adds a folder; the game folder (with
		// its last backslash) is at resources + 0x108.
		constexpr std::uintptr_t ResourcesAddLooseFolders = 0x0055C700;
		// Opens a picture by its name with no ending, cdecl (file, file manager, name, kinds): tries the endings of the kinds asked
		// for (2 ".444", 4 ".bmp", 1 and 8 ".png", in the order 1, 2, 4, 8) and gives the picture reader for the one found, or 0. Loose
		// PNG textures (0x43E0F0) and the menus' pictures (0x5540B0, 0x554240) go through it. Its file object: made empty and closed,
		// fastcall (file). The reader reads a picture's size and format, thiscall (reader, status, file, picture) ret 0xC.
		constexpr std::uintptr_t OpenPicture = 0x00554000;
		constexpr std::uintptr_t GameFileInit = 0x005B6E40;
		constexpr std::uintptr_t GameFileClose = 0x005B6E70;
		constexpr std::uintptr_t PictureReadHeader = 0x005B6BE0;
		// The name a texture asked for is known by, cdecl (resolved name's buffer, name, flags: 1 = "unique_" before it): 1 if the
		// texture file or a loose PNG has it, else 0. Only called by the texture maker 0x5924A0, before it looks for the texture
		// among those already made; the panel's pictures come through there too.
		constexpr std::uintptr_t ResolveTextureName = 0x0059A3C0;
		// The texture file (EngineTextures.dat): its names list ("<name>MM<level>"), which NameListFind, thiscall (list; name) ret 4,
		// gives an index in (or below 0); entries of 12 bytes, at + 4 the offset in the file; and the open file (a C FILE*). A texture
		// starts with its width and height, 4 bytes each (read so at 0x590F2D). The game's own fseek and fread, for that file.
		constexpr std::uintptr_t NameListFind = 0x0058DF40;
		constexpr std::uintptr_t TextureFileNames = 0x0079250C;
		constexpr std::uintptr_t TextureFileEntries = 0x00792918;
		constexpr std::uintptr_t TextureFile = 0x007920E0;
		// The texture file's names list: its count (the list + 0x400; TextureFileEntries is its entries' pointer, + 0x40C), and
		// the file's path (a pointer to the name the game opened, "<folder>\EngineTextures.dat", made at 0x592871). At an
		// entry's offset: width, height and the compressed bytes' length (4 each), then the bytes (read so at 0x5910D4).
		constexpr std::uintptr_t TextureFileNameCount = 0x0079290C;
		constexpr std::uintptr_t TextureFilePath = 0x007920DC;
		// The texture decoder (the compressed surface's paint, 0x590740, calls these two): the output's channel masks,
		// cdecl (red, green, blue, alpha); and a texture decoded, cdecl (bytes, pixels, pitch, width, height). It writes 8x8
		// blocks, keeps its work in fixed buffers (the game's thread only), and at 32 bits a pixel draws one rand() each
		// call. Set up by the first format call (its flag, nonzero after). The texture pages' pixel format (0x592BD0 makes
		// the pages with it): + 8 bytes a pixel, + 0x1C to + 0x28 the red, green, blue and alpha masks.
		constexpr std::uintptr_t TextureDecoderFormat = 0x005B2450;
		constexpr std::uintptr_t TextureDecode = 0x005B26F0;
		constexpr std::uintptr_t TextureDecoderReady = 0x007982E4;
		constexpr std::uintptr_t TexturePageFormat = 0x00792D98;
		constexpr std::uintptr_t GameFseek = 0x00637EB0;
		constexpr std::uintptr_t GameFread = 0x00638040;
		// A player's set-up for a level, thiscall (player, value) ret 4: fills its portal table (+ 0xB57) with the world's
		// creature types 0-45 in list order. The portal's per-tick pass over that table (0x4DBD90) takes the type for slot
		// i from the world's list (place i) at 0x4DBDC7: "mov ecx, [world]; push eax; mov edx, [ecx]; call [edx + 0xB8]"
		// (15 bytes), result in AL.
		constexpr std::uintptr_t PlayerLevelSetup = 0x004B8640;
		constexpr std::uintptr_t PortalPassTypeOfSlot = 0x004DBDC7;
		constexpr std::uintptr_t ResourcesAddFolder = 0x0055BF40;
		// Opens a file by its path (not through the lists above): cdecl (int* status, file** out, path, access) returning
		// status; access as CreateFile's (0x80000000 read, 0x40000000 write). Level files and the shared lists (editor
		// data such as Creatures.kwd) are read this way (0x56C960).
		constexpr std::uintptr_t FileOpenByPath = 0x005B3980;
		// A creature's new path, thiscall (creature); its state set, thiscall (creature, state) ret 4
		constexpr std::uintptr_t CreatureNewPath = 0x0048ECE0;
		constexpr std::uintptr_t CreatureSetState = 0x0048AD30;
		// Worker states, thiscall (worker job: + 8 the creature, + 0x8A its task) returning whether it goes on: digging a
		// tile (state 0xE, task kind 1) and mining gold (state 0x1A, kind 2). Both return at once while the creature's
		// action (a swing) runs, and only then check that the task still exists.
		constexpr std::uintptr_t WorkerDigState = 0x004655D0;
		constexpr std::uintptr_t WorkerMineGoldState = 0x00465870;
		// Whether a creature's action runs (+ 0x3A9 set and not 0x15), and stopping it, both thiscall (creature).
		constexpr std::uintptr_t CreatureActionRunning = 0x00496D00;
		constexpr std::uintptr_t CreatureStopAction = 0x00496D20;
		// Whether a task of a player's task list (Offset::PlayerTaskList) is still there with that kind, thiscall
		// (list, index, kind) ret 8: its "in use" byte (+ 0x23), own index (+ 0x21) and kind (+ 4) of the 0x24-byte record.
		constexpr std::uintptr_t TaskStillThere = 0x00508070;
		// A task's slot: who holds it, thiscall (list, task, face, slot) ret 0xC, returns the creature tag (16 bit); and
		// setting it, thiscall (list, task, face, slot, tag) ret 0x10. The worker job search (0x469AF0) reads the slots
		// of dig tasks at 0x469D34 and of gold tasks at 0x46A1B6.
		constexpr std::uintptr_t TaskSlotHolder = 0x00508110;
		constexpr std::uintptr_t TaskSetSlotHolder = 0x00508160;
		constexpr std::uintptr_t DigSearchSlotRead = 0x00469D34;
		constexpr std::uintptr_t GoldSearchSlotRead = 0x0046A1B6;
		// A player's keeper spell state, thiscall (player, spell) ret 4, and setting it, thiscall (player, spell,
		// state) ret 8. State 3 = available to cast.
		constexpr std::uintptr_t PlayerSpellState = 0x004BAFA0;
		constexpr std::uintptr_t SetPlayerSpellState = 0x004BAF40;
		// The same setters for rooms, traps and doors, thiscall (player, type, state) ret 8: the player's sorted 9-byte lists at
		// + 0x5A, + 0x62 and + 0x6A (counts + 0x56, + 0x5E, + 0x66). The world's set-up gives them the lobby's lists in skirmish and
		// multiplayer (0x50CA8D, 0x50CACA, 0x50CB0A, 0x50CB46, after the level's own). States: 1 not available, 2 to be researched,
		// 3 available (finished research sets 3). An entry is the type (a byte) and its state (a dword at + 1); spells' list at + 0x72
		// (count + 0x6E) has 17-byte entries [verified in 0x4BAAD0 and 0x4BAF40; ModApiHost's IsAvailable reads them].
		constexpr std::uintptr_t SetPlayerRoomState = 0x004BAAD0;
		constexpr std::uintptr_t SetPlayerTrapState = 0x004BAC80;
		constexpr std::uintptr_t SetPlayerDoorState = 0x004BADE0;
		// Casts a keeper spell, thiscall (player, spell, position, flag) ret 0xC. Create Imp spawns the creature type
		// in the spell's data (+0x43).
		constexpr std::uintptr_t CastKeeperSpell = 0x004BBD30;
		// In the cast, after the price is paid: "test al, al; jz <no creature>" (8 bytes) with EDI = the creature type
		// read from the spell data (+0x43, or +0x4C when upgraded). Goes on at CastCreatureMake, or CastCreatureNone.
		// The price (base cost times the player's count of that type above a free number) is worked out before, from
		// +0x43 too, and so is the spell panel's price.
		constexpr std::uintptr_t CastCreatureCheck = 0x004BBE4B;
		constexpr std::uintptr_t CastCreatureMake = 0x004BBE53;
		constexpr std::uintptr_t CastCreatureNone = 0x004BBF66;
		// Create Imp's price at each of the seven places the game works it out (each only for spell 4: the affordability
		// check 0x4BB8A0, the cast, the spell panel and the rest): count of the spell's type (+0x43) less the free number
		// (byte 0x6F28D7), plus one, at least 1, times the base cost (+0x58). Four do it as "sub eax, ecx; inc eax" (2B C1 40),
		// three as "sub edx, ecx; add eax, edx" (2B D1 03 C2, EDX having been 1), each right after "mov cl, [0x6F28D7]".
		constexpr std::uintptr_t CreateImpPriceIncSites[] = { 0x004BB930, 0x004BBAD0, 0x004BBC50, 0x004BE608 };
		constexpr std::uintptr_t CreateImpPriceAddSites[] = { 0x004BBDAF, 0x004BC01A, 0x004BC318 };
		// "Receive Imps" special, thiscall (special object, player) ret 4: a ring of the first creature type with the
		// worker flag (data +0x686 bit 1), 2 tiles around the player's heart position (+0xB43)
		constexpr std::uintptr_t ReceiveWorkersSpecial = 0x004A4980;
		// Play mode (GameCfg 0x75AD47 + 4): 1 campaign, 2 skirmish, 3 multiplayer (from what the game does with it)
		constexpr std::uintptr_t PlayMode = 0x0075AD4B;
		// Portal creature choice, thiscall (portal room, flag) ret 4, run for each Portal and Mercenary Portal. A
		// creature type comes through the keeper Portal (room type 3) when its data flags + 0x686 have 0x400, and through
		// the Mercenary Portal (room type 0x19) when + 0x68A has 8: the "test byte [eax + 0x68A], 8; jz" at
		// MercenaryPortalCreatureTest (13 bytes, EAX = creature data). Accepted goes on at PortalCreatureAccepted (the
		// room type 0x19 check), rejected to PortalCreatureRejected (next type).
		constexpr std::uintptr_t PortalAttraction = 0x004DBF90;
		// Is a creature type in a player's creature pool (player + 0x1109, as the map sets it): thiscall (pool, type) ret 4
		constexpr std::uintptr_t CreaturePoolHas = 0x00506400;
		// Makes a creature: thiscall (creature list, type, owner tag, position, out) ret 0x10. Used for map things,
		// spells, portals and so on; saved games are loaded through the inner 0x4B7900 instead.
		constexpr std::uintptr_t CreateCreature = 0x004B78D0;
		// Lobby creature list (skirmish/multiplayer setup). The creature data loader calls this for each creature record,
		// cdecl (record, front end): Portal creatures (record flags + 0x12EC with 0x400, without 1 or 0x8004100) get their
		// type and name added to the front end's lists.
		constexpr std::uintptr_t LobbyCreatureRecord = 0x00548B70;
		// Makes the game settings' creature list and the front end's copy (count entries of 5 bytes, all zero), thiscall
		// (game settings, front end list out, count) ret 8
		constexpr std::uintptr_t MakeCreatureList = 0x0055DA50;
		// Sets the lobby's lists from the level files when a map is chosen, thiscall (front end; map name, flag) ret 8:
		// flag 0 sets every creature row to 0 (0x5488A0) and reads GlobalVariables.kwd, otherwise the map's own file. Their
		// creature pool entries set the rows of their types (callback 0x53F600, setter 0x548E70: row count at + 1).
		constexpr std::uintptr_t LevelPoolLoad = 0x0053F150;
		// How many rows the game settings' creature list has (game settings + 0x188); level setup reads this many.
		constexpr std::uintptr_t GameCreatureListCount = 0x0075AECF;
		// This machine's memory in MB for the lobby's Ram column, cdecl (): GlobalMemoryStatus's total + 1. Only shown.
		constexpr std::uintptr_t LobbyPlayerMemory = 0x00543820;
		// The multiplayer name this player typed (wide text from GameAlloc, freed with GameFree), its use when hosting and
		// joining, and where it is saved to the registry.
		constexpr std::uintptr_t LobbyPlayerName = 0x0073FE68;
		// thiscall (network, session name, player name, slot out, 4) ret 0x10
		constexpr std::uintptr_t NetworkCreateSession = 0x0055A5B0;
		// thiscall (network, session, player name, slot out) ret 0xC
		constexpr std::uintptr_t NetworkJoinSession = 0x0055A650;
		// thiscall (settings, name) ret 4
		constexpr std::uintptr_t SavePlayerName = 0x00561F60;
		// cdecl (size) and cdecl (pointer)
		// The C runtime's heap: __nh_malloc (cdecl (size, call new handler); malloc 0x637BB0 and new 0x634E80 go through
		// it), free, realloc, calloc and _msize (the exit list's growth 0x6347BC uses it) [reference: Flame names, verified
		// as the callers and bodies]. Only __nh_malloc reaches __heap_alloc 0x637C20.
		constexpr std::uintptr_t CrtNewHandlerMalloc = 0x00637BD0;
		constexpr std::uintptr_t CrtFree = 0x00638350;
		constexpr std::uintptr_t CrtRealloc = 0x00637A00;
		constexpr std::uintptr_t CrtCalloc = 0x00638650;
		constexpr std::uintptr_t CrtSize = 0x006393F0;
		constexpr std::uintptr_t GameAlloc = 0x005B75F0;
		constexpr std::uintptr_t GameFree = 0x006341B0;
		// Receiving the host's lobby message (199): "cmp eax, edx; jnz" (8 bytes) compares the message's size (EAX) with
		// the size this machine's lists expect (EDX). EBX = the creature list's bytes, EBP = the front end. It goes on at
		// LobbyHostListAccepted, or ignores the message at LobbyHostListRejected.
		constexpr std::uintptr_t LobbyHostListSizeCheck = 0x005432BD;
		constexpr std::uintptr_t LobbyHostListAccepted = 0x005432C5;
		constexpr std::uintptr_t LobbyHostListRejected = 0x005435B2;
		constexpr std::uintptr_t MercenaryPortalCreatureTest = 0x004DC064;
		constexpr std::uintptr_t PortalCreatureAccepted = 0x004DC071;
		constexpr std::uintptr_t PortalCreatureRejected = 0x004DC474;
		// In the portal's creature maker (0x4DC9A0), Mercenary Portal arrival (state 0x116): "push 1; xor al, 1; mov ecx,
		// esi" (6 bytes, ESI = the new creature), then at PortalMercenaryResume the + 0xF3 store and the call to 0x48E0D0,
		// thiscall (creature, on), which sets IsMercenary (creature + 0x3EA bit 9).
		constexpr std::uintptr_t PortalMercenaryFlag = 0x004DCC4F;
		constexpr std::uintptr_t PortalMercenaryResume = 0x004DCC55;
		// thiscall (creature, on) ret 4: sets IsMercenary (+ 0x3EA bit 9) and the texture bank (+ 0xF0, 1 = mercenary).
		// Called by the portal, 0x51A567 and 0x520844.
		constexpr std::uintptr_t SetCreatureMercenary = 0x0048E0D0;
		// The Hand of Evil's copy of a picked-up creature's render info (hand + 0xFB8) gets texture bank 1 (hand + 0x1064)
		// when the creature's data flags have 0x8000000 or the creature is a mercenary: "mov ecx, [eax + 0x3EA]; test ch,
		// 2; jnz" (11 bytes, EAX = the creature), then bank 0 at HandTexturesNormal, bank 1 at HandTexturesMercenary.
		constexpr std::uintptr_t HandMercenaryTest = 0x0040D7E1;
		constexpr std::uintptr_t HandTexturesNormal = 0x0040D7EC;
		constexpr std::uintptr_t HandTexturesMercenary = 0x0040D7F5;
		// World setup at each level start, thiscall (world): applies the lobby options, AI players and so on
		constexpr std::uintptr_t WorldSetup = 0x0050C800;
		// The world loads a level by name, thiscall (world, const char* level name without .kwd) ret 4: formats
		// "%sMaps\\%s.kwd" and reads the level and every file it lists (0x51DE10). Called by the front end's game start
		// (0x52565A, with 0x75AD57 made narrow) before world setup; starts "sub esp, 0x10C; push ebx; push ebp; mov ebx, ecx; push esi".
		constexpr std::uintptr_t WorldLoadLevel = 0x0050E620;
		// The sound system object's pointer (vtable 0x66F7FC; docs/game/sound.md): + 0x1C category lookup, thiscall (bank, name)
		// ret 8; + 0x20 play at a position, thiscall (old handle, category, sound, int position[3]) ret 0x10.
		constexpr std::uintptr_t SoundSystem = 0x0075B468;
		// Lobby game options packed into front end + 0x6026..0x6029: written from GameCfg (0x549D10) and read back
		// into it (0x549F60, which starts by reading 0x75AE97). Both thiscall (front end).
		constexpr std::uintptr_t LobbyWriteOptions = 0x00549D10;
		constexpr std::uintptr_t LobbyReadOptions = 0x00549F60;
		constexpr std::uintptr_t LobbyOptionsMode = 0x0075AE97;
		// Sets up the in-game player interface, thiscall (interface). Picks the creature type of the Workers row.
		constexpr std::uintptr_t PlayerInterfaceSetup = 0x00419180;
		// The local player interface itself, a fixed object (used as ECX at 0x410710; its menu view, + 0x2737, was logged at
		// 0x6D1147 in game).
		constexpr std::uintptr_t PlayerInterface = 0x006CEA10;
		// Game multibyte text to wide text, cdecl (text, out, size). The reverse is ConvertText. Both return 1 on success.
		constexpr std::uintptr_t TextToWide = 0x00553B90;
		// The Good player's tag
		constexpr std::uintptr_t GoodPlayerTag = 0x006F254C;
		// Creature "what next" state (0x4773D0): "cmp cx, [Good player tag]; jnz" sends every creature of the Good
		// player to its hero behavior (state 0x5A at 0x4775A7) before the worker check (0x4775EC) is reached. Not
		// Good: the neutral check at 0x4775BE.
		constexpr std::uintptr_t CreatureNextGoodCheck = 0x0047759E;
		constexpr std::uintptr_t CreatureNextGood = 0x004775A7;
		constexpr std::uintptr_t CreatureNextNotGood = 0x004775BE;
		constexpr std::uintptr_t CreatureNextWorker = 0x004775EC;
		// World setup: "cmp al, 3" before giving lobby AI to (or removing) keepers; keeper 1 (player 3) was skipped
		constexpr std::uintptr_t WorldSetupKeeperCheck = 0x0050CB97;
		// The lobby's AI list world setup reads there (0x50CBA4): a dword per keeper slot (player number - 3), the AI type,
		// 0xFF for a human, 9 for an empty slot; written when a skirmish starts (docs/game/skirmish-lobby.md).
		constexpr std::uintptr_t SkirmishSlotAi = 0x0075AF4B;
		constexpr std::uint32_t SkirmishSlotCount = 4;
		constexpr std::uint32_t SkirmishSlotHuman = 0xFF;
	}
	// Offsets inside the GOG patch.dll (from its module base)
	namespace GogPatch {
		// "mov eax, [Vwait setting]" in its FakeSurface::Flip, and the setting itself (0 = no vertical blank wait)
		constexpr std::uintptr_t FlipReadsVwait = 0x2EEA;
		constexpr std::uintptr_t VwaitSetting = 0x24DB4;
		// "cmp [ScaleMode setting], 0" in its present rectangle setup, and the setting (0 = stretch, 1 = keep shape)
		constexpr std::uintptr_t PresentReadsScaleMode = 0x1826;
		constexpr std::uintptr_t ScaleModeSetting = 0x24DA8;
	}
	// The game's network library (WEANETR.dll): its UDP packets. Each starts with a 12-byte header: 0xBF, then the
	// packet's kind. Kind 6 is a game (session) description, 0xB0 bytes: the header, then the 0xA4-byte description
	// copied from the service + 0x186 (at 0x10002341, 0x10005A80). The description's + 0x50 is the host's socket
	// (port, SOCKET, IPv4 address: 2 + 4 + 4 bytes, copied from the service + 0x571 at 0x10001E5C), so the address
	// joiners connect to is at packet + 0x62. Every send goes through 0x10005E90 to sendto.
	namespace NetworkLibrary {
		constexpr std::uint8_t PacketSignature = 0xBF;
		constexpr std::uint8_t SessionDescriptionKind = 6;
		constexpr std::size_t SessionDescriptionSize = 0xB0;
		constexpr std::size_t SessionDescriptionAddress = 0x62;
	}
	namespace Offset {
		constexpr std::uintptr_t GuiViewTiles = 0x4;
		constexpr std::uintptr_t GuiViewTilesWide = 0x27F;
		constexpr std::uintptr_t GuiViewTilesHigh = 0x283;
		constexpr std::uintptr_t GameSelectedDevice = 0xE69;
		// The main menu's GUI manager inside the menu object
		constexpr std::uintptr_t MenuGuiManager = 0x30F44;
		constexpr std::uintptr_t GuiManagerWidth = 0x4;
		// Creature data: portal flags (8 = comes through the Mercenary Portal), and its attraction list: up to 2 entries
		// of { value, amount, kind } at + 0x5DA, how many at + 0x788 (kind 1: room type value with total size >= amount;
		// 2: gold >= value; 3: mana >= value). The portal's weight for a type is the total size of its first entry's
		// room type (a Lair counts as a fixed weight).
		constexpr std::uintptr_t CreatureDataPortalFlags = 0x68A;
		constexpr std::uintptr_t CreatureDataAttraction = 0x5DA;
		constexpr std::uintptr_t CreatureDataAttractionCount = 0x788;
		// Player: first creature it owns (tag); creature: next creature of the same owner, and its type
		constexpr std::uintptr_t PlayerFirstCreature = 0x6;
		// Player: how many creatures of each type it has, count then pointer to 0xD-byte entries { type, ..., count + 9 }
		constexpr std::uintptr_t PlayerCreatureTypeCount = 0x4E;
		constexpr std::uintptr_t PlayerCreatureTypes = 0x52;
		constexpr std::uintptr_t CreatureNextOwned = 0x10;
		// Creature: its current state, and the state it goes into when it reaches where it walks to (state 7 walks to a
		// room; 0x50 there = make its home, set by 0x46F390). Both are in its state block at + 0x24E.
		constexpr std::uintptr_t CreatureState = 0x25E;
		constexpr std::uintptr_t CreatureArrivalState = 0x32D;
		// Creature: its owner (player pointer); player: its worker task list (digging, gold, claiming...); worker job:
		// its creature and its task's index in that list.
		constexpr std::uintptr_t CreaturePlayer = 0x2A;
		constexpr std::uintptr_t PlayerTaskList = 0x1105;
		// The engine world's per-tile lists of engine things (Address::EngineWorld): + 8 width, + 0xC height, in tiles.
		constexpr std::uintptr_t EngineTileLists = 0x326;
		constexpr std::uintptr_t EngineTileListsWidth = 0x8;
		constexpr std::uintptr_t EngineTileListsHeight = 0xC;
		// The world's map (Offset::WorldMap) holds its tiles at + 0x14 (a pointer, 16 bytes a tile, row by row).
		constexpr std::uintptr_t MapTileArray = 0x14;
		constexpr std::uintptr_t WorkerJobCreature = 0x8;
		constexpr std::uintptr_t WorkerJobTask = 0x8A;
		// Worker job (the creature's state block, creature + 0x24E): the face (0-3) and slot (0-2) it holds in a dig or
		// gold task (each task has 3 slots on each of its 4 faces).
		// A thing's kind (32 bit): 0 creature, 2 object, 3 trap, 4 door, 6 dead body.
		constexpr std::uintptr_t ThingKind = 0x12;
		// The input system's key state (0x5BB280 reads it): a pointer at input system + 0x70, then one byte per DirectInput
		// key code (256) from + 0x1C.
		constexpr std::uintptr_t InputKeyState = 0x70;
		constexpr std::uintptr_t KeyStateKeys = 0x1C;
		constexpr std::uintptr_t CreatureStateBlock = 0x24E;
		// A creature's anger, in its state block (+ 0x20 of it, which 0x478B80 hands to 0x487030): six values (no lair, no food, no
		// pay, no work, slapped, held), the threshold, then its mood: 0 happy, 1 unhappy (the highest anger at the threshold or
		// more), 2 angry (above 0x7FFF), which shows the creature wanting to leave. 0x487030 adds to one and works the mood out
		// again [verified in the assembly].
		constexpr std::uintptr_t CreatureAnger = 0x26E;
		constexpr std::size_t CreatureAngerCount = 6;
		constexpr std::uintptr_t CreatureMood = 0x28A;
		constexpr std::uintptr_t WorkerJobFace = 0x94;
		constexpr std::uintptr_t WorkerJobSlot = 0x96;
		constexpr std::uintptr_t CreatureType = 0x36F;
		// Creature: the texture bank its model is drawn with (render info + 0xAC, passed to the mesh lookup 0x4B44E0 by the
		// drawing code at 0x59B459); 1 = the mercenary textures, 0 = the normal ones.
		constexpr std::uintptr_t CreatureTextureBank = 0xF0;
		// Creature: state flags (the game's debug dump names the bits: 0x200 IsMercenary, 0x800 DieInstantly, ...)
		constexpr std::uintptr_t CreatureStateFlags = 0x3EA;
		// Room: its type and its owner's tag; player's rooms (first tag), next room of the same owner, room size in tiles
		constexpr std::uintptr_t RoomType = 0x18;
		constexpr std::uintptr_t RoomOwner = 0x1D;
		constexpr std::uintptr_t PlayerFirstRoom = 0x36;
		constexpr std::uintptr_t RoomNextOwned = 0x8;
		constexpr std::uintptr_t RoomSize = 0xA7;
		// Player's creature pool (how many more of each creature type it may get, from the map or the lobby): count, and
		// a pointer to 5-byte entries { type, int number }. Each portal arrival takes one off.
		constexpr std::uintptr_t PlayerCreaturePool = 0x1109;
		constexpr std::uintptr_t CreaturePoolCount = 0xC;
		constexpr std::uintptr_t CreaturePoolEntries = 0x10;
		// Front end: the lobby's creature list (5-byte entries { type, count, ... }), types (bytes), name text ids
		// (shorts) and how many
		constexpr std::uintptr_t LobbyCreatureList = 0x30CB3;
		constexpr std::uintptr_t LobbyCreatureNames = 0x30CC7;
		constexpr std::uintptr_t LobbyCreatureTypes = 0x30CCB;
		constexpr std::uintptr_t LobbyCreatureCount = 0x30CEF;
		// Creature record (as read from the data file): type and name text id
		constexpr std::uintptr_t CreatureRecordType = 0x133B;
		constexpr std::uintptr_t CreatureRecordName = 0x1314;
		// Flying notification icon: its size and the size it blends to (floats)
		constexpr std::uintptr_t FlyingIconSize = 0x18;
		constexpr std::uintptr_t FlyingIconTargetSize = 0x1C;
		constexpr std::uintptr_t GuiManagerHeight = 0x8;
		constexpr std::uintptr_t GuiManagerMouseX = 0xAC;
		constexpr std::uintptr_t GuiManagerMouseY = 0xB0;
		// GUI window: id (from its table entry), owning manager, parent window (0 for top-level)
		constexpr std::uintptr_t WindowId = 0x44;
		constexpr std::uintptr_t WindowManager = 0x4E;
		constexpr std::uintptr_t WindowParent = 0x56;
		// World: non-zero while a loading screen image is loaded and shown
		constexpr std::uintptr_t WorldLoadingScreenShown = 0xA3BF;
		// Engine surface wrapper: its IDirectDrawSurface
		constexpr std::uintptr_t SurfaceDirectDraw = 0x24;
		constexpr std::uintptr_t DeviceModeCount = 0x1FE;
		constexpr std::uintptr_t DeviceModes = 0x206;
		// Front end: description of the frame the menu draws into (copied from the back buffer each frame), and in it
		// the pixel format's bits per pixel, the pixels, width and height
		constexpr std::uintptr_t FrontEndFrame = 0x2DD65;
		constexpr std::uintptr_t FrameBits = 0x10;
		constexpr std::uintptr_t FramePixels = 0x18;
		constexpr std::uintptr_t FrameWidth = 0x1C;
		// World: its player list (passed to WorldCreatePlayer), flags (0x80 = local player already chosen), and the
		// tag of the player you control
		constexpr std::uintptr_t WorldPlayers = 0x7A;
		constexpr std::uintptr_t WorldLocalFlags = 0x7239;
		constexpr std::uintptr_t WorldLocalPlayerTag = 0x7243;
		// The game session (at world + 4) and its game turns per second.
		constexpr std::uintptr_t WorldSession = 0x4;
		constexpr std::uintptr_t SessionTurnsPerSecond = 0x8;
		constexpr std::uintptr_t SessionInterface = 0xC;
		// Session: a menu is open over the game. The world tick stops after the actions while it is set, and the game turn
		// does not count on.
		constexpr std::uintptr_t SessionMenuOpen = 0x284;
		// Session: the game turn. Communication: its session.
		constexpr std::uintptr_t SessionGameTurn = 0x4;
		constexpr std::uintptr_t CommunicationSession = 0x4;
		// World: its map object. Tiles of 16 bytes at map + 0x14, map width at map + 0xC.
		constexpr std::uintptr_t WorldMap = 0x9DA;
		constexpr std::uintptr_t MapWidth = 0xC;
		constexpr std::uintptr_t MapHeight = 0x10;
		// World: its rooms, and its table of players (player n is at table + (n - 1) * PlayerTableEntrySize).
		constexpr std::uintptr_t WorldRooms = 0x9BE;
		constexpr std::uintptr_t WorldPlayerTable = 0x84;
		// World: the terrain ids a water or lava bridge room is built over.
		constexpr std::uintptr_t WorldWaterTerrain = 0x9BAE;
		constexpr std::uintptr_t WorldLavaTerrain = 0x9BAF;
		// World vtable: a terrain's data, a room type's data, a tile by x, y.
		constexpr std::uintptr_t WorldTerrainData = 0x70;
		constexpr std::uintptr_t WorldRoomData = 0x98;
		constexpr std::uintptr_t WorldTileAt = 0x1D8;
		// A tile: its room (low 12 bits), its owner's tag (low 12 bits), its terrain.
		constexpr std::uintptr_t TileRoom = 0x2;
		constexpr std::uintptr_t TileOwner = 0x8;
		constexpr std::uintptr_t TileTerrain = 0xA;
		// Whether this machine's player has seen the tile: + 9 bit 0x20, or + 0xB bit 0x40 (the tile drawer draws unseen ones as
		// Fog Of War, with Rock's own meshes).
		constexpr std::uintptr_t TileSeen = 0x9;
		constexpr std::uint8_t TileSeenBit = 0x20;
		constexpr std::uintptr_t TileScanned = 0xB;
		constexpr std::uint8_t TileScannedBit = 0x40;
		// A room's tiles are a chain: the room holds its first and last as two bytes, x then y (0, 0 for none), and each tile the
		// next the same way. Their order is the order they were added, and the room's object placing walks it in that order
		// (0x4DE220 for a Hatchery, 0x4EF1F0) [verified in code].
		constexpr std::uintptr_t TileNextInRoom = 0x4;
		constexpr std::uintptr_t RoomFirstTile = 0x2D;
		constexpr std::uintptr_t RoomLastTile = 0x2F;
		// A 3x1 hero gate's direction (int, 0 to 3), set by the room record's maker 0x521420.
		constexpr std::uintptr_t RoomGateDirection = 0x9B;
		// A terrain's flags: bit 0x10, this terrain is part of a room. A room type's flags: bit 1, built over water; bit 2, over
		// lava.
		constexpr std::uintptr_t TerrainFlags = 0x17B;
		constexpr std::uintptr_t RoomDataFlags = 0x43D;
		// A room type's data: the text id of its name. A room: its type's data.
		constexpr std::uintptr_t RoomDataNameText = 0x443;
		constexpr std::uintptr_t RoomData = 0x19;
		// The player interface: what is under the hand. Tile x and y, kept inside the map.
		constexpr std::uintptr_t InterfaceUnderHand = 0x1068;
		// What the hover text was last about (16 bit): a tag, or x + y + 1 for a tile itself.
		constexpr std::uintptr_t InterfaceHoverSubject = 0x10BE;
		constexpr std::uintptr_t UnderHandTileX = 0x8;
		constexpr std::uintptr_t UnderHandTileY = 0xC;
		// The player interface: its GUI manager, the view the options menu draws into (made 2560x1280 in layout units, drawn
		// at layout y 180, only while the menu or the objective is open), and the objective being open.
		constexpr std::uintptr_t InterfaceGuiManager = 0x10C6;
		// A window: drawn and clickable. The interface: the side panel is out, a byte.
		constexpr std::uintptr_t WindowShown = 0x48;
		constexpr std::uintptr_t WindowWidth = 0x1C;
		// The side panel's Creatures tab: how many portraits are shown, the workers' at its left included, and columns of them.
		constexpr std::uintptr_t InterfaceCreaturesShown = 0x91;
		constexpr std::uintptr_t InterfaceCreatureColumns = 0xD9;
		constexpr std::uintptr_t InterfacePanelOut = 0x109;
		// A thing that is drawn (creature, object, trap, door): its picture's resource, 0 while it has none.
		constexpr std::uintptr_t ThingPicture = 0x6C;
		// The interface: whether each of the side panel's four tabs has its panel open, 32 bits each, the first at + 4 from here.
		constexpr std::uintptr_t InterfacePanelOpen = 0x65;
		constexpr std::uintptr_t InterfaceMenuView = 0x2737;
		constexpr std::uintptr_t InterfaceObjectiveOpen = 0x2726;
		// A view: bits per pixel, pixels, pitch, width and height in pixels.
		constexpr std::uintptr_t ViewBitsPerPixel = 0x25F;
		constexpr std::uintptr_t ViewPixels = 0x267;
		constexpr std::uintptr_t ViewPitch = 0x273;
		constexpr std::uintptr_t ViewPixelWidth = 0x287;
		constexpr std::uintptr_t ViewPixelHeight = 0x28B;
		constexpr std::uintptr_t SessionBridge = 0x10;
		// The bridge's "get the camera" (vtable), a camera's mode to go to after a path, and the one saved when it started.
		constexpr std::uintptr_t BridgeGetCamera = 0xD0;
		constexpr std::uintptr_t CameraDeferredMode = 0xDB0;
		constexpr std::uintptr_t CameraSavedMode = 0xED2;
		// A player's hand: things (16 bit tags), their count (byte). The creature it possesses (16 bits). Its timed action.
		constexpr std::uintptr_t PlayerHand = 0xB2;
		constexpr std::uintptr_t PlayerHandCount = 0x1BF;
		constexpr std::uintptr_t PlayerPossessed = 0x134;
		constexpr std::uintptr_t PlayerStatus = 0x19A;
		constexpr std::uintptr_t PlayerActionType = 0x186;
		constexpr std::uintptr_t PlayerActionData1 = 0x18E;
		constexpr std::uintptr_t PlayerActionData2 = 0x192;
		constexpr std::uintptr_t PlayerActionData3 = 0x196;
		// A turn's actions: their count (byte), then the actions of 0x12 bytes each. An action's player tag.
		constexpr std::uintptr_t ActionListCount = 0x0;
		constexpr std::uintptr_t ActionListActions = 0x11;
		constexpr std::uintptr_t ActionPlayer = 0x10;
		// How long a creature's state has run.
		constexpr std::uintptr_t StateAge = 0x1C;
		// Camera: its mode (18 = a scripted path), when its own move ends (0: none), what the path's end goes back to, the
		// path's number of points, the point reached and the blend towards the next.
		constexpr std::uintptr_t CameraMode = 0xDA8;
		constexpr std::uintptr_t CameraTweenEnd = 0xDD8;
		// Camera: the map point it looks at (x, y, z, 32 bits each), its zoom (32 bits), its angles (16 bits each, 0x800 a
		// full turn: turn, tilt, and a lean that eases back to 0), and two more view values (32 bits each).
		constexpr std::uintptr_t CameraPosition = 0xD68;
		constexpr std::uintptr_t CameraZoom = 0xD80;
		// The zoom's limits, as CameraZoomBy keeps it.
		constexpr std::uintptr_t CameraKeptZoom = 0xDE0;
		constexpr std::uintptr_t CameraZoomMin = 0xD50;
		constexpr std::uintptr_t CameraZoomMax = 0xD54;
		constexpr std::uintptr_t CameraTurn = 0xD84;
		constexpr std::uintptr_t CameraTilt = 0xD86;
		constexpr std::uintptr_t CameraLean = 0xD88;
		constexpr std::uintptr_t CameraViewA = 0xD8A;
		constexpr std::uintptr_t CameraViewB = 0xD8E;
		// Camera: the game's settings for each view (mode), 0x98 bytes each from its data: the zoom it starts with, its lean and tilt.
		constexpr std::uintptr_t CameraViewRecords = 0x28;
		constexpr std::uintptr_t CameraViewRecordSize = 0x98;
		constexpr std::uintptr_t ViewRecordZoom = 0x74;
		constexpr std::uintptr_t ViewRecordLean = 0x92;
		constexpr std::uintptr_t ViewRecordTilt = 0x94;
		// Camera: where its own smooth move (a view change; CameraFinishTween with a time starts one) goes, the same
		// values in the same order, then the mode it ends in.
		constexpr std::uintptr_t CameraTweenPosition = 0xDB6;
		constexpr std::uintptr_t CameraTweenZoom = 0xDC2;
		constexpr std::uintptr_t CameraTweenTurn = 0xDC6;
		constexpr std::uintptr_t CameraTweenTilt = 0xDC8;
		constexpr std::uintptr_t CameraTweenLean = 0xDCA;
		constexpr std::uintptr_t CameraTweenViewA = 0xDCC;
		constexpr std::uintptr_t CameraTweenViewB = 0xDD0;
		constexpr std::uintptr_t CameraTweenMode = 0xDD4;
		// When a scripted move and turn end, 0 when none runs. Escape finishes these at once.
		constexpr std::uintptr_t CameraMoveEnd = 0xDFA;
		constexpr std::uintptr_t CameraTurnEnd = 0xE20;
		constexpr std::uintptr_t CameraPathTarget = 0xDEC;
		constexpr std::uintptr_t CameraPathPoints = 0xEBE;
		constexpr std::uintptr_t CameraPathPoint = 0xEC6;
		constexpr std::uintptr_t CameraPathBlend = 0xECA;
		// A game action: data1 + 0, data2 + 4, data3 + 8, kind + 0xC, player's tag + 0x10.
		constexpr std::uintptr_t ActionData3 = 0x8;
		constexpr std::uintptr_t ActionKind = 0xC;
		// A level trigger's type (byte); the player has an active computer player (byte).
		constexpr std::uintptr_t TriggerType = 0xE;
		constexpr std::uintptr_t PlayerAiActive = 0x10FA;
		// Player: its current timed action (0 = none) and its player number (1 Good, 2 neutral, 3+ keepers)
		constexpr std::uintptr_t PlayerAction = 0x186;
		constexpr std::uintptr_t PlayerNumber = 0x10FC;
		// Allies: a byte for each player number from here, not 0 for an ally. The enemy test 0x4BF390 and the ally test 0x4BF3D0
		// read the other player's number (+ PlayerNumber) and this byte (a player is its own ally, never its own enemy).
		constexpr std::uintptr_t PlayerAllies = 0x1AE;
		// ---- Computer keepers (ComputerKeepers) [verified in the assembly].
		// Player: its first player in the world's list (a pointer to the tag), flags (bit 4: Call to Arms placed, 0x4778E0),
		// the Call to Arms object's tag and its tile (16 bit each), and how many things its hand holds (byte).
		constexpr std::uintptr_t PlayerFirstPlayer = 0x10FD;
		constexpr std::uintptr_t PlayerFlags = 0x76;
		constexpr std::uint32_t PlayerCallToArmsFlag = 0x4;
		constexpr std::uintptr_t PlayerCallToArmsObject = 0x138;
		constexpr std::uintptr_t PlayerCallToArmsX = 0x13A;
		constexpr std::uintptr_t PlayerCallToArmsY = 0x13C;
		// Computer player: its world, its keeper, flags (bit 0x80: a Call to Arms of its own is out, which 0x4FEFC0 takes
		// back), turns it waits after an attack (32 bit, counted down by its tick; it casts no Call to Arms while not 0),
		// level settings (32 bit), its room order (15 room types, the planner reads + 0x4C6 to + 0x4D4) and a room type
		// the planner passes over (+ 0x98, low 7 bits).
		constexpr std::uintptr_t ComputerWorld = 0xA;
		constexpr std::uintptr_t ComputerKeeper = 0xE;
		constexpr std::uint32_t ComputerOwnCallToArms = 0x80;
		constexpr std::uintptr_t ComputerAttackWait = 0x4F3;
		constexpr std::uintptr_t ComputerLevelFlags = 0x4B6;
		constexpr std::uintptr_t ComputerRoomOrder = 0x4C6;
		constexpr std::size_t ComputerRoomOrderCount = 15;
		constexpr std::uintptr_t ComputerPassedRoom = 0x98;
		// Creature: unconscious (knocked out) flag in CreatureFlags (the worker searches 0x46D810 test it), and its "high
		// priority body" marks (16 bit, bit number - 1 for each player number): an Imp takes a marked unconscious enemy on its
		// keeper's land to the Prison (0x46D810), an unmarked one never.
		constexpr std::uint32_t CreatureUnconsciousFlag = 0x200000;
		constexpr std::uintptr_t CreatureHighPriorityBody = 0x3F7;
		// Room: a tile of it (16 bit x, y) where the game drops creatures into it, its first creature, and a creature's next
		// in the same room.
		constexpr std::uintptr_t RoomPlaceX = 0x27;
		constexpr std::uintptr_t RoomPlaceY = 0x29;
		constexpr std::uintptr_t RoomFirstCreature = 0xA;
		constexpr std::uintptr_t CreatureNextInRoom = 0x238;
		constexpr std::uintptr_t PlayerTag = 0x4;
		// Any thing's own tag (creatures, objects, traps: the same place as a player's).
		constexpr std::uintptr_t ThingTag = 0x4;
		// Next player in the world's list (from world + 0x7A), and mana
		constexpr std::uintptr_t PlayerNext = 0x3A;
		constexpr std::uintptr_t PlayerMana = 0x82;
		// A player's most mana: the mana income (0x4C10E0) keeps mana from 0 to this.
		constexpr std::uintptr_t PlayerMaxMana = 0x10EA;
		// Availability lists: count, then a pointer to 9-byte entries { id, state (int) }. Rooms, then doors and traps
		// (in the order the map script's "make available" uses: 3 = +0x5E list, 4 = +0x66 list).
		constexpr std::uintptr_t PlayerRoomCount = 0x56;
		constexpr std::uintptr_t PlayerRooms = 0x5A;
		constexpr std::uintptr_t PlayerDoorCount = 0x5E;
		constexpr std::uintptr_t PlayerDoors = 0x62;
		constexpr std::uintptr_t PlayerTrapCount = 0x66;
		constexpr std::uintptr_t PlayerTraps = 0x6A;
		// Keeper spells: count, then a pointer to 0x11-byte entries { id, state (int), times, upgraded }
		constexpr std::uintptr_t PlayerSpellCount = 0x6E;
		constexpr std::uintptr_t PlayerSpells = 0x72;
		// World vtable: keeper spell data by spell id, thiscall (world, spell)
		constexpr std::uintptr_t WorldGetSpellData = 0x110;
		// World vtable: creature types (first, next after a type, data of a type, how many), map size in tiles
		constexpr std::uintptr_t WorldFirstCreatureType = 0xAC;
		constexpr std::uintptr_t WorldNextCreatureType = 0xB0;
		constexpr std::uintptr_t WorldCreatureData = 0xC0;
		// World vtable + 0x188 (0x50DB20, thiscall (world, object type) ret 4): an object type's data, from the array at world
		// + 0x15F4 (0x11D bytes each, the type at + 0x113). A thing's object data is at thing + 0x12D. Its flags (Objects.kwd
		// record + 0x344) are at data + 0xF4: 0x4000 an obstacle, which the pathfinder (0x4D12B0) steers round as a circle
		// (data + 0xF8 its size) and 0x453600 counts as blocking its tile. Of the gold objects only Gold Pile 1 (type 3,
		// the heaps on Treasury tiles and dropped gold) has it [verified in the export and Objects.kwd].
		constexpr std::uintptr_t WorldObjectData = 0x188;
		constexpr std::uintptr_t ThingObjectData = 0x12D;
		constexpr std::uintptr_t ObjectDataFlags = 0xF4;
		constexpr std::uint32_t ObjectFlagObstacle = 0x4000;
		constexpr std::uint8_t GoldPileObjectType = 3;
		constexpr std::uintptr_t WorldCreatureTypeCount = 0xC4;
		// World vtable: the creature type at a place in the list (0 up), thiscall (world, index) ret 4, returns the type.
		constexpr std::uintptr_t WorldCreatureTypeAt = 0xB8;
		// Player: its per-type portal table, 46 entries of 0x12 bytes { type byte, + 2 attracted (int), + 6 weight
		// multiplier, + 0xA, + 0xE second multiplier (fixed point 0x1000 = 1; 0xA000 special) }.
		constexpr std::uintptr_t PlayerPortalTable = 0xB57;
		constexpr std::uintptr_t WorldMapWidth = 0x1CC;
		constexpr std::uintptr_t WorldMapHeight = 0x1D0;
// World: the simulation's random seed (32 bit), stepped by the game's random function 0x5558D0 (cdecl (range, seed
// pointer, source file, line): seed = seed * 0x19660D + 0x3C6EF35F, then a rotation of it modulo the range) and saved with
// the world [verified: its callers pass 0x6E5054's world + 0x15A0].
constexpr std::uintptr_t WorldGameSeed = 0x15A0;
		// Any thing's position (12.12 fixed point: tile = value >> 12)
		constexpr std::uintptr_t ThingPositionX = 0x1A;
		constexpr std::uintptr_t ThingPositionY = 0x1E;
		constexpr std::uintptr_t ThingPositionZ = 0x22;
		// A thing's speed, x and y (z at + 0x10C), 32 bit; 0x4B1F20 adds to all three [verified].
		// A thing's heading (16 bit, 0x800 a full turn); its turn keeps the last one at + 0x102 [verified: 0x49BD4A].
		constexpr std::uintptr_t ThingHeading = 0xF4;
		constexpr std::uintptr_t ThingVelocityX = 0x104;
		constexpr std::uintptr_t ThingVelocityY = 0x108;
		// Player's dungeon heart tile (1,1 when it has none)
		constexpr std::uintptr_t PlayerHeartX = 0xB43;
		constexpr std::uintptr_t PlayerHeartY = 0xB45;
		// Keeper spell data: creature type the spell creates, name text id, description text id
		constexpr std::uintptr_t SpellCreatureType = 0x43;
		// The upgraded spell's values (effect +0x4B, then +0x4C/+0x50, used instead of +0x42/+0x43/+0x47): for
		// Create Imp, the creature type and (likely) its level
		constexpr std::uintptr_t SpellUpgradedCreatureType = 0x4C;
		constexpr std::uintptr_t SpellNameText = 0x64;
		constexpr std::uintptr_t SpellDescriptionText = 0x66;
		// Player interface: its player's tag, and the creature type shown in the Workers row
		constexpr std::uintptr_t InterfacePlayerTag = 0x8;
		constexpr std::uintptr_t InterfaceWorkerType = 0x123;
		// Player interface: its game session (0 when no game is running), which its push (InterfacePushAction) sends through.
		constexpr std::uintptr_t InterfaceSession = 0x4;
		// Front end: its list of menu windows (a pointer to the first; the game's own "window shown" lookup 0x5322D0 takes
		// the first with its shown flag set), and in each window its id (9 the skirmish screen, 34 the map list), shown flag
		// and next window. + 0x6016 is only the window the map list was opened from (9 or 32), not the one shown.
		constexpr std::uintptr_t FrontEndWindowList = 0x30FCE;
		constexpr std::uintptr_t MenuWindowId = 0x44;
		constexpr std::uintptr_t MenuWindowShown = 0x48;
		constexpr std::uintptr_t MenuWindowNext = 0x62;
		// A menu window's first widget, and in each widget the next one, its id, and its text id (button config + 0x40;
		// read each frame by text widgets (0x5323B0, nothing drawn while 0), and the title picture's number for titles).
		constexpr std::uintptr_t MenuWindowWidgets = 0x6A;
		constexpr std::uintptr_t MenuWidgetNext = 0x7C;
		constexpr std::uintptr_t MenuWidgetId = 0x74;
		constexpr std::uintptr_t MenuWidgetText = 0x30;
		// A list widget's row height in frame pixels (its draw, 0x5445F0, starts the rows at the top of its box and steps
		// by this for each row shown).
		constexpr std::uintptr_t MenuListRowHeight = 0x8C;
		// A widget's "hide my window after the click" flag (button config + 0x12), read by the click (0x528610) after the
		// button's action.
		constexpr std::uintptr_t MenuWidgetHidesWindow = 0x5D;
		// Front end: the skirmish map records (a pointer, 0x890 bytes each, players at + 0x80), their count, and the chosen
		// one's number.
		constexpr std::uintptr_t FrontEndMapRecords = 0x657C;
		constexpr std::uintptr_t FrontEndMapRecordCount = 0x6604;
		constexpr std::uintptr_t FrontEndChosenMapRecord = 0x6608;
		// Front end: the window titles' pictures (0x28 bytes each, by the title widget's text id field, button config + 0x40; the map list's is 9, text 2800),
		// their second pictures, and their sizes (4 ints each), as the title draw (0x536700) reads them.
		constexpr std::uintptr_t FrontEndTitleImages = 0x360C;
		constexpr std::uintptr_t FrontEndTitleImages2 = 0x39A4;
		constexpr std::uintptr_t FrontEndTitleSizes = 0x3D3C;
		// Front end: a byte; while it is 1 to 3 the chosen map's preview picture is drawn (widget 687's draw, 0x537C30).
		constexpr std::uintptr_t FrontEndPreviewShown = 0x30C1E;
		// Front end: what the picture draw (0x52CF90) is called on (thiscall's object).
		constexpr std::uintptr_t FrontEndPictureDrawer = 0x30D3F;
		// Front end: two flags copied from a level's details (bits 5 and 6 of its flags word, + 0x64C0) when the front end
		// reads them (0x535C30), 0 before any level is read. While either is set the briefing window is the short one: its
		// title shows only text 1 (else "text 0" - text 1, 0x53A41D) and the sub objective box is left out (0x53ADB2).
		// After playing Secret1 one was set [verified in game].
		constexpr std::uintptr_t FrontEndShortBriefing = 0x311B6;
		constexpr std::uintptr_t FrontEndShortBriefing2 = 0x311BA;
		// Front end: the chosen map's name (wide, 0x40 characters), which starting a skirmish copies into the level name.
		constexpr std::uintptr_t FrontEndChosenMap = 0x6580;
		// Interface: while set, the key event only takes Escape. What holds the bridge (+ 0x10 in it).
		constexpr std::uintptr_t InterfaceKeysHeld = 0x10E2;
		constexpr std::uintptr_t InterfaceOwner = 0x4;
		// What the hand does now (4 sells), and whether it is dragging out an area with it.
		constexpr std::uintptr_t InterfaceTool = 0x13DB;
		constexpr std::uintptr_t InterfaceToolDragging = 0x13F0;
		constexpr std::uintptr_t InterfaceToolArea = 0x13E4;
		constexpr std::uintptr_t InterfaceCursor = 0x12F6;
		// Whether the options menu is open, and whether the side panels are shown. While typing a name, keys go elsewhere. The
		// key event also stops on the two after the focus (+ 0x10D6, + 0x10DA) and on + 0xFD.
		constexpr std::uintptr_t InterfaceOptionsOpen = 0x2722;
		constexpr std::uintptr_t InterfacePanelShown = 0xF5;
		constexpr std::uintptr_t InterfaceTyping = 0x111;
		constexpr std::uintptr_t InterfaceFocus = 0x10D6;
		constexpr std::uintptr_t InterfaceKeysOther = 0xFD;
		constexpr std::uintptr_t OwnerBridge = 0x10;
		// Creature: owner's tag, creature data pointer; creature data flags (1 = worker)
		constexpr std::uintptr_t CreatureOwner = 0x28;
		constexpr std::uintptr_t CreatureData = 0x370;
		constexpr std::uintptr_t CreatureDataFlags = 0x686;
		// Creature data: the bed object (Objects.kwd id, 0 = none: the royals, Imps, Skeletons, Horny)
		constexpr std::uintptr_t CreatureDataLairObject = 0x771;
		// A creature's state block (creature + 0x24E): the creature itself
		constexpr std::uintptr_t StateBlockCreature = 0x8;
		// Creature's hero job (0 = none; run by 0x478800 from the hero idle 0x477850) and the player it is aimed at
		constexpr std::uintptr_t CreatureGoodJob = 0x409;
		constexpr std::uintptr_t CreatureGoodJobPlayer = 0x40D;
		// Creature's party: leader's tag, and flags (4 = follows the leader, as the hero idle 0x477850 checks)
		constexpr std::uintptr_t CreaturePartyLeader = 0x3DF;
		constexpr std::uintptr_t CreaturePartyFlags = 0x46F;
		// Player: tag of the player that defeated it (0 while still in the game)
		constexpr std::uintptr_t PlayerKilledBy = 0x132;
		// Game object: windowed flag and the window object
		constexpr std::uintptr_t GameWindowed = 0x10;
		constexpr std::uintptr_t GameWindow = 0xEC9;
		// Cursor drawer: the pointer image (slot 0, a surface), its source rectangle and position on screen, and the
		// screen surface it draws on (0 = not drawing). Slots 1 and 2 (+0x5C / +0x10 apart) hold the saved background.
		constexpr std::uintptr_t CursorImage = 0x54;
		// The game's surface wrapper (as at CursorImage): its DirectDraw surface, 0 while it has none (0x5B8150 reads it
		// for GetSurfaceDesc without checking).
		constexpr std::uintptr_t SurfaceWrapperSurface = 0x24;
		constexpr std::uintptr_t CursorSourceRect = 0x194;
		constexpr std::uintptr_t CursorX = 0x1C4;
		constexpr std::uintptr_t CursorY = 0x1C8;
		// The world's creature pool. What is under the hand: its kind (2 a creature of ours, 3 anyone else's) and its tag.
		constexpr std::uintptr_t WorldCreatures = 0x8;
		constexpr std::uintptr_t UnderHandKind = 0x1C;
		constexpr std::uintptr_t UnderHandTag = 0x20;
		// A thing: which of the world's lists it is on (0 creatures, 9 none, as a removed creature waiting in the pool, which
		// keeps its tag and is still marked in use), where it is (x, y, 4096 to a tile), and its player.
		constexpr std::uintptr_t ThingList = 0x12;
		constexpr std::uintptr_t ThingX = 0x1A;
		constexpr std::uintptr_t ThingY = 0x1E;
		constexpr std::uintptr_t ThingPlayer = 0x2A;
		// A live button: its sprite number and its text id, from its config's +0x3C and +0x40.
		constexpr std::uintptr_t ButtonSprite = 0x2C;
		constexpr std::uintptr_t ButtonTextId = 0x30;
		// An object: its type, how solid it is drawn (0 to 255), and flags (bit 0: still fading in). The Dungeon Heart's Arches (86)
		// and rings (88) start at 0 with that bit for the local player, and the heart's tick fades them in (0x4D9CB8).
		constexpr std::uintptr_t ObjectType = 0x12C;
		// The world's list of objects: the newest one's tag is at WorldCreatures + this (a 16 bit tag for each ThingList value),
		// and each thing has the next older one's. A new one goes in front (0x4B4A10), the save writes the oldest first
		// (0x4B6040) and the load makes them again in that order (0x4B65E0), so it stays by age [verified].
		constexpr std::uintptr_t ObjectsNewest = 0x4;
		constexpr std::uintptr_t ThingNextOlder = 0x8;
		// Which way it is turned, 16 bits, 0x800 a full turn (the bed maker gives each bed a random one right after making it).
		constexpr std::uintptr_t ObjectAngle = 0xF4;
		// ThingList's value for an object (tested: the Dungeon Heart's Arches are found by it).
		constexpr std::int32_t ObjectsList = 2;
		constexpr std::uintptr_t ThingAlpha = 0x8F;
		constexpr std::uintptr_t ThingFadeFlags = 0x9F;
		// A trap or door: the tag of its player, the type, and the slot in its vtable that removes it.
		constexpr std::uintptr_t ThingOwnerTag = 0x28;
		constexpr std::uintptr_t TrapDoorType = 0xF6;
		constexpr std::uintptr_t ThingRemoveSlot = 0x30;
		// The slot that ends a thing's health: its next turn destroys it, as when it is sold [verified: 0x4C3B08].
		constexpr std::uintptr_t ThingDestroySlot = 0x20;
		// A trap: the turn it was made on (its idle effect, when its type has one, moves it on), and flags: 0x20 not finished.
		constexpr std::uintptr_t TrapMadeTurn = 0x103;
		constexpr std::uintptr_t TrapFlags = 0x10C;
		constexpr std::uint8_t TrapUnfinishedFlag = 0x20;
		// A player's first trap (the next at CreatureNextOwned); the Workshop's progress (16 bit), list and unfinished things.
		constexpr std::uintptr_t PlayerFirstTrap = 0xC;
		constexpr std::uintptr_t PlayerManufactureProgress = 0x217;
		constexpr std::uintptr_t PlayerManufactureList = 0x219;
		constexpr std::uintptr_t PlayerBlueprints = 0xA21;
		// The interface: the trap type held.
		constexpr std::uintptr_t InterfaceHeldTrap = 0x13E8;
		// The world's effect maker, thiscall (world, effect, player tag, position, angle (16 bit), made thing) ret 0x14.
		constexpr std::uintptr_t WorldMakeEffect = 0x38C;
		// What it makes an effect with (0x50E490): the object at world + 4, then its + 0x10 (the bridge); none, and no effect
		// is made. The bridge's effect data by id is its vtable + 0x184, thiscall (bridge, id) ret 4, 0 for an id with no
		// record; making an effect (0x440420) reads that data's + 0x5F without testing it, so an unknown id crashed there.
		constexpr std::uintptr_t WorldEngine = 0x4;
		constexpr std::uintptr_t EngineBridge = 0x10;
		constexpr std::uintptr_t BridgeEffectData = 0x184;
		// A thing's look: its animation's last frame and the present one.
		constexpr std::uintptr_t ThingLook = 0x44;
		constexpr std::uintptr_t LookLastFrame = 0x30;
		constexpr std::uintptr_t LookFrame = 0x34;
		// 1 and 0 for a thing on the map; 2 while it is nowhere (held in a hand).
		constexpr std::uintptr_t ThingPlaced = 0x16;
		constexpr std::int32_t ThingPlacedNowhere = 2;
		// A creature: turns of poison left, what it takes a turn and whose it is; turns on fire left (flames and sound only) and
		// whose fire it is. All 16 bit, counted down by 0x48E160 and saved with the game.
		constexpr std::uintptr_t CreaturePoisonTurns = 0x45D;
		constexpr std::uintptr_t CreaturePoisonDamage = 0x45F;
		constexpr std::uintptr_t CreaturePoisonPlayer = 0x461;
		constexpr std::uintptr_t CreatureFireTurns = 0x469;
		constexpr std::uintptr_t CreatureFirePlayer = 0x46B;
		// The tile drawer (TileDraw): its renderer, and the index of its box piece in EngineThingTable (0 for none). The renderer's
		// slot +0xE8 draws an engine thing on a tile, thiscall (renderer, x, y, thing, 0), 0 when it failed.
		constexpr std::uintptr_t DrawerRenderer = 0x9E;
		constexpr std::uintptr_t DrawerBoxPiece = 0x35D;
		constexpr std::uintptr_t RendererDrawThingSlot = 0xE8;
		// The box piece: which sides show (1 top, 2 bottom, 4 left, 8 right, and 0x10 always set by the game), bit 0 of +0xD5 set
		// while it is in use, its position (x, y, z), and bit 0 of +0x100 once placed.
		constexpr std::uintptr_t BoxPieceSides = 0x81;
		constexpr std::uintptr_t BoxPieceInUse = 0xD5;
		constexpr std::uintptr_t BoxPiecePosition = 0xD6;
		// Any bridge thing's position: x, y, z, 32-bit, 4096 per tile (0x446C70 takes the tile as >> 12).
		constexpr std::uintptr_t BridgeThingPosition = 0xD6;
		// The bridge's lights (Flame: CLight, 0x146 bytes, made by 0x4397E0 and set up by 0x43A1E0): the first at bridge
		// + 0x33A, each one's next at + 0x13C. A light's color now (three 16-bit 0-255; + 0x11F holds the one it was made
		// with), its reach (32-bit, 4096 per tile, at most 0x2780) and strength (a byte, 128 by default).
		constexpr std::uintptr_t BridgeLights = 0x33A;
		constexpr std::uintptr_t LightNext = 0x13C;
		constexpr std::uintptr_t LightColor = 0x111;
		constexpr std::uintptr_t LightRadius = 0x117;
		constexpr std::uintptr_t LightStrength = 0x145;
		constexpr std::uintptr_t BoxPiecePlaced = 0x100;
		// An engine thing's tint: three color bytes and 255, set white or to an owner's color as the game sets a thing up
		// (0x436317, 0x43639B) [verified: the stores; that the box piece is drawn with it is unverified].
		constexpr std::uintptr_t EngineThingTint = 0x6E;
		// A creature: its level, and flags. Flag 0x40 makes its removal leave nothing behind, with no death, sound or corpse;
		// 0x20 and 0x80 are other things its death does.
		constexpr std::uintptr_t CreatureLevel = 0x403;
		// A creature's hit points now, 32 bit (the makers set it, 0x52098C) [verified].
		constexpr std::uintptr_t CreatureHealth = 0x40;
		// Creature data (CreatureData): its health at level 1, 16 bit; other levels are the settings' percent table below
		// times it / 100 (0x48B120) [verified].
		constexpr std::uintptr_t CreatureDataHealth = 0x692;
		// In the global settings (GlobalSettingsPointer): the most health percent table, 16 bit by level.
		constexpr std::uintptr_t SettingsLevelHealthPercent = 0xE1;
		// The melee damage percent table, 16 bit by level (level 1 uses the base damage, 0x494E6D) [verified].
		constexpr std::uintptr_t SettingsLevelMeleePercent = 0x117;
		constexpr std::uintptr_t CreatureFlags = 0x3E6;
		// Possession actions (docs/game/possession.md). A creature: hunger (32 bit, state block + 0x4C), sleep left (32
		// bit, state block + 0x58), its bed object's tag, prison holder (the player whose Prison or pit holds it), attack
		// target, when its melee last hit (game turn), the possessed creature it follows, and (on the possessed one) its
		// number of followers (32 bit).
		constexpr std::uintptr_t CreatureHunger = 0x29A;
		// Hunger's growth (the state block's hunger step, 0x477C20, run by the creature's think 0x476FC0, which the creature
		// tick skips while it is possessed, + 0x3E6 bit 0x80, at 0x48A026): every CreatureDataHungerPeriod turns (32 bit)
		// since the last growth (CreatureLastHungerTurn, state block + 0x48, 32 bit) hunger grows by the type's rate (byte),
		// at levels above 1 times the settings' percent table (16 bit by level) / 100. Workers (data flags + 0x686 bit 1)
		// are never hungry (the think skips the step for them). A creature wants to eat once hunger reaches one step.
		constexpr std::uintptr_t CreatureLastHungerTurn = 0x296;
		constexpr std::uintptr_t CreatureDataHungerPeriod = 0x5CE;
		constexpr std::uintptr_t CreatureDataHungerRate = 0x66D;
		constexpr std::uintptr_t SettingsLevelHungerPercent = 0x171;
		// Tiredness's growth, in the same step: when CreatureDataAwakeTime turns (32 bit) have passed since the last sleep
		// (CreatureLastSleepTurn, state block + 0x54), sleep left (CreatureSleepLeft) is set to the sleep length and the
		// last sleep to now (not in states whose table entry has flag 0x10). Sleep left above 0: the creature is tired.
		constexpr std::uintptr_t CreatureLastSleepTurn = 0x2A2;
		constexpr std::uintptr_t CreatureDataAwakeTime = 0x5D2;
		// A player's gold (32 bit); the world's player events (passed to PlayerEvent).
		constexpr std::uintptr_t PlayerGold = 0x7E;
		constexpr std::uintptr_t WorldEvents = 0x2E54;
		// Experience toward the next level (32 bit; 0x457880 adds to it and levels up at the mark).
		constexpr std::uintptr_t CreatureExperience = 0x3FF;
		// A shot: the tag of the thing that cast it, and "cast by a possessed creature" (32 bit).
		constexpr std::uintptr_t ShotCastBy = 0x145;
		constexpr std::uintptr_t ShotCastByPossessed = 0x151;
		// A shot's damage (32 bit; from the shot data's + 0x37, or the casting creature's spell, 0x49846F) [verified].
		constexpr std::uintptr_t ShotDamage = 0x13D;
		// Creature data: walk and run speed per game turn (32 bit; the record's speed / the settings' + 0x40, copied by
		// 0x492320); movement reads them each time [verified].
		constexpr std::uintptr_t CreatureDataWalkSpeed = 0x5B4;
		constexpr std::uintptr_t CreatureDataRunSpeed = 0x5B8;
		constexpr std::uintptr_t CreatureSleepLeft = 0x2A6;
		constexpr std::uintptr_t CreatureBed = 0x3B7;
		constexpr std::uintptr_t CreaturePrisonHolder = 0x3CB;
		constexpr std::uintptr_t CreatureAttackTarget = 0x3F9;
		constexpr std::uintptr_t CreatureFollowing = 0x482;
		constexpr std::uintptr_t CreatureFollowerCount = 0x488;
		// Creature data: its sleep length (32 bit, what sleep left is set to when it gets tired) and its Training Room
		// experience per second at level 1 (16 bit; other levels scale it by the settings' table below, in percent).
		constexpr std::uintptr_t CreatureDataSleepLength = 0x5D6;
		constexpr std::uintptr_t CreatureDataTrainingExperience = 0x6B9;
		constexpr std::uintptr_t SettingsLevelTrainingPercent = 0x1EF;
		// The world's "thing in front of the possessed creature" (vtable), thiscall (world, creature, position, angles),
		// ret 0xC: a tag.
		constexpr std::uintptr_t WorldThingInFront = 0x334;
		// A room's things (first tag; a thing's next is at + 0x12A). A Prison: its door's tile (x, y, 32 bit each), the
		// bar lifted (32 bit), the door open (32 bit), the countdown to closing it (byte, room ticks).
		constexpr std::uintptr_t RoomFirstThing = 0xE;
		constexpr std::uintptr_t ThingNextInRoom = 0x12A;
		constexpr std::uintptr_t PrisonDoorX = 0x51;
		constexpr std::uintptr_t PrisonBarLifted = 0x59;
		constexpr std::uintptr_t PrisonDoorOpen = 0x5D;
		constexpr std::uintptr_t PrisonDoorCountdown = 0x61;
		// Input system: the DirectInput mouse (its device part is 0x10 in) and the mouse's position object.
		constexpr std::uintptr_t InputMouseDevice = 0x5C;
		constexpr std::uintptr_t InputKeyboardDevice = 0x58;
		constexpr std::uintptr_t InputDevicePart = 0x10;
		constexpr std::uintptr_t InputMouse = 0x64;
		// Input system: the control keys object, which the DirectInput mouse hands its events to (0x5BC060 gives it to the mouse) [verified].
		constexpr std::uintptr_t InputControlKeys = 0x60;
		// Its vtable's listener calls for movement and button events.
		constexpr std::uintptr_t ListenerMouseMove = 0x14;
		constexpr std::uintptr_t ListenerMouseButton = 0x18;
		// An input event (0x5DDA90): its time (ms), "not handled yet" (1 until the game takes it from its queue),
		// movement: axis (0 x, 4 y, 8 wheel) and amount; button: key (0xF0 left, 0xF1 right, 0xF2 middle, 0xF3 other),
		// a point (0, 0), the DirectInput data byte (0x80 pressed) and flags (8 pressed; 1, 2, 4 Shift, Ctrl, Alt).
		constexpr std::uintptr_t InputEventTime = 0x4;
		constexpr std::uintptr_t InputEventPending = 0x8;
		constexpr std::uintptr_t MouseMoveAxis = 0xC;
		constexpr std::uintptr_t MouseMoveAmount = 0x10;
		constexpr std::uintptr_t MouseMoveEventSize = 0x14;
		constexpr std::uintptr_t MouseButtonKey = 0x10;
		constexpr std::uintptr_t MouseButtonData = 0x1C;
		constexpr std::uintptr_t MouseButtonFlags = 0x20;
		constexpr std::uintptr_t MouseButtonEventSize = 0x24;
		// Player interface: in a menu (int; Flame's inMenu, read by the mouse handler 0x4065C1), and the mouse turns or zooms the view (int, set while key
		// action 0x2B or 0x2C is held, 0x406AE4; the view then moves by the mouse's movement, 0x5B2BB0) [verified].
		constexpr std::uintptr_t InterfaceInMenu = 0x2722;
		constexpr std::uintptr_t InterfaceMouseLook = 0x13CB;
		// DirectInput device part: the cooperative flags wanted, and the window it last set them for.
		constexpr std::uintptr_t InputDeviceFlags = 0x4;
		constexpr std::uintptr_t InputDeviceWindow = 0x18;
		// Mouse position object: x and y as floats (the whole numbers at +0x10 and +0x14 come from these), the movement
		// since last asked, and what the raw movement is multiplied by.
		constexpr std::uintptr_t MouseFloatX = 0x20;
		constexpr std::uintptr_t MouseFloatY = 0x24;
		constexpr std::uintptr_t MouseMovedX = 0x28;
		constexpr std::uintptr_t MouseMovedY = 0x2C;
		constexpr std::uintptr_t MouseSpeed = 0x30;
		constexpr std::uintptr_t CursorScreen = 0x224;
		// Front end: the back buffer surface it draws onto this frame (set at the start of its 2D pass)
		constexpr std::uintptr_t FrontEndBackBuffer = 0x30340;
		// Front end: number of player slots on the chosen map (byte), and the menu state (byte, 7 = skirmish)
		constexpr std::uintptr_t FrontEndSlotCount = 0x5AAC;
		constexpr std::uintptr_t FrontEndMenuState = 0x30344;
		// Front end: 1 when this machine hosts the multiplayer game (Add Computer Player checks it, menu state 0x10)
		constexpr std::uintptr_t FrontEndIsHost = 0x311F2;
		// Player slot: a human's network id (from MLDPlay::GetPlayerDesc when the player joins; sent with the slot)
		constexpr std::uintptr_t PlayerSlotNetworkId = 0x3B;
		// Window config: its button list
		constexpr std::uintptr_t WindowConfigButtons = 0x3E;
		// Button config entry: id (int), click handler (cdecl (int, int, front end)), y, renderer, text id and
		// Video player settings block (Address::VideoPlayerConfig), as 0x5AABF0 places the film on the screen:
		// flags (0x40 doubles the shown width, 0x30 the height; 4 / 8 center it across / down; 1 / 2 add the
		// offsets below; 0x80 / 0x100 replace the shown width / height), the film's own size, offsets and sizes.
		constexpr std::uintptr_t VideoConfigFlags = 0x4;
		constexpr std::uintptr_t VideoConfigFilmHeight = 0x60;
		constexpr std::uintptr_t VideoConfigFilmWidth = 0x64;
		constexpr std::uintptr_t VideoConfigOffsetX = 0x68;
		constexpr std::uintptr_t VideoConfigOffsetY = 0x6C;
		constexpr std::uintptr_t VideoConfigShownWidth = 0x70;
		constexpr std::uintptr_t VideoConfigShownHeight = 0x74;
		// pre-rendered text index
		constexpr std::uintptr_t ButtonConfigId = 0x1;
		constexpr std::uintptr_t ButtonConfigClick = 0x6;
		// The window a click opens (and a flag after it, 1) [verified in the export: the options menu's buttons have 33, 25,
		// 23, 24, 34, 35 there, the windows Level Objective to Restart Level open].
		constexpr std::uintptr_t ButtonConfigOpensWindow = 0xE;
		// The player interface's view the ally window (window 42, 0x4250F0) draws its text into, with the interface as
		// GuiViewText's this [verified in the export: LEA EDX,[EBX + 0x1984] pushed as the view, then MOV ECX,EBX, 0x4255D1].
		constexpr std::uintptr_t InterfaceAllyView = 0x1984;
		// Right-click handler, and the first argument both handlers get (the second is at + 0x1A)
		constexpr std::uintptr_t ButtonConfigRightClick = 0xA;
		constexpr std::uintptr_t ButtonConfigClickArgument = 0x16;
		// Position and size (int16 each); + 0x2C/+ 0x2E repeat the size for the text area
		constexpr std::uintptr_t ButtonConfigX = 0x20;
		constexpr std::uintptr_t ButtonConfigWidth = 0x24;
		constexpr std::uintptr_t ButtonConfigHeight = 0x26;
		constexpr std::uintptr_t ButtonConfigTextWidth = 0x2C;
		constexpr std::uintptr_t ButtonConfigTextHeight = 0x2E;
		constexpr std::uintptr_t ButtonConfigY = 0x22;
		constexpr std::uintptr_t ButtonConfigRender = 0x38;
		constexpr std::uintptr_t ButtonConfigTextId = 0x40;
		constexpr std::uintptr_t ButtonConfigTextIndex = 0x44;
		// Live button: pre-rendered text index the renderer draws
		constexpr std::uintptr_t ButtonTextIndex = 0x34;
		// Button config: kind (byte; 0 click button, 3 slider, 7 text), tick (cdecl (button, front end), every frame),
		// and for sliders the range (+ 0x16 minimum, + 0x1A maximum, as the slider's configure 0x528EF0 reads them)
		constexpr std::uintptr_t ButtonConfigKind = 0x0;
		constexpr std::uintptr_t ButtonConfigTick = 0x34;
		constexpr std::uintptr_t SliderConfigMaximum = 0x1A;
		// Live button (the button setup copies these from its config): shown (int, 1 = yes), id, and for text labels
		// the text
		constexpr std::uintptr_t ButtonShown = 0x61;
		// Live button: its layout box (4 ints, for GuiBoxToScreen), highlighted when the mouse is over it, and the mouse over it
		// (the options menu's text buttons, 0x428A30, draw at full brightness with both, else 200)
		constexpr std::uintptr_t ButtonLayoutBox = 0x14;
		constexpr std::uintptr_t ButtonHighlights = 0x38;
		constexpr std::uintptr_t ButtonMouseOver = 0x49;
		constexpr std::uintptr_t ButtonId = 0x74;
		constexpr std::uintptr_t ButtonText = 0x80;
		// Slider vtable: set value, thiscall (slider, value) ret 4, clamped to its range
		constexpr std::uintptr_t SliderSetValue = 0x14;
		// Player slot: relations to the other slots (8 + 8 bytes) and flags (low 3 bits: 0 empty, 1 AI, 2/3 human)
		constexpr std::uintptr_t PlayerSlotRelations = 0x2A;
		constexpr std::uintptr_t PlayerSlotAlliances = 0x32;
		constexpr std::uintptr_t PlayerSlotFlags = 0x3A;
	}
	constexpr std::uintptr_t DisplayDeviceSize = 0x21A;
	// Each mode starts with width, height and bit depth as 32-bit ints.
	constexpr std::uintptr_t DisplayModeSize = 0x7C;
	constexpr std::uint32_t GuiViewInlineTileCount = 140;
	constexpr std::uint32_t EngineHeapChunkSize = 0x200000;
	constexpr std::uint32_t PlayerSlotCount = 8;
	constexpr std::uintptr_t PlayerSlotSize = 63;
	constexpr std::uintptr_t PlayerSlotTextSize = 0x66;
	constexpr std::uintptr_t ButtonConfigSize = 0x50;
	constexpr std::uintptr_t PrerenderEntrySize = 0x88;
	// A frame description (pixel format, pixels, width, height, pitch)
	constexpr std::size_t FrameDescriptionSize = 0x28;
	// Front end window holding the skirmish lobby, and the player number of keeper slot 0
	constexpr std::int32_t SkirmishWindowId = 9;
	constexpr std::uint8_t SinglePlayerWindowId = 2;
	constexpr std::size_t PlayerTableEntrySize = 0x1125;
	constexpr std::uint16_t TagMask = 0xFFF;
	constexpr std::uint32_t TerrainIsRoomFlag = 0x10;
	// Terrain flag: always seen. At world setup, skirmish and multiplayer games with fog of war (0x451FD0, from 0x50C800) mark
	// such tiles seen (tile + 8 | 0x2000, the TileSeen bit); campaign levels and My Pet Dungeon never did. No stock terrain has it.
	constexpr std::uint32_t TerrainAlwaysSeenFlag = 0x200;
	constexpr std::uint16_t RoomOverWaterFlag = 1;
	constexpr std::uint16_t RoomOverLavaFlag = 2;
	constexpr std::int32_t MultiplayerWindowId = 32;
	constexpr std::uint32_t FirstKeeperPlayer = 3;
	constexpr std::uint8_t LocalPlayerChosenFlag = 0x80;
	constexpr std::uint8_t GoodPlayer = 1;
	// Object types (ObjectType): an egg (laid in a Hatchery, hatches into a chicken, type 9).
	constexpr std::uint8_t ObjectEgg = 0x2F;
	constexpr std::uint8_t ObjectChicken = 9;
	constexpr std::uint8_t ObjectWarlockBed = 27;
	constexpr std::uint8_t CreateImpSpell = 4;
	constexpr std::uint32_t SpellAvailable = 3;
	// States in the room, door, trap and spell availability lists
	constexpr std::uint32_t StateResearchable = 2;
	constexpr std::uint32_t StateAvailable = 3;
	constexpr std::size_t AvailabilityEntrySize = 9;
	constexpr std::size_t SpellEntrySize = 0x11;
	// The Good player's mana, as the game sets it every tick
	constexpr std::int32_t UnlimitedMana = 0x7FFFFFFF;
	constexpr std::uint32_t CreatureWorkerFlag = 1;
	// Creature data flags + 0x686 bit 0x80, with the worker flag: the Imp's drop rules (0x450910). It may be dropped into
	// the heart's middle 3x3 (where 0x459180 takes a worker that lands there away), and not onto a Portal or
	// Mercenary Portal. Also read when the interface picks "the" Imp type (first type with both) and by 0x4E8C60.
	constexpr std::uint32_t CreatureImpDropFlag = 0x80;
	constexpr std::uint8_t PartyFollowerFlag = 4;
	// The action kind of "exit to Windows" (the in-game confirmation's yes, 0x4205B0, sends it with this player's tag).
	constexpr std::int32_t ActionExitToWindows = 0x7D;
	constexpr std::int32_t PlayModeCampaign = 1;
	constexpr std::int32_t PlayModeSkirmish = 2;
	constexpr std::int32_t PlayModeMultiplayer = 3;
	// Wide characters in the game settings' level name.
	constexpr std::size_t LevelNameLength = 64;
	constexpr std::uint32_t ActionListCapacity = 16;
	constexpr std::uint8_t PortalMercenaryFlag = 8;
	constexpr std::size_t CreatureCountEntrySize = 0xD;
	constexpr std::size_t CreatureCountValue = 9;
	constexpr std::size_t CreatureListEntrySize = 5;
	// A list row is { type, count, 3 bytes }. The game copies and sends the last 3 but level setup only reads type and
	// count, so they can carry our session values.
	constexpr std::size_t CreatureListFreeByte = 2;
	constexpr std::size_t CreatureAttractionBytes = 6;
	constexpr std::size_t CreatureAttractionEntrySize = 3;
	constexpr std::uint8_t AttractionKindRoom = 1;
	// Room type ids (Lair 2 and Mercenary Portal 0x19 seen in the game's own code, the rest [reference] Flame)
	// Room type ids, named as in the game (a space is "_"). See docs/game/rooms.md.
	namespace Room {
		constexpr std::uint8_t Lair = 2;
		constexpr std::uint8_t Hatchery = 4;
		constexpr std::uint8_t Dungeon_Heart = 5;
		constexpr std::uint8_t Portal = 3;
		constexpr std::uint8_t Library = 6;
		constexpr std::uint8_t Training_Room = 7;
		constexpr std::uint8_t Treasury = 1;
		constexpr std::uint8_t Work_Shop = 10;
		constexpr std::uint8_t Casino = 15;
		constexpr std::uint8_t Guard_Room = 9;
		constexpr std::uint8_t Wooden_Bridge = 8;
		constexpr std::uint8_t Prison = 11;
		constexpr std::uint8_t Torture_Chamber = 12;
		constexpr std::uint8_t Stone_Bridge = 17;
		constexpr std::uint8_t Graveyard = 14;
		constexpr std::uint8_t Combat_Pit = 16;
		constexpr std::uint8_t Temple = 13;
		constexpr std::uint8_t Hero_Gate_Final = 18;
		constexpr std::uint8_t Hero_Gate_2x2 = 20;
		constexpr std::uint8_t Hero_Gate_3x1 = 23;
		constexpr std::uint8_t Hero_Portal = 25;
	}
	// Creature (unit) type ids, named as in the game (a space is "_"), as the level editor shows them. See
	// docs/game/creatures.md.
	namespace Creature {
		// Evil creatures
		constexpr std::uint8_t Imp = 1;
		constexpr std::uint8_t Bile_Demon = 3;
		constexpr std::uint8_t Mistress = 4;
		constexpr std::uint8_t Warlock = 5;
		constexpr std::uint8_t Dark_Elf = 6;
		constexpr std::uint8_t Goblin = 7;
		constexpr std::uint8_t Vampire = 8;
		constexpr std::uint8_t Skeleton = 9;
		constexpr std::uint8_t Troll = 10;
		constexpr std::uint8_t Salamander = 11;
		constexpr std::uint8_t Firefly = 12;
		constexpr std::uint8_t Black_Knight = 22;
		constexpr std::uint8_t Dark_Angel = 23;
		constexpr std::uint8_t Rogue = 24;
		constexpr std::uint8_t Horny = 27;
		constexpr std::uint8_t Maiden_Of_The_Nest = 45;
		// Good creatures
		constexpr std::uint8_t Prince_Tristran = 2;
		constexpr std::uint8_t Knight = 13;
		constexpr std::uint8_t Dwarf = 14;
		constexpr std::uint8_t Giant = 15;
		constexpr std::uint8_t Wizard = 16;
		constexpr std::uint8_t Elven_Archer = 17;
		constexpr std::uint8_t Thief = 18;
		constexpr std::uint8_t Monk = 19;
		constexpr std::uint8_t Fairy = 20;
		constexpr std::uint8_t King_Reginald = 21;
		constexpr std::uint8_t Guard = 25;
		constexpr std::uint8_t Prince_Felix = 26;
		constexpr std::uint8_t Stone_Knight = 28;
		constexpr std::uint8_t Lord_Of_The_Land = 29;
		constexpr std::uint8_t Royal_Guard = 30;
		constexpr std::uint8_t Prince_Balder = 31;
	}
}
