#include <atomic>
#include <Windows.h>
#include "Runtime.h"
#include "Config.h"
#include "Logger.h"
#include "Backend.h"
#include "Renderer/DirectDrawLayer.h"
#include "HookManager.h"
#include "ModManager.h"
#include "ModApiHost.h"
#include "ModTextures.h"
#include "Autosave.h"
#include "BackgroundRunning.h"
#include "CameraControls.h"
#include "MenuCamera.h"
#include "WorkerPanel.h"
#include "ConfigReload.h"
#include "ConsoleCommands.h"
#include "CoopCampaign.h"
#include "CustomCampaign.h"
#include "DebugHeap.h"
#include "KeeperColors.h"
#include "ComputerAllies.h"
#include "CpuThreads.h"
#include "CrashHandler.h"
#include "CreatureCountInput.h"
#include "CreatureBalance.h"
#include "CreatureFixes.h"
#include "PossessionActions.h"
#include "SoundLog.h"
#include "ModData.h"
#include "ModCheck.h"
#include "CreatorName.h"
#include "CombatPitLog.h"
#include "FrameRate.h"
#include "GameFixes.h"
#include "GameRegistry.h"
#include "GoodPlayer.h"
#include "GuiTextCache.h"
#include "LanAddress.h"
#include "LevelEditor.h"
#include "MemoryWatch.h"
#include "MercenaryPortal.h"
#include "ModelDetail.h"
#include "MenuVersionText.h"
#include "PacketLog.h"
#include "PanelKeys.h"
#include "PerformanceStats.h"
#include "Renderer.h"
#include "Screenshots.h"
#include "SessionOptions.h"
#include "SkirmishSwapKeeper.h"
#include "SteamMultiplayer.h"
#include "TexturePrepass.h"
#include "Widescreen.h"
#include "WindowsMouse.h"

namespace {std::atomic_bool initialized{ false };}
namespace KeeperForge2 {
    bool Initialize() {
        bool expected = false;
        if (!initialized.compare_exchange_strong(expected, true)) return true;
        // The renderer chosen in config.yml goes into the log's name (dx11, dx12 or vulkan), so config.yml is read first
        // (the logger reads it again for its level). An unknown word, such as the old "original", is Vulkan.
        Config::Load();
        const std::string renderer = Render::ApiConfigName(Render::ApiFromConfigName(Config::GetString("renderer", "vulkan")).value_or(Render::DefaultApi));
        if (!Logger::Initialize("KeeperForge2", renderer)) {
            initialized.store(false);
            MessageBoxA(nullptr, "Logger Initialize failed!", "KeeperForge2", MB_OK);
            return false;
        }
        // The game runs fullscreen, where a message box hides behind it and the game never closes.
        Logger::SetErrorBox(false);
        Logger::Info("KeeperForge2 Runtime initialized.");
        const ULONGLONG startedAt = GetTickCount64();
        CrashHandler::Install();
        if (!HookManager::Initialize()) { Logger::Error("HookManager initialization failed."); }
        Logger::Debug("HookManager initialized.");
        // Before the game's C runtime makes its first block.
        DebugHeap::Install();
        // Before the game reads its settings from the registry.
        GameRegistry::Install();
        // Before the game reads its command line, where it adds its own data folders.
        ModData::Install();
        MemoryWatch::Install();
        CpuThreads::Install();
        // First: it has to be in place before the game sets up its display.
        Renderer::Install();
        Widescreen::Initialize();
        FrameRate::Initialize();
        BackgroundRunning::Initialize();
        Screenshots::Initialize();
        Autosave::Install();
        MenuVersionText::Install();
        SkirmishSwapKeeper::Install();
        CreatureCountInput::Install();
        // Before the features that read the session options.
        SessionOptions::Install();
        ModCheck::Install();
        GoodPlayer::Install();
        MercenaryPortal::Install();
        // Has a level start callback (the middle click camera reset), so before CoopCampaign.
        CameraControls::Install();
        MenuCamera::Install();
        WorkerPanel::Install();
        // After Renderer (it needs to know our renderer will watch the window), before the game sets up its mouse.
        WindowsMouse::Install();
        // Mods' level start events (ModApi.h), before CoopCampaign's.
        ModApiHost::Install();
        // After the features that run at level start: its callback has to be the last.
        CoopCampaign::Install();
        LevelEditor::Install();
        // After CoopCampaign (it checks the bytes of the player result function this hooks).
        CustomCampaign::Install();
        // The texture painting hook, shared by KeeperColors and mods (IModTextures); before KeeperColors.
        ModTextures::Install();
        // After SkirmishSwapKeeper and CoopCampaign: its button joins theirs on the skirmish screen.
        KeeperColors::Install();
        ComputerAllies::Install();
        GuiTextCache::Install();
        CreatureFixes::Install();
        CreatureBalance::Install();
        PossessionActions::Install();
        GameFixes::Install();
        ModelDetail::Install();
        SoundLog::Install();
        CombatPitLog::Install();
        PanelKeys::Install();
        SteamMultiplayer::Install();
        // After Steam: off when Steam multiplayer is on.
        LanAddress::Install();
        // After CoopCampaign, which checks the network send's first bytes.
        PacketLog::Install();
        CreatorName::Install();
        PerformanceStats::Install();
        ConfigReload::Install();
        TexturePrepass::Install();
        ConsoleCommands::Install();
        if (!ModManager::Initialize()) { Logger::Error("ModManager initialization failed."); }
        Logger::Info("Runtime: features and mods set up in " + std::to_string(GetTickCount64() - startedAt) + " ms.");
        return true;
    }
    void Shutdown() {
        bool expected = true;
        if (!initialized.compare_exchange_strong(expected, false)) return;
        Logger::Info("KeeperForge2 Runtime shutting down.");
        // A renderer process (renderer_process) is asked to stop, so it closes its own log.
        Render::Layer::Shutdown();
        ModManager::Shutdown();
        HookManager::Shutdown();
        Logger::Debug("HookManager shutdown.");
        Logger::Shutdown();
    }
    bool IsInitialized(){return initialized.load();}
}
extern "C" BOOL KeeperForge2_Initialize(){return KeeperForge2::Initialize() ? TRUE : FALSE;}
extern "C" void KeeperForge2_Shutdown(){KeeperForge2::Shutdown();}
