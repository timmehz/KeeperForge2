#include "Backend.h"
#include <cstring>
#include "ShaderSources.h"
#include "StringUtils.h"

namespace KeeperForge2::Render {
	std::uint32_t BumpTexel(std::uint16_t value, bool luminance) {
		int du = 0;
		int dv = 0;
		int light = 255;
		if (luminance) {
			// 5-bit signed du and dv (-16..15) to the 8-bit range, 6-bit luminance to 0-255.
			du = static_cast<int>(value & 0x1F);
			dv = static_cast<int>((value >> 5) & 0x1F);
			if (du >= 16) du -= 32;
			if (dv >= 16) dv -= 32;
			du *= 8;
			dv *= 8;
			light = static_cast<int>((value >> 10) & 0x3F) * 255 / 63;
		}
		else {
			du = static_cast<std::int8_t>(value & 0xFF);
			dv = static_cast<std::int8_t>(value >> 8);
		}
		return 0xFF000000u | static_cast<std::uint32_t>(du + 128) << 16 | static_cast<std::uint32_t>(dv + 128) << 8 | static_cast<std::uint32_t>(light);
	}

	void ConvertTexels(const void* from, std::uint32_t count, TexelFormat format, std::uint32_t* to) {
		if (format == TexelFormat::BumpDuDv || format == TexelFormat::BumpDuDvLuminance) {
			const auto* texels = static_cast<const std::uint16_t*>(from);
			const bool luminance = format == TexelFormat::BumpDuDvLuminance;
			for (std::uint32_t i = 0; i < count; ++i) to[i] = BumpTexel(texels[i], luminance);
			return;
		}
		const auto* texels = static_cast<const std::uint32_t*>(from);
		if (format == TexelFormat::BgraOpaque) {
			for (std::uint32_t i = 0; i < count; ++i) to[i] = texels[i] | 0xFF000000u;
		}
		else std::memcpy(to, texels, static_cast<std::size_t>(count) * 4);
	}

	std::optional<AntiAliasing> AntiAliasingFromConfigName(const std::string& name) {
		std::string word;
		for (const char c : StringUtils::ToLower(name)) if (c != ' ' && c != '_' && c != '-' && c != '\t') word += c;
		if (word == "off" || word == "none" || word == "0") return AntiAliasing{};
		AntiAliasing value;
		if (word.starts_with("fxaa")) value.mode = AntiAliasingMode::Fxaa;
		else if (word.starts_with("smaa")) value.mode = AntiAliasingMode::Smaa;
		else if (word.starts_with("msaa")) value.mode = AntiAliasingMode::Msaa;
		else return std::nullopt;
		const std::string level = word.substr(4);
		if (level.empty() || level == "x4" || level == "4" || level == "4x") value.level = 4;
		else if (level == "x2" || level == "2" || level == "2x") value.level = 2;
		else if (level == "x8" || level == "8" || level == "8x") value.level = 8;
		else return std::nullopt;
		return value;
	}
	std::string AntiAliasingConfigName(const AntiAliasing& value) {
		switch (value.mode) {
			case AntiAliasingMode::Fxaa: return "fxaa x" + std::to_string(value.level);
			case AntiAliasingMode::Smaa: return "smaa x" + std::to_string(value.level);
			case AntiAliasingMode::Msaa: return "msaa x" + std::to_string(value.level);
			default: return "off";
		}
	}
	std::string AntiAliasingName(const AntiAliasing& value) {
		const char* quality = value.level <= 2 ? "low" : value.level <= 4 ? "high" : "ultra";
		switch (value.mode) {
			case AntiAliasingMode::Fxaa: return "FXAA x" + std::to_string(value.level) + " (" + quality + ")";
			case AntiAliasingMode::Smaa: return "SMAA x" + std::to_string(value.level) + " (" + quality + ")";
			case AntiAliasingMode::Msaa: return "MSAA x" + std::to_string(value.level) + " (" + std::to_string(value.level) + " samples per pixel)";
			default: return "no anti-aliasing";
		}
	}

	PostConstants MakePostConstants(const AntiAliasing& value, std::uint32_t width, std::uint32_t height) {
		PostConstants constants{};
		const float w = static_cast<float>(width > 0 ? width : 1);
		const float h = static_cast<float>(height > 0 ? height : 1);
		constants.metrics[0] = 1.0f / w;
		constants.metrics[1] = 1.0f / h;
		constants.metrics[2] = w;
		constants.metrics[3] = h;
		if (value.mode == AntiAliasingMode::Smaa) {
			// SMAA's presets: the smallest brightness difference that is an edge, how far an edge is followed each way
			// (pixels), and how much weaker than the strongest difference around it an edge may be (as a factor).
			constants.params[0] = value.level <= 2 ? 0.15f : value.level <= 4 ? 0.1f : 0.05f;
			constants.params[1] = value.level <= 2 ? 8.0f : value.level <= 4 ? 16.0f : 32.0f;
			constants.params[2] = 2.0f;
			constants.params[3] = 0.0f;
			return constants;
		}
		// FXAA's presets: x2 skips more faint edges and follows them less far; x8 catches faint ones and long ones.
		if (value.level <= 2) {
			constants.params[0] = 0.0833f;
			constants.params[1] = 0.25f;
			constants.params[2] = 0.5f;
			constants.params[3] = 4.0f;
		}
		else if (value.level <= 4) {
			constants.params[0] = 0.0625f;
			constants.params[1] = 0.166f;
			constants.params[2] = 0.75f;
			constants.params[3] = 8.0f;
		}
		else {
			constants.params[0] = 0.0312f;
			constants.params[1] = 0.125f;
			constants.params[2] = 1.0f;
			constants.params[3] = 12.0f;
		}
		return constants;
	}

