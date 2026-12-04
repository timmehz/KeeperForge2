#pragma once
#include <cstdint>
#include <memory>
#include <vector>

// Texture upscaling (config.yml texture_upscale, docs/game/renderer.md). The game's own textures for the 3D world are
// made 2 or 4 times as large when they are first used, by our own filter, on a thread of their own, so the world looks
// sharper close up without being redrawn: every new texel comes from the texels around it (no new detail is invented,
// no colors that were not there).
// - Along an edge the texels around a point are mixed along the edge's line and hardly across it (a kernel steered by
//   the local edge direction), so edges stay sharp and diagonals do not turn to stairs.
// - Each result is kept between the darkest and lightest of the texels it came from (no halos), then given a light
//   sharpening that is kept the same way.
// - See-through texels give no color (their neighbours' is used), and a texture whose alpha is only on or off keeps it
//   so (cut-outs stay crisp).
// Our own code, no third-party library or trained model.
namespace KeeperForge2::Render {
	// The picture a texture is upscaled from: BGRA, alpha in the top byte, rows packed.
	struct UpscaleSource {
		const std::uint32_t* pixels = nullptr;
		std::uint32_t width = 0;
		std::uint32_t height = 0;
		// Whether sampling wraps around (the texture tiles) in u and v, so its edges are mixed with the other side.
		bool wrapU = true;
		bool wrapV = true;
	};
	struct UpscaledPicture {
		std::vector<std::uint32_t> pixels;
		std::uint32_t width = 0;
		std::uint32_t height = 0;
	};

	// The next mip level of a BGRA picture (width x height, rows packed) into to (half the size, never below 1): each texel
	// the alpha-weighted average of the 2x2 it covers. binaryAlpha: every alpha is 0 or 255 (cut-outs), and stays so.
	void HalveMip(const std::uint32_t* from, std::uint32_t width, std::uint32_t height, std::uint32_t* to, bool binaryAlpha);

	// The factor a texture of this size gets (factor is 2 or 4; a side is never made past 1024, smaller factors then),
	// or 1 when it is left as it is (too small to gain, or too large).
	std::uint32_t UpscaleFactorFor(std::uint32_t width, std::uint32_t height, std::uint32_t factor);
	// The picture upscaled by factor, here and now.
	void UpscalePicture(const UpscaleSource& source, std::uint32_t factor, UpscaledPicture& out);
	// A key for a picture and how it is sampled (the same picture always gives the same key).
	std::uint64_t UpscaleKey(const UpscaleSource& source, std::uint32_t factor);

	// The worker: Request queues a picture (copied) under its key, once; Find gives the finished picture, or null while
	// it is queued or being made. Finished pictures are kept (at most about 256 MB, the oldest dropped first), so a
	// texture made again (a new level, another renderer) does not wait again.
	void RequestUpscale(std::uint64_t key, const UpscaleSource& source, std::uint32_t factor);
	std::shared_ptr<const UpscaledPicture> FindUpscaled(std::uint64_t key);
}
