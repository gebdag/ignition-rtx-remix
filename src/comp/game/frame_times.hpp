#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <string>
#include <vector>

// Where the time of a frame goes on the game's thread. Everything of ours that takes time has to be inside one of these,
// or it cannot be told from waiting for the next frame to be due.
namespace comp::game::frame_times
{
	enum part { capture, ground, merge, weather, submit, present, PARTS };
	inline constexpr const char* NAMES[PARTS] = { "capture", "ground", "merge", "weather", "submit", "present" };

	struct frame
	{
		float total = 0.0f;
		std::array<float, PARTS> parts{};
	};

	inline double now()
	{
		static const double per_ms = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return static_cast<double>(f.QuadPart) / 1000.0; }();
		LARGE_INTEGER c;
		QueryPerformanceCounter(&c);
		return static_cast<double>(c.QuadPart) / per_ms;
	}

	inline frame s_current;
	inline std::vector<frame> s_frames;
	inline double s_last = 0.0;

	inline void add(const part p, const double ms) { s_current.parts[p] += static_cast<float>(ms); }

	class scope
	{
	public:
		explicit scope(const part p) : m_part(p), m_begin(now()) {}
		~scope() { add(m_part, now() - m_begin); }
		scope(const scope&) = delete;
		scope& operator=(const scope&) = delete;
	private:
		part m_part;
		double m_begin;
	};

	// Called once per frame, after it was presented.
	inline void end_frame()
	{
		const double at = now();
		if (s_last > 0.0 && at - s_last < 1000.0)
		{
			s_current.total = static_cast<float>(at - s_last);
			s_frames.push_back(s_current);
		}
		s_last = at;
		s_current = {};
	}

	// The frames since the last call: how long they took, and what the usual and the slowest twentieth spent it on.
	inline std::string take_report()
	{
		if (s_frames.size() < 10) {
			s_frames.clear();
			return {};
		}
		std::ranges::sort(s_frames, {}, &frame::total);
		const size_t n = s_frames.size(), slow = n - n / 20;
		const auto at = [&](const double q) { return s_frames[static_cast<size_t>(q * static_cast<double>(n - 1))].total; };
		double sum = 0.0;
		for (const auto& f : s_frames) sum += f.total;
		auto text = std::format("{} frames, {:.1f} fps, frame ms p50={:.1f} p95={:.1f} p99={:.1f} max={:.1f} | average ms (slowest 5%):",
			n, static_cast<double>(n) * 1000.0 / sum, at(0.5), at(0.95), at(0.99), s_frames.back().total);
		for (int p = 0; p < PARTS; ++p)
		{
			double all = 0.0, late = 0.0;
			for (size_t i = 0; i < n; ++i) {
				all += s_frames[i].parts[p];
				late += i >= slow ? s_frames[i].parts[p] : 0.0f;
			}
			text += std::format(" {}={:.2f} ({:.2f})", NAMES[p], all / static_cast<double>(n), late / static_cast<double>(n - slow));
		}
		s_frames.clear();
		return text;
	}
}
