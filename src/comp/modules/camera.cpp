#include "std_include.hpp"
#include "camera.hpp"

#include <unordered_map>

#include "ignition_inject.hpp"
#include "../game/normals.hpp"
#include "../settings.hpp"
#include "shared/globals.hpp"

namespace comp::camera
{
	namespace
	{
		constexpr uint32_t g_cars = 0x005C222Cu, g_cameras = 0x005C2224u, g_player = 0x0049ECBCu;
		constexpr uint32_t CAR_SIZE = 0x4858u, CAMERA_SIZE = 200u;
		constexpr uint32_t g_twoPlayers = 0x0053A2A8u, g_oneScreen = 0x0053A178u;
		constexpr uint32_t g_sinceFinish = 0x00536BA0u;     // ticks; from 120 the game shows the track from fixed places, which Tab changes
			constexpr uint8_t KEY_TAB = 0x0F, KEY_ALT = 0x38, KEY_ALT_GR = 0xB8;
		constexpr double PI = 3.1415926535898;

		template <typename T>
		T& at(const uint32_t address) { return *reinterpret_cast<T*>(game::rebase(address)); }

		// Where the camera is, seen from the car, and how far it looks down. In the order of the setting, without the original.
		struct rig { double back, up, tilt; };
		constexpr rig RIGS[] = { { 205, 214, 28.9 }, { 150, 100, 15 } };

		constexpr double PIVOT = 35;                        // above the car: what has to stay in sight
		constexpr double STRETCH = 35, FULL_SPEED = 900;    // further back when fast; units a second
		constexpr double GAP = 14, LOWEST = 30;             // to a wall, and above the ground
		constexpr double LEAST_UP = 62;                     // in the lowest tunnels
		constexpr double CELL = 256;

