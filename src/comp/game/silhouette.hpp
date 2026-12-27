#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

// Where a mesh lands on the game's screen, in a small window of it.
namespace comp::game
{
	class silhouette
	{
	public:
		static constexpr int32_t SIZE = 128;     // game pixels each way
		static constexpr int32_t FINE = 4;       // samples in a game pixel, each way

		// The window's top left corner, in game pixels.
		void begin(const int32_t left, const int32_t top)
		{
			m_left = left;
			m_top = top;
			m_fine.assign(static_cast<size_t>(SIZE * FINE) * SIZE * FINE, 0);
			m_near.assign(static_cast<size_t>(SIZE) * SIZE, 0);
		}

		int32_t left() const { return m_left; }
		int32_t top() const { return m_top; }

		// Adds a triangle in game pixels, whichever way round it goes.
		void add(const std::array<float, 3>& px, const std::array<float, 3>& py)
		{
			constexpr int32_t N = SIZE * FINE;
			float x[3], y[3];
			for (int k = 0; k < 3; ++k) {
				x[k] = (px[k] - static_cast<float>(m_left)) * FINE;
				y[k] = (py[k] - static_cast<float>(m_top)) * FINE;
			}

			// Samples sit in the middle of their cells.
			const auto first = [](const float v) { return static_cast<int32_t>(std::ceil(std::clamp(v, -1.0f, N + 1.0f) - 0.5f)); };
			const int32_t y0 = (std::max)(0, first((std::min)({ y[0], y[1], y[2] })));
			const int32_t y1 = (std::min)(N, first((std::max)({ y[0], y[1], y[2] })));
			for (int32_t row = y0; row < y1; ++row)
			{
				const float at = static_cast<float>(row) + 0.5f;
				float from = 1e9f, to = -1e9f;
				for (int k = 0; k < 3; ++k)
				{
					const int n = (k + 1) % 3;
					if ((y[k] <= at) == (y[n] <= at)) {
						continue;
					}
					const float cross = x[k] + (x[n] - x[k]) * (at - y[k]) / (y[n] - y[k]);
					from = (std::min)(from, cross);
					to = (std::max)(to, cross);
				}
				const int32_t x0 = (std::max)(0, first(from)), x1 = (std::min)(N, first(to));
				if (x0 < x1) {
					std::fill_n(m_fine.begin() + static_cast<std::ptrdiff_t>(row) * N + x0, x1 - x0, uint8_t{ 1 });
				}
			}
		}

		// Adds whatever is within a pixel of a point.
		void add(const float px, const float py)
		{
			const float x = px - static_cast<float>(m_left), y = py - static_cast<float>(m_top);
			if (!(x > -1.0f && y > -1.0f && x < SIZE + 1.0f && y < SIZE + 1.0f)) {
				return;
			}
			const int32_t x0 = static_cast<int32_t>((std::max)(0.0f, x - 1.0f)), x1 = (std::min)(SIZE - 1, static_cast<int32_t>(x + 1.0f));
			const int32_t y0 = static_cast<int32_t>((std::max)(0.0f, y - 1.0f)), y1 = (std::min)(SIZE - 1, static_cast<int32_t>(y + 1.0f));
			for (int32_t row = y0; row <= y1; ++row) {
				for (int32_t col = x0; col <= x1; ++col) {
					m_near[static_cast<size_t>(row) * SIZE + col] = 1;
				}
			}
		}

		// The game pixels it touches, and everything up to this many pixels from them.
		void finish(const int32_t around, std::vector<uint8_t>& out) const
		{
			constexpr int32_t N = SIZE * FINE;
			auto touched = m_near;
			for (int32_t row = 0; row < N; ++row) {
				for (int32_t col = 0; col < N; ++col) {
					touched[static_cast<size_t>(row / FINE) * SIZE + col / FINE] |= m_fine[static_cast<size_t>(row) * N + col];
				}
			}
			out.assign(touched.size(), 0);
			for (int32_t row = 0; row < SIZE; ++row) {
				for (int32_t col = 0; col < SIZE; ++col)
				{
					if (!touched[static_cast<size_t>(row) * SIZE + col]) {
						continue;
					}
					const int32_t c0 = (std::max)(0, col - around), c1 = (std::min)(SIZE - 1, col + around);
					for (int32_t r = (std::max)(0, row - around); r <= (std::min)(SIZE - 1, row + around); ++r) {
						std::fill_n(out.begin() + static_cast<std::ptrdiff_t>(r) * SIZE + c0, c1 - c0 + 1, uint8_t{ 1 });
					}
				}
			}
		}

	private:
		int32_t m_left = 0, m_top = 0;
		std::vector<uint8_t> m_fine, m_near;
	};
}
