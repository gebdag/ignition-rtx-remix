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
//
// Before that it fills the narrow holes that such edges close around, which may be of any shape. Last,
// where a surface ends just short of another one, as a pavement does at a house, a skirt hangs from its
// edge: that hides the slit from above without joining the two.
namespace comp::game::seams
{
	inline constexpr double WIDEST = 20.0;           // units; a car is about 100 long
	inline constexpr double LENGTH_TO_WIDTH = 3.0;   // of the edges on both sides
	inline constexpr double PARALLEL = 0.9;          // cosine
	inline constexpr double HOLE_WIDTH = 45.0;       // its area by half its outline
	inline constexpr double HOLE_OUTLINE = 2400.0;
	inline constexpr size_t HOLE_CORNERS = 16;
	inline constexpr double NEARLY = 6.0;            // corners this close count as one on the way round a hole
	inline constexpr double SKIRT_REACH = 40.0;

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

	// The point of a triangle that is nearest to p.
	inline vec nearest(const vec& p, const vec& a, const vec& b, const vec& c)
	{
		const vec ab = b - a, ac = c - a, ap = p - a;
		const double d1 = dot(ab, ap), d2 = dot(ac, ap);
		if (d1 <= 0.0 && d2 <= 0.0) return a;
		const vec bp = p - b;
		const double d3 = dot(ab, bp), d4 = dot(ac, bp);
		if (d3 >= 0.0 && d4 <= d3) return b;
		const double vc = d1 * d4 - d3 * d2;
		if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0) return a + ab * (d1 / (d1 - d3));
		const vec cp = p - c;
		const double d5 = dot(ab, cp), d6 = dot(ac, cp);
		if (d6 >= 0.0 && d5 <= d6) return c;
		const double vb = d5 * d2 - d1 * d6;
		if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0) return a + ac * (d2 / (d2 - d6));
		const double va = d3 * d6 - d5 * d4;
		if (va <= 0.0 && d4 - d3 >= 0.0 && d5 - d6 >= 0.0) return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
		const double all = va + vb + vc;
		return all > 0.0 ? a + ab * (vb / all) + ac * (vc / all) : a;
	}

	// Cuts an outline into triangles, three numbers each. Empty when it crosses itself.
	inline std::vector<std::array<int, 3>> cut(const std::vector<vec>& outline, const vec& normal)
	{
		std::vector<std::array<int, 3>> out;
		std::vector<int> left(outline.size());
		for (size_t i = 0; i < left.size(); ++i) left[i] = static_cast<int>(i);
		const auto turn = [&](const vec& a, const vec& b, const vec& c) { return dot(cross(b - a, c - a), normal); };
		while (left.size() > 2)
		{
			// the best shaped corner that has nothing of the rest in it
			double best = 0.0;
			size_t at = left.size();
			for (size_t i = 0; i < left.size(); ++i)
			{
				const size_t n = left.size(), before = (i + n - 1) % n, after = (i + 1) % n;
				const vec &a = outline[left[before]], &b = outline[left[i]], &c = outline[left[after]];
				const double area = turn(a, b, c), longest = (std::max)({ length(b - a), length(c - b), length(a - c) });
				if (area < -1e-6) {
					continue;
				}
				bool empty = true;
				for (size_t j = 0; j < n && empty; ++j) {
					if (j != before && j != i && j != after) {
						const vec& p = outline[left[j]];
						empty = !(turn(a, b, p) >= 0.0 && turn(b, c, p) >= 0.0 && turn(c, a, p) > 1e-6);
					}
				}
				const double shape = area / (longest * longest) + 1e-9;
				if (empty && shape > best) {
					best = shape;
					at = i;
				}
			}
			if (at == left.size()) {
				return {};
			}
			const size_t n = left.size();
			out.push_back({ left[(at + n - 1) % n], left[at], left[(at + 1) % n] });
			left.erase(left.begin() + static_cast<std::ptrdiff_t>(at));
		}
		return out;
	}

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
		std::unordered_map<key, std::array<int32_t, 2>, key_hash> sides;      // how often in this direction, and a triangle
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
				auto& side = sides[key{ p[k], p[(k + 1) % 3] }];
				if (!side[0]++ || solid[t] > solid[side[1]]) {
					side[1] = static_cast<int32_t>(t);
				}
			}
		}

		// Every edge without a triangle on its other side, the way round that such a triangle would have it.
		struct rim { int32_t to; int32_t triangle; double length; bool used; };
		std::vector<std::vector<rim>> rims(points.size());
		std::vector<key> order;
		for (const auto& [k, side] : sides) {
			if (!sides.contains(key{ k.b, k.a })) {
				order.push_back({ k.b, k.a });
			}
		}
		std::sort(order.begin(), order.end(), [](const key& a, const key& b) { return a.a != b.a ? a.a < b.a : a.b < b.b; });
		for (const auto& k : order) {
			rims[static_cast<size_t>(k.a)].push_back({ static_cast<int32_t>(k.b), sides[key{ k.b, k.a }][1], length(points[static_cast<size_t>(k.b)] - points[static_cast<size_t>(k.a)]), false });
		}
		for (size_t i = 0; i < points.size(); ++i) {
			for (size_t j = 0; j < points.size() && !rims[i].empty(); ++j) {
				if (i != j && !rims[j].empty() && fabs(points[i].x - points[j].x) <= NEARLY && fabs(points[i].z - points[j].z) <= NEARLY
					&& length(points[i] - points[j]) <= NEARLY
					&& std::none_of(rims[i].begin(), rims[i].end(), [&](const rim& r) { return r.to == static_cast<int32_t>(j); })) {
					rims[i].push_back({ static_cast<int32_t>(j), -1, length(points[i] - points[j]), false });
				}
			}
		}
		const auto inward_of = [&](const uint32_t t, const vec& a, const vec& b)
		{
			const vec along = unit(b - a);
			vec best{};
			double most = 0.0;
			for (int k = 0; k < 3; ++k) {
				const vec o = points[number(corners[t * 3 + k])] - a, side = o - along * dot(o, along);
				if (length(side) > most) {
					most = length(side);
					best = unit(side);
				}
			}
			return best;
		};

		std::unordered_map<key, bool, key_hash> filled;
		for (const auto& first : order)
		{
			const auto start = static_cast<int32_t>(first.a), next = static_cast<int32_t>(first.b);
			const auto find_rim = [&](const int32_t from, const int32_t to) {
				return std::find_if(rims[from].begin(), rims[from].end(), [&](const rim& r) { return r.to == to; });
			};
			const auto begin = find_rim(start, next);
			if (begin->used) {
				continue;
			}

			// the shortest way back
			struct step { double length; int32_t before; size_t count; bool done; };
			std::unordered_map<int32_t, step> reached{ { next, { begin->length, start, 2, false } } };
			while (!reached.contains(start) || !reached[start].done)
			{
				int32_t at = -1;
				double least = HOLE_OUTLINE;
				for (const auto& [p, s] : reached) {
					if (!s.done && (s.length < least || (s.length == least && p < at))) {
						at = p;
						least = s.length;
					}
				}
				if (at < 0) {
					break;
				}
				auto& here = reached[at];
				here.done = true;
				const step from = here;
				if (at == start || from.count >= HOLE_CORNERS + 1) {
					continue;
				}
				for (const auto& r : rims[at])
				{
					if (r.used) {
						continue;
					}
					const double way = from.length + r.length;
					const auto it = reached.find(r.to);
					if (it == reached.end() || (!it->second.done && way < it->second.length)) {
						reached[r.to] = { way, at, from.count + 1, false };
					}
				}
			}
			const auto back = reached.find(start);
			if (back == reached.end() || !back->second.done) {
				continue;
			}
			std::vector<int32_t> loop;
			for (int32_t p = back->second.before; p != start; p = reached[p].before) {
				loop.push_back(p);
			}
			loop.push_back(start);
			std::reverse(loop.begin(), loop.end());
			if (loop.size() < 3 || loop.size() > HOLE_CORNERS) {
				continue;
			}

			std::vector<vec> outline;
			for (const int32_t p : loop) outline.push_back(points[p]);
			vec area{};
			for (size_t i = 1; i + 1 < outline.size(); ++i) {
				area = area + cross(outline[i] - outline[0], outline[i + 1] - outline[0]) * 0.5;
			}
			if (length(area) > HOLE_WIDTH * back->second.length * 0.5) {
				continue;
			}
			const auto pieces = length(area) > 1e-3 ? cut(outline, unit(area)) : std::vector<std::array<int, 3>>{};
			if (pieces.empty()) {
				continue;
			}

			// It has to carry on what is around it, and not cover the back of a loose board.
			std::vector<int32_t> next_to(pieces.size(), -1);
			double onward = 0.0, folded = 0.0, longest = 0.0;
			int32_t beside = -1;
			for (size_t i = 0; i < pieces.size(); ++i)
			{
				double most = 0.0;
				for (int k = 0; k < 3; ++k)
				{
					const int a = pieces[i][k], b = pieces[i][(k + 1) % 3];
					if (b != (a + 1) % static_cast<int>(loop.size())) {
						continue;
					}
					const auto r = find_rim(loop[a], loop[b]);
					if (r->triangle < 0) {
						continue;
					}
					const vec along = unit(outline[b] - outline[a]), o = outline[pieces[i][(k + 2) % 3]] - outline[a];
					const vec mine = o - along * dot(o, along);
					(dot(unit(mine), inward_of(static_cast<uint32_t>(r->triangle), outline[a], outline[b])) > 0.5 ? folded : onward) += r->length;
					if (!solid[r->triangle]) {
						continue;
					}
					const double worth = r->length * solid[r->triangle];
					if (worth > most) {
						most = worth;
						next_to[i] = r->triangle;
					}
					if (worth > longest) {
						longest = worth;
						beside = r->triangle;
					}
				}
			}
			if (beside < 0 || folded > 0.25 * onward) {
				continue;
			}
			for (size_t i = 0; i < loop.size(); ++i) {
				const int32_t a = loop[i], b = loop[(i + 1) % loop.size()];
				if (find_rim(a, b)->triangle < 0) {
					continue;
				}
				find_rim(a, b)->used = true;
				filled[key{ (std::min)(a, b), (std::max)(a, b) }] = true;
			}
			for (size_t i = 0; i < pieces.size(); ++i) {
				out.push_back({ static_cast<uint32_t>(next_to[i] < 0 ? beside : next_to[i]),
					{ outline[pieces[i][0]], outline[pieces[i][1]], outline[pieces[i][2]] } });
			}
		}

		std::erase_if(edges, [&](const edge& e) { 
			return sides.contains(key{ e.from, e.to }) == sides.contains(key{ e.to, e.from }) || filled.contains(key{ e.from, e.to });
		});
		for (auto& e : edges)
		{
			const auto side = sides.find(key{ e.from, e.to });
			e.triangle = static_cast<uint32_t>((side != sides.end() ? side : sides.find(key{ e.to, e.from }))->second[1]);
			e.a = points[e.from];
			e.b = points[e.to];
			e.length = length(e.b - e.a);
			e.along = unit(e.b - e.a);
			e.inward = inward_of(e.triangle, e.a, e.b);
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

		struct box { vec low, high; };
		std::vector<box> boxes(corners.size() / 3);
		const auto corner = [&](const size_t i) {
			return vec{ static_cast<double>(corners[i].x), static_cast<double>(corners[i].y), static_cast<double>(corners[i].z) };
		};
		for (size_t t = 0; t < boxes.size(); ++t)
		{
			const vec a = corner(t * 3), b = corner(t * 3 + 1), c = corner(t * 3 + 2);
			boxes[t] = { { (std::min)({ a.x, b.x, c.x }), (std::min)({ a.y, b.y, c.y }), (std::min)({ a.z, b.z, c.z }) },
				{ (std::max)({ a.x, b.x, c.x }), (std::max)({ a.y, b.y, c.y }), (std::max)({ a.z, b.z, c.z }) } };
		}
		for (const auto& e : edges)
		{
			double done = 0.0;
			for (const auto& c : e.closed) done += c[1] - c[0];
			if (done > 0.95 * e.length || fabs(e.along.y) > 0.7 || e.inward.y < -0.5) {
				continue;                                    // the last is the top of a wall
			}
			double gap = 0.0;
			int32_t other = -1;
			const vec from = e.low - vec{ SKIRT_REACH, SKIRT_REACH, SKIRT_REACH }, to = e.high + vec{ SKIRT_REACH, SKIRT_REACH, SKIRT_REACH };
			std::array<double, 5> closest;
			closest.fill(SKIRT_REACH);
			std::array<int32_t, 5> which;
			which.fill(-1);
			for (uint32_t t = 0; t < boxes.size(); ++t)
			{
				const auto& b = boxes[t];
				if (b.low.x > to.x || b.high.x < from.x || b.low.z > to.z || b.high.z < from.z || b.low.y > to.y || b.high.y < from.y || t == e.triangle) {
					continue;
				}
				const vec p = corner(t * 3), q = corner(t * 3 + 1), r = corner(t * 3 + 2);
				for (size_t k = 0; k < closest.size(); ++k)
				{
					const vec at = e.a + (e.b - e.a) * ((static_cast<double>(k) + 0.5) / static_cast<double>(closest.size()));
					const vec way = nearest(at, p, q, r) - at;
					const double d = length(way);
					if (d < closest[k] && (d < 0.05 || dot(way, e.inward) < 0.3 * d)) {
						closest[k] = d;
						which[k] = static_cast<int32_t>(t);
					}
				}
			}
			for (size_t k = 0; k < closest.size(); ++k) {
				if (which[k] >= 0 && closest[k] > (std::max)(gap, 0.05)) {
					gap = closest[k];
					other = which[k];
				}
			}
			const int32_t beside = solid[e.triangle] ? static_cast<int32_t>(e.triangle) : other;
			if (other < 0 || !solid[beside]) {
				continue;
			}
			const vec down{ 0.0, -(gap * 1.5 + 4.0), 0.0 };
			out.push_back({ static_cast<uint32_t>(beside), { e.a, e.b, e.b + down } });
			out.push_back({ static_cast<uint32_t>(beside), { e.a, e.b + down, e.a + down } });
		}
	}
}
