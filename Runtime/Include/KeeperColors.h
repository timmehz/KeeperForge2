#pragma once
namespace KeeperForge2 {
	// Keeper colors (docs/game/keeper-colors.md): each keeper's color can be changed, kept in config.yml
	// (keeper_color_red, _blue, _green, _yellow, _purple: six hex digits or game). The game keeps three shades per player in
	// its player color table; the color chosen becomes the bright one and the other two follow it the way the game's own
	// do. Claimed floors and wall tops are per-player meshes with their color in their textures: the textures only one
	// keeper's meshes use are recolored as the game paints them into its texture cache. The skirmish screen gets a color
	// box beside each row of its player list; clicking one opens a color picker (ColorPicker) for that row's keeper.
	// The multiplayer lobby gets the same boxes: each player colors their own keeper (keeper_color_multiplayer) and anyone
	// the computer players; the colors travel as Steam lobby member data, so every player sees the same ones.
	class KeeperColors {
		public:
			// After SkirmishSwapKeeper and CoopCampaign, which add their buttons to the same skirmish screen.
			static void Install();
			// Whether the game being played was started from the multiplayer lobby. Not the same as the play mode: a game
			// hosted with only computer players (no other human) is played in the game's skirmish mode (0x75AD4B = 2).
			static bool MultiplayerGame();
	};
}
