#include "ComputerAllies.h"
#include "GameAddresses.h"
#include "HookManager.h"
#include "KeeperColors.h"
#include "Logger.h"
#include "Memory.h"
#include <cstdint>
#include <cstring>
#include <string>

namespace KeeperForge2 {
	namespace {
		template<typename T> T Load(const std::uint8_t* at) { T value{}; std::memcpy(&value, at, sizeof(T)); return value; }

		// A player action (0x527130's): + 0 the other player's tag, + 4 the value (an offer: 1 to offer, 0 to take it back),
		// + 0x10 the acting player's tag. Both handlers are thiscall (world, action) ret 4.
		constexpr std::uintptr_t ActionOther = 0x0;
		constexpr std::uintptr_t ActionValue = 0x4;
		constexpr std::uintptr_t ActionPlayer = 0x10;
		using ActionFn = std::int32_t(__fastcall*)(void* world, void* unused, std::uint8_t* action);
		ActionFn originalOffer = nullptr;
		ActionFn accept = nullptr;
		bool logged = false;
		std::int32_t& PlayMode() { return *reinterpret_cast<std::int32_t*>(Game::Resolve(Game::Address::PlayMode)); }
		// A multiplayer game: the play mode says so when other humans play; a game hosted with only computer players is
		// played in the skirmish mode, on this one machine, and KeeperColors knows it came from the multiplayer lobby.
		bool MultiplayerGame() { return PlayMode() == Game::PlayModeMultiplayer || KeeperColors::MultiplayerGame(); }

		// The ally key (and the window's close button) toggle the ally window through 0x425070, cdecl (0, 0, interface),
		// which only opens it in the multiplayer mode. In a multiplayer game played in the skirmish mode, the mode is
		// multiplayer for that call only.
		using AllyWindowFn = void(__cdecl*)(std::int32_t, std::int32_t, void* playerInterface);
		AllyWindowFn originalAllyWindow = nullptr;
		void __cdecl AllyWindowDetour(std::int32_t first, std::int32_t second, void* playerInterface) {
			auto& mode = PlayMode();
			if (mode == Game::PlayModeMultiplayer || !KeeperColors::MultiplayerGame()) {
				originalAllyWindow(first, second, playerInterface);
				return;
			}
			const auto saved = mode;
			mode = Game::PlayModeMultiplayer;
			originalAllyWindow(first, second, playerInterface);
			mode = saved;
		}

		template<typename T> void Store(std::uint8_t* at, T value) { std::memcpy(at, &value, sizeof(T)); }
		// ---- The game's own ally button, beside the objectives button (window 39): its tick shows it only in the
		// multiplayer mode (0x424810). In a game started from the multiplayer lobby it is shown too. Its click already
		// goes through 0x425070 (hooked above).
		using ButtonTickFn = void(__cdecl*)(std::uint8_t* button, void* playerInterface);
		ButtonTickFn originalAllyButtonTick = nullptr;
		void __cdecl AllyButtonTickDetour(std::uint8_t* button, void* playerInterface) {
			if (button == nullptr || PlayMode() == Game::PlayModeMultiplayer) {
				originalAllyButtonTick(button, playerInterface);
				return;
			}
			Store<std::int32_t>(button + Game::Offset::ButtonShown, KeeperColors::MultiplayerGame() ? 1 : 0);
		}

		const std::uint8_t* Player(std::uint16_t tag) {
			if (tag == 0) return nullptr;
			const auto* table = reinterpret_cast<const std::uint8_t* const*>(Game::Resolve(Game::Address::ThingTable));
			return table[tag & Game::TagMask];
		}

