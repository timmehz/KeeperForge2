#include "ConfigReload.h"
#include "Autosave.h"
#include "Config.h"
#include "FrameRate.h"
#include "Logger.h"
#include "PanelKeys.h"
#include "Renderer.h"
#include <atomic>
#include <string>
#include <unordered_map>
#include <vector>

namespace KeeperForge2 {
	namespace {
		std::atomic<bool> wanted = false;
		bool installed = false;

		std::string Joined(const std::vector<std::string>& keys) {
			std::string text;
			for (const auto& key : keys) text += (text.empty() ? "" : ", ") + key;
			return text;
		}

		void Run() {
			const auto before = Config::Values();
			if (!Config::Load()) {
				Logger::Warning("Settings: config.yml could not be read again; nothing changed.");
				return;
			}
			for (const auto& line : Config::LoadChanges()) Logger::Warning(line);
			const auto after = Config::Values();
			std::vector<std::string> applied;
			std::vector<std::string> later;
			bool frameRateLater = false;
			for (const auto& option : Config::Options()) {
				const auto old = before.find(option.key);
				const auto now = after.find(option.key);
				const std::string oldValue = old != before.end() ? old->second : std::string();
				const std::string newValue = now != after.end() ? now->second : std::string();
				if (oldValue == newValue || option.key.starts_with("launcher_")) continue;
				if (option.key == "frame_rate") {
					frameRateLater = !FrameRate::Reload();
					(frameRateLater ? later : applied).push_back(option.key + ": " + newValue);
					continue;
				}
				(option.live ? applied : later).push_back(option.key + ": " + newValue);
			}
			// Each applies all of its own settings again; unchanged ones stay as they were.
			if (const auto level = Logger::ParseLevel(Config::GetString("log_level", "info"))) Logger::SetMinimumLevel(*level);
			if (Renderer::IsActive()) Renderer::ApplyLiveSettings();
			Autosave::Reload();
			PanelKeys::Reload();
			if (applied.empty() && later.empty()) {
				Logger::Info("Settings: config.yml read again; nothing changed.");
				return;
			}
			if (!applied.empty()) Logger::Info("Settings applied now: " + Joined(applied) + ".");
			if (!later.empty()) Logger::Info("Settings that take effect at the next start: " + Joined(later) + ".");
		}

		void AfterPresent() {
			if (wanted.exchange(false)) Run();
		}
	}

	void ConfigReload::Install() {
		if (!FrameRate::IsPresentHooked()) {
			Logger::Warning("Settings: the frame hook is not in place, so changed settings wait for the next start.");
			return;
		}
		FrameRate::AddAfterPresent(&AfterPresent);
		installed = true;
	}

	void ConfigReload::Request() {
		if (!installed) {
			Logger::Info("Settings: saved; they take effect at the next start.");
			return;
		}
		wanted = true;
	}
}