		struct vec { double x, y, z; };
		vec operator+(const vec& a, const vec& b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
		vec operator-(const vec& a, const vec& b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
		vec operator*(const vec& a, const double s) { return { a.x * s, a.y * s, a.z * s }; }
		double dot(const vec& a, const vec& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
		vec cross(const vec& a, const vec& b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }

		// The track and the land around it, without the things on it: a camera that dodges every tree is no good.
		class walls
		{
		public:
			void build()
			{
				m_corners.clear();
				m_cells.clear();
				game::for_each_placed_object([&](const game::ign_object* o)
				{
					const auto* mesh = o->mesh;
					if (!mesh || !game::object_is_ground(o) || mesh->vertex_count <= 0 || mesh->vertex_count > 0x4000
						|| mesh->face_count <= 0 || mesh->face_count > 0x4000) {
						return;
					}
					std::vector<game::normals::point> corners;
					std::vector<uint8_t> solid;
					std::vector<int32_t> faces;
					game::normals::append_corners(mesh, { o->pos_x, o->pos_y, o->pos_z }, corners, &solid, &faces);
					const auto* props = ignition_inject::track_props().find(mesh);
					for (size_t t = 0; t < solid.size(); ++t) {
						if (solid[t] == 2 && !(props && std::ranges::find(props->faces, static_cast<uint16_t>(faces[t])) != props->faces.end())) {
							add(&corners[t * 3]);
						}
					}
				});
			}

			// How much of the way from `a` to `b` is free, 1 for all.
			double free(const vec& a, const vec& b) const
			{
				double nearest = 1.0;
				const vec d = b - a;
				each_cell(std::min(a.x, b.x), std::max(a.x, b.x), std::min(a.z, b.z), std::max(a.z, b.z), [&](const uint64_t cell)
				{
					const auto found = m_cells.find(cell);
					if (found == m_cells.end()) {
						return;
					}
					for (const uint32_t t : found->second)
					{
						const vec &p = m_corners[t], e1 = m_corners[t + 1] - p, e2 = m_corners[t + 2] - p;
						const vec h = cross(d, e2);
						const double det = dot(e1, h);
						if (std::fabs(det) < 1e-6) {
							continue;
						}
						const vec s = a - p, q = cross(s, e1);
						const double u = dot(s, h) / det, v = dot(d, q) / det, w = dot(e2, q) / det;
						if (u >= 0 && v >= 0 && u + v <= 1 && w > 0 && w < nearest) {
							nearest = w;
						}
					}
				});
				return nearest;
			}

			// The height of what lies below.
			std::optional<double> below(const vec& p, const double reach) const
			{
				const double share = free(p, { p.x, p.y - reach, p.z });
				return share < 1.0 ? std::optional(p.y - reach * share) : std::nullopt;
			}

		private:
			template <typename F>
			static void each_cell(const double x0, const double x1, const double z0, const double z1, F&& f)
			{
				for (auto x = static_cast<int32_t>(std::floor(x0 / CELL)); x <= static_cast<int32_t>(std::floor(x1 / CELL)); ++x) {
					for (auto z = static_cast<int32_t>(std::floor(z0 / CELL)); z <= static_cast<int32_t>(std::floor(z1 / CELL)); ++z) {
						f(static_cast<uint64_t>(static_cast<uint32_t>(x)) << 32 | static_cast<uint32_t>(z));
					}
				}
			}

			void add(const game::normals::point* c)
			{
				const auto first = static_cast<uint32_t>(m_corners.size());
				double low[2]{ 1e30, 1e30 }, high[2]{ -1e30, -1e30 };
				for (int i = 0; i < 3; ++i) {
					const vec p{ static_cast<double>(c[i].x), static_cast<double>(c[i].y), static_cast<double>(c[i].z) };
					m_corners.push_back(p);
					low[0] = std::min(low[0], p.x); high[0] = std::max(high[0], p.x);
					low[1] = std::min(low[1], p.z); high[1] = std::max(high[1], p.z);
				}
				each_cell(low[0], high[0], low[1], high[1], [&](const uint64_t cell) { m_cells[cell].push_back(first); });
			}

			std::vector<vec> m_corners;
			std::unordered_map<uint64_t, std::vector<uint32_t>> m_cells;
		};

		walls s_walls;
		uint32_t s_walls_level = 0;
		bool s_tab = false;

		struct
		{
			bool known = false;
			vec car{}, shown{};
			vec left_over{};                // from where it was when it starts to follow again
			double heading = 0, height = 0, slope = 0, speed = 0, room = 1;
			double headroom = 1e3, lift = 0; // under bridges and roofs, and above the ground
			rig from{};                     // eased from one view to the other
			int which = -1;
			bool back = false, fell = false;
			double pitch = 0, yaw = 0;
		} s;

		double short_way(const double angle) { return std::remainder(angle, 2 * PI); }
		// The share of the way to go in this time, whatever the frame rate.
		double ease(const double seconds, const double constant) { return 1.0 - std::exp(-seconds / constant); }
		double tenths(const double radians) { return radians * 1800.0 / PI; }
	}

	view follow(const subject& car, const int which, const double seconds)
	{
		if (std::exchange(s_walls_level, ignition_inject::s_level) != ignition_inject::s_level)
		{
			s_walls.build();
			s.known = false;
		}

		const vec now{ car.at[0], car.at[1], car.at[2] };
		const vec step = now - s.car;
		const bool starts = !s.known || dot(step, step) > 300.0 * 300.0 || s.which < 0;
		const double dt = std::clamp(seconds, 0.0, 0.1);
		const rig& to = RIGS[std::clamp(which, 0, static_cast<int>(std::size(RIGS)) - 1)];

		// How steep the road is, from the ground before and behind the car.
		const auto slope_here = [&]() -> std::optional<double>
		{
			const vec ahead{ std::cos(car.heading) * 70, 60, std::sin(car.heading) * 70 };
			const auto front = s_walls.below(now + ahead, 160), rear = s_walls.below({ now.x - ahead.x, now.y + ahead.y, now.z - ahead.z }, 160);
			if (!front || !rear) {
				return std::nullopt;
			}
			return std::clamp(std::atan2(*front - *rear, 140.0), -0.6, 0.6);
		};

		if (starts)
		{
			s = {};
			s.known = true;
			s.heading = car.heading;
			s.height = now.y;
			s.slope = slope_here().value_or(0.0);
			s.from = to;
		}
		s.which = which;

		if (car.falls && !starts)
		{
			// Stays where it is and turns to the car.
			const vec d = now - s.shown;
			const double flat = std::max(1.0, std::hypot(d.x, d.z));
			s.pitch += (std::clamp(tenths(std::atan2(-d.y, flat)), -300.0, 850.0) - s.pitch) * ease(dt, 0.15);
			if (flat > 40.0) {
				s.yaw += std::remainder(900.0 - tenths(std::atan2(d.z, d.x)) - s.yaw, 3600.0) * ease(dt, 0.15);
			}
			s.car = now;
			s.fell = true;
		}
		else
		{
			const double turn = short_way(car.heading - s.heading) * ease(dt, 0.18), most = 4.2 * dt;
			s.heading = short_way(s.heading + std::clamp(turn, -most, most));
			s.height = std::clamp(s.height + (now.y - s.height) * ease(dt, 0.09), now.y - 60.0, now.y + 60.0);
			s.slope += (slope_here().value_or(s.slope * 0.5) - s.slope) * ease(dt, 0.35);
			if (dt > 0.0 && !starts) {
				s.speed += (std::hypot(step.x, step.z) / dt - s.speed) * ease(dt, 0.6);
			}
			for (const auto p : { &rig::back, &rig::up, &rig::tilt }) {
				s.from.*p += (to.*p - s.from.*p) * ease(dt, 0.12);
			}

			// It goes along with half of the slope: the road ahead stays in view uphill, and the car does downhill.
			const double lean = s.slope * 0.5 * (car.looks_back ? -1.0 : 1.0);
			const double back = s.from.back + STRETCH * std::min(s.speed / FULL_SPEED, 1.0);
			const double facing = s.heading + (car.looks_back ? PI : 0.0);
			const vec dir{ std::cos(facing), 0, std::sin(facing) }, side{ -dir.z, 0, dir.x };
			const vec pivot{ now.x, s.height + PIVOT, now.z };
			const bool cut = starts || s.back != car.looks_back;
			s.back = car.looks_back;

			// Under a bridge or in a tunnel it comes down, already when the car gets there, and goes back up afterwards.
			double headroom = s.from.up;
			for (const double x : { 0.0, 0.35, 0.7, 1.0 })
			{
				const double rise = std::tan(lean) * back * x, top = s.from.up - PIVOT + GAP;
				const vec from = pivot - dir * (back * x) - vec{ 0, rise, 0 };
				if (x > 0.0 && s_walls.free(pivot, from) < 1.0) {
					break;
				}
				if (const double share = s_walls.free(from, { from.x, from.y + top, from.z }); share < 1.0) {
					headroom = std::min(headroom, PIVOT + top * share - GAP);
				}
			}
			s.headroom = std::min(s.headroom, s.from.up);
			s.headroom += (std::max(headroom, LEAST_UP) - s.headroom) * (cut ? 1.0 : ease(dt, headroom < s.headroom ? 0.09 : 0.45));
			const double rig_up = s.headroom, tilt = s.from.tilt * (0.3 + 0.7 * rig_up / s.from.up);

			const double away = back * std::cos(lean) + rig_up * std::sin(lean), up = rig_up * std::cos(lean) - back * std::sin(lean);
			const vec want = vec{ now.x, s.height + std::max(up, 60.0), now.z } - dir * away;

			// Closer where something is in the way: at once towards the car, slowly back out.
			const double length = std::sqrt(dot(want - pivot, want - pivot));
			double room = 1.0;
			for (const double x : { -16.0, 0.0, 16.0 }) {
				room = std::min(room, s_walls.free(pivot, want + side * x + (want - pivot) * (GAP / length)));
			}
			room = std::clamp(room * (length + GAP) / length - (room < 1.0 ? GAP / length : 0.0), 0.2, 1.0);
			s.room += (room - s.room) * (cut ? 1.0 : ease(dt, room < s.room ? 0.04 : 0.5));

			vec eye = pivot + (want - pivot) * s.room;
			if (s.fell && !starts) {
				s.left_over = s.shown - eye;
			}
			s.fell = false;
			s.left_over = s.left_over * (1.0 - ease(dt, 0.2));
			eye = eye + s.left_over;
			const auto ground = s_walls.below(eye, LOWEST);
			s.lift += ((ground ? *ground + LOWEST - eye.y : 0.0) - s.lift) * (cut ? 1.0 : ease(dt, 0.08));
			eye.y += s.lift;

			s.car = now;
			s.shown = eye;
			s.pitch = tilt * 10.0 - tenths(lean);
			s.yaw = 900.0 - tenths(facing);
		}

		return { { s.shown.x, s.shown.y, s.shown.z }, s.pitch, s.yaw - std::floor(s.yaw / 3600.0) * 3600.0 };
	}

	void place(const double ticks)
	{
		auto* cars = at<uint8_t*>(g_cars);
		auto* cameras = at<uint8_t*>(g_cameras);
		if (!cars || !cameras) {
			return;
		}
		const int32_t player = at<int32_t>(g_player);
		const auto* c = cars + player * CAR_SIZE;
		const auto is_set = [&](const uint32_t offset) { return *reinterpret_cast<const int32_t*>(c + offset) != 0; };
		const bool finished = is_set(0x52C), split = at<int32_t>(g_twoPlayers) == 1 && at<int32_t>(g_oneScreen) == 0;

		auto& option = settings::get(settings::camera);
		const auto* keys = reinterpret_cast<const uint8_t*>(game::rebase(game::ADDR_keysDown));
		const bool tab = keys[KEY_TAB] && !keys[KEY_ALT] && !keys[KEY_ALT_GR];
		if (tab && !s_tab && !finished && !split && !shared::globals::imgui_menu_open)
		{
			option.value = static_cast<float>((static_cast<int>(option.value) + 1) % (std::size(RIGS) + 1));
			settings::edited(option);
		}
		s_tab = keys[KEY_TAB] != 0;

		const int which = static_cast<int>(option.value) - 1;
		if (which < 0 || split || (finished && at<double>(g_sinceFinish) >= 120.0)) {
			s.known = false;
			return;
		}

		const auto* p = reinterpret_cast<const double*>(c);
		const auto v = follow({ { p[0], p[1], p[2] }, p[0xF8 / 8], is_set(0x5A8), is_set(0x358) || is_set(0x35C) || is_set(0x360) }, which, ticks / 36.0);

		// The game adds up three parts for the tilt: 6 while the car falls, 8 is always 42 degrees, 9 follows road and height.
		const double pitch = v.pitch * PI / 1800.0, yaw = v.yaw * PI / 1800.0;
		auto* cam = reinterpret_cast<double*>(cameras + player * CAMERA_SIZE);
		const double eye_back = cam[12];    // it sees from this far behind the place it names, see build_view
		cam[15] = cam[18] = v.at[0] + eye_back * std::cos(pitch) * std::sin(yaw);
		cam[0] = v.at[1] - eye_back * std::sin(pitch);
		cam[17] = cam[20] = v.at[2] + eye_back * std::cos(pitch) * std::cos(yaw);
		cam[6] = v.pitch;
		cam[8] = cam[9] = 0.0;
		cam[13] = cam[14] = v.yaw;
	}
}
