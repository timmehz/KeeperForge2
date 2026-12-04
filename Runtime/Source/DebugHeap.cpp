#include "DebugHeap.h"
#include "Config.h"
#include "GameAddresses.h"
#include "HookManager.h"
#include "Logger.h"
#include "Memory.h"
#include "StringUtils.h"
#include <Windows.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

// Ported from Flame: patches/replace_heap.cpp (malloc_win and the rest: a heap of its own, zeroed blocks, exceptions on
// misuse; malloc_virt: a block ending at a page nothing may touch, freed pages left untouchable). Flame's guard pages
// take a whole allocation of address space each (64 KB), which a 32-bit game runs out of at once, so here they come
// from one large reserved range, page by page.
namespace KeeperForge2 {
	namespace {
		using NewHandlerMallocFn = void*(__cdecl*)(std::size_t size, std::int32_t callNewHandler);
		using FreeFn = void(__cdecl*)(void* block);
		using ReallocFn = void*(__cdecl*)(void* block, std::size_t size);
		using CallocFn = void*(__cdecl*)(std::size_t count, std::size_t size);
		using SizeFn = std::size_t(__cdecl*)(void* block);
		NewHandlerMallocFn originalMalloc = nullptr;
		FreeFn originalFree = nullptr;
		ReallocFn originalRealloc = nullptr;
		CallocFn originalCalloc = nullptr;
		SizeFn originalSize = nullptr;

		HANDLE heap = nullptr;
		bool guard = false;

		// ---- guard: one reserved range; each block takes whole pages followed by one page left reserved (no access).
		// A block ends as close to that page as 8-byte alignment allows, with its size just before it.
		constexpr std::size_t PageSize = 0x1000;
		constexpr std::size_t Alignment = 8;
		constexpr std::uint32_t GuardMagic = 0xFEDACAFE;
		struct GuardHeader {
			std::uint32_t size;
			std::uint32_t magic;
		};
		std::uint8_t* rangeStart = nullptr;
		std::uint8_t* rangeEnd = nullptr;
		std::uint8_t* rangeNext = nullptr;
		std::mutex rangeMutex;
		std::atomic<bool> rangeFullLogged = false;

		bool InRange(const void* block) { return rangeStart != nullptr && block >= rangeStart && block < rangeEnd; }
		bool InHeap(void* block) { return heap != nullptr && HeapValidate(heap, 0, block) != FALSE; }

		void* GuardAlloc(std::size_t size) {
			const std::size_t used = size + sizeof(GuardHeader) + Alignment;
			const std::size_t pages = (used + PageSize - 1) / PageSize;
			std::uint8_t* start = nullptr;
			{
				std::lock_guard lock(rangeMutex);
				if (rangeNext + (pages + 1) * PageSize > rangeEnd) {
					if (!rangeFullLogged.exchange(true)) Logger::Warning("Debug heap: the guard pages' space is used up; new blocks come from the zero heap now.");
					return nullptr;
				}
				start = rangeNext;
				rangeNext += (pages + 1) * PageSize;
			}
			if (VirtualAlloc(start, pages * PageSize, MEM_COMMIT, PAGE_READWRITE) == nullptr) return nullptr;
			auto* end = start + pages * PageSize;
			auto* block = reinterpret_cast<std::uint8_t*>((reinterpret_cast<std::uintptr_t>(end) - size) & ~(Alignment - 1));
			auto* header = reinterpret_cast<GuardHeader*>(block) - 1;
			header->size = static_cast<std::uint32_t>(size);
			header->magic = GuardMagic;
			// Fresh pages are zeroed.
			return block;
		}
		std::size_t GuardSize(void* block) { return (reinterpret_cast<GuardHeader*>(block) - 1)->size; }
		void GuardFree(void* block) {
			// A block freed before has no pages any more: reading its header crashes here, at the second free.
			auto* header = reinterpret_cast<GuardHeader*>(block) - 1;
			if (header->magic != GuardMagic) {
				Logger::ErrorAndContinue("Debug heap: a pointer into the guard pages that is not a block's start was freed.");
				DebugBreak();
				return;
			}
			const std::size_t used = header->size + sizeof(GuardHeader) + Alignment;
			const std::size_t pages = (used + PageSize - 1) / PageSize;
			// The block ends within 8 bytes of its guard page, so its last page ends at the next page boundary.
			auto* end = reinterpret_cast<std::uint8_t*>((reinterpret_cast<std::uintptr_t>(block) + header->size + PageSize - 1) & ~(PageSize - 1));
			auto* start = end - pages * PageSize;
			// Left reserved, never handed out again: any later use of the block crashes.
			VirtualFree(start, pages * PageSize, MEM_DECOMMIT);
		}

