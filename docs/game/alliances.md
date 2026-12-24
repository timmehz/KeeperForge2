# Alliances

How players become allies in multiplayer, and ComputerAllies (Runtime/Source/ComputerAllies.cpp), which lets computer
players accept.

## The game's alliances [verified in the export]
- Each player has a byte for every player number at + 0x1AE: not 0 for an ally (a player is its own ally). The ally
  test is 0x4BF3D0, the enemy test 0x4BF390.
- Each player also has a byte for every player number at + 0x1B6: an alliance it has offered to that player.
- The ally window is window 42 (its config at 0x693B98, buttons at 0x692148). It opens with the ally key (A, which
  CameraControls moves to Y; docs/game/camera-controls.md) through 0x425070, cdecl (0, 0, interface), called at
  0x40635C, only in multiplayer (play mode 0x75AD4B = 3), and with the ally button beside the objectives button
  (window 39, its second button, x 88, 88x128, sprite 0x99, text 262 as the ally window's title [reference: Flame's
  layout]; [verified in the export] its click 0x4247F0 calls 0x425070, its tick 0x424810 shows it, + 0x61, only when
  the play mode is 3). The ally window's own button at 0x692A58 (render 0x4129A0) calls 0x425070 to close it. Each other player has a row (0x4255F0 shows the rows for the players there, computer players included).
- A row's alliance button (0x425B50) sends a player action (0x527130):
  - when the other player has offered, kind 0x7B (accept);
  - otherwise kind 0x76 with value 1 to offer, or 0 to take one's offer back;
  - with an alliance already, kind 0x7A (break it).
- The actions' handlers are set up in a table at 0x5124xx (0x14 bytes each: the kind, then its values and its
  handler), copied into the world (+ 0x1684, by kind) at its set-up (0x509AB5). The handlers are thiscall (world,
  action) ret 4; the action has the other player's tag at + 0, a value at + 4 and the acting player's tag at + 0x10.
  - 0x76 at 0x513EE0: the acting player's + 0x1B6 + the other's number set to 1 (offer) or 0, and with an offer the
    game's alliance message (0x4C4600, kind 0x52).
  - 0x7B at 0x513FF0: both players' offers cleared, both + 0x1AE bytes set to 1, and the game's messages.
  - 0x7A at 0x513F60: both + 0x1AE bytes cleared.
- So two players become allies only when both act. A computer player never offers or accepts, so an offer to one
  stayed an offer.
- Level start (0x50C800) also makes allies of keepers the lobby put on one team (0x55DD40), in skirmish and multiplayer.

## ComputerAllies [written 2026-12-14, not tested yet]
- A multiplayer game here is one in the multiplayer play mode, or one started from the multiplayer lobby
  (KeeperColors::MultiplayerGame). [verified in game] A game hosted with only computer players is played in the
  skirmish mode (0x75AD4B = 2), so the ally window would not open there (0x425070 checks for 3). For that game,
  0x425070 is hooked and the play mode is multiplayer for that call only. With other humans the mode is 3 on every
  machine. A game with no other human runs on one machine, so nothing can differ between machines.
- 0x513EE0 is hooked. After the game's own handling, in a multiplayer game, an offer (value 1) from a human player (+ 0x10FA,
  an active computer player, is 0) to a computer player (+ 0x10FA not 0) is accepted at once: the accept handler
  0x513FF0 runs on the same action, as if the computer player had accepted.
- This runs in the game's handling of the action, which every machine does at the same game turn, and reads only world
  state, so every machine makes the same alliance.
- The window, its buttons and its messages are the game's own. Taking an alliance back again (break) is the game's 0x7A.
- The ally button (0x424810's tick) is shown in a game started from the multiplayer lobby too: the tick is hooked, and
  outside the multiplayer mode it shows the button when KeeperColors::MultiplayerGame. Its click goes through 0x425070,
  hooked as above. (An Alliances text button in the options menu was tried first, as no panel button had been found;
  it was taken out when the game's own button was found.) The options menu's buttons keep the window they open at
  + 0xE of their entry (GameAddresses ButtonConfigOpensWindow) [verified in the export].
