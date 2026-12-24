#pragma once
#include "Backend.h"
#include <cstdint>
#include <memory>

// The game's side of the 64-bit renderer process (config.yml renderer_process, docs/game/renderer-process.md): a
// Backend that starts KeeperForge2Renderer.exe (beside KeeperForge2.dll) and hands it every call through shared memory
// (RemoteProtocol.h). The renderer process runs the real backend of the given API on the game's window, so the card's
// memory, the drivers and the ray tracer live outside the game's 32-bit address space.
namespace KeeperForge2::Render {
	std::unique_ptr<Backend> CreateRemoteBackend(Api api);
	// True when this backend is a remote one whose renderer process has stopped (it crashed, or stopped answering):
	// from then on its calls do nothing and its reads give black. The layer can then go back to an in-process backend.
	bool RemoteBackendLost(const Backend& backend);
	// True when this backend is a remote one (its renderer process, lost or not).
	bool IsRemoteBackend(const Backend& backend);
	// The running renderer process's id, 0 when there is none (it draws for the game, so the game's graphics card figures
	// count it too: PerformanceStats). Any thread.
	std::uint32_t RendererProcessId();
}
