# The creature panel's Imp picture (WorkerPanel)

[user, 2026-12-23] The lines between the four rows of the creature panel's tall Imp picture are taken off the picture and
drawn over the panel instead, so they are not part of the portrait. Runtime/Source/WorkerPanel.cpp.

## The game's side [verified in the assembly]
- The tall picture is one button (Flame's layout of the creature panel: at 368, 12, 64 by 264, its picture 0x9D,
  gui\tabs\t-cp-imp). Its render 0x4177D0 (cdecl (button, panel)) picks a picture by the panel's view (+ 0x124: 0 to 3)
  and sets it as the button's (+ 0x2C): 0x9E gui\tabs\t-cp-total, 0x9F -jobs, 0xA0 -fights, 0xA1 -moods (names from the
  panel's picture list at 0x6AA845 on). Then the generic picture render 0x4129E0 draws it. The four numbers are drawn
  over it by other buttons.
- The lines are painted into each of those pictures; the panel draws nothing of its own between the rows.
- 0x4129E0 finds the button's screen box with the button's layout box (0x528570) and the GUI manager at panel + 0x10C6
  (0x52C630, layout 2560 by 1920 to the screen's pixels); the box is left, top, right, bottom.

## What KeeperForge2 does
- ModPictures::CleanTexture: the first time the game asks for one of the five pictures by name (0x59A3C0), it is read
  from the texture file with the game's decoder (TexturePrepass::ReadTexture), cleaned, written as a PNG into
  KeeperForge2\cache\pictures\EngineTextures and given to the game in its place.
- Cleaning: near a quarter, a half and three quarters of the height, the row where nearly every pixel is the row's own
  color and unlike the rows two above and two below is a line (up to a few rows thick). Its rows are painted with a blend
  of the rows above and below, and its place and color are kept. If a line is not found the picture stays as it is (a
  warning names it).
- 0x4177D0 is hooked: after the game draws the picture, the button's screen box and the view's picture are kept. The
  renderer draws the kept lines there over each frame shown within a quarter of a second (Renderer::SetOverlayRects),
  at least a pixel thick.
- The lines are drawn over the finished frame, so something drawn over the panel (a window, the hand's creature) can
  have them over it. [unverified in game]
