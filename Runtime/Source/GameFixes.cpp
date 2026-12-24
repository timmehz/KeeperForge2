#include "GameFixes.h"
#include "ComputerKeepers.h"
#include "Config.h"
#include "GameAddresses.h"
#include "HookManager.h"
#include "LevelEditor.h"
#include "Logger.h"
#include "Memory.h"
#include "RoomRegistry.h"
#include "SessionOptions.h"
#include <algorithm>
#include <format>
#include <charconv>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <string>
#include <unordered_map>
#include <vector>
#include <Windows.h>

namespace KeeperForge2 {
	namespace {
		bool exitListGrown = false;
		// The window close fix (GameFixes::OnWindowClose) once the interface's push was found as expected.
		bool closeFixReady = false;
		constexpr std::size_t ActionBytes = 0x12;

		bool Hook(std::uintptr_t target, const std::vector<std::uint8_t>& expected, void* detour, void** original) {
			if (!Memory::Matches(target, expected)) return false;
			if (!HookManager::CreateHook(target, detour, original) || !HookManager::EnableHook(target)) {
				HookManager::RemoveHook(target);
				return false;
			}
			return true;
		}
		void Report(const char* fix, bool installed) {
			if (!installed) Logger::Warning(std::string("Game fixes: ") + fix + ": unexpected game code, not fixed.");
		}

		// ---- For the log (debug): the fixes still to be tested in game each say once when they first act, so a test run's
		// log shows them working. Nothing they do changes. The assembly stubs call GameFixActed with one of these.
		enum FixAct : int { ActBackstab, ActLeavingNoRoom, ActHeroWorker, ActTrainingCap, ActLeavingRoom, ActCount };
		bool actLogged[ActCount] = {};
		const char* const actText[ActCount] = {
			"a melee hit's bonus damage was worked out from the target's facing (backstab)",
			"a creature leaving the dungeon with no room underfoot walked on (it crashed before)",
			"a worker whose owner has no task list was sent off as a neutral one is (hero Imps and Dwarfs crashed)",
			"a computer player kept a creature at or above the training cap out of the Training Room",
			"a creature leaving the dungeon passed the checked room lookup with a room under it (its Portal) and left",
		};
		extern "C" void __cdecl GameFixActed(int act) {
			if (act < 0 || act >= ActCount || actLogged[act]) return;
			actLogged[act] = true;
			Logger::Debug(std::string("Game fixes: ") + actText[act] + " (first time).");
		}
		void LogOnce(bool& logged, const std::string& text) {
			if (logged) return;
			logged = true;
			Logger::Debug("Game fixes: " + text + " (first time).");
		}

		// ---- Spare bytes after every block of the game's allocator (0x5B75F0, the C runtime's malloc). The pixel
		// converter (0x5FC460) reads each pixel as 4 bytes, so for a 3-byte-per-pixel picture the last pixel of a row
		// reads one byte past the end of the PNG reader's row buffer (width * 3 bytes from here). When that block
		// ended at the last byte of a memory page, the game crashed (reading at 0x5FCB80) while loading art.
		using GameAllocFn = void*(__cdecl*)(std::uint32_t size);
		GameAllocFn originalGameAlloc = nullptr;
		constexpr std::uint32_t GameAllocSlack = 16;
		void* __cdecl GameAllocDetour(std::uint32_t size) {
			// The game's own: nothing for size 0.
			if (size == 0) return nullptr;
			return originalGameAlloc(size <= 0xFFFFFFFFu - GameAllocSlack ? size + GameAllocSlack : size);
		}

		// ---- Workshop: the item being made is judged by its own build time, not item 0's (an item queued after a
		// quicker one was done too early, after a slower one too late, and the percent shown was off).
		using ManufactureFn = std::int32_t(__fastcall*)(const std::uint8_t* list, void* unused, std::uint32_t work);
		ManufactureFn originalManufactureDone = nullptr;
		ManufactureFn originalManufacturePercent = nullptr;
		constexpr std::uintptr_t ManufactureCount = 0x803;
		constexpr std::uintptr_t ManufactureCurrent = 0x801;
		constexpr std::uintptr_t ManufactureItemSize = 0x10;
		std::uint16_t CurrentBuildTime(const std::uint8_t* list) {
			return *reinterpret_cast<const std::uint16_t*>(list + list[ManufactureCurrent] * ManufactureItemSize);
		}
		std::int32_t __fastcall ManufactureDoneDetour(const std::uint8_t* list, void*, std::uint32_t work) {
			if (list[ManufactureCount] == 0) return 0;
			return static_cast<std::uint16_t>(work) >= CurrentBuildTime(list) ? 1 : 0;
		}
		std::int32_t __fastcall ManufacturePercentDetour(const std::uint8_t* list, void*, std::uint32_t work) {
			if (list[ManufactureCount] == 0) return 0;
			const std::uint16_t buildTime = CurrentBuildTime(list);
			// As the game: 100 * work / build time (a build time of 0 would have crashed it too).
			if (buildTime == 0) return 0;
			return static_cast<std::int32_t>(static_cast<std::uint16_t>(work)) * 100 / buildTime;
		}

		// ---- Screen capture tools: every DirectInput device starts out wanting exclusive and foreground (5, 0x5DCB40), and only a
		// full screen mode change asks for shared keyboard (6, 0x5BC280). An exclusive keyboard keeps keys from other programs
		// while the game is in front, so Print Screen and the hot keys of Lightshot and the like did nothing until it lost focus.
		// The keyboard is now always shared; the game reads it the same way (it already runs so after a mode change).
		using DeviceApplyFn = std::int32_t*(__fastcall*)(std::uint8_t* part, void* unused, std::int32_t* result);
		DeviceApplyFn originalDeviceApply = nullptr;
		constexpr std::uint32_t InputExclusive = 1;
		constexpr std::uint32_t InputShared = 2;
		std::int32_t* __fastcall DeviceApplyDetour(std::uint8_t* part, void* unused, std::int32_t* result) {
			const auto* keyboard = Memory::Read<std::uint8_t*>(Game::Resolve(Game::Address::InputSystem) + Game::Offset::InputKeyboardDevice);
			if (keyboard != nullptr && part == keyboard + Game::Offset::InputDevicePart) {
				auto& flags = *reinterpret_cast<std::uint32_t*>(part + Game::Offset::InputDeviceFlags);
				if ((flags & InputExclusive) != 0) flags = (flags & ~InputExclusive) | InputShared;
			}
			return originalDeviceApply(part, unused, result);
		}

		// ---- Text input (chat box): the game subclasses its window with SetWindowLongA and then calls the previous
		// window procedure directly. When something else subclassed the window first (Steam, a driver), Windows gives
		// back a handle (0xFFFFxxxx) that only CallWindowProcA understands, and the direct call crashed. Both calls go
		// through CallWindowProcA now, with the same arguments; the game's code continues after the call.
		std::uintptr_t oldProcResume1 = 0;
		std::uintptr_t oldProcResume2 = 0;
		const void* callWindowProc = reinterpret_cast<const void*>(&CallWindowProcA);
		// At 0x43032C: lParam 0 is pushed, EAX is the previous procedure, EBP the window; the message is 0x410 and
		// wParam the low word of [esp + 0x3C].
		__declspec(naked) void OldProcCallStub1() {
			__asm {
				mov ecx, dword ptr [esp + 0x3C]
				and ecx, 0xFFFF
				push ecx
				push 0x410
				push ebp
				push eax
				call dword ptr [callWindowProc]
				jmp dword ptr [oldProcResume1]
			}
		}
		// At 0x4305DD: lParam is pushed, ESI is the previous procedure, EDI the message, EBP the window and wParam is
		// [esp + 0x44].
		__declspec(naked) void OldProcCallStub2() {
			__asm {
				mov ecx, dword ptr [esp + 0x44]
				push ecx
				push edi
				push ebp
				push esi
				call dword ptr [callWindowProc]
				jmp dword ptr [oldProcResume2]
			}
		}

		// ---- Computer player threat: the threat it answers is worked out as 32 bit but kept in a 16 bit slot, so a large
		// army wrapped round to a small or negative number and was answered with a creature or two, or none. Each store
		// now keeps the value within the slot's range (-32768..32767). Registers and flags are kept as they were.
		std::uintptr_t threatResumeA = 0;
		std::uintptr_t threatResumeB = 0;
		std::uintptr_t threatResumeC = 0;
		std::uintptr_t threatResumeD = 0;
		std::uintptr_t threatResumeE = 0;
		__declspec(naked) void ThreatStoreStubA() {
			__asm {
				pushfd
				push edx
				cmp edx, 0x7FFF
				jle a_low
				mov edx, 0x7FFF
			a_low:
				cmp edx, -0x8000
				jge a_store
				mov edx, -0x8000
			a_store:
				mov word ptr [esi + ebp * 8 + 0x5A], dx
				pop edx
				popfd
				jmp dword ptr [threatResumeA]
			}
		}
		__declspec(naked) void ThreatStoreStubB() {
			__asm {
				pushfd
				push eax
				cmp eax, 0x7FFF
				jle b_low
				mov eax, 0x7FFF
			b_low:
				cmp eax, -0x8000
				jge b_store
				mov eax, -0x8000
			b_store:
				mov word ptr [esi + ebp * 8 + 0x5A], ax
				pop eax
				popfd
				jmp dword ptr [threatResumeB]
			}
		}
		__declspec(naked) void ThreatStoreStubC() {
			__asm {
				pushfd
				push edx
				cmp edx, 0x7FFF
				jle c_low
				mov edx, 0x7FFF
			c_low:
				cmp edx, -0x8000
				jge c_store
				mov edx, -0x8000
			c_store:
				mov word ptr [esi + ebx * 8 + 0x5A], dx
				pop edx
				popfd
				jmp dword ptr [threatResumeC]
			}
		}
		__declspec(naked) void ThreatStoreStubD() {
			__asm {
				pushfd
				push eax
				cmp eax, 0x7FFF
				jle d_low
				mov eax, 0x7FFF
			d_low:
				cmp eax, -0x8000
				jge d_store
				mov eax, -0x8000
			d_store:
				mov word ptr [esi + ebx * 8 + 0x5A], ax
				pop eax
				popfd
				jmp dword ptr [threatResumeD]
			}
		}
		__declspec(naked) void ThreatStoreStubE() {
			__asm {
				pushfd
				push eax
				cmp eax, 0x7FFF
				jle e_low
				mov eax, 0x7FFF
			e_low:
				cmp eax, -0x8000
				jge e_store
				mov eax, -0x8000
			e_store:
				mov word ptr [ebp + edi * 8 + 0x5A], ax
				pop eax
				popfd
				jmp dword ptr [threatResumeE]
			}
		}
		struct ThreatStore {
			std::uintptr_t address;
			std::vector<std::uint8_t> bytes;
			const void* stub;
			std::uintptr_t* resume;
		};
		bool InstallThreatClamp() {
			const ThreatStore stores[] = {
				{ Game::Address::ThreatStoreA, { 0x66, 0x89, 0x54, 0xEE, 0x5A }, reinterpret_cast<const void*>(&ThreatStoreStubA), &threatResumeA },
				{ Game::Address::ThreatStoreB, { 0x66, 0x89, 0x44, 0xEE, 0x5A }, reinterpret_cast<const void*>(&ThreatStoreStubB), &threatResumeB },
				{ Game::Address::ThreatStoreC, { 0x66, 0x89, 0x54, 0xDE, 0x5A }, reinterpret_cast<const void*>(&ThreatStoreStubC), &threatResumeC },
				{ Game::Address::ThreatStoreD, { 0x66, 0x89, 0x44, 0xDE, 0x5A }, reinterpret_cast<const void*>(&ThreatStoreStubD), &threatResumeD },
				{ Game::Address::ThreatStoreE, { 0x66, 0x89, 0x44, 0xFD, 0x5A }, reinterpret_cast<const void*>(&ThreatStoreStubE), &threatResumeE },
			};
			// All or none: check every place before changing any.
			for (const auto& store : stores) {
				if (!Memory::Matches(Game::Resolve(store.address), store.bytes)) return false;
			}
			for (const auto& store : stores) {
				const auto address = Game::Resolve(store.address);
				*store.resume = address + store.bytes.size();
				if (!Memory::WriteJump(address, store.stub, store.bytes.size())) return false;
			}
			return true;
		}

		// ---- Backstab (and the North/South advantage): a melee hit gets up to +51% damage by the angle between target and
		// attacker, but the game used the compass angle alone, so an attacker on the +y side always got the most and one on
		// the -y side none, whichever way the target faced. The angle is now taken from the target's facing (+0xF4, turned
		// with the same angle function by 0x4B2C10): 0 when the target faces the attacker, the bonus only from behind.
		std::uintptr_t backstabResume = 0;
		// Ported from Flame: disable_bonus_damage (as the session option melee-bonus-damage: off).
		std::uintptr_t meleeBonusJump = 0;
		bool meleeBonusUsable = false;
		bool meleeBonusOff = false;
		void ApplyMeleeBonus() {
			const bool off = SessionOptions::Get(SessionOption::NoMeleeBonusDamage);
			if (!meleeBonusUsable || off == meleeBonusOff) return;
			Memory::Patch(meleeBonusJump, { static_cast<std::uint8_t>(off ? 0xEB : 0x7E) });
			meleeBonusOff = off;
			Logger::Debug(off ? "Game fixes: melee hits get no bonus damage (melee-bonus-damage off)." : "Game fixes: melee bonus damage is on again.");
		}
		__declspec(naked) void BackstabAngleStub() {
			__asm {
				pushfd
				pushad
				push ActBackstab
				call GameFixActed
				add esp, 4
				popad
				popfd
				add esp, 8
				// The target's facing (creature + 0xF4).
				sub ax, word ptr [esi + 0xF4]
				// The game folds an angle above 0x3FF as 0x7FE less it, so 0x7FF, one step from facing the attacker, came out
				// as 0xFFFF and got the most bonus. It is the mirror of 1. (Found looking into Quuz's fix of another edge in Flame.)
				and eax, 0x7FF
				cmp eax, 0x7FF
				jne done
				mov eax, 1
			done:
				jmp dword ptr [backstabResume]
			}
		}

		// ---- A creature that is not a worker with a spell that has no shot (the Imp's Teleport given to another creature) crashed
		// when it chose its spell: the shot's data was read with no check. Such a spell is now passed over there, as a spell of
		// another shot process is.
		std::uintptr_t spellShotResume = 0;
		std::uintptr_t spellNext = 0;
		__declspec(naked) void CreatureSpellShotStub() {
			__asm {
				test eax, eax
				jz next
				cmp byte ptr [eax + 0x6A], 4
				jne next
				jmp dword ptr [spellShotResume]
			next:
				jmp dword ptr [spellNext]
			}
		}

		// ---- Leaving the dungeon with no room underfoot: a creature leaving with its "must leave" flag (creature + 0x3E6 bit
		// 0x4000) looked up the room under it and read the room with no check, so one standing anywhere but on a room crashed
		// (Flame issue "CState_leavingDungeon_195_45A000+59"). With no room it now carries on walking, as it does when it is not
		// at the Portal yet.
		std::uintptr_t tileRoomThing = 0;
		std::uintptr_t leavingRoomResume = 0;
		std::uintptr_t leavingNotThere = 0;
		__declspec(naked) void LeavingRoomStub() {
			__asm {
				mov ecx, edi
				call dword ptr [tileRoomThing]
				test eax, eax
				jz noRoom
				pushfd
				pushad
				push ActLeavingRoom
				call GameFixActed
				add esp, 4
				popad
				popfd
				jmp dword ptr [leavingRoomResume]
			noRoom:
				pushfd
				pushad
				push ActLeavingNoRoom
				call GameFixActed
				add esp, 4
				popad
				popfd
				jmp dword ptr [leavingNotThere]
			}
		}

		// ---- A worker whose owner has no task list: the Good player has none, and a worker's idle state only sent the neutral
		// player's workers away from the work search, which reads the owner's list with no check. A hero worker in that state
		// crashed (Flame issue "MyTaskStack_508200+10", in multiplayer). Any worker whose owner has no list now does what a
		// neutral one does. Owners with a list (every keeper, and a Good player you play as) are unchanged.
		std::uintptr_t impIdleOwnerResume = 0;
		std::uintptr_t impIdleNoWork = 0;
		__declspec(naked) void ImpIdleOwnerStub() {
			__asm {
				mov eax, dword ptr [esi + 8]
				mov edx, dword ptr [eax + 0x2A]
				test edx, edx
				jz noList
				cmp dword ptr [edx + 0x1105], 0
				jz noList
				mov cx, word ptr [eax + 0x28]
				jmp dword ptr [impIdleOwnerResume]
			noList:
				pushfd
				pushad
				push ActHeroWorker
				call GameFixActed
				add esp, 4
				popad
				popfd
				jmp dword ptr [impIdleNoWork]
			}
		}

		// ---- Guards where a broken thing crashed and the cause is not known (Flame issues "CCreature_4D0E60+42",
		// "CRoom_sub_4E7CD0+C", "CEffectElement_sub_446C70+2F5"): the game now passes over it and says so once in the log, so a
		// report shows what was wrong instead of a crash.
		using PathRulesFn = std::int32_t(__stdcall*)(std::uintptr_t creature, void* place, std::uint32_t flags);
		PathRulesFn originalPathRules = nullptr;
		bool ownerlessLogged = false;
		std::int32_t __stdcall PathRulesDetour(std::uintptr_t creature, void* place, std::uint32_t flags) {
			if (creature != 0 && Memory::Read<std::uintptr_t>(creature + Game::Offset::CreaturePlayer) != 0) return originalPathRules(creature, place, flags);
			if (!ownerlessLogged) {
				ownerlessLogged = true;
				Logger::Warning("Game fixes: a path search was asked for a creature with no owner; it was turned down.");
			}
			return 0;
		}
		using RoomTurnFn = std::int32_t(__fastcall*)(std::uintptr_t room);
		RoomTurnFn originalRoomTurn = nullptr;
		bool typelessLogged = false;
		std::int32_t __fastcall RoomTurnDetour(std::uintptr_t room) {
			if (Memory::Read<std::uintptr_t>(room + Game::Offset::RoomData) != 0) return originalRoomTurn(room);
			if (!typelessLogged) {
				typelessLogged = true;
				Logger::Warning("Game fixes: a room with no type data skipped its turn (room type "
					+ std::to_string(Memory::Read<std::uint8_t>(room + 0x18)) + ").");
			}
			return 0;
		}
		// An engine thing (an effect, an object's or a creature's model) placed off the map: its tile list lookup gave null and
		// the move wrote through it. The place is now kept inside the map's last tiles.
		using EngineMoveFn = std::uintptr_t(__fastcall*)(std::uintptr_t thing, void* unused, const std::int32_t* position);
		EngineMoveFn originalEngineMove = nullptr;
		bool offMapLogged = false;
		std::uintptr_t __fastcall EngineMoveDetour(std::uintptr_t thing, void* unused, const std::int32_t* position) {
			const auto engine = Memory::Read<std::uintptr_t>(Game::Resolve(Game::Address::EngineWorld));
			if (position == nullptr || engine == 0) return originalEngineMove(thing, unused, position);
			const auto lists = engine + Game::Offset::EngineTileLists;
			const auto width = Memory::Read<std::uint32_t>(lists + Game::Offset::EngineTileListsWidth);
			const auto height = Memory::Read<std::uint32_t>(lists + Game::Offset::EngineTileListsHeight);
			const auto x = static_cast<std::uint32_t>(position[0] >> 12);
			const auto y = static_cast<std::uint32_t>(position[1] >> 12);
			if (x < width && y < height) return originalEngineMove(thing, unused, position);
			if (!offMapLogged) {
				offMapLogged = true;
				Logger::Warning("Game fixes: an engine thing was placed off the map (tile " + std::to_string(static_cast<std::int32_t>(x)) + ", "
					+ std::to_string(static_cast<std::int32_t>(y)) + ", map " + std::to_string(width) + " x " + std::to_string(height)
					+ "); it was kept on the map's edge.");
			}
			if (width == 0 || height == 0) return 0;
			const auto clamp = [](std::int32_t value, std::uint32_t tiles) {
				return std::clamp<std::int32_t>(value, 0, static_cast<std::int32_t>(tiles) * 4096 - 1);
			};
			const std::int32_t inside[3] = { clamp(position[0], width), clamp(position[1], height), position[2] };
			return originalEngineMove(thing, unused, inside);
		}

		// ---- Always seen terrain (Flame issue "Editor - Always Revealed flag doesn't work in 1.7"): the game marks tiles of a
		// terrain with this flag seen only in skirmish and multiplayer games with fog of war, so in campaign levels (custom ones
		// too) and My Pet Dungeon the flag did nothing. After every world setup such tiles are now marked seen, as the game does
		// for skirmish (the map's border rows stay as the game leaves them). Only what this machine shows changes.
		using TerrainDataFn = const std::uint8_t*(__fastcall*)(std::uintptr_t world, void* unused, std::uint32_t terrain);
		void MarkAlwaysSeen(void* worldPointer) {
			const auto world = reinterpret_cast<std::uintptr_t>(worldPointer);
			if (world == 0) return;
			const auto map = world + Game::Offset::WorldMap;
			const auto width = Memory::Read<std::uint32_t>(map + Game::Offset::MapWidth);
			const auto height = Memory::Read<std::uint32_t>(map + Game::Offset::MapHeight);
			const auto tiles = Memory::Read<std::uintptr_t>(map + Game::Offset::MapTileArray);
			if (tiles == 0 || width < 3 || height < 3) return;
			const auto terrainData = reinterpret_cast<TerrainDataFn>(Memory::Read<std::uintptr_t>(Memory::Read<std::uintptr_t>(world) + Game::Offset::WorldTerrainData));
			std::int16_t alwaysSeen[256];
			std::fill(std::begin(alwaysSeen), std::end(alwaysSeen), static_cast<std::int16_t>(-1));
			std::size_t marked = 0;
			for (std::uint32_t y = 1; y + 1 < height; ++y) {
				for (std::uint32_t x = 1; x + 1 < width; ++x) {
					const auto tile = tiles + (static_cast<std::uintptr_t>(y) * width + x) * 16;
					const auto terrain = Memory::Read<std::uint8_t>(tile + Game::Offset::TileTerrain);
					if (alwaysSeen[terrain] < 0) {
						const auto* data = terrainData(world, nullptr, terrain);
						alwaysSeen[terrain] = data != nullptr && (Memory::Read<std::uint32_t>(reinterpret_cast<std::uintptr_t>(data) + Game::Offset::TerrainFlags)
							& Game::TerrainAlwaysSeenFlag) != 0 ? 1 : 0;
					}
					if (alwaysSeen[terrain] == 0) continue;
					auto* seen = reinterpret_cast<std::uint8_t*>(tile + Game::Offset::TileSeen);
					if ((*seen & Game::Offset::TileSeenBit) != 0) continue;
					*seen = static_cast<std::uint8_t>(*seen | Game::Offset::TileSeenBit);
					++marked;
				}
			}
			if (marked != 0) Logger::Debug("Game fixes: " + std::to_string(marked) + " tiles of always seen terrain marked seen.");
		}

