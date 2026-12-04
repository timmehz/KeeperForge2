#pragma once
namespace KeeperForge2 {
	// At log_level trace: every message the game sends to and gets from the other players (data, guaranteed, system and
	// chat), with who sent it to whom, its kind and name, its size and its first bytes. From Flame (protocol_dump). See
	// docs/game/steam-multiplayer.md ("Packet log").
	class PacketLog {
		public:
			// After the features that check the network calls' bytes (CoopCampaign).
			static void Install();
	};
}
