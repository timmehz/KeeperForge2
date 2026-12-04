// Winsock first: Windows.h would otherwise bring in the old winsock.h.
#include <winsock2.h>
#include "LanAddress.h"
#include "Config.h"
#include "GameAddresses.h"
#include "Logger.h"
#include "Memory.h"
#include "SteamMultiplayer.h"
#include "StringUtils.h"
#include <Windows.h>
#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Ported from Flame: patches/micro_patches.cpp, multi_interface_fix (its replaceLocalIp and replaceConnectAddress, and
// the flame:myip option). Flame calls them inside its rebuilt network library; here the same is done at the network
// library's (and the game's) Winsock imports. Two changes: only lookups of this machine's own name count (Flame also
// counted a typed host name as local), and the best address is the longest common prefix of the two addresses (Flame
// counted matching bits from the first byte's lowest bit).
namespace KeeperForge2 {
	namespace {
		namespace Net = Game::NetworkLibrary;

		using SendToFn = int(WINAPI*)(SOCKET, const char*, int, int, const sockaddr*, int);
		using HostNameFn = int(WINAPI*)(char*, int);
		using HostByNameFn = hostent*(WINAPI*)(const char*);
		SendToFn realSendTo = nullptr;
		HostNameFn realHostName = nullptr;
		HostByNameFn realHostByName = nullptr;

		// lan_address set to an address: that one is put first wherever this machine's own name is looked up, so the
		// network library binds to it and puts it into the game description. 0: chosen for each player.
		std::uint32_t forcedAddress = 0;

		// This machine's addresses from the last lookup of its own name (network order, as in in_addr).
		std::mutex addressMutex;
		std::vector<std::uint32_t> localAddresses;
		// For the log (under addressMutex): the last address put into a description, and for whom.
		std::uint32_t lastChosen = 0;
		std::uint32_t lastReceiver = 0;

		std::string Text(std::uint32_t address) {
			const auto* bytes = reinterpret_cast<const std::uint8_t*>(&address);
			return std::to_string(bytes[0]) + "." + std::to_string(bytes[1]) + "." + std::to_string(bytes[2]) + "." + std::to_string(bytes[3]);
		}
		// "a.b.c.d" in network order, or nothing.
		std::optional<std::uint32_t> Parse(std::string_view text) {
			std::array<std::uint8_t, 4> bytes{};
			for (std::size_t i = 0; i < bytes.size(); ++i) {
				unsigned value = 0;
				const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
				if (error != std::errc{} || end == text.data() || value > 255) return std::nullopt;
				bytes[i] = static_cast<std::uint8_t>(value);
				text.remove_prefix(static_cast<std::size_t>(end - text.data()));
				if (i + 1 < bytes.size()) {
					if (text.empty() || text.front() != '.') return std::nullopt;
					text.remove_prefix(1);
				}
			}
			if (!text.empty()) return std::nullopt;
			std::uint32_t address = 0;
			std::memcpy(&address, bytes.data(), sizeof(address));
			return address;
		}
		// Leading bits two addresses share (most significant first, as networks are numbered).
		int SharedBits(std::uint32_t a, std::uint32_t b) {
			return std::countl_zero(std::byteswap(a ^ b));
		}
		bool IsLoopback(std::uint32_t address) { return (address & 0xFF) == 127; }

		bool IsThisMachine(const char* name) {
			if (name[0] == '\0') return true;
			std::array<char, 256> own{};
			if (realHostName == nullptr || realHostName(own.data(), static_cast<int>(own.size())) != 0) return false;
			return _stricmp(own.data(), name) == 0;
		}

		// The lookup's answer with lan_address first (Winsock's answer is per thread, so this is too).
		thread_local hostent forcedHost{};
		thread_local std::vector<std::uint32_t> forcedAddresses;
		thread_local std::vector<char*> forcedList;

		hostent* WINAPI HostByNameDetour(const char* name) {
			// Asked first: no other Winsock call between the lookup and reading its answer.
			const bool own = name != nullptr && IsThisMachine(name);
			hostent* result = realHostByName(name);
			if (!own || result == nullptr || result->h_addrtype != AF_INET || result->h_length != 4) return result;
			std::vector<std::uint32_t> found;
			for (char** entry = result->h_addr_list; entry != nullptr && *entry != nullptr; ++entry) {
				std::uint32_t address = 0;
				std::memcpy(&address, *entry, sizeof(address));
				found.push_back(address);
			}
			{
				std::lock_guard lock(addressMutex);
				if (found != localAddresses) {
					std::string list;
					for (const std::uint32_t address : found) list += (list.empty() ? "" : ", ") + Text(address);
					Logger::Info("LAN: this machine's addresses: " + (list.empty() ? std::string("none") : list) + ".");
					if (forcedAddress != 0 && std::ranges::find(found, forcedAddress) == found.end()) {
						Logger::Warning("LAN: lan_address " + Text(forcedAddress) + " is not one of them; LAN games may not start. "
							"Set lan_address to auto or to one of these.");
					}
					localAddresses = found;
				}
			}
			if (forcedAddress == 0) return result;
			forcedAddresses.clear();
			forcedAddresses.push_back(forcedAddress);
			for (const std::uint32_t address : found) {
				if (address != forcedAddress) forcedAddresses.push_back(address);
			}
			forcedList.clear();
			for (std::uint32_t& address : forcedAddresses) forcedList.push_back(reinterpret_cast<char*>(&address));
			forcedList.push_back(nullptr);
			forcedHost = *result;
			forcedHost.h_addr_list = forcedList.data();
			return &forcedHost;
		}

