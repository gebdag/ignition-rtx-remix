#include "std_include.hpp"
#include "smooth_motion.hpp"

#include <unordered_map>

#include "camera.hpp"
#include "../game/game.hpp"
#include "../game/pacer.hpp"
#include "../settings.hpp"

namespace comp::smooth_motion
{
	namespace
	{
		// Calls inside the game's frame, 0x004116A0, and what they lead to.
		constexpr uint32_t CALL_CLOCK = 0x004117F9u, CLOCK = 0x0041D450u;           // double (): ticks since the last frame
		constexpr uint32_t CALL_PHYSICS = 0x00411A46u, PHYSICS = 0x0041ECE0u;       // (double ticks)
		constexpr uint32_t CALL_CAMERA = 0x00411B22u, CAMERA = 0x0043BC00u;         // for the car in g_current
		constexpr uint32_t CALL_TICK = 0x00411BDFu, TICK = 0x00434490u;             // first in every tick
		constexpr uint32_t CALL_INPUT = 0x00411C4Au, INPUT = 0x0041D6E0u;           // for the car in g_current
		constexpr uint32_t CALL_ANIMATE = 0x00411D46u, ANIMATE = 0x00434900u;       // the track's moving objects, one tick
		constexpr uint32_t CALL_RENDER = 0x00411D9Eu, CALL_RENDER_PAUSED = 0x00411FD6u, RENDER = 0x00435E80u;   // (double ticks)

		constexpr uint32_t PLACE_CAR = 0x0043C900u, PLACE_CAR_END = 0x0043D338u;    // (car): moves its body, wheels and shadow
		constexpr uint32_t CAMERA_END = 0x0043C900u;
		constexpr uint32_t FTOL = 0x0045F900u;
		constexpr uint32_t MOVE_OBJECT = 0x0044B2A0u;       // (placement*)
		constexpr uint32_t PLACE_OBJECT = 0x0044B1F0u;      // (placement*): puts it into the world
		constexpr uint32_t CREATE_OBJECT = 0x0044B400u;     // (placement*, mesh*, ...)

		constexpr uint32_t g_now = 0x0049ED84u;             // ms
		constexpr uint32_t g_lastFrame = 0x005EAE20u;       // ticks
		constexpr uint32_t g_current = 0x0050F7E0u, g_carCount = 0x00600650u;
		constexpr uint32_t g_cars = 0x005C222Cu, CAR_SIZE = 0x4858u;
		constexpr uint32_t g_cameras = 0x005C2224u, CAMERA_SIZE = 200u;
		constexpr uint32_t g_players = 0x0053A228u, PLAYER_SIZE = 0x4Cu;
		constexpr uint32_t g_physicsRest = 0x00536B68u;     // time not simulated yet
		constexpr uint32_t g_tickRest = 0x00536BC0u, g_animateRest = 0x0054AE20u;

		constexpr double MS_PER_TICK = 1000.0 / 36.0;
		constexpr double PHYSICS_STEP = 0.5;
		constexpr int32_t MAX_CARS = 8;
		constexpr double PI = 3.1415926535898;

		// The camera follows its car by a share of the distance per call, and used to be called once per frame. Now it is
		// called for each of the 72 physics steps, and moves by as much as it did at 60 fps.
		constexpr double CAMERA_SHARE = 60.0 / 72.0;

		template <typename T>
		T& at(const uint32_t address) { return *reinterpret_cast<T*>(game::rebase(address)); }

		template <typename T>
		T& field(uint8_t* base, const uint32_t offset) { return *reinterpret_cast<T*>(base + offset); }

		uint8_t* car(const int32_t i) { return at<uint8_t*>(g_cars) + i * CAR_SIZE; }
		uint8_t* camera(const int32_t i) { return at<uint8_t*>(g_cameras) + i * CAMERA_SIZE; }
		int32_t cars() { return at<uint8_t*>(g_cars) && at<uint8_t*>(g_cameras) ? std::clamp(at<int32_t>(g_carCount), 0, MAX_CARS) : 0; }

