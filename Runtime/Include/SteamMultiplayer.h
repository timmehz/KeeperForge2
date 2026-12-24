#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>
namespace KeeperForge2 {
	// Multiplayer through Steam. KeeperForge2 keeps a Steam lobby: public (steam_lobby: public, players running
	// KeeperForge2 are matched into the same lobby) or friends only; friends can also join through a Steam invite
	// ("Invite to Game" in the Steam friends list or overlay) or "Join Game". Everyone in the lobby can then
	// play through the game's own Multiplayer > TCP/IP screens: the game's UDP traffic (WEANETR.dll) goes through
	// Steam, each player having a made-up address built from their Steam account, so hosted games show up in the
	// session list as on a LAN. Needs steam_api.dll (32-bit) in the game folder or the KeeperForge2 folder and
	// Steam running. It runs as Steam app 480 (Steam's shared test app, which every account has; Dungeon Keeper 2 is
	// 2616460). Controlled by "steam_multiplayer" and "steam_lobby" in config.yml.
	// See docs/game/steam-multiplayer.md.
	class SteamMultiplayer {
		public:
			static void Install();
			// Whether Steam multiplayer is on: the game's TCP/IP games go through Steam (WEANETR.dll's socket calls are ours).
			static bool IsActive();
			// For the log, in a multiplayer game: each game turn, and how long the game's rolling save took.
			static void OnGameTurn();
			static void OnWorldSaved(std::uint64_t milliseconds);
			// The multiplayer lobby screen is being drawn (each frame while shown): F6 there opens Steam's invite window.
			static void OnLobbyDrawn();
			// What this machine runs, as text, put on this player in each Steam lobby it is in (lobby member data), so every
			// member can read it. Set before the lobby is made (ModCheck).
			static void SetIdentityProvider(std::string (*provider)());
			struct Member {
				std::uint64_t steamId = 0;
				std::string name;
				// What it put as its identity ("" if none: an older KeeperForge2).
				std::string identity;
			};
			// The other members of this machine's Steam lobby (empty without Steam multiplayer).
			static std::vector<Member> OtherMembers();
			// This machine's Steam account and name (0 and "" without Steam multiplayer).
			static std::uint64_t MySteamId();
			static std::string MyName();
			// KeeperForge2's own messages between the machines in the Steam lobby (Steam lobby chat, which the game never
			// shows). Sent to every member, this machine too; false when there is no lobby to send to. Any thread.
			static bool SendLobbyMessage(const std::string& text);
			// Called on the Steam thread for each message from a member of our lobby (same lobby password). The sender is the Steam account Steam says
			// sent it, so it cannot be made up by the message. Every handler gets every message.
			static void AddLobbyMessageHandler(void (*handler)(std::uint64_t sender, const std::string& text));
			// Steam's server time (seconds since 1970, UTC): the same trusted clock for every player, whatever their PC's
			// clock says. nullopt without Steam multiplayer or while Steam's servers cannot be reached. Any thread.
			static std::optional<std::int64_t> ServerTime();
			// Called on the Steam thread about once a second (and once before the first lobby is made). Set before Install.
			static void AddTickHandler(void (*handler)());
			// Round trip times (ms) to Steam's servers: Steam's relay network measures each of Steam's data centers again,
			// then the nearest are reported (ping through the relays, and straight there when Steam could measure it),
			// with each other member of our Steam lobby (Steam's own figure for our connection to them).
			struct PingReport {
				struct Server {
					std::string code;   // the data center's code, such as "ams" or "iad"
					int ping = -1;      // the best route, through the relays if quicker
					int direct = -1;    // straight from here, -1 when not measured
					std::string via;    // the data center the best route goes in by, when not this one
				};
				struct Player {
					std::uint64_t steamId = 0;
					std::string name;
					int ping = -1;      // -1: no connection to them yet
				};
				std::vector<Server> servers;
				std::vector<Player> members;
				bool relayReady = false;
				bool timedOut = false;
			};
			// Starts a measurement; `done` is called on the Steam thread with the answer (within about 15 s). False
			// without Steam multiplayer.
			static bool RequestPing(void (*done)(const PingReport& report));
			// A player's Steam name ("" when Steam does not know it). Any thread, the Steam thread too.
			static std::string NameOf(std::uint64_t steamId);
			// Whether the player is a member of our Steam lobby (and not shut out).
			static bool IsInLobby(std::uint64_t steamId);
			// Called on the Steam thread a few seconds after another player joined our Steam lobby (time for them to be
			// fully in it), or this machine did (with its own id), so what one side missed can be sent again.
			static void AddMemberJoinedHandler(void (*handler)(std::uint64_t member));
			// Data of this player's own, put on it in every Steam lobby it is in (lobby member data: only this player can set
			// it, and every member can read it), kept from now on; "" takes it away. Any thread.
			static void SetMyData(const std::string& key, const std::string& value);
			// A member's data in our Steam lobby ("" when it has none or is not a member); this machine's own as SetMyData
			// set it. Any thread.
			static std::string MemberData(std::uint64_t steamId, const std::string& key);
	};
}