		// ---- Wooden Bridge burning: every change to a room attaches each of its tiles again, and attaching set the tile's
		// burn level to 0, so selling or losing one tile of a burning bridge put out all the rest. Attaching now leaves a
		// bridge tile's burn level alone; a bridge tile being built gets its burn level set to 0 instead (below).
		std::uintptr_t thingTable = 0;
		std::uintptr_t burnReset = 0;
		std::uintptr_t burnResume = 0;
		__declspec(naked) void AttachBurnStub() {
			__asm {
				// The room's tag is the third argument (as the game reads it just after).
				mov eax, dword ptr [esp + 0x1C]
				and eax, 0xFFFF
				mov ecx, dword ptr [thingTable]
				mov eax, dword ptr [ecx + eax * 4]
				test eax, eax
				jz reset
				// Room type (+ 0x18) 8: Wooden Bridge.
				cmp byte ptr [eax + 0x18], 8
				je done
			reset:
				push 0
				mov ecx, esi
				call dword ptr [burnReset]
			done:
				jmp dword ptr [burnResume]
			}
		}
		using TileBurnFn = void(__fastcall*)(std::uint8_t* tile, void* unused, std::uint32_t level);
		using MapTileAtFn = std::uint8_t*(__fastcall*)(void* world, void* unused, std::int32_t x, std::int32_t y);

		// ---- Room limit: a player may have 96 rooms. Selling a tile splits its room and attaches the other tiles again,
		// allowed only as many new rooms as the player has left; a tile that then fit nowhere was left with no room, which
		// crashed the game later. One tile's removal leaves at most 4 pieces, so the sale is now always allowed 3 more
		// (the room itself counts as one). A player who has gone over 96 that way could then build without limit (the
		// game's "96 - count" wraps), so building is given 0 rooms left instead.
		using AddTileFn = std::int32_t(__fastcall*)(std::uint8_t* rooms, void* unused, std::int32_t x, std::int32_t y, std::uint32_t type,
			std::uint32_t player, std::uint32_t roomsLeft, std::int8_t* made, std::uint32_t orientation);
		using RemoveTileFn = std::int32_t(__fastcall*)(std::uint8_t* rooms, void* unused, std::int32_t x, std::int32_t y, std::uint32_t roomsLeft, std::int8_t* made);
		AddTileFn originalAddTile = nullptr;
		RemoveTileFn originalRemoveTile = nullptr;
		constexpr std::int8_t SaleRoomsLeft = 3;
		bool roomLimitLogged = false;

		// ---- room_limit (ported from Flame: override_max_room_count): rooms a player may have, 96 to 252 (the player's
		// count is a byte, and a sale may go 3 past the limit). Everyone in a game uses the host's: it travels in byte 4 of
		// the lobby's creature list row 5 (hero rows use bytes 2 and 3 there, ModCheck rows 1 to 4, co-op rows 0 to 2).
		constexpr std::uint32_t GameRoomLimit = 96;
		constexpr std::uint32_t MaxRoomLimit = 252;
		constexpr std::uint32_t DefaultRoomLimit = 100;
		constexpr std::uint32_t RoomsPerLimit = 7;
		constexpr std::uint32_t RoomSize = 0xA9;
		constexpr std::uint32_t RoomLimitRow = 5;
		constexpr std::size_t RoomLimitByte = Game::CreatureListFreeByte + 2;
		std::uint32_t localRoomLimit = GameRoomLimit;
		std::uint32_t sessionRoomLimit = 0;
		// The limit the world's room array was made for.
		std::uint32_t roomLimit = GameRoomLimit;
		std::uint8_t* RoomLimitCell(const std::uint8_t* frontEnd) {
			if (Memory::Read<std::uint32_t>(reinterpret_cast<std::uintptr_t>(frontEnd) + Game::Offset::LobbyCreatureCount) <= RoomLimitRow) return nullptr;
			auto* rows = *reinterpret_cast<std::uint8_t* const*>(frontEnd + Game::Offset::LobbyCreatureList);
			return rows != nullptr ? rows + RoomLimitRow * Game::CreatureListEntrySize + RoomLimitByte : nullptr;
		}
		void WriteRoomLimit(std::uint8_t* frontEnd) {
			if (auto* cell = RoomLimitCell(frontEnd)) *cell = static_cast<std::uint8_t>(localRoomLimit);
		}
		void ReadRoomLimit(const std::uint8_t* frontEnd) {
			const auto* cell = RoomLimitCell(frontEnd);
			// 0: a host without room_limit (an older KeeperForge2), which plays with the game's 96.
			sessionRoomLimit = cell != nullptr && *cell >= GameRoomLimit && *cell <= MaxRoomLimit ? *cell : GameRoomLimit;
		}
		std::uint32_t WantedRoomLimit() { return SessionOptions::UsesSessionValues() ? (sessionRoomLimit != 0 ? sessionRoomLimit : GameRoomLimit) : localRoomLimit; }
		using RoomsCreateFn = std::int32_t(__fastcall*)(std::uint8_t* rooms, void* unused, void* world);
		RoomsCreateFn originalRoomsCreate = nullptr;
		void PatchRoomArray(std::uint32_t limit) {
			const std::uint32_t count = limit * RoomsPerLimit;
			Memory::Write<std::uint32_t>(Game::Resolve(Game::Address::RoomsAllocSize), count * RoomSize + 4);
			Memory::Write<std::uint32_t>(Game::Resolve(Game::Address::RoomsConstructCount), count);
			Memory::Write<std::uint32_t>(Game::Resolve(Game::Address::RoomsStoredCount), count);
			Memory::Write<std::uint32_t>(Game::Resolve(Game::Address::RoomsSetupEnd), count * RoomSize);
			Memory::Write<std::uint32_t>(Game::Resolve(Game::Address::RoomsResetEnd), count * RoomSize);
			Memory::Write<std::uint32_t>(Game::Resolve(Game::Address::RoomsMakeLimit), count);
		}
		// Each new world's room array is made for the limit this game uses.
		std::int32_t __fastcall RoomsCreateDetour(std::uint8_t* rooms, void* unused, void* world) {
			const std::uint32_t wanted = WantedRoomLimit();
			if (wanted != roomLimit) {
				PatchRoomArray(wanted);
				Logger::Info("Game fixes: room limit " + std::to_string(wanted) + " rooms a player (" + std::to_string(wanted * RoomsPerLimit) + " in the world).");
				roomLimit = wanted;
			}
			return originalRoomsCreate(rooms, unused, world);
		}
		// The game passes its own "96 - count" as a byte; the player's count comes back from it (0 to 255).
		std::uint32_t RoomCount(std::uint32_t roomsLeft) { return (GameRoomLimit - (roomsLeft & 0xFFu)) & 0xFFu; }
		void InstallRoomLimitOption(bool callsHooked) {
			const std::string setting = Config::GetString("room_limit", "100");
			std::uint32_t value = 0;
			const auto [end, error] = std::from_chars(setting.data(), setting.data() + setting.size(), value);
			if (error != std::errc{} || end != setting.data() + setting.size() || value < GameRoomLimit || value > MaxRoomLimit) {
				Logger::Warning("Game fixes: room_limit \"" + setting + "\" is not a number from 96 to 252; using 100.");
				value = DefaultRoomLimit;
			}
			localRoomLimit = value;
			auto immediate = [](std::uintptr_t address, std::uint32_t expected) { return Memory::Read<std::uint32_t>(Game::Resolve(address)) == expected; };
			const std::uint32_t count = GameRoomLimit * RoomsPerLimit;
			const bool codeMatches = immediate(Game::Address::RoomsAllocSize, count * RoomSize + 4) && immediate(Game::Address::RoomsConstructCount, count)
				&& immediate(Game::Address::RoomsStoredCount, count) && immediate(Game::Address::RoomsSetupEnd, count * RoomSize)
				&& immediate(Game::Address::RoomsResetEnd, count * RoomSize) && immediate(Game::Address::RoomsMakeLimit, count);
			const bool hooked = callsHooked && codeMatches
				// "push -1; push 0x64CE5B; mov eax, fs:[0]"
				&& Hook(Game::Resolve(Game::Address::RoomsCreate), { 0x6A, 0xFF, 0x68, 0x5B, 0xCE, 0x64, 0x00, 0x64, 0xA1, 0x00, 0x00, 0x00, 0x00 },
					reinterpret_cast<void*>(&RoomsCreateDetour), reinterpret_cast<void**>(&originalRoomsCreate));
			Report("room_limit option", hooked);
			if (!hooked) {
				localRoomLimit = GameRoomLimit;
				return;
			}
			SessionOptions::OnLobbyWrite(&WriteRoomLimit);
			SessionOptions::OnLobbyRead(&ReadRoomLimit);
			if (localRoomLimit != GameRoomLimit) Logger::Info("Game fixes: room_limit " + std::to_string(localRoomLimit) + " (the host's in multiplayer).");
		}

		std::int32_t __fastcall AddTileDetour(std::uint8_t* rooms, void* unused, std::int32_t x, std::int32_t y, std::uint32_t type,
			std::uint32_t player, std::uint32_t roomsLeft, std::int8_t* made, std::uint32_t orientation) {
			// Over the limit (a sale can split past it), none left instead of the game's wrap to a large number. At most
			// 127, as the game only ever passed 0 to 96 (whether it reads the byte signed is not known).
			const std::uint32_t count = RoomCount(roomsLeft);
			roomsLeft = (roomsLeft & ~0xFFu) | std::min<std::uint32_t>(count < roomLimit ? roomLimit - count : 0, 0x7F);
			if (static_cast<std::uint8_t>(type) == Game::Room::Wooden_Bridge) {
				auto* world = *reinterpret_cast<std::uint8_t**>(rooms + 6);
				if (world != nullptr) {
					const auto tileAt = reinterpret_cast<MapTileAtFn>((*reinterpret_cast<std::uintptr_t**>(world))[Game::Offset::WorldTileAt / sizeof(std::uintptr_t)]);
					auto* tile = tileAt(world, nullptr, x, y);
					if (tile != nullptr) reinterpret_cast<TileBurnFn>(burnReset)(tile, nullptr, 0);
				}
			}
			return originalAddTile(rooms, unused, x, y, type, player, roomsLeft, made, orientation);
		}
		std::int32_t __fastcall RemoveTileDetour(std::uint8_t* rooms, void* unused, std::int32_t x, std::int32_t y, std::uint32_t roomsLeft, std::int8_t* made) {
			const std::uint32_t count = RoomCount(roomsLeft);
			const std::int32_t left = static_cast<std::int32_t>(roomLimit) - static_cast<std::int32_t>(count);
			roomsLeft = (roomsLeft & ~0xFFu) | static_cast<std::uint8_t>(std::clamp(left, 0, 0x7F));
			if (left < SaleRoomsLeft) {
				if (!roomLimitLogged) {
					roomLimitLogged = true;
					Logger::Debug("Game fixes: a room tile was sold near the room limit; its room may split past the limit (first time).");
				}
				roomsLeft = (roomsLeft & ~0xFFu) | static_cast<std::uint8_t>(SaleRoomsLeft);
			}
			return originalRemoveTile(rooms, unused, x, y, roomsLeft, made);
		}

		// ---- Dropping from the hand: the interface checks the drop rules on the machine that clicked, and the drop action
		// then runs on every machine some turns later without checking again, by which time the tile may no longer take
		// the thing. The action now asks the same rules (0x40D8F0) at the moment it runs, the same on every machine, and
		// keeps the thing in the hand if they say no.
		using DropAtFn = std::int32_t(__fastcall*)(std::uint8_t* player, void* unused, std::int32_t* position, std::uint16_t* direction);
		using DropAllowedFn = std::int32_t(__fastcall*)(std::uint8_t* interfaceObject, void* unused, std::uint8_t* thing, std::int32_t x, std::int32_t y);
		DropAtFn originalDropAt = nullptr;
		DropAllowedFn dropAllowed = nullptr;
		constexpr std::uintptr_t InterfacePlayerTag = 0x8;
		constexpr std::uintptr_t InterfaceWorld = 0x53;
		bool dropRefusedLogged = false;
		std::int32_t __fastcall DropAtDetour(std::uint8_t* player, void* unused, std::int32_t* position, std::uint16_t* direction) {
			const auto count = player[Game::Offset::PlayerHandCount];
			auto* world = Memory::Read<std::uint8_t*>(Game::Resolve(Game::Address::WorldPointer));
			if (count == 0 || position == nullptr || world == nullptr) return originalDropAt(player, unused, position, direction);
			const auto tag = reinterpret_cast<const std::uint16_t*>(player + Game::Offset::PlayerHand)[count - 1];
			auto* thing = reinterpret_cast<std::uint8_t**>(thingTable)[tag];
			if (thing == nullptr) return originalDropAt(player, unused, position, direction);
			// A stand-in interface with only the two fields the rules read.
			std::uint8_t interfaceObject[0x60]{};
			*reinterpret_cast<std::uint16_t*>(interfaceObject + InterfacePlayerTag) = *reinterpret_cast<const std::uint16_t*>(player + Game::Offset::PlayerTag);
			*reinterpret_cast<std::uint8_t**>(interfaceObject + InterfaceWorld) = world;
			if ((dropAllowed(interfaceObject, nullptr, thing, position[0] >> 12, position[1] >> 12) & 0xFF) == 0) {
				if (!dropRefusedLogged) {
					dropRefusedLogged = true;
					Logger::Debug("Game fixes: a drop from the hand was refused when it ran (the tile no longer takes it; first time).");
				}
				return 0;
			}
			return originalDropAt(player, unused, position, direction);
		}

		// ---- Chat: a received message's text was copied into the chat history with a fixed 0x102 bytes, reading past the
		// end of a shorter message (and out of its memory if it ended at a page's end). The text (16-bit characters, ended
		// by 0) is now copied up to its end, at most 0x102 bytes, and the rest of the line is cleared.
		constexpr std::size_t ChatLineBytes = 0x102;
		std::uintptr_t chatResume = 0;
		// A line is the sender (16 bits, a player's tag, as 0x409EC0 writes it) followed by the text; the sender is always
		// copied, the text up to its end.
		void __cdecl CopyChatText(std::uint8_t* line, const wchar_t* text) {
			std::memset(line, 0, ChatLineBytes);
			if (text == nullptr) return;
			std::size_t characters = 1;
			constexpr std::size_t MostCharacters = ChatLineBytes / sizeof(wchar_t);
			while (characters < MostCharacters && text[characters] != L'\0') ++characters;
			const auto bytes = characters < MostCharacters ? (characters + 1) * sizeof(wchar_t) : ChatLineBytes;
			std::memcpy(line, text, bytes);
		}
		// At 0x409E8F: EBP the message, EBX the interface; ESI and EDI are popped after.
		__declspec(naked) void ChatCopyStub() {
			__asm {
				pushad
				lea eax, [ebp + 4]
				push eax
				lea eax, [ebx + 0x1E37]
				push eax
				call CopyChatText
				add esp, 8
				popad
				jmp dword ptr [chatResume]
			}
		}

		// ---- Dungeon Heart warnings: the Heart's tick raised "the Heart is dying" whenever its health was exactly 50% (and
		// the 10% one at exactly 10%), whether it was being hit or healing, so a recovering Heart passing 50% set it off.
		// A warning is now only allowed on a tick where the Heart's health went down since the last time it was seen.
		// Only game state is used (health, game turn), so every machine decides the same.
		struct HeartSeen {
			std::int32_t health = 0;
			std::uint32_t turn = 0;
		};
		std::unordered_map<std::uintptr_t, HeartSeen> heartsSeen;
		std::int32_t heartWarningAllowed = 0;
		std::uintptr_t heartFifty = 0;
		std::uintptr_t heartTen = 0;
		// Older sightings than this many turns (or from a later turn: another level or a loaded game) do not count.
		constexpr std::uint32_t HeartSightingTurns = 1000;
		std::int32_t __cdecl HeartWarningCheck(std::uintptr_t room, std::int32_t health) {
			auto* world = Memory::Read<std::uint8_t*>(Game::Resolve(Game::Address::WorldPointer));
			if (world == nullptr) return 1;
			const auto turn = reinterpret_cast<std::uint32_t(__fastcall*)(void*)>(Game::Resolve(Game::Address::WorldGameTurn))(world);
			bool allowed = false;
			const auto found = heartsSeen.find(room);
			if (found != heartsSeen.end() && turn > found->second.turn && turn - found->second.turn <= HeartSightingTurns)
				allowed = health < found->second.health;
			heartsSeen[room] = { health, turn };
			return allowed ? 1 : 0;
		}
		// At 0x4D9ACB: ESI the Heart room, ECX its health, EAX the percent; EBX is 0 and used after.
		__declspec(naked) void HeartWarningStub() {
			__asm {
				pushad
				push ecx
				push esi
				call HeartWarningCheck
				add esp, 8
				mov dword ptr [heartWarningAllowed], eax
				popad
				cmp dword ptr [heartWarningAllowed], 0
				jnz compare
				// Neither 50 nor 10: no warning.
				mov eax, -1
			compare:
				cmp eax, 0x32
				jnz not_fifty
				jmp dword ptr [heartFifty]
			not_fifty:
				jmp dword ptr [heartTen]
			}
		}

		// ---- Missing picture. Ported from Flame: null_surf_fix.
		// The PNG loader returns 0 for a picture that is not there, and its caller reads the size from it at once, so a
		// missing file crashed the game. A shared 64x64 checkerboard (dark gray and purple) stands in; the caller only copies
		// from it.
		struct PictureRecord {
			std::uint32_t redMask, greenMask, blueMask, alphaMask;
			std::uint32_t bitsPerPixel;
			std::uint32_t bytePerPixel;
			void* pixels;
			std::int32_t width, height;
			std::int32_t pitch;
		};
		static_assert(sizeof(PictureRecord) == 40);
		constexpr std::int32_t PlaceholderSide = 64;
		constexpr std::int32_t PlaceholderSquare = 8;
		std::uint32_t placeholderPixels[PlaceholderSide * PlaceholderSide];
		PictureRecord placeholderPicture{};
		using LoadPngFn = PictureRecord*(__cdecl*)(const char* name);
		LoadPngFn originalLoadPng = nullptr;
		void MakePlaceholderPicture() {
			for (std::int32_t y = 0; y < PlaceholderSide; ++y)
				for (std::int32_t x = 0; x < PlaceholderSide; ++x)
					placeholderPixels[y * PlaceholderSide + x] = ((x / PlaceholderSquare + y / PlaceholderSquare) & 1) ? 0xFF800080u : 0xFF202020u;
			placeholderPicture = { 0x00FF0000u, 0x0000FF00u, 0x000000FFu, 0xFF000000u, 32, 0, placeholderPixels,
				PlaceholderSide, PlaceholderSide, PlaceholderSide * 4 };
		}
		PictureRecord* __cdecl LoadPngDetour(const char* name) {
			PictureRecord* picture = originalLoadPng(name);
			// A texture handle keeps its width and height in one byte each (+ 0x40, + 0x41): a picture of 256 pixels or more
			// came out as size 0 and was then painted whole into a surface made for that size, overrunning the memory
			// around it (a mod's 256 pixel PNG crashed the game later, when that memory was freed) [verified in game].
			if (picture != nullptr && (picture->width > 255 || picture->height > 255)) {
				Logger::Warning(std::string("Game fixes: the picture \"") + (name != nullptr ? name : "") + "\" is "
					+ std::to_string(picture->width) + "x" + std::to_string(picture->height)
					+ "; the game takes at most 255 pixels a side (128 for a square texture), so a placeholder is shown.");
				return &placeholderPicture;
			}
			if (picture != nullptr) return picture;
			Logger::Warning(std::string("Game fixes: the picture \"") + (name != nullptr ? name : "") + "\" is missing; a placeholder is shown.");
			return &placeholderPicture;
		}

		// ---- Title screen. Ported from Flame: skippable_title_screen.
		// The game showed its title screen for 10 seconds in a loop that only read the clock. It is now shown for
		// "title_screen_ms" (default 600, Flame's) and Space, Escape, Enter or a left click ends it at once. The loop
		// sleeps between checks, and after a skip waits (at most 1 s) for the key to be let go, so the click does not
		// also land on the menu.
		std::uint32_t titleScreenMs = 600;
		std::uintptr_t titleScreenWaitDone = 0;
		bool SkipKeyHeld() {
			for (const int key : { VK_SPACE, VK_ESCAPE, VK_RETURN, VK_LBUTTON }) {
				if (GetAsyncKeyState(key) & 0x8000) return true;
			}
			return false;
		}
		void __cdecl TitleScreenWait() {
			const auto end = GetTickCount64() + titleScreenMs;
			while (GetTickCount64() < end) {
				if (SkipKeyHeld()) {
					const auto releaseEnd = GetTickCount64() + 1000;
					while (SkipKeyHeld() && GetTickCount64() < releaseEnd) Sleep(10);
					return;
				}
				Sleep(10);
			}
		}
		__declspec(naked) void TitleScreenWaitStub() {
			__asm {
				pushad
				call TitleScreenWait
				popad
				jmp dword ptr [titleScreenWaitDone]
			}
		}

		// ---- Creatures with nothing to show in the hand. Our own fix (not Flame's).
		// King Reginald and the Stone Knight have no In Hand animation in the stock creature list (only heroes nobody could
		// pick up), so once a keeper owns one (Mercenary Portal) the hand showed nothing. A type with an empty In Hand
		// animation gets its Stunned pose there, as it is read, before the game converts it. Same files give the same
		// result on every machine, and it only changes what is drawn.
		constexpr std::size_t CreatureAnimationBase = 0x20;
		constexpr std::size_t CreatureAnimationSize = 0x54;
		constexpr std::size_t AnimationStunned = 10;
		constexpr std::size_t AnimationInHand = 11;
		using CreatureConvertFn = void(__fastcall*)(void* type, void* unused, std::uint8_t* record);
		CreatureConvertFn originalCreatureConvert = nullptr;
		void __fastcall CreatureConvertDetour(void* type, void* unused, std::uint8_t* record) {
			if (record != nullptr) {
				auto* inHand = record + CreatureAnimationBase + CreatureAnimationSize * AnimationInHand;
				const auto* stunned = record + CreatureAnimationBase + CreatureAnimationSize * AnimationStunned;
				if (inHand[0] == '\0' && stunned[0] != '\0') {
					std::memcpy(inHand, stunned, CreatureAnimationSize);
					char name[33]{};
					std::memcpy(name, record, sizeof(name) - 1);
					Logger::Debug(std::string("Game fixes: the creature type \"") + name + "\" has no In Hand animation; its Stunned pose is used.");
				}
			}
			originalCreatureConvert(type, unused, record);
		}

		// ---- Room tile with no room. Ported from Flame: the room check in CBridge sub_443610.
		// Drawing a tile marked as room terrain read its room without a check, so a room tile left with no room (for
		// example a tile cut off from its room near the room limit) crashed the game when drawn. Such a tile now draws
		// no room meshes.
		using RoomTileMeshesFn = void(__fastcall*)(void* bridge, void* unused, std::int32_t x, std::int32_t y, std::uint8_t* tile,
			void* terrain, void* arrays);
		RoomTileMeshesFn originalRoomTileMeshes = nullptr;
		bool roomlessTileLogged = false;
		void __fastcall RoomTileMeshesDetour(void* bridge, void* unused, std::int32_t x, std::int32_t y, std::uint8_t* tile,
			void* terrain, void* arrays) {
			if (tile != nullptr) {
				const auto index = *reinterpret_cast<const std::uint16_t*>(tile + 2) & 0xFFFu;
				const auto* things = reinterpret_cast<void* const*>(thingTable);
				if (things[index] == nullptr) {
					if (!roomlessTileLogged) {
						roomlessTileLogged = true;
						Logger::Debug("Game fixes: a room tile with no room was drawn without its room meshes at " + std::to_string(x) + ", "
							+ std::to_string(y) + " (first time).");
					}
					return;
				}
			}
			originalRoomTileMeshes(bridge, unused, x, y, tile, terrain, arrays);
		}

