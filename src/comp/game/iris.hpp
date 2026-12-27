#pragma once

#include <cmath>
#include <vector>

#include "screen_map.hpp"

// The black iris the game opens and closes its scenes with, as triangles for the whole target.
namespace comp::game::iris
{
	// Pre-transformed, with a diffuse colour.
	struct vertex { float x, y, z, rhw; uint32_t colour; };

	// Target pixels for a radius in the game's rows. A wide screen's corners are further out than those
	// of the 4:3 image, so the circle grows with them and opens and closes in the same time.
	inline float radius(const float game_rows, const screen::map& image, const float target_w, const float target_h)
	{
		const float reach = std::hypot(target_w, target_h)
			/ std::hypot(image.scale_x * screen::WIDTH, image.scale_y * screen::HEIGHT);
		return game_rows * image.scale_y * reach;
	}

	// Everything outside the circle in black, as a triangle list. The edge is softened over about a pixel.
	inline void build(const float target_w, const float target_h, const float radius, std::vector<vertex>& out)
	{
		constexpr int SEGMENTS = 256;
		constexpr float SOFT = 1.5f;
		constexpr uint32_t BLACK = 0xFF000000u, CLEAR = 0x00000000u;

		const float cx = target_w * 0.5f - 0.5f, cy = target_h * 0.5f - 0.5f;
		const float outer = std::hypot(target_w, target_h);
		const float edge = (std::max)(radius, 0.0f), inner = (std::max)(edge - SOFT, 0.0f);

		const auto ring = [&](const float r0, const uint32_t c0, const float r1, const uint32_t c1)
		{
			for (int i = 0; i < SEGMENTS; ++i)
			{
				const float a0 = 6.2831853f * static_cast<float>(i) / SEGMENTS;
				const float a1 = 6.2831853f * static_cast<float>((i + 1) % SEGMENTS) / SEGMENTS;
				const auto at = [&](const float a, const float r, const uint32_t c) {
					return vertex{ cx + std::cos(a) * r, cy + std::sin(a) * r, 0.0f, 1.0f, c };
				};
				const vertex v[4] = { at(a0, r0, c0), at(a1, r0, c0), at(a0, r1, c1), at(a1, r1, c1) };
				out.insert(out.end(), { v[0], v[1], v[2], v[1], v[3], v[2] });
			}
		};

		out.clear();
		ring(edge, BLACK, outer, BLACK);
		if (edge > 0.0f) {
			ring(inner, CLEAR, edge, BLACK);
		}
	}
}
