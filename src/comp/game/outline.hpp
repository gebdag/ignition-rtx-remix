#pragma once

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <unordered_map>
#include <vector>

// The outsides of replacement models, as remaster/outlines.py writes them. Remix does not say what it
// drew in place of one of the game's meshes, and the menu has to know where a car ends.
namespace comp::game
{
	struct outline
	{
		std::vector<float> vertices;        // three to a vertex, in the space of the game's mesh with y up
		std::vector<uint32_t> indices;
		std::vector<float> points;          // spread evenly over it, close enough to find roughly where it is
	};

	// Of a mesh's vertices as the game keeps them, three int32 each.
	inline uint64_t outline_key(const void* vertices, const size_t count)
	{
		uint64_t h = 0xCBF29CE484222325u;
		const auto* bytes = static_cast<const uint8_t*>(vertices);
		for (size_t i = 0; i < count * 12; ++i) {
			h = (h ^ bytes[i]) * 0x100000001B3u;
		}
		return h;
	}

	// The file stays on disk and each outline is read when it is first asked for.
	class outline_file
	{
	public:
		// False when it is not there or not complete.
		bool open(const std::filesystem::path& path)
		{
			m_entries.clear();
			m_in = std::ifstream(path, std::ios::binary);
			std::error_code error;
			const uint64_t end = std::filesystem::file_size(path, error);
			char magic[4]{};
			uint32_t count = 0;
			if (error || !read(magic, 4) || memcmp(magic, "IGN1", 4) != 0 || !read(&count, 4) || count > 256) {
				return false;
			}
			uint64_t at = 8;
			for (uint32_t i = 0; i < count; ++i)
			{
				uint64_t key = 0;
				entry e{};
				m_in.seekg(static_cast<std::streamoff>(at));
				if (!read(&key, 8) || !read(e.sizes, 12)) {
					m_entries.clear();
					return false;
				}
				e.at = at + 20;
				at = e.at + 12ull * (static_cast<uint64_t>(e.sizes[0]) + e.sizes[1] + e.sizes[2]);
				if (at > end) {
					m_entries.clear();
					return false;
				}
				m_entries[key] = e;
			}
			return true;
		}

		size_t size() const { return m_entries.size(); }

		bool load(const uint64_t key, outline& out)
		{
			const auto it = m_entries.find(key);
			if (it == m_entries.end()) {
				return false;
			}
			const auto& e = it->second;
			out.vertices.resize(static_cast<size_t>(e.sizes[0]) * 3);
			out.indices.resize(static_cast<size_t>(e.sizes[1]) * 3);
			out.points.resize(static_cast<size_t>(e.sizes[2]) * 3);
			m_in.clear();
			m_in.seekg(static_cast<std::streamoff>(e.at));
			if (out.indices.empty() || !read(out.vertices.data(), out.vertices.size() * 4)
				|| !read(out.indices.data(), out.indices.size() * 4) || !read(out.points.data(), out.points.size() * 4)) {
				return false;
			}
			for (const uint32_t k : out.indices) {
				if (k >= e.sizes[0]) {
					return false;
				}
			}
			return true;
		}

	private:
		struct entry { uint64_t at; uint32_t sizes[3]; };       // vertices, triangles, points

		bool read(void* to, const size_t bytes) {
			return static_cast<bool>(m_in.read(static_cast<char*>(to), static_cast<std::streamsize>(bytes)));
		}

		std::ifstream m_in;
		std::unordered_map<uint64_t, entry> m_entries;
	};
}
