#pragma once

#include <algorithm>
#include <array>
#include <cmath>

// How far the game moves on in a frame, from the measured time since the last one.
//
// A frame stays on the screen for a whole number of refreshes, but the moment at which the game starts to work on it varies
// by a few milliseconds. Taken as measured, that shows as uneven motion. This gives out the usual length of a frame instead,
// or a multiple of it after a missed refresh, and makes up for the difference to the real time a little in every frame.
namespace comp::game
{
	class pacer
	{
	public:
		static constexpr double LONGEST = 250.0;      // ms; anything above is a break, not a frame

		void reset() { m_count = 0; m_usual = 0.0; m_behind = 0.0; }

		// Real time that has not been given out yet, in ms. Negative when more was given out.
		double behind() const { return m_behind; }

		double step(const double measured)
		{
			if (!(measured > 0.0) || measured > LONGEST) {
				reset();
				return std::clamp(measured, 0.0, LONGEST);
			}

			m_recent[m_count++ % m_recent.size()] = measured;
			const size_t known = std::min<size_t>(m_count, m_recent.size());
			auto sorted = m_recent;
			std::sort(sorted.begin(), sorted.begin() + static_cast<ptrdiff_t>(known));
			const double middle = known % 2 ? sorted[known / 2] : (sorted[known / 2 - 1] + sorted[known / 2]) / 2.0;
			m_usual = m_usual > 0.0 && std::fabs(middle - m_usual) < m_usual * 0.08 ? m_usual + (middle - m_usual) * 0.05 : middle;

			const double due = measured + m_behind;
			// A frame that is only late leaves an early one behind it, so the time itself has to be long as well.
			const bool missed = (measured > m_usual * 1.6 && due > m_usual * 1.5) || due > m_usual * 2.2;
			const double frames = missed ? std::round(due / m_usual) : 1.0;
			double given = frames * m_usual;
			m_behind = due - given;
			if (std::fabs(m_behind) > std::max(2.0 * m_usual, 40.0)) {
				given = std::max(due, 0.0);
				m_behind = due - given;
			}
			const double made_up = m_behind * 0.05;
			m_behind -= made_up;
			return given + made_up;
		}

	private:
		std::array<double, 31> m_recent{};
		size_t m_count = 0;
		double m_usual = 0.0, m_behind = 0.0;
	};
}
