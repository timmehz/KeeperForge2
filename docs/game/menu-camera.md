# The main menu's camera (menu_camera)

[user, 2026-12-23] The player moves the main menu's 3D view to look around it. Runtime/Source/MenuCamera.cpp.

## How the world is drawn [verified in the assembly]
- 0x575A00 (cdecl (camera, light scale)) draws the world from the camera it is given: position (3 floats, tiles), rotation
  (9 floats, row major, view to world), focal length, viewport. It copies them to the engine's camera (0x760AB8 on), then
  finds and draws what is in view from that, so the tiles in view follow the camera it is given.
- Its only caller is 0x5990E5, in the engine interface's frame 0x598880, which builds that camera from the bridge's camera
  (vtable + 0xD0) for the menu's 3D view and for a level alike.

## What KeeperForge2 does
- 0x575A00 is hooked. While the 3D menu runs (GameCfg's front end 3D flag, 0x75AEAF, set; the menu has a world of its own,
  so the world pointer is not null there: the first version tested for that and never moved), the camera it is given gets the player's
  changes, and is put back after the call, so the menu's own camera (its paths between the menu's screens) is untouched.
- Keys are read with GetAsyncKeyState while the game's window is in front: WASD or the arrow keys move along the ground
  by where the view looks, Q and E turn about the world's up, R and F (Page Up, Page Down) tilt about the view's right,
  Shift is three times faster. The wheel goes in and out along the view. A middle click puts everything back.
- The changes stay when the menu flies to another of its screens; a middle click puts the view back.
- Keys typed into the menu's text boxes (a player name, the lobby's chat) also move the view. menu_camera: off turns it
  all off.
- Which way Q/E and R/F go, and the speeds, are not tried in game yet. [unverified in game]
