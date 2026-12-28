#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

#include "structs.hpp"

// The game's own weather. Three of its seven levels have some, each between two points of the lap (0x004336F0): rain with
// lightning in Canada, snow in Austria, and in the USA only the sound of wind.
namespace comp::game::weather
{
	constexpr uint32_t ADDR_g_level = 0x0053A1E4u;
	constexpr uint32_t ADDR_g_weather = 0x0053A9C4u;             // what this level has, see kind
	constexpr uint32_t ADDR_g_inside = 0x0053A150u;              // whether each of the two players is where the weather is
	constexpr uint32_t ADDR_FindWeather = 0x004336F0u;           // sets that for one of them:
	constexpr uint32_t ADDR_g_player = 0x0050F7E0u;
	constexpr uint32_t ADDR_g_cars = 0x005C222Cu;
	constexpr uint32_t CAR_SIZE = 0x4858u, CAR_LAP_POINT = 0x368u;
	constexpr uint32_t ADDR_g_lapPoints = 0x0050FA18u;
	constexpr uint32_t ADDR_g_drops[2] = { 0x0054AE68u, 0x0054AE64u };   // each player's mesh of rain or snow

	// Running effects: 200 records. One of kind 6 is a bolt of lightning, its age counts drawn steps.
	constexpr uint32_t ADDR_g_effects = 0x005C2280u;
	constexpr int32_t EFFECTS = 200, EFFECT_WORDS = 25, EFFECT_LIGHTNING = 6;
	constexpr uint32_t ADDR_boltMesh = 0x00484740u;

	enum class kind : int32_t { none, rain, snow, wind };

	constexpr int32_t LEVELS = 7;
	constexpr const char* LEVEL_NAMES[LEVELS] = { "canada", "usa", "caribbean", "brazil", "austria", "iceland", "japan" };

	template <typename T>
	T value(const uint32_t address) { return *reinterpret_cast<const T*>(rebase(address)); }

	inline int32_t level()
	{
		const auto n = value<int32_t>(ADDR_g_level);
		return n >= 0 && n < LEVELS ? n : -1;
	}

	inline kind of_level()
	{
		const auto k = value<int32_t>(ADDR_g_weather);
		return k >= 0 && k <= 3 ? static_cast<kind>(k) : kind::none;
	}

	// How far round the first player is, 0 to 1. Counted backwards when the lap is driven the other way.
	inline float lap_fraction()
	{
		const auto* cars = value<const uint8_t*>(ADDR_g_cars);
		const auto points = value<int32_t>(ADDR_g_lapPoints);
		if (!cars || points <= 0) {
			return 0.0f;
		}
		const auto at = std::abs(*reinterpret_cast<const int32_t*>(cars + CAR_LAP_POINT));
		return std::clamp(static_cast<float>(at) / static_cast<float>(points), 0.0f, 1.0f);
	}

	// Rain for the levels that have none, made the way the game makes Canada's (0x00433900): fifty streaks strewn over a square of
	// 1000 units and 800 high, the same again above them, and three by three of those squares about the camera.
	namespace own_rain
	{
		constexpr int32_t STREAKS = 50, SQUARE = 1000, HEIGHT = 800, STEP = 10;
		constexpr float FALL = 25.0f * 36.0f;      // units per second
		inline std::array<int32_t, 2 + STREAKS * (12 + 12)> words;

		inline const ign_mesh* mesh() { return reinterpret_cast<const ign_mesh*>(words.data()); }

