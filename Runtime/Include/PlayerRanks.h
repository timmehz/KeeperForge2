#pragma once
#include <cstdint>
#include <string>
namespace KeeperForge2 {
	// Who a player is to KeeperForge2, by Steam account (64-bit id): None, Friend, Creator, from the built-in lists in
	// PlayerRanks.cpp. Ranks only choose name colors (CreatorName); they give no rights. A rank only means something for
	// an account Steam vouches for (a member of the Steam lobby, see SteamMultiplayer): a game name alone proves nothing.
	// [user, 2026-12-18] Only the creator and the creator's friends: there are no admins or moderation.
	class PlayerRanks {
		public:
			enum class Rank : std::uint8_t { None = 0, Friend = 1, Creator = 3 };
			// A player's rank from the built-in lists; an account in more than one gets the highest.
			static Rank RankOf(std::uint64_t steamId);
			// Whether this is the Creator's own account.
			static bool IsCreator(std::uint64_t steamId);
			static const char* Name(Rank rank);
	};
}