		// ---- Long save path. Ported from Flame: buffer_overrun_fix (the save path part).
		// Loading a saved game wrote the saves folder (a full path) and the save's name into 64-byte stack buffers with
		// no limit, so a game installed in a deep folder, or a long save name, wrote past them. The path is now built
		// here into a buffer of our own, and the loader is handed that.
		constexpr std::size_t SavePathSize = 1024;
		char savePath[SavePathSize]{};
		std::uintptr_t saveNameAddress = 0;
		std::uintptr_t savesFolderAddress = 0;
		std::uintptr_t savePathResume = 0;
		void __cdecl BuildSavePath() {
			const auto* name = reinterpret_cast<const wchar_t*>(saveNameAddress);
			const auto* folder = reinterpret_cast<const char*>(savesFolderAddress);
			// As the game: the name in the system's code page.
			char narrow[MAX_PATH]{};
			if (WideCharToMultiByte(CP_ACP, 0, name, -1, narrow, static_cast<int>(sizeof(narrow)), nullptr, nullptr) == 0)
				narrow[sizeof(narrow) - 1] = '\0';
			const int length = std::snprintf(savePath, sizeof(savePath), "%s%s", folder, narrow);
			if (length < 0 || static_cast<std::size_t>(length) >= sizeof(savePath))
				Logger::Warning(std::string("Game fixes: the saved game's path is too long and was cut: ") + savePath);
		}
		// At 0x52555E (ECX the game config); EBX must stay 0 for the code after.
		__declspec(naked) void SavePathStub() {
			__asm {
				pushad
				call BuildSavePath
				popad
				jmp dword ptr [savePathResume]
			}
		}

		// ---- Sound thread stop. Ported from Flame: while_without_syscall_fix (the sound thread part).
		// Stopping the sound list thread waited for it in a loop that never gave the processor up; with the game's
		// threads on one processor that loop could keep the sound thread from ever finishing, hanging the game as it
		// closed. The wait now yields while it waits.
		std::uintptr_t soundStopResume = 0;
		void __cdecl YieldOnce() {
			SwitchToThread();
		}
		// At 0x60D64A, ESI the thread object (+ 0x38 set once the thread has stopped).
		__declspec(naked) void SoundThreadStopStub() {
			__asm {
			wait_loop:
				cmp byte ptr [esi + 0x38], 0
				jnz stopped
				pushad
				call YieldOnce
				popad
				jmp wait_loop
			stopped:
				mov al, byte ptr [esi + 0x38]
				jmp dword ptr [soundStopResume]
			}
		}

		// ---- Host port box. Ported from Flame: max_host_port_number_fix.
		// The TCP/IP menu's port box (button 0x212) gets a limit of 5, which counts the closing 0, so a 5-digit port such
		// as 27015 could not be typed. It gets one more.
		constexpr std::int32_t PortBoxId = 0x212;
		constexpr std::uintptr_t TextInputLimit = 0x280;
		constexpr std::uintptr_t TextInputConfigLimit = 0x1A;
		using TextInputConfigureFn = std::int32_t(__fastcall*)(std::uint8_t* button, void* unused, const std::uint8_t* config);
		TextInputConfigureFn originalTextInputConfigure = nullptr;
		std::int32_t __fastcall TextInputConfigureDetour(std::uint8_t* button, void* unused, const std::uint8_t* config) {
			const auto result = originalTextInputConfigure(button, unused, config);
			if (*reinterpret_cast<const std::int32_t*>(button + Game::Offset::ButtonId) == PortBoxId
				&& *reinterpret_cast<const std::int32_t*>(config + TextInputConfigLimit) != -1)
				++*reinterpret_cast<std::int32_t*>(button + TextInputLimit);
			return result;
		}

		// ---- Why a game cannot be joined. Ported from Flame: display_incompatible_reason.
		// The multiplayer session list greyed out games that could not be joined without saying why. The reason is now
		// added to the session's line after its version ("#reason", as Flame shows it). A game whose map this player does
		// not have is also no longer joinable, as in Flame.
		constexpr std::size_t SessionEntrySize = 0xA4;
		constexpr std::size_t SessionVersionChars = 64;
		std::uintptr_t sessionVersionResume = 0;
		std::uintptr_t sessionJoinableResume = 0;
		std::uintptr_t gameVersionMajorAddress = 0;
		bool sessionMapMissing = false;
		void __cdecl AddSessionReason(std::uint32_t entryOffset, wchar_t* version, void* frontEnd) {
			sessionMapMissing = false;
			const auto* entry = Memory::Read<const std::uint8_t*>(Game::Resolve(Game::Address::SessionArray)) + entryOffset;
			const auto read32 = [entry](std::size_t at) { return *reinterpret_cast<const std::uint32_t*>(entry + at); };
			const std::uint32_t players = read32(0x28) + (entry[0x40] & 0x7Fu);
			const std::uint32_t most = *reinterpret_cast<const std::uint16_t*>(entry + 0x42);
			const std::uint32_t ours = (Memory::Read<std::uint32_t>(Game::Resolve(Game::Address::GameVersionMajor)) << 16)
				| Memory::Read<std::uint32_t>(Game::Resolve(Game::Address::GameVersionMinor));
			const std::uint32_t fileCheck = Memory::Read<std::uint32_t>(Game::Resolve(Game::Address::GameFileCheck));
			wchar_t mapName[128]{};
			const auto lookup = reinterpret_cast<std::int32_t(__fastcall*)(void* frontEnd, void* unused, const std::uint8_t* mapInfo, wchar_t* name)>(
				Game::Resolve(Game::Address::SessionMapLookup));
			sessionMapMissing = lookup(frontEnd, nullptr, entry + 0x40, mapName) == 0;
			// The game's own order, after the map.
			wchar_t reason[48]{};
			if (sessionMapMissing) std::swprintf(reason, std::size(reason), L"#map not found");
			if (players >= most) std::swprintf(reason, std::size(reason), L"#game is full");
			else if (read32(0) != ours) std::swprintf(reason, std::size(reason), L"#version %u.%u", read32(0) >> 16, read32(0) & 0xFFFFu);
			else if (read32(0x48) != fileCheck) std::swprintf(reason, std::size(reason), L"#different game files");
			else if (most <= 1) std::swprintf(reason, std::size(reason), L"#one player map");
			if (reason[0] == L'\0') return;
			const std::size_t used = wcsnlen(version, SessionVersionChars);
			if (used + std::wcslen(reason) < SessionVersionChars) std::wcscat(version, reason);
		}
		// At 0x54D548: ESI the entry's offset in the array, [esp + 0x30] the version text, [esp + 0x14] the front end.
		__declspec(naked) void SessionVersionStub() {
			__asm {
				pushad
				mov eax, dword ptr [esp + 0x34]
				lea ecx, [esp + 0x50]
				push eax
				push ecx
				push esi
				call AddSessionReason
				add esp, 12
				popad
				mov eax, dword ptr [gameVersionMajorAddress]
				mov eax, dword ptr [eax]
				jmp dword ptr [sessionVersionResume]
			}
		}
		// At 0x54D58C, after the joinable byte was written through [esp + 0x10].
		__declspec(naked) void SessionJoinableStub() {
			__asm {
				cmp byte ptr [sessionMapMissing], 0
				je keep
				mov ecx, dword ptr [esp + 0x10]
				mov byte ptr [ecx], 0
			keep:
				test ebp, ebp
				jnz done
				mov ebp, 4
			done:
				jmp dword ptr [sessionJoinableResume]
			}
		}

		// ---- Start-up errors. Ported from Flame: print_game_start_errors and notify_another_instance_is_running.
		// When a step of the game's start-up failed, or another copy was already running, the game closed without a word.
		// Each step's call now goes through a wrapper that logs a failure, and after the start-up a message box says what
		// went wrong.
		enum StartupStep : int { StepCommandLine, StepFonts, StepWindow, StepSpeech, StepNetwork, StepWindowsCheck, StepComponents, StepCount };
		constexpr const char* StartupStepNames[StepCount] = {
			"reading the command line", "loading the fonts and texts", "creating the window", "starting speech",
			"starting the network library", "the Windows version check", "setting up the game's components" };
		std::uintptr_t startupOriginals[StepCount]{};
		int startupFailedStep = -1;
		void StartupStepResult(int step, std::int32_t result) {
			if (result != 0 || startupFailedStep >= 0) return;
			startupFailedStep = step;
			Logger::ErrorAndContinue(std::string("Game start-up failed: ") + StartupStepNames[step] + ".");
		}
		std::int32_t __cdecl StartupCommandLineDetour(std::int32_t argc, const char** argv) {
			const auto result = reinterpret_cast<std::int32_t(__cdecl*)(std::int32_t, const char**)>(startupOriginals[StepCommandLine])(argc, argv);
			StartupStepResult(StepCommandLine, result);
			return result;
		}
		template<int Step> std::int32_t __cdecl StartupPlainDetour() {
			const auto result = reinterpret_cast<std::int32_t(__cdecl*)()>(startupOriginals[Step])();
			StartupStepResult(Step, result);
			return result;
		}
		template<int Step> std::int32_t __fastcall StartupObjectDetour(void* object, void* unused) {
			const auto result = reinterpret_cast<std::int32_t(__fastcall*)(void*, void*)>(startupOriginals[Step])(object, unused);
			StartupStepResult(Step, result);
			return result;
		}
		std::uintptr_t originalGameStartup = 0;
		std::int32_t __cdecl GameStartupDetour(std::int32_t argc, const char** argv) {
			// The game's own test (0x5BAE70 makes this mutex and stops when it was already there).
			bool otherCopy = false;
			if (HANDLE mutex = OpenMutexA(SYNCHRONIZE, FALSE, "DKII MUTEX")) {
				otherCopy = true;
				CloseHandle(mutex);
			}
			const auto result = reinterpret_cast<std::int32_t(__cdecl*)(std::int32_t, const char**)>(originalGameStartup)(argc, argv);
			constexpr UINT BoxStyle = MB_OK | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND;
			if (otherCopy) {
				Logger::Warning("Game start-up: Dungeon Keeper 2 is already running; this copy closes.");
				MessageBoxA(nullptr, "Dungeon Keeper 2 is already running.", "KeeperForge2", BoxStyle);
			}
			else if (startupFailedStep >= 0) {
				const std::string text = std::string("Dungeon Keeper 2 could not start.\n\nThis step failed: ") + StartupStepNames[startupFailedStep]
					+ ".\n\nThe KeeperForge2 log has more.";
				MessageBoxA(nullptr, text.c_str(), "KeeperForge2", BoxStyle);
			}
			return result;
		}

		// ---- Computer player stuck on one creature. Ported from Flame: blocking_response_to_threat_fix.
		// To answer a threat the computer picks the first creature of its list that passes its tests, then drops it only
		// if the creature is its own (0x48E6A0). When it was not, the next pick took the same creature again, so the
		// computer never sent anyone. Such a creature now gets a penalty of (creatures owned - 1) picks: each later pick
		// skips it and counts the penalty down. Game state only (tags, counts), cleared at each level start, so every
		// machine decides the same.
		constexpr std::uintptr_t KeeperCreatureCount = 0x16;
		std::unordered_map<std::uint16_t, std::int32_t> dropPenalties;
		std::int32_t dropPenaltySkip = 0;
		std::uintptr_t threatPickNext = 0;
		std::uintptr_t threatPicked = 0;
		std::uintptr_t threatPickOwned = 0;
		std::uintptr_t threatPickNotOwned = 0;
		std::uint16_t CreatureTag(const std::uint8_t* creature) { return *reinterpret_cast<const std::uint16_t*>(creature + 4); }
		std::int32_t KeeperCreatures(const std::uint8_t* keeper) { return *reinterpret_cast<const std::int32_t*>(keeper + KeeperCreatureCount); }
		std::int32_t __cdecl DropPenaltySkip(const std::uint8_t* creature, const std::uint8_t* keeper) {
			const auto found = dropPenalties.find(CreatureTag(creature));
			if (found == dropPenalties.end() || found->second <= 0) return 0;
			found->second = std::clamp(found->second - 1, 0, (std::max)(KeeperCreatures(keeper) - 1, 0));
			if (found->second == 0) dropPenalties.erase(found);
			return 1;
		}
		void __cdecl DropPenaltySet(const std::uint8_t* creature, const std::uint8_t* keeper) {
			const std::int32_t penalty = (std::max)(KeeperCreatures(keeper) - 1, 0);
			if (penalty > 0) dropPenalties[CreatureTag(creature)] = penalty;
			static bool logged = false;
			LogOnce(logged, "a computer player's pick for a threat response was a creature it could not drop; it is passed over for "
				+ std::to_string(penalty) + " picks");
		}
		std::uintptr_t threatPullNext = 0;
		std::uintptr_t threatPullPicked = 0;
		std::uintptr_t threatPullOwned = 0;
		std::uintptr_t threatPullNotOwned = 0;
		// ---- Computer player frozen by one response (Flame issue 99). A response slot that never ends stops every other
		// job of the computer (Call to Arms, building, digging, attacks). The pull back half had the same pick as above
		// (now with the same penalty); as a last guard, a slot that makes no progress for ResponseStuckTicks of the
		// computer's ticks is closed. Counted from game state only, so every machine closes it on the same tick.
		constexpr std::uint32_t ResponseStuckTicks = 2400;
		struct ResponseWatch {
			std::uint32_t flags = 0; // the slot index and count bits (0x3FC000) when last seen
			std::int16_t threat = 0;
			std::uint32_t ticks = 0;
		};
		std::unordered_map<std::uintptr_t, ResponseWatch> responseWatches;
		using ComputerTickFn = std::uint32_t(__fastcall*)(std::uint8_t* computer);
		ComputerTickFn originalComputerTick = nullptr;

		// ---- Computer player heals its prisoners (Flame issue 95). The computer tortured its prisoners to death: it never
		// cast Heal on them, so torture never converted anyone. Every few seconds of game time, a computer keeper that
		// has Heal casts it on the most hurt creature in its Torture Chambers below a quarter of its health, by the creature's
		// tag as the computer casts its creature spells (ComputerKeepers::CastHeal). The cast itself checks the target and
		// takes the mana (and refuses without enough). Game state only, so every machine casts alike.
		constexpr std::uint32_t HealSpell = 10;
		constexpr std::uint32_t SpellAvailable = 3;
		constexpr std::uint8_t TortureChamber = 12;
		constexpr std::uint32_t PrisonerHealSeconds = 4;
		using SpellStateFn = std::int32_t(__fastcall*)(std::uint8_t* player, void* unused, std::uint32_t spell);
		std::int32_t CreatureMostHealth(const std::uint8_t* creature) {
			const auto* type = *reinterpret_cast<const std::uint8_t* const*>(creature + 0x370);
			if (type == nullptr) return 0;
			const std::int32_t base = *reinterpret_cast<const std::uint16_t*>(type + 0x692);
			const std::uint8_t level = creature[0x403];
			if (level <= 1) return base;
			const auto* settings = *reinterpret_cast<const std::uint8_t* const*>(Game::Resolve(Game::Address::GlobalSettingsPointer));
			if (settings == nullptr) return base;
			return *reinterpret_cast<const std::int16_t*>(settings + 0xE1 + level * 2) * base / 100;
		}
		// ---- Computer player attacks only once (Flame issue 100). For each enemy (by player number n) the computer has a
		// count of new breaches it may dig (+ 0xDF + n * 0x41, a byte, set at start from + 0x4B6 >> 11 & 0xF) and up
		// to 8 breach places it dug before (+ 0x9F + n * 0x41, 8 bytes each). The attack planner (0x4FAEF0) digs a new
		// breach while the count lasts (one less each time), then reuses the saved places, clearing each as it is used;
		// with both gone it never attacks that enemy again. When neither is left, and the computer is neither waiting
		// after an attack (+ 0x4F3) nor holding a Call to Arms (flags & 0x80), the count is given back.
		void RefillBreaches(std::uint8_t* computer) {
			if (*reinterpret_cast<const std::uint32_t*>(computer + 0x4F3) != 0) return;
			if ((*reinterpret_cast<const std::uint32_t*>(computer) & 0x80) != 0) return;
			const auto count = static_cast<std::uint8_t>(*reinterpret_cast<const std::uint32_t*>(computer + 0x4B6) >> 11 & 0xF);
			if (count == 0) return;
			for (int enemy = 0; enemy < 16; ++enemy) {
				std::uint8_t* slot = computer + enemy * 0x41;
				if (slot[0xDF] != 0) continue;
				bool saved = false;
				for (int place = 0; place < 8 && !saved; ++place) saved = *reinterpret_cast<const std::uint16_t*>(slot + 0x9F + place * 8) != 0;
				if (saved) continue;
				slot[0xDF] = count;
			}
		}

		// ---- Computer player defends its heart (Flame issue 102; new behavior). The computer only answered threats its
		// events report (0x4F9B90, 0x4FA000), so enemies at its Dungeon Heart could go unanswered while it was busy. Now
		// ComputerKeepers (docs/game/computer-keepers.md) watches the tiles within reach of the heart, places the Call to
		// Arms there and drops its fighters while enemies are in them. Kept here: the room type, which the rest uses.
		constexpr std::uint8_t DungeonHeartRoom = 5;

		// The computer's own tick count (+ 4 counts ticks too, but the tick resets it), so it works whatever the tick's rate.
		std::unordered_map<std::uintptr_t, std::uint32_t> healTicks;
		void HealPrisoners(std::uint8_t* computer) {
			const std::uint32_t perSecond = *reinterpret_cast<const std::uint32_t*>(Game::Resolve(Game::Address::TurnsPerSecond));
			if (perSecond == 0) return;
			if (++healTicks[reinterpret_cast<std::uintptr_t>(computer)] % (perSecond * PrisonerHealSeconds) != 0) return;
			auto* keeper = *reinterpret_cast<std::uint8_t**>(computer + 0xE);
			if (keeper == nullptr) return;
			const std::int32_t healState = reinterpret_cast<SpellStateFn>(Game::Resolve(Game::Address::PlayerSpellState))(keeper, nullptr, HealSpell);
			if (healState != static_cast<std::int32_t>(SpellAvailable)) {
				static bool logged = false;
				LogOnce(logged, "a computer player cannot heal its prisoners: its Heal spell's state is " + std::to_string(healState) + ", not "
					+ std::to_string(SpellAvailable));
				return;
			}
			auto* const* things = reinterpret_cast<std::uint8_t* const*>(Game::Resolve(Game::Address::ThingTable));
			std::uint8_t* worst = nullptr;
			std::int64_t worstShare = 0;
			int rooms = 0;
			for (std::uint16_t roomTag = *reinterpret_cast<const std::uint16_t*>(keeper + Game::Offset::PlayerFirstRoom); roomTag != 0 && rooms < 4096; ++rooms) {
				const auto* room = things[roomTag];
				if (room == nullptr) break;
				if (room[Game::Offset::RoomType] == TortureChamber) {
					int count = 0;
					for (std::uint16_t tag = *reinterpret_cast<const std::uint16_t*>(room + 0xA); tag != 0 && count < 256; ++count) {
						auto* creature = things[tag];
						if (creature == nullptr) break;
						const std::int32_t most = CreatureMostHealth(creature);
						const std::int32_t health = *reinterpret_cast<const std::int32_t*>(creature + 0x40);
						// Health / most, compared without division: below a quarter, and the lowest share first.
						if (most > 0 && health > 0 && health * 4 < most) {
							const std::int64_t share = static_cast<std::int64_t>(health) * 1000000 / most;
							if (worst == nullptr || share < worstShare) {
								worst = creature;
								worstShare = share;
							}
						}
						tag = *reinterpret_cast<const std::uint16_t*>(creature + 0x238);
					}
				}
				roomTag = *reinterpret_cast<const std::uint16_t*>(room + Game::Offset::RoomNextOwned);
			}
			if (worst == nullptr) return;
			// Heal is a spell cast on a creature: the computer's own creature spells (0x50361D) and the player's action
			// (0x513340) ask 0x4BBA40 and cast with 0x4BBF90 by the creature's tag. The cast at a place (CastKeeperSpell)
			// this used before was refused every time in tests (2026-12-16).
			std::uint32_t turnsLeft = 0;
			const auto result = ComputerKeepers::CastHeal(keeper, worst, &turnsLeft);
			// For the log, once each: the first wait for Heal's recharge (not a refusal: the next try is 4 seconds later), the
			// first refusal with its reason (too little mana, or the game's own target rules in 0x4BBA40 / 0x4BBF90) and the
			// first cast that worked.
			using Heal = ComputerKeepers::HealResult;
			static bool rechargeLogged = false;
			static bool manaLogged = false;
			static bool refusedLogged = false;
			static bool castLogged = false;
			const std::string mana = std::to_string(*reinterpret_cast<const std::int32_t*>(keeper + 0x82));
			if (result == Heal::Cast) LogOnce(castLogged, "a computer player healed a prisoner in its Torture Chamber");
			else if (result == Heal::Recharging) LogOnce(rechargeLogged, "a computer player waits for Heal to recharge before healing a prisoner ("
				+ std::to_string(turnsLeft) + " game turns left)");
			else if (result == Heal::TooLittleMana) LogOnce(manaLogged, "a computer player has too little mana to Heal a prisoner (mana " + mana + ")");
			else if (result == Heal::Refused) LogOnce(refusedLogged, "a computer player tried to Heal a prisoner in its Torture Chamber; the game's target "
				"rules refused it (mana " + mana + ", Heal ready; creature type " + std::to_string(worst[Game::Offset::CreatureType]) + ")");
		}