		// As many streaks as `share` of all of them, in steps, since each number of them is another shape to Remix.
		inline const ign_mesh* fill(const float share)
		{
			const int32_t n = std::clamp(static_cast<int32_t>(share * STREAKS) / STEP * STEP, 0, STREAKS);
			if (n * 4 == words[0]) {
				return mesh();
			}
			words[0] = n * 4;
			words[1] = n * 2;
			uint32_t seed = 12345;
			const auto random = [&](const int32_t below) {
				seed = seed * 1103515245u + 12345u;
				return static_cast<int32_t>((seed >> 16) % static_cast<uint32_t>(below));
			};
			int32_t* w = words.data() + 2;
			for (int32_t i = 0; i < n; ++i)
			{
				const int32_t x = random(SQUARE), y = -random(HEIGHT), z = random(SQUARE);
				for (const int32_t up : { 0, HEIGHT }) {
					for (const int32_t v : { x, y - up, z, x + 4, y - up + 60, z }) {
						*w++ = v;
					}
				}
			}
			for (int32_t i = 0; i < n * 2; ++i) {
				for (const int32_t v : { 0x0D, i * 2, i * 2 + 1, 0x7700, 0x7B00, value<int32_t>(0x0050F194u) }) {
					*w++ = v;
				}
			}
			return mesh();
		}
	}

	// The mesh of falling rain or snow. The game rewrites it as it grows and moves nine copies of it past the camera.
	inline bool is_drops(const ign_mesh* mesh)
	{
		if (mesh == own_rain::mesh()) {
			return true;
		}
		const auto k = of_level();
		return mesh && (k == kind::rain || k == kind::snow)
			&& (mesh == value<const ign_mesh*>(ADDR_g_drops[0]) || mesh == value<const ign_mesh*>(ADDR_g_drops[1]));
	}

	inline bool is_bolt(const ign_mesh* mesh) { return mesh == reinterpret_cast<const ign_mesh*>(rebase(ADDR_boltMesh)); }

	// Rain is lines, which nothing can be traced against: each becomes two thin crossed strips. y up, in the mesh's own space.
	// Returns the colour's index in the palette.
	template <typename vertex>
	int32_t build_rain(const ign_mesh* mesh, std::vector<vertex>& out)
	{
		constexpr float HALF_WIDTH = 0.35f;
		constexpr uint32_t OP_LINE = 0x0D;
		struct line { int32_t opcode, a, b, opacity_a, opacity_b, colour; };

		int32_t colour = 0;
		const auto* v = mesh_vertices(mesh);
		const auto* f = static_cast<const line*>(mesh_faces(mesh));
		for (int32_t i = 0; i < mesh->face_count && (static_cast<uint32_t>(f[i].opcode) & 0xFFu) == OP_LINE; ++i)
		{
			if (f[i].a < 0 || f[i].b < 0 || f[i].a >= mesh->vertex_count || f[i].b >= mesh->vertex_count) {
				continue;
			}
			colour = f[i].colour;
			const auto &p = v[f[i].a], &q = v[f[i].b];
			for (int side = 0; side < 2; ++side)
			{
				const float dx = side ? 0.0f : HALF_WIDTH, dz = side ? HALF_WIDTH : 0.0f;
				const auto corner = [&](const auto& at, const float s) {
					vertex c{};
					c.x = static_cast<float>(at.x) + s * dx; c.y = static_cast<float>(-at.y); c.z = static_cast<float>(at.z) + s * dz;
					c.nx = side ? 1.0f : 0.0f; c.nz = side ? 0.0f : 1.0f;
					return c;
				};
				const vertex a = corner(p, -1.0f), b = corner(p, 1.0f), c = corner(q, 1.0f), d = corner(q, -1.0f);
				for (const auto& e : { a, b, c, a, c, d }) {
					out.push_back(e);
				}
			}
		}
		return colour;
	}

	// Calls f(x, y, z) for every bolt that has struck since the last call, in world space.
	template <typename Function>
	void for_each_new_bolt(Function&& f)
	{
		static int32_t last[EFFECTS];             // 0: no bolt here, else its age + 1
		const auto* e = reinterpret_cast<const int32_t*>(rebase(ADDR_g_effects));
		for (int32_t i = 0; i < EFFECTS; ++i, e += EFFECT_WORDS)
		{
			const int32_t now = e[0] == EFFECT_LIGHTNING ? e[5] + 1 : 0;
			if (now && (!last[i] || now < last[i])) {
				f(static_cast<float>(e[1] / 1024), static_cast<float>(e[2] / 1024), static_cast<float>(e[3] / 1024));
			}
			last[i] = now;
		}
	}
}
