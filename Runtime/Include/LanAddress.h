#pragma once
namespace KeeperForge2 {
	// LAN games on a machine with several network adapters (Wi-Fi and cable, a VPN, a virtual machine's adapter): the
	// game puts its first address into the game description it sends, which may be on a network the other player
	// cannot reach. The host now gives each player the address on the same network as that player, or the one set in
	// lan_address. Off while Steam multiplayer is on (those games go through Steam). From Flame (multi_interface_fix).
	// See docs/game/game-fixes.md ("Several network adapters").
	class LanAddress {
		public:
			// After SteamMultiplayer::Install.
			static void Install();
	};
}
