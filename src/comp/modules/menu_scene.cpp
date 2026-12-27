#include "std_include.hpp"

#include "menu_scene.hpp"
#include "comp/game/menu_race.hpp"
#include "shared/common/config.hpp"

#include <fstream>

namespace comp::menu_scene
{
	namespace
	{
		namespace race = game::menu_race;

		using shared::common::LOG_TYPE;

		struct placed_mesh
		{
			std::vector<int32_t> words;      // an ign_mesh: counts, vertices, faces
			int32_t id = 0;
			float pos[3]{};

			game::ign_mesh* mesh() { return reinterpret_cast<game::ign_mesh*>(words.data()); }
		};

		// A car in the shape the race gives it, so that whatever replaces it there does so here. The
		// loader drops the body by its own lowest point and moves the wheels out to their axles.
		struct car_model
		{
			placed_mesh body, wheels[4];
			float body_drop = 0.0f;
			float wheel_at[4][3]{};          // from the body's origin
		};

		std::vector<placed_mesh> s_track;
		car_model s_bus, s_police;

		std::vector<uint8_t> read_file(const char* path)
		{
			std::ifstream file(path, std::ios::binary);
			return { std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
		}

		// Copies the models of a .MSH out to where its .PLC places them.
		bool read_models(const std::string& base, std::vector<placed_mesh>& out)
		{
			const auto msh = read_file((base + ".MSH").c_str());
			const auto plc = read_file((base + ".PLC").c_str());
			const auto* m = reinterpret_cast<const int32_t*>(msh.data());
			const auto* p = reinterpret_cast<const int32_t*>(plc.data());
			const size_t m_words = msh.size() / 4, p_words = plc.size() / 4;
			if (!p_words || p[0] <= 0 || static_cast<size_t>(p[0]) * 5 + 1 > p_words) {
				return false;
			}

			out.clear();
			out.resize(p[0]);
			for (int32_t i = 0; i < p[0]; ++i)
			{
				const int32_t* e = p + 1 + i * 5;    // offset, id, x, y, z
				if (e[0] < 0 || static_cast<size_t>(e[0]) + 2 > m_words) {
					return false;
				}

				const int32_t vertices = m[e[0]], faces = m[e[0] + 1];
				size_t end = static_cast<size_t>(e[0]) + 2 + static_cast<size_t>(vertices) * 3;
				if (vertices <= 0 || faces < 0 || vertices > 65536 || end > m_words) {
					return false;
				}
				for (int32_t f = 0; f < faces && end < m_words; ++f)
				{
					const uint32_t op = static_cast<uint32_t>(m[end]) & 0xFFu;
					const uint32_t stride = op < std::size(game::FACE_STRIDE) ? game::FACE_STRIDE[op] : 0;
					if (!stride || end + stride / 4 > m_words) {
						break;
					}
					end += stride / 4;
				}

				auto& o = out[i];
				o.words.assign(m + e[0], m + end);
				o.words.push_back(0);            // ends the face stream
				o.id = e[1];
				for (int a = 0; a < 3; ++a) {
					o.pos[a] = static_cast<float>(e[2 + a]);
				}
			}
			return true;
		}

		// The water and the signs animate by changing their faces, and the recording caught them in one
		// particular state.
		void apply_recorded_faces()
		{
			for (const auto& r : race::FACES)
			{
				auto& words = s_track[r.object].words;
				size_t at = 2 + static_cast<size_t>(words[0]) * 3;
				for (int32_t f = 0; f < r.face && at < words.size(); ++f) {
					const uint32_t op = static_cast<uint32_t>(words[at]) & 0xFFu;
					at += (op < std::size(game::FACE_STRIDE) ? game::FACE_STRIDE[op] : 0) / 4;
				}
				if (at + sizeof(game::ign_face_tri) / 4 > words.size()) {
					continue;
				}
				auto* face = reinterpret_cast<game::ign_face_tri*>(&words[at]);
				if (!game::face_is_textured_tri(static_cast<uint32_t>(face->opcode) & 0xFFu)) {
					continue;
				}
				memcpy(&face->u0, r.uv, sizeof(r.uv));
				face->tex_sel = r.page << 16;
			}
		}

		// Some stretches of road have a pit in them, which the game opens and closes. It is a flat black
		// picture that only ever looked like a hole in flat colours, so here the road is always whole.
		void close_pits()
		{
			for (auto& o : s_track)
			{
				size_t at = 2 + static_cast<size_t>(o.words[0]) * 3;
				for (int32_t f = 0; f < o.words[1] && at < o.words.size(); ++f)
				{
					const uint32_t op = static_cast<uint32_t>(o.words[at]) & 0xFFu;
					const uint32_t stride = op < std::size(game::FACE_STRIDE) ? game::FACE_STRIDE[op] : 0;
					if (!stride) {
						break;
					}
					if (game::face_is_textured_tri(op))
					{
						auto* t = reinterpret_cast<game::ign_face_tri*>(&o.words[at]);
						const auto in_pit = [](const int32_t u, const int32_t v) {
							return u >= race::PIT_U && u < race::PIT_U * 2 && v >= 0 && v < 0x4000;
						};
						if (t->tex_sel >> 16 == race::PIT_PAGE && in_pit(t->u0, t->v0) && in_pit(t->u1, t->v1) && in_pit(t->u2, t->v2))
						{
							t->u0 -= race::PIT_U;
							t->u1 -= race::PIT_U;
							t->u2 -= race::PIT_U;
							t->tex_sel = race::ROAD_PAGE << 16;
						}
					}
					at += stride / 4;
				}
			}
		}

		bool make_car(const std::vector<placed_mesh>& models, const int32_t car, car_model& out)
		{
			const auto find = [&](const int32_t id) -> const placed_mesh* {
				for (const auto& m : models) {
					if (m.id == id) return &m;
				}
				return nullptr;
			};

			const auto* body = find(car * 10);
			if (!body) {
				return false;
			}
			out.body = *body;
			auto* v = reinterpret_cast<game::ign_vertex*>(&out.body.words[2]);
			int32_t lowest = INT32_MIN;              // the files' y points down
			for (int32_t i = 0; i < out.body.words[0]; ++i) lowest = std::max(lowest, v[i].y);
			for (int32_t i = 0; i < out.body.words[0]; ++i) v[i].y -= lowest;
			out.body_drop = static_cast<float>(lowest);

			for (int32_t w = 0; w < 4; ++w)
			{
				const auto* wheel = find(car * 10 + 1 + w);
				if (!wheel) {
					return false;
				}
				out.wheels[w] = *wheel;
				for (int a = 0; a < 3; ++a) {
					out.wheel_at[w][a] = wheel->pos[a] - body->pos[a];
				}
				auto* u = reinterpret_cast<game::ign_vertex*>(&out.wheels[w].words[2]);
				for (int32_t i = 0; i < out.wheels[w].words[0]; ++i) {
					u[i].x += static_cast<int32_t>(out.wheel_at[w][0]);
					u[i].z += static_cast<int32_t>(out.wheel_at[w][2]);
				}
			}
			return true;
		}

		bool recording_matches()
		{
			const auto data = read_file("BALTAZAR/DATA/TEST.PFM");
			if (data.size() != race::RECORDING_SIZE) {
				return false;
			}
			uint64_t h = 1469598103934665603ull;
			for (const uint8_t b : data) {
				h = (h ^ b) * 1099511628211ull;
			}
			if (h != race::RECORDING_HASH) {
				return false;
			}

			const auto cuts = read_file("BALTAZAR/DATA/DEFAULT.PSQ");
			if (cuts.size() != std::size(race::SHOTS) * 12) {
				return false;
			}
			const auto* c = reinterpret_cast<const int32_t*>(cuts.data());
			for (size_t i = 0; i < std::size(race::SHOTS); ++i) {
				if (c[i * 3] != race::SHOTS[i].start || c[i * 3 + 1] != race::SHOTS[i].count) {
					return false;
				}
			}
			return true;
		}

		bool load(const add_page& add)
		{
			if (!recording_matches()) {
				shared::common::log("IgnMenu", "the menu's recording is not the one this build knows - "
					"leaving the menu background as it is", LOG_TYPE::LOG_TYPE_WARN, true);
				return false;
			}

			std::vector<placed_mesh> cars;
			const auto track_tex = read_file("LEVELS/CANADA/CANADA.TEX");
			const auto car_tex = read_file("CARS/CARS.TEX");
			const auto palette = read_file("LEVELS/CANADA/CANADA.COL");
			if (!read_models("LEVELS/CANADA/CANADA", s_track) || s_track.size() != race::TRACK_OBJECTS
				|| !read_models("CARS/CARS", cars)
				|| !make_car(cars, race::CAR_BUS, s_bus) || !make_car(cars, race::CAR_POLICE, s_police)
				|| palette.size() < 8 + 768 || track_tex.empty() || car_tex.empty())
			{
				shared::common::log("IgnMenu", "could not read the Canada track or the cars - "
					"leaving the menu background as it is", LOG_TYPE::LOG_TYPE_ERROR, true);
				return false;
			}

			apply_recorded_faces();
			close_pits();

			for (const auto& [tex, base] : { std::pair{ &track_tex, TEX_TRACK }, std::pair{ &car_tex, TEX_CARS } }) {
				for (size_t page = 0; (page + 1) * game::TEXTURE_PIXELS <= tex->size(); ++page) {
					add(base + static_cast<int32_t>(page), tex->data() + page * game::TEXTURE_PIXELS, palette.data() + 8);
				}
			}

			shared::common::log("IgnMenu", std::format("menu race ready: {} objects, {} frames in {} shots",
				s_track.size(), race::FRAMES, race::SHOT_COUNT), LOG_TYPE::LOG_TYPE_GREEN, true);
			return true;
		}

		// --------------
		// playback

		struct moment { int32_t shot, frame; float part; };

		// Which recorded frame is showing and how far along the next one is.
		//
		// The game keeps the fraction itself but draws the frame that ends a step before counting it, so
		// on that one draw the fraction has already started over while the frame number has not moved.
		moment now()
		{
			static int32_t last_shot = -1, last_frame = -1;
			static double last_time = 0.0;

			int32_t shot = *reinterpret_cast<const int32_t*>(game::rebase(race::ADDR_g_shot));
			const int32_t frame = *reinterpret_cast<const int32_t*>(game::rebase(race::ADDR_g_shotFrame));
			const double time = *reinterpret_cast<const double*>(game::rebase(race::ADDR_g_frameTime));

			double t = frame + std::clamp(time / race::FRAME_TICKS, 0.0, 1.0);
			if (shot == last_shot && frame == last_frame && time < last_time) {
				t += 1.0;
			}
			else {
				last_time = time;
			}
			last_shot = shot;
			last_frame = frame;

			shot = std::clamp(shot, 0, race::SHOT_COUNT - 1);
			if (t >= race::SHOTS[shot].count) {
				t = std::min(t - race::SHOTS[shot].count, 1.0);
				shot = (shot + 1) % race::SHOT_COUNT;
			}

			const auto f = std::min(static_cast<int32_t>(t), race::SHOTS[shot].count - 1);
			return { shot, race::SHOTS[shot].start + f, static_cast<float>(t - f) };
		}

		// The four frames around a moment, held inside the shot. `valid` narrows that to the stretch in
		// which the thing asked about was there.
		template <typename V>
		struct window
		{
			int32_t i[4];
			float w[4];

			window(const moment& m, V valid)
			{
				const auto& s = race::SHOTS[m.shot];
				const auto ok = [&](const int32_t k) { return k >= s.start && k < s.start + s.count && valid(k); };
				const int32_t b = m.frame;
				const float t = m.part;

				if (!ok(b + 1))
				{
					// Past the last recorded frame: carry on the way it was going.
					const int32_t a = ok(b - 1) ? b - 1 : b;
					i[0] = i[1] = a; i[2] = i[3] = b;
					w[0] = 0.0f; w[1] = -t; w[2] = 1.0f + t; w[3] = 0.0f;
					return;
				}

				i[0] = ok(b - 1) ? b - 1 : b; i[1] = b; i[2] = b + 1; i[3] = ok(b + 2) ? b + 2 : b + 1;
				const float t2 = t * t, t3 = t2 * t;
				w[0] = 0.5f * (-t3 + 2.0f * t2 - t);
				w[1] = 0.5f * (3.0f * t3 - 5.0f * t2 + 2.0f);
				w[2] = 0.5f * (-3.0f * t3 + 4.0f * t2 + t);
				w[3] = 0.5f * (t3 - t2);
			}

			// Blends one of `n` numbers per frame. Rotations of neighbouring frames share a sign.
			template <int N, typename Get>
			void blend(float (&out)[N], Get get) const
			{
				for (int a = 0; a < N; ++a) {
					out[a] = 0.0f;
					for (int k = 0; k < 4; ++k) out[a] += w[k] * get(i[k])[a];
				}
				if constexpr (N == 4) {
					const float l = sqrtf(out[0] * out[0] + out[1] * out[1] + out[2] * out[2] + out[3] * out[3]);
					for (auto& v : out) v /= (l > 1e-6f ? l : 1.0f);
				}
			}
		};

		void to_matrix(const float (&q)[4], float (&r)[3][3])
		{
			const float x = q[0], y = q[1], z = q[2], w = q[3];
			r[0][0] = 1 - 2 * (y * y + z * z); r[0][1] = 2 * (x * y - z * w);     r[0][2] = 2 * (x * z + y * w);
			r[1][0] = 2 * (x * y + z * w);     r[1][1] = 1 - 2 * (x * x + z * z); r[1][2] = 2 * (y * z - x * w);
			r[2][0] = 2 * (x * z - y * w);     r[2][1] = 2 * (y * z + x * w);     r[2][2] = 1 - 2 * (x * x + y * y);
		}

		// Row vectors: world = (vertex - pivot) * M + pos.
		D3DMATRIX placed(const float (&r)[3][3], const float (&pos)[3], const float px, const float py, const float pz)
		{
			D3DMATRIX m{};
			m._11 = r[0][0]; m._12 = r[1][0]; m._13 = r[2][0];
			m._21 = r[0][1]; m._22 = r[1][1]; m._23 = r[2][1];
			m._31 = r[0][2]; m._32 = r[1][2]; m._33 = r[2][2];
			m._41 = pos[0] - (r[0][0] * px + r[0][1] * py + r[0][2] * pz);
			m._42 = pos[1] - (r[1][0] * px + r[1][1] * py + r[1][2] * pz);
			m._43 = pos[2] - (r[2][0] * px + r[2][1] * py + r[2][2] * pz);
			m._44 = 1.0f;
			return m;
		}

		D3DMATRIX moved(const float x, const float y, const float z)
		{
			D3DMATRIX m{};
			m._11 = m._22 = m._33 = m._44 = 1.0f;
			m._41 = x; m._42 = y; m._43 = z;
			return m;
		}

		void add_car(frame& out, const moment& now, const race::backdrop_car (&data)[race::FRAMES], car_model& car)
		{
			if (!data[now.frame].shown) {
				return;
			}
			const window win(now, [&](const int32_t k) { return data[k].shown; });

			float pos[3], body_q[4], axle_q[4], steer[1], lift[4], body[3][3], axle[3][3];
			win.blend(pos, [&](const int32_t k) { return data[k].pos; });
			win.blend(body_q, [&](const int32_t k) { return data[k].body; });
			win.blend(axle_q, [&](const int32_t k) { return data[k].axle; });
			win.blend(steer, [&](const int32_t k) { return &data[k].steer; });
			for (int w = 0; w < 4; ++w) {
				float one[1];
				win.blend(one, [&](const int32_t k) { return &data[k].lift[w]; });
				lift[w] = one[0];
			}
			to_matrix(body_q, body);
			to_matrix(axle_q, axle);

			out.instances.push_back({ car.body.mesh(), placed(body, pos, 0.0f, car.body_drop, 0.0f), TEX_CARS, kind::car });

			const float s = sinf(steer[0]), c = cosf(steer[0]);
			for (int w = 0; w < 4; ++w)
			{
				const auto& at = car.wheel_at[w];
				float centre[3], turned[3][3];
				for (int a = 0; a < 3; ++a) {
					centre[a] = pos[a] + body[a][0] * at[0] + body[a][1] * at[1] + body[a][2] * at[2];
					turned[a][0] = w < 2 ? axle[a][0] * c - axle[a][2] * s : axle[a][0];
					turned[a][1] = axle[a][1];
					turned[a][2] = w < 2 ? axle[a][0] * s + axle[a][2] * c : axle[a][2];
				}
				centre[1] += lift[w];
				out.instances.push_back({ car.wheels[w].mesh(), placed(turned, centre, at[0], 0.0f, at[2]), TEX_CARS, kind::car });
			}
		}

		void add_track(frame& out, const moment& now)
		{
			const auto& s = race::SHOTS[now.shot];

			// Which of the knocked over objects have left their place.
			std::array<const race::backdrop_loose*, race::TRACK_OBJECTS> gone{};
			for (const auto& l : race::LOOSE) {
				if (l.start >= s.start && l.start < s.start + s.count && now.frame >= l.start) {
					gone[l.object] = &l;
				}
			}

			for (int32_t i = 0; i < race::TRACK_OBJECTS; ++i)
			{
				auto& o = s_track[i];
				if (i >= race::TRAIN_SPARE && i < race::TRAIN_FIRST + static_cast<int32_t>(std::size(race::TRAIN_OFFSET)))
				{
					if (i == race::TRAIN_SPARE || race::TRAIN_X[now.frame] == 0.0f) {
						continue;
					}
					const window win(now, [](const int32_t k) { return race::TRAIN_X[k] != 0.0f; });
					float x[1];
					win.blend(x, [](const int32_t k) { return &race::TRAIN_X[k]; });
					out.instances.push_back({ o.mesh(), moved(x[0] + race::TRAIN_OFFSET[i - race::TRAIN_FIRST],
						o.pos[1], o.pos[2]), TEX_TRACK, kind::loose });
				}
				else if (const auto* l = gone[i])
				{
					const auto pose = [l](const int32_t k) -> const race::backdrop_pose& {
						return race::LOOSE_POSES[l->first + std::min(k - l->start, l->count - 1)];
					};
					const window win(now, [l](const int32_t k) { return k >= l->start; });
					float pos[3], q[4], r[3][3];
					win.blend(pos, [&](const int32_t k) { return pose(k).pos; });
					win.blend(q, [&](const int32_t k) { return pose(k).rot; });
					to_matrix(q, r);
					out.instances.push_back({ o.mesh(), placed(r, pos, 0.0f, 0.0f, 0.0f), TEX_TRACK, kind::loose });
				}
				else if (!game::is_marker(o.id, o.mesh())) {
					out.instances.push_back({ o.mesh(), moved(o.pos[0], o.pos[1], o.pos[2]), TEX_TRACK, kind::track, game::id_is_ground(o.id) });
				}
			}
		}

		// --------------
		// smoke, sparks and explosions

		struct flat_sprite { const race::recorded_sprite* what; float x, y, half_w, half_h; };

		// Reads a frame's sprites from the game's copy of the recording, in their order there.
		void read_sprites(const int32_t k, std::vector<flat_sprite>& out)
		{
			out.clear();
			const auto* frames = *reinterpret_cast<const race::recorded_frame* const*>(game::rebase(race::ADDR_g_recordedFrames));
			const auto* table = *reinterpret_cast<const race::recorded_sprite* const*>(game::rebase(race::ADDR_g_recordedSprites));
			if (!frames || !table) {
				return;
			}

			const auto& f = frames[k];
			for (const uint8_t* p = f.ops; p[0] != 0xFF; )
			{
				const uint8_t op = p[0];
				const uint32_t count = p[1], stride = race::recorded_stride(op);
				if (!stride) {
					break;
				}
				p += 2;
				if (op == 0x07) {
					for (uint32_t i = 0; i < count; ++i)
					{
						int16_t r[4];            // sprite, width, height, point
						memcpy(r, p + i * stride, sizeof(r));
						const auto& s = table[r[0]];
						out.push_back({ &s, f.points[r[3] * 2] / 8.0f, f.points[r[3] * 2 + 1] / 8.0f,
							static_cast<float>(s.half_w >> 8) * static_cast<uint16_t>(r[1]) / 256.0f,
							static_cast<float>(s.half_h >> 8) * static_cast<uint16_t>(r[2]) / 256.0f });
					}
				}
				p += count * stride;
			}
		}

		// Back from the screen into the scene, at the given distance from that frame's camera.
		void unproject(const int32_t k, const flat_sprite& s, const float depth, float (&pos)[3], float (&half)[2])
		{
			float r[3][3];
			to_matrix(race::CAMERA[k].rot, r);
			const float v[3] = { (s.x - race::CENTER_X) / race::FOCAL_X * depth, (s.y - race::CENTER_Y) / race::FOCAL_Y * depth, depth };
			for (int a = 0; a < 3; ++a) {
				pos[a] = race::CAMERA[k].pos[a] + r[0][a] * v[0] + r[1][a] * v[1] + r[2][a] * v[2];
			}
			half[0] = s.half_w * depth / race::FOCAL_X;
			half[1] = s.half_h * depth / race::FOCAL_Y;
		}

		void add_sprites(frame& out, const moment& now)
		{
			// Their distance is only known to within the triangles drawn around them, so they are held a
			// little to the near side of it.
			constexpr float NEARER = 0.985f;

			static std::vector<flat_sprite> here, next;
			const int32_t k = now.frame;
			const auto& s = race::SHOTS[now.shot];
			read_sprites(k, here);
			if (k + 1 < s.start + s.count) read_sprites(k + 1, next);
			else next.clear();

			const auto* depth = &race::SPRITES[race::SPRITE_START[k]];
			const auto count = std::min(here.size(), static_cast<size_t>(race::SPRITE_START[k + 1] - race::SPRITE_START[k]));
			for (size_t i = 0; i < count; ++i)
			{
				const auto& h = here[i];
				sprite sp{};
				float half[2];
				unproject(k, h, depth[i].depth * NEARER, sp.pos, half);

				if (const int32_t j = depth[i].next; j >= 0 && static_cast<size_t>(j) < next.size())
				{
					float to[3], to_half[2];
					unproject(k + 1, next[j], race::SPRITES[race::SPRITE_START[k + 1] + j].depth * NEARER, to, to_half);
					for (int a = 0; a < 3; ++a) sp.pos[a] += (to[a] - sp.pos[a]) * now.part;
					for (int a = 0; a < 2; ++a) half[a] += (to_half[a] - half[a]) * now.part;
				}

				sp.half_w = half[0];
				sp.half_h = half[1];
				sp.u0 = h.what->u0 / 65536.0f; sp.v0 = h.what->v0 / 65536.0f;
				sp.u1 = h.what->u1 / 65536.0f; sp.v1 = h.what->v1 / 65536.0f;
				sp.tex_id = h.what->tex_id;
				sp.opcode = h.what->opcode;
				sp.opacity = static_cast<uint8_t>(h.what->opacity & 0xFF);
				out.sprites.push_back(sp);
			}
		}
	}