		std::int32_t __fastcall OfferDetour(void* world, void* unused, std::uint8_t* action) {
			const std::int32_t result = originalOffer(world, unused, action);
			if (action == nullptr || !MultiplayerGame()) return result;
			if (Load<std::int32_t>(action + ActionValue) == 0) return result;
			const auto* other = Player(Load<std::uint16_t>(action + ActionOther));
			const auto* player = Player(Load<std::uint16_t>(action + ActionPlayer));
			if (other == nullptr || player == nullptr || other == player) return result;
			// Only a human's offer to a computer player (+ 0x10FA: the player has an active computer player). World state,
			// the same on every machine.
			if (Load<std::uint8_t>(other + Game::Offset::PlayerAiActive) == 0 || Load<std::uint8_t>(player + Game::Offset::PlayerAiActive) != 0) return result;
			// The computer player accepts, as if it had offered too: both offers cleared, both allies, the game's messages.
			accept(world, unused, action);
			if (!logged) {
				logged = true;
				Logger::Info("Computer allies: a computer player accepted an alliance (player " + std::to_string(Load<std::uint8_t>(other + Game::Offset::PlayerNumber))
					+ " with player " + std::to_string(Load<std::uint8_t>(player + Game::Offset::PlayerNumber)) + ").");
			}
			return result;
		}
	}

	void ComputerAllies::Install() {
		const auto offer = Game::Resolve(Game::Address::AllianceOfferAction);
		const auto accepted = Game::Resolve(Game::Address::AllianceAcceptAction);
		// mov eax, [esp + 4] / push esi / push edi / mov edi, ecx / xor ecx, ecx
		// push ecx / push ebx / push ebp / push esi / mov esi, [esp + 0x14] / xor eax, eax
		if (!Memory::Matches(offer, { 0x8B, 0x44, 0x24, 0x04, 0x56, 0x57, 0x8B, 0xF9, 0x33, 0xC9 })
			|| !Memory::Matches(accepted, { 0x51, 0x53, 0x55, 0x56, 0x8B, 0x74, 0x24, 0x14, 0x33, 0xC0 })) {
			Logger::Warning("Computer allies: unexpected game code; computer players cannot be allied with.");
			return;
		}
		accept = reinterpret_cast<ActionFn>(accepted);
		if (!HookManager::CreateHook(offer, reinterpret_cast<void*>(&OfferDetour), reinterpret_cast<void**>(&originalOffer)) || !HookManager::EnableHook(offer)) {
			HookManager::RemoveHook(offer);
			Logger::Warning("Computer allies: could not hook the alliance offer; computer players cannot be allied with.");
			return;
		}
		const auto allyWindow = Game::Resolve(Game::Address::AllyWindowToggle);
		// mov eax, [0x75AD4B] / push esi / mov esi, [esp + 0x10]
		if (!Memory::Matches(allyWindow, { 0xA1, 0x4B, 0xAD, 0x75, 0x00, 0x56, 0x8B, 0x74, 0x24, 0x10 })
			|| !HookManager::CreateHook(allyWindow, reinterpret_cast<void*>(&AllyWindowDetour), reinterpret_cast<void**>(&originalAllyWindow))
			|| !HookManager::EnableHook(allyWindow)) {
			HookManager::RemoveHook(allyWindow);
			Logger::Warning("Computer allies: unexpected game code at the ally window; it only opens with other human players.");
		}
		const auto allyButtonTick = Game::Resolve(Game::Address::AllyButtonTick);
		// cmp dword ptr [0x75AD4B], 3 / je +0xC
		if (!Memory::Matches(allyButtonTick, { 0x83, 0x3D, 0x4B, 0xAD, 0x75, 0x00, 0x03, 0x74, 0x0C })
			|| !HookManager::CreateHook(allyButtonTick, reinterpret_cast<void*>(&AllyButtonTickDetour), reinterpret_cast<void**>(&originalAllyButtonTick))
			|| !HookManager::EnableHook(allyButtonTick)) {
			HookManager::RemoveHook(allyButtonTick);
			Logger::Warning("Computer allies: unexpected game code at the ally button; it only shows with other human players (the ally key still opens the window).");
		}
		Logger::Debug("Computer allies: in multiplayer, computer players accept alliances, and the ally button shows (also in a game with no other human).");
	}
}
