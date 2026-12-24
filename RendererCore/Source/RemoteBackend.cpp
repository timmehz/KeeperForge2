#include "RemoteBackend.h"
#include "RemoteProtocol.h"
#include "Logger.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>
#include <unordered_map>
#include <vector>

// The game's side of the renderer process (RemoteBackend.h, RemoteProtocol.h). Calls that need no answer go into the
// ring and return at once; reads and the start wait for their reply; Present waits only when the renderer process is
// FramesInFlight presents behind. Texture handles are made here, so making a texture never waits.
namespace KeeperForge2::Render {
	namespace {
		using namespace Remote;
		// How long a reply may take before the renderer process is taken as lost (a 4K read back takes milliseconds;
		// starting a backend can take a few seconds on a cold driver).
		constexpr DWORD ReplyMilliseconds = 20000;
		// The renderer process now running (RendererProcessId).
		std::atomic<std::uint32_t> runningProcessId = 0;
		constexpr DWORD PresentMilliseconds = 10000;
		constexpr DWORD SpaceMilliseconds = 10000;

		// The folder of the module this code is in (KeeperForge2.dll).
		std::wstring ModuleFolder() {
			HMODULE module = nullptr;
			GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
				reinterpret_cast<LPCWSTR>(&ModuleFolder), &module);
			wchar_t path[MAX_PATH]{};
			GetModuleFileNameW(module, path, MAX_PATH);
			std::wstring folder = path;
			return folder.substr(0, folder.find_last_of(L"\\/") + 1);
		}
		std::string Narrow(const std::wstring& text) {
			std::string out(text.size() * 3 + 1, '\0');
			const int length = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, out.data(), static_cast<int>(out.size()), nullptr, nullptr);
			out.resize(length > 0 ? static_cast<std::size_t>(length) - 1 : 0);
			return out;
		}

		class RemoteBackend final : public Backend {
			public:
				explicit RemoteBackend(Api api) : api(api), name(std::string(ApiName(api)) + " (renderer process)") {}
				~RemoteBackend() override { Stop(); }
				const char* Name() const override { return name.c_str(); }
				bool FlipsY() const override { return flipsY; }
				bool CanRayTrace() const override { return !lost && canRayTrace; }
				bool NeedsRayTree() const override { return !treeless; }
				// Screen-space ambient occlusion: made there from the depth there, into the texture there.
				bool CanScreenAo() const override { return !lost && canScreenAo; }
				bool MakeScreenAo(const AoSettings& settings, std::uint32_t texture) override {
					if (!CanScreenAo() || textures.find(texture) == textures.end()) return false;
					const ScreenAoData data{ settings, texture, 0 };
					Send(Command::MakeScreenAo, { { &data, sizeof(data) } });
					return true;
				}
				// Bloom: made there from the frame there, into the texture there.
				bool CanBloom() const override { return !lost && canBloom; }
				bool MakeBloom(const BloomSettings& settings, std::uint32_t texture) override {
					if (!CanBloom() || textures.find(texture) == textures.end()) return false;
					const BloomData data{ settings, texture, 0 };
					Send(Command::MakeBloom, { { &data, sizeof(data) } });
					return true;
				}
				// ui_anti_aliasing: the mix is made there when the frame is shown.
				void SetUiSmoothing(float amount) override {
					Backend::SetUiSmoothing(amount);
					if (lost) return;
					const UiSmoothingData data{ uiSmoothing, 0 };
					Send(Command::SetUiSmoothing, { { &data, sizeof(data) } });
				}
				void KeepWorld() override {
					if (!lost && uiSmoothing < 1.0f) Send(Command::KeepWorld, {});
				}
				// texture_upscale: the renderer process upscales (on its own thread, its memory) and swaps the copy in itself.
				bool UpscalesTextures() const override { return !lost; }
				void UpscaleTexture(std::uint32_t texture, const std::uint32_t* pixels, std::uint32_t width, std::uint32_t height, std::uint32_t factor,
					bool wrapU, bool wrapV) override {
					if (textures.find(texture) == textures.end()) return;
					const UpscaleData data{ texture, width, height, factor, wrapU ? 1u : 0u, wrapV ? 1u : 0u };
					SendPicture(Command::UpscaleTexture, &data, sizeof(data), pixels, width * 4, width, height);
				}
				// Textures: level 0 as the game has it; converted and its mip levels made in the renderer process.
				bool PreparesTextures() const override { return !lost; }
				void UpdateTextureWhole(std::uint32_t texture, const void* texels, std::uint32_t pitch, TexelFormat format, bool mips) override {
					const auto found = textures.find(texture);
					if (found == textures.end() || texels == nullptr) return;
					const WholeTextureData data{ texture, found->second.width, found->second.height, format, mips ? 1u : 0u };
					SendPicture(Command::UpdateTextureWhole, &data, sizeof(data), texels, pitch, data.width, data.height, TexelBytes(format));
				}
				// Model smoothing and fog shaping: done in the renderer process, from the draw's own vertices and triangles.
				bool ShapesDraws() const override { return !lost; }
				void DrawShaped(const DrawState& state, const void* request, std::uint32_t requestBytes, const Vertex* vertices, std::uint32_t vertexCount,
					const std::uint8_t* kinds, const std::uint16_t* triangles, std::uint32_t indexCount) override {
					if (request == nullptr || requestBytes == 0 || (requestBytes & 3) != 0 || vertices == nullptr || triangles == nullptr || vertexCount == 0
						|| indexCount == 0) return;
					ShapedDrawData data{};
					data.state = state;
					data.requestBytes = requestBytes;
					data.vertexCount = vertexCount;
					data.indexCount = indexCount;
					data.hasKinds = kinds != nullptr ? 1u : 0u;
					const std::uint32_t vertexBytes = vertexCount * static_cast<std::uint32_t>(sizeof(Vertex));
					const std::uint32_t indexBytes = indexCount * 2;
					const std::uint32_t kindBytes = kinds != nullptr ? vertexCount : 0;
					const std::uint32_t bulk = requestBytes + vertexBytes + indexBytes + kindBytes;
					if (bulk < LargePayload) {
						Send(Command::ShapedDraw, { { &data, sizeof(data) }, { request, requestBytes }, { vertices, vertexBytes }, { triangles, indexBytes },
							{ kinds, kindBytes } });
						return;
					}
					// A very large draw: all of it through the transfer area.
					if (!EnsureTransfer(bulk)) return;
					std::uint8_t* at = transfer;
					std::memcpy(at, request, requestBytes);
					std::memcpy(at += requestBytes, vertices, vertexBytes);
					std::memcpy(at += vertexBytes, triangles, indexBytes);
					if (kindBytes != 0) std::memcpy(at + indexBytes, kinds, kindBytes);
					Call(Command::ShapedDraw, { { &data, sizeof(data) } }, InTransfer);
				}
				void SendShapeData(std::uint32_t kind, const void* data, std::uint32_t bytes) override {
					if (bytes != 0 && data == nullptr) return;
					if (sizeof(ShapeDataHeader) + bytes >= LargePayload) {
						Logger::Warning("Renderer process: shaping data too large to send was dropped.");
						return;
					}
					const ShapeDataHeader header{ kind, bytes };
					Send(Command::ShapeData, { { &header, sizeof(header) }, { data, bytes } });
				}
				// The ray tracer's scene made in the renderer process from the draws it gets: only a mark before each draw that
				// goes into it, then the lights and settings once a frame.
				bool CollectsRayScene() const override { return !lost && canRayTrace; }
				void RayBeginScene(std::uint32_t width, std::uint32_t height, float focal, float centerX, float centerY) override {
					const RayBeginData data{ width, height, focal, centerX, centerY };
					Send(Command::RayBegin, { { &data, sizeof(data) } });
				}
				void RayCollectNext(float material) override { Send(Command::RayCollectNext, { { &material, sizeof(material) } }); }
				void TraceCollected(const RayTraceSettings& settings, const RayLight* lights, std::uint32_t lightCount, std::uint32_t texture,
					std::uint32_t reflectionTexture, std::uint32_t bounceTexture) override {
					if (lights == nullptr) lightCount = 0;
					const TraceCollectedData data{ settings, texture, reflectionTexture, bounceTexture, lightCount };
					Send(Command::TraceCollected, { { &data, sizeof(data) }, { lights, lightCount * static_cast<std::uint32_t>(sizeof(RayLight)) } });
				}
				void RayDropScene() override { Send(Command::RayDrop, {}); }
				// Screenshots saved as PNG there, on a thread of its own.
				bool ConvertsPictures() const override { return !lost; }
				void ConvertPictureToPng(const std::wstring& path, const std::string& label) override {
					ConvertPictureData data{};
					if (path.size() >= std::size(data.path)) return;
					std::memcpy(data.path, path.c_str(), (path.size() + 1) * sizeof(wchar_t));
					std::memcpy(data.label, label.c_str(), (std::min)(label.size(), sizeof(data.label) - 1));
					Send(Command::ConvertPicture, { { &data, sizeof(data) } });
				}
				bool lost = false;

				// The renderer process started and its Init sent, not waited for (Backend::BeginInit): it starts its API while
				// the game goes on; Init then waits for the reply.
				bool BeginInit(HWND window) override {
					if (begunWindow != nullptr) return begunWindow == window;
					if (!Start()) return false;
					if (!SendInit(window)) {
						Stop();
						return false;
					}
					begunWindow = window;
					return true;
				}

				bool Init(HWND window) override {
					if (begunWindow != nullptr && begunWindow != window) {
						// Begun on a window the game no longer uses: started again on this one.
						Stop();
						begunWindow = nullptr;
					}
					if (begunWindow == nullptr) {
						if (!Start()) return false;
						if (!SendInit(window)) {
							Stop();
							return false;
						}
					}
					begunWindow = nullptr;
					if (!WaitForReply(initAsked)) {
						Stop();
						return false;
					}
					const std::string text(control->text, strnlen(control->text, sizeof(control->text)));
					if (control->values[0] == 0) {
						Logger::Warning("Renderer process: " + std::string(ApiName(api)) + " could not start there: " + text);
						Stop();
						return false;
					}
					flipsY = control->values[1] != 0;
					canRayTrace = control->values[2] != 0;
					treeless = control->values[3] != 0;
					canBloom = control->values[4] != 0;
					canScreenAo = control->values[5] != 0;
					name = text + " (renderer process)";
					return true;
				}

				// Init's command (the settings and the window), sent with its reply asked for (initAsked).
				bool SendInit(HWND window) {
					InitData data{};
					data.api = api;
					data.window = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(window));
					data.antiAliasing = antiAliasing.mode;
					data.antiAliasingLevel = antiAliasing.level;
					data.anisotropy = anisotropy;
					data.crtEffect = crt.on ? 1 : 0;
					data.crtScanlines = crt.scanlines;
					data.crtGrille = crt.grille;
					data.crtCurvature = crt.curvature;
					data.sizeofDrawState = sizeof(DrawState);
					data.sizeofVertex = sizeof(Vertex);
					data.sizeofRaySettings = sizeof(RayTraceSettings);
					data.sizeofControl = sizeof(Control);
					if (!Send(Command::Init, { { &data, sizeof(data) } }, WantsReply)) return false;
					SetEvent(dataEvent);
					initAsked = sequence;
					return true;
				}

				bool SetFrameSize(std::uint32_t width, std::uint32_t height) override {
					frameWidth = width;
					frameHeight = height;
					// Room for reading the whole frame back.
					if (!EnsureTransfer(width * height * 4)) return false;
					const SizeData data{ width, height };
					return Call(Command::SetFrameSize, { { &data, sizeof(data) } }) && control->result != 0;
				}

				std::uint32_t CreateTexture(std::uint32_t width, std::uint32_t height, std::uint32_t levels) override {
					const std::uint32_t texture = nextTexture++;
					if (nextTexture == 0) nextTexture = 1;
					textures[texture] = { width, height, levels };
					const TextureData data{ texture, width, height, levels };
					Send(Command::CreateTexture, { { &data, sizeof(data) } });
					return texture;
				}
				void UpdateTexture(std::uint32_t texture, const void* pixels, std::uint32_t pitch, std::uint32_t level) override {
					const auto found = textures.find(texture);
					if (found == textures.end() || pixels == nullptr) return;
					const UpdateData data{ texture, level, MipLevelSize(found->second.width, level), MipLevelSize(found->second.height, level) };
					SendPicture(Command::UpdateTexture, &data, sizeof(data), pixels, pitch, data.width, data.height);
				}
				void DestroyTexture(std::uint32_t texture) override {
					if (textures.erase(texture) == 0) return;
					const TextureData data{ texture, 0, 0, 0 };
					Send(Command::DestroyTexture, { { &data, sizeof(data) } });
				}
				void CopyFrameToTexture(std::uint32_t texture, std::uint32_t x, std::uint32_t y, std::uint32_t width, std::uint32_t height, std::uint32_t toX,
					std::uint32_t toY) override {
					const CopyData data{ texture, x, y, width, height, toX, toY };
					Send(Command::CopyFrameToTexture, { { &data, sizeof(data) } });
				}
				void ReadTexture(std::uint32_t texture, void* pixels, std::uint32_t pitch) override {
					const auto found = textures.find(texture);
					if (found == textures.end()) return;
					const std::uint32_t width = found->second.width, height = found->second.height;
					const TextureData data{ texture, width, height, 1 };
					ReadPicture(Command::ReadTexture, &data, sizeof(data), pixels, pitch, width, height);
				}

				void UploadFrame(const void* pixels, std::uint32_t pitch) override {
					const SizeData data{ frameWidth, frameHeight };
					SendPicture(Command::UploadFrame, &data, sizeof(data), pixels, pitch, frameWidth, frameHeight);
				}
				void ReadFrame(void* pixels, std::uint32_t pitch) override {
					const SizeData data{ frameWidth, frameHeight };
					ReadPicture(Command::ReadFrame, &data, sizeof(data), pixels, pitch, frameWidth, frameHeight);
				}
				void ReadFrameArea(void* pixels, std::uint32_t pitch, std::uint32_t x, std::uint32_t y, std::uint32_t width, std::uint32_t height) override {
					if (pixels == nullptr || width == 0 || height == 0) return;
					const AreaData data{ x, y, width, height };
					auto* at = static_cast<std::uint8_t*>(pixels) + static_cast<std::size_t>(y) * pitch + static_cast<std::size_t>(x) * 4;
					ReadPicture(Command::ReadFrameArea, &data, sizeof(data), at, pitch, width, height);
				}
				void SaveShownFrame() override { Send(Command::SaveShownFrame, {}); }
				void ReadShownFrame(void* pixels, std::uint32_t pitch) override {
					const SizeData data{ frameWidth, frameHeight };
					ReadPicture(Command::ReadShownFrame, &data, sizeof(data), pixels, pitch, frameWidth, frameHeight);
				}
				void ClearDepth() override { Send(Command::ClearDepth, {}); }
				void ClearFrame(std::uint32_t pixel) override { Send(Command::ClearFrame, { { &pixel, sizeof(pixel) } }); }

				void Draw(const DrawState& state, const Vertex* vertices, std::uint32_t vertexCount, const std::uint16_t* indices, std::uint32_t indexCount) override {
					if (vertices == nullptr || indices == nullptr || vertexCount == 0 || indexCount == 0) return;
					DrawData data{};
					data.state = state;
					data.vertexCount = vertexCount;
					data.indexCount = indexCount;
					const std::uint32_t vertexBytes = vertexCount * static_cast<std::uint32_t>(sizeof(Vertex));
					const std::uint32_t indexBytes = indexCount * 2;
					if (vertexBytes + indexBytes < LargePayload) {
						Send(Command::Draw, { { &data, sizeof(data) }, { vertices, vertexBytes }, { indices, indexBytes } });
						return;
					}
					// A very large draw: its vertices and indices through the transfer area.
					if (!EnsureTransfer(vertexBytes + indexBytes)) return;
					std::memcpy(transfer, vertices, vertexBytes);
					std::memcpy(transfer + vertexBytes, indices, indexBytes);
					Call(Command::Draw, { { &data, sizeof(data) } }, InTransfer);
				}

				void UploadScreen(const void* pixels, std::uint32_t width, std::uint32_t height, std::uint32_t pitch) override {
					const SizeData data{ width, height };
					SendPicture(Command::UploadScreen, &data, sizeof(data), pixels, pitch, width, height);
				}
				void Present(PresentSource source, const PresentRect& target, bool vsync) override {
					if (lost) return;
					// Frame pacing: never more than FramesInFlight presents ahead of the renderer process.
					const DWORD started = GetTickCount();
					while (presentsSent - control->presentsDone.load(std::memory_order_acquire) >= FramesInFlight) {
						HANDLE waits[] = { presentEvent, process };
						const DWORD waited = WaitForMultipleObjects(2, waits, FALSE, 50);
						if (waited == WAIT_OBJECT_0 + 1) return Lose("it ended");
						if (GetTickCount() - started > PresentMilliseconds) return Lose("it stopped showing frames");
					}
					const PresentData data{ source, target, vsync ? 1u : 0u };
					if (Send(Command::Present, { { &data, sizeof(data) } })) ++presentsSent;
				}

				bool TraceAmbientOcclusion(const RaySceneData& scene, const RayTraceSettings& settings, std::uint32_t texture, std::uint32_t reflectionTexture,
					std::uint32_t bounceTexture) override {
					if (!CanRayTrace() || scene.nodes == nullptr || scene.triangles == nullptr) return false;
					TraceData data{};
					data.settings = settings;
					data.texture = texture;
					data.reflectionTexture = reflectionTexture;
					data.bounceTexture = bounceTexture;
					data.nodeCount = scene.nodeCount;
					data.triangleCount = scene.triangleCount;
					data.lightCount = scene.lights != nullptr ? scene.lightCount : 0;
					const std::uint32_t nodeBytes = data.nodeCount * static_cast<std::uint32_t>(sizeof(RayNode));
					const std::uint32_t triangleBytes = data.triangleCount * static_cast<std::uint32_t>(sizeof(RayTriangle));
					const std::uint32_t lightBytes = data.lightCount * static_cast<std::uint32_t>(sizeof(RayLight));
					if (nodeBytes + triangleBytes + lightBytes < LargePayload) {
						return Send(Command::Trace, { { &data, sizeof(data) }, { scene.nodes, nodeBytes }, { scene.triangles, triangleBytes }, { scene.lights, lightBytes } });
					}
					if (!EnsureTransfer(nodeBytes + triangleBytes + lightBytes)) return false;
					std::memcpy(transfer, scene.nodes, nodeBytes);
					std::memcpy(transfer + nodeBytes, scene.triangles, triangleBytes);
					if (lightBytes != 0) std::memcpy(transfer + nodeBytes + triangleBytes, scene.lights, lightBytes);
					return Call(Command::Trace, { { &data, sizeof(data) } }, InTransfer);
				}

			private:
				struct Part {
					const void* data;
					std::uint32_t bytes;
				};
				struct TextureSize {
					std::uint32_t width, height, levels;
				};

				Api api;
				std::string name;
				bool flipsY = false;
				bool canRayTrace = false;
				// The renderer process traces with the card's own structures (Init's reply, values[3]): no tree is sent.
				bool treeless = false;
				// The renderer process's backend can make bloom (Init's reply, values[4]).
				bool canBloom = false;
				// And screen-space ambient occlusion (values[5]).
				bool canScreenAo = false;
				// BeginInit: the window Init was sent for, and that command's number, until Init takes the reply.
				HWND begunWindow = nullptr;
				std::uint32_t initAsked = 0;
				std::wstring baseName;
				HANDLE mapping = nullptr;
				std::uint8_t* memory = nullptr;
				Control* control = nullptr;
				std::uint8_t* ring = nullptr;
				HANDLE dataEvent = nullptr, spaceEvent = nullptr, replyEvent = nullptr, presentEvent = nullptr;
				HANDLE process = nullptr;
				HANDLE job = nullptr;
				std::uint32_t sequence = 0;
				std::uint32_t presentsSent = 0;
				HANDLE transferMapping = nullptr;
				std::uint8_t* transfer = nullptr;
				std::uint32_t transferBytes = 0;
				std::uint32_t transferCount = 0;
				std::unordered_map<std::uint32_t, TextureSize> textures;
				std::uint32_t nextTexture = 1;
				std::uint32_t frameWidth = 0, frameHeight = 0;
				std::vector<std::uint8_t> packed;

				void Lose(const char* why) {
					if (lost) return;
					lost = true;
					// How it ended, when it has: a crash leaves its exception code (0xC0000005: a bad memory access).
					std::string ending;
					DWORD code = 0;
					if (process != nullptr && WaitForSingleObject(process, 0) == WAIT_OBJECT_0 && GetExitCodeProcess(process, &code)) {
						char text[48];
						std::snprintf(text, sizeof(text), ", exit code 0x%08lX", static_cast<unsigned long>(code));
						ending = text;
					}
					Logger::Warning(std::string("Renderer process: lost (") + why + ending + "); nothing more is drawn through it.");
				}

				// The shared memory, its events and the renderer process, tied to the game so it ends with it.
				bool Start() {
					static std::uint32_t started = 0;
					baseName = L"Local\\KeeperForge2Renderer-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(++started);
					const std::wstring program = ModuleFolder() + ProgramName;
					if (GetFileAttributesW(program.c_str()) == INVALID_FILE_ATTRIBUTES) {
						Logger::Warning("Renderer process: " + Narrow(program) + " is missing (it is built by the x64 presets and goes beside KeeperForge2.dll).");
						return false;
					}
					mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, MappingBytes, (baseName + MemorySuffix).c_str());
					memory = mapping ? static_cast<std::uint8_t*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, MappingBytes)) : nullptr;
					if (memory == nullptr) {
						Logger::Warning("Renderer process: no shared memory for it (error " + std::to_string(GetLastError()) + ").");
						Stop();
						return false;
					}
					// Fresh pages are zero, which is every counter's starting value.
					control = reinterpret_cast<Control*>(memory);
					control->version = ProtocolVersion;
					control->gameProcessId = GetCurrentProcessId();
					ring = memory + ControlBytes;
					dataEvent = CreateEventW(nullptr, FALSE, FALSE, (baseName + DataEventSuffix).c_str());
					spaceEvent = CreateEventW(nullptr, FALSE, FALSE, (baseName + SpaceEventSuffix).c_str());
					replyEvent = CreateEventW(nullptr, FALSE, FALSE, (baseName + ReplyEventSuffix).c_str());
					presentEvent = CreateEventW(nullptr, FALSE, FALSE, (baseName + PresentEventSuffix).c_str());
					if (!dataEvent || !spaceEvent || !replyEvent || !presentEvent) {
						Logger::Warning("Renderer process: no events for it (error " + std::to_string(GetLastError()) + ").");
						Stop();
						return false;
					}
					// The renderer process ends when the game does, even if the game crashes.
					job = CreateJobObjectW(nullptr, nullptr);
					if (job != nullptr) {
						JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
						limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
						SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
					}
					std::wstring command = L"\"" + program + L"\" \"" + baseName + L"\" " + std::to_wstring(GetCurrentProcessId());
					STARTUPINFOW startup{ sizeof(startup) };
					PROCESS_INFORMATION made{};
					// Started in the game's own working folder (the game folder), where KeeperForge2\ is.
					if (!CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr,
						&startup, &made)) {
						Logger::Warning("Renderer process: could not start " + Narrow(program) + " (error " + std::to_string(GetLastError()) + ").");
						Stop();
						return false;
					}
					if (job != nullptr && !AssignProcessToJobObject(job, made.hProcess)) {
						Logger::Debug("Renderer process: could not tie it to the game (error " + std::to_string(GetLastError()) + "); it still ends when the game does.");
					}
					ResumeThread(made.hThread);
					CloseHandle(made.hThread);
					process = made.hProcess;
					runningProcessId = made.dwProcessId;
					Logger::Info("Renderer process: started " + Narrow(program) + " (process " + std::to_string(made.dwProcessId) + ").");
					return true;
				}

				void Stop() {
					if (process != nullptr) {
						runningProcessId = 0;
						if (!lost && control != nullptr) {
							Send(Command::Quit, {});
							if (WaitForSingleObject(process, 3000) != WAIT_OBJECT_0) TerminateProcess(process, 1);
						}
						else TerminateProcess(process, 1);
						CloseHandle(process);
						process = nullptr;
					}
					if (job != nullptr) {
						CloseHandle(job);
						job = nullptr;
					}
					for (HANDLE* event : { &dataEvent, &spaceEvent, &replyEvent, &presentEvent }) {
						if (*event != nullptr) CloseHandle(*event);
						*event = nullptr;
					}
					if (transfer != nullptr) UnmapViewOfFile(transfer);
					if (transferMapping != nullptr) CloseHandle(transferMapping);
					transfer = nullptr;
					transferMapping = nullptr;
					transferBytes = 0;
					if (memory != nullptr) UnmapViewOfFile(memory);
					if (mapping != nullptr) CloseHandle(mapping);
					memory = nullptr;
					mapping = nullptr;
					control = nullptr;
					ring = nullptr;
				}

				// Waits until the ring has bytes free; false if the renderer process is gone.
				bool WaitForSpace(std::uint32_t bytes) {
					const DWORD started = GetTickCount();
					for (;;) {
						const std::uint32_t used = control->written.load(std::memory_order_relaxed) - control->read.load(std::memory_order_acquire);
						if (RingBytes - used >= bytes) return true;
						control->writerWaiting.store(1, std::memory_order_seq_cst);
						const std::uint32_t usedAgain = control->written.load(std::memory_order_relaxed) - control->read.load(std::memory_order_seq_cst);
						if (RingBytes - usedAgain < bytes) {
							HANDLE waits[] = { spaceEvent, process };
							const DWORD waited = WaitForMultipleObjects(2, waits, FALSE, 50);
							control->writerWaiting.store(0, std::memory_order_relaxed);
							if (waited == WAIT_OBJECT_0 + 1) {
								Lose("it ended");
								return false;
							}
							if (GetTickCount() - started > SpaceMilliseconds) {
								Lose("it stopped taking commands");
								return false;
							}
						}
						else control->writerWaiting.store(0, std::memory_order_relaxed);
					}
				}

				// One command into the ring (its parts one after another); false if it could not be sent.
				bool Send(Command command, std::initializer_list<Part> parts, std::uint32_t flags = 0) {
					if (lost || control == nullptr) return false;
					std::uint32_t payload = 0;
					for (const Part& part : parts) payload += part.bytes;
					const std::uint32_t bytes = PaddedSize(static_cast<std::uint32_t>(sizeof(CommandHeader)) + payload);
					if (bytes > RingBytes / 2) {
						Logger::Warning("Renderer process: a command too large for the ring was dropped.");
						return false;
					}
					std::uint32_t written = control->written.load(std::memory_order_relaxed);
					std::uint32_t offset = written % RingBytes;
					// Not enough room before the ring's end: the rest is skipped (a Wrap header, or nothing when under 16 bytes).
					if (RingBytes - offset < bytes) {
						const std::uint32_t rest = RingBytes - offset;
						if (!WaitForSpace(rest + bytes)) return false;
						if (rest >= sizeof(CommandHeader)) {
							CommandHeader wrap{ Command::Wrap, rest, 0, 0 };
							std::memcpy(ring + offset, &wrap, sizeof(wrap));
						}
						written += rest;
						offset = 0;
					}
					else if (!WaitForSpace(bytes)) return false;
					CommandHeader header{ command, bytes, ++sequence, flags };
					std::memcpy(ring + offset, &header, sizeof(header));
					std::uint32_t at = offset + static_cast<std::uint32_t>(sizeof(header));
					for (const Part& part : parts) {
						if (part.bytes != 0 && part.data != nullptr) std::memcpy(ring + at, part.data, part.bytes);
						at += part.bytes;
					}
					control->written.store(written + bytes, std::memory_order_seq_cst);
					if (control->readerWaiting.load(std::memory_order_seq_cst) != 0) SetEvent(dataEvent);
					return true;
				}

				// A command whose reply is waited for; false if it was not answered.
				bool Call(Command command, std::initializer_list<Part> parts, std::uint32_t flags = 0) {
					if (!Send(command, parts, flags | WantsReply)) return false;
					SetEvent(dataEvent);
					return WaitForReply(sequence);
				}
				// Waits for the reply to the command numbered asked; false if it was not answered.
				bool WaitForReply(std::uint32_t asked) {
					const DWORD started = GetTickCount();
					while (static_cast<std::int32_t>(control->replied.load(std::memory_order_acquire) - asked) < 0) {
						HANDLE waits[] = { replyEvent, process };
						const DWORD waited = WaitForMultipleObjects(2, waits, FALSE, 50);
						if (waited == WAIT_OBJECT_0 + 1) {
							Lose("it ended");
							return false;
						}
						if (GetTickCount() - started > ReplyMilliseconds) {
							Lose("it stopped answering");
							return false;
						}
					}
					return true;
				}

				// The transfer area at least bytes large (made again larger, and the renderer process told).
				bool EnsureTransfer(std::uint32_t bytes) {
					if (lost || control == nullptr) return false;
					if (transferBytes >= bytes && transfer != nullptr) return true;
					const std::uint32_t size = ((std::max)(bytes, LargePayload) + 0xFFFFFu) & ~0xFFFFFu;
					const std::wstring transferName = baseName + L"-Transfer-" + std::to_wstring(++transferCount);
					HANDLE madeMapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, size, transferName.c_str());
					auto* made = madeMapping ? static_cast<std::uint8_t*>(MapViewOfFile(madeMapping, FILE_MAP_ALL_ACCESS, 0, 0, size)) : nullptr;
					if (made == nullptr) {
						if (madeMapping != nullptr) CloseHandle(madeMapping);
						Logger::Warning("Renderer process: no transfer area of " + std::to_string(size / (1024 * 1024)) + " MB (error " + std::to_string(GetLastError()) + ").");
						return false;
					}
					TransferData data{};
					data.bytes = size;
					wcsncpy_s(data.name, transferName.c_str(), _TRUNCATE);
					const bool told = Call(Command::UseTransfer, { { &data, sizeof(data) } }) && control->result != 0;
					if (transfer != nullptr) UnmapViewOfFile(transfer);
					if (transferMapping != nullptr) CloseHandle(transferMapping);
					transfer = made;
					transferMapping = madeMapping;
					transferBytes = size;
					return told;
				}

				// A picture (rows of width texels at pitch) sent after head: in the ring when small, else through the transfer
				// area (waiting until the renderer process has taken it).
				void SendPicture(Command command, const void* head, std::uint32_t headBytes, const void* pixels, std::uint32_t pitch, std::uint32_t width,
					std::uint32_t height, std::uint32_t bytesPerTexel = 4) {
					if (pixels == nullptr || width == 0 || height == 0 || lost) return;
					const std::uint32_t row = width * bytesPerTexel;
					const std::uint32_t bytes = row * height;
					const auto* from = static_cast<const std::uint8_t*>(pixels);
					if (bytes < LargePayload) {
						if (pitch == row) {
							Send(command, { { head, headBytes }, { pixels, bytes } });
							return;
						}
						packed.resize(bytes);
						for (std::uint32_t y = 0; y < height; ++y) std::memcpy(packed.data() + static_cast<std::size_t>(y) * row, from + static_cast<std::size_t>(y) * pitch, row);
						Send(command, { { head, headBytes }, { packed.data(), bytes } });
						return;
					}
					if (!EnsureTransfer(bytes)) return;
					for (std::uint32_t y = 0; y < height; ++y) std::memcpy(transfer + static_cast<std::size_t>(y) * row, from + static_cast<std::size_t>(y) * pitch, row);
					Call(command, { { head, headBytes } }, InTransfer);
				}

				// A picture read back: the renderer process writes it into the transfer area, rows packed; copied out here at
				// pitch. Black if the renderer process is lost.
				void ReadPicture(Command command, const void* head, std::uint32_t headBytes, void* pixels, std::uint32_t pitch, std::uint32_t width,
					std::uint32_t height) {
					if (pixels == nullptr || width == 0 || height == 0) return;
					const std::uint32_t row = width * 4;
					auto* to = static_cast<std::uint8_t*>(pixels);
					if (!lost && EnsureTransfer(row * height) && Call(command, { { head, headBytes } }) && control->result != 0) {
						for (std::uint32_t y = 0; y < height; ++y) std::memcpy(to + static_cast<std::size_t>(y) * pitch, transfer + static_cast<std::size_t>(y) * row, row);
						return;
					}
					for (std::uint32_t y = 0; y < height; ++y) std::memset(to + static_cast<std::size_t>(y) * pitch, 0, row);
				}
		};
	}

	std::unique_ptr<Backend> CreateRemoteBackend(Api api) { return std::make_unique<RemoteBackend>(api); }

	bool RemoteBackendLost(const Backend& backend) {
		const auto* remote = dynamic_cast<const RemoteBackend*>(&backend);
		return remote != nullptr && remote->lost;
	}

	bool IsRemoteBackend(const Backend& backend) { return dynamic_cast<const RemoteBackend*>(&backend) != nullptr; }

	std::uint32_t RendererProcessId() { return runningProcessId; }
}
