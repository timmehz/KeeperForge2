#include "PacketLog.h"
#include "GameAddresses.h"
#include "HookManager.h"
#include "Logger.h"
#include "Memory.h"
#include <Windows.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

// Ported from Flame: patches/protocol_dump.cpp (the message names, the player names for the targets, and where it looks:
// the network object's two sends and its message callback). Flame's decoding of whole lobby and start messages is not
// ported; the first bytes are written instead.
namespace KeeperForge2 {
	namespace {
		using SendFn = std::int32_t(__fastcall*)(void* network, void* unused, const std::uint8_t* data, std::uint32_t size, std::uint32_t target);
		using ReceiveFn = void(__stdcall*)(std::uint32_t slot, const std::uint8_t* message, std::int32_t size, std::int32_t kind, void* network);
		using LocalIndexFn = std::int32_t(__fastcall*)(void* network);
		SendFn originalSendData = nullptr;
		SendFn originalSendGuaranteed = nullptr;
		ReceiveFn originalReceive = nullptr;

		constexpr std::size_t BytesShown = 32;

		const char* MessageName(std::uint8_t id) {
			switch (id) {
				case 0x01: return "ActionArr";
				case 0x02: return "GameAction";
				case 0x0B: return "UploadTrackPing";
				case 0x0C: return "UploadTrackPong";
				case 0x15: return "WorldChecksum";
				case 0x1F: return "LoadLevelStatus";
				case 0x20: return "IAmAlive";
				case 0x65: return "SyncTimingReq";
				case 0x66: return "UpdateTimings";
				case 0x67: return "AllTimings";
				case 0x68: return "PlayerBuf";
				case 0x69: return "SelectedMapName";
				case 0x6B: return "AllPlayersBuf";
				case 0x6F: return "CurrentLobbyStatus";
				case 0xC7: return "GameStartInfo";
				default: return nullptr;
			}
		}
		std::string Slot(std::uint32_t slot) {
			switch (slot & 0xFFFF) {
				case 0xFFFF: return "All";
				case 0xFFFE: return "Host";
				case 0xFFFD: return "Cur";
				case 0xFFFC: return "All2";
				default: return std::to_string(slot);
			}
		}
		// The message callback's kinds (as Flame groups them).
		const char* Group(std::int32_t kind) {
			switch (kind) {
				case 1: case 2: case 3: case 0xA: case 0xC: return "sys";
				case 4: return "data";
				case 5: return "guaranteed";
				case 6: return "chat";
				default: return "other";
			}
		}
		std::string LocalSlot(void* network) {
			if (network == nullptr) return "?";
			return std::to_string(reinterpret_cast<LocalIndexFn>(Game::Resolve(Game::Address::NetworkLocalIndex))(network));
		}
		std::string Describe(const std::uint8_t* data, std::int32_t size) {
			if (data == nullptr || size <= 0) return "empty";
			char text[64];
			const char* name = MessageName(data[0]);
			std::snprintf(text, sizeof(text), "%02X:%s sz=%d", data[0], name != nullptr ? name : "", size);
			std::string line = text;
			line += " |";
			const std::size_t shown = std::min<std::size_t>(static_cast<std::size_t>(size), BytesShown);
			for (std::size_t i = 0; i < shown; ++i) {
				std::snprintf(text, sizeof(text), " %02X", data[i]);
				line += text;
			}
			if (static_cast<std::size_t>(size) > shown) line += " ...";
			return line;
		}
		void LogSend(void* network, const std::uint8_t* data, std::uint32_t size, std::uint32_t target, bool guaranteed) {
			Logger::Trace("Packet: send " + LocalSlot(network) + "->" + Slot(target) + (guaranteed ? " guaranteed " : " ")
				+ Describe(data, static_cast<std::int32_t>(size)));
		}
		std::int32_t __fastcall SendDataDetour(void* network, void* unused, const std::uint8_t* data, std::uint32_t size, std::uint32_t target) {
			LogSend(network, data, size, target, false);
			return originalSendData(network, unused, data, size, target);
		}
		std::int32_t __fastcall SendGuaranteedDetour(void* network, void* unused, const std::uint8_t* data, std::uint32_t size, std::uint32_t target) {
			LogSend(network, data, size, target, true);
			return originalSendGuaranteed(network, unused, data, size, target);
		}
		void __stdcall ReceiveDetour(std::uint32_t slot, const std::uint8_t* message, std::int32_t size, std::int32_t kind, void* network) {
			// Flame leaves out what this machine sent itself.
			const std::string local = LocalSlot(network);
			if (message != nullptr && Slot(slot) != local) {
				Logger::Trace("Packet: recv " + local + "<-" + Slot(slot) + " " + Group(kind) + " " + Describe(message, size));
			}
			originalReceive(slot, message, size, kind, network);
		}

		bool Hook(std::uintptr_t address, const std::vector<std::uint8_t>& expected, void* detour, void** original) {
			const auto target = Game::Resolve(address);
			if (!Memory::Matches(target, expected)) return false;
			if (HookManager::CreateHook(target, detour, original) && HookManager::EnableHook(target)) return true;
			HookManager::RemoveHook(target);
			return false;
		}
	}

	void PacketLog::Install() {
		if (Logger::GetMinimumLevel() != LogLevel::Trace) return;
		// "mov edx, [esp + 4]; sub esp, 0x84" (both sends); "mov eax, [esp + 0x14]; mov edx, [esp + 0x10]" (the callback).
		const std::vector<std::uint8_t> send = { 0x8B, 0x54, 0x24, 0x04, 0x81, 0xEC, 0x84, 0x00, 0x00, 0x00 };
		const bool hooked = Hook(Game::Address::NetworkSendData, send, reinterpret_cast<void*>(&SendDataDetour), reinterpret_cast<void**>(&originalSendData))
			&& Hook(Game::Address::NetworkSendGuaranteed, send, reinterpret_cast<void*>(&SendGuaranteedDetour), reinterpret_cast<void**>(&originalSendGuaranteed))
			&& Hook(Game::Address::NetworkMessageCallback, { 0x8B, 0x44, 0x24, 0x14, 0x8B, 0x54, 0x24, 0x10 }, reinterpret_cast<void*>(&ReceiveDetour),
				reinterpret_cast<void**>(&originalReceive));
		if (!hooked) {
			Logger::Warning("Packet log: unexpected game code, network messages are not logged.");
			return;
		}
		Logger::Trace("Packet log: every network message is written here (log_level trace).");
	}
}