		bool on() { return settings::on(settings::smooth_motion); }

		// ---- What is shown of a car: these are read by PLACE_CAR, the camera and the scene.

		struct car_field { uint32_t offset; double turn; };         // turn: a full turn in its unit, 0 for a length
		constexpr car_field CAR_FIELDS[] = {
			{ 0x00, 0 }, { 0x08, 0 }, { 0x10, 0 }, { 0x120, 0 },    // position, height of the ground
			{ 0xF8, 2 * PI }, { 0x108, 2 * PI }, { 0x110, 2 * PI }, // heading, slope
			{ 0xB0, 360 },                                          // front wheels
			{ 0x588, 3600 }, { 0x590, 3600 },                       // lean of the body; these two change with the ticks
		};
		constexpr size_t FIELDS = std::size(CAR_FIELDS), FIRST_TICK_FIELD = 8;
		using car_state = std::array<double, FIELDS>;
		using camera_state = std::array<double, CAMERA_SIZE / 8>;

		car_state s_car_before_step[MAX_CARS], s_car_before_tick[MAX_CARS];
		camera_state s_camera_before_step[MAX_CARS];
		double s_distance[MAX_CARS]{};            // of the camera, which the game cuts to whole units
		int32_t s_known_cars = 0, s_ticked_cars = 0;

		car_state read_car(const int32_t i)
		{
			car_state s;
			for (size_t f = 0; f < FIELDS; ++f) {
				s[f] = field<double>(car(i), CAR_FIELDS[f].offset);
			}
			return s;
		}

		void write_car(const int32_t i, const car_state& s)
		{
			for (size_t f = 0; f < FIELDS; ++f) {
				field<double>(car(i), CAR_FIELDS[f].offset) = s[f];
			}
		}

		// The short way round for angles.
		double between(const double a, const double b, const double share, const double turn)
		{
			double d = b - a;
			if (turn > 0.0) {
				d = std::remainder(d, turn);
			}
			return b - d * (1.0 - share);
		}

		bool jumped(const double* a, const double* b, const double furthest)
		{
			const double x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
			return !(x * x + y * y + z * z < furthest * furthest);
		}

		// Under the control of an animation of the game's (falling, sinking, being put back), which moves it in the ticks.
		bool out_of_physics(const int32_t i)
		{
			const auto* c = car(i);
			for (const uint32_t o : { 0x354u, 0x358u, 0x35Cu, 0x360u }) {
				if (*reinterpret_cast<const int32_t*>(c + o) != 0) {
					return true;
				}
			}
			return false;
		}

		// ---- The numbers the game cuts to whole units on their way into an object

		double s_cut[8]{};
		uint32_t s_cuts = 0;

		void __declspec(naked) hk_ftol()
		{
			__asm
			{
				push	ecx;
				mov		ecx, s_cuts;
				and		ecx, 7;
				fst		qword ptr [s_cut + ecx * 8];
				inc		s_cuts;
				pop		ecx;
				push	ebp;                                // the game's own, 0x0045F900
				mov		ebp, esp;
				sub		esp, 12;
				fnstcw	word ptr [ebp - 2];
				mov		ax, word ptr [ebp - 2];
				or		ah, 0Ch;
				mov		word ptr [ebp - 4], ax;
				fldcw	word ptr [ebp - 4];
				fistp	qword ptr [ebp - 12];
				fldcw	word ptr [ebp - 2];
				mov		eax, dword ptr [ebp - 12];
				mov		edx, dword ptr [ebp - 8];
				leave;
				ret;
			}
		}

