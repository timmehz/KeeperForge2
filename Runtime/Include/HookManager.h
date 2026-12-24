#pragma once
#include <cstdint>
namespace KeeperForge2 {
    class HookManager {
        public:
            static bool Initialize();
            static void Shutdown();
            static bool CreateHook(std::uintptr_t target,void* detour,void** original);
            static bool EnableHook(std::uintptr_t target);
            static bool DisableHook(std::uintptr_t target);
            static bool RemoveHook(std::uintptr_t target);
            static bool IsInitialized();
            // While on: the game's own code runs on no thread but this one yet (the runtime's start on the game's
            // main thread, before the game's entry). Hooks in the game's exe are then put in without suspending the
            // other threads, which took a snapshot of every thread of the PC for each hook and made the start slow.
            static void SetStartingUp(bool on);
    };
}
