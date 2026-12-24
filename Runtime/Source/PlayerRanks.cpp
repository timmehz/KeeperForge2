#include "PlayerRanks.h"
#include <algorithm>
#include <vector>

namespace KeeperForge2 {
	namespace {
		using Rank = PlayerRanks::Rank;
		// KeeperForge2's creator.
		constexpr std::uint64_t CreatorSteamId = 76561198215298520ull;
		// The creator's friends (drawn in gold). Add one per line, such as
		// 76561198000000000ull,
		const std::vector<std::uint64_t> FriendSteamIds = { 76561199201879978ull };
	}

	PlayerRanks::Rank PlayerRanks::RankOf(std::uint64_t steamId) {
		if (steamId == 0) return Rank::None;
		if (steamId == CreatorSteamId) return Rank::Creator;
		if (std::ranges::find(FriendSteamIds, steamId) != FriendSteamIds.end()) return Rank::Friend;
		return Rank::None;
	}
	bool PlayerRanks::IsCreator(std::uint64_t steamId) { return steamId != 0 && steamId == CreatorSteamId; }
	const char* PlayerRanks::Name(Rank rank) {
		switch (rank) {
			case Rank::Friend: return "Friend";
			case Rank::Creator: return "Creator";
			default: return "None";
		}
	}

}