		// Counters of whole ticks which the game adds each frame's time to: messages, lap times, the warning for the wrong way.
		// Above 36 fps a frame is less than one tick, and cutting the sum left them where they were. What is cut is kept here
		// for the next frame.
		constexpr uint32_t COUNTERS[] = { 0x00411882u, 0x004118C5u, 0x0041201Au, 0x0041D6BFu, 0x00436583u, 0x004365ADu, 0x00436621u,
			0x00436661u, 0x0043DFE1u, 0x0043E033u };

		int32_t __cdecl count_on(const double sum, const uint32_t returns_to)
		{
			static double kept[std::size(COUNTERS)]{};
			for (size_t i = 0; i < std::size(COUNTERS); ++i)
			{
				if (game::rebase(COUNTERS[i]) + 5 == returns_to) {
					const double whole = std::max(std::floor(sum + kept[i]), 0.0);
					kept[i] = std::clamp(sum + kept[i] - whole, 0.0, 1.0);
					return static_cast<int32_t>(whole);
				}
			}
			return static_cast<int32_t>(sum);
		}

		void __declspec(naked) hk_count()
		{
			__asm
			{
				push	ecx;
				push	dword ptr [esp + 4];
				sub		esp, 8;
				fstp	qword ptr [esp];
				call	count_on;
				add		esp, 12;
				pop		ecx;
				cdq;
				ret;
			}
		}

		double cut(const uint32_t ago) { return s_cut[(s_cuts - ago) & 7]; }

		// ---- Objects

		// What the game hands over to move an object. The angles are cut to 16 bits.
		struct placement { game::ign_object* obj; int32_t position[3]; int32_t rotation[3]; int32_t placed; };

		enum clock : uint8_t { none, ticks, animation };
		struct moved
		{
			pose before;
			uint32_t tick = 0;
			clock by = none;
			bool fresh = false;                                     // created since, so it was nowhere before
		};
		std::unordered_map<const game::ign_object*, moved> s_moved;
		std::unordered_map<const game::ign_object*, pose> s_exact;   // of the cars, for the frame being drawn
		uint32_t s_tick[3]{};
		double s_share[3]{ 1.0, 1.0, 1.0 };                          // how much of the last tick is shown
		clock s_running = none;
		bool s_placing_cars = false, s_drawing = false;

		int(__cdecl* o_move_object)(placement*) = nullptr;
		int(__cdecl* o_place_object)(placement*) = nullptr;
		int(__cdecl* o_create_object)(placement*, void*, int32_t, int32_t, int32_t, int32_t, int32_t) = nullptr;

		pose pose_now(const game::ign_object* o)
		{
			return { { static_cast<double>(o->pos_x), static_cast<double>(o->pos_y), static_cast<double>(o->pos_z) },
				{ static_cast<double>(o->rot_x), static_cast<double>(o->rot_y), static_cast<double>(o->rot_z) } };
		}

		int __cdecl hk_move_object(placement* p)
		{
			const auto* obj = p->obj;
			if (s_placing_cars)
			{
				const int result = o_move_object(p);
				pose exact{};
				bool same = result == 0;
				for (uint32_t i = 0; i < 3 && same; ++i) {
					exact.position[i] = cut(6 - i);
					exact.rotation[i] = cut(3 - i);
					same = static_cast<int32_t>(exact.position[i]) == p->position[i] && static_cast<int32_t>(exact.rotation[i]) == p->rotation[i];
				}
				if (same) {
					s_exact[obj] = exact;
				}
				return result;
			}
			if (s_running == none || !obj || !on()) {
				return o_move_object(p);
			}

			auto& m = s_moved[obj];
			if (m.by != s_running || m.tick != s_tick[s_running]) {
				m.before = pose_now(obj);
			}
			const int result = o_move_object(p);
			if (std::exchange(m.fresh, false)) {
				m.before = pose_now(obj);
			}
			m.by = s_running;
			m.tick = s_tick[s_running];
			return result;
		}

		int __cdecl hk_place_object(placement* p)
		{
			s_moved.erase(p->obj);
			return o_place_object(p);
		}