		// ---- Captured rooms sold for gold (Flame issue 97). A capturable room tile (room data + 0x17B & 0x10) that changes
		// owner is taken from the old owner's room (0x4C5DB0, no refund) and added to the new owner's (0x4C5C30, calls at
		// 0x452D38 and 0x5195D7); the computer never sells anything. Those calls now come here, which notes the tile for
		// its new owner (oldest first), and a computer keeper with less than SellBelowGold gold (player + 0x7E) sells one
		// noted tile a second the way the Sell action does (0x512890: world rooms' before and after around the player's
		// removal with a refund). A tile no longer the keeper's is refused by the removal (world + 0x384) and the next is
		// tried. Portals, Dungeon Hearts and Hero Portals are never noted. The notes are not saved with the game.
		constexpr std::int32_t SellBelowGold = 1000;
		constexpr std::uint8_t PortalRoom = 3;
		constexpr std::uint8_t HeroPortalRoom = 25;
		std::unordered_map<std::uint8_t, std::vector<std::uint32_t>> capturedTiles;
		std::unordered_map<std::uintptr_t, std::uint32_t> sellTicks;
		using AddRoomTileFn = std::int32_t(__fastcall*)(std::uint8_t* player, void* unused, std::int32_t x, std::int32_t y, std::uint32_t type,
			std::uint32_t turn, std::uint32_t a5, std::uint32_t a6, std::uint32_t a7);
		using RemoveRoomTileFn = std::int32_t(__fastcall*)(std::uint8_t* player, void* unused, std::int32_t x, std::int32_t y, std::int32_t refund);
		using RoomsAroundFn = void(__fastcall*)(std::uint8_t* rooms, void* unused, std::int32_t x0, std::int32_t y0, std::int32_t x1, std::int32_t y1);
		std::int32_t __fastcall CapturedRoomTile(std::uint8_t* player, void* unused, std::int32_t x, std::int32_t y, std::uint32_t type,
			std::uint32_t turn, std::uint32_t a5, std::uint32_t a6, std::uint32_t a7) {
			const std::int32_t result = reinterpret_cast<AddRoomTileFn>(Game::Resolve(Game::Address::PlayerAddRoomTile))(player, unused, x, y, type, turn, a5, a6, a7);
			if (player != nullptr && type != PortalRoom && type != DungeonHeartRoom && type != HeroPortalRoom && x >= 0 && y >= 0) {
				auto& tiles = capturedTiles[player[0x10FC]];
				const std::uint32_t packed = (static_cast<std::uint32_t>(x) << 16) | (static_cast<std::uint32_t>(y) & 0xFFFF);
				if (std::find(tiles.begin(), tiles.end(), packed) == tiles.end()) tiles.push_back(packed);
				static bool logged = false;
				LogOnce(logged, "a room tile changed owner and was noted for selling (player " + std::to_string(player[0x10FC]) + ", room type "
					+ std::to_string(type) + ")");
			}
			return result;
		}
		void SellCapturedRooms(std::uint8_t* computer, std::uint8_t* keeper) {
			const std::uint32_t perSecond = *reinterpret_cast<const std::uint32_t*>(Game::Resolve(Game::Address::TurnsPerSecond));
			if (perSecond == 0 || ++sellTicks[reinterpret_cast<std::uintptr_t>(computer)] % perSecond != 0) return;
			const auto found = capturedTiles.find(keeper[0x10FC]);
			if (found == capturedTiles.end() || found->second.empty()) return;
			if (const std::int32_t gold = *reinterpret_cast<const std::int32_t*>(keeper + 0x7E); gold >= SellBelowGold) {
				static bool logged = false;
				LogOnce(logged, "a computer player has captured room tiles but " + std::to_string(gold) + " gold, so it keeps them");
				return;
			}
			auto* world = *reinterpret_cast<std::uint8_t**>(Game::Resolve(Game::Address::WorldPointer));
			if (world == nullptr) return;
			auto* rooms = world + 0x9BE;
			const auto before = reinterpret_cast<RoomsAroundFn>(Game::Resolve(Game::Address::RoomsBeforeRemoveTile));
			const auto after = reinterpret_cast<RoomsAroundFn>(Game::Resolve(Game::Address::RoomsAfterRemoveTile));
			const auto remove = reinterpret_cast<RemoveRoomTileFn>(Game::Resolve(Game::Address::PlayerRemoveRoomTile));
			auto& tiles = found->second;
			while (!tiles.empty()) {
				const std::uint32_t packed = tiles.front();
				tiles.erase(tiles.begin());
				const auto x = static_cast<std::int32_t>(packed >> 16);
				const auto y = static_cast<std::int32_t>(packed & 0xFFFF);
				before(rooms, nullptr, x, y, x, y);
				const std::int32_t sold = remove(keeper, nullptr, x, y, 1);
				after(rooms, nullptr, x, y, x, y);
				if (sold != 0) {
					Logger::Debug("Game fixes: a computer player sold a captured room tile for gold.");
					return;
				}
			}
		}

		std::uint32_t TickWithWatch(std::uint8_t* computer);
		std::uint32_t __fastcall ComputerTickDetour(std::uint8_t* computer) {
			// The tick does nothing for a keeper whose state (+ 0x19A) is 1 or 3; neither does this.
			auto* keeper = *reinterpret_cast<std::uint8_t* const*>(computer + 0xE);
			const bool running = keeper != nullptr && *reinterpret_cast<const std::int32_t*>(keeper + 0x19A) != 1
				&& *reinterpret_cast<const std::int32_t*>(keeper + 0x19A) != 3;
			if (running) {
				HealPrisoners(computer);
				RefillBreaches(computer);
				ComputerKeepers::BeforeTick(computer, keeper);
				SellCapturedRooms(computer, keeper);
			}
			const std::uint32_t result = TickWithWatch(computer);
			if (running) ComputerKeepers::AfterTick(computer, keeper);
			return result;
		}
		std::uint32_t TickWithWatch(std::uint8_t* computer) {
			auto& flags = *reinterpret_cast<std::uint32_t*>(computer);
			const std::uint32_t count = flags >> 18 & 0xF;
			if (count == 0) {
				responseWatches.erase(reinterpret_cast<std::uintptr_t>(computer));
				return originalComputerTick(computer);
			}
			const std::uint32_t slot = flags >> 14 & 0xF;
			auto* threat = slot < 3 ? reinterpret_cast<std::int16_t*>(computer + 0x5A + slot * 8) : nullptr;
			auto& watch = responseWatches[reinterpret_cast<std::uintptr_t>(computer)];
			const std::uint32_t seen = flags & 0x3FC000;
			const std::int16_t threatNow = threat ? *threat : 0;
			if (watch.ticks == 0 || watch.flags != seen || watch.threat != threatNow) {
				watch = { seen, threatNow, 1 };
			} else if (++watch.ticks > ResponseStuckTicks) {
				// Closed as the game closes one: threat 0, the next slot, one fewer open.
				if (threat) *threat = 0;
				flags = (flags & ~0x3FC000u) | ((slot + 1) % 3) << 14 | (count - 1) << 18;
				responseWatches.erase(reinterpret_cast<std::uintptr_t>(computer));
				Logger::Debug("Game fixes: a computer player's threat response made no progress, closed.");
			}
			return originalComputerTick(computer);
		}
		void ClearDropPenalties() {
			dropPenalties.clear();
			responseWatches.clear();
			healTicks.clear();
			capturedTiles.clear();
			ComputerKeepers::Clear();
			sellTicks.clear();
		}
		// At 0x4FE504: EAX the creature's type data, EBX the creature, ESI the computer player.
		__declspec(naked) void ThreatPickStub() {
			__asm {
				test byte ptr [eax + 0x686], 1
				jnz skip_creature
				pushad
				mov ecx, dword ptr [esi + 0xE]
				push ecx
				push ebx
				call DropPenaltySkip
				add esp, 8
				mov dword ptr [dropPenaltySkip], eax
				popad
				cmp dword ptr [dropPenaltySkip], 0
				jne skip_creature
				jmp dword ptr [threatPicked]
			skip_creature:
				jmp dword ptr [threatPickNext]
			}
		}
		// At 0x4FE544: EAX whether the creature (EBX) is the keeper's.
		__declspec(naked) void ThreatPickOwnedStub() {
			__asm {
				test eax, eax
				jz not_owned
				jmp dword ptr [threatPickOwned]
			not_owned:
				pushad
				mov ecx, dword ptr [esi + 0xE]
				push ecx
				push ebx
				call DropPenaltySet
				add esp, 8
				popad
				jmp dword ptr [threatPickNotOwned]
			}
		}
		// At 0x4FE1B4 (pulling back): EDI the creature, ESI the computer player.
		__declspec(naked) void ThreatPullStub() {
			__asm {
				cmp dword ptr [edi + 0x25E], 0x4C
				je skip_creature
				pushad
				mov ecx, dword ptr [esi + 0xE]
				push ecx
				push edi
				call DropPenaltySkip
				add esp, 8
				mov dword ptr [dropPenaltySkip], eax
				popad
				cmp dword ptr [dropPenaltySkip], 0
				jne skip_creature
				jmp dword ptr [threatPullPicked]
			skip_creature:
				jmp dword ptr [threatPullNext]
			}
		}
		// At 0x4FE1F1: EAX whether the creature (EDI) is the keeper's.
		__declspec(naked) void ThreatPullOwnedStub() {
			__asm {
				test eax, eax
				jz not_owned
				jmp dword ptr [threatPullOwned]
			not_owned:
				pushad
				mov ecx, dword ptr [esi + 0xE]
				push ecx
				push edi
				call DropPenaltySet
				add esp, 8
				popad
				jmp dword ptr [threatPullNotOwned]
			}
		}

		// ---- Possession's own mana (Flame issue 87). The mana spent each second while possessing counted only the
		// creature's own cost, never the Possession spell's (its mana per second in KeeperSpells, spell data + 0x5C).
		constexpr std::uint32_t PossessionSpell = 2;
		using ManaDrainFn = std::int32_t(__fastcall*)(std::uint8_t* player);
		ManaDrainFn originalManaDrain = nullptr;
		using SpellDataFn = std::uint8_t*(__fastcall*)(void* world, void* unused, std::uint32_t spell);
		std::int32_t __fastcall ManaDrainDetour(std::uint8_t* player) {
			std::int32_t drain = originalManaDrain(player);
			// The game's own test for a possessed creature: a tag in use, the creature not in the hand (+ 0x12), and
			// possession's mana switched on for the level (flags byte bit 0).
			const std::uint16_t tag = *reinterpret_cast<const std::uint16_t*>(player + Game::Offset::PlayerPossessed);
			if (tag == 0 || reinterpret_cast<const std::uint8_t*>(Game::Resolve(Game::Address::ThingInUse))[tag] == 0) return drain;
			const auto* creature = reinterpret_cast<std::uint8_t* const*>(Game::Resolve(Game::Address::ThingTable))[tag];
			if (creature == nullptr || *reinterpret_cast<const std::int32_t*>(creature + 0x12) != 0) return drain;
			if ((*reinterpret_cast<const std::uint8_t*>(Game::Resolve(Game::Address::LevelEndingFlags)) & 1) == 0) return drain;
			auto* world = *reinterpret_cast<std::uint8_t**>(Game::Resolve(Game::Address::WorldPointer));
			if (world == nullptr) return drain;
			const auto* vtable = *reinterpret_cast<const std::uintptr_t* const*>(world);
			const auto* spell = reinterpret_cast<SpellDataFn>(vtable[Game::Offset::WorldGetSpellData / sizeof(std::uintptr_t)])(world, nullptr, PossessionSpell);
			if (spell != nullptr) {
				const std::uint16_t own = *reinterpret_cast<const std::uint16_t*>(spell + 0x5C);
				static bool logged = false;
				LogOnce(logged, "possessing took Possession's own mana too (" + std::to_string(own) + " on top of the creature's " + std::to_string(drain) + ")");
				drain += own;
			}
			return drain;
		}

		// ---- Computer player training (Flame issue 101). Creatures it cannot send to the Combat Pit went to the Training
		// Room at any level, though no creature trains at or above the room's cap; they stood there doing nothing.
		std::uintptr_t trainToPit = 0;
		std::uintptr_t trainToRoom = 0;
		std::uintptr_t trainNext = 0;
		std::uintptr_t trainingLevelCap = 0;
		// At 0x4FF709, the flags of "cmp eax (level), edx (the computer's pit level)": below it, the pit.
		__declspec(naked) void ComputerTrainStub() {
			__asm {
				jb to_pit
				push eax
				mov eax, dword ptr [trainingLevelCap]
				cmp bl, byte ptr [eax]
				pop eax
				jb to_room
				pushfd
				pushad
				push ActTrainingCap
				call GameFixActed
				add esp, 4
				popad
				popfd
				jmp dword ptr [trainNext]
			to_room:
				jmp dword ptr [trainToRoom]
			to_pit:
				jmp dword ptr [trainToPit]
			}
		}

		// The other half of issue 101: a creature that complained of no work was dropped into the room of the first job
		// it likes, a Library with nothing left to research or a Workshop with nothing ordered too. Such a room now counts
		// as missing, so the next liked job is tried (as for a room the keeper does not have).
		constexpr std::uint8_t LibraryRoom = 6;
		constexpr std::uint8_t TrainingRoom = 7;
		constexpr std::uint8_t WorkshopRoom = 10;
		using FirstRoomFn = std::int32_t(__fastcall*)(std::uint8_t* player, void* unused, std::uint32_t type, void** room);
		std::int32_t __stdcall ComputerWorkRoom(std::uint8_t* player, std::uint32_t type, void** room, const std::uint8_t* creature) {
			const auto room_type = static_cast<std::uint8_t>(type);
			const bool noWork = (room_type == LibraryRoom && *reinterpret_cast<const std::int32_t*>(player + 0x213) == 0)
				|| (room_type == WorkshopRoom && player[0xA1C] == 0)
				|| (room_type == TrainingRoom && creature != nullptr
					&& creature[0x403] >= *reinterpret_cast<const std::uint8_t*>(Game::Resolve(Game::Address::TrainingLevelCap)));
			if (noWork) {
				static bool logged = false;
				LogOnce(logged, "a computer player did not drop a creature into a room with no work for it (room type " + std::to_string(room_type) + ")");
				return 0;
			}
			return reinterpret_cast<FirstRoomFn>(Game::Resolve(Game::Address::PlayerFirstRoomOfType))(player, nullptr, type, room);
		}
		// Called in place of 0x4C6460 at 0x4F9948: ECX the keeper, [esp + 4] the room type, [esp + 8] the room out, ESI the
		// creature. Returns as the game's (ret 8).
		__declspec(naked) void ComputerWorkRoomStub() {
			__asm {
				mov eax, dword ptr [esp + 8]
				mov edx, dword ptr [esp + 4]
				push esi
				push eax
				push edx
				push ecx
				call ComputerWorkRoom
				ret 8
			}
		}

		// ---- Computer player rebuilds rooms it lost (Flame issue 98). Its planner builds a room type again only when it has
		// none of it; one left over tile of a room sold, claimed or broken was enough to stop that. A type whose rooms
		// hold fewer than LostRoomTiles tiles in all now counts as none there.
		constexpr std::uint32_t LostRoomTiles = 4;
		std::int32_t __fastcall NextRoomHas(std::uint8_t* player, void* unused, std::uint32_t type, void** room) {
			auto* const* things = reinterpret_cast<std::uint8_t* const*>(Game::Resolve(Game::Address::ThingTable));
			std::uint32_t tiles = 0;
			int rooms = 0;
			for (std::uint16_t tag = *reinterpret_cast<const std::uint16_t*>(player + Game::Offset::PlayerFirstRoom); tag != 0 && rooms < 4096; ++rooms) {
				const auto* r = things[tag];
				if (r == nullptr) break;
				if (r[Game::Offset::RoomType] == static_cast<std::uint8_t>(type)) tiles += *reinterpret_cast<const std::uint16_t*>(r + Game::Offset::RoomSize);
				tag = *reinterpret_cast<const std::uint16_t*>(r + Game::Offset::RoomNextOwned);
			}
			// For the log: the first few checks, to see the planner asking (not yet seen acting in a test).
			static int checksLogged = 0;
			if (checksLogged < 12) {
				++checksLogged;
				Logger::Debug("Game fixes: a computer player's planner asked whether it has room type " + std::to_string(type & 0xFF) + " (" + std::to_string(tiles)
					+ " tiles of it).");
			}
			if (tiles > 0 && tiles < LostRoomTiles) {
				static bool logged = false;
				LogOnce(logged, "a computer player counted a room type with only " + std::to_string(tiles) + " tiles left as lost, to build again (type "
					+ std::to_string(type & 0xFF) + ")");
				return 0;
			}
			return reinterpret_cast<FirstRoomFn>(Game::Resolve(Game::Address::PlayerFirstRoomOfType))(player, unused, type, room);
		}

		// The planner's first loop (available types, the call at 0x4F940C): while ComputerKeepers wants a Torture Chamber for
		// prisoners kept for torture, every other type counts as had, so the Torture Chamber is the one chosen.
		std::int32_t __fastcall NextRoomHasAvailable(std::uint8_t* player, void* unused, std::uint32_t type, void** room) {
			if (ComputerKeepers::PassOverForTortureChamber(player, type)) return 1;
			return NextRoomHas(player, unused, type, room);
		}

		// ---- Computer player digs to neutral rooms (Flame issue 96; new behavior). With nothing left to build, the
		// computer digs to the nearest neutral Portal or Hero Portal; other neutral rooms it only took when one was the
		// very type it meant to build next. Now, with no Portal to go for, the nearest other neutral room within its
		// "neutral room range from heart" (+ 0x4E0, tiles; 0 leaves this off) is given to the planner as if it were one,
		// and the planner's own tests (build area, range from its rooms) and dig follow. A room the planner has been
		// sent to NeutralRoomTries times without taking it is left for NeutralRoomRestTurns game turns.
		constexpr int NeutralRoomTries = 3;
		constexpr std::uint32_t NeutralRoomRestTurns = 2400;
		struct NeutralTarget {
			std::uint16_t room = 0;
			int tries = 0;
			std::uint32_t restUntil = 0;
		};
		std::unordered_map<std::uintptr_t, std::vector<NeutralTarget>> neutralTargets;
		using NearestRoomFn = std::int32_t(__fastcall*)(std::uint8_t* player, void* unused, std::uint32_t type, std::int32_t* position, std::uint8_t** room, std::int32_t flag);
		bool NeutralRoomWanted(std::uint8_t type) {
			// Rooms a keeper can claim and use: not its heart, Portals (handled already), bridges or hero gates.
			return type >= 1 && type <= 16 && type != 3 && type != 5 && type != 8;
		}
		std::int32_t __stdcall NeutralRoomFind(std::uint8_t* neutral, std::uint32_t type, std::int32_t* position, std::uint8_t** room, std::int32_t flag, std::uint8_t* computer) {
			const auto nearest = reinterpret_cast<NearestRoomFn>(Game::Resolve(Game::Address::NearestRoomOfType));
			// For the log: the build planner's state when it changes (up to 12 times). Its "has it" check (NextRoomHas) runs
			// only while bit 0x10 of the computer's flags is clear, and only for room types whose state is 3.
			if (computer != nullptr) {
				static int stateLogs = 0;
				static std::string lastState;
				auto* const player = *reinterpret_cast<std::uint8_t**>(computer + 0xE);
				if (stateLogs < 12 && player != nullptr) {
					using RoomStateFn = std::int32_t(__fastcall*)(std::uint8_t* player, void* unused, std::uint32_t type);
					const auto roomState = reinterpret_cast<RoomStateFn>(Game::Resolve(Game::Address::PlayerRoomAvailability));
					std::string states;
					for (std::uint32_t t = 1; t <= 16; ++t) states += std::to_string(roomState(player, nullptr, t));
					const std::string state = "player " + std::to_string(player[0x10FC]) + ": planner busy " + std::to_string((*reinterpret_cast<const std::uint32_t*>(computer) >> 4) & 1)
						+ ", building type " + std::to_string(computer[0x99]) + ", room states 1-16 " + states
						// Its behavior flags: bit 15 (0x8000) lets it answer a creature's "no work" complaint (0x4FA445, case 0x11).
						+ ", behavior flags 0x" + std::format("{:08X}", *reinterpret_cast<const std::uint32_t*>(computer + 0x4B6));
					if (state != lastState) {
						lastState = state;
						++stateLogs;
						Logger::Debug("Game fixes: computer build planner, " + state + ".");
					}
				}
			}
			const std::int32_t found = nearest(neutral, nullptr, type, position, room, flag);
			if (found != 0 || neutral == nullptr || computer == nullptr || position == nullptr || room == nullptr) return found;
			const std::int32_t range = computer[0x4E0];
			if (range == 0) {
				static bool logged = false;
				LogOnce(logged, "a computer player's neutral room range is 0, so it does not look for neutral rooms");
				return found;
			}
			auto* world = *reinterpret_cast<void**>(Game::Resolve(Game::Address::WorldPointer));
			if (world == nullptr) return found;
			using TurnFn = std::uint32_t(__fastcall*)(void* world);
			const std::uint32_t now = reinterpret_cast<TurnFn>(Game::Resolve(Game::Address::WorldGameTurn))(world);
			auto& targets = neutralTargets[reinterpret_cast<std::uintptr_t>(computer)];
			auto* const* things = reinterpret_cast<std::uint8_t* const*>(Game::Resolve(Game::Address::ThingTable));
			std::uint8_t* best = nullptr;
			std::int64_t bestDistance = 0;
			int rooms = 0;
			for (std::uint16_t tag = *reinterpret_cast<const std::uint16_t*>(neutral + Game::Offset::PlayerFirstRoom); tag != 0 && rooms < 4096; ++rooms) {
				auto* r = things[tag];
				if (r == nullptr) break;
				if (NeutralRoomWanted(r[Game::Offset::RoomType])) {
					bool resting = false;
					for (const auto& target : targets) resting = resting || (target.room == tag && now < target.restUntil);
					const std::int64_t dx = static_cast<std::int64_t>(r[0x2D]) - (position[0] >> 12);
					const std::int64_t dy = static_cast<std::int64_t>(r[0x2E]) - (position[1] >> 12);
					const std::int64_t distance = dx * dx + dy * dy;
					if (!resting && distance <= static_cast<std::int64_t>(range) * range && (best == nullptr || distance < bestDistance)) {
						best = r;
						bestDistance = distance;
					}
				}
				tag = *reinterpret_cast<const std::uint16_t*>(r + Game::Offset::RoomNextOwned);
			}
			if (best == nullptr) return 0;
			const std::uint16_t bestTag = *reinterpret_cast<const std::uint16_t*>(best + 4);
			NeutralTarget* entry = nullptr;
			for (auto& target : targets) if (target.room == bestTag) entry = &target;
			if (entry == nullptr) entry = &targets.emplace_back(NeutralTarget{ bestTag, 0, 0 });
			if (++entry->tries > NeutralRoomTries) {
				entry->tries = 0;
				entry->restUntil = now + NeutralRoomRestTurns;
				return 0;
			}
			*room = best;
			static bool logged = false;
			LogOnce(logged, "a computer player was given a neutral room to dig to (type " + std::to_string(best[Game::Offset::RoomType]) + ", range "
				+ std::to_string(range) + " tiles)");
			return 1;
		}
		// At 0x4FCC12, in place of "call 0x4C61C0": ECX the neutral player, its four stack arguments, ESI the computer.
		__declspec(naked) void NeutralRoomStub() {
			__asm {
				push esi
				push dword ptr [esp + 0x14]
				push dword ptr [esp + 0x14]
				push dword ptr [esp + 0x14]
				push dword ptr [esp + 0x14]
				push ecx
				call NeutralRoomFind
				ret 0x10
			}
		}

		// ---- Imprison mark after a change of owner (Flame issue 84). A keeper's "fetch this body first" mark stayed on a
		// creature that became its own (Turncoat, a hero joining), with its Imprison icon. Cleared for the new owner.
		using SetOwnerFn = void(__fastcall*)(std::uint8_t* creature, void* unused, std::uint32_t ownerTag);
		SetOwnerFn originalSetOwner = nullptr;
		void __fastcall SetOwnerDetour(std::uint8_t* creature, void* unused, std::uint32_t ownerTag) {
			originalSetOwner(creature, unused, ownerTag);
			const std::uint16_t tag = static_cast<std::uint16_t>(ownerTag);
			if (tag == 0 || reinterpret_cast<const std::uint8_t*>(Game::Resolve(Game::Address::ThingInUse))[tag] == 0) return;
			const auto* owner = reinterpret_cast<std::uint8_t* const*>(Game::Resolve(Game::Address::ThingTable))[tag];
			if (owner == nullptr) return;
			const std::uint8_t number = owner[0x10FC];
			if (number == 0 || number > 16) return;
			auto& marks = *reinterpret_cast<std::uint16_t*>(creature + 0x3F7);
			if ((marks & (1u << (number - 1))) != 0) {
				static bool logged = false;
				LogOnce(logged, "the Imprison mark was taken off a creature that joined the keeper who marked it");
			}
			marks &= static_cast<std::uint16_t>(~(1u << (number - 1)));
		}

