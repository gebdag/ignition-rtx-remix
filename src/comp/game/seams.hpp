#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

// Closes the slits between the pieces of a track.
//
// Where the edges of two pieces have their corners in different places they do not quite meet, and leave
// an opening a few units wide. The game drew them over a black background, where they were hard to see;
// in a scene with real light the sky shines through. This finds the edges that belong to one triangle
// only, pairs the ones that run along each other closely, and covers the strip in between.
namespace comp::game::seams
{
	inline constexpr double WIDEST = 20.0;           // units; a car is about 100 long
	inline constexpr double LENGTH_TO_WIDTH = 3.0;   // of the edges on both sides
	inline constexpr double PARALLEL = 0.9;          // cosine

	struct vec { double x, y, z; };
	inline vec operator+(const vec& a, const vec& b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
	inline vec operator-(const vec& a, const vec& b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
	inline vec operator*(const vec& a, const double s) { return { a.x * s, a.y * s, a.z * s }; }
	inline double dot(const vec& a, const vec& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
	inline double length(const vec& a) { return sqrt(dot(a, a)); }
	inline vec unit(const vec& a) { const double l = length(a); return l > 1e-9 ? a * (1.0 / l) : vec{}; }
	inline vec cross(const vec& a, const vec& b) {
		return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
	}

	// A triangle of a strip. It continues the surface of one of the triangles beside it.
	struct patch { uint32_t beside; vec at[3]; };

	// `corners` holds three points for each triangle, and `solid` how well it suits to be continued: 0 for
	// not at all, as with water.
	template <typename Point>
	void find(const std::vector<Point>& corners, const std::vector<uint8_t>& solid, std::vector<patch>& out)
	{
		out.clear();

		struct key {
			int64_t a, b;
			bool operator==(const key&) const = default;
		};
		struct key_hash {
			size_t operator()(const key& k) const {
				uint64_t h = static_cast<uint64_t>(k.a) * 0x9E3779B97F4A7C15ull;
				h = (h ^ (h >> 29) ^ static_cast<uint64_t>(k.b)) * 0xBF58476D1CE4E5B9ull;
				return static_cast<size_t>(h ^ (h >> 32));
			}
		};

		std::unordered_map<key, int32_t, key_hash> numbers, edge_of;
		std::vector<vec> points;
		const auto number = [&](const Point& p) {
			const auto [it, fresh] = numbers.try_emplace(key{ (static_cast<int64_t>(p.x) << 32) | static_cast<uint32_t>(p.z), p.y },
				static_cast<int32_t>(points.size()));
			if (fresh) {
				points.push_back({ static_cast<double>(p.x), static_cast<double>(p.y), static_cast<double>(p.z) });
			}
			return it->second;
		};

		struct edge
		{
			int32_t from, to, across;            // points; the last is the triangle's third
			uint32_t triangle, uses;
			vec a, b, along, inward, low, high;  // `inward` points into the triangle, square to the edge
			double length;
			std::vector<std::array<double, 2>> closed;
		};
		std::vector<edge> edges;
		for (uint32_t t = 0; t < corners.size() / 3; ++t)
		{
			const int32_t p[3] = { number(corners[t * 3]), number(corners[t * 3 + 1]), number(corners[t * 3 + 2]) };
			if (p[0] == p[1] || p[1] == p[2] || p[2] == p[0]) {
				continue;
			}
			for (int k = 0; k < 3; ++k)
			{
				const int32_t a = (std::min)(p[k], p[(k + 1) % 3]), b = (std::max)(p[k], p[(k + 1) % 3]);
				const auto [it, fresh] = edge_of.try_emplace(key{ a, b }, static_cast<int32_t>(edges.size()));
				if (fresh) {
					edges.push_back({ a, b, p[(k + 2) % 3], t, 0 });
				}
				++edges[it->second].uses;
			}
		}
		std::erase_if(edges, [](const edge& e) { return e.uses != 1; });
		for (auto& e : edges)
		{
			e.a = points[e.from];
			e.b = points[e.to];
			e.length = length(e.b - e.a);
			e.along = unit(e.b - e.a);
			const vec o = points[e.across] - e.a;
			e.inward = unit(o - e.along * dot(o, e.along));
			e.low = { (std::min)(e.a.x, e.b.x), (std::min)(e.a.y, e.b.y), (std::min)(e.a.z, e.b.z) };
			e.high = { (std::max)(e.a.x, e.b.x), (std::max)(e.a.y, e.b.y), (std::max)(e.a.z, e.b.z) };
		}

		struct pair
		{
			double width, widest;
			uint32_t first, second;
			std::array<double, 2> on_first, on_second;       // the stretch of each edge
			vec corner[4];                                   // two on the first, two on the second
		};
		std::vector<pair> pairs;
		const auto apart = [](const double low_a, const double high_a, const double low_b, const double high_b) {
			return low_a - WIDEST > high_b || low_b - WIDEST > high_a;
		};
		for (uint32_t i = 0; i < edges.size(); ++i)
		{
			const auto& e = edges[i];
			for (uint32_t j = i + 1; j < edges.size(); ++j)
			{
				const auto& f = edges[j];
				if (apart(e.low.x, e.high.x, f.low.x, f.high.x) || apart(e.low.z, e.high.z, f.low.z, f.high.z)
					|| apart(e.low.y, e.high.y, f.low.y, f.high.y) || e.triangle == f.triangle
					|| fabs(dot(e.along, f.along)) <= PARALLEL) {
					continue;
				}

				// At each end of the shared stretch, the corner that comes first and the nearest point to
				// it on the other edge. A bend is then cut the same way for the edges before and after it.
				const bool same_way = dot(e.along, f.along) > 0.0;
				const vec ends[2][2] = { { e.a, same_way ? f.a : f.b }, { e.b, same_way ? f.b : f.a } };
				double te[2], tf[2];
				vec pe[2], pf[2];
				for (int k = 0; k < 2; ++k)
				{
					const double t = dot(ends[k][1] - e.a, e.along);
					if (k == 0 ? t > 0.0 : t < e.length) {
						te[k] = std::clamp(t, 0.0, e.length);
						pe[k] = e.a + e.along * te[k];
						tf[k] = dot(ends[k][1] - f.a, f.along);
						pf[k] = ends[k][1];
					}
					else {
						te[k] = k == 0 ? 0.0 : e.length;
						pe[k] = ends[k][0];
						tf[k] = std::clamp(dot(ends[k][0] - f.a, f.along), 0.0, f.length);
						pf[k] = f.a + f.along * tf[k];
					}
				}
				const double d0 = length(pe[0] - pf[0]), d1 = length(pe[1] - pf[1]), widest = (std::max)(d0, d1);
				if (te[1] - te[0] < 0.5 || fabs(tf[1] - tf[0]) < 0.5 || widest > WIDEST
					|| (std::min)(e.length, f.length) < LENGTH_TO_WIDTH * widest) {
					continue;
				}
				pairs.push_back({ (d0 + d1) * 0.5, widest, i, j, { te[0], te[1] },
					{ (std::min)(tf[0], tf[1]), (std::max)(tf[0], tf[1]) }, { pe[0], pe[1], pf[1], pf[0] } });
			}
		}

		// The closest first, so that an edge goes with its neighbour and not with the one behind that.
		std::stable_sort(pairs.begin(), pairs.end(), [](const pair& a, const pair& b) { return a.width < b.width; });
		const auto is_closed = [](const edge& e, const std::array<double, 2>& s) {
			double sum = 0.0;
			for (const auto& c : e.closed) sum += (std::max)(0.0, (std::min)(s[1], c[1]) - (std::max)(s[0], c[0]));
			return sum >= 0.25 * (s[1] - s[0]);
		};
		for (const auto& p : pairs)
		{
			auto &e = edges[p.first], &f = edges[p.second];
			if (is_closed(e, p.on_first) || is_closed(f, p.on_second)) {
				continue;
			}
			const bool is_open = p.widest > 1e-3;
			if (is_open)
			{
				// Both triangles have to lie outside the strip and carry on in the direction of each other:
				// this is not the space between two parallel walls or the inside of a thin board.
				const vec over = (p.corner[3] - p.corner[0]) + (p.corner[2] - p.corner[1]);
				if (dot(unit(over - e.along * dot(over, e.along)), e.inward) > 0.5
					|| -dot(unit(over - f.along * dot(over, f.along)), f.inward) > 0.5
					|| dot(e.inward, f.inward) > 0.3
					|| (!solid[e.triangle] && !solid[f.triangle])) {
					continue;
				}
			}
			e.closed.push_back(p.on_first);
			f.closed.push_back(p.on_second);
			if (!is_open) {
				continue;
			}

			const bool take_first = solid[e.triangle] != solid[f.triangle] ? solid[e.triangle] > solid[f.triangle]
				: e.length >= f.length;
			const uint32_t beside = take_first ? e.triangle : f.triangle;
			for (const auto& k : { std::array{ 0, 1, 2 }, std::array{ 0, 2, 3 } })
			{
				const vec &a = p.corner[k[0]], &b = p.corner[k[1]], &c = p.corner[k[2]];
				if (length(cross(b - a, c - a)) > 1e-3) {
					out.push_back({ beside, { a, b, c } });
				}
			}
		}
	}
}