		int __cdecl hk_create_object(placement* p, void* mesh, const int32_t a, const int32_t b, const int32_t c, const int32_t d, const int32_t e)
		{
			const int result = o_create_object(p, mesh, a, b, c, d, e);
			if (on()) {
				auto& m = s_moved[p->obj];
				m = {};
				m.fresh = true;
			}
			return result;
		}

		// ---- The frame

		double s_gate = 1.0, s_shortest = 0.5;       // ticks
		game::pacer s_pacer;
		int64_t s_last_count = 0;                    // performance counter at the last frame
		double s_due = 0.0;                          // ms from then until the next one may start
		double s_last_frame = -1.0;                  // g_lastFrame as this left it
		double s_time = 0.0;                         // the game's, in ms
		double s_ticks_ahead = 0.0;                  // the part of s_time that g_now has no room for

		double __cdecl hk_clock()
		{
			const auto clock = reinterpret_cast<double(__cdecl*)()>(game::rebase(CLOCK));
			if (!on())
			{
				s_gate = s_shortest;
				s_last_frame = -1.0;
				s_ticks_ahead = 0.0;
				return clock();
			}
			s_gate = -1.0;                           // this decides instead

			static const double per_ms = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return static_cast<double>(f.QuadPart) / 1000.0; }();
			LARGE_INTEGER count;
			QueryPerformanceCounter(&count);
			const double passed = static_cast<double>(count.QuadPart - s_last_count) / per_ms;

			// The rest of the game starts the clock anew after a break, by storing the time itself.
			const bool known = at<double>(g_lastFrame) == s_last_frame && passed < game::pacer::LONGEST;
			const double shortest = s_shortest * MS_PER_TICK;
			if (known && passed < s_due - 0.3) {
				return -2.0;                         // too early: the game asks again
			}
			// Frames that come a little late don't push the ones after them back.
			s_due = known ? shortest - std::clamp(passed - s_due, 0.0, shortest * 0.25) : shortest;
			s_last_count = count.QuadPart;

			if (!known)
			{
				s_pacer.reset();
				s_time = at<int32_t>(g_now) + 0.5;
				s_ticks_ahead = 0.0;
				const double elapsed = clock();
				s_last_frame = at<double>(g_lastFrame);
				return elapsed;
			}

			const double given = s_pacer.step(passed);
			s_time += given;
			at<int32_t>(g_now) = static_cast<int32_t>(std::floor(s_time));
			s_ticks_ahead = (s_time - std::floor(s_time)) / MS_PER_TICK;
			clock();                                 // keeps the frame counter and the race's time
			s_last_frame = at<double>(g_lastFrame);
			return given / MS_PER_TICK;
		}

		// The player's controls act in the ticks, which come after the physics: what was pressed took a frame longer to show.
		bool s_input_done = false;

		void read_input_early(const double elapsed)
		{
			s_input_done = true;
			const int32_t current = at<int32_t>(g_current);
			for (double rest = at<double>(g_tickRest) + elapsed; rest > 1.0; rest -= 1.0)
			{
				for (int32_t i = 0; i < cars(); ++i)
				{
					const int32_t driver = *reinterpret_cast<const int32_t*>(at<uint8_t*>(g_players) + i * PLAYER_SIZE + 4);
					if (field<int32_t>(car(i), 0x608) == 0 && (driver == 0 || (driver == 2 && i == 0))) {
						at<int32_t>(g_current) = i;
						reinterpret_cast<void(__cdecl*)()>(game::rebase(INPUT))();
					}
				}
			}
			at<int32_t>(g_current) = current;
		}

		void __cdecl hk_input()
		{
			if (!s_input_done) {
				reinterpret_cast<void(__cdecl*)()>(game::rebase(INPUT))();
			}
		}