	PostConstants MakeCrtConstants(const CrtSettings& settings, std::uint32_t frameWidth, std::uint32_t frameHeight, std::uint32_t outputWidth,
		std::uint32_t outputHeight) {
		PostConstants constants{};
		const float frameW = static_cast<float>(frameWidth > 0 ? frameWidth : 1);
		const float outputH = static_cast<float>(outputHeight > 0 ? outputHeight : 1);
		(void)outputWidth;
		constants.metrics[0] = 1.0f / frameW;
		constants.metrics[1] = 1.0f / outputH;
		constants.metrics[2] = frameW;
		constants.metrics[3] = outputH;
		// A scanline every two rows of the frame (240 on the 480-line menus, 540 at 1080 lines), at most 540, as a
		// television's picture has, and at least 3 pixels of the screen apart, so they show as lines.
		std::uint32_t lines = (frameHeight > 0 ? frameHeight : 1) / 2;
		if (lines > 540) lines = 540;
		if (outputHeight / 3 < lines) lines = outputHeight / 3;
		constants.params[0] = static_cast<float>(lines < 1 ? 1 : lines);
		// The tube's bulge (0 flat), how dark the grille makes the other two colors of each column, how dark between lines.
		const auto share = [](std::uint32_t percent) { return static_cast<float>(percent > 100 ? 100 : percent) / 100.0f; };
		constants.params[1] = share(settings.curvature) * 0.1f;
		constants.params[2] = share(settings.grille);
		constants.params[3] = share(settings.scanlines);
		return constants;
	}
	std::string CrtHlsl() { return std::string(Shaders::PostCommonHlsl) + Shaders::CrtHlsl; }

	BloomSettings MakeBloomSettings(const BloomConfig& config, std::uint32_t frameWidth, std::uint32_t frameHeight) {
		const auto share = [](std::uint32_t percent) { return static_cast<float>(percent > 100 ? 100 : percent) / 100.0f; };
		BloomSettings settings;
		settings.width = BloomSize(frameWidth);
		settings.height = BloomSize(frameHeight);
		settings.frameWidth = static_cast<float>(frameWidth);
		settings.frameHeight = static_cast<float>(frameHeight);
		settings.threshold = share(config.threshold);
		settings.knee = 0.15f;
		settings.strength = share(config.strength);
		// 1 to 6.4 result pixels (4 to 26 of the frame's): 2.5 sigma stays within BloomMostReach.
		settings.radius = 1.0f + share(config.size) * (static_cast<float>(BloomMostReach) / 2.5f - 1.0f);
		return settings;
	}

	PostConstants MakeUiMixConstants(float amount, bool worldKept, std::uint32_t width, std::uint32_t height) {
		PostConstants constants = MakePostConstants({}, width, height);
		constants.params[0] = amount;
		constants.params[1] = worldKept ? 1.0f : 0.0f;
		constants.params[2] = constants.params[3] = 0.0f;
		return constants;
	}

	std::string PostHlsl(const AntiAliasing& value) {
		if (value.mode == AntiAliasingMode::Fxaa) return std::string(Shaders::PostCommonHlsl) + Shaders::FxaaHlsl + Shaders::UiMixHlsl;
		if (value.mode == AntiAliasingMode::Smaa) return std::string(Shaders::PostCommonHlsl) + Shaders::SmaaHlsl + Shaders::UiMixHlsl;
		return {};
	}

	std::unique_ptr<Backend> CreateBackend(Api api) {
		switch (api) {
			case Api::D3D11: return CreateD3D11Backend();
			case Api::D3D12: return CreateD3D12Backend();
			case Api::Vulkan: return CreateVulkanBackend();
			default: return nullptr;
		}
	}

	const char* ApiName(Api api) {
		switch (api) {
			case Api::D3D11: return "DirectX 11";
			case Api::D3D12: return "DirectX 12";
			case Api::Vulkan: return "Vulkan";
			default: return "unknown";
		}
	}

	const char* ApiConfigName(Api api) {
		switch (api) {
			case Api::D3D11: return "dx11";
			case Api::D3D12: return "dx12";
			case Api::Vulkan: return "vulkan";
			default: return "unknown";
		}
	}

	std::optional<Api> ApiFromConfigName(const std::string& name) {
		const std::string word = StringUtils::ToLower(name);
		if (word == "dx11" || word == "d3d11" || word == "directx11") return Api::D3D11;
		if (word == "dx12" || word == "d3d12" || word == "directx12") return Api::D3D12;
		if (word == "vulkan" || word == "vk") return Api::Vulkan;
		return std::nullopt;
	}
}
