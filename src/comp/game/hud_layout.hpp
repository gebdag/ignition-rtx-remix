#pragma once

#include <algorithm>
#include <vector>

#include "screen_map.hpp"

// Which parts of the race HUD belong to the left and right edge of the screen, and how to cut the
// game's 2D up so that each can go to its own corner.
//
// The HUD is mostly sprites the game copies into Glide's 640x400 frame buffer, which arrives as a
// textured rectangle holding all of them at once. The rest, the needle and the speed bar, are
// triangles. Neither says what it belongs to, so the sprites are noted as the game draws them.
namespace comp::game::hud
{
	// In game pixels.
	struct rect
	{
		float x0, y0, x1, y1;

		bool empty() const { return x1 <= x0 || y1 <= y0; }

		rect clipped(const rect& to) const {
			return { (std::max)(x0, to.x0), (std::max)(y0, to.y0),
			         (std::min)(x1, to.x1), (std::min)(y1, to.y1) };
		}
	};

	// -1 left edge, 0 centred, 1 right edge
	struct piece { rect area; int side; };

	inline int side_of(const float x)
	{
		constexpr float edge = 0.35f;
		return x < screen::WIDTH * edge ? -1 : x > screen::WIDTH * (1.0f - edge) ? 1 : 0;
	}

	// The parts drawn this frame that sit at an edge. Letters and digits of one part are joined.
	class layout
	{
	public:
		void clear() { m_parts.clear(); }
		bool empty() const { return m_parts.empty(); }
		const std::vector<piece>& parts() const { return m_parts; }

		void add(const rect& drawn)
		{
			// The empty pixel around a part goes with it, so that a cut that falls between two
			// screen pixels leaves nothing of the part behind.
			const rect grown{ drawn.x0 - 1.0f, drawn.y0 - 1.0f, drawn.x1 + 1.0f, drawn.y1 + 1.0f };
			piece part{ grown.clipped({ 0.0f, 0.0f, screen::WIDTH, screen::HEIGHT }), 0 };
			if (part.area.empty()) {
				return;
			}
			part.side = side_of((part.area.x0 + part.area.x1) * 0.5f);
			if (part.side == 0) {
				return;
			}

			for (size_t i = 0; i < m_parts.size(); )
			{
				const auto& other = m_parts[i];
				if (other.side != part.side || !close(other.area, part.area)) {
					++i;
					continue;
				}
				part.area = { (std::min)(part.area.x0, other.area.x0), (std::min)(part.area.y0, other.area.y0),
				              (std::max)(part.area.x1, other.area.x1), (std::max)(part.area.y1, other.area.y1) };
				m_parts.erase(m_parts.begin() + static_cast<std::ptrdiff_t>(i));
				i = 0;      // the larger part may now reach ones already passed
			}
			m_parts.push_back(part);
		}

		// Cuts a rectangle into the parts inside it and what is left between them. The pieces
		// cover it exactly once.
		void split(const rect& whole, std::vector<piece>& out) const
		{
			out.clear();

			std::vector<float> rows{ whole.y0, whole.y1 };
			for (const auto& part : m_parts)
			{
				const rect in = part.area.clipped(whole);
				if (!in.empty()) {
					rows.push_back(in.y0);
					rows.push_back(in.y1);
				}
			}
			std::sort(rows.begin(), rows.end());
			rows.erase(std::unique(rows.begin(), rows.end()), rows.end());

			for (size_t r = 0; r + 1 < rows.size(); ++r)
			{
				const rect band{ whole.x0, rows[r], whole.x1, rows[r + 1] };

				std::vector<piece> inside;
				for (const auto& part : m_parts)
				{
					const rect in = part.area.clipped(band);
					if (!in.empty()) {
						inside.push_back({ in, part.side });
					}
				}
				std::sort(inside.begin(), inside.end(),
					[](const piece& a, const piece& b) { return a.area.x0 < b.area.x0; });

				float x = band.x0;
				for (const auto& in : inside)
				{
					if (in.area.x0 > x) {
						out.push_back({ { x, band.y0, in.area.x0, band.y1 }, 0 });
					}
					const rect rest{ (std::max)(x, in.area.x0), band.y0, in.area.x1, band.y1 };
					if (!rest.empty()) {
						out.push_back({ rest, in.side });
						x = rest.x1;
					}
				}
				if (x < band.x1) {
					out.push_back({ { x, band.y0, band.x1, band.y1 }, 0 });
				}
			}
		}

	private:
		static bool close(const rect& a, const rect& b)
		{
			constexpr float gap = 6.0f;
			return a.x0 < b.x1 + gap && b.x0 < a.x1 + gap && a.y0 < b.y1 + gap && b.y0 < a.y1 + gap;
		}

		std::vector<piece> m_parts;
	};
}
