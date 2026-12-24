#include "FogShaping.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_map>

// Fog of war shaping, our own (docs/game/renderer.md). How it stays free of cracks:
// - Every point is reshaped by its world position alone (and the tile grid, the same for every draw), so a corner two
//   draws share lands in the same place in both.
// - Every fog triangle is cut into the same grid (segments pieces an edge), and an edge's points are always worked out
//   from the same one of its two ends, so two triangles that share an edge share its points too.
// - The shaping is zero where fog meets anything that is not fog: at floor height (the open ground's floor), and
//   toward seen solid rock (flush tops). The bank toward open ground only moves points near the top, whose neighbours
//   are fog too.
namespace KeeperForge2::Render {
	namespace {
		struct V3 {
			float x = 0.0f, y = 0.0f, z = 0.0f;
		};
		V3 operator+(V3 a, V3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
		V3 operator-(V3 a, V3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
		V3 operator*(V3 a, float s) { return { a.x * s, a.y * s, a.z * s }; }

		// A fog block: floor at height 1, top at height 2 (up is -z; the tile pieces' own heights, room-meshes.md).
		constexpr float FloorHeight = 1.0f;
		// The bank's radius toward seen open ground (tiles), the lumps' height and how many fit in a tile, about.
		constexpr float BankRadius = 0.3f;
		constexpr float LumpHeight = 0.07f;
		constexpr float LumpScale = 2.2f;
		// Shaping fades in over this far from seen solid rock; a lid fades out over its last LidFade of a tile.
		constexpr float SolidFade = 0.5f;
		constexpr float LidFade = 0.5f;
		constexpr float NearestDepth = 1.0e-4f;
		constexpr std::size_t MostVertices = 65535;

		float Smooth(float from, float to, float x) {
			const float t = std::clamp((x - from) / (to - from), 0.0f, 1.0f);
			return t * t * (3.0f - 2.0f * t);
		}
		// A fixed value from -1 to 1 for each whole point (no random numbers: the same every frame and every draw).
		float Hash(std::int32_t x, std::int32_t y) {
			std::uint32_t h = static_cast<std::uint32_t>(x) * 0x8DA6B343u ^ static_cast<std::uint32_t>(y) * 0xD8163841u;
			h ^= h >> 13;
			h *= 0x5BD1E995u;
			h ^= h >> 15;
			return static_cast<float>(h & 0xFFFFFFu) / static_cast<float>(0xFFFFFFu) * 2.0f - 1.0f;
		}
		float Noise(float x, float y) {
			const float fx = std::floor(x), fy = std::floor(y);
			const auto ix = static_cast<std::int32_t>(fx), iy = static_cast<std::int32_t>(fy);
			const float sx = x - fx, sy = y - fy;
			const float u = sx * sx * (3.0f - 2.0f * sx), v = sy * sy * (3.0f - 2.0f * sy);
			const float low = Hash(ix, iy) + (Hash(ix + 1, iy) - Hash(ix, iy)) * u;
			const float high = Hash(ix, iy + 1) + (Hash(ix + 1, iy + 1) - Hash(ix, iy + 1)) * u;
			return low + (high - low) * v;
		}
		float Lumps(float x, float y) {
			return 0.65f * Noise(x * LumpScale, y * LumpScale) + 0.35f * Noise(x * LumpScale * 2.3f + 17.0f, y * LumpScale * 2.3f - 5.0f);
		}

		// The nearest tile (of the 3 by 3 around a point) that passes a test: how far the point is from its square, and the
		// way from the square to the point (on or inside it: away from its middle, along the longer way).
		struct Nearest {
			bool found = false;
			float distance = (std::numeric_limits<float>::max)();
			float dx = 0.0f, dy = 0.0f;
		};
		template <typename Test>
		Nearest FindNearest(FogTileLookup tiles, float x, float y, Test test) {
			Nearest best;
			const auto tx = static_cast<std::int32_t>(std::floor(x));
			const auto ty = static_cast<std::int32_t>(std::floor(y));
			for (std::int32_t oy = -1; oy <= 1; ++oy) {
				for (std::int32_t ox = -1; ox <= 1; ++ox) {
					const std::uint8_t state = tiles(tx + ox, ty + oy);
					if (state == 0 || !test(state)) continue;
					const float left = static_cast<float>(tx + ox), top = static_cast<float>(ty + oy);
					const float ex = x - std::clamp(x, left, left + 1.0f);
					const float ey = y - std::clamp(y, top, top + 1.0f);
					const float d = std::sqrt(ex * ex + ey * ey);
					if (d >= best.distance) continue;
					best.found = true;
					best.distance = d;
					if (d > 1.0e-6f) {
						best.dx = ex / d;
						best.dy = ey / d;
					}
					else {
						const float mx = x - (left + 0.5f), my = y - (top + 0.5f);
						best.dx = std::fabs(mx) >= std::fabs(my) ? (mx >= 0.0f ? 1.0f : -1.0f) : 0.0f;
						best.dy = std::fabs(mx) >= std::fabs(my) ? 0.0f : (my >= 0.0f ? 1.0f : -1.0f);
					}
				}
			}
			return best;
		}

		// A fog block's point reshaped (world), and how much lighter or darker it is drawn.
		V3 ShapeBlock(V3 p, FogTileLookup tiles, float& shade) {
			shade = 1.0f;
			const float h = -p.z - FloorHeight;
			if (!(h > -0.25f && h < 1.6f)) return p;
			const Nearest solid = FindNearest(tiles, p.x, p.y, [](std::uint8_t s) { return (s & 4) != 0 && (s & 1) == 0; });
			const float fade = solid.found ? Smooth(0.0f, SolidFade, solid.distance) : 1.0f;
			if (!(fade > 0.0f)) return p;
			float height = (std::min)(h, 1.0f);
			const float above = h - height;
			const Nearest open = FindNearest(tiles, p.x, p.y, [](std::uint8_t s) { return (s & 2) != 0 && (s & 1) == 0; });
			const float r = BankRadius * fade;
			if (open.found && r > 0.01f && open.distance < r && height > 1.0f - r) {
				// The block's edge rounded: the corner's square of side r becomes a quarter circle of radius r.
				const float vx = open.distance - r;
				const float vy = height - (1.0f - r);
				const float length = std::sqrt(vx * vx + vy * vy);
				if (length > 1.0e-6f) {
					const float along = r + vx / length * r;
					const float up = vy / length;
					p.x += open.dx * (along - open.distance);
					p.y += open.dy * (along - open.distance);
					height = (1.0f - r) + up * r;
					shade *= 1.0f - 0.2f * (1.0f - up);
					height += above * up;
				}
				else height += above;
			}
			else height += above;
			// Low lumps on the top, less down a bank, none toward seen rock.
			const float lump = LumpHeight * fade * Smooth(0.75f, 1.0f, height);
			if (lump > 0.0f) {
				const float n = Lumps(p.x, p.y);
				height += lump * (0.5f + 0.5f * n);
				shade *= 1.0f + 0.12f * n * (lump / LumpHeight);
			}
			p.z = -(FloorHeight + height);
			return p;
		}

		// The block points already reshaped in this draw: neighbouring triangles share most of theirs. Found by the exact
		// position, and a point's shape follows from its position alone, so nothing looks different. A slot another point
		// needs is simply taken over.
		struct ShapedPoint {
			V3 from;
			V3 to;
			float shade = 1.0f;
			std::uint32_t draw = 0;
		};
		constexpr std::size_t ShapedPointSlots = 8192;
		std::vector<ShapedPoint> shapedPoints;
		std::uint32_t shapedDraw = 0;
		V3 ShapeBlockOnce(V3 p, FogTileLookup tiles, float& shade) {
			std::uint32_t bits[3];
			std::memcpy(bits, &p, sizeof(bits));
			std::uint32_t h = bits[0] * 0x9E3779B1u ^ bits[1] * 0x85EBCA77u ^ bits[2] * 0xC2B2AE3Du;
			h ^= h >> 15;
			ShapedPoint& slot = shapedPoints[h % ShapedPointSlots];
			if (slot.draw != shapedDraw || std::memcmp(&slot.from, &p, sizeof(p)) != 0) {
				slot.from = p;
				slot.to = ShapeBlock(p, tiles, slot.shade);
				slot.draw = shapedDraw;
			}
			shade = slot.shade;
			return slot.to;
		}

		bool Before(V3 a, V3 b) {
			if (a.x != b.x) return a.x < b.x;
			if (a.y != b.y) return a.y < b.y;
			return a.z < b.z;
		}
		// Point k of n along an edge, always from the same end, so both triangles of an edge get it bit for bit.
		V3 EdgePoint(V3 from, V3 to, std::uint32_t k, std::uint32_t n) {
			if (Before(to, from)) {
				std::swap(from, to);
				k = n - k;
			}
			const float t = static_cast<float>(k) / static_cast<float>(n);
			return from * (1.0f - t) + to * t;
		}
		std::uint64_t PlaceKey(V3 p) {
			const auto q = [](float v) { return static_cast<std::uint64_t>(static_cast<std::int64_t>(std::lround(v * 512.0f)) & 0x1FFFFF); };
			return q(p.x) | q(p.y) << 21 | q(p.z) << 42;
		}
		struct ColorSum {
			float channel[4] = {};
			float count = 0.0f;
		};
		std::vector<V3> world;
		std::vector<std::uint8_t> valid;
		std::vector<std::uint32_t> lidColor;
		std::unordered_map<std::uint64_t, ColorSum> colorSums;
	}

	bool ShapeFog(const Vertex* vertices, std::uint32_t vertexCount, const std::uint8_t* kinds, const std::uint16_t* triangles, std::uint32_t indexCount,
		const SmoothingProjection& projection, const FogCamera& camera, FogTileLookup tiles, FogBlend blend, std::uint32_t segments, float pullNearer,
		std::vector<Vertex>& outVertices, std::vector<std::uint16_t>& outIndices, FogStats& stats) {
		if (vertices == nullptr || kinds == nullptr || triangles == nullptr || tiles == nullptr || !(projection.focal > 1.0f)) return false;
		const std::uint32_t n = std::clamp<std::uint32_t>(segments, 1, 6);
		const float focal = projection.focal, centerX = projection.centerX, centerY = projection.centerY;
		const float* m = camera.rotation;
		const V3 eye{ camera.position[0], camera.position[1], camera.position[2] };

		// Each vertex back in the world: camera space from the screen (z = 1 / rhw), then world = rotation * view + eye.
		world.assign(vertexCount, {});
		valid.assign(vertexCount, 0);
		for (std::uint32_t i = 0; i < vertexCount; ++i) {
			const Vertex& v = vertices[i];
			if (kinds[i] == 0 || !(v.rhw > 0.0f) || !std::isfinite(v.rhw) || !std::isfinite(v.x) || !std::isfinite(v.y)) continue;
			const float w = 1.0f / v.rhw;
			const V3 view{ (v.x - centerX) * w / focal, (v.y - centerY) * w / focal, w };
			world[i] = { m[0] * view.x + m[1] * view.y + m[2] * view.z + eye.x, m[3] * view.x + m[4] * view.y + m[5] * view.z + eye.y,
				m[6] * view.x + m[7] * view.y + m[8] * view.z + eye.z };
			valid[i] = 1;
		}
		// Depth as the draw's projection gives it: z = a + b * rhw, fitted from the two vertices farthest apart in rhw.
		float fitA = 0.0f, fitB = 0.0f;
		bool fitted = false;
		{
			std::uint32_t nearest = vertexCount, farthest = vertexCount;
			for (std::uint32_t i = 0; i < vertexCount; ++i) {
				if (!(vertices[i].rhw > 0.0f) || !std::isfinite(vertices[i].rhw) || !std::isfinite(vertices[i].z)) continue;
				if (nearest == vertexCount || vertices[i].rhw > vertices[nearest].rhw) nearest = i;
				if (farthest == vertexCount || vertices[i].rhw < vertices[farthest].rhw) farthest = i;
			}
			if (nearest != vertexCount) {
				const float spread = vertices[nearest].rhw - vertices[farthest].rhw;
				if (spread > 1.0e-6f * vertices[nearest].rhw) {
					fitB = (vertices[nearest].z - vertices[farthest].z) / spread;
					fitA = vertices[nearest].z - fitB * vertices[nearest].rhw;
					fitted = std::isfinite(fitA) && std::isfinite(fitB);
				}
			}
		}
		// A lid's color evened out: every lid vertex at one place gets the average of them all (neighbouring tiles' lids
		// meet there with their own colors).
		lidColor.assign(vertexCount, 0);
		colorSums.clear();
		for (std::uint32_t i = 0; i < vertexCount; ++i) {
			if (!valid[i] || kinds[i] != 2) continue;
			ColorSum& sum = colorSums[PlaceKey(world[i])];
			for (int c = 0; c < 4; ++c) sum.channel[c] += static_cast<float>((vertices[i].diffuse >> (c * 8)) & 0xFF);
			sum.count += 1.0f;
		}
		for (std::uint32_t i = 0; i < vertexCount; ++i) {
			lidColor[i] = vertices[i].diffuse;
			if (!valid[i] || kinds[i] != 2) continue;
			const ColorSum& sum = colorSums[PlaceKey(world[i])];
			std::uint32_t color = 0;
			for (int c = 0; c < 4; ++c) color |= static_cast<std::uint32_t>(std::clamp(sum.channel[c] / sum.count + 0.5f, 0.0f, 255.0f)) << (c * 8);
			lidColor[i] = color;
		}

		const std::size_t startVertices = outVertices.size();
		const std::size_t startIndices = outIndices.size();
		const std::size_t perTriangle = static_cast<std::size_t>(n + 1) * (n + 2) / 2;
		const std::uint32_t triangleCount = indexCount / 3;
		if (shapedPoints.empty()) shapedPoints.resize(ShapedPointSlots);
		// 0 marks a slot never used.
		if (++shapedDraw == 0) {
			shapedPoints.assign(ShapedPointSlots, {});
			shapedDraw = 1;
		}
		for (std::uint32_t t = 0; t < triangleCount; ++t) {
			const std::uint16_t* index = triangles + t * 3;
			if (index[0] >= vertexCount || index[1] >= vertexCount || index[2] >= vertexCount) continue;
			const Vertex* corner[3] = { &vertices[index[0]], &vertices[index[1]], &vertices[index[2]] };
			const std::uint32_t base = static_cast<std::uint32_t>(outVertices.size());
			if (outVertices.size() + perTriangle > MostVertices) {
				outVertices.resize(startVertices);
				outIndices.resize(startIndices);
				return false;
			}
			if (!valid[index[0]] || !valid[index[1]] || !valid[index[2]]) {
				for (const Vertex* v : corner) outVertices.push_back(*v);
				for (std::uint32_t i = 0; i < 3; ++i) outIndices.push_back(static_cast<std::uint16_t>(base + i));
				continue;
			}
			const bool lid = kinds[index[0]] == 2;
			const V3 a = world[index[0]], b = world[index[1]], c = world[index[2]];
			if (!lid) {
				++stats.blocks;
				const V3 middle = (a + b + c) * (1.0f / 3.0f);
				const auto fogNear = [&](float px, float py) {
					for (int k = 0; k < 4; ++k) {
						const float x = px + ((k & 1) ? 0.05f : -0.05f);
						const float y = py + ((k & 2) ? 0.05f : -0.05f);
						if ((tiles(static_cast<std::int32_t>(std::floor(x)), static_cast<std::int32_t>(std::floor(y))) & 1) != 0) return true;
					}
					return false;
				};
				if (fogNear(middle.x, middle.y)) ++stats.onFog;
				if (fogNear(middle.y, middle.x)) ++stats.onFogSwapped;
				if (fogNear(middle.x + 0.5f, middle.y + 0.5f)) ++stats.onFogShifted;
				for (const V3& corner3 : { a, b, c }) {
					stats.lowest = (std::min)(stats.lowest, -corner3.z);
					stats.highest = (std::max)(stats.highest, -corner3.z);
				}
			}
			const std::uint32_t colors[3] = { lid ? lidColor[index[0]] : corner[0]->diffuse, lid ? lidColor[index[1]] : corner[1]->diffuse,
				lid ? lidColor[index[2]] : corner[2]->diffuse };
			const float step = 1.0f / static_cast<float>(n);
			for (std::uint32_t j = 0; j <= n; ++j) {
				for (std::uint32_t i = 0; i + j <= n; ++i) {
					const float w1 = static_cast<float>(i) * step;
					const float w2 = static_cast<float>(j) * step;
					const float w0 = 1.0f - w1 - w2;
					V3 p;
					if (j == 0) p = EdgePoint(a, b, i, n);
					else if (i == 0) p = EdgePoint(a, c, j, n);
					else if (i + j == n) p = EdgePoint(b, c, j, n);
					else p = a * w0 + b * w1 + c * w2;
					float shade = 1.0f;
					float fade = 1.0f;
					if (lid) {
						const Nearest edge = FindNearest(tiles, p.x, p.y, [](std::uint8_t s) { return (s & 8) == 0; });
						fade = edge.found ? Smooth(0.0f, LidFade, edge.distance) : 1.0f;
					}
					else p = ShapeBlockOnce(p, tiles, shade);
					// Back to the camera's space (view = rotation transposed * (world - eye)) and onto the screen.
					const V3 d = p - eye;
					const float keep = 1.0f - std::clamp(pullNearer, 0.0f, 0.01f);
					const V3 view = V3{ m[0] * d.x + m[3] * d.y + m[6] * d.z, m[1] * d.x + m[4] * d.y + m[7] * d.z, m[2] * d.x + m[5] * d.y + m[8] * d.z } * keep;
					Vertex out{};
					if (view.z > NearestDepth) {
						out.x = centerX + focal * view.x / view.z;
						out.y = centerY + focal * view.y / view.z;
						out.rhw = 1.0f / view.z;
					}
					else {
						out.x = w0 * corner[0]->x + w1 * corner[1]->x + w2 * corner[2]->x;
						out.y = w0 * corner[0]->y + w1 * corner[1]->y + w2 * corner[2]->y;
						out.rhw = w0 * corner[0]->rhw + w1 * corner[1]->rhw + w2 * corner[2]->rhw;
					}
					out.z = fitted ? std::clamp(fitA + fitB * out.rhw, 0.0f, 1.0f)
						: std::clamp(w0 * corner[0]->z + w1 * corner[1]->z + w2 * corner[2]->z, 0.0f, 1.0f);
					float channel[4];
					for (int k = 0; k < 4; ++k) {
						channel[k] = w0 * static_cast<float>((colors[0] >> (k * 8)) & 0xFF) + w1 * static_cast<float>((colors[1] >> (k * 8)) & 0xFF)
							+ w2 * static_cast<float>((colors[2] >> (k * 8)) & 0xFF);
					}
					// Bytes 0 to 2 are blue, green, red; byte 3 alpha.
					if (!lid) {
						for (int k = 0; k < 3; ++k) channel[k] *= shade;
					}
					else if (blend == FogBlend::Alpha) channel[3] *= fade;
					else if (blend == FogBlend::Add) {
						for (int k = 0; k < 4; ++k) channel[k] *= fade;
					}
					else {
						for (int k = 0; k < 3; ++k) channel[k] = 255.0f + (channel[k] - 255.0f) * fade;
					}
					std::uint32_t diffuse = 0;
					for (int k = 0; k < 4; ++k) diffuse |= static_cast<std::uint32_t>(std::clamp(channel[k] + 0.5f, 0.0f, 255.0f)) << (k * 8);
					out.diffuse = diffuse;
					for (int set = 0; set < 3; ++set) {
						for (int axis = 0; axis < 2; ++axis) {
							out.uv[set][axis] = w0 * corner[0]->uv[set][axis] + w1 * corner[1]->uv[set][axis] + w2 * corner[2]->uv[set][axis];
						}
					}
					outVertices.push_back(out);
				}
			}
			// The grid's triangles, turning the same way as the one they come from (as ModelSmoothing's grid).
			const auto at = [&](std::uint32_t i, std::uint32_t j) { return static_cast<std::uint16_t>(base + j * (n + 1) - j * (j - 1) / 2 + i); };
			for (std::uint32_t j = 0; j < n; ++j) {
				for (std::uint32_t i = 0; i + j < n; ++i) {
					outIndices.push_back(at(i, j));
					outIndices.push_back(at(i + 1, j));
					outIndices.push_back(at(i, j + 1));
					if (i + j + 1 < n) {
						outIndices.push_back(at(i + 1, j));
						outIndices.push_back(at(i + 1, j + 1));
						outIndices.push_back(at(i, j + 1));
					}
				}
			}
		}
		return true;
	}
}
