#pragma once

#include <algorithm>

// Where the game's 640x400 screen goes on the real one.
//
// Ignition opens Glide at 640x400 (grSstWinOpen, resolution 6) and was drawn for a 4:3 monitor, so
// its pixels are 1.2 times taller than wide; the race focal lengths, 425 by 348, carry the same
// ratio. Everything the game positions in those pixels goes through one mapping here -- the 2D it
// sends to Glide as well as the projection we give Remix -- so the two always line up.
namespace comp::game::screen
{
	inline constexpr float WIDTH = 640.0f;
	inline constexpr float HEIGHT = 400.0f;
	inline constexpr float DISPLAY_ASPECT = 4.0f / 3.0f;

	// target = origin + scale * game pixel
	struct map
	{
		float scale_x, scale_y;
		float origin_x, origin_y;

		float x(const float v) const { return origin_x + v * scale_x; }
		float y(const float v) const { return origin_y + v * scale_y; }
	};

	// The largest centred 4:3 image that fits the target.
	inline map fit(const float target_w, const float target_h)
	{
		const float w = (std::min)(target_w, target_h * DISPLAY_ASPECT);
		const float h = (std::min)(target_h, target_w / DISPLAY_ASPECT);
		return { w / WIDTH, h / HEIGHT, (target_w - w) * 0.5f, (target_h - h) * 0.5f };
	}

	// Recovers a mapping from one rectangle in game pixels and where it ended up. False when the
	// rectangle is empty.
	inline bool measure(const float x0, const float y0, const float x1, const float y1,
	                    const float left, const float top, const float right, const float bottom,
	                    map& out)
	{
		if (x1 <= x0 || y1 <= y0 || right <= left || bottom <= top) {
			return false;
		}
		out.scale_x = (right - left) / (x1 - x0);
		out.scale_y = (bottom - top) / (y1 - y0);
		out.origin_x = left - x0 * out.scale_x;
		out.origin_y = top - y0 * out.scale_y;
		return true;
	}

	// The mapping that takes a point placed by `from` to where `to` would have placed it.
	inline map convert(const map& from, const map& to)
	{
		const float sx = to.scale_x / from.scale_x;
		const float sy = to.scale_y / from.scale_y;
		return { sx, sy, to.origin_x - from.origin_x * sx, to.origin_y - from.origin_y * sy };
	}

	// Projection terms, row-vector left-handed with clip w = view z, for a camera whose focal
	// lengths and centre are in game pixels. The view reaches past the 4:3 image into the rest of
	// the target. The centre need not be the middle of the screen: the menu's is not.
	struct projection_terms { float m11, m22, m31, m32; };

	inline projection_terms project(const map& m, const float target_w, const float target_h,
	                                const float focal_x, const float focal_y,
	                                const float center_x, const float center_y)
	{
		return {
			2.0f * focal_x * m.scale_x / target_w,
			2.0f * focal_y * m.scale_y / target_h,
			2.0f * m.x(center_x) / target_w - 1.0f,
			1.0f - 2.0f * m.y(center_y) / target_h,
		};
	}
}