		void move_camera(const int32_t i)
		{
			auto* cam = camera(i);
			const auto* c = car(i);
			camera_state before;
			memcpy(before.data(), cam, CAMERA_SIZE);
			const int32_t whole = field<int32_t>(cam, 0x54);

			at<int32_t>(g_current) = i;
			reinterpret_cast<void(__cdecl*)()>(game::rebase(CAMERA))();

			auto* v = reinterpret_cast<double*>(cam);
			for (const auto [f, turn] : { std::pair{ 0, 0.0 }, { 1, 2 * PI }, { 5, 2 * PI }, { 6, 0.0 }, { 9, 0.0 }, { 24, 0.0 } }) {
				v[f] = between(before[f], v[f], CAMERA_SHARE, turn);
			}
			v[0] = std::max(v[0], v[16] + 200.0);                    // the game's limit above the car
			for (const auto [from, to] : { std::pair{ 1, 13 }, { 5, 14 } }) {
				v[from] = v[from] - std::floor(v[from] / (2 * PI)) * 2 * PI;
				const double tenths = 900.0 - v[from] * 1800.0 / PI;
				v[to] = tenths - std::floor(tenths / 3600.0) * 3600.0;
			}

			// The distance: the game goes a tenth of the way to where it wants to be, and cuts that to a whole number.
			double& distance = s_distance[i];
			if (!(std::fabs(distance - whole) <= 1.0)) {
				distance = whole;
			}
			const bool follows = *reinterpret_cast<const int32_t*>(c + 0x52C) == 0 || *reinterpret_cast<const int32_t*>(c + 0x608) == 1;
			if (follows && whole != 0) {
				const double* p = reinterpret_cast<const double*>(c);
				for (const int f : { 15, 18 }) {
					v[f] = p[0] + (v[f] - p[0]) * distance / whole;
					v[f + 2] = p[2] + (v[f + 2] - p[2]) * distance / whole;
				}
			}
			distance += (whole + (cut(1) - whole) * 10.0 - distance) / 10.0 * CAMERA_SHARE;
			field<int32_t>(cam, 0x54) = static_cast<int32_t>(std::lround(distance));
		}

		void __cdecl hk_physics(const double elapsed)
		{
			const auto physics = reinterpret_cast<void(__cdecl*)(double)>(game::rebase(PHYSICS));
			if (!on() || !cars())
			{
				s_known_cars = 0;
				physics(elapsed);
				return;
			}
			read_input_early(elapsed);

			double& rest = at<double>(g_physicsRest);
			double left = rest + elapsed;
			for (; left > PHYSICS_STEP; left -= PHYSICS_STEP)
			{
				s_known_cars = cars();
				for (int32_t i = 0; i < s_known_cars; ++i) {
					s_car_before_step[i] = read_car(i);
					memcpy(s_camera_before_step[i].data(), camera(i), CAMERA_SIZE);
				}
				rest = 0.0;
				physics(PHYSICS_STEP + 0.001);                      // exactly one step
				const int32_t current = at<int32_t>(g_current);
				for (int32_t i = 0; i < s_known_cars; ++i) {
					move_camera(i);
				}
				at<int32_t>(g_current) = current;
			}
			rest = left;
		}

		void __cdecl hk_camera()
		{
			if (!on() || !s_known_cars) {
				reinterpret_cast<void(__cdecl*)()>(game::rebase(CAMERA))();
			}
		}

		void __cdecl hk_tick()
		{
			s_running = ticks;
			++s_tick[ticks];
			s_ticked_cars = cars();
			for (int32_t i = 0; i < s_ticked_cars; ++i) {
				s_car_before_tick[i] = read_car(i);
			}
			reinterpret_cast<void(__cdecl*)()>(game::rebase(TICK))();
		}

		void __cdecl hk_animate()
		{
			s_running = animation;
			++s_tick[animation];
			reinterpret_cast<void(__cdecl*)()>(game::rebase(ANIMATE))();
			s_running = none;
		}

