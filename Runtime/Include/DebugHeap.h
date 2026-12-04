#pragma once
namespace KeeperForge2 {
	// debug_heap (developer option, off by default): the game's C runtime heap (malloc, new, free, realloc, calloc,
	// _msize) replaced. zero: a heap of its own whose blocks start zeroed and whose misuse (a bad or double free) stops
	// the game where it happens, as Flame runs by default. guard: each block ends at a page nothing may touch, and freed
	// blocks stay untouchable, so an overrun or a use after free crashes at the faulty line (CrashHandler names it);
	// uses much more memory, and once its space is used up new blocks come from the zero heap. From Flame
	// (replace_heap). See docs/game/game-fixes.md ("Debug heap").
	class DebugHeap {
		public:
			// Before the game's C runtime starts (the launcher normally starts us at the game's entry point). Blocks made
			// before it (the older injection path) still go back to the game's own functions.
			static void Install();
	};
}