		// The local address that best reaches receiver, or 0 to leave the game's choice.
		std::uint32_t BestAddressFor(std::uint32_t receiver) {
			if (receiver == 0 || receiver == INADDR_BROADCAST || IsLoopback(receiver)) return 0;
			std::lock_guard lock(addressMutex);
			std::uint32_t best = 0;
			int bestBits = 0;
			for (const std::uint32_t address : localAddresses) {
				const int bits = SharedBits(address, receiver);
				if (bits > bestBits) {
					bestBits = bits;
					best = address;
				}
			}
			return best;
		}

		// A game description on its way to a player gets the address on that player's network.
		int WINAPI SendToDetour(SOCKET socket, const char* data, int size, int flags, const sockaddr* to, int toSize) {
			if (data == nullptr || size != static_cast<int>(Net::SessionDescriptionSize)
				|| static_cast<std::uint8_t>(data[0]) != Net::PacketSignature || static_cast<std::uint8_t>(data[1]) != Net::SessionDescriptionKind
				|| to == nullptr || toSize < static_cast<int>(sizeof(sockaddr_in)) || to->sa_family != AF_INET) {
				return realSendTo(socket, data, size, flags, to, toSize);
			}
			const std::uint32_t receiver = reinterpret_cast<const sockaddr_in*>(to)->sin_addr.s_addr;
			std::uint32_t current = 0;
			std::memcpy(&current, data + Net::SessionDescriptionAddress, sizeof(current));
			const std::uint32_t best = BestAddressFor(receiver);
			if (best == 0 || best == current) return realSendTo(socket, data, size, flags, to, toSize);
			{
				std::lock_guard lock(addressMutex);
				if (best != lastChosen || receiver != lastReceiver) {
					lastChosen = best;
					lastReceiver = receiver;
					Logger::Debug("LAN: game description for " + Text(receiver) + " gives " + Text(best) + " instead of " + Text(current) + ".");
				}
			}
			std::array<char, Net::SessionDescriptionSize> copy{};
			std::memcpy(copy.data(), data, copy.size());
			std::memcpy(copy.data() + Net::SessionDescriptionAddress, &best, sizeof(best));
			return realSendTo(socket, copy.data(), size, flags, to, toSize);
		}

		// Patches function's slot in module from either Winsock library's address of it (the game imports wsock32.dll).
		bool Patch(HMODULE module, const char* name, void* replacement, void** original) {
			for (const wchar_t* library : { L"wsock32.dll", L"ws2_32.dll" }) {
				const HMODULE winsock = GetModuleHandleW(library);
				if (winsock == nullptr) continue;
				void* function = reinterpret_cast<void*>(GetProcAddress(winsock, name));
				void* found = nullptr;
				if (Memory::PatchImport(module, function, replacement, &found)) {
					if (*original == nullptr) *original = found;
					return true;
				}
			}
			return false;
		}
	}

	void LanAddress::Install() {
		const std::string setting = StringUtils::ToLower(Config::GetString("lan_address", "auto"));
		if (setting == "off") {
			Logger::Info("LAN: lan_address is off, LAN games use the game's own address choice.");
			return;
		}
		if (SteamMultiplayer::IsActive()) {
			Logger::Debug("LAN: Steam multiplayer is on, so lan_address is not used (TCP/IP games go through Steam).");
			return;
		}
		if (setting != "auto") {
			const auto parsed = Parse(setting);
			if (!parsed || *parsed == 0) {
				Logger::Warning("LAN: lan_address \"" + setting + "\" is not auto, off or an address such as 192.168.1.5; using auto.");
			}
			else forcedAddress = *parsed;
		}
		HMODULE network = GetModuleHandleW(L"WEANETR.dll");
		HMODULE winsock = GetModuleHandleW(L"wsock32.dll");
		if (winsock == nullptr) winsock = GetModuleHandleW(L"ws2_32.dll");
		if (network == nullptr || winsock == nullptr) {
			Logger::Warning("LAN: the game's network library is not loaded, so the LAN address fix is off.");
			return;
		}
		realHostName = reinterpret_cast<HostNameFn>(GetProcAddress(winsock, "gethostname"));
		if (realHostName == nullptr || !Patch(network, "gethostbyname", reinterpret_cast<void*>(&HostByNameDetour), reinterpret_cast<void**>(&realHostByName))) {
			Logger::Warning("LAN: could not reach the network library's address lookup, so the LAN address fix is off.");
			return;
		}
		// The game's own lookup (0x55E0C0) only fills the "IP:" text on the TCP/IP screen.
		Patch(GetModuleHandleW(nullptr), "gethostbyname", reinterpret_cast<void*>(&HostByNameDetour), reinterpret_cast<void**>(&realHostByName));
		if (forcedAddress != 0) {
			Logger::Info("LAN: LAN games use this machine's address " + Text(forcedAddress) + " (lan_address).");
			return;
		}
		if (!Patch(network, "sendto", reinterpret_cast<void*>(&SendToDetour), reinterpret_cast<void**>(&realSendTo))) {
			Logger::Warning("LAN: could not reach the network library's sends, so the LAN address fix is off.");
			return;
		}
		Logger::Debug("LAN: hosted LAN games give each player the address on that player's network.");
	}
}