		void __cdecl hk_render(const double elapsed)
		{
			const auto render = reinterpret_cast<void(__cdecl*)(double)>(game::rebase(RENDER));
			s_running = none;
			s_input_done = false;

			const int32_t count = std::min(s_known_cars, cars());
			if (!on() || !count)
			{
				s_moved.clear();
				const int32_t all = cars();         // 0 as well when there are no cameras yet
				std::vector<uint8_t> kept;
				if (all) {
					kept.assign(camera(0), camera(all));
				}
				comp::camera::place(elapsed);
				render(elapsed);
				if (all && all == cars()) {
					memcpy(camera(0), kept.data(), kept.size());
				}
				return;
			}

			const double step = std::clamp(at<double>(g_physicsRest) / PHYSICS_STEP, 0.0, 1.0);
			s_share[ticks] = std::clamp(at<double>(g_tickRest), 0.0, 1.0);
			s_share[animation] = std::clamp(at<double>(g_animateRest) + s_ticks_ahead, 0.0, 1.0);

			car_state car_now[MAX_CARS];
			camera_state camera_now[MAX_CARS];
			const int32_t current = at<int32_t>(g_current);
			for (int32_t i = 0; i < count; ++i)
			{
				const auto& now = car_now[i] = read_car(i);
				car_state shown = now;
				const bool ticked = i < s_ticked_cars, by_ticks = out_of_physics(i);
				const auto& before = by_ticks && ticked ? s_car_before_tick[i] : s_car_before_step[i];
				if (!jumped(before.data(), now.data(), by_ticks ? 200.0 : 100.0))
				{
					for (size_t f = 0; f < FIRST_TICK_FIELD; ++f) {
						shown[f] = between(before[f], now[f], by_ticks ? s_share[ticks] : step, CAR_FIELDS[f].turn);
					}
					for (size_t f = FIRST_TICK_FIELD; f < FIELDS && ticked; ++f) {
						shown[f] = between(s_car_before_tick[i][f], now[f], s_share[ticks], CAR_FIELDS[f].turn);
					}
				}
				write_car(i, shown);

				auto* v = reinterpret_cast<double*>(camera(i));
				memcpy(camera_now[i].data(), v, CAMERA_SIZE);
				const auto& c = s_camera_before_step[i];
				const double from[3] = { c[15], c[0], c[17] }, to[3] = { v[15], v[0], v[17] };
				if (!jumped(from, to, 200.0))
				{
					for (const auto [f, turn] : { std::pair{ 0, 0.0 }, { 6, 0.0 }, { 7, 0.0 }, { 8, 0.0 }, { 9, 0.0 }, { 13, 3600.0 }, { 14, 3600.0 },
						{ 15, 0.0 }, { 16, 0.0 }, { 17, 0.0 }, { 18, 0.0 }, { 19, 0.0 }, { 20, 0.0 } }) {
						v[f] = between(c[f], v[f], step, turn);
					}
				}
			}

			s_placing_cars = true;
			for (int32_t i = 0; i < count; ++i) {
				if (field<int32_t>(car(i), 0x358) == 0 && field<int32_t>(car(i), 0x35C) == 0) {
					at<int32_t>(g_current) = i;
					reinterpret_cast<void(__cdecl*)(int32_t)>(game::rebase(PLACE_CAR))(i);
				}
			}
			s_placing_cars = false;
			at<int32_t>(g_current) = current;

			comp::camera::place(elapsed);
			s_drawing = true;
			render(elapsed);
			s_drawing = false;
			s_exact.clear();

			for (int32_t i = 0; i < std::min(count, cars()); ++i) {
				write_car(i, car_now[i]);
				memcpy(camera(i), camera_now[i].data(), CAMERA_SIZE);
			}
		}

		// ---- Setting up

		bool leads_to(const uint32_t site, const uint32_t target)
		{
			const auto* code = reinterpret_cast<const uint8_t*>(game::rebase(site));
			return code[0] == 0xE8 && game::rebase(site) + 5 + *reinterpret_cast<const int32_t*>(code + 1) == game::rebase(target);
		}