		// ---- Workshop work bonuses (Flame issue 79). Research adds, once a second, a bonus for a creature whose type is
		// being tortured (and two others: the keeper's + 0x20D flag, a creature slapped a moment ago); the Workshop's
		// work works the same bonuses out and then drops them. They are added here as research adds them.
		using ManufactureWorkFn = std::int32_t(__fastcall*)(std::uint8_t* player, void* unused, std::int32_t amount, std::uint8_t* creature);
		ManufactureWorkFn originalManufactureWork = nullptr;
		using TypeTorturedFn = std::int32_t(__fastcall*)(std::uint8_t* creature, void* unused, std::uint32_t ownerTag);
		using GameTurnFn = std::uint32_t(__fastcall*)(void* world);
		std::int32_t __fastcall ManufactureWorkDetour(std::uint8_t* player, void* unused, std::int32_t amount, std::uint8_t* creature) {
			if (amount <= 0 || creature == nullptr) return originalManufactureWork(player, unused, amount, creature);
			auto* world = *reinterpret_cast<void**>(Game::Resolve(Game::Address::WorldPointer));
			const std::uint32_t perSecond = *reinterpret_cast<const std::uint32_t*>(Game::Resolve(Game::Address::TurnsPerSecond));
			if (world == nullptr || perSecond == 0) return originalManufactureWork(player, unused, amount, creature);
			const auto turnOf = reinterpret_cast<GameTurnFn>(Game::Resolve(Game::Address::WorldGameTurn));
			if (turnOf(world) % perSecond != 0) return originalManufactureWork(player, unused, amount, creature);
			const std::uint32_t work = static_cast<std::uint32_t>(amount);
			const std::uint32_t torture = *reinterpret_cast<const std::uint32_t*>(Game::Resolve(Game::Address::WorkBonusTorture));
			const std::uint32_t slap = *reinterpret_cast<const std::uint32_t*>(Game::Resolve(Game::Address::WorkBonusSlap));
			std::uint32_t bonus = 0;
			// The same sums as research (0x4C2E1A to 0x4C2ED0), 32 bit unsigned like the game's.
			if (*reinterpret_cast<const std::uint16_t*>(player + 0x20D) != 0) bonus = perSecond * (torture >> 16) * perSecond * work / 100;
			const auto tortured = reinterpret_cast<TypeTorturedFn>(Game::Resolve(Game::Address::CreatureTypeTortured));
			if (tortured(creature, nullptr, *reinterpret_cast<const std::uint16_t*>(creature + 0x28)) != 0)
				bonus += (perSecond + (torture & 0xFFFF)) * perSecond * work / 100;
			const std::uint32_t slapped = *reinterpret_cast<const std::uint32_t*>(creature + 0x4BB);
			if (slapped != 0 && turnOf(world) - slapped < perSecond * (slap >> 16))
				bonus += perSecond * (slap & 0xFFFF) * perSecond * work / 100;
			if (bonus != 0) {
				static bool logged = false;
				LogOnce(logged, "the Workshop got research's work bonus (" + std::to_string(bonus) + " on top of " + std::to_string(work) + ")");
			}
			// The Workshop keeps its work in a 16 bit count, so the sum stays within one.
			const std::uint32_t total = (std::min)(work + bonus, 0x7FFFu);
			return originalManufactureWork(player, unused, static_cast<std::int32_t>(total), creature);
		}

		// ---- Computer player gold (docs/game/game-fixes.md, "Computer player gold"). The gold search keeps the four
		// gold areas nearest the computer's rooms, but the computer only ever uses the first (+ 0x9A is never moved
		// on), so a nearest area it cannot reach (beyond water or lava with no bridge, outside its build area, behind
		// an enemy, a gem seam walled in) was tried again and again while all other gold was left. A dig to gold whose
		// plan ends short of its target now puts that area aside for GoldSetAsideTurns game turns, so the next
		// nearest comes first. With all known gold set aside the computer sees none, and the game's own
		// "no gold" step (0x4FD590: Create Gold, when it has it) runs. Game state only (the computer's own fields and
		// the game turn), cleared at each level start, so every machine decides the same.
		struct GoldSetAside {
			std::uint32_t place = 0; // x | y << 16, the area's place as the gold search gives it
			std::uint32_t untilTurn = 0;
		};
		// About two minutes at the game's usual 20 turns a second; a fixed count, so it is the same on every machine.
		constexpr std::uint32_t GoldSetAsideTurns = 2400;
		constexpr std::size_t GoldSetAsideMost = 16;
		constexpr std::size_t GoldAreaCount = 4;
		constexpr std::uintptr_t GoldAreas = 0x2E;
		constexpr std::uintptr_t GoldAreaSize = 8;
		constexpr std::uintptr_t ComputerFlags = 0;
		constexpr std::uintptr_t ComputerWorld = 0xA;
		constexpr std::uintptr_t DigTarget = 0x72;
		constexpr std::uintptr_t DigAt = 0x76;
		std::unordered_map<std::uintptr_t, std::vector<GoldSetAside>> goldSetAside;
		void ClearGoldSetAside() { goldSetAside.clear(); }
		std::uint32_t ComputerGameTurn(const std::uint8_t* computer) {
			void* world = nullptr;
			std::memcpy(&world, computer + ComputerWorld, sizeof(world));
			return reinterpret_cast<std::uint32_t(__fastcall*)(void*)>(Game::Resolve(Game::Address::WorldGameTurn))(world);
		}

		// A gold area whose place is not itself gold (a gem seam, whose tiles are impenetrable, or an odd shape): the game
		// takes the nearest tile to the area's middle that is not impenetrable, which can be on the far side of the seam
		// or more than the six rings the gold tagging (state 6) reaches, so the Imps were never sent to it. Its place is now
		// the tile beside the area (not impenetrable, inside the computer's build area) nearest to the computer's rooms,
		// an open tile before a solid one, never a wall of its own (which the dig would tag and dig out).
		constexpr std::uintptr_t ComputerPlayer = 0xE;
		constexpr std::uintptr_t BuildArea = 0x12; // min x, min y, max x, max y (32 bit each)
		constexpr std::uintptr_t RoomPlace = 0x27; // x | y << 16
		constexpr std::uintptr_t TerrainGold = 0x185;
		constexpr std::int32_t GoldSeedRings = 8;
		constexpr std::size_t GoldSeamMost = 512;
		void AimGoldArea(std::uint8_t* computer, std::uint8_t* area) {
			const auto world = Memory::Read<std::uintptr_t>(reinterpret_cast<std::uintptr_t>(computer) + ComputerWorld);
			const auto player = Memory::Read<std::uintptr_t>(reinterpret_cast<std::uintptr_t>(computer) + ComputerPlayer);
			if (world == 0 || player == 0) return;
			const auto map = world + Game::Offset::WorldMap;
			const auto width = static_cast<std::int32_t>(Memory::Read<std::uint32_t>(map + Game::Offset::MapWidth));
			const auto height = static_cast<std::int32_t>(Memory::Read<std::uint32_t>(map + Game::Offset::MapHeight));
			const auto tiles = Memory::Read<std::uintptr_t>(map + Game::Offset::MapTileArray);
			if (tiles == 0 || width <= 0 || height <= 0) return;
			const auto terrainData = reinterpret_cast<TerrainDataFn>(Memory::Read<std::uintptr_t>(Memory::Read<std::uintptr_t>(world) + Game::Offset::WorldTerrainData));
			const auto terrainAt = [&](std::int32_t x, std::int32_t y) -> const std::uint8_t* {
				const auto terrain = Memory::Read<std::uint8_t>(tiles + (static_cast<std::uintptr_t>(y) * width + x) * 16 + Game::Offset::TileTerrain);
				return terrainData(world, nullptr, terrain);
			};
			const auto onMap = [&](std::int32_t x, std::int32_t y) { return x >= 0 && y >= 0 && x < width && y < height; };
			const auto goldAt = [&](std::int32_t x, std::int32_t y) {
				const auto* data = terrainAt(x, y);
				return data != nullptr && Memory::Read<std::uint16_t>(reinterpret_cast<std::uintptr_t>(data) + TerrainGold) != 0;
			};
			std::uint16_t placeX = 0;
			std::uint16_t placeY = 0;
			std::memcpy(&placeX, area, sizeof(placeX));
			std::memcpy(&placeY, area + 2, sizeof(placeY));
			if (!onMap(placeX, placeY) || goldAt(placeX, placeY)) return;
			// The area's nearest gold tile to its place, ring by ring in a fixed order.
			std::int32_t seedX = -1;
			std::int32_t seedY = -1;
			for (std::int32_t ring = 1; ring <= GoldSeedRings && seedX < 0; ++ring) {
				for (std::int32_t dy = -ring; dy <= ring && seedX < 0; ++dy) {
					for (std::int32_t dx = -ring; dx <= ring; ++dx) {
						if ((std::max)(std::abs(dx), std::abs(dy)) != ring) continue;
						const std::int32_t x = placeX + dx;
						const std::int32_t y = placeY + dy;
						if (onMap(x, y) && goldAt(x, y)) {
							seedX = x;
							seedY = y;
							break;
						}
					}
				}
			}
			if (seedX < 0) return;
			std::int32_t minX = 0, minY = 0, maxX = 0, maxY = 0;
			std::memcpy(&minX, computer + BuildArea, 4);
			std::memcpy(&minY, computer + BuildArea + 4, 4);
			std::memcpy(&maxX, computer + BuildArea + 8, 4);
			std::memcpy(&maxY, computer + BuildArea + 12, 4);
			std::vector<std::uint32_t> rooms;
			for (auto tag = Memory::Read<std::uint16_t>(player + Game::Offset::PlayerFirstRoom); tag != 0 && rooms.size() < 512;) {
				const auto room = Memory::Read<std::uintptr_t>(Game::Resolve(Game::Address::ThingTable) + tag * sizeof(std::uint32_t));
				if (room == 0) break;
				rooms.push_back(Memory::Read<std::uint32_t>(room + RoomPlace));
				tag = Memory::Read<std::uint16_t>(room + Game::Offset::RoomNextOwned);
			}
			if (rooms.empty()) return;
			const auto playerTag = Memory::Read<std::uint16_t>(player + 4);
			// The seam: touching gold tiles from the seed (4 ways, in a fixed order).
			constexpr std::int32_t Ways[4][2] = { { 0, -1 }, { 1, 0 }, { 0, 1 }, { -1, 0 } };
			std::vector<std::uint8_t> seen(static_cast<std::size_t>(width) * height, 0);
			std::vector<std::uint32_t> seam{ static_cast<std::uint32_t>(seedX) | static_cast<std::uint32_t>(seedY) << 16 };
			seen[static_cast<std::size_t>(seedY) * width + seedX] = 1;
			std::int64_t bestDistance = INT64_MAX;
			std::uint32_t best = 0;
			for (std::size_t i = 0; i < seam.size(); ++i) {
				const std::int32_t sx = seam[i] & 0xFFFF;
				const std::int32_t sy = seam[i] >> 16;
				for (const auto& way : Ways) {
					const std::int32_t x = sx + way[0];
					const std::int32_t y = sy + way[1];
					if (!onMap(x, y) || seen[static_cast<std::size_t>(y) * width + x] != 0) continue;
					seen[static_cast<std::size_t>(y) * width + x] = 1;
					if (goldAt(x, y)) {
						if (seam.size() < GoldSeamMost) seam.push_back(static_cast<std::uint32_t>(x) | static_cast<std::uint32_t>(y) << 16);
						continue;
					}
					const auto* data = terrainAt(x, y);
					if (data == nullptr) continue;
					const auto flags = Memory::Read<std::uint8_t>(reinterpret_cast<std::uintptr_t>(data) + Game::Offset::TerrainFlags);
					if ((flags & 2) != 0 || x < minX || x > maxX || y < minY || y > maxY) continue;
					const bool solid = (flags & 1) != 0;
					const auto owner = Memory::Read<std::uint16_t>(tiles + (static_cast<std::uintptr_t>(y) * width + x) * 16 + Game::Offset::TileOwner) & 0xFFF;
					if (solid && owner == (playerTag & 0xFFF)) continue;
					// Open tiles first: a solid tile's distance counts after every open one.
					std::int64_t nearest = INT64_MAX / 4;
					for (const std::uint32_t place : rooms) {
						const std::int64_t rx = x - static_cast<std::int32_t>(place & 0xFFFF);
						const std::int64_t ry = y - static_cast<std::int32_t>(place >> 16);
						nearest = (std::min)(nearest, rx * rx + ry * ry);
					}
					if (solid) nearest += INT64_MAX / 2;
					if (nearest < bestDistance) {
						bestDistance = nearest;
						best = static_cast<std::uint32_t>(x) | static_cast<std::uint32_t>(y) << 16;
					}
				}
			}
			if (bestDistance != INT64_MAX) std::memcpy(area, &best, sizeof(best));
		}

		using GoldSearchFn = void(__fastcall*)(std::uint8_t* computer);
		GoldSearchFn originalGoldSearch = nullptr;
		void __fastcall GoldSearchDetour(std::uint8_t* computer) {
			originalGoldSearch(computer);
			for (std::size_t i = 0; i < GoldAreaCount; ++i) {
				std::uint8_t* area = computer + GoldAreas + i * GoldAreaSize;
				std::int32_t gold = 0;
				std::memcpy(&gold, area + 4, sizeof(gold));
				if (gold != 0) AimGoldArea(computer, area);
			}
			const auto found = goldSetAside.find(reinterpret_cast<std::uintptr_t>(computer));
			if (found == goldSetAside.end() || found->second.empty()) return;
			// Over, or from a later turn than this one (a saved game loaded): tried again.
			const std::uint32_t turn = ComputerGameTurn(computer);
			std::erase_if(found->second, [turn](const GoldSetAside& entry) { return turn >= entry.untilTurn || entry.untilTurn - turn > GoldSetAsideTurns; });
			std::uint8_t* areas = computer + GoldAreas;
			std::uint8_t kept[GoldAreaCount * GoldAreaSize] = {};
			std::size_t keptCount = 0;
			for (std::size_t i = 0; i < GoldAreaCount; ++i) {
				const std::uint8_t* area = areas + i * GoldAreaSize;
				std::uint32_t place = 0;
				std::int32_t gold = 0;
				std::memcpy(&place, area, sizeof(place));
				std::memcpy(&gold, area + 4, sizeof(gold));
				if (gold == 0) continue;
				const auto aside = std::find_if(found->second.begin(), found->second.end(), [place](const GoldSetAside& entry) { return entry.place == place; });
				if (aside != found->second.end()) continue;
				std::memcpy(kept + keptCount * GoldAreaSize, area, GoldAreaSize);
				++keptCount;
			}
			std::memcpy(areas, kept, sizeof(kept));
		}

		using DigPlanFn = std::uint32_t(__fastcall*)(std::uint8_t* computer, void* unused, std::uint32_t budget);
		DigPlanFn originalDigPlan = nullptr;
		std::uint32_t __fastcall DigPlanDetour(std::uint8_t* computer, void* unused, std::uint32_t budget) {
			std::uint32_t flags = 0;
			std::memcpy(&flags, computer + ComputerFlags, sizeof(flags));
			// State 7, sub state 6: the dig to gold that state 5 started.
			const bool goldDig = ((flags >> 22) & 0xF) == 7 && ((flags >> 26) & 0xF) == 6;
			std::uint32_t target = 0;
			std::memcpy(&target, computer + DigTarget, sizeof(target));
			const std::uint32_t result = originalDigPlan(computer, unused, budget);
			if (!goldDig) return result;
			std::memcpy(&flags, computer + ComputerFlags, sizeof(flags));
			const std::uint32_t state = (flags >> 22) & 0xF;
			if (state == 7) return result; // still planning
			std::uint32_t at = 0;
			std::memcpy(&at, computer + DigAt, sizeof(at));
			if (state == 6 && at == target) return result; // the plan reached the gold
			auto& aside = goldSetAside[reinterpret_cast<std::uintptr_t>(computer)];
			if (std::ranges::any_of(aside, [target](const GoldSetAside& entry) { return entry.place == target; })) return result;
			if (aside.size() >= GoldSetAsideMost) aside.erase(aside.begin());
			aside.push_back({ target, ComputerGameTurn(computer) + GoldSetAsideTurns });
			return result;
		}

		// At 0x4FC9AE (the room planner, too poor for its next room): ESI the computer player, EBX 0. With no gold known
		// it rescans and returns as the planner does when it may not dig for gold, leaving state 0, so the tick's own
		// "no gold" step can run; otherwise the game's copy of the area into the dig target goes on.
		std::uintptr_t poorDigResume = 0;
		std::uintptr_t plannerReturn = 0;
		std::uintptr_t goldSearch = 0;
		__declspec(naked) void PoorDigStub() {
			__asm {
				xor eax, eax
				mov ecx, esi
				mov al, byte ptr [esi + 0x9A]
				cmp dword ptr [esi + eax*8 + 0x32], 0
				je no_gold
				jmp dword ptr [poorDigResume]
			no_gold:
				mov ecx, esi
				call dword ptr [goldSearch]
				jmp dword ptr [plannerReturn]
			}
		}

		// ---- Computer player's room on a gem seam. Its room place search took every tile that can be dug as good, but a
		// gem tile (terrain flags 8 and 2: taggable, impenetrable) is mined for ever and never becomes floor, so the
		// build waited on it for good and the computer did nothing else. Such a tile now refuses the place.
		// At 0x501589: ECX the tile's terrain data.
		std::uintptr_t roomTileOtherTests = 0;
		std::uintptr_t roomTileGood = 0;
		std::uintptr_t roomTileBad = 0;
		__declspec(naked) void RoomTileStub() {
			__asm {
				test byte ptr [ecx + 0x17B], 8
				jz not_diggable
				test byte ptr [ecx + 0x17B], 2
				jnz never_dug
				jmp dword ptr [roomTileGood]
			never_dug:
				jmp dword ptr [roomTileBad]
			not_diggable:
				jmp dword ptr [roomTileOtherTests]
			}
		}

		// ---- Hero party spawn at the creature limit. Ported from Flame: hero_party_spawn_limit_fix.
		// When a member could not be made (the world was full), the spawn returned at once with the members made so far
		// left without their leader links or party count. It now goes on to the game's own finish code with the members
		// it has; the finish code's two uses of the leader are skipped when no leader was made.
		std::uintptr_t partyNext = 0;
		std::uintptr_t partyFinish = 0;
		std::uintptr_t partyEffectResume = 0;
		std::uintptr_t partyEffectSkip = 0;
		std::uintptr_t partyDone = 0;
		bool partyCutLogged = false;
		void __cdecl LogPartyCut(std::uint32_t party) {
			if (partyCutLogged) return;
			partyCutLogged = true;
			Logger::Debug("Game fixes: hero party " + std::to_string(party & 0xFF) + " was spawned short (no room for more creatures; first time).");
		}
		// At 0x51A274, right after the member's spawn call.
		__declspec(naked) void PartySpawnFailStub() {
			__asm {
				test eax, eax
				jz cut
				jmp dword ptr [partyNext]
			cut:
				pushad
				// The party index (first argument): [esp + 0x84] before pushad.
				push dword ptr [esp + 0xA4]
				call LogPartyCut
				add esp, 4
				popad
				jmp dword ptr [partyFinish]
			}
		}
		// At 0x51A66A: the effect at the leader, only when there is one.
		__declspec(naked) void PartyLeaderEffectStub() {
			__asm {
				mov eax, dword ptr [esp + 0x18]
				test eax, eax
				jz skip
				cmp dword ptr [esp + 0x88], 0
				je skip
				jmp dword ptr [partyEffectResume]
			skip:
				jmp dword ptr [partyEffectSkip]
			}
		}
		// At 0x51A73A: the leader's place in the party, only when there is one.
		__declspec(naked) void PartyLeaderPlaceStub() {
			__asm {
				mov eax, dword ptr [esp + 0x88]
				test eax, eax
				jz done
				mov byte ptr [eax + 0x3E1], bl
			done:
				jmp dword ptr [partyDone]
			}
		}

		// ---- Network wait: give the processor up while polling (it spun at full speed).
		using PollFn = std::uint32_t(__fastcall*)(const std::uint8_t* self, void* unused);
		PollFn originalNetworkPoll = nullptr;
		std::uint32_t __fastcall NetworkPollDetour(const std::uint8_t* self, void*) {
			SwitchToThread();
			return *reinterpret_cast<const std::uint32_t*>(self + 0xC) & 2;
		}

		// ---- The game's own debug log, which nothing shows: its lines about going out of step go into ours.
		using GameLogFn = std::int32_t(__cdecl*)(void* window, const char* format, ...);
		GameLogFn originalGameLog = nullptr;
		std::int32_t __cdecl GameLogDetour(void* window, const char* format, ...) {
			char text[256]{};
			va_list arguments;
			va_start(arguments, format);
			std::vsnprintf(text, sizeof(text), format, arguments);
			va_end(arguments);
			// "Gone Out Of Sync", "Out Of Sync", and "Need To Resync", which is all a machine the others differ from may log.
			if (std::strstr(text, "Sync") != nullptr || std::strstr(text, "Resync") != nullptr) {
				std::string line(text);
				while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
				Logger::Warning("Game: " + line);
			}
			return originalGameLog(window, "%s", text);
		}

		// ---- Modifier keys: a key let go while the game could not see the keyboard (alt-tab, Steam's overlay on
		// Shift+Tab) stayed held for it. So the game's answer only counts while Windows agrees.
		using ModifiersFn = std::uint32_t(__cdecl*)();
		ModifiersFn originalModifiers = nullptr;
		bool stuckModifierLogged = false;
		// True during level setup's choice of the first panel, which must not depend on the keys held.
		bool choosingFirstPanel = false;
		std::uint32_t __cdecl ModifiersDetour() {
			if (choosingFirstPanel) return 0;
			const std::uint32_t game = originalModifiers();
			std::uint32_t real = 0;
			if (GetAsyncKeyState(VK_SHIFT) & 0x8000) real |= 1;
			if (GetAsyncKeyState(VK_CONTROL) & 0x8000) real |= 2;
			if (GetAsyncKeyState(VK_MENU) & 0x8000) real |= 4;
			if ((game & ~real) != 0 && !stuckModifierLogged) {
				stuckModifierLogged = true;
				Logger::Debug("Game fixes: the game still saw a modifier key as held after it was let go (first time, value " + std::to_string(game & ~real) + "); ignored.");
			}
			return game & real;
		}

		// ---- Side panel: a pinned panel (Shift + click on its tab) shares the panel's space with every other panel
		// chosen. Each level starts with Creatures alone, whatever was pinned before.
		using PanelTabClickFn = void(__cdecl*)(std::int32_t button, std::int32_t panel, std::uint8_t* interfaceObject);
		PanelTabClickFn originalPanelTabClick = nullptr;
		constexpr std::uintptr_t PinnedPanelCount = 0x5F;
		constexpr std::size_t PanelCount = 4;
		void __cdecl PanelTabClickDetour(std::int32_t button, std::int32_t panel, std::uint8_t* interfaceObject) {
			if (LevelEditor::OnTabClick(button, panel, interfaceObject)) return;
			if (button != 0) return originalPanelTabClick(button, panel, interfaceObject);
			// The count, then one place in the pinned order per panel.
			std::memset(interfaceObject + PinnedPanelCount, 0, PanelCount + 1);
			choosingFirstPanel = true;
			originalPanelTabClick(button, panel, interfaceObject);
			choosingFirstPanel = false;
		}

