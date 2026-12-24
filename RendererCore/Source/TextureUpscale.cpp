#include "TextureUpscale.h"
#include "Backend.h"
#include "Logger.h"
#include <Windows.h>
#include <compressapi.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace KeeperForge2::Render {
	namespace {
		// The kernel's width (in source texels) where the picture is flat, and how much a clear edge stretches it along
		// the edge and narrows it across.
		constexpr float BaseSigma = 0.55f;
		constexpr float AlongStretch = 1.6f;
		constexpr float AcrossNarrow = 0.45f;
		// How clearly one way the slopes around a texel must run to count as an edge: below CoherenceLow none (grain and
		// noise, whose slopes run every way), fully from CoherenceHigh. [user, 2026-12-17] With every slight leaning
		// followed, grainy stone turned into worm-like streaks at x4.
		constexpr float CoherenceLow = 0.45f;
		constexpr float CoherenceHigh = 0.85f;
		// The light sharpening at the end (0: none), kept within its 3 by 3 neighbourhood.
		constexpr float Sharpen = 0.25f;
		// [user, 2026-12-18] Every texture gets exactly the setting's factor (x2, x4 or x8: an 8x8 one becomes 16x16, 32x32
		// or 64x64), none more or less. Only a texture with a side under LeastSide (nothing to gain) or one whose result
		// would pass MostMadeSide a side (more than any card should hold for one texture) is left as it is.
		constexpr std::uint32_t LeastSide = 8;
		constexpr std::uint32_t MostMadeSide = 4096;
		constexpr std::uint32_t MostFactor = 8;
		// Back-projection rounds after each doubling.
		constexpr int BackProjectRounds = 2;
		// Goes into every key: raise it when the filter changes, so pieces kept on disk by the old one are not used.
		constexpr std::uint32_t FilterVersion = 3;
		// The game packs many small textures into one (a page; [verified, 2026-12-17] the cache's 128x128 pictures held
		// sprites, cut-outs and wall pieces in squares of 16, 32 and 64, packed differently each game), so a page is made in
		// pieces of BlockSide texels, each kept under a key of its own texels: the same small texture finds its piece
		// wherever it is packed. Each piece is made with BlockMargin texels of what is around it (the filter reaches that
		// far), so a large texture has no seams between its pieces.
		constexpr std::int32_t BlockSide = 16;
		constexpr std::int32_t BlockMargin = 6;
		constexpr std::size_t MostKeptBytes = 256u * 1024u * 1024u;
		// Pieces made this game, kept in memory too (read again without the disk).
		constexpr std::size_t MostRecentBytes = 64u * 1024u * 1024u;

		struct Texel {
			float c[3];
			float a;
		};
		std::int32_t Wrap(std::int32_t i, std::int32_t size, bool wrap) {
			if (wrap) {
				i %= size;
				return i < 0 ? i + size : i;
			}
			return std::clamp(i, 0, size - 1);
		}
	}

	// The next mip level of a BGRA picture (alpha in the top byte), our own box filter: each texel is the average of
	// the 2x2 it covers (an odd last row or column is left out; a side of 1 stays 1). Colors are weighted by alpha, so
	// see-through texels do not bleed their color into the rest. binaryAlpha: every alpha of the texture is 0 or 255
	// (cut-outs, which the alpha test drops); it stays so, a texel opaque when at least half of what it covers is, so
	// cut-outs keep their shape far away instead of thinning out.
	void HalveMip(const std::uint32_t* from, std::uint32_t width, std::uint32_t height, std::uint32_t* to, bool binaryAlpha) {
		const std::uint32_t toWidth = MipLevelSize(width, 1);
		const std::uint32_t toHeight = MipLevelSize(height, 1);
		for (std::uint32_t y = 0; y < toHeight; ++y) {
			const std::uint32_t y0 = std::min<std::uint32_t>(y * 2, height - 1);
			const std::uint32_t y1 = std::min<std::uint32_t>(y * 2 + 1, height - 1);
			for (std::uint32_t x = 0; x < toWidth; ++x) {
				const std::uint32_t x0 = std::min<std::uint32_t>(x * 2, width - 1);
				const std::uint32_t x1 = std::min<std::uint32_t>(x * 2 + 1, width - 1);
				const std::uint32_t texels[4] = { from[y0 * width + x0], from[y0 * width + x1], from[y1 * width + x0], from[y1 * width + x1] };
				std::uint32_t alphaSum = 0;
				std::uint32_t opaque = 0;
				std::uint32_t weighted[3]{};
				std::uint32_t plain[3]{};
				for (const std::uint32_t texel : texels) {
					const std::uint32_t alpha = texel >> 24;
					alphaSum += alpha;
					if (alpha >= 128) ++opaque;
					for (std::uint32_t channel = 0; channel < 3; ++channel) {
						const std::uint32_t value = (texel >> (channel * 8)) & 0xFF;
						weighted[channel] += value * alpha;
						plain[channel] += value;
					}
				}
				std::uint32_t result = 0;
				for (std::uint32_t channel = 0; channel < 3; ++channel) {
					const std::uint32_t value = alphaSum != 0 ? (weighted[channel] + alphaSum / 2) / alphaSum : (plain[channel] + 2) / 4;
					result |= std::min<std::uint32_t>(value, 255) << (channel * 8);
				}
				const std::uint32_t alpha = binaryAlpha ? (opaque * 2 >= 4 ? 255u : 0u) : (alphaSum + 2) / 4;
				to[y * toWidth + x] = result | alpha << 24;
			}
		}
	}

	std::uint32_t UpscaleFactorFor(std::uint32_t width, std::uint32_t height, std::uint32_t factor) {
		const std::uint32_t smaller = (std::min)(width, height), larger = (std::max)(width, height);
		if (factor < 2) return 1;
		const std::uint32_t f = factor >= MostFactor ? MostFactor : factor >= 4 ? 4 : 2;
		if (smaller < LeastSide || static_cast<std::uint64_t>(larger) * f > MostMadeSide) return 1;
		return f;
	}

	namespace {
		// FNV-1a over 32-bit values.
		struct KeyMaker {
			std::uint64_t h = 0xCBF29CE484222325ull;
			void Mix(std::uint32_t value) {
				for (int b = 0; b < 4; ++b) {
					h ^= (value >> (b * 8)) & 0xFF;
					h *= 0x100000001B3ull;
				}
			}
		};
	}

	std::uint64_t UpscaleKey(const UpscaleSource& source, std::uint32_t factor) {
		KeyMaker key;
		// The filter's version: a changed filter makes new keys.
		key.Mix(FilterVersion);
		key.Mix(source.width);
		key.Mix(source.height);
		key.Mix(factor | (source.wrapU ? 0x100u : 0u) | (source.wrapV ? 0x200u : 0u));
		const std::size_t count = static_cast<std::size_t>(source.width) * source.height;
		for (std::size_t i = 0; i < count; ++i) key.Mix(source.pixels[i]);
		return key.h;
	}

	namespace {
		// One picture being upscaled, as numbers (color 0-255, alpha 0-1).
		struct Plane {
			std::vector<Texel> texel;
			std::int32_t w = 0;
			std::int32_t h = 0;
			const Texel& At(std::int32_t x, std::int32_t y, bool wrapU, bool wrapV) const {
				return texel[static_cast<std::size_t>(Wrap(y, h, wrapV)) * w + Wrap(x, w, wrapU)];
			}
		};
		// Which way the edge at a texel runs and how far the kernel reaches along and across it.
		struct Steer {
			float alongX, alongY;
			float sigmaAlong, sigmaAcross;
		};

		// The edges of the picture as it came (found once, used by every doubling, so a doubling never follows the
		// patterns the one before made): brightness (see-through texels count as dark, so a cut-out's outline is an edge
		// too), its slopes, and the structure around each texel (slopes multiplied out, smoothed 1-4-6-4-1 over 5 by 5).
		std::vector<Steer> SteerOf(const Plane& in, bool wrapU, bool wrapV) {
			const std::int32_t w = in.w, h = in.h;
			std::vector<float> light(in.texel.size());
			for (std::size_t i = 0; i < in.texel.size(); ++i) {
				const Texel& t = in.texel[i];
				light[i] = (0.299f * t.c[2] + 0.587f * t.c[1] + 0.114f * t.c[0]) * t.a;
			}
			const auto lightAt = [&](std::int32_t x, std::int32_t y) { return light[static_cast<std::size_t>(Wrap(y, h, wrapV)) * w + Wrap(x, w, wrapU)]; };
			std::vector<float> jxx(in.texel.size()), jxy(in.texel.size()), jyy(in.texel.size());
			for (std::int32_t y = 0; y < h; ++y) {
				for (std::int32_t x = 0; x < w; ++x) {
					const float gx = (lightAt(x + 1, y) - lightAt(x - 1, y)) * 0.5f;
					const float gy = (lightAt(x, y + 1) - lightAt(x, y - 1)) * 0.5f;
					const std::size_t i = static_cast<std::size_t>(y) * w + x;
					jxx[i] = gx * gx;
					jxy[i] = gx * gy;
					jyy[i] = gy * gy;
				}
			}
			constexpr float Binomial[5] = { 1.0f, 4.0f, 6.0f, 4.0f, 1.0f };
			std::vector<Steer> steer(in.texel.size());
			for (std::int32_t y = 0; y < h; ++y) {
				for (std::int32_t x = 0; x < w; ++x) {
					float sxx = 0.0f, sxy = 0.0f, syy = 0.0f;
					for (std::int32_t oy = -2; oy <= 2; ++oy) {
						for (std::int32_t ox = -2; ox <= 2; ++ox) {
							const float k = Binomial[ox + 2] * Binomial[oy + 2] / 256.0f;
							const std::size_t j = static_cast<std::size_t>(Wrap(y + oy, h, wrapV)) * w + Wrap(x + ox, w, wrapU);
							sxx += k * jxx[j];
							sxy += k * jxy[j];
							syy += k * jyy[j];
						}
					}
					const float trace = sxx + syy;
					const float spread = std::sqrt((sxx - syy) * (sxx - syy) + 4.0f * sxy * sxy);
					const float larger = (trace + spread) * 0.5f, smaller = (trace - spread) * 0.5f;
					// The slope's way (the larger eigenvector); the edge runs square to it.
					float gx, gy;
					if (std::fabs(sxy) > 1.0e-6f) {
						gx = larger - syy;
						gy = sxy;
					}
					else if (sxx >= syy) {
						gx = 1.0f;
						gy = 0.0f;
					}
					else {
						gx = 0.0f;
						gy = 1.0f;
					}
					const float length = std::sqrt(gx * gx + gy * gy);
					gx /= length;
					gy /= length;
					// How clearly one way (0 flat, grain or a corner; 1 a clean edge); faint slopes (a few levels) count as flat.
					const float raw = larger + smaller > 1.0e-3f ? (larger - smaller) / (larger + smaller) : 0.0f;
					const float t = std::clamp((raw - CoherenceLow) / (CoherenceHigh - CoherenceLow), 0.0f, 1.0f);
					const float coherence = t * t * (3.0f - 2.0f * t) * std::clamp(trace / 16.0f, 0.0f, 1.0f);
					Steer& st = steer[static_cast<std::size_t>(y) * w + x];
					st.alongX = -gy;
					st.alongY = gx;
					st.sigmaAlong = BaseSigma * (1.0f + AlongStretch * coherence);
					st.sigmaAcross = BaseSigma * (1.0f - AcrossNarrow * coherence);
				}
			}
			return steer;
		}

		// The darkest and lightest color of the 2 by 2 source texels nearest a place (px, py in source texels), from the
		// texels that are not see-through; false when all four are.
		bool NearestRange(const Plane& in, float px, float py, bool wrapU, bool wrapV, float (&low)[3], float (&high)[3]) {
			const auto ix = static_cast<std::int32_t>(std::floor(px)), iy = static_cast<std::int32_t>(std::floor(py));
			bool any = false;
			for (int c = 0; c < 3; ++c) {
				low[c] = 255.0f;
				high[c] = 0.0f;
			}
			for (std::int32_t j = 0; j <= 1; ++j) {
				for (std::int32_t i = 0; i <= 1; ++i) {
					const Texel& t = in.At(ix + i, iy + j, wrapU, wrapV);
					if (!(t.a > 0.0f)) continue;
					any = true;
					for (int c = 0; c < 3; ++c) {
						low[c] = (std::min)(low[c], t.c[c]);
						high[c] = (std::max)(high[c], t.c[c]);
					}
				}
			}
			return any;
		}

		// One doubling of in (inScale times the original's size): each new texel from the 4 by 4 texels around its place,
		// weighted by a kernel steered by the original's edge there (steer, sw x sh), color weighted by alpha, kept between
		// the darkest and lightest of the 2 by 2 nearest.
		Plane Double(const Plane& in, std::int32_t inScale, const std::vector<Steer>& steer, std::int32_t sw, std::int32_t sh, bool wrapU, bool wrapV,
			bool binaryAlpha) {
			Plane out;
			out.w = in.w * 2;
			out.h = in.h * 2;
			out.texel.resize(static_cast<std::size_t>(out.w) * out.h);
			const float toOriginal = 1.0f / static_cast<float>(2 * inScale);
			for (std::int32_t oy = 0; oy < out.h; ++oy) {
				const float py = (static_cast<float>(oy) + 0.5f) * 0.5f - 0.5f;
				const auto iy = static_cast<std::int32_t>(std::floor(py));
				const auto sy = static_cast<std::int32_t>(std::lround((static_cast<float>(oy) + 0.5f) * toOriginal - 0.5f));
				for (std::int32_t ox = 0; ox < out.w; ++ox) {
					const float px = (static_cast<float>(ox) + 0.5f) * 0.5f - 0.5f;
					const auto ix = static_cast<std::int32_t>(std::floor(px));
					const auto sx = static_cast<std::int32_t>(std::lround((static_cast<float>(ox) + 0.5f) * toOriginal - 0.5f));
					const Steer& st = steer[static_cast<std::size_t>(Wrap(sy, sh, wrapV)) * sw + Wrap(sx, sw, wrapU)];
					const float invAlong = 1.0f / (st.sigmaAlong * st.sigmaAlong), invAcross = 1.0f / (st.sigmaAcross * st.sigmaAcross);
					float sum[3] = {}, sumAlpha = 0.0f, sumWeight = 0.0f, plain[3] = {};
					for (std::int32_t j = -1; j <= 2; ++j) {
						for (std::int32_t i = -1; i <= 2; ++i) {
							const Texel& t = in.At(ix + i, iy + j, wrapU, wrapV);
							const float dx = static_cast<float>(ix + i) - px, dy = static_cast<float>(iy + j) - py;
							const float along = dx * st.alongX + dy * st.alongY;
							const float across = dx * st.alongY - dy * st.alongX;
							const float r2 = along * along * invAlong + across * across * invAcross;
							if (r2 >= 4.0f) continue;
							const float k = 1.0f - r2 * 0.25f;
							const float weight = k * k;
							const float colorWeight = weight * t.a;
							for (int c = 0; c < 3; ++c) {
								sum[c] += t.c[c] * colorWeight;
								plain[c] += t.c[c] * weight;
							}
							sumAlpha += colorWeight;
							sumWeight += weight;
						}
					}
					Texel result;
					if (!(sumWeight > 0.0f)) result = in.At(static_cast<std::int32_t>(std::lround(px)), static_cast<std::int32_t>(std::lround(py)), wrapU, wrapV);
					else {
						for (int c = 0; c < 3; ++c) result.c[c] = sumAlpha > 0.0f ? sum[c] / sumAlpha : plain[c] / sumWeight;
						result.a = sumAlpha / sumWeight;
						float low[3], high[3];
						if (NearestRange(in, px, py, wrapU, wrapV, low, high)) {
							for (int c = 0; c < 3; ++c) result.c[c] = std::clamp(result.c[c], low[c], high[c]);
						}
					}
					if (binaryAlpha) result.a = result.a >= 0.5f ? 1.0f : 0.0f;
					out.texel[static_cast<std::size_t>(oy) * out.w + ox] = result;
				}
			}
			return out;
		}

		// Back-projection: the doubled picture shrunk again (each 2 by 2 averaged, by alpha) is compared with the picture it
		// came from, and the difference, spread back over the doubled one (bilinear), is added to it; then kept between the
		// darkest and lightest of the 2 by 2 nearest source texels again (no halos). Repeated, it makes the larger picture
		// one that gives back the original when shrunk, which keeps fine detail the kernel alone softens.
		void BackProject(const Plane& in, Plane& out, bool wrapU, bool wrapV) {
			const std::int32_t w = in.w, h = in.h;
			std::vector<Texel> error(in.texel.size());
			for (int round = 0; round < BackProjectRounds; ++round) {
				for (std::int32_t y = 0; y < h; ++y) {
					for (std::int32_t x = 0; x < w; ++x) {
						float sum[3] = {}, alpha = 0.0f;
						for (std::int32_t j = 0; j <= 1; ++j) {
							for (std::int32_t i = 0; i <= 1; ++i) {
								const Texel& t = out.texel[static_cast<std::size_t>(y * 2 + j) * out.w + (x * 2 + i)];
								for (int c = 0; c < 3; ++c) sum[c] += t.c[c] * t.a;
								alpha += t.a;
							}
						}
						const Texel& source = in.texel[static_cast<std::size_t>(y) * w + x];
						Texel& e = error[static_cast<std::size_t>(y) * w + x];
						e.a = 0.0f;
						for (int c = 0; c < 3; ++c) e.c[c] = source.a > 0.0f && alpha > 0.0f ? source.c[c] - sum[c] / alpha : 0.0f;
					}
				}
				const auto errorAt = [&](std::int32_t x, std::int32_t y) -> const Texel& {
					return error[static_cast<std::size_t>(Wrap(y, h, wrapV)) * w + Wrap(x, w, wrapU)];
				};
				for (std::int32_t oy = 0; oy < out.h; ++oy) {
					const float py = (static_cast<float>(oy) + 0.5f) * 0.5f - 0.5f;
					const auto iy = static_cast<std::int32_t>(std::floor(py));
					const float fy = py - static_cast<float>(iy);
					for (std::int32_t ox = 0; ox < out.w; ++ox) {
						Texel& t = out.texel[static_cast<std::size_t>(oy) * out.w + ox];
						if (!(t.a > 0.0f)) continue;
						const float px = (static_cast<float>(ox) + 0.5f) * 0.5f - 0.5f;
						const auto ix = static_cast<std::int32_t>(std::floor(px));
						const float fx = px - static_cast<float>(ix);
						const Texel& e00 = errorAt(ix, iy);
						const Texel& e10 = errorAt(ix + 1, iy);
						const Texel& e01 = errorAt(ix, iy + 1);
						const Texel& e11 = errorAt(ix + 1, iy + 1);
						float low[3], high[3];
						const bool ranged = NearestRange(in, px, py, wrapU, wrapV, low, high);
						for (int c = 0; c < 3; ++c) {
							const float top = e00.c[c] + (e10.c[c] - e00.c[c]) * fx;
							const float bottom = e01.c[c] + (e11.c[c] - e01.c[c]) * fx;
							t.c[c] += top + (bottom - top) * fy;
							if (ranged) t.c[c] = std::clamp(t.c[c], low[c], high[c]);
						}
					}
				}
			}
		}

		std::uint32_t Doublings(std::uint32_t factor) {
			std::uint32_t doublings = 0;
			for (std::uint32_t f = (std::max)(factor, 1u); f > 1; f >>= 1) ++doublings;
			return doublings;
		}
	}

	void UpscalePicture(const UpscaleSource& source, std::uint32_t factor, UpscaledPicture& out) {
		// Doublings: x2 once, x4 twice, x8 three times (any other factor is taken as the next power of two below it).
		const std::uint32_t doublings = Doublings(factor);
		out.width = source.width << doublings;
		out.height = source.height << doublings;
		out.pixels.assign(static_cast<std::size_t>(out.width) * out.height, 0);
		if (source.width == 0 || source.height == 0 || source.pixels == nullptr) return;

		// The source as numbers, and whether its alpha is only fully on or off.
		Plane plane;
		plane.w = static_cast<std::int32_t>(source.width);
		plane.h = static_cast<std::int32_t>(source.height);
		plane.texel.resize(static_cast<std::size_t>(plane.w) * plane.h);
		bool binaryAlpha = true;
		for (std::size_t i = 0; i < plane.texel.size(); ++i) {
			const std::uint32_t p = source.pixels[i];
			plane.texel[i] = { { static_cast<float>(p & 0xFF), static_cast<float>((p >> 8) & 0xFF), static_cast<float>((p >> 16) & 0xFF) },
				static_cast<float>(p >> 24) / 255.0f };
			const std::uint32_t a = p >> 24;
			binaryAlpha = binaryAlpha && (a == 0 || a == 255);
		}
		// Doubled step by step, each step held to the picture it came from, all steered by the original's edges.
		const std::vector<Steer> steer = SteerOf(plane, source.wrapU, source.wrapV);
		const std::int32_t sw = plane.w, sh = plane.h;
		for (std::uint32_t step = 0; step < doublings; ++step) {
			Plane doubled = Double(plane, 1 << step, steer, sw, sh, source.wrapU, source.wrapV, binaryAlpha);
			BackProject(plane, doubled, source.wrapU, source.wrapV);
			plane = std::move(doubled);
		}

		// A light sharpening: away from the 3 by 3 average, kept between that neighbourhood's darkest and lightest.
		const std::int32_t ow = plane.w, oh = plane.h;
		for (std::int32_t oy = 0; oy < oh; ++oy) {
			for (std::int32_t ox = 0; ox < ow; ++ox) {
				const Texel& t = plane.texel[static_cast<std::size_t>(oy) * ow + ox];
				float value[3] = { t.c[0], t.c[1], t.c[2] };
				if (Sharpen > 0.0f && t.a > 0.0f) {
					float average[3] = {}, low[3] = { 255.0f, 255.0f, 255.0f }, high[3] = {};
					for (std::int32_t j = -1; j <= 1; ++j) {
						for (std::int32_t i = -1; i <= 1; ++i) {
							const Texel& n = plane.At(ox + i, oy + j, source.wrapU, source.wrapV);
							for (int c = 0; c < 3; ++c) {
								average[c] += n.c[c] / 9.0f;
								low[c] = (std::min)(low[c], n.c[c]);
								high[c] = (std::max)(high[c], n.c[c]);
							}
						}
					}
					for (int c = 0; c < 3; ++c) value[c] = std::clamp(t.c[c] + Sharpen * (t.c[c] - average[c]), low[c], high[c]);
				}
				std::uint32_t p = static_cast<std::uint32_t>(std::clamp(t.a * 255.0f + 0.5f, 0.0f, 255.0f)) << 24;
				for (int c = 0; c < 3; ++c) p |= static_cast<std::uint32_t>(std::clamp(value[c] + 0.5f, 0.0f, 255.0f)) << (c * 8);
				out.pixels[static_cast<std::size_t>(oy) * ow + ox] = p;
			}
		}
	}

	namespace {
		// ---- Pieces kept on disk (SetUpscaleCacheFolder): one pack file a factor, "pieces_x2.kfp", "pieces_x4.kfp" and
		// "pieces_x8.kfp" ([user, 2026-12-18]; each setting finds its own, and changing it loses nothing), that only grows: an 8-byte header
		// ("KFP2", the filter version it was started with), then records: a marker ("KFPR"), the key (8 bytes), width, height,
		// the bytes that follow and their CRC-32 (4 each), then the picture compressed: its BGRA turned into four planes (all
		// blues, greens, reds, alphas), each byte kept as its difference from the one before it in its row, deflated (MSZIP,
		// Windows' compression API; the same as a PNG's). Each record is added with one write in append mode, so the game and
		// the renderer process can share it. The index (key to place) is read at the first use and read on from where it
		// stopped when a key is not in it and the file has grown (the other process adds to it too); a later record of the
		// same key wins. A record whose bytes do not match their CRC when read is dropped and the piece made again.
		// RepairUpscaleCache, at the game's start before anything has the file open, cuts out what is damaged (a record cut
		// short when the game closed while writing, or garbage) and records made again, finding the next record by its marker.
		// [user, 2026-12-17] One PNG a picture first: 3,178 files, most never used again (pages packed anew each game).
		constexpr std::uint32_t PackMagic = 0x3250464B; // "KFP2"
		constexpr std::uint32_t RecordMagic = 0x5250464B; // "KFPR"
		constexpr std::uint32_t RecordHeaderBytes = 28;
		struct PackEntry {
			std::uint64_t offset = 0;
			std::uint32_t width = 0;
			std::uint32_t height = 0;
			std::uint32_t bytes = 0;
			std::uint32_t crc = 0;
		};
		struct PieceStore {
			std::mutex mutex;
			std::filesystem::path folder;
			// 2, 4 or 8: the pieces this pack holds, and its name.
			std::uint32_t factor = 2;
			// The mods' pack (modded_pieces_x<factor>.kfp) rather than the game's own.
			bool modded = false;
			HANDLE reader = INVALID_HANDLE_VALUE;
			HANDLE appender = INVALID_HANDLE_VALUE;
			bool opened = false;
			bool warned = false;
			std::unordered_map<std::uint64_t, PackEntry> index;
			// Where the index's reading stopped (the end of the last whole record).
			std::uint64_t scannedEnd = 8;
			// Pieces made or read this game, the newest last (at most MostRecentBytes).
			std::unordered_map<std::uint64_t, std::shared_ptr<const UpscaledPicture>> recent;
			std::deque<std::uint64_t> recentOrder;
			std::size_t recentBytes = 0;
		};
		// x2, x4, x8 as 0, 1, 2; the mods' packs after the game's.
		constexpr std::size_t FactorCount = 3;
		constexpr std::size_t StoreCount = FactorCount * 2;
		std::size_t StoreIndex(std::uint32_t factor, bool modded) { return (factor >= 8 ? 2 : factor >= 4 ? 1 : 0) + (modded ? FactorCount : 0); }
		// Never destroyed: the worker may still be running when the game ends.
		PieceStore& Store(std::uint32_t factor, bool modded = false) {
			static PieceStore* stores = [] {
				auto* made = new PieceStore[StoreCount];
				for (std::size_t i = 0; i < StoreCount; ++i) {
					made[i].factor = 2u << (i % FactorCount);
					made[i].modded = i >= FactorCount;
				}
				return made;
			}();
			return stores[StoreIndex(factor, modded)];
		}
		// [user, 2026-12-18] Mods' pieces are kept apart from the game's, in modded_pieces_x<n>.kfp, so the mods' packs can be
		// started again from nothing when the mods change (ResetModdedUpscaleCache) and the game's stay.
		std::filesystem::path PackPath(const PieceStore& store) {
			return store.folder / ((store.modded ? "modded_pieces_x" : "pieces_x") + std::to_string(store.factor) + ".kfp");
		}
		constexpr const char* ModdedSignatureFile = "modded_pieces.signature";
		// Set when mods with textures (or code that may paint them) are in use: pieces made while playing go into the mods'
		// packs (they may be of a mod's texture: the game's own were made ahead in the main menu), and pieces are looked for
		// there too. Without mods the mods' packs are never opened (nor made).
		std::atomic<bool> moddedPieces = false;
		bool ReadAt(HANDLE file, std::uint64_t offset, void* into, std::uint32_t bytes) {
			OVERLAPPED at{};
			at.Offset = static_cast<DWORD>(offset);
			at.OffsetHigh = static_cast<DWORD>(offset >> 32);
			DWORD read = 0;
			return ReadFile(file, into, bytes, &read, &at) && read == bytes;
		}
		// CRC-32 (the zip and PNG one), our own table.
		std::uint32_t Crc32(const std::uint8_t* data, std::size_t size) {
			static const auto table = [] {
				std::array<std::uint32_t, 256> made{};
				for (std::uint32_t i = 0; i < 256; ++i) {
					std::uint32_t c = i;
					for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
					made[i] = c;
				}
				return made;
			}();
			std::uint32_t crc = 0xFFFFFFFFu;
			for (std::size_t i = 0; i < size; ++i) crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
			return crc ^ 0xFFFFFFFFu;
		}
		// A record's header as read, and whether it can be one.
		struct RecordHeader {
			std::uint32_t magic, keyLow, keyHigh, width, height, bytes, crc;
			std::uint64_t Key() const { return static_cast<std::uint64_t>(keyLow) | static_cast<std::uint64_t>(keyHigh) << 32; }
			bool Sane() const {
				return magic == RecordMagic && width != 0 && height != 0 && width <= MostMadeSide && height <= MostMadeSide && bytes != 0
					&& bytes <= static_cast<std::uint64_t>(width) * height * 4 + 65536;
			}
		};
		static_assert(sizeof(RecordHeader) == RecordHeaderBytes);
		// With the store's lock held: the index read on from where it stopped, up to the last whole record.
		void ScanOn(PieceStore& store) {
			if (store.reader == INVALID_HANDLE_VALUE) return;
			LARGE_INTEGER size{};
			if (!GetFileSizeEx(store.reader, &size)) return;
			const auto fileSize = static_cast<std::uint64_t>(size.QuadPart);
			std::uint64_t end = store.scannedEnd;
			for (;;) {
				RecordHeader record{};
				if (end + RecordHeaderBytes > fileSize || !ReadAt(store.reader, end, &record, RecordHeaderBytes)) break;
				if (!record.Sane() || end + RecordHeaderBytes + record.bytes > fileSize) break;
				store.index[record.Key()] = { end + RecordHeaderBytes, record.width, record.height, record.bytes, record.crc };
				end += RecordHeaderBytes + record.bytes;
			}
			store.scannedEnd = end;
		}
		// With the store's lock held: the pack opened and its index read, once.
		void OpenPack(PieceStore& store) {
			if (store.opened) return;
			store.opened = true;
			if (store.folder.empty()) return;
			std::error_code error;
			std::filesystem::create_directories(store.folder, error);
			const std::wstring path = PackPath(store).wstring();
			store.reader = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (store.reader == INVALID_HANDLE_VALUE) {
				Logger::Warning("Texture upscaling: could not open its cache in " + store.folder.string() + "; textures are made again each time.");
				return;
			}
			LARGE_INTEGER size{};
			GetFileSizeEx(store.reader, &size);
			std::uint32_t header[2]{};
			if (size.QuadPart < 8 || !ReadAt(store.reader, 0, header, 8) || header[0] != PackMagic) {
				// New, or not ours (an older form): started again.
				header[0] = PackMagic;
				header[1] = FilterVersion;
				LARGE_INTEGER start{};
				DWORD written = 0;
				if (SetFilePointerEx(store.reader, start, nullptr, FILE_BEGIN)) {
					SetEndOfFile(store.reader);
					WriteFile(store.reader, header, 8, &written, nullptr);
				}
			}
			store.scannedEnd = 8;
			ScanOn(store);
			store.appender = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
			Logger::Debug("Texture upscaling: its " + std::string(store.modded ? "mods' " : "") + "x" + std::to_string(store.factor) + " cache holds " + std::to_string(store.index.size()) + " pieces ("
				+ std::to_string(store.scannedEnd / 1024) + " KB).");
		}
		// With the store's lock held: the key's place, reading on in the file when it is not known yet.
		const PackEntry* Locate(PieceStore& store, std::uint64_t key) {
			OpenPack(store);
			auto found = store.index.find(key);
			if (found == store.index.end()) {
				ScanOn(store);
				found = store.index.find(key);
			}
			return found == store.index.end() ? nullptr : &found->second;
		}

		// The picture as the pack keeps it (four planes, each byte the difference from the one before it in its row).
		void ToPlanes(const UpscaledPicture& picture, std::vector<std::uint8_t>& out) {
			const std::size_t count = picture.pixels.size();
			out.resize(count * 4);
			for (std::uint32_t plane = 0; plane < 4; ++plane) {
				std::uint8_t* to = out.data() + plane * count;
				for (std::uint32_t y = 0; y < picture.height; ++y) {
					std::uint8_t before = 0;
					for (std::uint32_t x = 0; x < picture.width; ++x) {
						const auto value = static_cast<std::uint8_t>(picture.pixels[static_cast<std::size_t>(y) * picture.width + x] >> (plane * 8));
						to[static_cast<std::size_t>(y) * picture.width + x] = static_cast<std::uint8_t>(value - before);
						before = value;
					}
				}
			}
		}
		void FromPlanes(const std::vector<std::uint8_t>& planes, UpscaledPicture& picture) {
			const std::size_t count = static_cast<std::size_t>(picture.width) * picture.height;
			picture.pixels.assign(count, 0);
			for (std::uint32_t plane = 0; plane < 4; ++plane) {
				const std::uint8_t* from = planes.data() + plane * count;
				for (std::uint32_t y = 0; y < picture.height; ++y) {
					std::uint8_t value = 0;
					for (std::uint32_t x = 0; x < picture.width; ++x) {
						const std::size_t i = static_cast<std::size_t>(y) * picture.width + x;
						value = static_cast<std::uint8_t>(value + from[i]);
						picture.pixels[i] |= static_cast<std::uint32_t>(value) << (plane * 8);
					}
				}
			}
		}

		// With the store's lock held: a piece made or read this game kept in memory too.
		void Remember(PieceStore& store, std::uint64_t key, std::shared_ptr<const UpscaledPicture> piece) {
			const std::size_t bytes = piece->pixels.size() * 4;
			if (!store.recent.emplace(key, std::move(piece)).second) return;
			store.recentOrder.push_back(key);
			store.recentBytes += bytes;
			while (store.recentBytes > MostRecentBytes && store.recentOrder.size() > 1) {
				const auto found = store.recent.find(store.recentOrder.front());
				store.recentOrder.pop_front();
				if (found == store.recent.end()) continue;
				store.recentBytes -= found->second->pixels.size() * 4;
				store.recent.erase(found);
			}
		}

		// The piece under key in one store, from this game's or its pack; null when there is none (or its bytes are damaged).
		std::shared_ptr<const UpscaledPicture> FindIn(PieceStore& store, std::uint64_t key) {
			std::lock_guard lock(store.mutex);
			if (const auto found = store.recent.find(key); found != store.recent.end()) return found->second;
			const PackEntry* located = Locate(store, key);
			if (located == nullptr || store.reader == INVALID_HANDLE_VALUE) return nullptr;
			const PackEntry entry = *located;
			std::vector<std::uint8_t> packed(entry.bytes);
			auto piece = std::make_shared<UpscaledPicture>();
			piece->width = entry.width;
			piece->height = entry.height;
			std::vector<std::uint8_t> planes(static_cast<std::size_t>(entry.width) * entry.height * 4);
			DECOMPRESSOR_HANDLE decompressor = nullptr;
			SIZE_T made = 0;
			const bool ok = ReadAt(store.reader, entry.offset, packed.data(), entry.bytes) && Crc32(packed.data(), packed.size()) == entry.crc
				&& CreateDecompressor(COMPRESS_ALGORITHM_MSZIP, nullptr, &decompressor)
				&& Decompress(decompressor, packed.data(), packed.size(), planes.data(), planes.size(), &made) && made == planes.size();
			if (decompressor) CloseDecompressor(decompressor);
			if (!ok) {
				// Damaged: made again (and added again; the later record wins, and the start's repair drops this one).
				store.index.erase(key);
				return nullptr;
			}
			FromPlanes(planes, *piece);
			Remember(store, key, piece);
			return piece;
		}
		// The piece under key: the game's pack first, then (with mods) the mods'.
		std::shared_ptr<const UpscaledPicture> FindPiece(std::uint64_t key, std::uint32_t factor) {
			if (auto found = FindIn(Store(factor, false), key)) return found;
			return moddedPieces ? FindIn(Store(factor, true), key) : nullptr;
		}
		bool HasIn(PieceStore& store, std::uint64_t key) {
			std::lock_guard lock(store.mutex);
			if (store.recent.contains(key)) return true;
			return Locate(store, key) != nullptr;
		}
		// Whether a piece is kept (this game's, or in a pack), without reading it.
		bool HasPiece(std::uint64_t key, std::uint32_t factor) {
			return HasIn(Store(factor, false), key) || (moddedPieces && HasIn(Store(factor, true), key));
		}

		// A piece just made, kept this game and added to the pack.
		void KeepPiece(std::uint64_t key, std::shared_ptr<const UpscaledPicture> piece, std::uint32_t factor, bool modded) {
			std::vector<std::uint8_t> planes;
			ToPlanes(*piece, planes);
			std::vector<std::uint8_t> record(RecordHeaderBytes + planes.size() + planes.size() / 8 + 4096);
			COMPRESSOR_HANDLE compressor = nullptr;
			SIZE_T packedBytes = 0;
			const bool packed = CreateCompressor(COMPRESS_ALGORITHM_MSZIP, nullptr, &compressor)
				&& Compress(compressor, planes.data(), planes.size(), record.data() + RecordHeaderBytes, record.size() - RecordHeaderBytes, &packedBytes);
			if (compressor) CloseCompressor(compressor);
			const std::uint32_t width = piece->width, height = piece->height;
			PieceStore& store = Store(factor, modded);
			std::lock_guard lock(store.mutex);
			Remember(store, key, std::move(piece));
			OpenPack(store);
			if (!packed || store.appender == INVALID_HANDLE_VALUE) return;
			const RecordHeader header{ RecordMagic, static_cast<std::uint32_t>(key), static_cast<std::uint32_t>(key >> 32), width, height,
				static_cast<std::uint32_t>(packedBytes), Crc32(record.data() + RecordHeaderBytes, packedBytes) };
			std::memcpy(record.data(), &header, sizeof(header));
			DWORD written = 0;
			const auto bytes = static_cast<DWORD>(RecordHeaderBytes + packedBytes);
			if ((!WriteFile(store.appender, record.data(), bytes, &written, nullptr) || written != bytes) && !store.warned) {
				store.warned = true;
				Logger::Warning("Texture upscaling: could not add to its cache in " + store.folder.string() + "; textures are made again next time.");
			}
		}

		// How the worker did, for the log (only its own thread counts these).
		struct Counts {
			std::uint64_t pictures = 0;
			std::uint64_t piecesRead = 0;
			std::uint64_t piecesMade = 0;
			std::uint64_t piecesPlain = 0;
			std::uint64_t madeMs = 0;
			std::uint64_t pictureMs = 0;
		};

		// The key of the piece at bx, by (a corner, multiples of BlockSide), and whether it is one texel throughout (plain:
		// then first is that texel).
		std::uint64_t PieceKey(const UpscaleSource& source, std::int32_t bx, std::int32_t by, std::uint32_t factor, bool& plain, std::uint32_t& first) {
			const auto w = static_cast<std::int32_t>(source.width);
			KeyMaker key;
			key.Mix(FilterVersion);
			key.Mix(0xB10C0000u | static_cast<std::uint32_t>(BlockSide));
			key.Mix(factor);
			first = source.pixels[static_cast<std::size_t>(by) * w + bx];
			plain = true;
			for (std::int32_t y = by; y < by + BlockSide; ++y) {
				for (std::int32_t x = bx; x < bx + BlockSide; ++x) {
					const std::uint32_t texel = source.pixels[static_cast<std::size_t>(y) * w + x];
					key.Mix(texel);
					plain = plain && texel == first;
				}
			}
			return key.h;
		}
		// The piece at bx, by made from it and BlockMargin texels around it (fetched as the picture is sampled: wrapped or
		// clamped), and kept (this game and in the pack).
		std::shared_ptr<UpscaledPicture> MakePiece(const UpscaleSource& source, std::int32_t bx, std::int32_t by, std::uint32_t factor, std::uint64_t key, bool modded) {
			const auto w = static_cast<std::int32_t>(source.width), h = static_cast<std::int32_t>(source.height);
			const std::uint32_t scale = 1u << Doublings(factor);
			const std::int32_t side = BlockSide + 2 * BlockMargin;
			std::vector<std::uint32_t> region(static_cast<std::size_t>(side) * side);
			for (std::int32_t y = 0; y < side; ++y) {
				for (std::int32_t x = 0; x < side; ++x) {
					region[static_cast<std::size_t>(y) * side + x] = source.pixels[static_cast<std::size_t>(Wrap(by - BlockMargin + y, h, source.wrapV)) * w
						+ Wrap(bx - BlockMargin + x, w, source.wrapU)];
				}
			}
			UpscaleSource regionSource;
			regionSource.pixels = region.data();
			regionSource.width = regionSource.height = static_cast<std::uint32_t>(side);
			// The margins hold what is around it, so the region itself does not wrap.
			regionSource.wrapU = regionSource.wrapV = false;
			UpscaledPicture regionOut;
			UpscalePicture(regionSource, factor, regionOut);
			const auto piece = static_cast<std::uint32_t>(BlockSide) * scale;
			auto made = std::make_shared<UpscaledPicture>();
			made->width = made->height = piece;
			made->pixels.resize(static_cast<std::size_t>(piece) * piece);
			const auto margin = static_cast<std::uint32_t>(BlockMargin) * scale;
			for (std::uint32_t y = 0; y < piece; ++y) {
				std::memcpy(&made->pixels[static_cast<std::size_t>(y) * piece], &regionOut.pixels[static_cast<std::size_t>(margin + y) * regionOut.width + margin],
					static_cast<std::size_t>(piece) * 4);
			}
			KeepPiece(key, made, factor, modded);
			return made;
		}
		bool InPieces(const UpscaleSource& source) {
			return source.width >= BlockSide && source.height >= BlockSide && source.width % BlockSide == 0 && source.height % BlockSide == 0;
		}

		// A picture upscaled in pieces (its sides multiples of BlockSide), each piece found in the cache or made.
		// A piece of one texel throughout (empty space, a flat color) is filled in, not kept.
		void UpscaleInPieces(const UpscaleSource& source, std::uint32_t factor, UpscaledPicture& out, Counts& counts) {
			const std::uint32_t scale = 1u << Doublings(factor);
			const auto w = static_cast<std::int32_t>(source.width), h = static_cast<std::int32_t>(source.height);
			out.width = source.width * scale;
			out.height = source.height * scale;
			out.pixels.assign(static_cast<std::size_t>(out.width) * out.height, 0);
			const auto piece = static_cast<std::uint32_t>(BlockSide) * scale;
			for (std::int32_t by = 0; by < h; by += BlockSide) {
				for (std::int32_t bx = 0; bx < w; bx += BlockSide) {
					std::uint32_t* const into = &out.pixels[static_cast<std::size_t>(by) * scale * out.width + static_cast<std::size_t>(bx) * scale];
					bool plain = false;
					std::uint32_t first = 0;
					const std::uint64_t key = PieceKey(source, bx, by, factor, plain, first);
					if (plain) {
						for (std::uint32_t y = 0; y < piece; ++y) std::fill_n(into + static_cast<std::size_t>(y) * out.width, piece, first);
						++counts.piecesPlain;
						continue;
					}
					const auto place = [&](const UpscaledPicture& made) {
						for (std::uint32_t y = 0; y < piece; ++y) {
							std::memcpy(into + static_cast<std::size_t>(y) * out.width, &made.pixels[static_cast<std::size_t>(y) * piece], static_cast<std::size_t>(piece) * 4);
						}
					};
					if (const auto found = FindPiece(key, factor); found && found->width == piece && found->height == piece) {
						place(*found);
						++counts.piecesRead;
						continue;
					}
					const ULONGLONG started = GetTickCount64();
					place(*MakePiece(source, bx, by, factor, key, moddedPieces));
					++counts.piecesMade;
					counts.madeMs += GetTickCount64() - started;
				}
			}
		}

		// A picture upscaled: in pieces when its sides allow, else whole (kept in the cache under its own key).
		void MakeUpscaled(std::uint64_t key, const UpscaleSource& source, std::uint32_t factor, UpscaledPicture& out, Counts& counts) {
			// Pages are at least 32 a side; a lone 16x16 picture is made whole as before.
			if (InPieces(source) && source.width >= 2 * BlockSide && source.height >= 2 * BlockSide) {
				UpscaleInPieces(source, factor, out, counts);
				return;
			}
			if (const auto found = FindPiece(key, factor); found && found->width == source.width << Doublings(factor) && found->height == source.height << Doublings(factor)) {
				out = *found;
				++counts.piecesRead;
				return;
			}
			const ULONGLONG started = GetTickCount64();
			UpscalePicture(source, factor, out);
			KeepPiece(key, std::make_shared<UpscaledPicture>(out), factor, moddedPieces);
			++counts.piecesMade;
			counts.madeMs += GetTickCount64() - started;
		}
	}

	void SetUpscaleCacheFolder(const std::filesystem::path& folder) {
		std::error_code error;
		std::filesystem::path absolute = folder.empty() ? folder : std::filesystem::absolute(folder, error);
		if (error) absolute.clear();
		for (const bool modded : { false, true }) {
			for (const std::uint32_t factor : { 2u, 4u, 8u }) {
				PieceStore& store = Store(factor, modded);
				std::lock_guard lock(store.mutex);
				if (!store.opened) store.folder = absolute;
			}
		}
	}

	UpscalePieceCounts CountUpscalePieces(const UpscaleSource& source, std::uint32_t factor) {
		UpscalePieceCounts counts;
		if (source.pixels == nullptr || !InPieces(source)) return counts;
		for (std::int32_t by = 0; by < static_cast<std::int32_t>(source.height); by += BlockSide) {
			for (std::int32_t bx = 0; bx < static_cast<std::int32_t>(source.width); bx += BlockSide) {
				bool plain = false;
				std::uint32_t first = 0;
				const std::uint64_t key = PieceKey(source, bx, by, factor, plain, first);
				++counts.pieces;
				if (plain) ++counts.plain;
				else if (HasPiece(key, factor)) ++counts.kept;
				else ++counts.missing;
			}
		}
		return counts;
	}

	UpscalePieceCounts PrepareUpscalePieces(const UpscaleSource& source, std::uint32_t factor, const std::function<void()>& afterEachMade, bool modded) {
		UpscalePieceCounts counts;
		if (source.pixels == nullptr || !InPieces(source)) return counts;
		for (std::int32_t by = 0; by < static_cast<std::int32_t>(source.height); by += BlockSide) {
			for (std::int32_t bx = 0; bx < static_cast<std::int32_t>(source.width); bx += BlockSide) {
				bool plain = false;
				std::uint32_t first = 0;
				const std::uint64_t key = PieceKey(source, bx, by, factor, plain, first);
				++counts.pieces;
				if (plain) ++counts.plain;
				else if (HasPiece(key, factor)) ++counts.kept;
				else {
					MakePiece(source, bx, by, factor, key, modded);
					++counts.missing;
					if (afterEachMade) afterEachMade();
				}
			}
		}
		return counts;
	}

	namespace {
		// One pack checked and written again without its damage (RepairUpscaleCache).
		UpscaleCacheRepair RepairPack(PieceStore& store) {
			UpscaleCacheRepair result;
			std::lock_guard lock(store.mutex);
			// Only before anything has the file open (the game's start).
			if (store.opened || store.folder.empty()) return result;
			const std::filesystem::path path = PackPath(store);
			std::error_code error;
			if (!std::filesystem::is_regular_file(path, error)) return result;
			const HANDLE file = CreateFileW(path.wstring().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (file == INVALID_HANDLE_VALUE) return result;
			LARGE_INTEGER size{};
			GetFileSizeEx(file, &size);
			const auto fileSize = static_cast<std::uint64_t>(size.QuadPart);
			result.checked = true;
			result.bytesBefore = fileSize;
			std::uint32_t header[2]{};
			if (fileSize < 8 || !ReadAt(file, 0, header, 8) || header[0] != PackMagic) {
				// An older form, or not ours: OpenPack starts it again.
				CloseHandle(file);
				result.startedAgain = true;
				return result;
			}
			// Every whole record, the last of each key kept; past damage, the next marker found.
			struct Kept {
				std::uint64_t offset;
				std::uint32_t length;
			};
			std::unordered_map<std::uint64_t, std::size_t> latest;
			std::vector<Kept> records;
			std::vector<bool> superseded;
			std::uint64_t at = 8;
			std::vector<std::uint8_t> window;
			while (at + RecordHeaderBytes <= fileSize) {
				RecordHeader record{};
				if (ReadAt(file, at, &record, RecordHeaderBytes) && record.Sane() && at + RecordHeaderBytes + record.bytes <= fileSize) {
					if (const auto found = latest.find(record.Key()); found != latest.end()) {
						superseded[found->second] = true;
						++result.replaced;
					}
					latest[record.Key()] = records.size();
					records.push_back({ at, RecordHeaderBytes + record.bytes });
					superseded.push_back(false);
					at += RecordHeaderBytes + record.bytes;
					continue;
				}
				// Damaged here: look for the next marker after it.
				++result.damaged;
				std::uint64_t next = fileSize;
				std::uint64_t from = at + 1;
				window.resize(1 << 20);
				while (from + 4 <= fileSize && next == fileSize) {
					const auto take = static_cast<std::uint32_t>((std::min<std::uint64_t>)(window.size(), fileSize - from));
					if (!ReadAt(file, from, window.data(), take)) break;
					for (std::uint32_t i = 0; i + 4 <= take; ++i) {
						std::uint32_t word = 0;
						std::memcpy(&word, window.data() + i, 4);
						if (word == RecordMagic) {
							next = from + i;
							break;
						}
					}
					if (take < 4) break;
					from += take - 3;
				}
				at = next;
			}
			if (at < fileSize && result.damaged == 0) ++result.damaged;
			for (std::size_t i = 0; i < records.size(); ++i) {
				if (!superseded[i]) ++result.kept;
			}
			// Written again only when something is to be cut out: damage, or records made again taking a tenth of it.
			if (result.damaged == 0 && result.replaced * 10 <= records.size()) {
				CloseHandle(file);
				result.bytesAfter = fileSize;
				return result;
			}
			std::filesystem::path temporary = path;
			temporary += ".new";
			const HANDLE out = CreateFileW(temporary.wstring().c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
			bool ok = out != INVALID_HANDLE_VALUE;
			DWORD written = 0;
			std::uint64_t outBytes = 8;
			ok = ok && WriteFile(out, header, 8, &written, nullptr) && written == 8;
			std::vector<std::uint8_t> buffer;
			for (std::size_t i = 0; ok && i < records.size(); ++i) {
				if (superseded[i]) continue;
				buffer.resize(records[i].length);
				ok = ReadAt(file, records[i].offset, buffer.data(), records[i].length) && WriteFile(out, buffer.data(), records[i].length, &written, nullptr) && written == records[i].length;
				outBytes += records[i].length;
			}
			if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
			CloseHandle(file);
			if (ok && MoveFileExW(temporary.wstring().c_str(), path.wstring().c_str(), MOVEFILE_REPLACE_EXISTING)) {
				result.rewritten = true;
				result.bytesAfter = outBytes;
			}
			else {
				DeleteFileW(temporary.wstring().c_str());
				result.bytesAfter = fileSize;
			}
			return result;
		}
	}

	UpscaleCacheRepair RepairUpscaleCache() {
		UpscaleCacheRepair all;
		const std::filesystem::path folder = Store(4).folder;
		if (folder.empty()) return all;
		// The one pack of before (pieces.kfp) held x4's pieces (pages are 128x128, made x4 then too): it becomes
		// pieces_x4.kfp, or goes when that is there already.
		std::error_code error;
		const std::filesystem::path old = folder / "pieces.kfp";
		if (std::filesystem::is_regular_file(old, error)) {
			const std::filesystem::path x4 = PackPath(Store(4));
			if (!std::filesystem::exists(x4, error)) std::filesystem::rename(old, x4, error);
			else std::filesystem::remove(old, error);
			all.renamedOld = true;
		}
		for (std::size_t i = 0; i < StoreCount; ++i) {
			const bool modded = i >= FactorCount;
			const std::uint32_t factor = 2u << (i % FactorCount);
			// The mods' packs only while mods use them (else they are not there, and are not made).
			if (modded && !moddedPieces) continue;
			const UpscaleCacheRepair one = RepairPack(Store(factor, modded));
			all.checked |= one.checked;
			all.startedAgain |= one.startedAgain;
			all.rewritten |= one.rewritten;
			all.kept += one.kept;
			all.damaged += one.damaged;
			all.replaced += one.replaced;
			all.bytesBefore += one.bytesBefore;
			all.bytesAfter += one.bytesAfter;
		}
		return all;
	}

	namespace {
		std::uint64_t VerifyPack(PieceStore& store, std::uint64_t doneBefore, std::uint64_t total,
			const std::function<void(std::uint64_t done, std::uint64_t total)>& progress) {
			std::vector<std::pair<std::uint64_t, PackEntry>> entries;
			{
				std::lock_guard lock(store.mutex);
				OpenPack(store);
				ScanOn(store);
				if (store.reader == INVALID_HANDLE_VALUE) return 0;
				entries.assign(store.index.begin(), store.index.end());
			}
			// In file order, so the disk is read straight through.
			std::ranges::sort(entries, {}, [](const auto& entry) { return entry.second.offset; });
			std::uint64_t damaged = 0;
			std::vector<std::uint8_t> packed;
			for (std::size_t i = 0; i < entries.size(); ++i) {
				const auto& [key, entry] = entries[i];
				packed.resize(entry.bytes);
				const bool ok = ReadAt(store.reader, entry.offset, packed.data(), entry.bytes) && Crc32(packed.data(), packed.size()) == entry.crc;
				if (!ok) {
					++damaged;
					std::lock_guard lock(store.mutex);
					// Unless it was made again meanwhile (a later record).
					if (const auto found = store.index.find(key); found != store.index.end() && found->second.offset == entry.offset) store.index.erase(found);
					store.recent.erase(key);
				}
				if (progress && (i % 256 == 0 || i + 1 == entries.size())) progress(doneBefore + i + 1, (std::max)(total, doneBefore + entries.size()));
			}
			return damaged;
		}
		std::size_t PackCount(PieceStore& store) {
			std::lock_guard lock(store.mutex);
			OpenPack(store);
			ScanOn(store);
			return store.index.size();
		}
	}

	std::uint64_t VerifyUpscaleCache(std::uint32_t factor, const std::function<void(std::uint64_t done, std::uint64_t total)>& progress) {
		PieceStore& game = Store(factor, false);
		const std::uint64_t gameCount = PackCount(game);
		const std::uint64_t moddedCount = moddedPieces ? PackCount(Store(factor, true)) : 0;
		std::uint64_t damaged = VerifyPack(game, 0, gameCount + moddedCount, progress);
		if (moddedPieces) damaged += VerifyPack(Store(factor, true), gameCount, gameCount + moddedCount, progress);
		return damaged;
	}

	void SetUpscaleModdedPieces(bool on) { moddedPieces = on; }

	ModdedUpscaleReset ResetModdedUpscaleCache(const std::string& signature) {
		ModdedUpscaleReset result;
		const std::filesystem::path folder = Store(4).folder;
		if (folder.empty()) return result;
		std::error_code error;
		const std::filesystem::path signaturePath = folder / ModdedSignatureFile;
		std::string before;
		if (std::FILE* file = _wfopen(signaturePath.wstring().c_str(), L"rb")) {
			char buffer[4096];
			std::size_t read = 0;
			while ((read = std::fread(buffer, 1, sizeof(buffer), file)) > 0) before.append(buffer, read);
			std::fclose(file);
		}
		result.changed = before != signature;
		if (!result.changed) return result;
		// The mods changed (or there are none now): their packs go, whatever is in them, and are started again from nothing.
		for (const std::uint32_t factor : { 2u, 4u, 8u }) {
			PieceStore& store = Store(factor, true);
			std::lock_guard lock(store.mutex);
			if (store.opened) continue;
			const std::filesystem::path pack = PackPath(store);
			if (std::filesystem::is_regular_file(pack, error)) {
				result.bytesRemoved += std::filesystem::file_size(pack, error);
				if (std::filesystem::remove(pack, error)) ++result.packsRemoved;
			}
		}
		if (signature.empty()) std::filesystem::remove(signaturePath, error);
		else {
			std::filesystem::create_directories(folder, error);
			if (std::FILE* file = _wfopen(signaturePath.wstring().c_str(), L"wb")) {
				std::fwrite(signature.data(), 1, signature.size(), file);
				std::fclose(file);
			}
		}
		return result;
	}

	bool ModdedUpscaleSignaturePresent() {
		const std::filesystem::path folder = Store(4).folder;
		std::error_code error;
		return !folder.empty() && std::filesystem::file_size(folder / ModdedSignatureFile, error) > 0 && !error;
	}

	namespace {
		// Pictures upscaled: the first, then one line every LogEvery (debug).
		constexpr std::uint64_t LogEvery = 100;
		struct Job {
			std::uint64_t key = 0;
			std::vector<std::uint32_t> pixels;
			UpscaleSource source;
			std::uint32_t factor = 2;
		};
		// Never destroyed: the worker may still be running when the game ends.
		struct Worker {
			std::mutex mutex;
			std::condition_variable wake;
			std::deque<Job> jobs;
			std::unordered_set<std::uint64_t> asked;
			std::unordered_map<std::uint64_t, std::shared_ptr<const UpscaledPicture>> done;
			std::deque<std::uint64_t> order;
			std::size_t keptBytes = 0;
			bool started = false;
		};
		Worker& TheWorker() {
			static Worker* worker = new Worker;
			return *worker;
		}
		void WorkerLoop() {
			// Below the game's own thread, so it never takes time the game needs.
			SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
			Worker& worker = TheWorker();
			Counts counts;
			for (;;) {
				Job job;
				{
					std::unique_lock lock(worker.mutex);
					worker.wake.wait(lock, [&worker] { return !worker.jobs.empty(); });
					job = std::move(worker.jobs.front());
					worker.jobs.pop_front();
				}
				job.source.pixels = job.pixels.data();
				auto picture = std::make_shared<UpscaledPicture>();
				const ULONGLONG started = GetTickCount64();
				MakeUpscaled(job.key, job.source, job.factor, *picture, counts);
				counts.pictureMs += GetTickCount64() - started;
				if (++counts.pictures == 1 || counts.pictures % LogEvery == 0) {
					char line[320];
					std::snprintf(line, sizeof(line),
						"Texture upscaling: %llu pictures so far (%.1f ms each); their pieces: %llu read from the cache, %llu made (%.1f ms each), %llu plain; last %ux%u x%u.",
						static_cast<unsigned long long>(counts.pictures), static_cast<double>(counts.pictureMs) / static_cast<double>(counts.pictures),
						static_cast<unsigned long long>(counts.piecesRead), static_cast<unsigned long long>(counts.piecesMade),
						counts.piecesMade ? static_cast<double>(counts.madeMs) / static_cast<double>(counts.piecesMade) : 0.0,
						static_cast<unsigned long long>(counts.piecesPlain), job.source.width, job.source.height, job.factor);
					Logger::Debug(line);
				}
				const std::size_t bytes = picture->pixels.size() * 4;
				std::lock_guard lock(worker.mutex);
				worker.done[job.key] = std::move(picture);
				worker.order.push_back(job.key);
				worker.keptBytes += bytes;
				while (worker.keptBytes > MostKeptBytes && worker.order.size() > 1) {
					const std::uint64_t oldest = worker.order.front();
					worker.order.pop_front();
					const auto found = worker.done.find(oldest);
					if (found != worker.done.end()) {
						worker.keptBytes -= found->second->pixels.size() * 4;
						worker.done.erase(found);
					}
					worker.asked.erase(oldest);
				}
			}
		}
	}

	void RequestUpscale(std::uint64_t key, const UpscaleSource& source, std::uint32_t factor) {
		if (source.pixels == nullptr || source.width == 0 || source.height == 0) return;
		Worker& worker = TheWorker();
		{
			std::lock_guard lock(worker.mutex);
			if (!worker.asked.insert(key).second) return;
			Job job;
			job.key = key;
			job.pixels.assign(source.pixels, source.pixels + static_cast<std::size_t>(source.width) * source.height);
			job.source = source;
			job.source.pixels = nullptr;
			job.factor = factor;
			worker.jobs.push_back(std::move(job));
			if (!worker.started) {
				worker.started = true;
				std::thread(WorkerLoop).detach();
			}
		}
		worker.wake.notify_one();
	}

	std::shared_ptr<const UpscaledPicture> FindUpscaled(std::uint64_t key) {
		Worker& worker = TheWorker();
		std::lock_guard lock(worker.mutex);
		const auto found = worker.done.find(key);
		return found == worker.done.end() ? nullptr : found->second;
	}
}
