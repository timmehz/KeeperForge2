#pragma once
#include "ModApi.h"
#include <cstdint>
#include <string>
#include <vector>
namespace KeeperForge2 {
	// The runtime's side of ModApi.h: one IModApi for each mod, its hooks and its event callbacks.
	class ModApiHost {
		public:
			// Registers for level starts (SessionOptions). Before CoopCampaign::Install, whose callback must be the last.
			static void Install();
			// The api handed to a mod; kept until Release.
			static IModApi& Create(const std::string& modName);
			// After the mod's Shutdown, before its DLL is unloaded: takes back its hooks and forgets its callbacks.
			static void Release(IModApi& api);
			// Before each game turn of a level being played (CoopCampaign's world tick hook).
			static void BeforeGameTurn();
			// Whether every mod lets a player get its result (IModEvents::OnPlayerResult); CustomCampaign's hook of the game's
			// result setter asks it first.
			static bool AllowPlayerResult(const std::uint8_t* player, std::int32_t result);
			// The level's players that have no result yet (empty without a level).
			static std::vector<std::uint8_t*> PlayersWithoutResult();
	};
}
