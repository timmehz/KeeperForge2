// KeeperForge2Renderer.exe: the 64-bit renderer process (docs/game/renderer-process.md). Started by the runtime's
// RemoteBackend with the base name of its shared memory and events and the game's process id. It reads the commands the
// game's side writes (RemoteProtocol.h) and runs a real backend (DirectX 11, DirectX 12 or Vulkan, RendererCore) on the
// game's window. It ends on Quit, or when the game's process ends.
#include "Backend.h"
#include "DrawShaper.h"
#include "PictureFiles.h"
#include "RayScene.h"
#include "RemoteProtocol.h"
#include "TextureUpscale.h"
#include "Logger.h"
#include "Paths.h"
#include <Windows.h>
#include <algorithm>
#include <shellapi.h>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

using namespace KeeperForge2;
using namespace KeeperForge2::Render;
using namespace KeeperForge2::Render::Remote;

namespace {
	// A crash in the renderer process (often inside a graphics driver): where, written to its log before it ends. The
	// game then finds it gone and goes on drawing in its own process (docs/game/renderer-process.md, step 4).
	LONG WINAPI LogCrash(EXCEPTION_POINTERS* info) {
		const auto* record = info != nullptr ? info->ExceptionRecord : nullptr;
		if (record == nullptr) return EXCEPTION_CONTINUE_SEARCH;
		HMODULE module = nullptr;
		wchar_t modulePath[MAX_PATH] = L"?";
		GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
			static_cast<LPCWSTR>(record->ExceptionAddress), &module);
		if (module != nullptr) GetModuleFileNameW(module, modulePath, MAX_PATH);
		const wchar_t* slash = std::wcsrchr(modulePath, L'\\');
		const wchar_t* moduleName = slash != nullptr ? slash + 1 : modulePath;
		char name[MAX_PATH]{};
		WideCharToMultiByte(CP_UTF8, 0, moduleName, -1, name, sizeof(name) - 1, nullptr, nullptr);
		char text[512];
		std::snprintf(text, sizeof(text), "Renderer process: crashed, exception 0x%08lX at %s+0x%llX.", static_cast<unsigned long>(record->ExceptionCode), name,
			static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(record->ExceptionAddress) - reinterpret_cast<std::uintptr_t>(module)));
		Logger::ErrorAndContinue(text);
		return EXCEPTION_EXECUTE_HANDLER;
	}

	// A texture the game's side numbered: its handle on the card, its size and mip levels as the game made it, and
	// texture_upscale's state here: how many times larger the card's copy is now (1: as the game made it), the key of a
	// sharper copy being made (0: none), and how often the game changed the picture after it was handed over (past
	// MostUpscaleChanges it is not upscaled again: a texture the game keeps drawing on).
	struct Texture {
		std::uint32_t handle;
		std::uint32_t width;
		std::uint32_t height;
		std::uint32_t levels;
		std::uint32_t scale = 1;
		std::uint64_t pendingKey = 0;
		std::uint32_t changes = 0;
		bool handedOver = false;
	};
	constexpr std::uint32_t MostUpscaleChanges = 2;

	class Server {
		public:
			std::wstring baseName;
			HANDLE game = nullptr;

			bool Open() {
				mapping = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, (baseName + MemorySuffix).c_str());
				memory = mapping ? static_cast<std::uint8_t*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, MappingBytes)) : nullptr;
				if (memory == nullptr) {
					Logger::Warning("Renderer process: could not open the game's shared memory (error " + std::to_string(GetLastError()) + ").");
					return false;
				}
				control = reinterpret_cast<Control*>(memory);
				ring = memory + ControlBytes;
				if (control->version != ProtocolVersion) {
					Logger::Warning("Renderer process: the game's KeeperForge2 speaks protocol " + std::to_string(control->version) + ", this program "
						+ std::to_string(ProtocolVersion) + " (KeeperForge2.dll and KeeperForge2Renderer.exe must come from the same build).");
					return false;
				}
				constexpr DWORD access = EVENT_MODIFY_STATE | SYNCHRONIZE;
				dataEvent = OpenEventW(access, FALSE, (baseName + DataEventSuffix).c_str());
				spaceEvent = OpenEventW(access, FALSE, (baseName + SpaceEventSuffix).c_str());
				replyEvent = OpenEventW(access, FALSE, (baseName + ReplyEventSuffix).c_str());
				presentEvent = OpenEventW(access, FALSE, (baseName + PresentEventSuffix).c_str());
				if (!dataEvent || !spaceEvent || !replyEvent || !presentEvent) {
					Logger::Warning("Renderer process: could not open the game's events (error " + std::to_string(GetLastError()) + ").");
					return false;
				}
				return true;
			}

			// Reads and runs commands until Quit or the game's end.
			void Run() {
				std::uint32_t read = control->read.load(std::memory_order_relaxed);
				LARGE_INTEGER frequency{};
				QueryPerformanceFrequency(&frequency);
				ticksPerMs = static_cast<double>(frequency.QuadPart) / 1000.0;
				statsStart = Now();
				for (;;) {
					if (control->written.load(std::memory_order_acquire) == read) {
						control->readerWaiting.store(1, std::memory_order_seq_cst);
						if (control->written.load(std::memory_order_seq_cst) == read) {
							HANDLE waits[] = { dataEvent, game };
							// While sharper textures are being made, wake often to swap them in even when the game sends nothing.
							const std::int64_t idleFrom = Now();
							const DWORD waited = WaitForMultipleObjects(2, waits, FALSE, upscaling.empty() ? 1000 : 20);
							stats.spent[static_cast<int>(Work::Waiting)] += Now() - idleFrom;
						if (!upscaling.empty()) SwapInUpscaled();
							control->readerWaiting.store(0, std::memory_order_relaxed);
							if (waited == WAIT_OBJECT_0 + 1) {
								Logger::Info("Renderer process: the game ended.");
								return;
							}
						}
						else control->readerWaiting.store(0, std::memory_order_relaxed);
						continue;
					}
					const std::uint32_t offset = read % RingBytes;
					const std::uint32_t rest = RingBytes - offset;
					// Under a header's room before the ring's end: skipped, the next command is at the start.
					if (rest < sizeof(CommandHeader)) {
						Advance(read, rest);
						continue;
					}
					CommandHeader header;
					std::memcpy(&header, ring + offset, sizeof(header));
					if (header.command == Command::Wrap) {
						Advance(read, rest);
						continue;
					}
					if (header.bytes < sizeof(CommandHeader) || header.bytes > rest) {
						Logger::Warning("Renderer process: a command of " + std::to_string(header.bytes) + " bytes does not fit; stopping.");
						return;
					}
					const std::uint8_t* payload = ring + offset + sizeof(CommandHeader);
					const std::uint32_t payloadBytes = header.bytes - static_cast<std::uint32_t>(sizeof(CommandHeader));
					const bool quit = header.command == Command::Quit;
					control->result = 1;
					if (!quit) {
						const std::int64_t from = Now();
						Handle(header, payload, payloadBytes);
						stats.spent[static_cast<int>(WorkOf(header.command))] += Now() - from;
						if (header.command == Command::Present) LogStats();
					}
					if (header.flags & WantsReply) {
						control->replied.store(header.sequence, std::memory_order_release);
						SetEvent(replyEvent);
					}
					Advance(read, header.bytes);
					if (quit) {
						Logger::Info("Renderer process: asked to stop.");
						return;
					}
				}
			}

			// Where the renderer process's time goes (for the log, every 10 s): the game waits at its present when this side
			// is FramesInFlight presents behind, so this shows what holds it back. Shaping is model smoothing and fog shaping
			// (DrawShaper), drawing the backend's draws (recording them for the card), ray tracing the scene's making and the
			// trace, presenting the backend's present (it waits there when the card is behind), waiting the time with nothing
			// from the game.
			enum class Work { Shaping, Drawing, RayTracing, Presenting, Textures, ReadBacks, Other, Waiting, Count };
			static constexpr const char* WorkNames[] = { "shaping", "drawing", "ray tracing", "presenting", "textures", "read backs", "other",
				"waiting for the game" };
			struct Stats {
				std::int64_t spent[static_cast<int>(Work::Count)]{};
				std::uint32_t presents = 0;
			};
			Stats stats;
			std::int64_t statsStart = 0;
			double ticksPerMs = 1.0;
			static std::int64_t Now() {
				LARGE_INTEGER now{};
				QueryPerformanceCounter(&now);
				return now.QuadPart;
			}
			static Work WorkOf(Command command) {
				switch (command) {
					case Command::Draw: case Command::ClearDepth: case Command::ClearFrame: case Command::UploadFrame: case Command::UploadScreen:
					case Command::ShapedDraw: case Command::MakeBloom: case Command::MakeScreenAo: case Command::KeepWorld:
						return Work::Drawing;
					case Command::ShapeData:
						return Work::Shaping;
					case Command::Trace: case Command::RayBegin: case Command::RayCollectNext: case Command::TraceCollected: case Command::RayDrop:
						return Work::RayTracing;
					case Command::Present:
						return Work::Presenting;
					case Command::CreateTexture: case Command::UpdateTexture: case Command::UpdateTextureWhole: case Command::DestroyTexture:
					case Command::UpscaleTexture: case Command::CopyFrameToTexture:
						return Work::Textures;
					case Command::ReadTexture: case Command::ReadFrame: case Command::ReadFrameArea: case Command::ReadShownFrame: case Command::SaveShownFrame:
						return Work::ReadBacks;
					default:
						return Work::Other;
				}
			}
			void LogStats() {
				++stats.presents;
				const double elapsedMs = static_cast<double>(Now() - statsStart) / ticksPerMs;
				if (elapsedMs < 10000.0) return;
				std::string line = "Renderer process: last " + std::to_string(static_cast<int>(elapsedMs / 1000.0 + 0.5)) + " s, "
					+ std::to_string(stats.presents) + " frames; per frame:";
				for (int i = 0; i < static_cast<int>(Work::Count); ++i) {
					char part[64];
					std::snprintf(part, sizeof(part), "%s %s %.2f ms", i == 0 ? "" : ",", WorkNames[i],
						static_cast<double>(stats.spent[i]) / ticksPerMs / (std::max)(stats.presents, 1u));
					line += part;
				}
				Logger::Debug(line + ".");
				stats = {};
				statsStart = Now();
			}

			void Close() {
				backend.reset();
				if (transfer != nullptr) UnmapViewOfFile(transfer);
				if (transferMapping != nullptr) CloseHandle(transferMapping);
				if (memory != nullptr) UnmapViewOfFile(memory);
				if (mapping != nullptr) CloseHandle(mapping);
			}

		private:
			HANDLE mapping = nullptr;
			std::uint8_t* memory = nullptr;
			Control* control = nullptr;
			std::uint8_t* ring = nullptr;
			HANDLE dataEvent = nullptr, spaceEvent = nullptr, replyEvent = nullptr, presentEvent = nullptr;
			HANDLE transferMapping = nullptr;
			std::uint8_t* transfer = nullptr;
			std::uint32_t transferBytes = 0;
			std::unique_ptr<Backend> backend;
			std::unordered_map<std::uint32_t, Texture> textures;
			// Textures with a sharper copy being made (their numbers), and the mip levels' working pictures.
			std::vector<std::uint32_t> upscaling;
			std::vector<std::uint32_t> mipScratch[2];
			// UpdateTextureWhole's texels turned into 32-bit BGRA.
			std::vector<std::uint32_t> convertScratch;
			bool upscaleLogged = false;
			// Model smoothing and fog shaping for the game's draws (ShapedDraw), with the fog's tiles the game sends.
			DrawShaper shaper{ "Renderer process: " };
			bool shapingLogged = false;
			// The ray tracer's scene, made here from the game's draws (RayBegin, RayCollectNext, TraceCollected): the material
			// the next draw goes in as (below 0: none), the game's own triangles of a shaped draw, and the traces done.
			RayScene rayScene;
			float rayNext = -1.0f;
			std::vector<std::uint16_t> rayOwnTriangles;
			std::vector<std::uint32_t> rayFill;
			std::uint32_t rayTraces = 0;
			bool rayFailureLogged = false;
			// A draw's own triangles into the scene, when the game marked it.
			void RayTake(const Vertex* vertices, std::uint32_t vertexCount, const std::uint16_t* indices, std::uint32_t indexCount) {
				if (rayNext < 0.0f) return;
				if (rayScene.Begun()) rayScene.Add(vertices, vertexCount, indices, indexCount, rayNext);
				rayNext = -1.0f;
			}
			// A texture of the game's numbering filled with one color (nothing traced: the overlay then changes nothing).
			void Fill(std::uint32_t texture, std::uint32_t pixel) {
				const auto found = textures.find(texture);
				if (found == textures.end()) return;
				rayFill.assign(static_cast<std::size_t>(found->second.width) * found->second.height, pixel);
				backend->UpdateTexture(found->second.handle, rayFill.data(), found->second.width * 4, 0);
			}
			void TraceCollected(const TraceCollectedData& data, const RayLight* lights) {
				bool traced = false;
				if (rayScene.Begun() && rayScene.TriangleCount() > 0) {
					LARGE_INTEGER frequency{}, started{}, built{};
					QueryPerformanceFrequency(&frequency);
					QueryPerformanceCounter(&started);
					const bool tree = backend->NeedsRayTree();
					rayScene.Build(tree);
					QueryPerformanceCounter(&built);
					RaySceneData scene = rayScene.Data();
					scene.lights = data.lightCount != 0 ? lights : nullptr;
					scene.lightCount = data.lightCount;
					// The reaches came in typical edges; the scene's figures are its own (as the layer fills them in for
					// TraceAmbientOcclusion).
					RayTraceSettings settings = data.settings;
					const float edge = rayScene.TypicalEdge();
					settings.radius = (std::max)(edge * data.settings.radius, 1e-6f);
					settings.reflectReach = (std::max)(edge, 0.05f) * data.settings.reflectReach;
					settings.bounceReach = (std::max)(edge, 0.05f) * data.settings.bounceReach;
					settings.centerX = rayScene.CenterX();
					settings.centerY = rayScene.CenterY();
					settings.focal = rayScene.Focal();
					settings.nodeCount = scene.nodeCount;
					settings.triangleCount = scene.triangleCount;
					settings.lightCount = scene.lightCount;
					traced = backend->TraceAmbientOcclusion(scene, settings, Real(data.texture), Real(data.reflectionTexture), Real(data.bounceTexture));
					if (traced && (rayTraces < 3 || rayTraces % 600 == 0)) {
						char line[256];
						std::snprintf(line, sizeof(line), "Renderer process: ray tracing %ux%u from %u triangles (%s, made in %.2f ms), %u lights, reach %.4g.",
							settings.width, settings.height, scene.triangleCount, tree ? (std::to_string(scene.nodeCount) + " tree nodes").c_str()
							: "no tree: the card builds its own", static_cast<double>(built.QuadPart - started.QuadPart) * 1000.0 / static_cast<double>(frequency.QuadPart),
							settings.lightCount, settings.radius);
						Logger::Debug(line);
					}
					if (traced) ++rayTraces;
				}
				if (!traced) {
					if (!rayFailureLogged && rayScene.TriangleCount() > 0) {
						rayFailureLogged = true;
						Logger::Warning(std::string("Renderer process: ") + backend->Name() + " could not trace a frame; it is shown without ray tracing.");
					}
					// Lighting white (frame times 1), bounce and reflections clear: the overlay changes nothing.
					Fill(data.texture, 0xFFFFFFFFu);
					Fill(data.reflectionTexture, 0);
					Fill(data.bounceTexture, 0);
				}
				rayScene.Clear();
				rayNext = -1.0f;
			}

			// texture_upscale: the sharper copies the worker has finished take their textures' place on the card, with mip
			// levels made from them (when the texture has mip levels). The game's side keeps using the same number.
			void SwapInUpscaled() {
				for (std::size_t i = 0; i < upscaling.size();) {
					const auto found = textures.find(upscaling[i]);
					if (found == textures.end() || found->second.pendingKey == 0) {
						upscaling.erase(upscaling.begin() + static_cast<std::ptrdiff_t>(i));
						continue;
					}
					Texture& texture = found->second;
					const auto picture = FindUpscaled(texture.pendingKey);
					if (!picture) {
						++i;
						continue;
					}
					texture.pendingKey = 0;
					upscaling.erase(upscaling.begin() + static_cast<std::ptrdiff_t>(i));
					const std::uint32_t levels = texture.levels > 1 ? MipLevelCount(picture->width, picture->height) : 1;
					const std::uint32_t made = backend->CreateTexture(picture->width, picture->height, levels);
					if (made == 0) continue;
					backend->UpdateTexture(made, picture->pixels.data(), picture->width * 4, 0);
					if (levels > 1) MakeMips(made, picture->pixels.data(), picture->width, picture->height, levels);
					if (texture.handle != 0) backend->DestroyTexture(texture.handle);
					texture.handle = made;
					texture.scale = picture->width / texture.width;
					if (!upscaleLogged) {
						upscaleLogged = true;
						Logger::Debug("Renderer process: texture upscaling is drawing (first: " + std::to_string(texture.width) + "x" + std::to_string(texture.height)
							+ " made " + std::to_string(picture->width) + "x" + std::to_string(picture->height) + ").");
					}
				}
			}
			// The rest of a texture's mip levels from its top level, each made from the one above it.
			void MakeMips(std::uint32_t handle, const std::uint32_t* top, std::uint32_t width, std::uint32_t height, std::uint32_t levels) {
				const std::size_t count = static_cast<std::size_t>(width) * height;
				bool binaryAlpha = true;
				for (std::size_t i = 0; i < count && binaryAlpha; ++i) {
					const std::uint32_t alpha = top[i] >> 24;
					binaryAlpha = alpha == 0 || alpha == 255;
				}
				mipScratch[0].resize(count);
				mipScratch[1].resize(count);
				const std::uint32_t* from = top;
				for (std::uint32_t level = 1; level < levels; ++level) {
					std::uint32_t* to = mipScratch[level & 1].data();
					HalveMip(from, width, height, to, binaryAlpha);
					width = MipLevelSize(width, 1);
					height = MipLevelSize(height, 1);
					backend->UpdateTexture(handle, to, width * 4, level);
					from = to;
				}
			}
			// The game changed a texture's picture (or copies into it): a sharper copy is of the old one, so the card's copy
			// goes back to the game's size (and mip levels) before the change is applied.
			void BackToGameSize(Texture& texture) {
				if (texture.handedOver) {
					texture.handedOver = false;
					++texture.changes;
				}
				texture.pendingKey = 0;
				if (texture.scale == 1) return;
				const std::uint32_t made = backend->CreateTexture(texture.width, texture.height, texture.levels);
				if (texture.handle != 0) backend->DestroyTexture(texture.handle);
				texture.handle = made;
				texture.scale = 1;
			}
			std::uint32_t frameWidth = 0, frameHeight = 0;
			// ReadFrameArea fills a picture of the whole frame; the rectangle is copied out of it.
			std::vector<std::uint8_t> frame;
			// ReadTexture of a sharper copy: its whole picture, before it is brought back to the game's size.
			std::vector<std::uint32_t> frameOfTexture;

			void Advance(std::uint32_t& read, std::uint32_t bytes) {
				read += bytes;
				control->read.store(read, std::memory_order_seq_cst);
				if (control->writerWaiting.load(std::memory_order_seq_cst) != 0) SetEvent(spaceEvent);
			}
			// The card's handle of a texture the game's side numbered (0 if it could not be made).
			std::uint32_t Real(std::uint32_t texture) const {
				const auto found = textures.find(texture);
				return found == textures.end() ? 0 : found->second.handle;
			}
			// A texture the game's side will lay over the frame filled with one pixel, when what should be in it could not be
			// made here (the game's side cannot tell): white for ambient occlusion (nothing darkened), black for bloom (no glow).
			void FillTexture(std::uint32_t texture, std::uint32_t pixel) {
				const auto found = textures.find(texture);
				if (found == textures.end() || found->second.handle == 0) return;
				std::vector<std::uint32_t> picture(static_cast<std::size_t>(found->second.width) * found->second.height, pixel);
				backend->UpdateTexture(found->second.handle, picture.data(), found->second.width * 4);
			}
			void SetText(const std::string& text) {
				std::memset(control->text, 0, sizeof(control->text));
				std::memcpy(control->text, text.data(), (std::min)(text.size(), sizeof(control->text) - 1));
			}
			// Where a command's bulk data is: after its fixed part in the ring, or in the transfer area.
			const std::uint8_t* Bulk(const CommandHeader& header, const std::uint8_t* payload, std::size_t fixed) const {
				return (header.flags & InTransfer) ? transfer : payload + fixed;
			}
			bool TransferHolds(std::size_t bytes) const { return transfer != nullptr && bytes <= transferBytes; }

			void Handle(const CommandHeader& header, const std::uint8_t* payload, std::uint32_t payloadBytes) {
				const auto take = [&](auto& to) {
					if (payloadBytes < sizeof(to)) return false;
					std::memcpy(&to, payload, sizeof(to));
					return true;
				};
				if (header.command == Command::Init) return Init(payload, payloadBytes);
				if (header.command == Command::UseTransfer) return UseTransfer(payload, payloadBytes);
				if (!backend) {
					control->result = 0;
					return;
				}
				switch (header.command) {
					case Command::SetFrameSize: {
						SizeData data{};
						if (!take(data)) break;
						control->result = backend->SetFrameSize(data.width, data.height) ? 1 : 0;
						frameWidth = data.width;
						frameHeight = data.height;
						frame.assign(static_cast<std::size_t>(frameWidth) * frameHeight * 4, 0);
						break;
					}
					case Command::CreateTexture: {
						TextureData data{};
						if (!take(data)) break;
						Texture made{};
						made.handle = backend->CreateTexture(data.width, data.height, data.levels);
						made.width = data.width;
						made.height = data.height;
						made.levels = data.levels;
						textures[data.texture] = made;
						break;
					}
					case Command::UpdateTexture: {
						UpdateData data{};
						if (!take(data)) break;
						const auto found = textures.find(data.texture);
						if (found == textures.end()) break;
						if (data.level == 0) BackToGameSize(found->second);
						// Mip levels of the game's size only fit while the card's copy is the game's size.
						else if (found->second.scale != 1) break;
						if (found->second.handle != 0) backend->UpdateTexture(found->second.handle, Bulk(header, payload, sizeof(data)), data.width * 4, data.level);
						break;
					}
					case Command::UpdateTextureWhole: {
						WholeTextureData data{};
						if (!take(data)) break;
						const auto found = textures.find(data.texture);
						if (found == textures.end() || data.width != found->second.width || data.height != found->second.height) break;
						const std::size_t count = static_cast<std::size_t>(data.width) * data.height;
						const std::uint8_t* texels = Bulk(header, payload, sizeof(data));
						if ((header.flags & InTransfer) ? !TransferHolds(count * TexelBytes(data.format)) : sizeof(data) + count * TexelBytes(data.format) > payloadBytes) break;
						BackToGameSize(found->second);
						if (found->second.handle == 0) break;
						// The game's texels as the card takes them, then the mip levels from them (as the layer made them).
						const std::uint32_t* top = reinterpret_cast<const std::uint32_t*>(texels);
						if (data.format != TexelFormat::Bgra) {
							convertScratch.resize(count);
							ConvertTexels(texels, static_cast<std::uint32_t>(count), data.format, convertScratch.data());
							top = convertScratch.data();
						}
						backend->UpdateTexture(found->second.handle, top, data.width * 4, 0);
						if (data.mips != 0 && found->second.levels > 1) MakeMips(found->second.handle, top, data.width, data.height, found->second.levels);
						break;
					}
					case Command::DestroyTexture: {
						TextureData data{};
						if (!take(data)) break;
						if (const std::uint32_t handle = Real(data.texture)) backend->DestroyTexture(handle);
						textures.erase(data.texture);
						break;
					}
					case Command::CopyFrameToTexture: {
						CopyData data{};
						if (!take(data)) break;
						const auto found = textures.find(data.texture);
						if (found == textures.end()) break;
						BackToGameSize(found->second);
						if (found->second.handle != 0) backend->CopyFrameToTexture(found->second.handle, data.x, data.y, data.width, data.height, data.toX, data.toY);
						break;
					}
					case Command::ReadTexture: {
						TextureData data{};
						const auto found = take(data) ? textures.find(data.texture) : textures.end();
						if (found == textures.end() || found->second.handle == 0
							|| !TransferHolds(static_cast<std::size_t>(found->second.width) * found->second.height * 4)) {
							control->result = 0;
							break;
						}
						const Texture& texture = found->second;
						if (texture.scale == 1) {
							backend->ReadTexture(texture.handle, transfer, texture.width * 4);
							break;
						}
						// A sharper copy: read whole, then every scale-th texel back at the game's size.
						const std::uint32_t bigWidth = texture.width * texture.scale;
						frameOfTexture.resize(static_cast<std::size_t>(bigWidth) * texture.height * texture.scale);
						backend->ReadTexture(texture.handle, frameOfTexture.data(), bigWidth * 4);
						auto* to = reinterpret_cast<std::uint32_t*>(transfer);
						for (std::uint32_t y = 0; y < texture.height; ++y) {
							for (std::uint32_t x = 0; x < texture.width; ++x) {
								to[static_cast<std::size_t>(y) * texture.width + x] = frameOfTexture[static_cast<std::size_t>(y) * texture.scale * bigWidth + x * texture.scale];
							}
						}
						break;
					}
					case Command::UploadFrame: {
						SizeData data{};
						if (!take(data)) break;
						backend->UploadFrame(Bulk(header, payload, sizeof(data)), data.width * 4);
						break;
					}
					case Command::ReadFrame:
					case Command::ReadShownFrame: {
						if (!TransferHolds(frame.size())) {
							control->result = 0;
							break;
						}
						if (header.command == Command::ReadFrame) backend->ReadFrame(transfer, frameWidth * 4);
						else backend->ReadShownFrame(transfer, frameWidth * 4);
						break;
					}
					case Command::ReadFrameArea: {
						AreaData data{};
						if (!take(data) || data.x + data.width > frameWidth || data.y + data.height > frameHeight
							|| !TransferHolds(static_cast<std::size_t>(data.width) * data.height * 4)) {
							control->result = 0;
							break;
						}
						backend->ReadFrameArea(frame.data(), frameWidth * 4, data.x, data.y, data.width, data.height);
						const std::size_t row = static_cast<std::size_t>(data.width) * 4;
						for (std::uint32_t y = 0; y < data.height; ++y) {
							std::memcpy(transfer + y * row, frame.data() + (static_cast<std::size_t>(data.y) + y) * frameWidth * 4 + static_cast<std::size_t>(data.x) * 4, row);
						}
						break;
					}
					case Command::SaveShownFrame:
						backend->SaveShownFrame();
						break;
					case Command::ClearDepth:
						backend->ClearDepth();
						break;
					case Command::ClearFrame: {
						std::uint32_t pixel = 0;
						if (take(pixel)) backend->ClearFrame(pixel);
						break;
					}
					case Command::Draw: {
						DrawData data{};
						if (!take(data)) break;
						for (auto& texture : data.state.textures) texture = Real(texture);
						const auto* vertices = reinterpret_cast<const Vertex*>(Bulk(header, payload, sizeof(data)));
						const auto* indices = reinterpret_cast<const std::uint16_t*>(reinterpret_cast<const std::uint8_t*>(vertices) + data.vertexCount * sizeof(Vertex));
						backend->Draw(data.state, vertices, data.vertexCount, indices, data.indexCount);
						RayTake(vertices, data.vertexCount, indices, data.indexCount);
						break;
					}
					case Command::ShapedDraw: {
						ShapedDrawData data{};
						if (!take(data)) break;
						ShapeRequest request{};
						if (data.requestBytes != sizeof(request)) {
							// A request of another layout: from another build, which Init's checks should have refused.
							break;
						}
						for (auto& texture : data.state.textures) texture = Real(texture);
						const std::uint8_t* at = Bulk(header, payload, sizeof(data));
						const std::size_t bulk = data.requestBytes + static_cast<std::size_t>(data.vertexCount) * sizeof(Vertex) + static_cast<std::size_t>(data.indexCount) * 2
							+ (data.hasKinds != 0 ? data.vertexCount : 0);
						if ((header.flags & InTransfer) ? !TransferHolds(bulk) : sizeof(data) + bulk > payloadBytes) break;
						std::memcpy(&request, at, sizeof(request));
						const auto* vertices = reinterpret_cast<const Vertex*>(at + data.requestBytes);
						const auto* triangles = reinterpret_cast<const std::uint16_t*>(at + data.requestBytes + static_cast<std::size_t>(data.vertexCount) * sizeof(Vertex));
						const std::uint8_t* kinds = data.hasKinds != 0 ? reinterpret_cast<const std::uint8_t*>(triangles + data.indexCount) : nullptr;
						const std::int64_t shapeFrom = Now();
						const ShapedDraw drawn = shaper.Shape(request, vertices, data.vertexCount, kinds, triangles, data.indexCount, &data.state);
						const std::int64_t shapeTicks = Now() - shapeFrom;
						stats.spent[static_cast<int>(Work::Shaping)] += shapeTicks;
						stats.spent[static_cast<int>(Work::Drawing)] -= shapeTicks;
						if (!shapingLogged) {
							shapingLogged = true;
							Logger::Debug("Renderer process: shaping the game's draws here (first: " + std::to_string(data.indexCount / 3) + " triangles into "
								+ std::to_string(drawn.indexCount / 3) + ").");
						}
						if (drawn.indexCount != 0) backend->Draw(data.state, drawn.vertices, drawn.vertexCount, drawn.indices, drawn.indexCount);
						if (rayNext >= 0.0f) {
							// The ray tracer takes the game's own triangles, as the game would draw them.
							DrawShaper::CullTriangles(vertices, data.vertexCount, triangles, data.indexCount, request.cull, rayOwnTriangles);
							RayTake(vertices, data.vertexCount, rayOwnTriangles.data(), static_cast<std::uint32_t>(rayOwnTriangles.size()));
						}
						break;
					}
					case Command::RayBegin: {
						RayBeginData data{};
						if (!take(data)) break;
						rayScene.Begin(data.width, data.height, data.focal, data.centerX, data.centerY);
						rayNext = -1.0f;
						break;
					}
					case Command::RayCollectNext: {
						float material = -1.0f;
						if (take(material)) rayNext = material;
						break;
					}
					case Command::TraceCollected: {
						TraceCollectedData data{};
						if (!take(data)) break;
						if (sizeof(data) + static_cast<std::size_t>(data.lightCount) * sizeof(RayLight) > payloadBytes) data.lightCount = 0;
						TraceCollected(data, reinterpret_cast<const RayLight*>(payload + sizeof(data)));
						break;
					}
					case Command::RayDrop:
						rayScene.Clear();
						rayNext = -1.0f;
						break;
					case Command::MakeBloom: {
						BloomData data{};
						if (take(data) && !backend->MakeBloom(data.settings, Real(data.texture))) FillTexture(data.texture, 0xFF000000u);
						break;
					}
					case Command::MakeScreenAo: {
						ScreenAoData data{};
						if (take(data) && !backend->MakeScreenAo(data.settings, Real(data.texture))) FillTexture(data.texture, 0xFFFFFFFFu);
						break;
					}
					case Command::KeepWorld:
						backend->KeepWorld();
						break;
					case Command::SetUiSmoothing: {
						UiSmoothingData data{};
						if (take(data)) backend->SetUiSmoothing(data.amount);
						break;
					}
					case Command::ConvertPicture: {
						ConvertPictureData data{};
						if (!take(data)) break;
						data.path[std::size(data.path) - 1] = 0;
						data.label[sizeof(data.label) - 1] = 0;
						ConvertToPngLater(data.path, data.label);
						break;
					}
					case Command::ShapeData: {
						ShapeDataHeader data{};
						if (!take(data) || sizeof(data) + static_cast<std::size_t>(data.bytes) > payloadBytes) break;
						shaper.TakeData(data.kind, payload + sizeof(data), data.bytes);
						break;
					}
					case Command::UploadScreen: {
						SizeData data{};
						if (!take(data)) break;
						backend->UploadScreen(Bulk(header, payload, sizeof(data)), data.width, data.height, data.width * 4);
						break;
					}
					case Command::UpscaleTexture: {
						UpscaleData data{};
						if (!take(data)) break;
						const auto found = textures.find(data.texture);
						if (found == textures.end() || found->second.handle == 0 || found->second.changes > MostUpscaleChanges
							|| data.width != found->second.width || data.height != found->second.height) break;
						UpscaleSource source;
						source.pixels = reinterpret_cast<const std::uint32_t*>(Bulk(header, payload, sizeof(data)));
						source.width = data.width;
						source.height = data.height;
						source.wrapU = data.wrapU != 0;
						source.wrapV = data.wrapV != 0;
						Texture& texture = found->second;
						texture.pendingKey = UpscaleKey(source, data.factor);
						texture.handedOver = true;
						// The worker copies the picture; a picture upscaled before (a new level, the same textures) is ready at once.
						RequestUpscale(texture.pendingKey, source, data.factor);
						upscaling.push_back(data.texture);
						break;
					}
					case Command::Present: {
						PresentData data{};
						if (!take(data)) break;
						if (!upscaling.empty()) SwapInUpscaled();
						backend->Present(data.source, data.target, data.vsync != 0);
						control->presentsDone.fetch_add(1, std::memory_order_release);
						SetEvent(presentEvent);
						break;
					}
					case Command::Trace: {
						TraceData data{};
						if (!take(data)) break;
						const std::uint8_t* bulk = Bulk(header, payload, sizeof(data));
						RaySceneData scene;
						scene.nodes = reinterpret_cast<const RayNode*>(bulk);
						scene.nodeCount = data.nodeCount;
						scene.triangles = reinterpret_cast<const RayTriangle*>(bulk + data.nodeCount * sizeof(RayNode));
						scene.triangleCount = data.triangleCount;
						scene.lights = data.lightCount != 0
							? reinterpret_cast<const RayLight*>(bulk + data.nodeCount * sizeof(RayNode) + data.triangleCount * sizeof(RayTriangle)) : nullptr;
						scene.lightCount = data.lightCount;
						control->result = backend->TraceAmbientOcclusion(scene, data.settings, Real(data.texture), Real(data.reflectionTexture),
							Real(data.bounceTexture)) ? 1 : 0;
						break;
					}
					default:
						control->result = 0;
						break;
				}
			}

			void Init(const std::uint8_t* payload, std::uint32_t payloadBytes) {
				control->result = 1;
				control->values[0] = 0;
				InitData data{};
				if (payloadBytes < sizeof(data)) {
					SetText("the game sent a short start request");
					return;
				}
				std::memcpy(&data, payload, sizeof(data));
				if (data.sizeofDrawState != sizeof(Render::DrawState) || data.sizeofVertex != sizeof(Vertex) || data.sizeofRaySettings != sizeof(RayTraceSettings)
					|| data.sizeofControl != sizeof(Control)) {
					SetText("the game's and this program's layouts differ (KeeperForge2.dll and KeeperForge2Renderer.exe must come from the same build)");
					Logger::Warning("Renderer process: layouts differ: draw state " + std::to_string(data.sizeofDrawState) + " / " + std::to_string(sizeof(Render::DrawState))
						+ ", vertex " + std::to_string(data.sizeofVertex) + " / " + std::to_string(sizeof(Vertex)) + ", control " + std::to_string(data.sizeofControl)
						+ " / " + std::to_string(sizeof(Control)) + ".");
					return;
				}
				backend = CreateBackend(data.api);
				if (!backend) {
					SetText("no such graphics API here");
					return;
				}
				AntiAliasing antiAliasing;
				antiAliasing.mode = data.antiAliasing;
				antiAliasing.level = data.antiAliasingLevel;
				backend->SetAntiAliasing(antiAliasing);
				backend->SetAnisotropy(data.anisotropy);
				CrtSettings crt;
				crt.on = data.crtEffect != 0;
				crt.scanlines = data.crtScanlines;
				crt.grille = data.crtGrille;
				crt.curvature = data.crtCurvature;
				backend->SetCrtEffect(crt);
				// Window handles keep only 32 bits between processes; a 64-bit program sign-extends them.
				const HWND window = reinterpret_cast<HWND>(static_cast<std::intptr_t>(static_cast<std::int32_t>(data.window)));
				if (!backend->Init(window)) {
					backend.reset();
					SetText(std::string(ApiName(data.api)) + " could not start on the game's window (see KeeperForge2Renderer's log)");
					return;
				}
				control->values[0] = 1;
				control->values[1] = backend->FlipsY() ? 1 : 0;
				control->values[2] = backend->CanRayTrace() ? 1 : 0;
				control->values[3] = backend->NeedsRayTree() ? 0 : 1;
				control->values[4] = backend->CanBloom() ? 1 : 0;
				// Whether the depth can be read is known once the frame is made; MakeScreenAo does nothing when it cannot.
				control->values[5] = backend->CanScreenAo() ? 1 : 0;
				SetText(backend->Name());
				Logger::Info(std::string("Renderer process: drawing for the game with ") + backend->Name() + (backend->CanRayTrace() ? ", ray tracing ready." : "."));
			}

			void UseTransfer(const std::uint8_t* payload, std::uint32_t payloadBytes) {
				TransferData data{};
				if (payloadBytes < sizeof(data)) {
					control->result = 0;
					return;
				}
				std::memcpy(&data, payload, sizeof(data));
				data.name[std::size(data.name) - 1] = 0;
				HANDLE madeMapping = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, data.name);
				auto* made = madeMapping ? static_cast<std::uint8_t*>(MapViewOfFile(madeMapping, FILE_MAP_ALL_ACCESS, 0, 0, data.bytes)) : nullptr;
				if (made == nullptr) {
					if (madeMapping != nullptr) CloseHandle(madeMapping);
					Logger::Warning("Renderer process: could not open the transfer area (error " + std::to_string(GetLastError()) + ").");
					control->result = 0;
					return;
				}
				if (transfer != nullptr) UnmapViewOfFile(transfer);
				if (transferMapping != nullptr) CloseHandle(transferMapping);
				transfer = made;
				transferMapping = madeMapping;
				transferBytes = data.bytes;
			}
	};
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
	int count = 0;
	wchar_t** arguments = CommandLineToArgvW(GetCommandLineW(), &count);
	if (arguments == nullptr || count < 3) {
		MessageBoxW(nullptr, L"KeeperForge2Renderer.exe is started by KeeperForge2 inside the game (config.yml renderer_process: on), not by itself.",
			L"KeeperForge2 renderer process", MB_OK | MB_ICONINFORMATION);
		return 2;
	}
	if (!Logger::Initialize("KeeperForge2Renderer")) return 3;
	SetUnhandledExceptionFilter(LogCrash);
	// A message box would sit hidden behind the game.
	Logger::SetErrorBox(false);
	// texture_upscale's pictures kept on disk, the same folder as the game's side (this program starts in the game's folder).
	Render::SetUpscaleCacheFolder(Paths::Root() / "cache" / "textures");
	// With mods, pieces made here go into the mods' packs and are looked for there too (the game decided at its start, before
	// this program was started, and kept the mods' signature only when there are mods).
	Render::SetUpscaleModdedPieces(Render::ModdedUpscaleSignaturePresent());
	Server server;
	server.baseName = arguments[1];
	const DWORD gameId = static_cast<DWORD>(std::wcstoul(arguments[2], nullptr, 10));
	LocalFree(arguments);
	server.game = OpenProcess(SYNCHRONIZE, FALSE, gameId);
	Logger::Info("Renderer process: " + std::to_string(sizeof(void*) * 8) + "-bit, process " + std::to_string(GetCurrentProcessId()) + ", for the game's process "
		+ std::to_string(gameId) + ".");
	if (server.game == nullptr) {
		Logger::Warning("Renderer process: the game's process cannot be watched (error " + std::to_string(GetLastError()) + ").");
		return 4;
	}
	int result = 0;
	if (server.Open()) server.Run();
	else result = 5;
	server.Close();
	CloseHandle(server.game);
	Logger::Info("Renderer process: ended.");
	Logger::Shutdown();
	return result;
}