		// ---- Room objects (Hatchery pens and the like): a room's objects are placed again for the whole room on every change,
		// each on the first tile of the room's chain that fits, the chain being in the order its tiles were built. A Hatchery wants
		// one pen per 6 tiles, on middle tiles at least 1.7 tiles apart, so the order decides how many fit: a 5x5 built in one
		// drag gets 4, one built in strips or grown from a smaller room 2 or 3. The chain is put in row order (top to bottom,
		// left to right, as one drag builds it) before the game places them, so a room gets the same objects however it was
		// built. Every player runs this the same way, so multiplayer stays in step.
		using PlaceObjectsFn = void(__fastcall*)(std::uint8_t* rooms, void* unused, std::uint8_t* room);
		using TileAtFn = std::uint8_t*(__fastcall*)(void* world, void* unused, std::int32_t x, std::int32_t y);
		PlaceObjectsFn originalPlaceObjects = nullptr;
		bool PlacesByChain(std::uint8_t type) {
			switch (type) {
				case 4: case 9: case 10: case 11: case 13: case 14: case 15: case 26: return true;
				default: return false;
			}
		}
		void PutChainInRowOrder(std::uint8_t* rooms, std::uint8_t* room) {
			auto* world = *reinterpret_cast<std::uint8_t**>(rooms + 6);
			if (world == nullptr) return;
			const auto tileAt = reinterpret_cast<TileAtFn>((*reinterpret_cast<std::uintptr_t**>(world))[Game::Offset::WorldTileAt / sizeof(std::uintptr_t)]);
			std::vector<std::pair<std::uint8_t, std::uint8_t>> tiles;
			std::uint8_t x = room[Game::Offset::RoomFirstTile];
			std::uint8_t y = room[Game::Offset::RoomFirstTile + 1];
			// Places are bytes, so a chain longer than this is a loop.
			constexpr std::size_t MostTiles = 256 * 256;
			while ((x != 0 || y != 0) && tiles.size() < MostTiles) {
				const auto* tile = tileAt(world, nullptr, x, y);
				if (tile == nullptr) return;
				tiles.push_back({ x, y });
				x = tile[Game::Offset::TileNextInRoom];
				y = tile[Game::Offset::TileNextInRoom + 1];
			}
			if (tiles.size() < 2 || tiles.size() >= MostTiles) return;
			std::sort(tiles.begin(), tiles.end(), [](const auto& a, const auto& b) { return a.second != b.second ? a.second < b.second : a.first < b.first; });
			for (std::size_t i = 0; i < tiles.size(); ++i) {
				auto* tile = tileAt(world, nullptr, tiles[i].first, tiles[i].second);
				const bool last = i + 1 == tiles.size();
				tile[Game::Offset::TileNextInRoom] = last ? std::uint8_t{ 0 } : tiles[i + 1].first;
				tile[Game::Offset::TileNextInRoom + 1] = last ? std::uint8_t{ 0 } : tiles[i + 1].second;
			}
			room[Game::Offset::RoomFirstTile] = tiles.front().first;
			room[Game::Offset::RoomFirstTile + 1] = tiles.front().second;
			room[Game::Offset::RoomLastTile] = tiles.back().first;
			room[Game::Offset::RoomLastTile + 1] = tiles.back().second;
		}
		void __fastcall PlaceObjectsDetour(std::uint8_t* rooms, void* unused, std::uint8_t* room) {
			if (rooms != nullptr && room != nullptr && PlacesByChain(RoomRegistry::BehavesAs(room[Game::Offset::RoomType]))) PutChainInRowOrder(rooms, room);
			originalPlaceObjects(rooms, unused, room);
		}

		// ---- Chickens hatching outside the Hatchery: an egg about to hatch is thrown off its pen (the pen's facing, give or
		// take a random turn) and the chicken comes out wherever the egg stops rolling, so an egg that bounced out of the
		// room (a small or narrow Hatchery, a pen near its edge) gave a chicken outside it. Now the egg stops at the room's
		// edge: on every turn of its own state (0x18, while it sits and while it rolls) an egg that has left the Hatchery
		// tiles of its owner is put back on the nearest point inside them and loses its speed across (its upward speed is
		// kept, so it still drops), and the game then hatches it there. Its hatching (state 0x20) checks the same once more.
		// Only game state is read and the tiles are searched in a fixed order, so every machine moves it the same way.
		using EggStateFn = std::int32_t(__fastcall*)(std::uint8_t* egg);
		using SetPositionFn = void(__fastcall*)(std::uint8_t* thing, void* unused, std::int32_t* position);
		using FloorHeightFn = std::int32_t(__fastcall*)(std::uint8_t* tile, void* unused, std::int32_t* position);
		using MapSizeFn = std::int32_t(__fastcall*)(void* world);
		EggStateFn originalEggTick = nullptr;
		EggStateFn originalEggHatch = nullptr;
		bool eggStoppedLogged = false;
		bool eggLostLogged = false;
		// How far (in tiles, each way) a stray egg looks for its Hatchery. The throw carries an egg a tile or two.
		constexpr std::int32_t EggSearchTiles = 5;
		constexpr std::int32_t TileShift = 12;
		constexpr std::int32_t TileSize = 1 << TileShift;
		// How far inside the room's edge a stopped egg is kept (an eighth of a tile), so it is plainly on the room's tile.
		constexpr std::int32_t EggEdgeMargin = 0x200;
		bool IsEgg(const std::uint8_t* thing) {
			return thing != nullptr && thingTable != 0
				&& *reinterpret_cast<const std::int32_t*>(thing + Game::Offset::ThingKind) == Game::Offset::ObjectsList
				&& thing[Game::Offset::ObjectType] == Game::ObjectEgg;
		}
		bool IsOwnHatchery(const std::uint8_t* tile, std::uint16_t owner) {
			if (tile == nullptr) return false;
			const auto roomTag = *reinterpret_cast<const std::uint16_t*>(tile + Game::Offset::TileRoom) & Game::TagMask;
			if (roomTag == 0) return false;
			if ((*reinterpret_cast<const std::uint16_t*>(tile + Game::Offset::TileOwner) & Game::TagMask) != owner) return false;
			const auto* room = reinterpret_cast<std::uint8_t* const*>(thingTable)[roomTag];
			return room != nullptr && RoomRegistry::BehavesAs(room[Game::Offset::RoomType]) == Game::Room::Hatchery;
		}
		void KeepEggInHatchery(std::uint8_t* egg) {
			auto* world = Memory::Read<std::uint8_t*>(Game::Resolve(Game::Address::WorldPointer));
			if (world == nullptr) return;
			const auto* vtable = *reinterpret_cast<std::uintptr_t**>(world);
			const auto tileAt = reinterpret_cast<TileAtFn>(vtable[Game::Offset::WorldTileAt / sizeof(std::uintptr_t)]);
			const auto width = reinterpret_cast<MapSizeFn>(vtable[Game::Offset::WorldMapWidth / sizeof(std::uintptr_t)])(world);
			const auto height = reinterpret_cast<MapSizeFn>(vtable[Game::Offset::WorldMapHeight / sizeof(std::uintptr_t)])(world);
			const auto owner = static_cast<std::uint16_t>(*reinterpret_cast<const std::uint16_t*>(egg + Game::Offset::ThingOwnerTag) & Game::TagMask);
			const auto x = *reinterpret_cast<const std::int32_t*>(egg + Game::Offset::ThingPositionX);
			const auto y = *reinterpret_cast<const std::int32_t*>(egg + Game::Offset::ThingPositionY);
			const auto z = *reinterpret_cast<const std::int32_t*>(egg + Game::Offset::ThingPositionZ);
			const auto tileX = x >> TileShift;
			const auto tileY = y >> TileShift;
			const auto inMap = [&](std::int32_t tx, std::int32_t ty) { return tx >= 0 && ty >= 0 && tx < width && ty < height; };
			if (inMap(tileX, tileY) && IsOwnHatchery(tileAt(world, nullptr, tileX, tileY), owner)) return;

			// The nearest point of the nearest Hatchery tile: the egg's place pulled inside that tile (less the margin), which
			// is on the room's edge for the tiles beside where it left.
			std::uint8_t* bestTile = nullptr;
			std::int32_t bestX = 0;
			std::int32_t bestY = 0;
			std::int64_t bestDistance = 0;
			for (auto ty = tileY - EggSearchTiles; ty <= tileY + EggSearchTiles; ++ty) {
				for (auto tx = tileX - EggSearchTiles; tx <= tileX + EggSearchTiles; ++tx) {
					if (!inMap(tx, ty)) continue;
					auto* tile = tileAt(world, nullptr, tx, ty);
					if (!IsOwnHatchery(tile, owner)) continue;
					const std::int32_t pointX = std::clamp(x, (tx << TileShift) + EggEdgeMargin, (tx << TileShift) + TileSize - 1 - EggEdgeMargin);
					const std::int32_t pointY = std::clamp(y, (ty << TileShift) + EggEdgeMargin, (ty << TileShift) + TileSize - 1 - EggEdgeMargin);
					const std::int64_t dx = pointX - x;
					const std::int64_t dy = pointY - y;
					const auto distance = dx * dx + dy * dy;
					// Strictly nearer only: on a tie the first in row order wins, the same on every machine.
					if (bestTile == nullptr || distance < bestDistance) {
						bestTile = tile;
						bestX = pointX;
						bestY = pointY;
						bestDistance = distance;
					}
				}
			}
			if (bestTile == nullptr) {
				// No Hatchery of its owner nearby (sold while the egg rolled): the game's own way, a chicken where it lies.
				if (!eggLostLogged) {
					eggLostLogged = true;
					Logger::Debug("Game fixes: an egg left its Hatchery with none of its owner's nearby; left where it was (first time).");
				}
				return;
			}
			std::int32_t position[3] = { bestX, bestY, z };
			const auto floor = reinterpret_cast<FloorHeightFn>(Game::Resolve(Game::Address::TileFloorHeight))(bestTile, nullptr, position);
			if (position[2] < floor) position[2] = floor;
			reinterpret_cast<SetPositionFn>(Game::Resolve(Game::Address::ThingSetPosition))(egg, nullptr, position);
			// Stopped across; the game's own check (speed below 0x1000) then hatches it on its next turn.
			*reinterpret_cast<std::int32_t*>(egg + Game::Offset::ThingVelocityX) = 0;
			*reinterpret_cast<std::int32_t*>(egg + Game::Offset::ThingVelocityY) = 0;
			if (!eggStoppedLogged) {
				eggStoppedLogged = true;
				Logger::Debug("Game fixes: an egg rolling out of its Hatchery was stopped at the room's edge (first time).");
			}
		}
		std::int32_t __fastcall EggTickDetour(std::uint8_t* egg) {
			const bool isEgg = IsEgg(egg);
			const auto result = originalEggTick(egg);
			// 0: the game removed the egg (it was not on a pen).
			if (result != 0 && isEgg) KeepEggInHatchery(egg);
			return result;
		}
		std::int32_t __fastcall EggHatchDetour(std::uint8_t* egg) {
			if (IsEgg(egg)) KeepEggInHatchery(egg);
			return originalEggHatch(egg);
		}

		// ---- Chickens walking out of the Hatchery: a chicken's wander state turns it at random and checks the room only
		// when its walk ends, so it walked off the Hatchery's edge. Now a chicken that starts its turn on a Hatchery tile of
		// its owner and would end it off one is put back where it was, stopped across and turned round, so it walks back
		// in. Chickens already outside (dropped there by the hand, or a Hatchery sold) are left alone. Only game state is
		// read, so every machine does the same.
		using ObjectTurnFn = std::int32_t(__fastcall*)(std::uint8_t* object);
		ObjectTurnFn originalObjectTurn = nullptr;
		bool chickenKeptLogged = false;
		// Half of a full turn (0x800).
		constexpr std::uint16_t HalfTurn = 0x400;
		bool OnOwnHatchery(const std::uint8_t* thing) {
			auto* world = Memory::Read<std::uint8_t*>(Game::Resolve(Game::Address::WorldPointer));
			if (world == nullptr) return false;
			const auto* vtable = *reinterpret_cast<std::uintptr_t**>(world);
			const auto tileAt = reinterpret_cast<TileAtFn>(vtable[Game::Offset::WorldTileAt / sizeof(std::uintptr_t)]);
			const auto width = reinterpret_cast<MapSizeFn>(vtable[Game::Offset::WorldMapWidth / sizeof(std::uintptr_t)])(world);
			const auto height = reinterpret_cast<MapSizeFn>(vtable[Game::Offset::WorldMapHeight / sizeof(std::uintptr_t)])(world);
			const auto tileX = *reinterpret_cast<const std::int32_t*>(thing + Game::Offset::ThingPositionX) >> TileShift;
			const auto tileY = *reinterpret_cast<const std::int32_t*>(thing + Game::Offset::ThingPositionY) >> TileShift;
			if (tileX < 0 || tileY < 0 || tileX >= width || tileY >= height) return false;
			const auto owner = static_cast<std::uint16_t>(*reinterpret_cast<const std::uint16_t*>(thing + Game::Offset::ThingOwnerTag) & Game::TagMask);
			return IsOwnHatchery(tileAt(world, nullptr, tileX, tileY), owner);
		}
		bool IsChicken(const std::uint8_t* thing) {
			return thing != nullptr && thingTable != 0
				&& *reinterpret_cast<const std::int32_t*>(thing + Game::Offset::ThingKind) == Game::Offset::ObjectsList
				&& thing[Game::Offset::ObjectType] == Game::ObjectChicken;
		}
		std::int32_t __fastcall ObjectTurnDetour(std::uint8_t* object) {
			if (!IsChicken(object) || !OnOwnHatchery(object)) return originalObjectTurn(object);
			std::int32_t before[3] = {
				*reinterpret_cast<const std::int32_t*>(object + Game::Offset::ThingPositionX),
				*reinterpret_cast<const std::int32_t*>(object + Game::Offset::ThingPositionY),
				*reinterpret_cast<const std::int32_t*>(object + Game::Offset::ThingPositionZ) };
			const auto result = originalObjectTurn(object);
			// Still the same chicken (its turn may have removed it: eaten, or turned into something else).
			if (!IsChicken(object) || OnOwnHatchery(object)) return result;
			before[2] = *reinterpret_cast<const std::int32_t*>(object + Game::Offset::ThingPositionZ);
			reinterpret_cast<SetPositionFn>(Game::Resolve(Game::Address::ThingSetPosition))(object, nullptr, before);
			*reinterpret_cast<std::int32_t*>(object + Game::Offset::ThingVelocityX) = 0;
			*reinterpret_cast<std::int32_t*>(object + Game::Offset::ThingVelocityY) = 0;
			auto& heading = *reinterpret_cast<std::uint16_t*>(object + Game::Offset::ThingHeading);
			heading = static_cast<std::uint16_t>((heading + HalfTurn) & 0x7FF);
			if (!chickenKeptLogged) {
				chickenKeptLogged = true;
				Logger::Debug("Game fixes: a chicken walking out of its Hatchery was turned back (first time).");
			}
			return result;
		}

		// ---- Crash drawing the thing lit up under the hand when it is gone: a level loaded while another runs (the level editor's
		// Test, a restart) kept the last one's tag for a frame, by then an empty place or a creature without a picture yet. Such a
		// tag counts as none. Only drawing.
		bool __cdecl LitThingDrawable(std::uint32_t tag) {
			if (tag == 0 || *reinterpret_cast<const std::uint8_t*>(Game::Resolve(Game::Address::ThingInUse) + tag) == 0) return false;
			const auto* thing = reinterpret_cast<const std::uint8_t* const*>(Game::Resolve(Game::Address::ThingTable))[tag];
			return thing != nullptr && *reinterpret_cast<const std::uint32_t*>(thing + Game::Offset::ThingPicture) != 0;
		}
		// In place of the two instructions at DrawLitThing. The second one's [esp + 0x9C], past this call's return address.
		__declspec(naked) void LitThingStub() {
			__asm {
				mov bx, word ptr [esi + 0x34]
				pushad
				movzx eax, bx
				push eax
				call LitThingDrawable
				add esp, 4
				test al, al
				popad
				jnz drawable
				xor ebx, ebx
			drawable:
				mov dword ptr [esp + 0xA0], 4
				ret
			}
		}
		bool FixLitThing() {
			const auto site = Game::Resolve(Game::Address::DrawLitThing);
			if (!Memory::Matches(site, { 0x66, 0x8B, 0x5E, 0x34, 0xC7, 0x84, 0x24, 0x9C, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00 })) return false;
			if (!Memory::WriteCall(site, reinterpret_cast<const void*>(&LitThingStub))) return false;
			Memory::Patch(site + 5, std::vector<std::uint8_t>(10, 0x90));
			return true;
		}

		// ---- The Warlock's bed never lit up (aimed at while possessing the Warlock). The game draws a lit thing's highlight as a second
		// pass over its mesh, but leaves out parts with a see-through material unless told otherwise, which it is only for one door and
		// one trap type. The Warlock's chair is the one bed made of such parts alone, so nothing was left to light. Only drawing.
		const std::uint32_t* litThingLook = nullptr;
		bool __cdecl LightsSeeThroughParts(const std::uint8_t* thing) {
			return *reinterpret_cast<const std::int32_t*>(thing + Game::Offset::ThingKind) == Game::Offset::ObjectsList
				&& thing[Game::Offset::ObjectType] == Game::ObjectWarlockBed;
		}
		// In place of the instruction at DrawLitThingLook.
		__declspec(naked) void LitThingLookStub() {
			__asm {
				push ecx
				push edx
				push edi
				call LightsSeeThroughParts
				add esp, 4
				pop edx
				pop ecx
				test al, al
				jz asBefore
				mov ecx, 1
			asBefore:
				mov eax, litThingLook
				mov eax, dword ptr [eax]
				ret
			}
		}
		bool FixWarlockBedHighlight() {
			const auto site = Game::Resolve(Game::Address::DrawLitThingLook);
			// mov eax, [look]; add edi, 0x44; push ecx; push ebp; push eax; mov ecx, edi [verified in the assembly at 0x43BF1F].
			if (!Memory::Matches(site, { 0xA1 }) || !Memory::Matches(site + 5, { 0x83, 0xC7, 0x44, 0x51, 0x55, 0x50, 0x8B, 0xCF })) return false;
			litThingLook = Memory::Read<const std::uint32_t*>(site + 1);
			return Memory::WriteCall(site, reinterpret_cast<const void*>(&LitThingLookStub));
		}

		// ---- Videos frozen after switching away: while a video plays, the game swapped it between playing and paused on
		// every focus event, whichever way the focus went. One switch away and back sends three of each (WM_NCACTIVATE,
		// WM_ACTIVATE, WM_ACTIVATEAPP), but not always (minimizing and restoring, clicking back in), and background running
		// hands the held focus-loss ones over only when focus comes back. An odd count left the video paused on its last
		// frame, sound stopped, for good. Now focus coming plays it and focus lost pauses it, only when it is not so
		// already; any other event goes to the game's own handler.
		using VideoFocusFn = void(__cdecl*)(std::int32_t event, std::int32_t, std::int32_t, std::int32_t context);
		VideoFocusFn originalVideoFocus = nullptr;
		constexpr std::int32_t FocusComing = 0;
		constexpr std::int32_t FocusLost = 1;
		constexpr std::uintptr_t VideoPlayerState = 0x9C;
		constexpr std::int32_t VideoPlaying = 3;
		constexpr std::int32_t VideoPaused = 4;
		bool videoFixLogged = false;
		void __cdecl VideoFocusDetour(std::int32_t event, std::int32_t a, std::int32_t b, std::int32_t context) {
			if (event != FocusComing && event != FocusLost) {
				originalVideoFocus(event, a, b, context);
				return;
			}
			auto* player = Memory::Read<std::uint8_t*>(Game::Resolve(Game::Address::VideoPlayer));
			if (player == nullptr) return;
			const auto state = *reinterpret_cast<volatile const std::int32_t*>(player + VideoPlayerState);
			const std::int32_t wanted = event == FocusComing ? VideoPlaying : VideoPaused;
			// Only between playing and paused (not a video that is starting or done).
			if (state == wanted || (state != VideoPlaying && state != VideoPaused)) return;
			reinterpret_cast<std::int32_t(__cdecl*)(std::uint8_t*)>(Game::Resolve(Game::Address::VideoTogglePause))(player);
			if (!videoFixLogged && event == FocusComing) {
				videoFixLogged = true;
				Logger::Debug("Game fixes: a video paused while the game was away plays again (first time).");
			}
		}
	}

	void GameFixes::OnWindowActivated() {
		// Keys let go while another program had the keyboard never reached the game, so they stayed down for it (a key
		// held for alt-tab, Steam's overlay). The game reads its key state again as keys come in, so it is cleared here.
		const auto input = Game::Resolve(Game::Address::InputSystem);
		auto* state = Memory::Read<std::uint8_t*>(input + Game::Offset::InputKeyState);
		if (state == nullptr) return;
		constexpr std::size_t KeyCount = 256;
		std::memset(state + Game::Offset::KeyStateKeys, 0, KeyCount);
	}

	// Ported from Flame: fix_close_window. Closing the window during a game set the game's quit flag (its window procedure,
	// 0x5B5070, on WM_CLOSE), so it dropped out mid-level without its own exit. During a game it now sends the action the
	// in-game "exit to Windows" confirmation sends (0x4205B0): kind 0x7D with this player's tag, through the interface.
	bool GameFixes::OnWindowClose() {
		if (!closeFixReady) return false;
		auto* playerInterface = reinterpret_cast<std::uint8_t*>(Game::Resolve(Game::Address::PlayerInterface));
		// The interface's game session (+ 4): set only while a game is running.
		if (Memory::Read<void*>(reinterpret_cast<std::uintptr_t>(playerInterface) + Game::Offset::InterfaceSession) == nullptr) return false;
		std::uint8_t action[ActionBytes]{};
		*reinterpret_cast<std::int32_t*>(action + Game::Offset::ActionKind) = Game::ActionExitToWindows;
		*reinterpret_cast<std::uint16_t*>(action + Game::Offset::ActionPlayer) = *reinterpret_cast<const std::uint16_t*>(playerInterface + Game::Offset::InterfacePlayerTag);
		const auto push = reinterpret_cast<std::int32_t(__fastcall*)(void* playerInterface, void* unused, const std::uint8_t* action)>(
			Game::Resolve(Game::Address::InterfacePushAction));
		push(playerInterface, nullptr, action);
		Logger::Info("Game fixes: the window was closed during a game; the game's own exit was used.");
		return true;
	}

	void GameFixes::BeforeGameStarts() {
		// The C runtime's exit function list: 32 entries overflowed (128 now). It is made by the game's start-up code,
		// so only a runtime loaded with the game can change it.
		const auto push = Game::Resolve(Game::Address::ExitListSizePush);
		if (Memory::Matches(push, { 0x68, 0x80, 0x00, 0x00, 0x00 })) {
			Memory::Patch(push, { 0x68, 0x00, 0x02, 0x00, 0x00 });
			exitListGrown = true;
		}
	}