		// ---- The game's heap calls.
		void* Allocate(std::size_t size) {
			if (guard) {
				if (void* block = GuardAlloc(size)) return block;
			}
			return HeapAlloc(heap, HEAP_GENERATE_EXCEPTIONS | HEAP_ZERO_MEMORY, size != 0 ? size : 1);
		}
		std::size_t BlockSize(void* block) {
			if (InRange(block)) return GuardSize(block);
			return HeapSize(heap, 0, block);
		}
		void* __cdecl MallocDetour(std::size_t size, std::int32_t) {
			if (size > 0xFFFFFFE0u) return nullptr;
			return Allocate(size);
		}
		void __cdecl FreeDetour(void* block) {
			if (block == nullptr) return;
			if (InRange(block)) return GuardFree(block);
			if (InHeap(block)) {
				HeapFree(heap, HEAP_GENERATE_EXCEPTIONS, block);
				return;
			}
			// Made before the heap was replaced.
			originalFree(block);
		}
		void* __cdecl ReallocDetour(void* block, std::size_t size) {
			if (block == nullptr) return MallocDetour(size, 0);
			if (size == 0) {
				FreeDetour(block);
				return nullptr;
			}
			const bool ours = InRange(block) || InHeap(block);
			if (!ours) return originalRealloc(block, size);
			if (!InRange(block) && !guard) return HeapReAlloc(heap, HEAP_GENERATE_EXCEPTIONS | HEAP_ZERO_MEMORY, block, size);
			void* moved = Allocate(size);
			if (moved == nullptr) return nullptr;
			const std::size_t old = BlockSize(block);
			std::memcpy(moved, block, old < size ? old : size);
			FreeDetour(block);
			return moved;
		}
		void* __cdecl CallocDetour(std::size_t count, std::size_t size) {
			if (size != 0 && count > 0xFFFFFFE0u / size) return nullptr;
			return Allocate(count * size);
		}
		std::size_t __cdecl SizeDetour(void* block) {
			if (InRange(block) || InHeap(block)) return BlockSize(block);
			return originalSize(block);
		}

		bool Hook(std::uintptr_t address, const std::vector<std::uint8_t>& expected, void* detour, void** original) {
			const auto target = Game::Resolve(address);
			if (!Memory::Matches(target, expected)) return false;
			if (HookManager::CreateHook(target, detour, original) && HookManager::EnableHook(target)) return true;
			HookManager::RemoveHook(target);
			return false;
		}
		// The largest range that can be reserved, from 1 GB down.
		void ReserveRange() {
			for (std::size_t size = 0x40000000; size >= 0x4000000; size /= 2) {
				if (void* start = VirtualAlloc(nullptr, size, MEM_RESERVE, PAGE_NOACCESS)) {
					rangeStart = static_cast<std::uint8_t*>(start);
					rangeEnd = rangeStart + size;
					rangeNext = rangeStart;
					return;
				}
			}
		}
	}

	void DebugHeap::Install() {
		const std::string setting = StringUtils::ToLower(Config::GetString("debug_heap", "off"));
		if (setting == "off") return;
		guard = setting == "guard";
		heap = HeapCreate(HEAP_GENERATE_EXCEPTIONS, 0x10000, 0);
		if (heap == nullptr) {
			Logger::Warning("Debug heap: could not make its heap, debug_heap is not used.");
			return;
		}
		if (guard) {
			ReserveRange();
			if (rangeStart == nullptr) Logger::Warning("Debug heap: no room for guard pages; using the zero heap only.");
			else Logger::Info("Debug heap: guard pages, " + std::to_string((rangeEnd - rangeStart) >> 20) + " MB of space for them.");
		}
		// The C runtime's __nh_malloc (malloc and new go through it), free, realloc, calloc and _msize.
		const bool hooked = Hook(Game::Address::CrtNewHandlerMalloc, { 0x56, 0x8B, 0x74, 0x24, 0x08, 0x83, 0xFE, 0xE0 }, reinterpret_cast<void*>(&MallocDetour),
				reinterpret_cast<void**>(&originalMalloc))
			&& Hook(Game::Address::CrtFree, { 0x51, 0x56, 0x8B, 0x74, 0x24, 0x0C, 0x85, 0xF6 }, reinterpret_cast<void*>(&FreeDetour), reinterpret_cast<void**>(&originalFree))
			&& Hook(Game::Address::CrtRealloc, { 0x83, 0xEC, 0x08, 0x53, 0x55, 0x56 }, reinterpret_cast<void*>(&ReallocDetour), reinterpret_cast<void**>(&originalRealloc))
			&& Hook(Game::Address::CrtCalloc, { 0x53, 0x8B, 0x5C, 0x24, 0x0C, 0x0F, 0xAF, 0x5C, 0x24, 0x08 }, reinterpret_cast<void*>(&CallocDetour),
				reinterpret_cast<void**>(&originalCalloc))
			&& Hook(Game::Address::CrtSize, { 0x83, 0xEC, 0x08, 0x56, 0x6A, 0x09 }, reinterpret_cast<void*>(&SizeDetour), reinterpret_cast<void**>(&originalSize));
		if (!hooked) {
			// A partly replaced heap would free blocks with the wrong side; stop the game rather than run that way.
			Logger::Error("Debug heap: unexpected game code; set debug_heap to off in config.yml.");
		}
		Logger::Info(std::string("Debug heap: ") + (guard ? "guard" : "zero") + " (debug_heap); the game's heap is replaced.");
	}
}