		void lead_to(const uint32_t site, const void* target)
		{
			auto* operand = reinterpret_cast<int32_t*>(game::rebase(site) + 1);
			DWORD prot = 0;
			if (VirtualProtect(operand, 4, PAGE_EXECUTE_READWRITE, &prot)) {
				*operand = static_cast<int32_t>(reinterpret_cast<uintptr_t>(target) - (game::rebase(site) + 5));
				VirtualProtect(operand, 4, prot, &prot);
			}
		}
	}

	void install()
	{
		const struct { uint32_t site, target; const void* hook; } calls[] = {
			{ CALL_CLOCK, CLOCK, hk_clock }, { CALL_PHYSICS, PHYSICS, hk_physics }, { CALL_CAMERA, CAMERA, hk_camera },
			{ CALL_TICK, TICK, hk_tick }, { CALL_INPUT, INPUT, hk_input }, { CALL_ANIMATE, ANIMATE, hk_animate },
			{ CALL_RENDER, RENDER, hk_render }, { CALL_RENDER_PAUSED, RENDER, hk_render },
		};
		for (const auto& c : calls) {
			if (!leads_to(c.site, c.target)) {
				shared::common::log("Motion", std::format("unexpected code at 0x{:08X}, smooth motion is not available", c.site),
					shared::common::LOG_TYPE::LOG_TYPE_ERROR, true);
				return;
			}
		}

		if (!shared::utils::hook::detour(game::rebase(MOVE_OBJECT), hk_move_object, reinterpret_cast<void**>(&o_move_object))
			|| !shared::utils::hook::detour(game::rebase(PLACE_OBJECT), hk_place_object, reinterpret_cast<void**>(&o_place_object))
			|| !shared::utils::hook::detour(game::rebase(CREATE_OBJECT), hk_create_object, reinterpret_cast<void**>(&o_create_object))) {
			shared::common::log("Motion", "could not hook the game's objects, smooth motion is not available",
				shared::common::LOG_TYPE::LOG_TYPE_ERROR, true);
			return;
		}
		for (const auto [from, to] : { std::pair{ CAMERA, CAMERA_END }, { PLACE_CAR, PLACE_CAR_END } }) {
			for (uint32_t site = from; site < to; ++site) {
				if (leads_to(site, FTOL)) {
					lead_to(site, reinterpret_cast<const void*>(&hk_ftol));
				}
			}
		}
		for (const uint32_t site : COUNTERS) {
			if (leads_to(site, FTOL)) {
				lead_to(site, reinterpret_cast<const void*>(&hk_count));
			}
		}
		for (const auto& c : calls) {
			lead_to(c.site, c.hook);
		}
		shared::common::log("Motion", "smooth motion installed", shared::common::LOG_TYPE::LOG_TYPE_GREEN, true);
	}

	void set_shortest_frame(const double ticks)
	{
		s_shortest = ticks;
		if (s_gate > 0.0) {
			s_gate = ticks;
		}
	}

	double* gate() { return &s_gate; }

	bool pose_of(const game::ign_object* obj, pose& out)
	{
		if (!s_drawing) {
			return false;
		}
		if (const auto it = s_exact.find(obj); it != s_exact.end()) {
			out = it->second;
			return true;
		}
		const auto it = s_moved.find(obj);
		if (it == s_moved.end() || it->second.by == none || it->second.tick != s_tick[it->second.by]) {
			return false;
		}
		const auto& before = it->second.before;
		const auto now = pose_now(obj);
		if (jumped(before.position, now.position, 200.0)) {
			return false;
		}
		const double share = s_share[it->second.by];
		for (int i = 0; i < 3; ++i) {
			out.position[i] = between(before.position[i], now.position[i], share, 0.0);
			out.rotation[i] = between(before.rotation[i], now.rotation[i], share, 3600.0);
		}
		return true;
	}
}
