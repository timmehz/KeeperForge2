#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
namespace KeeperForge2 {
	// The game's packed mesh archive, Data\Meshes.WAD, read in place (docs/game/room-meshes.md).
	class MeshArchive {
		public:
			bool Open(const std::filesystem::path& path, std::string& error);
			// Every file's name as the archive spells it ("Imp_Run.kmf"), in its order.
			const std::vector<std::string>& Names() const { return names; }
			// A file's bytes, unpacked; empty if there is none or it cannot be read. Case ignored.
			std::vector<std::uint8_t> Read(const std::string& name) const;
		private:
			struct Entry { std::uint32_t offset = 0, packedSize = 0, kind = 0, size = 0; };
			std::filesystem::path file;
			std::vector<std::string> names;
			std::unordered_map<std::string, Entry> entries;
	};

	// One part added to a mesh: its own texture, corners and triangles, and its own positions in every frame.
	struct MeshPart {
		struct Corner { std::uint16_t position = 0; float u = 0.0f, v = 0.0f; std::array<float, 3> normal{}; };
		// Lit by the level's lights, always bright, or added light (ModMeshLook).
		enum class Look { Lit, Bright, Glow };
		std::string texture;
		Look look = Look::Lit;
		// The triangles, from the first, kept in the lower half of the detail levels; 0 for all.
		std::size_t farTriangles = 0;
		std::vector<Corner> corners;
		std::vector<std::uint8_t> triangles;
		std::size_t positionCount = 0;
		// frames * positionCount.
		std::vector<std::array<float, 3>> positions;
	};

	// A mesh file (KMF): a still mesh (kind 1) or an animated one (kind 2), read whole and written again with parts added.
	// What is not changed is written back as it was. Groups (kind 3) are not read. docs/game/room-meshes.md has the format.
	class MeshFile {
		public:
			static std::optional<MeshFile> Parse(const std::vector<std::uint8_t>& bytes, std::string& error);
			std::vector<std::uint8_t> Serialize() const;
			bool IsAnimated() const { return animated; }
			// 1 for a still mesh.
			std::size_t FrameCount() const { return animated ? frames : 1; }
			std::size_t PositionCount() const { return positionCount; }
			const std::vector<std::string>& Textures() const { return textures; }
			std::array<float, 3> Position(std::size_t frame, std::size_t index) const;
			// False (and nothing changed) if the part does not fit the format.
			bool AddPart(const MeshPart& part, std::string& error);
			// Takes away the sprites whose material uses the texture (in lower case); how many. None when all would go.
			std::size_t RemoveParts(const std::string& texture);
		private:
			static constexpr std::size_t Levels = 16;
			struct Sprite {
				std::array<std::uint32_t, Levels> triangleCounts{};
				std::uint32_t cornerCount = 0;
				float detail = 0.0f;
				// The chunk's contents as they stand in the file.
				std::vector<std::uint8_t> body;
			};
			struct Key { std::uint32_t packed = 0; std::uint8_t frame = 0; };
			std::array<float, 3> Unpack(std::uint32_t packed) const;
			std::uint32_t Pack(const std::array<float, 3>& position) const;

			bool animated = false;
			std::uint32_t version = 0;
			std::uint32_t headSecond = 1;
			std::string name;
			std::array<float, 3> centre{};
			float radius = 0.0f;
			std::vector<std::string> textures;
			std::uint32_t materialCount = 0;
			// The numbers of the materials parts brought, by their names.
			std::vector<std::pair<std::string, std::uint32_t>> ownMaterials;
			// The material chunks, one after another.
			std::vector<std::uint8_t> materials;
			// The CTRL chunk, whole (empty when the file has none).
			std::vector<std::uint8_t> control;
			std::vector<Sprite> sprites;
			std::size_t positionCount = 0;
			// Still meshes.
			std::vector<std::array<float, 3>> stillPositions;
			// Animated meshes. A position's key for a frame: keyTable[(frame >> 7) * positionCount + position]
			// + keyOffsets[position * frames + frame], and the one after it, blended by their frames.
			std::size_t frames = 0;
			std::uint32_t frameMode = 0;
			float cube = 0.0f;
			std::vector<std::uint32_t> keyTable;
			std::vector<Key> keys;
			std::vector<std::uint8_t> keyOffsets;
	};
}
