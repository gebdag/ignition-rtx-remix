#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <unordered_map>
#include <vector>

#include "structs.hpp"

// Trees, lamps, cones and the like that have a replacement.
//
// Most of them are not objects: their triangles are part of a larger piece of the track, and no two of them are alike, so Remix
// has nothing it could replace by its hash. A mod brings props.bin, which says for a piece which of its triangles belong to such
// a thing. Those are left out, and a stand-in is drawn in each place: a tiny tetrahedron, one shape for every kind of thing, which
// the mod replaces. Pieces are told by their shape, not by level, so the track behind the menu gets the same.
//
// The track has openings where the originals stood. Where a replacement does not cover one, strips close it: more of the
// triangle beside it, in the same texture.
namespace comp::game::props
{
	struct place { uint32_t asset; D3DMATRIX at; };          // from the piece's first corner, y up
	struct corner { float at[3]; float like[3]; };           // where it is, and which spot of the triangle's plane lends its texture
	struct strip { uint32_t beside; corner corners[3]; };    // from the piece's first corner as well
	struct piece { std::vector<uint16_t> faces; std::vector<place> places; std::vector<strip> strips; };

	// Names a piece by its corners and which of them each triangle joins. Not by its textures, since the game animates those, and
	// not by where its origin lies: loading a race moves that of the road and the land to the middle of their corners (0x0041AC10).
	// Corners count from the first one, and so do the places.
	inline uint64_t key(const ign_mesh* mesh)
	{
		uint64_t h = 1469598103934665603ull;
		const auto mix = [&h](const int32_t w) { h = (h ^ static_cast<uint32_t>(w)) * 1099511628211ull; };
		mix(mesh->vertex_count);
		mix(mesh->face_count);
		const auto* v = reinterpret_cast<const int32_t*>(mesh_vertices(mesh));
		for (int32_t i = 0; i < mesh->vertex_count * 3; ++i) {
			mix(v[i] - v[i % 3]);
		}
		const auto* cur = static_cast<const uint8_t*>(mesh_faces(mesh));
		for (int32_t i = 0; i < mesh->face_count; ++i)
		{
			const uint32_t op = static_cast<uint32_t>(*reinterpret_cast<const int32_t*>(cur)) & 0xFFu;
			if (!face_is_textured_tri(op)) {
				return 0;                                       // no piece of the track has any other
			}
			const auto* f = reinterpret_cast<const ign_face_tri*>(cur);
			mix(f->i0); mix(f->i1); mix(f->i2);
			cur += FACE_STRIDE[op];
		}
		return h;
	}

	// The mod lists its replacements under the hashes of exactly these corners.
	inline std::array<std::array<float, 3>, 12> stand_in(const uint32_t asset)
	{
		const std::array<float, 3> a{ -0.25f, 0.0f, -0.25f }, b{ 0.25f, 0.0f, -0.25f }, c{ 0.0f, 0.0f, 0.25f },
			d{ 0.0f, 0.25f + static_cast<float>(asset) / 1024.0f, 0.0f };
		return { a, b, c, a, d, b, b, d, c, c, d, a };
	}

	// What a mod replaces by a version with its lamps off has a second stand-in, drawn except at night. It has this added to its
	// number, which is more than any asset's.
	constexpr uint32_t UNLIT = 1024;

	class file
	{
	public:
		// False when it is not there or not complete.
		bool open(const std::filesystem::path& path)
		{
			m_pieces.clear();
			m_assets = 0;
			std::ifstream in(path, std::ios::binary);
			const auto read = [&in](void* to, const size_t bytes) { return static_cast<bool>(in.read(static_cast<char*>(to), static_cast<std::streamsize>(bytes))); };
			char magic[4]{};
			uint32_t count[2]{};
			if (!read(magic, 4) || memcmp(magic, "IGP2", 4) != 0 || !read(count, 8) || count[0] > UNLIT || count[1] > 65536) {
				return false;
			}
			std::unordered_map<uint64_t, piece> all;
			for (uint32_t i = 0; i < count[1]; ++i)
			{
				uint64_t name = 0;
				uint32_t sizes[2]{};
				if (!read(&name, 8) || !read(sizes, 8) || sizes[0] > 65536 || sizes[1] > 4096) {
					return false;
				}
				piece p;
				p.faces.resize(sizes[0]);
				if (sizes[0] && !read(p.faces.data(), sizes[0] * sizeof(uint16_t))) {
					return false;
				}
				for (uint32_t k = 0; k < sizes[1]; ++k)
				{
					place at{};
					float m[4][3]{};
					if (!read(&at.asset, 4) || at.asset >= count[0] || !read(m, sizeof(m))) {
						return false;
					}
					for (int r = 0; r < 4; ++r) {
						for (int c = 0; c < 3; ++c) {
							at.at.m[r][c] = m[r][c];
						}
					}
					at.at._44 = 1.0f;
					p.places.push_back(at);
				}
				all[name] = std::move(p);
			}
			// Older lists end here.
			static_assert(sizeof(strip) == 76);
			if (uint32_t pieces = 0; read(magic, 4) && memcmp(magic, "FILL", 4) == 0 && read(&pieces, 4) && pieces <= 65536)
			{
				for (uint32_t i = 0; i < pieces; ++i)
				{
					uint64_t name = 0;
					uint32_t size = 0;
					if (!read(&name, 8) || !read(&size, 4) || size > 65536) {
						return false;
					}
					auto& to = all[name].strips;
					to.resize(size);
					if (size && !read(to.data(), size * sizeof(strip))) {
						return false;
					}
				}
			}
			m_pieces = std::move(all);
			m_assets = count[0];
			return true;
		}

		// Null for a piece without any.
		const piece* find(const ign_mesh* mesh) const
		{
			if (m_pieces.empty()) {
				return nullptr;
			}
			const auto it = m_pieces.find(key(mesh));
			return it != m_pieces.end() ? &it->second : nullptr;
		}

		size_t size() const { return m_pieces.size(); }
		uint32_t assets() const { return m_assets; }

	private:
		std::unordered_map<uint64_t, piece> m_pieces;
		uint32_t m_assets = 0;
	};
}