	void GameFixes::Install() {
		if (!exitListGrown) Logger::Debug("Game fixes: the exit function list keeps its size (KeeperForge2 started after the game).");

		// "mov eax, [esp+4]; test eax, eax; jnz +1; ret; push eax; call malloc"
		Report("allocator spare bytes (pixel converter reading past a row)", Hook(Game::Resolve(Game::Address::GameAlloc),
			{ 0x8B, 0x44, 0x24, 0x04, 0x85, 0xC0, 0x75, 0x01, 0xC3, 0x50, 0xE8 },
			reinterpret_cast<void*>(&GameAllocDetour), reinterpret_cast<void**>(&originalGameAlloc)));

		Report("workshop build time", Hook(Game::Resolve(Game::Address::ManufactureDone), { 0x8A, 0x81, 0x03, 0x08, 0x00, 0x00, 0x84, 0xC0, 0x74, 0x0E, 0x66, 0x8B, 0x44, 0x24, 0x04, 0x66, 0x3B, 0x01 },
			reinterpret_cast<void*>(&ManufactureDoneDetour), reinterpret_cast<void**>(&originalManufactureDone))
			&& Hook(Game::Resolve(Game::Address::ManufacturePercent), { 0x8A, 0x81, 0x03, 0x08, 0x00, 0x00, 0x84, 0xC0, 0x74, 0x1F, 0x8B, 0x44, 0x24, 0x04 },
			reinterpret_cast<void*>(&ManufacturePercentDetour), reinterpret_cast<void**>(&originalManufacturePercent)));

		// Computer player: drop creatures onto its own tiles under threat (jz -> jnz).
		const auto threatJump = Game::Resolve(Game::Address::ThreatDropOwnTileJump);
		const bool threat = Memory::Matches(threatJump - 10, { 0x81, 0xE1, 0xFF, 0x0F, 0x00, 0x00, 0x66, 0x3B, 0x4A, 0x04, 0x0F, 0x84 });
		if (threat) Memory::Patch(threatJump + 1, { 0x85 });
		Report("computer player threat response", threat);
		Report("computer player threat total (16 bit overflow)", InstallThreatClamp());
		threatPickNext = Game::Resolve(Game::Address::ThreatPickNext);
		threatPicked = Game::Resolve(Game::Address::ThreatPicked);
		threatPickOwned = Game::Resolve(Game::Address::ThreatPickOwned);
		threatPickNotOwned = Game::Resolve(Game::Address::ThreatPickNotOwned);
		const auto threatPickLast = Game::Resolve(Game::Address::ThreatPickLastTest);
		const auto threatPickOwnedTest = Game::Resolve(Game::Address::ThreatPickOwnedTest);
		// "test byte [eax+0x686], 1; jz +0x15" and "test eax, eax; jz 0x4FE914".
		const bool threatPick = Memory::Matches(threatPickLast, { 0xF6, 0x80, 0x86, 0x06, 0x00, 0x00, 0x01, 0x74, 0x15 })
			&& Memory::Matches(threatPickOwnedTest, { 0x85, 0xC0, 0x0F, 0x84, 0xC8, 0x03, 0x00, 0x00 })
			&& Memory::WriteJump(threatPickOwnedTest, reinterpret_cast<const void*>(&ThreatPickOwnedStub), 8)
			&& Memory::WriteJump(threatPickLast, reinterpret_cast<const void*>(&ThreatPickStub), 9);
		Report("computer player stuck on one creature", threatPick);
		// The same in the pull back half (Flame issue 99): "cmp dword [edi+0x25E], 0x4C; jnz +0x15" and
		// "test eax, eax; jz 0x4FE2E7".
		threatPullNext = Game::Resolve(Game::Address::ThreatPullNext);
		threatPullPicked = Game::Resolve(Game::Address::ThreatPullPicked);
		threatPullOwned = Game::Resolve(Game::Address::ThreatPullOwned);
		threatPullNotOwned = Game::Resolve(Game::Address::ThreatPullNotOwned);
		const auto threatPullLast = Game::Resolve(Game::Address::ThreatPullLastTest);
		const auto threatPullOwnedTest = Game::Resolve(Game::Address::ThreatPullOwnedTest);
		const bool threatPull = Memory::Matches(threatPullLast, { 0x83, 0xBF, 0x5E, 0x02, 0x00, 0x00, 0x4C, 0x75, 0x15 })
			&& Memory::Matches(threatPullOwnedTest, { 0x85, 0xC0, 0x0F, 0x84, 0xEE, 0x00, 0x00, 0x00 })
			&& Memory::WriteJump(threatPullOwnedTest, reinterpret_cast<const void*>(&ThreatPullOwnedStub), 8)
			&& Memory::WriteJump(threatPullLast, reinterpret_cast<const void*>(&ThreatPullStub), 9);
		Report("computer player stuck pulling back one creature", threatPull);
		// "mov eax, fs:[0]; push -1; push 0x64D148; push eax".
		const bool responseWatch = Hook(Game::Resolve(Game::Address::ComputerPlayerTick),
			{ 0x64, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x6A, 0xFF, 0x68 },
			reinterpret_cast<void*>(&ComputerTickDetour), reinterpret_cast<void**>(&originalComputerTick));
		Report("computer player frozen by one threat response", responseWatch);
		// Heart defense, knocked out enemies and prisoners (ComputerKeepers): its parts run from the tick hook above.
		if (responseWatch) ComputerKeepers::Install();
		else Logger::Warning("Game fixes: computer keepers' heart defense and prisoner handling are off (the computer's tick is not hooked).");
		// Computer player training: "jc 0x4FF86B".
		{
			trainToPit = Game::Resolve(Game::Address::ComputerTrainToPit);
			trainToRoom = Game::Resolve(Game::Address::ComputerTrainToRoom);
			trainNext = Game::Resolve(Game::Address::ComputerTrainNext);
			trainingLevelCap = Game::Resolve(Game::Address::TrainingLevelCap);
			const auto test = Game::Resolve(Game::Address::ComputerTrainPitTest);
			Report("computer player training past the cap", Memory::Matches(test, { 0x0F, 0x82, 0x5C, 0x01, 0x00, 0x00 })
				&& Memory::WriteJump(test, reinterpret_cast<const void*>(&ComputerTrainStub), 6));
		}
		// Wall repair task never removed (Flame issue 91): "cmp byte [esp+0x1C], 6" becomes "..., 0x10".
		{
			const auto test = Game::Resolve(Game::Address::RepairTaskKindTest);
			const bool repair = Memory::Matches(test, { 0x80, 0x7C, 0x24, 0x1C, 0x06 });
			if (repair) Memory::Patch(test + 4, { 0x10 });
			Report("wall repair task left behind", repair);
		}
		// Computer player work rooms: "call 0x4C6460" (E8 rel32) at 0x4F9948 now calls ours.
		{
			const auto call = Game::Resolve(Game::Address::ComputerWorkRoomCall);
			const auto target = Game::Resolve(Game::Address::PlayerFirstRoomOfType);
			const auto rel = static_cast<std::uint32_t>(target - (call + 5));
			const bool matches = Memory::Matches(call, { 0xE8, static_cast<std::uint8_t>(rel), static_cast<std::uint8_t>(rel >> 8),
				static_cast<std::uint8_t>(rel >> 16), static_cast<std::uint8_t>(rel >> 24) });
			if (matches) {
				const auto ours = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&ComputerWorkRoomStub) - (call + 5));
				Memory::Patch(call, { 0xE8, static_cast<std::uint8_t>(ours), static_cast<std::uint8_t>(ours >> 8),
					static_cast<std::uint8_t>(ours >> 16), static_cast<std::uint8_t>(ours >> 24) });
			}
			Report("computer player dropping creatures into rooms with no work", matches);
		}
		// Computer player rebuilds lost rooms: both "call 0x4C6460" in 0x4F93B0 call ours (same convention, fastcall-shaped).
		{
			const auto target = Game::Resolve(Game::Address::PlayerFirstRoomOfType);
			bool all = true;
			for (const auto address : { Game::Address::NextRoomHasCall, Game::Address::NextRoomHasCall2 }) {
				const auto call = Game::Resolve(address);
				const auto rel = static_cast<std::uint32_t>(target - (call + 5));
				all = all && Memory::Matches(call, { 0xE8, static_cast<std::uint8_t>(rel), static_cast<std::uint8_t>(rel >> 8),
					static_cast<std::uint8_t>(rel >> 16), static_cast<std::uint8_t>(rel >> 24) });
			}
			if (all) {
				for (const auto address : { Game::Address::NextRoomHasCall, Game::Address::NextRoomHasCall2 }) {
					const auto call = Game::Resolve(address);
					const auto detour = address == Game::Address::NextRoomHasCall ? reinterpret_cast<std::uintptr_t>(&NextRoomHasAvailable)
						: reinterpret_cast<std::uintptr_t>(&NextRoomHas);
					const auto ours = static_cast<std::uint32_t>(detour - (call + 5));
					Memory::Patch(call, { 0xE8, static_cast<std::uint8_t>(ours), static_cast<std::uint8_t>(ours >> 8),
						static_cast<std::uint8_t>(ours >> 16), static_cast<std::uint8_t>(ours >> 24) });
				}
			}
			Report("computer player rebuilding lost rooms", all);
		}
		// Computer player digs to neutral rooms: "call 0x4C61C0" at 0x4FCC12 (the Hero Portal lookup) calls our stub.
		{
			const auto call = Game::Resolve(Game::Address::NeutralHeroPortalCall);
			const auto rel = static_cast<std::uint32_t>(Game::Resolve(Game::Address::NearestRoomOfType) - (call + 5));
			const bool matches = Memory::Matches(call - 4, { 0x6A, 0x19, 0x8B, 0xCB, 0xE8, static_cast<std::uint8_t>(rel), static_cast<std::uint8_t>(rel >> 8),
				static_cast<std::uint8_t>(rel >> 16), static_cast<std::uint8_t>(rel >> 24) });
			if (matches) {
				const auto ours = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&NeutralRoomStub) - (call + 5));
				Memory::Patch(call, { 0xE8, static_cast<std::uint8_t>(ours), static_cast<std::uint8_t>(ours >> 8),
					static_cast<std::uint8_t>(ours >> 16), static_cast<std::uint8_t>(ours >> 24) });
				SessionOptions::OnLevelStart([] { neutralTargets.clear(); });
			}
			Report("computer player digging to neutral rooms", matches);
		}
		// Captured rooms sold for gold: both "call 0x4C5C30" of a captured room tile call ours (same convention).
		{
			const auto target = Game::Resolve(Game::Address::PlayerAddRoomTile);
			bool all = true;
			for (const auto address : { Game::Address::CaptureAddTileCall, Game::Address::CaptureAddTileCall2 }) {
				const auto call = Game::Resolve(address);
				const auto rel = static_cast<std::uint32_t>(target - (call + 5));
				all = all && Memory::Matches(call, { 0xE8, static_cast<std::uint8_t>(rel), static_cast<std::uint8_t>(rel >> 8),
					static_cast<std::uint8_t>(rel >> 16), static_cast<std::uint8_t>(rel >> 24) });
			}
			if (all) {
				for (const auto address : { Game::Address::CaptureAddTileCall, Game::Address::CaptureAddTileCall2 }) {
					const auto call = Game::Resolve(address);
					const auto ours = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&CapturedRoomTile) - (call + 5));
					Memory::Patch(call, { 0xE8, static_cast<std::uint8_t>(ours), static_cast<std::uint8_t>(ours >> 8),
						static_cast<std::uint8_t>(ours >> 16), static_cast<std::uint8_t>(ours >> 24) });
				}
			}
			Report("computer player selling captured rooms", all);
		}
		// Traps as obstacles (Flame issue 80): "test al, al; jz" (the possession test) at 0x4D1447 loses its jump, so a
		// trap with trap flag 0x10000 is steered around whether or not anyone possesses.
		{
			const auto test = Game::Resolve(Game::Address::TrapObstaclePossessTest);
			const bool traps = Memory::Matches(test, { 0x84, 0xC0, 0x74, 0x6B });
			if (traps) Memory::Patch(test + 2, { 0x90, 0x90 });
			Report("traps' obstacle setting", traps);
		}
		// Imprison mark: "sub esp, 0xC; push ebx; mov ebx, [esp + 0x14]".
		Report("imprison mark after a change of owner", Hook(Game::Resolve(Game::Address::CreatureSetOwner), { 0x83, 0xEC, 0x0C, 0x53, 0x8B, 0x5C, 0x24, 0x14 },
			reinterpret_cast<void*>(&SetOwnerDetour), reinterpret_cast<void**>(&originalSetOwner)));
		// Workshop work bonuses: "sub esp, 0x14; push ebx; push ebp; push esi; mov esi, ecx".
		Report("workshop work bonuses", Hook(Game::Resolve(Game::Address::PlayerManufactureWork), { 0x83, 0xEC, 0x14, 0x53, 0x55, 0x56, 0x8B, 0xF1 },
			reinterpret_cast<void*>(&ManufactureWorkDetour), reinterpret_cast<void**>(&originalManufactureWork)));
		// Game speed (Flame issue 86): the speed keys reach 2 to 16 as the options and level start do, not 4 to 15 only.
		// "cmp eax, 4; jc +0x33; cmp eax, 0xF; ja +0x2E" in both actions becomes "cmp eax, 2; ...; cmp eax, 0x10; ...".
		{
			const std::vector<std::uint8_t> range = { 0x83, 0xF8, 0x04, 0x72, 0x33, 0x83, 0xF8, 0x0F, 0x77, 0x2E };
			const auto step = Game::Resolve(Game::Address::SpeedStepRange);
			const auto set = Game::Resolve(Game::Address::SpeedSetRange);
			const bool speed = Memory::Matches(step, range) && Memory::Matches(set, range);
			if (speed) {
				for (const auto at : { step, set }) {
					Memory::Patch(at + 2, { 0x02 });
					Memory::Patch(at + 7, { 0x10 });
				}
			}
			Report("game speed keys' range", speed);
		}
		// Possession's own mana: "push ecx; push ebx; push ebp; push esi; push edi; mov edi, ecx".
		Report("possession's own mana cost", Hook(Game::Resolve(Game::Address::PlayerManaDrain), { 0x51, 0x53, 0x55, 0x56, 0x57, 0x8B, 0xF9 },
			reinterpret_cast<void*>(&ManaDrainDetour), reinterpret_cast<void**>(&originalManaDrain)));
		if (threatPick || threatPull || responseWatch) SessionOptions::OnLevelStart(&ClearDropPenalties);

		// Computer player gold. The planner's copy of the area into the dig target, its epilogue, and the gold search's
		// "sub esp, 0x6C; push ebx; push ebp; push esi; push edi; mov ebp, ecx".
		const auto poorDig = Game::Resolve(Game::Address::ComputerPoorDigToGold);
		poorDigResume = Game::Resolve(Game::Address::ComputerPoorDigResume);
		plannerReturn = Game::Resolve(Game::Address::ComputerPlannerReturn);
		goldSearch = Game::Resolve(Game::Address::ComputerGoldSearch);
		Report("computer player digging for gold it does not know of", Memory::Matches(poorDig, { 0x33, 0xC0, 0x8B, 0xCE, 0x8A, 0x86, 0x9A, 0x00, 0x00, 0x00, 0x66, 0x8B, 0x54, 0xC6, 0x2E })
			&& Memory::Matches(plannerReturn, { 0x5F, 0x5E, 0x5B, 0x8B, 0xE5, 0x5D, 0xC3 })
			&& Memory::Matches(goldSearch, { 0x83, 0xEC, 0x6C, 0x53, 0x55, 0x56, 0x57, 0x8B, 0xE9 })
			&& Memory::WriteJump(poorDig, reinterpret_cast<const void*>(&PoorDigStub), 10));
		// The dig plan's call in the tick: "push ecx; mov ecx, esi; call 0x4FDC50" (rel32 -0x35DB); the plan's SEH prologue.
		const auto digPlanCall = Game::Resolve(Game::Address::ComputerDigPlanCall);
		const auto digPlan = Game::Resolve(Game::Address::ComputerDigPlan);
		const bool goldAside = Memory::Matches(digPlanCall - 3, { 0x51, 0x8B, 0xCE, 0xE8, 0x25, 0xCA, 0xFF, 0xFF })
			&& Memory::Matches(digPlan, { 0x64, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x6A, 0xFF, 0x68, 0xE8, 0xD0, 0x64, 0x00 })
			&& Hook(goldSearch, { 0x83, 0xEC, 0x6C, 0x53, 0x55, 0x56, 0x57, 0x8B, 0xE9 },
				reinterpret_cast<void*>(&GoldSearchDetour), reinterpret_cast<void**>(&originalGoldSearch))
			&& (originalDigPlan = reinterpret_cast<DigPlanFn>(digPlan), Memory::WriteCall(digPlanCall, reinterpret_cast<const void*>(&DigPlanDetour)));
		if (goldAside) SessionOptions::OnLevelStart(&ClearGoldSetAside);
		Report("computer player trying one unreachable gold area forever", goldAside);
		// The room place search's tile test, "test byte [ecx + 0x17B], 8; jnz +0x29", then "mov dl, [ecx + 0x1CB]"; the
		// refused place "mov [esp + 0x28], ebx".
		const auto roomTile = Game::Resolve(Game::Address::ComputerRoomTileDiggable);
		roomTileOtherTests = Game::Resolve(Game::Address::ComputerRoomTileOtherTests);
		roomTileGood = Game::Resolve(Game::Address::ComputerRoomTileGood);
		roomTileBad = Game::Resolve(Game::Address::ComputerRoomTileBad);
		Report("computer player building a room on a gem seam", Memory::Matches(roomTile, { 0xF6, 0x81, 0x7B, 0x01, 0x00, 0x00, 0x08, 0x75, 0x29 })
			&& Memory::Matches(roomTileOtherTests, { 0x8A, 0x91, 0xCB, 0x01, 0x00, 0x00 })
			&& Memory::Matches(roomTileBad, { 0x89, 0x5C, 0x24, 0x28 })
			&& Memory::WriteJump(roomTile, reinterpret_cast<const void*>(&RoomTileStub), 9));

		// Backstab: "and eax, 0xFFFF; add esp, 8; and eax, 0x7FF" after the angle call.
		const auto backstab = Game::Resolve(Game::Address::BackstabAngle);
		backstabResume = Game::Resolve(Game::Address::BackstabAngleResume);
		Report("backstab angle (target's facing)", Memory::Matches(backstab, { 0x25, 0xFF, 0xFF, 0x00, 0x00, 0x83, 0xC4, 0x08, 0x25, 0xFF, 0x07, 0x00, 0x00 })
			&& Memory::WriteJump(backstab, reinterpret_cast<const void*>(&BackstabAngleStub), 8));
		// A spell with no shot on a creature that is not a worker: "cmp byte [eax + 0x6A], 4; jnz 0x45CE43" after the shot lookup.
		const auto spellShot = Game::Resolve(Game::Address::CreatureSpellShotTest);
		spellShotResume = Game::Resolve(Game::Address::CreatureSpellShotResume);
		spellNext = Game::Resolve(Game::Address::CreatureSpellNext);
		Report("creature spell with no shot (Imp's Teleport on others)", Memory::Matches(spellShot, { 0x80, 0x78, 0x6A, 0x04, 0x0F, 0x85, 0xF1, 0xEC, 0xFF, 0xFF })
			&& Memory::WriteJump(spellShot, reinterpret_cast<const void*>(&CreatureSpellShotStub), 10));
		// Leaving with no room underfoot: "mov ecx, edi; call 0x4559B0" (rel32 -0x469D), then "mov [esp+0x14], ebx".
		const auto leavingLookup = Game::Resolve(Game::Address::LeavingRoomLookup);
		tileRoomThing = Game::Resolve(Game::Address::TileRoomThing);
		leavingRoomResume = Game::Resolve(Game::Address::LeavingRoomResume);
		leavingNotThere = Game::Resolve(Game::Address::LeavingNotThere);
		Report("creature leaving with no room underfoot", Memory::Matches(leavingLookup, { 0x8B, 0xCF, 0xE8, 0x63, 0xB9, 0xFF, 0xFF, 0x89, 0x5C, 0x24, 0x14 })
			&& Memory::Matches(leavingNotThere, { 0x5F, 0x5E, 0x33, 0xC0, 0x5B, 0x83, 0xC4, 0x14, 0xC3 })
			&& Memory::WriteJump(leavingLookup, reinterpret_cast<const void*>(&LeavingRoomStub), 7));
		// Worker with no task list: "mov eax, [esi+8]; mov cx, [eax+0x28]; cmp cx, [0x6F2548]; jnz +0x11", and the neutral
		// branch "push 0; push 0xC; mov ecx, esi".
		const auto impIdle = Game::Resolve(Game::Address::ImpIdleOwnerTest);
		impIdleOwnerResume = Game::Resolve(Game::Address::ImpIdleOwnerResume);
		impIdleNoWork = Game::Resolve(Game::Address::ImpIdleNoWork);
		Report("worker whose owner has no task list", Memory::Matches(impIdle, { 0x8B, 0x46, 0x08, 0x66, 0x8B, 0x48, 0x28, 0x66, 0x3B, 0x0D, 0x48, 0x25, 0x6F, 0x00, 0x75, 0x11 })
			&& Memory::Matches(impIdleNoWork, { 0x6A, 0x00, 0x6A, 0x0C, 0x8B, 0xCE })
			&& Memory::WriteJump(impIdle, reinterpret_cast<const void*>(&ImpIdleOwnerStub), 7));
		// Guards: "mov ecx, [esp+0xC]; mov eax, [esp+4]; and ecx, 0xFFFF" (path rules), "sub esp, 0x10; push ebx; push esi;
		// mov esi, ecx; push edi; mov al, [esi+0x18]" (room turn).
		Report("path search for a creature with no owner", Hook(Game::Resolve(Game::Address::CreaturePathRules),
			{ 0x8B, 0x4C, 0x24, 0x0C, 0x8B, 0x44, 0x24, 0x04, 0x81, 0xE1, 0xFF, 0xFF, 0x00, 0x00 },
			reinterpret_cast<void*>(&PathRulesDetour), reinterpret_cast<void**>(&originalPathRules)));
		Report("room with no type data", Hook(Game::Resolve(Game::Address::RoomTurn), { 0x83, 0xEC, 0x10, 0x53, 0x56, 0x8B, 0xF1, 0x57, 0x8A, 0x46, 0x18 },
			reinterpret_cast<void*>(&RoomTurnDetour), reinterpret_cast<void**>(&originalRoomTurn)));
		// "sub esp, 0xC; push ebx; push ebp; push esi; mov esi, ecx; push edi"
		Report("engine thing placed off the map", Hook(Game::Resolve(Game::Address::EngineThingMove),
			{ 0x83, 0xEC, 0x0C, 0x53, 0x55, 0x56, 0x8B, 0xF1, 0x57 },
			reinterpret_cast<void*>(&EngineMoveDetour), reinterpret_cast<void**>(&originalEngineMove)));
		SessionOptions::OnWorldReady(&MarkAlwaysSeen);
		// melee-bonus-damage off (Flame's disable_bonus_damage): the bonus test's jle becomes jmp, set at each level start
		// from the session's value.
		meleeBonusJump = Game::Resolve(Game::Address::MeleeBonusTest) + 3;
		meleeBonusUsable = Memory::Matches(meleeBonusJump - 3, { 0x83, 0xF8, 0x0F, 0x7E, 0x18 });
		if (meleeBonusUsable) SessionOptions::OnLevelStart(&ApplyMeleeBonus);
		Report("melee-bonus-damage option", meleeBonusUsable);

		thingTable = Game::Resolve(Game::Address::ThingTable);
		burnReset = Game::Resolve(Game::Address::TileSetBurnLevel);
		burnResume = Game::Resolve(Game::Address::RoomAttachBurnResume);
		const auto attachBurn = Game::Resolve(Game::Address::RoomAttachBurnReset);
		const auto buildCall = Game::Resolve(Game::Address::BuildRoomTileCall);
		const auto sellCall = Game::Resolve(Game::Address::SellRoomTileCall);
		const auto addTile = Game::Resolve(Game::Address::RoomsAddTile);
		const auto removeTile = Game::Resolve(Game::Address::RoomsRemoveTile);
		originalAddTile = reinterpret_cast<AddTileFn>(addTile);
		originalRemoveTile = reinterpret_cast<RemoveTileFn>(removeTile);
		// "push 0; mov ecx, esi; call 0x452B70", and a "call rel32" at each place.
		const auto relativeCall = [](std::uintptr_t at, std::uintptr_t to) {
			const auto rel = static_cast<std::uint32_t>(to - (at + 5));
			return std::vector<std::uint8_t>{ 0xE8, static_cast<std::uint8_t>(rel), static_cast<std::uint8_t>(rel >> 8), static_cast<std::uint8_t>(rel >> 16), static_cast<std::uint8_t>(rel >> 24) };
		};
		const bool callsMatch = Memory::Matches(buildCall, relativeCall(buildCall, addTile)) && Memory::Matches(sellCall, relativeCall(sellCall, removeTile));
		std::vector<std::uint8_t> burnPattern = { 0x6A, 0x00, 0x8B, 0xCE };
		const auto burnCall = relativeCall(attachBurn + 4, burnReset);
		burnPattern.insert(burnPattern.end(), burnCall.begin(), burnCall.end());
		const bool bridge = callsMatch && Memory::Matches(attachBurn, burnPattern)
			&& Memory::WriteJump(attachBurn, reinterpret_cast<const void*>(&AttachBurnStub), 9);
		Report("wooden bridge burning", bridge);
		const bool roomLimitCalls = callsMatch && Memory::WriteCall(buildCall, reinterpret_cast<const void*>(&AddTileDetour))
			&& Memory::WriteCall(sellCall, reinterpret_cast<const void*>(&RemoveTileDetour));
		Report("room limit (selling near the limit)", roomLimitCalls);
		InstallRoomLimitOption(roomLimitCalls);

		const auto dropCall = Game::Resolve(Game::Address::DropActionDropCall);
		const auto dropAt = Game::Resolve(Game::Address::PlayerDropAt);
		originalDropAt = reinterpret_cast<DropAtFn>(dropAt);
		dropAllowed = reinterpret_cast<DropAllowedFn>(Game::Resolve(Game::Address::InterfaceDropAllowed));
		// The rules start "push ebx; push ebp; push esi; push edi; mov edi, [esp+0x14]; mov esi, ecx".
		Report("drop from hand (rules checked when it runs)", Memory::Matches(dropCall, relativeCall(dropCall, dropAt))
			&& Memory::Matches(reinterpret_cast<std::uintptr_t>(dropAllowed), { 0x53, 0x55, 0x56, 0x57, 0x8B, 0x7C, 0x24, 0x14, 0x8B, 0xF1 })
			&& Memory::WriteCall(dropCall, reinterpret_cast<const void*>(&DropAtDetour)));

		const auto heartCompare = Game::Resolve(Game::Address::HeartWarningCompare);
		heartFifty = Game::Resolve(Game::Address::HeartWarningFifty);
		heartTen = Game::Resolve(Game::Address::HeartWarningTen);
		// "cmp eax, 0x32; jnz +0x12", then at the 10% place "cmp eax, 0x0A; jnz +0x1B".
		Report("Dungeon Heart warnings (only while it is losing health)", Memory::Matches(heartCompare, { 0x83, 0xF8, 0x32, 0x75, 0x12 })
			&& Memory::Matches(heartTen, { 0x83, 0xF8, 0x0A, 0x75, 0x1B })
			&& Memory::WriteJump(heartCompare, reinterpret_cast<const void*>(&HeartWarningStub), 5));

		const auto chatCopy = Game::Resolve(Game::Address::ChatReceivedCopy);
		chatResume = Game::Resolve(Game::Address::ChatReceivedResume);
		Report("chat message read past its end", Memory::Matches(chatCopy, { 0x8D, 0x75, 0x04, 0x8D, 0xBB, 0x37, 0x1E, 0x00, 0x00, 0xB9, 0x40, 0x00, 0x00, 0x00, 0xF3, 0xA5, 0x66, 0xA5 })
			&& Memory::WriteJump(chatCopy, reinterpret_cast<const void*>(&ChatCopyStub), 18));

		MakePlaceholderPicture();
		// mov eax, [0x75AF6C]; sub esp, 0x400.
		Report("missing picture", Hook(Game::Resolve(Game::Address::LoadPngPicture), { 0xA1, 0x6C, 0xAF, 0x75, 0x00, 0x81, 0xEC, 0x00, 0x04, 0x00, 0x00 },
			reinterpret_cast<void*>(&LoadPngDetour), reinterpret_cast<void**>(&originalLoadPng)));

		// Title screen wait: "call rel32 (0x5B5E90); mov esi, eax; add esi, 0x2710; call; cmp eax, esi; ja; call; cmp; jbe".
		{
			const auto wait = Game::Resolve(Game::Address::TitleScreenWait);
			titleScreenWaitDone = Game::Resolve(Game::Address::TitleScreenWaitDone);
			std::uint32_t milliseconds = 600;
			const auto setting = Config::GetString("title_screen_ms", "600");
			std::from_chars(setting.data(), setting.data() + setting.size(), milliseconds);
			titleScreenMs = (std::min)(milliseconds, 10000u);
			std::vector<std::uint8_t> loop = relativeCall(wait, Game::Resolve(Game::Address::GameTimeMs));
			const std::vector<std::uint8_t> rest = { 0x8B, 0xF0, 0x81, 0xC6, 0x10, 0x27, 0x00, 0x00 };
			loop.insert(loop.end(), rest.begin(), rest.end());
			Report("title screen", Memory::Matches(wait, loop)
				&& Memory::Matches(titleScreenWaitDone - 4, { 0x3B, 0xC6, 0x76, 0xF7 })
				&& Memory::WriteJump(wait, reinterpret_cast<const void*>(&TitleScreenWaitStub), titleScreenWaitDone - wait));
		}

		// sub esp, 0xC; push ebx; mov ebx, [esp+0x14]; push ebp; push esi; mov al, [ebx+0xF4B].
		Report("creatures with nothing in the hand", Hook(Game::Resolve(Game::Address::CreatureRecordConvert), { 0x83, 0xEC, 0x0C, 0x53, 0x8B, 0x5C, 0x24, 0x14, 0x55, 0x56 },
			reinterpret_cast<void*>(&CreatureConvertDetour), reinterpret_cast<void**>(&originalCreatureConvert)));

		// push ebx; mov ebx, [esp+0x10]; push ebp; push esi; push edi; mov edi, ecx. Uses thingTable (set above).
		Report("room tile with no room", thingTable != 0 && Hook(Game::Resolve(Game::Address::RoomTileMeshes), { 0x53, 0x8B, 0x5C, 0x24, 0x10, 0x55, 0x56, 0x57, 0x8B, 0xF9 },
			reinterpret_cast<void*>(&RoomTileMeshesDetour), reinterpret_cast<void**>(&originalRoomTileMeshes)));

		// Windows version check. Ported from Flame: modern_windows_support. The game refused to start on Windows 6.0 (Vista)
		// or newer unless Windows reported an older version to it; the limit is now 11.0, which no Windows reports (Windows
		// 11 is 10.0), so every current Windows passes. "push 0; push 0; push 6; call 0x557FD0".
		{
			const auto windowsCheck = Game::Resolve(Game::Address::StartupWindowsCheck);
			const auto majorPush = Game::Resolve(Game::Address::WindowsCheckMajorPush);
			const bool windowsCheckFixed = Memory::Matches(windowsCheck, { 0x6A, 0x00, 0x6A, 0x00, 0x6A, 0x06, 0xE8 });
			if (windowsCheckFixed) Memory::Patch(majorPush, { 0x6A, 0x0B });
			Report("Windows version check", windowsCheckFixed);
		}

		// Start-up: each step's "call rel32" goes to its wrapper, and the call of the start-up itself to ours. Only takes
		// effect when the runtime is in place before the game's own code (started by the launcher).
		{
			struct StartupCall { std::uintptr_t call; std::uintptr_t target; int step; const void* detour; };
			const StartupCall startupCalls[] = {
				{ Game::Address::StartupCommandLineCall, Game::Address::StartupCommandLine, StepCommandLine, reinterpret_cast<const void*>(&StartupCommandLineDetour) },
				{ Game::Address::StartupFontsCall, Game::Address::StartupFonts, StepFonts, reinterpret_cast<const void*>(&StartupPlainDetour<StepFonts>) },
				{ Game::Address::StartupWindowCall, Game::Address::StartupWindow, StepWindow, reinterpret_cast<const void*>(&StartupObjectDetour<StepWindow>) },
				{ Game::Address::StartupSpeechCall, Game::Address::StartupSpeech, StepSpeech, reinterpret_cast<const void*>(&StartupObjectDetour<StepSpeech>) },
				{ Game::Address::StartupNetworkCall, Game::Address::StartupNetwork, StepNetwork, reinterpret_cast<const void*>(&StartupObjectDetour<StepNetwork>) },
				{ Game::Address::StartupWindowsCheckCall, Game::Address::StartupWindowsCheck, StepWindowsCheck, reinterpret_cast<const void*>(&StartupObjectDetour<StepWindowsCheck>) },
				{ Game::Address::StartupComponentsCall, Game::Address::StartupComponents, StepComponents, reinterpret_cast<const void*>(&StartupPlainDetour<StepComponents>) },
			};
			const auto startupCall = Game::Resolve(Game::Address::GameStartupCall);
			const auto startup = Game::Resolve(Game::Address::GameStartup);
			// Each step's call must be a "call rel32", but it may already lead somewhere else: patch.dll sends the command
			// line call (0x5A5FAC) to its own parser. The wrapper then calls whatever it called.
			const auto currentTarget = [](std::uintptr_t at) { return at + 5 + Memory::Read<std::uint32_t>(at + 1); };
			bool startupMatches = Memory::Matches(startupCall, relativeCall(startupCall, startup));
			for (const auto& step : startupCalls) {
				const auto at = Game::Resolve(step.call);
				startupMatches = startupMatches && Memory::Read<std::uint8_t>(at) == 0xE8;
				if (startupMatches && currentTarget(at) != Game::Resolve(step.target))
					Logger::Debug(std::string("Game fixes: the start-up's call for ") + StartupStepNames[step.step] + " was already redirected (patch.dll); it is wrapped as it is.");
			}
			bool startupFixed = startupMatches;
			if (startupMatches) {
				for (const auto& step : startupCalls) {
					const auto at = Game::Resolve(step.call);
					startupOriginals[step.step] = currentTarget(at);
					startupFixed = Memory::WriteCall(at, step.detour) && startupFixed;
				}
				originalGameStartup = startup;
				startupFixed = Memory::WriteCall(startupCall, reinterpret_cast<const void*>(&GameStartupDetour)) && startupFixed;
			}
			Report("start-up errors", startupFixed);
		}

		sessionVersionResume = Game::Resolve(Game::Address::SessionListVersionResume);
		sessionJoinableResume = Game::Resolve(Game::Address::SessionListJoinableResume);
		gameVersionMajorAddress = Game::Resolve(Game::Address::GameVersionMajor);
		const auto sessionVersionDone = Game::Resolve(Game::Address::SessionListVersionDone);
		const auto sessionJoinableDone = Game::Resolve(Game::Address::SessionListJoinableDone);
		// "mov eax, [0x6BC430]" and "test ebp, ebp; jnz +5; mov ebp, 4".
		Report("why a game cannot be joined", Memory::Matches(sessionVersionDone, { 0xA1, 0x30, 0xC4, 0x6B, 0x00 })
			&& Memory::Matches(sessionJoinableDone, { 0x85, 0xED, 0x75, 0x05, 0xBD, 0x04, 0x00, 0x00, 0x00 })
			&& Memory::WriteJump(sessionJoinableDone, reinterpret_cast<const void*>(&SessionJoinableStub), 9)
			&& Memory::WriteJump(sessionVersionDone, reinterpret_cast<const void*>(&SessionVersionStub), 5));

		// push ebx; mov ebx, [esp+8]; push ebp; xor ebp, ebp; mov eax, [ebx+0x16].
		Report("host port box", Hook(Game::Resolve(Game::Address::TextInputConfigure), { 0x53, 0x8B, 0x5C, 0x24, 0x08, 0x55, 0x33, 0xED, 0x8B, 0x43, 0x16 },
			reinterpret_cast<void*>(&TextInputConfigureDetour), reinterpret_cast<void**>(&originalTextInputConfigure)));

		// The interface's push: "mov eax, [ecx+0xA]; inc eax; mov [ecx+0xA], eax; mov eax, [esp+4]; mov ecx, [ecx+4]".
		closeFixReady = Memory::Matches(Game::Resolve(Game::Address::InterfacePushAction), { 0x8B, 0x41, 0x0A, 0x40, 0x89, 0x41, 0x0A, 0x8B, 0x44, 0x24, 0x04, 0x8B, 0x49, 0x04 });
		Report("closing the window during a game", closeFixReady);

		soundStopResume = Game::Resolve(Game::Address::SoundThreadStopResume);
		const auto soundStopWait = Game::Resolve(Game::Address::SoundThreadStopWait);
		Report("sound thread stop wait", Memory::Matches(soundStopWait, { 0x8A, 0x46, 0x38, 0x84, 0xC0, 0x75, 0x07, 0x8A, 0x46, 0x38, 0x84, 0xC0, 0x74, 0xF9 })
			&& Memory::WriteJump(soundStopWait, reinterpret_cast<const void*>(&SoundThreadStopStub), 14));

		const auto savePathBuild = Game::Resolve(Game::Address::SaveLoadPathBuild);
		const auto savePathUse = Game::Resolve(Game::Address::SaveLoadPathUse);
		saveNameAddress = Game::Resolve(Game::Address::GameConfigSaveName);
		savesFolderAddress = Game::Resolve(Game::Address::SavesFolder);
		savePathResume = Game::Resolve(Game::Address::SaveLoadPathResume);
		// The whole block: call 0x55D550; swprintf the name; convert it (0x5557E0, 0x40 bytes); sprintf "%s%s" of the
		// saves folder (0x758754) and the name into [esp+0x114]. Then "lea eax, [esp+0x114]" before the loader's call.
		const std::vector<std::uint8_t> savePathBlock = {
			0xE8, 0xED, 0x7F, 0x03, 0x00, 0x50, 0x8D, 0x8C, 0x24, 0x58, 0x01, 0x00, 0x00, 0x68, 0xF8, 0xF4, 0x68, 0x00, 0x51,
			0xE8, 0x1A, 0xF9, 0x10, 0x00, 0x83, 0xC4, 0x0C, 0x8D, 0x54, 0x24, 0x54, 0x8D, 0x84, 0x24, 0x54, 0x01, 0x00, 0x00,
			0x6A, 0x40, 0x52, 0x50, 0xE8, 0x53, 0x02, 0x03, 0x00, 0x83, 0xC4, 0x0C, 0x8D, 0x4C, 0x24, 0x54, 0x8D, 0x94, 0x24,
			0x14, 0x01, 0x00, 0x00, 0x51, 0x68, 0x54, 0x87, 0x75, 0x00, 0x68, 0x30, 0x70, 0x69, 0x00, 0x52, 0xE8, 0x04, 0xF8,
			0x10, 0x00, 0x83, 0xC4, 0x10 };
		const auto pathAddress = reinterpret_cast<std::uintptr_t>(savePath);
		bool savePathFixed = Memory::Matches(savePathBuild, savePathBlock)
			&& Memory::Matches(savePathUse, { 0x8D, 0x84, 0x24, 0x14, 0x01, 0x00, 0x00 })
			&& Memory::WriteJump(savePathBuild, reinterpret_cast<const void*>(&SavePathStub), savePathBlock.size());
		// mov eax, savePath; nop; nop.
		if (savePathFixed)
			Memory::Patch(savePathUse, { 0xB8, static_cast<std::uint8_t>(pathAddress), static_cast<std::uint8_t>(pathAddress >> 8),
				static_cast<std::uint8_t>(pathAddress >> 16), static_cast<std::uint8_t>(pathAddress >> 24), 0x90, 0x90 });
		Report("long save path", savePathFixed);

		const auto partyFailTest = Game::Resolve(Game::Address::HeroPartySpawnFailTest);
		const auto partyLeaderEffect = Game::Resolve(Game::Address::HeroPartyLeaderEffect);
		const auto partyLeaderPlace = Game::Resolve(Game::Address::HeroPartyLeaderPlace);
		partyNext = Game::Resolve(Game::Address::HeroPartySpawnNext);
		partyFinish = Game::Resolve(Game::Address::HeroPartyFinish);
		partyEffectResume = Game::Resolve(Game::Address::HeroPartyLeaderEffectResume);
		partyEffectSkip = Game::Resolve(Game::Address::HeroPartyLeaderEffectSkip);
		partyDone = Game::Resolve(Game::Address::HeroPartyDone);
		// "test eax, eax; jz 0x51A756", "mov eax, [esp+0x18]; test eax, eax; jz 0x51A6CF" and
		// "mov eax, [esp+0x88]; mov [eax+0x3E1], bl".
		Report("hero party spawn at the creature limit", Memory::Matches(partyFailTest, { 0x85, 0xC0, 0x0F, 0x84, 0xDA, 0x04, 0x00, 0x00 })
			&& Memory::Matches(partyLeaderEffect, { 0x8B, 0x44, 0x24, 0x18, 0x85, 0xC0, 0x74, 0x5D })
			&& Memory::Matches(partyLeaderPlace, { 0x8B, 0x84, 0x24, 0x88, 0x00, 0x00, 0x00, 0x88, 0x98, 0xE1, 0x03, 0x00, 0x00 })
			&& Memory::WriteJump(partyLeaderEffect, reinterpret_cast<const void*>(&PartyLeaderEffectStub), 8)
			&& Memory::WriteJump(partyLeaderPlace, reinterpret_cast<const void*>(&PartyLeaderPlaceStub), 13)
			&& Memory::WriteJump(partyFailTest, reinterpret_cast<const void*>(&PartySpawnFailStub), 8));

		Report("network wait", Hook(Game::Resolve(Game::Address::NetworkWaitPoll), { 0x8B, 0x41, 0x0C, 0x83, 0xE0, 0x02, 0xC3 },
			reinterpret_cast<void*>(&NetworkPollDetour), reinterpret_cast<void**>(&originalNetworkPoll)));

		const auto oldProcCall1 = Game::Resolve(Game::Address::TextInputOldProcCall1);
		const auto oldProcCall2 = Game::Resolve(Game::Address::TextInputOldProcCall2);
		oldProcResume1 = Game::Resolve(Game::Address::TextInputOldProcResume1);
		oldProcResume2 = Game::Resolve(Game::Address::TextInputOldProcResume2);
		// "mov ecx, [esp+0x3C]; and ecx, 0xFFFF; push ecx; push 0x410; push ebp; call eax" and
		// "mov ecx, [esp+0x44]; push ecx; push edi; push ebp; call esi".
		const bool textInput = Memory::Matches(oldProcCall1, { 0x8B, 0x4C, 0x24, 0x3C, 0x81, 0xE1, 0xFF, 0xFF, 0x00, 0x00, 0x51, 0x68, 0x10, 0x04, 0x00, 0x00, 0x55, 0xFF, 0xD0 })
			&& Memory::Matches(oldProcCall2, { 0x8B, 0x4C, 0x24, 0x44, 0x51, 0x57, 0x55, 0xFF, 0xD6 })
			&& Memory::WriteJump(oldProcCall1, reinterpret_cast<const void*>(&OldProcCallStub1), 19)
			&& Memory::WriteJump(oldProcCall2, reinterpret_cast<const void*>(&OldProcCallStub2), 9);
		Report("text input window procedure", textInput);

		Report("game log", Hook(Game::Resolve(Game::Address::GameLog), { 0x81, 0xEC, 0x08, 0x01, 0x00, 0x00, 0x83, 0xC9, 0xFF },
			reinterpret_cast<void*>(&GameLogDetour), reinterpret_cast<void**>(&originalGameLog)));
		Report("stuck modifier keys", Hook(Game::Resolve(Game::Address::ModifiersHeld), { 0x56, 0x6A, 0x36, 0xB9, 0x90, 0xCF, 0x79, 0x00 },
			reinterpret_cast<void*>(&ModifiersDetour), reinterpret_cast<void**>(&originalModifiers)));
		Report("side panel at level start", Hook(Game::Resolve(Game::Address::PanelTabClick), { 0x53, 0x8B, 0x5C, 0x24, 0x08 },
			reinterpret_cast<void*>(&PanelTabClickDetour), reinterpret_cast<void**>(&originalPanelTabClick)));
		// push -1; push 0x64CEFB (its exception handler).
		Report("room objects (Hatchery pens)", Hook(Game::Resolve(Game::Address::RoomsPlaceObjects), { 0x6A, 0xFF, 0x68, 0xFB, 0xCE, 0x64, 0x00 },
			reinterpret_cast<void*>(&PlaceObjectsDetour), reinterpret_cast<void**>(&originalPlaceObjects)));
		// sub esp, 0xC; push ebx; push esi; mov esi, ecx; push edi; mov ecx, [0x6E5050] [verified in the assembly at 0x4A1CF0].
		// Uses thingTable (set above).
		// push ebp; mov ebp, esp; push -1; push 0x64BB88 (its exception handler) [verified in the assembly at 0x4A21C0].
		Report("chickens hatching outside the Hatchery", thingTable != 0
			&& Hook(Game::Resolve(Game::Address::EggTick), { 0x55, 0x8B, 0xEC, 0x6A, 0xFF, 0x68, 0x88, 0xBB, 0x64, 0x00 },
				reinterpret_cast<void*>(&EggTickDetour), reinterpret_cast<void**>(&originalEggTick))
			&& Hook(Game::Resolve(Game::Address::EggHatch), { 0x83, 0xEC, 0x0C, 0x53, 0x56, 0x8B, 0xF1, 0x57, 0x8B, 0x0D, 0x50, 0x50, 0x6E, 0x00 },
				reinterpret_cast<void*>(&EggHatchDetour), reinterpret_cast<void**>(&originalEggHatch)));
		// sub esp, 0x10; push ebx; push esi; mov esi, ecx; push edi; mov eax, [esi] [verified in the assembly at 0x49BD20].
		Report("chickens walking out of the Hatchery", thingTable != 0
			&& Hook(Game::Resolve(Game::Address::ObjectTurn), { 0x83, 0xEC, 0x10, 0x53, 0x56, 0x8B, 0xF1, 0x57, 0x8B, 0x06 },
				reinterpret_cast<void*>(&ObjectTurnDetour), reinterpret_cast<void**>(&originalObjectTurn)));
		Report("crash at a lit up thing that is gone", FixLitThing());
		Report("the Warlock's bed not lit up", FixWarlockBedHighlight());
		// mov eax, [esp+4]; sub eax, 0 (then its jz, not moved) [verified in the assembly at 0x53C2E0].
		Report("videos frozen after switching away", Hook(Game::Resolve(Game::Address::VideoFocusHandler), { 0x8B, 0x44, 0x24, 0x04, 0x83, 0xE8, 0x00 },
			reinterpret_cast<void*>(&VideoFocusDetour), reinterpret_cast<void**>(&originalVideoFocus)));

		// push esi; mov esi, ecx; xor eax, eax; push edi; mov edx, [esi+0xC] [verified in the assembly at 0x5DCBE0].
		Report("screen capture keys (shared keyboard)", Hook(Game::Resolve(Game::Address::InputDeviceApply), { 0x56, 0x8B, 0xF1, 0x33, 0xC0, 0x57, 0x8B, 0x56, 0x0C },
			reinterpret_cast<void*>(&DeviceApplyDetour), reinterpret_cast<void**>(&originalDeviceApply)));

		Logger::Debug("Game fixes: installed (see docs/game/game-fixes.md).");
	}
}
