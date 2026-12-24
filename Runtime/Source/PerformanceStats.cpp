#include "PerformanceStats.h"
#include "BackgroundRunning.h"
#include "Config.h"
#include "FrameRate.h"
#include "Logger.h"
#include "MemoryWatch.h"
#include "RemoteBackend.h"
#include <algorithm>
#include <cstdint>
#include <cwchar>
#include <format>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include <Windows.h>
#include <dxgi1_4.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <Psapi.h>

namespace KeeperForge2 {
	namespace {
		constexpr DWORD SampleMs = 1000;
		constexpr double Mb = 1024.0 * 1024.0;

		// Minimum, maximum, current and average of the samples since the last reset.
		struct Figure {
			double minimum = 0;
			double maximum = 0;
			double current = 0;
			double sum = 0;
			std::uint64_t count = 0;
			void Add(double value) {
				minimum = count == 0 ? value : (std::min)(minimum, value);
				maximum = count == 0 ? value : (std::max)(maximum, value);
				current = value;
				sum += value;
				++count;
			}
			double Average() const { return count == 0 ? 0 : sum / static_cast<double>(count); }
		};

		struct CpuState {
			Figure game;           // percent of every logical processor, as Task Manager shows it
			double oneCore = 0;    // percent of one logical processor
			double system = 0;     // the whole machine, every program
			std::uint32_t processors = 0;
			ULONGLONG since = 0;
		};
		struct RamState {
			Figure workingSet;     // MB of the game's memory in RAM
			double privateMb = 0;  // MB the game has committed for itself
			MemoryWatch::AddressSpace addressSpace{};
			double systemUsedMb = 0;
			double systemTotalMb = 0;
			ULONGLONG since = 0;
		};
		struct GpuState {
			Figure load;           // percent, busiest engine (as Task Manager shows it)
			bool loadKnown = false;
			Figure vram;           // MB of the graphics card's own memory the game uses
			bool vramKnown = false;
			double sharedMb = 0;   // MB of system memory the graphics card uses for the game
			double budgetMb = 0;   // MB of video memory Windows lets the game use now
			double cardMb = 0;     // the card's own memory
			std::string adapter;
			ULONGLONG since = 0;
		};
		struct FpsState {
			Figure fps;
			std::uint64_t secondsLeftOut = 0; // not seen, or no frame at all (loading)
			// Frame time: shortest and longest single frame, the last second's average, and the average over all.
			double shortestMs = 0;
			double longestMs = 0;
			bool frameTimesKnown = false;
			double currentMs = 0;
			double countedSeconds = 0;
			double countedFrames = 0;
			ULONGLONG since = 0;
		};

		std::mutex stateMutex;
		CpuState cpu;
		RamState ram;
		GpuState gpu;
		FpsState fps;

		std::uint64_t FileTimeValue(const FILETIME& time) { return (static_cast<std::uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime; }

		// ---- Processor: the game's processor time against the time passed.
		struct CpuSampler {
			std::uint64_t lastProcess = 0, lastIdle = 0, lastBusy = 0;
			LARGE_INTEGER lastTime{};
			bool started = false;
			void Sample(LARGE_INTEGER now, std::int64_t frequency) {
				FILETIME created{}, exited{}, kernel{}, user{};
				FILETIME idle{}, systemKernel{}, systemUser{};
				if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user) || !GetSystemTimes(&idle, &systemKernel, &systemUser)) return;
				const std::uint64_t process = FileTimeValue(kernel) + FileTimeValue(user);
				const std::uint64_t idleTime = FileTimeValue(idle);
				// The system's kernel time includes its idle time.
				const std::uint64_t busy = FileTimeValue(systemKernel) + FileTimeValue(systemUser) - idleTime;
				if (started) {
					// 100-nanosecond units, like the times above.
					const double passed = static_cast<double>(now.QuadPart - lastTime.QuadPart) * 10'000'000.0 / static_cast<double>(frequency);
					const std::uint32_t processors = std::max<DWORD>(1, GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
					const double used = static_cast<double>(process - lastProcess);
					const double systemBusy = static_cast<double>(busy - lastBusy);
					const double systemAll = systemBusy + static_cast<double>(idleTime - lastIdle);
					if (passed > 0) {
						std::lock_guard lock(stateMutex);
						cpu.processors = processors;
						cpu.oneCore = used * 100.0 / passed;
						cpu.game.Add(std::clamp(used * 100.0 / (passed * processors), 0.0, 100.0));
						cpu.system = systemAll > 0 ? std::clamp(systemBusy * 100.0 / systemAll, 0.0, 100.0) : 0.0;
					}
				}
				lastProcess = process;
				lastIdle = idleTime;
				lastBusy = busy;
				lastTime = now;
				started = true;
			}
		};

