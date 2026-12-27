#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "seams.hpp"
#include "structs.hpp"

// Smooth normals for meshes that come without any.
//
// A track is a few hundred separate meshes laid edge to edge. Smoothing each on its own bends the
// shading of the two sides of a joint in different directions, which shows as a crease or a gap in the
// ground. So the static ones are smoothed together, by where their corners are in the world: all
// coordinates are integers there, and pieces that meet have exactly the same ones.
namespace comp::game::normals
{
	struct vec3 { float x, y, z; };

	inline vec3 operator-(const vec3& a, const vec3& b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
	inline float dot(const vec3& a, const vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
	inline vec3 cross(const vec3& a, const vec3& b) {
		return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
	}

	// False, and left alone, when it has no length to speak of.
	inline bool normalize(vec3& v)
	{
		const float l = sqrtf(dot(v, v));
		if (l < 1e-6f) {
			return false;
		}
		v = { v.x / l, v.y / l, v.z / l };
		return true;
	}

	struct point { int32_t x, y, z; };

	// One normal for each corner, three corners to a triangle.
	//
	// The faces around a point fall into groups: two faces belong together when the angle between them
	// is within the limit, or when others lead from one to the other in such steps. A group shares one
	// normal, with each face counting by the angle it has at the point. So every edge is either smooth
	// for both faces or sharp for both, however the surface was cut into triangles.
	inline void weld(const std::vector<point>& corners, const float cos_limit, std::vector<vec3>& out)
	{
		const size_t triangles = corners.size() / 3;
		std::vector<vec3> faces(triangles);
		std::vector<float> angles(corners.size());
		std::vector<uint32_t> order;
		order.reserve(corners.size());
		out.assign(corners.size(), { 0.0f, 1.0f, 0.0f });

		for (size_t t = 0; t < triangles; ++t)
		{
			// relative to the first corner, which keeps the numbers small enough to be exact
			const point& o = corners[t * 3];
			vec3 p[3]{};
			for (size_t k = 1; k < 3; ++k) {
				const point& c = corners[t * 3 + k];
				p[k] = { static_cast<float>(c.x - o.x), static_cast<float>(c.y - o.y), static_cast<float>(c.z - o.z) };
			}
			vec3 n = cross(p[1] - p[0], p[2] - p[0]);
			if (!normalize(n)) {
				continue;            // no area: nothing to see, and nothing to add to its neighbours
			}
			faces[t] = n;
			for (size_t k = 0; k < 3; ++k)
			{
				vec3 a = p[(k + 1) % 3] - p[k], b = p[(k + 2) % 3] - p[k];
				normalize(a);
				normalize(b);
				angles[t * 3 + k] = acosf(std::clamp(dot(a, b), -1.0f, 1.0f));
				out[t * 3 + k] = n;
				order.push_back(static_cast<uint32_t>(t * 3 + k));
			}
		}

		const auto before = [&](const uint32_t a, const uint32_t b) {
			const point &p = corners[a], &q = corners[b];
			return p.x != q.x ? p.x < q.x : p.y != q.y ? p.y < q.y : p.z != q.z ? p.z < q.z : a < b;
		};
		std::sort(order.begin(), order.end(), before);

		std::vector<uint32_t> group;
		for (size_t from = 0, to = 0; from < order.size(); from = to)
		{
			const point& p = corners[order[from]];
			for (to = from + 1; to < order.size(); ++to) {
				const point& q = corners[order[to]];
				if (p.x != q.x || p.y != q.y || p.z != q.z) {
					break;
				}
			}

			const auto count = static_cast<uint32_t>(to - from);
			group.resize(count);
			for (uint32_t i = 0; i < count; ++i) {
				group[i] = i;
			}
			for (uint32_t i = 0; i < count; ++i) {
				for (uint32_t j = i + 1; j < count; ++j)
				{
					if (group[i] == group[j] || dot(faces[order[from + i] / 3], faces[order[from + j] / 3]) < cos_limit) {
						continue;
					}
					const uint32_t keep = (std::min)(group[i], group[j]), drop = (std::max)(group[i], group[j]);
					std::replace(group.begin(), group.end(), drop, keep);
				}
			}
			for (uint32_t i = 0; i < count; ++i)
			{
				if (group[i] != i) {
					continue;            // done with the first of its group
				}
				vec3 n{};
				for (uint32_t j = i; j < count; ++j) {
					if (group[j] == i) {
						const vec3& f = faces[order[from + j] / 3];
						const float w = angles[order[from + j]];
						n = { n.x + f.x * w, n.y + f.y * w, n.z + f.z * w };
					}
				}
				if (!normalize(n)) {
					continue;            // they cancel out, so each keeps its own
				}
				for (uint32_t j = i; j < count; ++j) {
					// A long way round can lead to a normal that points along a face or into it; that would
					// leave the face dark, so it keeps its own.
					if (group[j] == i && dot(n, faces[order[from + j] / 3]) > 0.2f) {
						out[order[from + j]] = n;
					}
				}
			}
		}
	}

	// The corners of every triangle the mesh draws, in the order of its faces, with y pointing up.
	// `solid`, when asked for, tells of each triangle whether it is opaque: 2 all over, 1 but for holes.
	inline void append_corners(const ign_mesh* mesh, const point& at, std::vector<point>& out, std::vector<uint8_t>* solid = nullptr)
	{
		const auto* v = mesh_vertices(mesh);
		const auto* cur = static_cast<const uint8_t*>(mesh_faces(mesh));
		for (int32_t i = 0; i < mesh->face_count; ++i)
		{
			const uint32_t op = static_cast<uint32_t>(*reinterpret_cast<const int32_t*>(cur)) & 0xFFu;
			const uint8_t stride = op < std::size(FACE_STRIDE) ? FACE_STRIDE[op] : uint8_t{ 0 };
			if (!stride) {
				break;
			}

			int32_t c[3]{ -1, -1, -1 };
			if (face_is_textured_tri(op)) {
				const auto* f = reinterpret_cast<const ign_face_tri*>(cur);
				c[0] = f->i0; c[1] = f->i1; c[2] = f->i2;
			}
			else if (face_is_coloured_tri(op)) {
				const auto* f = reinterpret_cast<const ign_face_flat*>(cur);
				if (f->colour & 0xFF) {
					c[0] = f->i0; c[1] = f->i1; c[2] = f->i2;
				}
			}
			if (std::all_of(c, c + 3, [&](const int32_t k) { return k >= 0 && k < mesh->vertex_count; })) {
				for (const int32_t k : c) {
					out.push_back({ at.x + v[k].x, at.y - v[k].y, at.z + v[k].z });
				}
				if (solid) {
					const auto material = face_material_for(op);
					solid->push_back(material.blend != face_blend::opaque ? uint8_t{ 0 } : material.chroma_keyed ? uint8_t{ 1 } : uint8_t{ 2 });
				}
			}
			cur += stride;
		}
	}

	// What meshes that stand still have from each other: normals smoothed across them, and patches over
	// the slits between those that are the ground.
	class field
	{
	public:
		struct patch { uint32_t beside; vec3 at[3]; };       // next to that triangle, in the mesh's own space
		struct entry
		{
			std::vector<ign_vertex> vertices;
			std::vector<vec3> corners;
			std::vector<patch> patches;
		};

		void clear() { m_meshes.clear(); }
		bool knows(const ign_mesh* mesh) const { return m_meshes.contains(mesh); }
		size_t size() const { return m_meshes.size(); }
		size_t patches() const { return m_patches; }

		struct placed { const ign_mesh* mesh; point at; bool ground; };

		// Calls changed(mesh) for each mesh that was known with something else.
		template <typename Changed>
		void build(const std::vector<placed>& meshes, const float cos_limit, Changed&& changed)
		{
			std::vector<point> corners;
			std::vector<size_t> first;
			first.reserve(meshes.size() + 1);
			for (const auto& m : meshes) {
				first.push_back(corners.size());
				append_corners(m.mesh, m.at, corners);
			}
			first.push_back(corners.size());

			std::vector<vec3> all;
			weld(corners, cos_limit, all);

			std::vector<point> ground;
			std::vector<uint8_t> solid;
			std::vector<std::pair<uint32_t, uint32_t>> from;         // piece, and the triangle in it
			for (size_t i = 0; i < meshes.size(); ++i) {
				if (meshes[i].ground) {
					append_corners(meshes[i].mesh, meshes[i].at, ground, &solid);
					for (uint32_t t = 0; from.size() < ground.size() / 3; ++t) {
						from.push_back({ static_cast<uint32_t>(i), t });
					}
				}
			}
			std::vector<seams::patch> patches;
			seams::find(ground, solid, patches);

			auto old = std::move(m_meshes);
			m_meshes.clear();
			for (size_t i = 0; i < meshes.size(); ++i)
			{
				const auto* mesh = meshes[i].mesh;
				const auto [it, fresh] = m_meshes.try_emplace(mesh);
				auto& e = it->second;
				if (!fresh) {
					e = {};              // in more than one place, with one set of normals to go round
					continue;
				}
				const auto* v = mesh_vertices(mesh);
				e.vertices.assign(v, v + mesh->vertex_count);
				e.corners.assign(all.begin() + static_cast<std::ptrdiff_t>(first[i]), all.begin() + static_cast<std::ptrdiff_t>(first[i + 1]));
			}
			m_patches = 0;
			for (const auto& p : patches)
			{
				const auto [piece, triangle] = from[p.beside];
				auto& e = m_meshes[meshes[piece].mesh];
				if (e.vertices.empty()) {
					continue;
				}
				const point& at = meshes[piece].at;
				auto& to = e.patches.emplace_back();
				to.beside = triangle;
				for (int k = 0; k < 3; ++k) {
					to.at[k] = { static_cast<float>(p.at[k].x - at.x), static_cast<float>(p.at[k].y - at.y), static_cast<float>(p.at[k].z - at.z) };
				}
				++m_patches;
			}
			const auto same = [](const auto& a, const auto& b) {
				return a.size() == b.size() && (a.empty() || memcmp(a.data(), b.data(), a.size() * sizeof(a[0])) == 0);
			};
			for (const auto& [mesh, e] : m_meshes)
			{
				const auto it = old.find(mesh);
				if (it != old.end() && (!same(it->second.corners, e.corners) || !same(it->second.patches, e.patches))) {
					changed(mesh);
				}
			}
		}

		// Null when the mesh is not one of them, or no longer the shape it was.
		const entry* find(const ign_mesh* mesh) const
		{
			const auto it = m_meshes.find(mesh);
			if (it == m_meshes.end() || it->second.vertices.empty()
				|| it->second.vertices.size() != static_cast<size_t>(mesh->vertex_count)
				|| memcmp(it->second.vertices.data(), mesh_vertices(mesh), it->second.vertices.size() * sizeof(ign_vertex)) != 0) {
				return nullptr;
			}
			return &it->second;
		}

	private:
		std::unordered_map<const ign_mesh*, entry> m_meshes;
		size_t m_patches = 0;
	};
}
