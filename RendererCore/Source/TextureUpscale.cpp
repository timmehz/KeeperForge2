#include "TextureUpscale.h"
#include "Backend.h"
#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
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
		// The light sharpening after it (0: none), kept within its 3 by 3 neighbourhood.
		constexpr float Sharpen = 0.5f;
		// Sides: smaller than this gain nothing; larger are left as they are; nothing is made past MostSide.
		constexpr std::uint32_t LeastSide = 8;
		constexpr std::uint32_t LargestSide = 512;
		constexpr std::uint32_t MostSide = 1024;
		constexpr std::size_t MostKeptBytes = 256u * 1024u * 1024u;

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
		if (factor < 2 || (std::min)(width, height) < LeastSide || (std::max)(width, height) > LargestSide) return 1;
		std::uint32_t f = factor >= 4 ? 4 : 2;
		while (f > 1 && (std::max)(width, height) * f > MostSide) f /= 2;
		return f;
	}

	std::uint64_t UpscaleKey(const UpscaleSource& source, std::uint32_t factor) {
		std::uint64_t h = 0xCBF29CE484222325ull;
		const auto mix = [&h](std::uint32_t value) {
			for (int b = 0; b < 4; ++b) {
				h ^= (value >> (b * 8)) & 0xFF;
				h *= 0x100000001B3ull;
			}
		};
		mix(source.width);
		mix(source.height);
		mix(factor | (source.wrapU ? 0x100u : 0u) | (source.wrapV ? 0x200u : 0u));
		const std::size_t count = static_cast<std::size_t>(source.width) * source.height;
		for (std::size_t i = 0; i < count; ++i) mix(source.pixels[i]);
		return h;
	}

	void UpscalePicture(const UpscaleSource& source, std::uint32_t factor, UpscaledPicture& out) {
		const auto w = static_cast<std::int32_t>(source.width), h = static_cast<std::int32_t>(source.height);
		const auto f = static_cast<std::int32_t>((std::max)(factor, 1u));
		out.width = source.width * f;
		out.height = source.height * f;
		out.pixels.assign(static_cast<std::size_t>(out.width) * out.height, 0);
		if (w <= 0 || h <= 0 || source.pixels == nullptr) return;

		// The source as numbers, and whether its alpha is only fully on or off.
		std::vector<Texel> texel(static_cast<std::size_t>(w) * h);
		bool binaryAlpha = true;
		for (std::size_t i = 0; i < texel.size(); ++i) {
			const std::uint32_t p = source.pixels[i];
			texel[i] = { { static_cast<float>(p & 0xFF), static_cast<float>((p >> 8) & 0xFF), static_cast<float>((p >> 16) & 0xFF) },
				static_cast<float>(p >> 24) / 255.0f };
			const std::uint32_t a = p >> 24;
			binaryAlpha = binaryAlpha && (a == 0 || a == 255);
		}
		const auto at = [&](std::int32_t x, std::int32_t y) -> const Texel& {
			return texel[static_cast<std::size_t>(Wrap(y, h, source.wrapV)) * w + Wrap(x, w, source.wrapU)];
		};
		// Brightness (see-through texels count as dark, so a cut-out's outline is an edge too), its slopes, and the
		// structure around each texel (slopes multiplied out, smoothed 1-2-1): which way an edge runs and how clearly.
		std::vector<float> light(texel.size());
		for (std::size_t i = 0; i < texel.size(); ++i) light[i] = (0.299f * texel[i].c[2] + 0.587f * texel[i].c[1] + 0.114f * texel[i].c[0]) * texel[i].a;
		const auto lightAt = [&](std::int32_t x, std::int32_t y) { return light[static_cast<std::size_t>(Wrap(y, h, source.wrapV)) * w + Wrap(x, w, source.wrapU)]; };
		std::vector<float> jxx(texel.size()), jxy(texel.size()), jyy(texel.size());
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
		struct Steer {
			float alongX, alongY;
			float sigmaAlong, sigmaAcross;
		};
		std::vector<Steer> steer(texel.size());
		for (std::int32_t y = 0; y < h; ++y) {
			for (std::int32_t x = 0; x < w; ++x) {
				float sxx = 0.0f, sxy = 0.0f, syy = 0.0f;
				for (std::int32_t oy = -1; oy <= 1; ++oy) {
					for (std::int32_t ox = -1; ox <= 1; ++ox) {
						const float k = static_cast<float>((ox == 0 ? 2 : 1) * (oy == 0 ? 2 : 1));
						const std::size_t j = static_cast<std::size_t>(Wrap(y + oy, h, source.wrapV)) * w + Wrap(x + ox, w, source.wrapU);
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
				// How clearly one way (0 flat or a corner, 1 a clean edge); faint slopes (below a few levels) count as flat.
				float coherence = larger + smaller > 1.0e-3f ? (larger - smaller) / (larger + smaller) : 0.0f;
				coherence *= coherence;
				coherence *= std::clamp(trace / 64.0f, 0.0f, 1.0f);
				Steer& s = steer[static_cast<std::size_t>(y) * w + x];
				s.alongX = -gy;
				s.alongY = gx;
				s.sigmaAlong = BaseSigma * (1.0f + AlongStretch * coherence);
				s.sigmaAcross = BaseSigma * (1.0f - AcrossNarrow * coherence);
			}
		}

		// Each new texel: the 4 by 4 texels around its place, weighted by the steered kernel (and by alpha for color),
		// kept between the darkest and lightest of the 2 by 2 nearest.
		const auto ow = static_cast<std::int32_t>(out.width), oh = static_cast<std::int32_t>(out.height);
		std::vector<Texel> made(static_cast<std::size_t>(ow) * oh);
		const float inverse = 1.0f / static_cast<float>(f);
		for (std::int32_t oy = 0; oy < oh; ++oy) {
			const float py = (static_cast<float>(oy) + 0.5f) * inverse - 0.5f;
			const auto iy = static_cast<std::int32_t>(std::floor(py));
			for (std::int32_t ox = 0; ox < ow; ++ox) {
				const float px = (static_cast<float>(ox) + 0.5f) * inverse - 0.5f;
				const auto ix = static_cast<std::int32_t>(std::floor(px));
				const Steer& s = steer[static_cast<std::size_t>(Wrap(static_cast<std::int32_t>(std::lround(py)), h, source.wrapV)) * w
					+ Wrap(static_cast<std::int32_t>(std::lround(px)), w, source.wrapU)];
				const float invAlong = 1.0f / (s.sigmaAlong * s.sigmaAlong), invAcross = 1.0f / (s.sigmaAcross * s.sigmaAcross);
				float sum[3] = {}, sumAlpha = 0.0f, sumWeight = 0.0f, plain[3] = {};
				float low[3] = { 255.0f, 255.0f, 255.0f }, high[3] = { 0.0f, 0.0f, 0.0f };
				bool anyOpaque = false;
				for (std::int32_t j = -1; j <= 2; ++j) {
					for (std::int32_t i = -1; i <= 2; ++i) {
						const Texel& t = at(ix + i, iy + j);
						const float dx = static_cast<float>(ix + i) - px, dy = static_cast<float>(iy + j) - py;
						const float along = dx * s.alongX + dy * s.alongY;
						const float across = dx * s.alongY - dy * s.alongX;
						const float r2 = along * along * invAlong + across * across * invAcross;
						if (r2 < 4.0f) {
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
						if (i >= 0 && i <= 1 && j >= 0 && j <= 1 && t.a > 0.0f) {
							anyOpaque = true;
							for (int c = 0; c < 3; ++c) {
								low[c] = (std::min)(low[c], t.c[c]);
								high[c] = (std::max)(high[c], t.c[c]);
							}
						}
					}
				}
				Texel result;
				if (!(sumWeight > 0.0f)) result = at(static_cast<std::int32_t>(std::lround(px)), static_cast<std::int32_t>(std::lround(py)));
				else {
					for (int c = 0; c < 3; ++c) result.c[c] = sumAlpha > 0.0f ? sum[c] / sumAlpha : plain[c] / sumWeight;
					result.a = sumAlpha / sumWeight;
					if (anyOpaque) {
						for (int c = 0; c < 3; ++c) result.c[c] = std::clamp(result.c[c], low[c], high[c]);
					}
				}
				if (binaryAlpha) result.a = result.a >= 0.5f ? 1.0f : 0.0f;
				made[static_cast<std::size_t>(oy) * ow + ox] = result;
			}
		}

		// A light sharpening: away from the 3 by 3 average, kept between that neighbourhood's darkest and lightest.
		for (std::int32_t oy = 0; oy < oh; ++oy) {
			for (std::int32_t ox = 0; ox < ow; ++ox) {
				const Texel& t = made[static_cast<std::size_t>(oy) * ow + ox];
				float value[3] = { t.c[0], t.c[1], t.c[2] };
				if (Sharpen > 0.0f && t.a > 0.0f) {
					float average[3] = {}, low[3] = { 255.0f, 255.0f, 255.0f }, high[3] = {};
					for (std::int32_t j = -1; j <= 1; ++j) {
						for (std::int32_t i = -1; i <= 1; ++i) {
							const Texel& n = made[static_cast<std::size_t>(Wrap(oy + j, oh, source.wrapV)) * ow + Wrap(ox + i, ow, source.wrapU)];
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
				UpscalePicture(job.source, job.factor, *picture);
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