		// ---- Memory.
		void SampleRam() {
			PROCESS_MEMORY_COUNTERS_EX counters{};
			counters.cb = sizeof(counters);
			if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters))) return;
			// GlobalMemoryStatusEx is not the call MemoryWatch caps for the game (GlobalMemoryStatus), so it is exact.
			MEMORYSTATUSEX system{};
			system.dwLength = sizeof(system);
			const bool systemKnown = GlobalMemoryStatusEx(&system) != FALSE;
			const auto space = MemoryWatch::Read();
			std::lock_guard lock(stateMutex);
			ram.workingSet.Add(static_cast<double>(counters.WorkingSetSize) / Mb);
			ram.privateMb = static_cast<double>(counters.PrivateUsage) / Mb;
			ram.addressSpace = space;
			if (systemKnown) {
				ram.systemTotalMb = static_cast<double>(system.ullTotalPhys) / Mb;
				ram.systemUsedMb = static_cast<double>(system.ullTotalPhys - system.ullAvailPhys) / Mb;
			}
		}

		// The processes whose graphics card use is the game's: the game's own, and the 64-bit renderer process when it draws
		// for the game (config.yml renderer_process; then nearly all of it is there). As the "pid_<id>_" that starts
		// Windows' GPU counter instance names.
		std::vector<std::wstring> GameProcessPrefixes() {
			std::vector<std::wstring> prefixes = { L"pid_" + std::to_wstring(GetCurrentProcessId()) + L"_" };
			if (const std::uint32_t renderer = Render::RendererProcessId()) prefixes.push_back(L"pid_" + std::to_wstring(renderer) + L"_");
			return prefixes;
		}
		// What follows the matching prefix, or "" when the instance is not one of them.
		std::wstring_view AfterPrefix(std::wstring_view name, const std::vector<std::wstring>& prefixes) {
			for (const auto& prefix : prefixes) {
				if (name.starts_with(prefix)) return name.substr(prefix.size());
			}
			return {};
		}

		// One of Windows' performance counters over every instance ("(*)"), read as numbers by instance name.
		struct CounterArray {
			PDH_HQUERY query = nullptr;
			PDH_HCOUNTER counter = nullptr;
			std::vector<std::byte> buffer;
			void Close() {
				if (query) PdhCloseQuery(query);
				query = nullptr;
				counter = nullptr;
			}
			bool Open(const wchar_t* path) {
				if (PdhOpenQueryW(nullptr, 0, &query) != ERROR_SUCCESS) { query = nullptr; return false; }
				if (PdhAddEnglishCounterW(query, path, 0, &counter) != ERROR_SUCCESS) { Close(); return false; }
				// A rate needs two readings; the first is taken now.
				PdhCollectQueryData(query);
				return true;
			}
			// Calls each(name, value) for every instance with a valid value. False when nothing could be read.
			template<typename Each> bool Read(Each&& each) {
				if (!query || PdhCollectQueryData(query) != ERROR_SUCCESS) return false;
				DWORD size = 0, count = 0;
				PDH_STATUS status = PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &size, &count, nullptr);
				if (status != static_cast<PDH_STATUS>(PDH_MORE_DATA) || size == 0) return false;
				buffer.resize(size);
				auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data());
				status = PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &size, &count, items);
				if (status != ERROR_SUCCESS) return false;
				for (DWORD i = 0; i < count; ++i) {
					const auto& value = items[i].FmtValue;
					if (value.CStatus != PDH_CSTATUS_VALID_DATA && value.CStatus != PDH_CSTATUS_NEW_DATA) continue;
					each(std::wstring_view(items[i].szName ? items[i].szName : L""), value.doubleValue);
				}
				return true;
			}
		};

		// ---- Video memory. Windows' "GPU Process Memory" counters (what Task Manager reads) give every process's use
		// of each card, so the renderer process counts too; instance names are pid_<id>_luid_0x<high>_0x<low>_phys_<n>.
		// DXGI (only this process's own use) is the fallback where the counters are missing. DXGI also gives each
		// card's name, its own memory and the game's budget.
		struct VramSampler {
			struct Adapter {
				IDXGIAdapter3* adapter = nullptr;
				std::string name;
				double cardMb = 0;
				LUID luid{};
			};
			std::vector<Adapter> adapters;
			bool tried = false;
			CounterArray dedicated, shared;
			bool countersUnavailable = false;
			std::uint32_t rendererProcess = 0;
			std::uint32_t emptySamples = 0;
			bool OpenCounters() {
				if (dedicated.Open(L"\\GPU Process Memory(*)\\Dedicated Usage") && shared.Open(L"\\GPU Process Memory(*)\\Shared Usage")) return true;
				dedicated.Close();
				shared.Close();
				return false;
			}
			void Open() {
				tried = true;
				IDXGIFactory1* factory = nullptr;
				if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory)))) {
					Logger::Debug("Performance stats: no DXGI factory, so no graphics card names or budget.");
				}
				else {
					IDXGIAdapter1* adapter = nullptr;
					for (UINT index = 0; SUCCEEDED(factory->EnumAdapters1(index, &adapter)); ++index) {
						DXGI_ADAPTER_DESC1 description{};
						IDXGIAdapter3* adapter3 = nullptr;
						if (SUCCEEDED(adapter->GetDesc1(&description)) && !(description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
							&& SUCCEEDED(adapter->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&adapter3)))) {
							char name[128]{};
							WideCharToMultiByte(CP_UTF8, 0, description.Description, -1, name, sizeof(name) - 1, nullptr, nullptr);
							adapters.push_back({ adapter3, name, static_cast<double>(description.DedicatedVideoMemory) / Mb, description.AdapterLuid });
						}
						adapter->Release();
					}
					factory->Release();
				}
				if (!OpenCounters()) {
					countersUnavailable = true;
					Logger::Debug("Performance stats: Windows has no GPU Process Memory counters here; video memory is the game process's own (DXGI).");
				}
			}
			// "luid_0x<high>_0x<low>_..." to a LUID; false when the text is not that.
			static bool ParseLuid(std::wstring_view text, LUID& luid) {
				if (!text.starts_with(L"luid_0x")) return false;
				const auto high = std::wcstoul(std::wstring(text.substr(7, 8)).c_str(), nullptr, 16);
				const auto lowStart = text.find(L"_0x", 7);
				if (lowStart == std::wstring_view::npos) return false;
				const auto low = std::wcstoul(std::wstring(text.substr(lowStart + 3, 8)).c_str(), nullptr, 16);
				luid.HighPart = static_cast<LONG>(high);
				luid.LowPart = static_cast<DWORD>(low);
				return true;
			}
			const Adapter* AdapterWith(const LUID& luid) const {
				for (const auto& entry : adapters) {
					if (entry.luid.HighPart == luid.HighPart && entry.luid.LowPart == luid.LowPart) return &entry;
				}
				return nullptr;
			}
			// The game's figures from the counters, both processes added up; false when they gave nothing.
			bool SampleCounters() {
				if (countersUnavailable) return false;
				// A renderer process started (or ended) since, or nothing found for a while: the instances are looked up
				// again.
				if (const std::uint32_t renderer = Render::RendererProcessId(); renderer != rendererProcess || (emptySamples != 0 && emptySamples % 10 == 0)) {
					rendererProcess = renderer;
					dedicated.Close();
					shared.Close();
					if (!OpenCounters()) return false;
				}
				const auto prefixes = GameProcessPrefixes();
				std::map<std::wstring, double> dedicatedByCard, sharedByCard;
				const auto collect = [&](std::map<std::wstring, double>& into) {
					return [&](std::wstring_view name, double bytes) {
						const auto rest = AfterPrefix(name, prefixes);
						if (rest.empty()) return;
						// The card: what is before "_phys_".
						into[std::wstring(rest.substr(0, rest.find(L"_phys_")))] += bytes;
					};
				};
				if (!dedicated.Read(collect(dedicatedByCard))) return false;
				shared.Read(collect(sharedByCard));
				if (dedicatedByCard.empty() && sharedByCard.empty()) {
					++emptySamples;
					return false;
				}
				emptySamples = 0;
				double local = 0, nonLocal = 0, busiestUse = -1;
				std::wstring busiestCard;
				for (const auto& [card, bytes] : dedicatedByCard) {
					local += bytes;
					const double use = bytes + (sharedByCard.contains(card) ? sharedByCard[card] : 0.0);
					if (use > busiestUse) { busiestUse = use; busiestCard = card; }
				}
				for (const auto& [card, bytes] : sharedByCard) nonLocal += bytes;
				LUID luid{};
				const Adapter* busiest = ParseLuid(busiestCard, luid) ? AdapterWith(luid) : nullptr;
				double budget = 0;
				if (busiest) {
					DXGI_QUERY_VIDEO_MEMORY_INFO info{};
					if (SUCCEEDED(busiest->adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))) budget = static_cast<double>(info.Budget) / Mb;
				}
				std::lock_guard lock(stateMutex);
				gpu.vram.Add(local / Mb);
				gpu.vramKnown = true;
				gpu.sharedMb = nonLocal / Mb;
				gpu.budgetMb = budget;
				if (busiest) {
					gpu.cardMb = busiest->cardMb;
					gpu.adapter = busiest->name;
				}
				return true;
			}
			// This process's own use from DXGI.
			void SampleDxgi() {
				if (adapters.empty()) return;
				double local = 0, nonLocal = 0;
				const Adapter* busiest = nullptr;
				double busiestUse = -1, busiestBudget = 0;
				for (const auto& entry : adapters) {
					DXGI_QUERY_VIDEO_MEMORY_INFO localInfo{}, sharedInfo{};
					if (FAILED(entry.adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &localInfo))) continue;
					entry.adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &sharedInfo);
					const double used = static_cast<double>(localInfo.CurrentUsage) / Mb;
					const double usedShared = static_cast<double>(sharedInfo.CurrentUsage) / Mb;
					local += used;
					nonLocal += usedShared;
					// The card the game draws on is the one it has the most memory on.
					if (used + usedShared > busiestUse) {
						busiestUse = used + usedShared;
						busiest = &entry;
						busiestBudget = static_cast<double>(localInfo.Budget) / Mb;
					}
				}
				if (!busiest) return;
				std::lock_guard lock(stateMutex);
				gpu.vram.Add(local);
				gpu.vramKnown = true;
				gpu.sharedMb = nonLocal;
				gpu.budgetMb = busiestBudget;
				gpu.cardMb = busiest->cardMb;
				gpu.adapter = busiest->name;
			}
			void Sample() {
				if (!tried) Open();
				if (!SampleCounters()) SampleDxgi();
			}
		};

		// ---- Graphics card load: Windows' "GPU Engine" performance counters (what Task Manager reads). Each engine
		// (3D, copy, video...) a process uses has an instance named pid_<id>_..._eng_<n>_engtype_<kind>; the game's and
		// the renderer process's use of each engine are added up, and the load is the busiest engine's.
		struct GpuLoadSampler {
			CounterArray engines;
			bool unavailable = false;
			std::uint32_t emptySamples = 0;
			std::uint32_t rendererProcess = 0;
			void Sample() {
				if (unavailable) return;
				// A renderer process started (or ended) since: its instances are looked up again.
				if (const std::uint32_t renderer = Render::RendererProcessId(); renderer != rendererProcess) {
					rendererProcess = renderer;
					engines.Close();
				}
				if (!engines.query && !engines.Open(L"\\GPU Engine(*)\\Utilization Percentage")) {
					unavailable = true;
					Logger::Debug("Performance stats: Windows has no GPU Engine counters here, so no graphics card load.");
					return;
				}
				const auto prefixes = GameProcessPrefixes();
				std::map<std::wstring, double> loads;
				engines.Read([&](std::wstring_view name, double load) {
					const auto rest = AfterPrefix(name, prefixes);
					if (!rest.empty()) loads[std::wstring(rest)] += load;
				});
				if (loads.empty()) {
					// The instances the wildcard found may be from before the game used the card: look again now
					// and then.
					if (++emptySamples % 10 == 0) engines.Close();
					return;
				}
				emptySamples = 0;
				double busiest = 0;
				for (const auto& [name, load] : loads) busiest = (std::max)(busiest, load);
				std::lock_guard lock(stateMutex);
				gpu.load.Add(std::clamp(busiest, 0.0, 100.0));
				gpu.loadKnown = true;
			}
		};

		// ---- Frames per second: the frames shown in each second. Seconds while the player cannot see the game
		// (it may run at 1 fps then) and seconds without any frame (loading) are left out.
		struct FpsSampler {
			std::uint32_t lastFrames = 0;
			LARGE_INTEGER lastTime{};
			bool lastSeen = true;
			bool started = false;
			void Sample(LARGE_INTEGER now, std::int64_t frequency) {
				const std::uint32_t frames = FrameRate::FrameCount();
				const bool seen = BackgroundRunning::IsSeen();
				// Taken every time, so each second has only its own frames.
				std::uint32_t shortestUs = 0, longestUs = 0;
				const bool timed = FrameRate::TakeFrameTimes(shortestUs, longestUs);
				if (started) {
					const std::uint32_t shown = frames - lastFrames;
					const double seconds = static_cast<double>(now.QuadPart - lastTime.QuadPart) / static_cast<double>(frequency);
					std::lock_guard lock(stateMutex);
					if (seconds > 0 && shown > 0 && seen && lastSeen) {
						fps.fps.Add(shown / seconds);
						fps.currentMs = seconds * 1000.0 / shown;
						fps.countedSeconds += seconds;
						fps.countedFrames += shown;
						if (timed) {
							const double shortest = shortestUs / 1000.0, longest = longestUs / 1000.0;
							fps.shortestMs = fps.frameTimesKnown ? (std::min)(fps.shortestMs, shortest) : shortest;
							fps.longestMs = fps.frameTimesKnown ? (std::max)(fps.longestMs, longest) : longest;
							fps.frameTimesKnown = true;
						}
					}
					else ++fps.secondsLeftOut;
				}
				lastFrames = frames;
				lastTime = now;
				lastSeen = seen;
				started = true;
			}
		};

		void SampleLoop() {
			SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
			LARGE_INTEGER frequency{};
			QueryPerformanceFrequency(&frequency);
			CpuSampler cpuSampler;
			VramSampler vramSampler;
			GpuLoadSampler gpuLoadSampler;
			FpsSampler fpsSampler;
			for (;;) {
				LARGE_INTEGER now{};
				QueryPerformanceCounter(&now);
				cpuSampler.Sample(now, frequency.QuadPart);
				fpsSampler.Sample(now, frequency.QuadPart);
				SampleRam();
				vramSampler.Sample();
				gpuLoadSampler.Sample();
				Logger::SendStats(PerformanceStats::Panel());
				Sleep(SampleMs);
			}
		}

		// ---- Text.
		std::string Duration(ULONGLONG since) {
			const ULONGLONG seconds = (GetTickCount64() - since) / 1000;
			return std::format("{}:{:02}:{:02}", seconds / 3600, seconds / 60 % 60, seconds % 60);
		}
		std::string Megabytes(double mb) {
			return mb >= 10240 ? std::format("{:.1f} GB", mb / 1024.0) : std::format("{:.0f} MB", mb);
		}

		// ---- The launcher window's side panel: a title, then one figure a line.
		std::string PanelValue(const char* label, const std::string& value) { return std::format("  {:<10}{:>12}\n", label, value); }
		std::string PanelFigure(const char* title, const Figure& figure, const std::function<std::string(double)>& value) {
			std::string text = std::string(title) + "\n";
			text += PanelValue("current", value(figure.current));
			text += PanelValue("minimum", value(figure.minimum));
			text += PanelValue("maximum", value(figure.maximum));
			text += PanelValue("average", value(figure.Average()));
			return text + "\n";
		}
	}

	void PerformanceStats::Install() {
		const ULONGLONG now = GetTickCount64();
		cpu.since = ram.since = gpu.since = fps.since = now;
		std::thread(SampleLoop).detach();
	}

	std::string PerformanceStats::Panel() {
		std::lock_guard lock(stateMutex);
		const auto number = [](double value) { return std::format("{:.1f}", value); };
		const auto percent = [](double value) { return std::format("{:.1f}%", value); };
		const auto milliseconds = [](double value) { return std::format("{:.1f} ms", value); };
		std::string text;
		if (fps.fps.count > 0) {
			text += PanelFigure("FPS", fps.fps, number);
			// Seconds the game was not seen or was loading are not counted in the figures.
			text.pop_back();
			text += PanelValue("counted", std::format("{} s", fps.fps.count));
			text += PanelValue("left out", std::format("{} s", fps.secondsLeftOut));
			text += PanelValue("frame_rate", Config::GetString("frame_rate", "60")) + "\n";
			if (fps.frameTimesKnown && fps.countedFrames > 0) {
				text += "Frame time\n";
				text += PanelValue("current", milliseconds(fps.currentMs));
				text += PanelValue("shortest", milliseconds(fps.shortestMs));
				text += PanelValue("longest", milliseconds(fps.longestMs));
				text += PanelValue("average", milliseconds(fps.countedSeconds * 1000.0 / fps.countedFrames));
				text += "\n";
			}
		}
		else text += FrameRate::IsPresentHooked() ? "FPS\n  no frames yet\n\n" : "FPS\n  not measured\n\n";
		if (cpu.game.count > 0) {
			text += PanelFigure("CPU (game)", cpu.game, percent);
			text += PanelValue("one core", std::format("{:.0f}%", cpu.oneCore));
			text += PanelValue("whole PC", std::format("{:.0f}%", cpu.system));
			if (cpu.processors > 0) text += PanelValue("threads", std::to_string(cpu.processors));
			text += "\n";
		}
		else text += "CPU (game)\n  no figures yet\n\n";
		if (gpu.loadKnown) text += PanelFigure("GPU load", gpu.load, percent);
		else text += "GPU load\n  not known here\n\n";
		if (gpu.vramKnown) {
			text += PanelFigure("VRAM (game)", gpu.vram, Megabytes);
			text += PanelValue("shared", Megabytes(gpu.sharedMb));
			text += PanelValue("budget", Megabytes(gpu.budgetMb));
			text += PanelValue("card", Megabytes(gpu.cardMb));
			text += "\n";
		}
		else text += "VRAM (game)\n  not known here\n\n";
		if (ram.workingSet.count > 0) {
			text += PanelFigure("RAM (game)", ram.workingSet, Megabytes);
			text += PanelValue("committed", Megabytes(ram.privateMb));
			if (ram.addressSpace.limitMb != 0) {
				// A 32-bit game runs out of addresses first.
				text += PanelValue("addresses", std::format("{}/{} MB", ram.addressSpace.limitMb - ram.addressSpace.freeMb, ram.addressSpace.limitMb));
				text += PanelValue("free block", std::format("{} MB", ram.addressSpace.largestFreeMb));
			}
			if (ram.systemTotalMb > 0) text += PanelValue("whole PC", Megabytes(ram.systemUsedMb) + " / " + Megabytes(ram.systemTotalMb));
			text += "\n";
		}
		else text += "RAM (game)\n  no figures yet\n\n";
		if (!gpu.adapter.empty()) text += gpu.adapter + "\n";
		text += "Since " + Duration(fps.since) + "\n";
		return text;
	}

	void PerformanceStats::Reset() {
		std::lock_guard lock(stateMutex);
		const ULONGLONG now = GetTickCount64();
		cpu.game = {};
		cpu.since = now;
		ram.workingSet = {};
		ram.since = now;
		gpu.load = {};
		gpu.vram = {};
		gpu.since = now;
		fps = {};
		fps.since = now;
	}
}
