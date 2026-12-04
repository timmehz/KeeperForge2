#include "MeshFile.h"
#include "StringUtils.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace fs = std::filesystem;

namespace KeeperForge2 {
	namespace {
		// Larger than any stock file (the largest unpack to a few MB), so a damaged size is not believed.
		constexpr std::size_t MostFileBytes = 64u * 1024u * 1024u;

		// Reads little endian values; running past the end throws, which Parse turns into an error.
		class Reader {
			public:
				Reader(const std::uint8_t* data_, std::size_t size_) : data(data_), size(size_) {}
				std::size_t at = 0;
				std::size_t Left() const { return size - at; }
				const std::uint8_t* Take(std::size_t count) {
					if (count > Left()) throw std::runtime_error("the file ends too early");
					const auto* from = data + at;
					at += count;
					return from;
				}
				template<typename T> T Get() {
					T value{};
					std::memcpy(&value, Take(sizeof(T)), sizeof(T));
					return value;
				}
				std::string Text() {
					std::string text;
					for (;;) {
						const auto c = Get<char>();
						if (c == 0) return text;
						text += c;
					}
				}
				// A chunk: its tag, its size (these 8 bytes included), and a reader of its contents.
				Reader Chunk(const char* tag) {
					const auto* start = Take(4);
					if (std::memcmp(start, tag, 4) != 0) throw std::runtime_error(std::string("no ") + tag + " where one should be");
					const auto chunkSize = Get<std::uint32_t>();
					if (chunkSize < 8) throw std::runtime_error(std::string("a wrong size in ") + tag);
					const auto contents = chunkSize - 8u;
					return Reader(Take(contents), contents);
				}
				bool Next(const char* tag) const { return Left() >= 8 && std::memcmp(data + at, tag, 4) == 0; }
				const std::uint8_t* Data() const { return data; }
				std::size_t Size() const { return size; }
			private:
				const std::uint8_t* data;
				std::size_t size;
		};

		class Writer {
			public:
				std::vector<std::uint8_t> bytes;
				void Put(const void* from, std::size_t count) {
					const auto* start = static_cast<const std::uint8_t*>(from);
					bytes.insert(bytes.end(), start, start + count);
				}
				template<typename T> void Add(T value) { Put(&value, sizeof(T)); }
				void Text(const std::string& text) { Put(text.c_str(), text.size() + 1); }
				void Chunk(const char* tag, const std::vector<std::uint8_t>& contents) {
					Put(tag, 4);
					Add(static_cast<std::uint32_t>(contents.size() + 8));
					Put(contents.data(), contents.size());
				}
		};

		// The archive's packing: a 2 byte start (5 when its first bit is set), the size in 3 bytes (high first), then commands.
		std::vector<std::uint8_t> Unpack(const std::vector<std::uint8_t>& packed) {
			Reader in(packed.data(), packed.size());
			std::vector<std::uint8_t> out;
			const auto first = in.Get<std::uint8_t>();
			in.Take((first & 1) != 0 ? 4 : 1);
			std::size_t size = 0;
			for (int i = 0; i < 3; ++i) size = size << 8 | in.Get<std::uint8_t>();
			out.reserve(size);
			const auto copy = [&](std::size_t count) {
				const auto* from = in.Take(count);
				out.insert(out.end(), from, from + count);
			};
			const auto repeat = [&](std::size_t distance, std::size_t count) {
				if (distance > out.size()) throw std::runtime_error("a wrong distance");
				for (std::size_t i = 0; i < count; ++i) out.push_back(out[out.size() - distance]);
			};
			while (out.size() < size) {
				const std::size_t c = in.Get<std::uint8_t>();
				if (c < 0x80) {
					const std::size_t c1 = in.Get<std::uint8_t>();
					copy(c & 3);
					repeat(((c & 0x60) << 3) + c1 + 1, ((c >> 2) & 7) + 3);
				}
				else if (c < 0xC0) {
					const std::size_t c1 = in.Get<std::uint8_t>();
					const std::size_t c2 = in.Get<std::uint8_t>();
					copy(c1 >> 6);
					repeat(((c1 & 0x3F) << 8) + c2 + 1, (c & 0x3F) + 4);
				}
				else if (c < 0xE0) {
					const std::size_t c1 = in.Get<std::uint8_t>();
					const std::size_t c2 = in.Get<std::uint8_t>();
					const std::size_t c3 = in.Get<std::uint8_t>();
					copy(c & 3);
					repeat(((c & 0x10) << 12) + (c1 << 8) + c2 + 1, ((c & 0x0C) << 6) + c3 + 5);
				}
				else if (c < 0xFC) copy(((c & 0x1F) << 2) + 4);
				else {
					copy(c & 3);
					break;
				}
			}
			if (out.size() != size) throw std::runtime_error("it did not unpack to its size");
			return out;
		}

