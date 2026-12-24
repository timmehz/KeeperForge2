#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

// Texture upscaling (config.yml texture_upscale, docs/game/renderer.md). The game's own textures for the 3D world are
// made exactly 2, 4 or 8 times as large when they are first used (an 8x8 one 16x16, 32x32 or 64x64; one with a side
// under 8, or whose result would pass 4096 a side, is left as it is), by our own filter, on a thread of their own, so the
// world looks sharper close up without being redrawn: every new texel comes from the texels around it (no new detail is invented, no colors that were not there).
// - The picture is doubled step by step (x4 is two doublings), each followed by back-projection: the doubled picture,
//   shrunk again, is compared with the one it came from and the difference spread back over it, a few rounds, so the
//   larger picture keeps the original's fine detail. The edges are found once, on the original, and only clear ones
//   are followed (grain is smoothed plainly, not streaked).
// - The game packs many small textures into one; a picture whose sides are multiples of 16 is made in 16x16 pieces, each
//   with what is around it, and each piece is kept on disk under its own texels, so it is found wherever it is packed.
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

	// The factor a texture of this size gets for the setting factor (2, 4 or 8): that factor exactly, or 1 when it is left
	// as it is (a side under 8, too small to gain, or a result past 4096 a side).
	std::uint32_t UpscaleFactorFor(std::uint32_t width, std::uint32_t height, std::uint32_t factor);
	// The picture upscaled by factor, here and now.
	void UpscalePicture(const UpscaleSource& source, std::uint32_t factor, UpscaledPicture& out);
	// A key for a picture and how it is sampled (the same picture always gives the same key).
	std::uint64_t UpscaleKey(const UpscaleSource& source, std::uint32_t factor);

	// The worker: Request queues a picture (copied) under its key, once; Find gives the finished picture, or null while
	// it is queued or being made. Finished pictures are kept (at most about 256 MB, the oldest dropped first), so a
	// texture made again (a new level, another renderer) does not wait again. With a cache folder set, every piece made is
	// also added to a compressed pack file there, one a factor (pieces_x2.kfp, pieces_x4.kfp, pieces_x8.kfp), and a piece found there is read instead of being made:
	// after the first time, the sharper textures are there almost as soon as they are drawn. Set it before the first
	// request (later calls are ignored).
	void SetUpscaleCacheFolder(const std::filesystem::path& folder);
	void RequestUpscale(std::uint64_t key, const UpscaleSource& source, std::uint32_t factor);
	std::shared_ptr<const UpscaledPicture> FindUpscaled(std::uint64_t key);

	// ---- Upscaling ahead (the game's TexturePrepass, in the main menu): the pieces of a picture, as a texture page holding
	// it would give them (its sides multiples of 16, at least 16; factor the page's), found in the cache or made.
	struct UpscalePieceCounts {
		std::uint32_t pieces = 0;
		// One texel throughout: never kept, nothing to make.
		std::uint32_t plain = 0;
		std::uint32_t kept = 0;
		// Not kept yet (CountUpscalePieces), or made now (PrepareUpscalePieces).
		std::uint32_t missing = 0;
	};
	UpscalePieceCounts CountUpscalePieces(const UpscaleSource& source, std::uint32_t factor);
	// Makes and keeps the pieces still missing; afterEachMade (if set) is called after each one. Any thread, several at once.
	// modded: a mod's texture, kept in the mods' pack (modded_pieces_x<n>.kfp) rather than the game's.
	UpscalePieceCounts PrepareUpscalePieces(const UpscaleSource& source, std::uint32_t factor, const std::function<void()>& afterEachMade, bool modded = false);

	// ---- Mods' pieces ([user, 2026-12-18]): kept apart in modded_pieces_x2/x4/x8.kfp. The game's start gives the mods'
	// signature (every mod and texture they bring, ResetModdedUpscaleCache): when it is not the one the mods' packs were made
	// with, they are removed and made again from nothing (a mod removed leaves nothing of its own behind). Then
	// SetUpscaleModdedPieces(true) while mods are in use: pieces made while playing go into the mods' packs (the game's own
	// were all made in the main menu), and pieces are looked for there too. Without mods the mods' packs are never opened.
	struct ModdedUpscaleReset {
		// The signature was not the one kept: the mods' packs were removed (if any were there).
		bool changed = false;
		std::uint32_t packsRemoved = 0;
		std::uint64_t bytesRemoved = 0;
	};
	// After SetUpscaleCacheFolder and before anything opens the packs (the game's start; nothing in the renderer process).
	// An empty signature: no mods; their packs and the kept signature are removed.
	ModdedUpscaleReset ResetModdedUpscaleCache(const std::string& signature);
	void SetUpscaleModdedPieces(bool on);
	// Whether the game kept a mods' signature this start (for the renderer process, which starts after it).
	bool ModdedUpscaleSignaturePresent();

	// ---- The cache's own checks.
	struct UpscaleCacheRepair {
		// There was a cache file of the current form to look at.
		bool checked = false;
		// Of an older form: it is started again at the first use.
		bool startedAgain = false;
		// The single pack of before (pieces.kfp, x4's pieces) became pieces_x4.kfp (or was removed, that one being there).
		bool renamedOld = false;
		// Written again without the damaged parts and the records made again.
		bool rewritten = false;
		std::uint64_t kept = 0;
		// Places where the file was damaged (a record cut short when the game closed while writing, or garbage).
		std::uint64_t damaged = 0;
		// Records of a piece made again later (the later one is kept).
		std::uint64_t replaced = 0;
		std::uint64_t bytesBefore = 0;
		std::uint64_t bytesAfter = 0;
	};
	// At the start, after SetUpscaleCacheFolder and before any use (nothing may have the files open, so the game process
	// only, before the renderer process starts): reads every record's header in each factor's pack and writes it again
	// without what is damaged (the counts are all packs' together). Quick: the pictures' bytes are only copied, not checked (VerifyUpscaleCache does that).
	UpscaleCacheRepair RepairUpscaleCache();
	// Every kept piece of factor's packs (the game's, and the mods' while they are in use) checked against its CRC; a damaged one is forgotten, so it is made again (by the next
	// CountUpscalePieces and PrepareUpscalePieces, or when it is drawn). progress (if set) is told how far it is. Returns
	// how many were damaged. Any thread.
	std::uint64_t VerifyUpscaleCache(std::uint32_t factor, const std::function<void(std::uint64_t done, std::uint64_t total)>& progress);
}
