#pragma once

#include <cmath>
#include <vector>

#include "structs.hpp"

// The Beetle's whip aerial.
//
// Every other car is models from CARS.MSH, but this one has a fifth part that the game writes in code (0x0041948D): four
// vertices, three lines from one to the next, and a sprite for the ball on the tip. Each tick 0x00420AF5 moves the upper three
// against the lean of the body, so it whips. Lines are nothing a path tracer can hit, and without them the ball hangs in the
// air over the bonnet; here the same four points become a thin rod with a round ball.
namespace comp::game::aerial
{
	constexpr int32_t POINTS = 4;
	constexpr float ROOT_RADIUS = 0.30f, TIP_RADIUS = 0.13f, BALL_RADIUS = 1.35f;
	constexpr uint32_t ROD_COLOUR = 0x00585C62u, BALL_COLOUR = 0x00D2781Eu;

	inline bool is(const ign_mesh* mesh)
	{
		if (mesh->vertex_count != POINTS || mesh->face_count != 4) {
			return false;
		}
		const auto f = static_cast<const int32_t*>(mesh_faces(mesh));
		return f[0] == 0x0B && f[4] == 0x0B && f[8] == 0x0B && f[12] == 0x07;
	}

	// Appends the rod's triangles and then the ball's, in the mesh's own space with y up. Returns how many are the rod's.
	template <typename vertex>
	uint32_t build(const ign_mesh* mesh, std::vector<vertex>& out)
	{
		constexpr int SIDES = 10, STEPS = 8, RINGS = (POINTS - 1) * STEPS + 1, BALL_U = 24, BALL_V = 12;
		constexpr float TAU = 6.2831853f;
		const auto src = mesh_vertices(mesh);

		struct vec { float x, y, z; };
		const auto point = [&](const int i) {
			// One more past each end, straight on, for the curve through the points.
			const auto at = [&](const int k) { return vec{ static_cast<float>(src[k].x), static_cast<float>(-src[k].y), static_cast<float>(src[k].z) }; };
			if (i < 0 || i >= POINTS) {
				const vec a = at(i < 0 ? 0 : POINTS - 1), b = at(i < 0 ? 1 : POINTS - 2);
				return vec{ 2 * a.x - b.x, 2 * a.y - b.y, 2 * a.z - b.z };
			}
			return at(i);
		};

		const auto quad = [&](const vertex& a, const vertex& b, const vertex& c, const vertex& d) {
			for (const auto& v : { a, b, c, a, c, d }) {
				out.push_back(v);
			}
		};

		// The rod leans far less than it is tall, so its rings can all lie level.
		std::vector<vertex> grid(static_cast<size_t>(RINGS) * (SIDES + 1));
		for (int r = 0; r < RINGS; ++r)
		{
			const int s = std::min(r / STEPS, POINTS - 2);
			const float t = static_cast<float>(r - s * STEPS) / STEPS, along = static_cast<float>(r) / (RINGS - 1);
			const vec p[4] = { point(s - 1), point(s), point(s + 1), point(s + 2) };
			const auto curve = [t](const float a, const float b, const float c, const float d) {
				return b + 0.5f * t * (c - a + t * (2 * a - 5 * b + 4 * c - d + t * (3 * (b - c) + d - a)));
			};
			const vec c{ curve(p[0].x, p[1].x, p[2].x, p[3].x), curve(p[0].y, p[1].y, p[2].y, p[3].y), curve(p[0].z, p[1].z, p[2].z, p[3].z) };
			const float radius = ROOT_RADIUS + (TIP_RADIUS - ROOT_RADIUS) * along;
			for (int k = 0; k <= SIDES; ++k)
			{
				const float a = TAU * static_cast<float>(k % SIDES) / SIDES;
				auto& v = grid[static_cast<size_t>(r) * (SIDES + 1) + k];
				v = {};
				v.nx = cosf(a); v.nz = sinf(a);
				v.x = c.x + radius * v.nx; v.y = c.y; v.z = c.z + radius * v.nz;
			}
		}
		for (int r = 0; r + 1 < RINGS; ++r) {
			for (int k = 0; k < SIDES; ++k) {
				const auto* v = &grid[static_cast<size_t>(r) * (SIDES + 1) + k];
				quad(v[0], v[SIDES + 1], v[SIDES + 2], v[1]);
			}
		}
		const auto rod = static_cast<uint32_t>(out.size() / 3);

		const vec tip = point(POINTS - 1);
		const auto ball = [&](const int u, const int w) {
			const float a = TAU * static_cast<float>(u % BALL_U) / BALL_U, b = 0.5f * TAU * static_cast<float>(w) / BALL_V;
			vertex v{};
			v.nx = sinf(b) * cosf(a); v.ny = -cosf(b); v.nz = sinf(b) * sinf(a);
			v.x = tip.x + BALL_RADIUS * v.nx; v.y = tip.y + BALL_RADIUS * v.ny; v.z = tip.z + BALL_RADIUS * v.nz;
			return v;
		};
		for (int w = 0; w < BALL_V; ++w) {
			for (int u = 0; u < BALL_U; ++u)
			{
				const vertex a = ball(u, w), b = ball(u, w + 1), c = ball(u + 1, w + 1), d = ball(u + 1, w);
				if (w + 1 < BALL_V) { for (const auto& v : { a, b, c }) out.push_back(v); }
				if (w > 0)          { for (const auto& v : { a, c, d }) out.push_back(v); }
			}
		}
		return rod;
	}
}