	bool available(const add_page& add)
	{
		static const bool ok = shared::common::config::get().get_bool("Ignition", "MenuScene", true) && load(add);
		return ok;
	}

	void build(frame& out)
	{
		out.instances.clear();
		out.sprites.clear();
		const auto m = now();

		const window win(m, [](int32_t) { return true; });
		float q[4], r[3][3];
		win.blend(out.eye, [](const int32_t k) { return race::CAMERA[k].pos; });
		win.blend(q, [](const int32_t k) { return race::CAMERA[k].rot; });
		to_matrix(q, r);

		// The table's rows are right, down and forward; D3D wants up.
		auto& v = out.view;
		v._11 = r[0][0]; v._12 = -r[1][0]; v._13 = r[2][0]; v._14 = 0.0f;
		v._21 = r[0][1]; v._22 = -r[1][1]; v._23 = r[2][1]; v._24 = 0.0f;
		v._31 = r[0][2]; v._32 = -r[1][2]; v._33 = r[2][2]; v._34 = 0.0f;
		v._41 = -(out.eye[0] * v._11 + out.eye[1] * v._21 + out.eye[2] * v._31);
		v._42 = -(out.eye[0] * v._12 + out.eye[1] * v._22 + out.eye[2] * v._32);
		v._43 = -(out.eye[0] * v._13 + out.eye[1] * v._23 + out.eye[2] * v._33);
		v._44 = 1.0f;

		add_track(out, m);
		add_car(out, m, race::BUS, s_bus);
		add_car(out, m, race::POLICE, s_police);
		add_sprites(out, m);
	}
}