		constexpr float PackedHalf = 511.0f;
		constexpr std::int32_t PackedMiddle = 512;
		constexpr std::size_t FramesPerTable = 128;
		// Sprite corners: 18 bytes in both kinds.
		constexpr std::size_t CornerBytes = 18;
		constexpr std::size_t MostCorners = 256;
		// A level's triangle count is kept in one byte.
		constexpr std::size_t MostTriangles = 255;

		std::array<float, 3> Minus(const std::array<float, 3>& a, const std::array<float, 3>& b) { return { a[0] - b[0], a[1] - b[1], a[2] - b[2] }; }
		float Length(const std::array<float, 3>& v) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }
	}

	bool MeshArchive::Open(const fs::path& path, std::string& error) {
		file = path;
		names.clear();
		entries.clear();
		std::ifstream in(path, std::ios::binary);
		if (!in) {
			error = "it cannot be opened";
			return false;
		}
		std::array<std::uint8_t, 0x58> head{};
		in.read(reinterpret_cast<char*>(head.data()), head.size());
		if (!in || std::memcmp(head.data(), "DWFB", 4) != 0) {
			error = "it is not a mesh archive";
			return false;
		}
		std::array<std::uint32_t, 3> table{};
		std::memcpy(table.data(), head.data() + 0x48, sizeof(table));
		const auto [count, namesAt, namesSize] = table;
		if (count > 100000 || namesSize > MostFileBytes) {
			error = "its sizes are wrong";
			return false;
		}
		constexpr std::size_t EntryWords = 10;
		std::vector<std::uint32_t> raw(count * EntryWords);
		in.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(raw.size() * sizeof(std::uint32_t)));
		std::vector<char> text(namesSize);
		in.seekg(namesAt);
		in.read(text.data(), static_cast<std::streamsize>(text.size()));
		if (!in) {
			error = "it ends too early";
			return false;
		}
		for (std::size_t i = 0; i < count; ++i) {
			const auto* entry = raw.data() + i * EntryWords;
			if (entry[1] < namesAt || entry[1] - namesAt >= namesSize) continue;
			const auto start = entry[1] - namesAt;
			const auto length = strnlen(text.data() + start, (std::min<std::size_t>)(entry[2], namesSize - start));
			std::string name(text.data() + start, length);
			entries[StringUtils::ToLower(name)] = { entry[3], entry[4], entry[5], entry[6] };
			names.push_back(std::move(name));
		}
		return true;
	}

	std::vector<std::uint8_t> MeshArchive::Read(const std::string& name) const {
		const auto found = entries.find(StringUtils::ToLower(name));
		if (found == entries.end()) return {};
		const auto& entry = found->second;
		if (entry.packedSize > MostFileBytes || entry.size > MostFileBytes) return {};
		std::ifstream in(file, std::ios::binary);
		std::vector<std::uint8_t> bytes(entry.packedSize);
		in.seekg(entry.offset);
		in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
		if (!in) return {};
		constexpr std::uint32_t Packed = 4;
		if (entry.kind != Packed) return bytes;
		try {
			return Unpack(bytes);
		}
		catch (const std::exception&) {
			return {};
		}
	}

	std::optional<MeshFile> MeshFile::Parse(const std::vector<std::uint8_t>& bytes, std::string& error) {
		try {
			MeshFile mesh;
			Reader file(bytes.data(), bytes.size());
			if (std::memcmp(file.Take(4), "KMSH", 4) != 0) throw std::runtime_error("it is not a mesh");
			file.Get<std::uint32_t>();
			mesh.version = file.Get<std::uint32_t>();
			auto head = file.Chunk("HEAD");
			const auto kind = head.Get<std::uint32_t>();
			mesh.headSecond = head.Get<std::uint32_t>();
			if (kind != 1 && kind != 2) throw std::runtime_error("it is not a still or animated mesh");
			mesh.animated = kind == 2;

			auto materials = file.Chunk("MATL");
			mesh.materialCount = materials.Get<std::uint32_t>();
			mesh.materials.assign(materials.Data() + materials.at, materials.Data() + materials.Size());
			for (std::uint32_t i = 0; i < mesh.materialCount; ++i) {
				auto material = materials.Chunk("MAT2");
				material.Text();
				const auto count = material.Get<std::uint32_t>();
				for (std::uint32_t t = 0; t < count; ++t) mesh.textures.push_back(material.Text());
			}

			auto body = file.Chunk(mesh.animated ? "ANIM" : "MESH");
			auto info = body.Chunk("HEAD");
			mesh.name = info.Text();
			const auto spriteCount = info.Get<std::uint32_t>();
			std::uint32_t keyCount = 0;
			if (mesh.animated) {
				mesh.frames = info.Get<std::uint32_t>();
				mesh.positionCount = info.Get<std::uint32_t>();
				keyCount = info.Get<std::uint32_t>();
				mesh.frameMode = info.Get<std::uint32_t>();
			}
			else mesh.positionCount = info.Get<std::uint32_t>();
			mesh.centre = info.Get<std::array<float, 3>>();
			mesh.radius = info.Get<float>();
			if (mesh.animated) mesh.cube = info.Get<float>();
			if (info.Get<std::uint32_t>() != Levels) throw std::runtime_error("it does not have 16 levels of detail");
			if (spriteCount == 0 || spriteCount > 100 || mesh.positionCount == 0 || mesh.positionCount > 65535 || (mesh.animated && (mesh.frames == 0 || mesh.frames > 65535))) {
				throw std::runtime_error("its counts are wrong");
			}

			if (body.Next("CTRL")) {
				const auto start = body.at;
				body.Chunk("CTRL");
				mesh.control.assign(body.Data() + start, body.Data() + body.at);
			}
			auto list = body.Chunk("SPRS");
			for (std::uint32_t i = 0; i < spriteCount; ++i) {
				auto spriteHead = list.Chunk("SPHD");
				Sprite sprite;
				sprite.triangleCounts = spriteHead.Get<std::array<std::uint32_t, Levels>>();
				sprite.cornerCount = spriteHead.Get<std::uint32_t>();
				sprite.detail = spriteHead.Get<float>();
				mesh.sprites.push_back(std::move(sprite));
			}
			for (auto& sprite : mesh.sprites) {
				const auto contents = list.Chunk("SPRS");
				sprite.body.assign(contents.Data(), contents.Data() + contents.Size());
			}
			if (!mesh.animated) {
				auto positions = body.Chunk("GEOM");
				mesh.stillPositions.resize(mesh.positionCount);
				for (auto& position : mesh.stillPositions) position = positions.Get<std::array<float, 3>>();
				return mesh;
			}
			const auto tables = mesh.frames / FramesPerTable + 1;
			auto keyTable = list.Chunk("ITAB");
			mesh.keyTable.resize(tables * mesh.positionCount);
			for (auto& first : mesh.keyTable) first = keyTable.Get<std::uint32_t>();
			auto keys = list.Chunk("GEOM");
			if (keyCount > keys.Size() / 5) throw std::runtime_error("its key count is wrong");
			mesh.keys.resize(keyCount);
			for (auto& key : mesh.keys) {
				key.packed = keys.Get<std::uint32_t>();
				key.frame = keys.Get<std::uint8_t>();
			}
			auto offsets = list.Chunk("VGEO");
			const auto offsetCount = mesh.positionCount * mesh.frames;
			const auto* from = offsets.Take(offsetCount);
			mesh.keyOffsets.assign(from, from + offsetCount);
			return mesh;
		}
		catch (const std::exception& problem) {
			error = problem.what();
			return std::nullopt;
		}
	}

	std::vector<std::uint8_t> MeshFile::Serialize() const {
		Writer head;
		head.Add<std::uint32_t>(animated ? 2u : 1u);
		head.Add(headSecond);
		Writer materialList;
		materialList.Add(materialCount);
		materialList.Put(materials.data(), materials.size());

		Writer info;
		info.Text(name);
		info.Add(static_cast<std::uint32_t>(sprites.size()));
		if (animated) info.Add(static_cast<std::uint32_t>(frames));
		info.Add(static_cast<std::uint32_t>(positionCount));
		if (animated) {
			info.Add(static_cast<std::uint32_t>(keys.size()));
			info.Add(frameMode);
		}
		info.Add(centre);
		info.Add(radius);
		if (animated) info.Add(cube);
		info.Add(static_cast<std::uint32_t>(Levels));

		Writer list;
		for (const auto& sprite : sprites) {
			Writer spriteHead;
			spriteHead.Add(sprite.triangleCounts);
			spriteHead.Add(sprite.cornerCount);
			spriteHead.Add(sprite.detail);
			list.Chunk("SPHD", spriteHead.bytes);
		}
		for (const auto& sprite : sprites) list.Chunk("SPRS", sprite.body);
		Writer positions;
		if (animated) {
			Writer table;
			table.Put(keyTable.data(), keyTable.size() * sizeof(std::uint32_t));
			list.Chunk("ITAB", table.bytes);
			for (const auto& key : keys) {
				positions.Add(key.packed);
				positions.Add(key.frame);
			}
			list.Chunk("GEOM", positions.bytes);
			list.Chunk("VGEO", keyOffsets);
		}
		else for (const auto& position : stillPositions) positions.Add(position);

		Writer body;
		body.Chunk("HEAD", info.bytes);
		body.Put(control.data(), control.size());
		body.Chunk("SPRS", list.bytes);
		if (!animated) body.Chunk("GEOM", positions.bytes);

		Writer file;
		file.Put("KMSH", 4);
		file.Add<std::uint32_t>(0);
		file.Add(version);
		file.Chunk("HEAD", head.bytes);
		file.Chunk("MATL", materialList.bytes);
		file.Chunk(animated ? "ANIM" : "MESH", body.bytes);
		const auto size = static_cast<std::uint32_t>(file.bytes.size());
		std::memcpy(file.bytes.data() + 4, &size, sizeof(size));
		return std::move(file.bytes);
	}

	std::array<float, 3> MeshFile::Unpack(std::uint32_t packed) const {
		const auto part = [this](std::uint32_t value) { return static_cast<float>(static_cast<std::int32_t>(value & 0x3FF) - PackedMiddle) * cube / PackedHalf; };
		return { part(packed >> 20), part(packed >> 10), part(packed) };
	}
	std::uint32_t MeshFile::Pack(const std::array<float, 3>& position) const {
		const auto part = [this](float value) {
			const auto steps = static_cast<std::int32_t>(std::lround(value * PackedHalf / cube)) + PackedMiddle;
			return static_cast<std::uint32_t>(std::clamp(steps, 1, 1023));
		};
		return part(position[0]) << 20 | part(position[1]) << 10 | part(position[2]);
	}

	// As the game blends them (0x57E5B0).
	std::array<float, 3> MeshFile::Position(std::size_t frame, std::size_t index) const {
		if (index >= positionCount || frame >= FrameCount()) return {};
		if (!animated) return stillPositions[index];
		const auto key = static_cast<std::size_t>(keyTable[frame / FramesPerTable * positionCount + index]) + keyOffsets[index * frames + frame];
		if (key >= keys.size()) return {};
		const auto a = Unpack(keys[key].packed);
		const auto within = static_cast<std::int32_t>(frame % FramesPerTable) - keys[key].frame;
		if (within <= 0 || key + 1 >= keys.size() || keys[key + 1].frame <= keys[key].frame) return a;
		const auto b = Unpack(keys[key + 1].packed);
		const float t = static_cast<float>(within) / static_cast<float>(keys[key + 1].frame - keys[key].frame);
		return { a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t };
	}

	std::size_t MeshFile::RemoveParts(const std::string& texture) {
		// Which materials use it.
		std::vector<bool> uses;
		Reader in(materials.data(), materials.size());
		for (std::uint32_t i = 0; i < materialCount; ++i) {
			auto material = in.Chunk("MAT2");
			material.Text();
			const auto count = material.Get<std::uint32_t>();
			bool found = false;
			for (std::uint32_t t = 0; t < count; ++t) found = StringUtils::ToLower(material.Text()) == texture || found;
			uses.push_back(found);
		}
		const auto drawnWithIt = [&](const Sprite& sprite) {
			std::uint32_t number = 0;
			if (sprite.body.size() < sizeof(number)) return false;
			std::memcpy(&number, sprite.body.data(), sizeof(number));
			return number < uses.size() && uses[number];
		};
		if (std::ranges::all_of(sprites, drawnWithIt)) return 0;
		return std::erase_if(sprites, drawnWithIt);
	}

	bool MeshFile::AddPart(const MeshPart& part, std::string& error) {
		const auto frameCount = FrameCount();
		const auto triangleCount = part.triangles.size() / 3;
		if (part.texture.empty() || part.corners.empty() || part.corners.size() > MostCorners || part.triangles.empty() || part.triangles.size() % 3 != 0
			|| triangleCount > MostTriangles) {
			error = "a part needs a texture, 1 to 256 corners and 1 to 255 triangles";
			return false;
		}
		if (part.positionCount == 0 || part.positions.size() != part.positionCount * frameCount || positionCount + part.positionCount > 65535) {
			error = "a part needs each of its positions in every frame";
			return false;
		}
		if (std::ranges::any_of(part.corners, [&](const auto& corner) { return corner.position >= part.positionCount; })
			|| std::ranges::any_of(part.triangles, [&](std::uint8_t corner) { return corner >= part.corners.size(); })) {
			error = "a part's corner or triangle names something it does not have";
			return false;
		}
		float farthest = 0.0f;
		for (const auto& position : part.positions) {
			for (const float value : position) {
				if (!std::isfinite(value) || std::fabs(value) > 1000.0f) {
					error = "a part's position is not a usable number";
					return false;
				}
				farthest = (std::max)(farthest, std::fabs(value));
			}
		}

		// Its material: one texture. As the stock files do it (docs/game/mod-meshes.md): flag 0x80 with a brightness of 1 shines
		// by itself, flag 4 is added light. The game knows a material by its name, so each look has its own.
		constexpr std::uint32_t ShinesFlag = 0x80;
		constexpr std::uint32_t AddedLightFlag = 4;
		const bool bright = part.look == MeshPart::Look::Bright;
		const bool glow = part.look == MeshPart::Look::Glow;
		Writer material;
		const std::string materialName = (glow ? "KF2 glow " : bright ? "KF2 bright " : "KF2 ") + part.texture;
		material.Text(materialName);
		material.Add<std::uint32_t>(1);
		material.Text(part.texture);
		material.Add<std::uint32_t>(glow ? AddedLightFlag : bright ? ShinesFlag : 0u);
		material.Add(bright ? 1.0f : 0.0f);
		material.Add(0.0f);
		material.Text("DefaultEnvMap");
		// Parts that look alike share one.
		auto own = std::ranges::find(ownMaterials, materialName, &std::pair<std::string, std::uint32_t>::first);
		if (own == ownMaterials.end()) {
			Writer materialChunk;
			materialChunk.Chunk("MAT2", material.bytes);
			materials.insert(materials.end(), materialChunk.bytes.begin(), materialChunk.bytes.end());
			textures.push_back(part.texture);
			own = ownMaterials.insert(own, { materialName, materialCount++ });
		}
		const auto materialNumber = own->second;

		// The sphere around the mesh has to hold every position: the game's shadows are drawn to a size taken from it.
		for (const auto& position : part.positions) radius = (std::max)(radius, Length(Minus(position, centre)) * 1.001f);

		// How much texture a unit of the model shows (the mean over its triangles), over the mesh's radius, as the stock
		// files have it.
		float density = 0.0f;
		for (std::size_t t = 0; t < triangleCount; ++t) {
			const MeshPart::Corner* c[3];
			for (int i = 0; i < 3; ++i) c[i] = &part.corners[part.triangles[t * 3 + i]];
			const auto e = Minus(part.positions[c[1]->position], part.positions[c[0]->position]);
			const auto f = Minus(part.positions[c[2]->position], part.positions[c[0]->position]);
			const float area = Length({ e[1] * f[2] - e[2] * f[1], e[2] * f[0] - e[0] * f[2], e[0] * f[1] - e[1] * f[0] });
			const float shown = std::fabs((c[1]->u - c[0]->u) * (c[2]->v - c[0]->v) - (c[2]->u - c[0]->u) * (c[1]->v - c[0]->v));
			if (area > 1e-9f) density += std::sqrt(shown / area);
		}
		density /= static_cast<float>(triangleCount);

		Sprite sprite;
		const auto farTriangles = part.farTriangles == 0 ? triangleCount : (std::min)(part.farTriangles, triangleCount);
		const auto trianglesAt = [&](std::size_t level) { return level < Levels / 2 ? triangleCount : farTriangles; };
		for (std::size_t level = 0; level < Levels; ++level) sprite.triangleCounts[level] = static_cast<std::uint32_t>(trianglesAt(level));
		sprite.cornerCount = static_cast<std::uint32_t>(part.corners.size());
		sprite.detail = (std::max)(density, 0.1f) / (std::max)(radius, 0.01f);
		Writer polygons;
		for (std::size_t level = 0; level < Levels; ++level) polygons.Put(part.triangles.data(), trianglesAt(level) * 3);
		Writer corners;
		const auto uv = [](float value) { return static_cast<std::uint16_t>(std::clamp(std::lround(value * 32768.0f), 0L, 65535L)); };
		for (const auto& corner : part.corners) {
			const auto position = static_cast<std::uint16_t>(positionCount + corner.position);
			// The two kinds keep the same fields in another order.
			if (!animated) corners.Add(position);
			corners.Add(uv(corner.u));
			corners.Add(uv(corner.v));
			corners.Add(corner.normal);
			if (animated) corners.Add(position);
		}
		Writer body;
		body.Add(materialNumber);
		if (animated) {
			body.Chunk("POLY", polygons.bytes);
			body.Chunk("VERT", corners.bytes);
		}
		else {
			body.Put(polygons.bytes.data(), polygons.bytes.size());
			body.Put(corners.bytes.data(), corners.bytes.size());
		}
		sprite.body = std::move(body.bytes);
		sprites.push_back(std::move(sprite));

		if (!animated) {
			stillPositions.insert(stillPositions.end(), part.positions.begin(), part.positions.end());
			positionCount += part.positionCount;
			return true;
		}
		// Positions are steps in a cube around the mesh's origin: made larger when the part reaches past it, with every key
		// moved to the new steps.
		if (farthest * 1.001f > cube) {
			const float before = cube;
			const float after = farthest * 1.001f;
			for (auto& key : keys) {
				cube = before;
				const auto position = Unpack(key.packed);
				cube = after;
				key.packed = Pack(position);
			}
			cube = after;
		}
		// The new positions' keys. Where one moves evenly, the frames between two keys are left out, as in the game's own files: the
		// blend gives them, to within a step. Each table ends with a key one past its frames for the blend to reach.
		constexpr std::size_t LongestGap = 32;
		const float step = cube / PackedHalf;
		const auto position = [&](std::size_t p, std::size_t frame) { return part.positions[(std::min)(frame, frames - 1) * part.positionCount + p]; };
		const auto evenBetween = [&](std::size_t p, std::size_t from, std::size_t to) {
			const auto a = Unpack(Pack(position(p, from)));
			const auto b = Unpack(Pack(position(p, to)));
			for (std::size_t f = from + 1; f < to; ++f) {
				const float t = static_cast<float>(f - from) / static_cast<float>(to - from);
				const auto there = position(p, f);
				for (int i = 0; i < 3; ++i) if (std::fabs(a[i] + (b[i] - a[i]) * t - there[i]) > step) return false;
			}
			return true;
		};
		std::vector<std::uint8_t> offsets(part.positionCount * frames);
		const auto tables = frames / FramesPerTable + 1;
		std::vector<std::uint32_t> table;
		table.reserve(tables * (positionCount + part.positionCount));
		for (std::size_t t = 0; t < tables; ++t) {
			const auto own = keyTable.begin() + static_cast<std::ptrdiff_t>(t * positionCount);
			table.insert(table.end(), own, own + static_cast<std::ptrdiff_t>(positionCount));
			const auto first = t * FramesPerTable;
			const auto inTable = (std::min)(FramesPerTable, frames - (std::min)(first, frames));
			for (std::size_t p = 0; p < part.positionCount; ++p) {
				table.push_back(static_cast<std::uint32_t>(keys.size()));
				keys.push_back({ Pack(position(p, first)), 0 });
				std::uint8_t number = 0;
				for (std::size_t from = 0; from < inTable;) {
					auto to = from + 1;
					while (to < inTable && to - from < LongestGap && evenBetween(p, first + from, first + to + 1)) ++to;
					keys.push_back({ Pack(position(p, first + to)), static_cast<std::uint8_t>(to) });
					for (auto f = from; f < to; ++f) offsets[p * frames + first + f] = number;
					++number;
					from = to;
				}
			}
		}
		keyTable = std::move(table);
		keyOffsets.insert(keyOffsets.end(), offsets.begin(), offsets.end());
		positionCount += part.positionCount;
		return true;
	}
}
