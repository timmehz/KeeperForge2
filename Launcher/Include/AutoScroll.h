#pragma once
#include <Windows.h>
namespace KeeperForge2 {
	// Middle-click scrolling, as browsers and other programs have it: a middle click (or press) over a scrolling box marks
	// where it was with a round sign, and the box then scrolls toward wherever the pointer is moved, faster the further
	// away; the pointer shows which way (an arrow up, down, left or right, or the round sign while it is still near the
	// mark). Held (a third of a second or more), letting go of the middle button ends it; clicked, any button, key or the wheel ends it.
	// Our own drawing of the signs (no cursor files). The main thread only.
	class AutoScroll {
		public:
			// The box scrolled by pixels: right and down when positive.
			using ScrollFn = void (*)(int dx, int dy);
			// Starts at the pointer. sideways: whether the box can also scroll left and right.
			static void Begin(ScrollFn scroll, bool sideways);
			static bool Active();
			// The message loop's look at each message while it is going: takes the ones that end it (a key, the wheel, a
			// button). True when it took the message.
			static bool PreTranslate(const MSG& message);
	};
}
