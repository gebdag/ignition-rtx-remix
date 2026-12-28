#include "std_include.hpp"
#include "basic_sky.hpp"

#include <future>
#include <sstream>

#include "comp/settings.hpp"

namespace comp::basic_sky
{
	namespace
	{
		runtime g_runtime = runtime::unknown;

		struct rgb
		{
			float r = 0.0f, g = 0.0f, b = 0.0f;
			rgb operator+(const rgb& o) const { return { r + o.r, g + o.g, b + o.b }; }
			rgb operator*(const rgb& o) const { return { r * o.r, g * o.g, b * o.b }; }
			rgb operator*(const float s) const { return { r * s, g * s, b * s }; }
		};
		template <typename T>
		T mix(const T& a, const T& b, const float share) { return a * (1.0f - share) + b * share; }

		float smooth(const float from, const float to, const float x)
		{
			const float t = std::clamp((x - from) / (to - from), 0.0f, 1.0f);
			return t * t * (3.0f - 2.0f * t);
		}

		constexpr float DEGREES = 3.14159265f / 180.0f;

		// What makes up a sky. The colours of the sky are as on screen, the light is linear.
		struct picture
		{
			float up = 35.0f, turn = 0.0f;       // to the sun or moon, in degrees
			rgb light;
			rgb top, rim;                        // overhead and at the horizon
			rgb cloud_light, cloud_dark;
			float clouds = 0.0f;                 // share of the sky
			float stars = 0.0f;
			float visibility = 0.0f;             // in meters, 0 for no fog
			float exposure = 0.0f;               // in stops, or automatic exposure turns night into day
			bool moon = false;
		};

		picture picture_of(const weather::scene& s)
		{
			// Canada, USA, Caribbean, Brazil, Austria, Iceland, Japan
			constexpr float CLOUDS[] = { 0.45f, 0.05f, 0.3f, 0.5f, 0.3f, 0.65f, 0.3f };

			picture p;
			rgb grey;                            // of an overcast sky at this time
			switch (s.time)
			{
			case weather::daytime::sunset:
				p.up = 12.0f; p.turn = 140.0f;
				p.light = { 2.8f, 1.4f, 0.59f };
				p.top = { 0.15f, 0.20f, 0.37f }; p.rim = { 0.80f, 0.46f, 0.25f };
				p.cloud_light = { 0.90f, 0.55f, 0.36f }; p.cloud_dark = { 0.32f, 0.24f, 0.30f };
				grey = { 0.60f, 0.50f, 0.45f };
				break;
			case weather::daytime::night:
			{
				constexpr float bright = 1.0f;
				p.exposure = (g_runtime == runtime::standard ? -0.6f : -1.3f) + (settings::value(settings::night_brightness) - 9.0f) * 0.5f;
				p.up = 50.0f; p.turn = 200.0f; p.moon = true; p.stars = 1.0f;
				p.light = rgb{ 0.020f, 0.030f, 0.055f } * bright;
				p.top = rgb{ 0.020f, 0.030f, 0.065f } * bright; p.rim = rgb{ 0.055f, 0.080f, 0.140f } * bright;
				p.cloud_light = rgb{ 0.13f, 0.16f, 0.22f } * bright; p.cloud_dark = rgb{ 0.035f, 0.045f, 0.07f } * bright;
				grey = rgb{ 0.075f, 0.09f, 0.12f } * bright;
				break;
			}
			default:
				p.light = { 2.5f, 2.3f, 2.0f };
				p.top = { 0.20f, 0.38f, 0.70f }; p.rim = { 0.68f, 0.79f, 0.90f };
				p.cloud_light = { 0.97f, 0.97f, 0.98f }; p.cloud_dark = { 0.60f, 0.65f, 0.73f };
				grey = { 0.76f, 0.79f, 0.83f };
				break;
			}
			p.clouds = s.level >= 0 && s.level < static_cast<int32_t>(std::size(CLOUDS)) ? CLOUDS[s.level] : 0.3f;

			// How much of the sun is left, how grey the sky gets and how bright that grey is.
			const auto cover = [&](const float sun, const float share, const float bright, const float clouds, const float visibility, const float exposure)
			{
				p.exposure += p.moon ? exposure * -0.6f : exposure;
				const float even = (p.light.r + p.light.g + p.light.b) / 3.0f;
				p.light = mix(p.light, { even, even, even }, share * 0.5f) * sun;
				p.top = mix(p.top, grey * (bright * 0.85f), share);
				p.rim = mix(p.rim, grey * bright, share);
				p.cloud_light = mix(p.cloud_light, grey * bright, share);
				p.cloud_dark = mix(p.cloud_dark, grey * (bright * 0.6f), share);
				p.clouds = clouds;
				p.visibility = visibility;
				p.stars *= 1.0f - share;
				p.moon = p.moon && share < 0.5f;
			};
			switch (s.what)
			{
			case weather::look::clear: p.clouds = 0.0f; break;
			case weather::look::fog: cover(0.10f, 1.0f, 0.66f, 0.0f, 380.0f, 0.0f); break;
			case weather::look::storm: cover(0.03f, 1.0f, 0.34f, 1.0f, 1500.0f, -0.7f); break;
			case weather::look::snow: cover(0.15f, 0.9f, 0.66f, 0.9f, 950.0f, 0.0f); break;
			case weather::look::wind:
				p.light = p.light * rgb{ 0.85f, 0.75f, 0.62f };
				p.rim = p.rim * rgb{ 1.12f, 0.92f, 0.68f };
				p.top = mix(p.top, p.rim, 0.35f);
				p.visibility = 2100.0f;
				break;
			default: break;
			}
			return p;
		}

		D3DVECTOR towards(const float up, const float turn)
		{
			return { cosf(up * DEGREES) * cosf(turn * DEGREES), sinf(up * DEGREES), cosf(up * DEGREES) * sinf(turn * DEGREES) };
		}

		// Between 0 and 1, the same for the same place.
		float noise_at(const int32_t x, const int32_t y)
		{
			uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u;
			h = (h ^ (h >> 13)) * 1274126177u;
			return static_cast<float>((h ^ (h >> 16)) & 0xFFFFFF) / 16777216.0f;
		}

		float noise(const float x, const float y)
		{
			const float fx = floorf(x), fy = floorf(y);
			const auto ix = static_cast<int32_t>(fx), iy = static_cast<int32_t>(fy);
			const float u = (x - fx) * (x - fx) * (3.0f - 2.0f * (x - fx)), v = (y - fy) * (y - fy) * (3.0f - 2.0f * (y - fy));
			return mix(mix(noise_at(ix, iy), noise_at(ix + 1, iy), u), mix(noise_at(ix, iy + 1), noise_at(ix + 1, iy + 1), u), v);
		}

		float billows(float x, float y)
		{
			float sum = 0.0f, size = 0.5f;
			for (int i = 0; i < 5; ++i) {
				sum += noise(x, y) * size;
				size *= 0.5f;
				x = x * 2.03f + 17.1f;
				y = y * 2.03f + 5.7f;
			}
			return sum / 0.96875f;
		}

		constexpr int WIDE = 1024, HIGH = 512;

		// The whole sphere: left to right once around, top to bottom from straight up to straight down.
		std::vector<uint32_t> paint(const picture& p)
		{
			std::vector<uint32_t> out(static_cast<size_t>(WIDE) * HIGH);
			const D3DVECTOR sun = towards(p.up, p.turn);
			const rgb ground = p.rim * 0.55f;
			const float strongest = (std::max)({ p.light.r, p.light.g, p.light.b, 1e-6f });
			const rgb tint = p.light * (1.0f / strongest);
			const float glare = p.moon ? 0.05f : std::clamp(strongest / 2.0f, 0.0f, 1.0f);
			for (int y = 0; y < HIGH; ++y)
			{
				const float up = (0.5f - (static_cast<float>(y) + 0.5f) / HIGH) * 3.14159265f, height = sinf(up), flat = cosf(up);
				const rgb plain = height >= 0.0f ? mix(p.rim, p.top, powf(height, 0.5f)) : mix(p.rim, ground, smooth(0.0f, 0.12f, -height));
				for (int x = 0; x < WIDE; ++x)
				{
					const float turn = (static_cast<float>(x) + 0.5f) / WIDE * 2.0f * 3.14159265f, dx = flat * cosf(turn), dz = flat * sinf(turn);
					rgb c = plain;
					const float near_sun = std::clamp(dx * sun.x + height * sun.y + dz * sun.z, 0.0f, 1.0f);
					c = c + tint * (glare * (0.22f * powf(near_sun, 8.0f) + 0.5f * powf(near_sun, 180.0f)));

					float veil = 0.0f;
					if (height > 0.0f && p.clouds > 0.0f)
					{
						const float far_away = 1.0f / (height + 0.12f), cx = dx * far_away * 1.9f + 40.0f, cz = dz * far_away * 1.9f + 40.0f;
						const float thick = billows(cx, cz), edge = 0.78f - 0.62f * p.clouds;
						veil = smooth(edge, edge + 0.16f, thick) * smooth(0.0f, 0.10f, height);
						if (veil > 0.0f)
						{
							const float behind = billows(cx + sun.x * 0.16f, cz + sun.z * 0.16f);
							const float lit = std::clamp(0.62f + (thick - behind) * 3.2f - (thick - edge) * 0.9f, 0.0f, 1.0f);
							c = mix(c, mix(p.cloud_dark, p.cloud_light, lit), veil * 0.94f);
						}
					}
					if (p.stars > 0.0f && height > 0.0f)
					{
						// fewer columns towards the top, where they are close together
						const float chance = noise_at(static_cast<int32_t>(static_cast<float>(x) * (std::max)(flat, 0.05f)) + 9000, y + 7000);
						if (chance > 0.9975f) {
							const float bright = (chance - 0.9975f) * 400.0f * p.stars * (1.0f - veil) * smooth(0.02f, 0.3f, height);
							c = c + rgb{ 0.75f, 0.82f, 0.95f } * (bright * bright * 0.8f);
						}
					}
					if (p.moon) {
						c = mix(c, { 0.90f, 0.93f, 1.0f }, smooth(0.99955f, 0.99978f, near_sun) * (1.0f - veil * 0.7f));
						c = c + rgb{ 0.10f, 0.13f, 0.20f } * powf(near_sun, 350.0f);
					}

					// a little noise, or dark skies show steps
					const float grain = noise_at(x, y + 20000) - 0.5f;
					const auto level = [&](const float v) { return static_cast<uint32_t>(std::clamp(v * 255.0f + 0.5f + grain, 0.0f, 255.0f)); };
					out[static_cast<size_t>(y) * WIDE + x] = 0xFF000000u | level(c.r) << 16 | level(c.g) << 8 | level(c.b);
				}
			}
			return out;
		}

		// The value of an option of Remix as the settings files have it.
		std::string configured(const char* key, const char* otherwise)
		{
			std::string found = otherwise;
			for (const char* name : { "rtx.conf", "user.conf" })
			{
				std::ifstream file(std::filesystem::path(shared::globals::root_path) / name);
				for (std::string line; std::getline(file, line); )
				{
					const auto from = line.find_first_not_of(" \t"), equals = line.find('=');
					if (from == std::string::npos || equals == std::string::npos || line[from] == '#') {
						continue;
					}
					const auto to = line.find_last_not_of(" \t", equals - 1), value = line.find_first_not_of(" \t", equals + 1);
					if (to != std::string::npos && value != std::string::npos && line.substr(from, to - from + 1) == key) {
						found = line.substr(value, line.find_last_not_of(" \t\r") - value + 1);
					}
				}
			}
			return found;
		}

		/*
		 * Remix Plus can be switched between its Numos sky and none while the game runs, and says so nowhere but in its log: one line
		 * with its settings at the first frame, and one for each change. Without a log it is as in the settings files.
		 */
		class numos_watch
		{
		public:
			bool on()
			{
				const auto now = GetTickCount64();
				if (now >= m_next) {
					m_next = now + 500;
					look();
				}
				return m_on;
			}

		private:
			void look()
			{
				const auto root = std::filesystem::path(shared::globals::root_path);
				if (!m_started) {
					m_started = true;
					m_on = configured("rtx.skyMode", "0") == "1";
				}

				std::ifstream log(root / "rtx-remix" / "logs" / "remix-dxvk.log", std::ios::binary);
				if (!log) {
					return;
				}
				log.seekg(0, std::ios::end);
				const auto size = static_cast<std::streamoff>(log.tellg());
				if (size < m_read) {
					m_read = 0;
				}
				if (size == m_read) {
					return;
				}
				std::string text(static_cast<size_t>(size - m_read), '\0');
				log.seekg(m_read);
				log.read(text.data(), static_cast<std::streamsize>(text.size()));
				text.resize(static_cast<size_t>(log.gcount()));
				const auto whole = text.rfind('\n');
				if (whole == std::string::npos) {
					return;
				}
				m_read += static_cast<std::streamoff>(whole) + 1;
				text.resize(whole + 1);

				std::istringstream lines(text);
				for (std::string line; std::getline(lines, line); )
				{
					if (line.find("[Session]") == std::string::npos)
					{
						// Only Remix Plus writes such a line, and does so before it names its version.
						if (!m_plus && line.find("DXVK_Remix:") != std::string::npos) {
							m_on = false;
						}
						continue;
					}
					m_plus = true;
					int before = 0, mode = 0;
					const auto start = line.find("rtx.skyMode=");
					const auto change = line.find("rtx.skyMode ");
					if ((start != std::string::npos && sscanf_s(line.c_str() + start, "rtx.skyMode=%d", &mode) == 1)
						|| (change != std::string::npos && sscanf_s(line.c_str() + change, "rtx.skyMode %d -> %d", &before, &mode) == 2)) {
						m_on = mode == 1;
					}
				}
			}

			ULONGLONG m_next = 0;
			std::streamoff m_read = 0;
			bool m_started = false, m_plus = false, m_on = false;
		};

		struct painted
		{
			picture look;
			IDirect3DTexture9* texture = nullptr;
			std::vector<uint32_t> pixels;        // until it is in the texture
		};
		painted g_shown, g_next;                     // the second only while one turns into the other
		float g_share = 1.0f;                        // of the way to the second
		weather::scene g_scene{};
		float g_night = -1.0f;
		bool g_ready = false, g_was_active = false;
		std::future<painted> g_painting;

		void drop(painted& p)
		{
			if (p.texture) {
				p.texture->Release();
			}
			p = {};
		}

		bool upload(IDirect3DDevice9* dev, painted& p)
		{
			if (p.pixels.empty()) {
				return p.texture != nullptr;
			}
			if (!p.texture && FAILED(dev->CreateTexture(WIDE, HIGH, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &p.texture, nullptr))) {
				p.texture = nullptr;
				return false;
			}
			D3DLOCKED_RECT rect{};
			if (FAILED(p.texture->LockRect(0, &rect, nullptr, 0))) {
				return false;
			}
			for (int y = 0; y < HIGH; ++y) {
				memcpy(static_cast<uint8_t*>(rect.pBits) + static_cast<size_t>(y) * rect.Pitch, &p.pixels[static_cast<size_t>(y) * WIDE], WIDE * 4);
			}
			p.texture->UnlockRect(0);
			p.pixels = {};
			return true;
		}

		// On top of the automatic exposure, for whichever of the two tonemappers is in use.
		void set_exposure(const float stops, const std::function<void(const char*, const std::string&)>& set)
		{
			static float last = 0.0f;
			if (!set || (fabsf(stops - last) < 0.02f && (stops != 0.0f || last == 0.0f))) {
				return;
			}
			last = stops;
			static const float global = strtof(configured("rtx.tonemap.exposureBias", "0").c_str(), nullptr);
			static const float local = strtof(configured("rtx.localtonemap.exposure", "0.75").c_str(), nullptr);
			set("rtx.tonemap.exposureBias", std::format("{:.3f}", global + stops));
			set("rtx.localtonemap.exposure", std::format("{:.3f}", local * exp2f(stops)));
		}

		/*
		 * Remix has two kinds of fog. Its volumetric one looks different in each version and needs the Remix API, the plain fog of
		 * Direct3D works everywhere. It is only used for fog too thick for the volumetric one, which Remix judges by where the fog starts
		 * and ends. The fog itself goes by its density, so start and end are free to say so.
		 */
		void set_fog(IDirect3DDevice9* dev, const float dense, const rgb& horizon)
		{
			dev->SetRenderState(D3DRS_FOGENABLE, dense > 0.0f);
			if (dense <= 0.0f) {
				return;
			}
			constexpr float START = -1000000.0f, END = 0.01f, REMIX_COLOR_SCALE = 0.25f;
			const auto linear = [](const float v) { return powf((std::max)(v, 0.0f), 2.2f) / REMIX_COLOR_SCALE; };
			rgb c{ linear(horizon.r), linear(horizon.g), linear(horizon.b) };
			c = c * (1.0f / (std::max)({ c.r, c.g, c.b, 1.0f }));
			dev->SetRenderState(D3DRS_FOGVERTEXMODE, D3DFOG_NONE);
			dev->SetRenderState(D3DRS_FOGTABLEMODE, D3DFOG_EXP2);
			dev->SetRenderState(D3DRS_FOGCOLOR, D3DCOLOR_COLORVALUE(c.r, c.g, c.b, 1.0f));
			dev->SetRenderState(D3DRS_FOGSTART, std::bit_cast<DWORD>(START));
			dev->SetRenderState(D3DRS_FOGEND, std::bit_cast<DWORD>(END));
			dev->SetRenderState(D3DRS_FOGDENSITY, std::bit_cast<DWORD>(dense));
		}

		struct vertex { float x, y, z, nx, ny, nz, u, v; };

		constexpr int AROUND = 48, DOWN = 24;
		constexpr float RADIUS = 60000.0f;           // far beyond the near plane, or Remix gets no light from the sky

		const std::vector<vertex>& dome()
		{
			static const auto mesh = [] {
				std::vector<vertex> out;
				const auto at = [&](const int x, const int y) {
					const float u = static_cast<float>(x) / AROUND, v = static_cast<float>(y) / DOWN;
					const D3DVECTOR d = towards(90.0f - v * 180.0f, u * 360.0f);
					return vertex{ d.x * RADIUS, d.y * RADIUS, d.z * RADIUS, -d.x, -d.y, -d.z, u, v };
				};
				for (int y = 0; y < DOWN; ++y) {
					for (int x = 0; x < AROUND; ++x) {
						for (const auto [i, j] : { std::pair{ 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 0 }, { 1, 1 }, { 0, 1 } }) {
							out.push_back(at(x + i, y + j));
						}
					}
				}
				return out;
			}();
			return mesh;
		}

		// Has to be a real vertex buffer: Remix lets go of the vertices of DrawPrimitiveUP before it gets to drawing the sky.
		IDirect3DVertexBuffer9* dome_buffer(IDirect3DDevice9* dev)
		{
			static IDirect3DVertexBuffer9* buffer = nullptr;
			if (buffer) {
				return buffer;
			}
			const auto bytes = static_cast<UINT>(dome().size() * sizeof(vertex));
			void* to = nullptr;
			if (FAILED(dev->CreateVertexBuffer(bytes, D3DUSAGE_WRITEONLY, 0, D3DPOOL_MANAGED, &buffer, nullptr))) {
				return buffer = nullptr;
			}
			if (FAILED(buffer->Lock(0, 0, &to, 0))) {
				buffer->Release();
				return buffer = nullptr;
			}
			memcpy(to, dome().data(), bytes);
			buffer->Unlock();
			return buffer;
		}
	}

	void runtime_is(const runtime which)
	{
		g_runtime = which;
	}

	bool active()
	{
		static numos_watch numos;
		switch (static_cast<int>(settings::value(settings::basic_sky)))
		{
		case 1: return true;
		case 2: return false;
		default: return g_runtime == runtime::standard || !numos.on();
		}
	}

	void update(const weather::scene& now, const bool at_once, const float seconds, const std::function<void(const char*, const std::string&)>& set)
	{
		const bool is_active = active();
		if (std::exchange(g_was_active, is_active) != is_active) {
			shared::common::log("Weather", is_active ? "Numos sky not active, using the built-in sky" : "Numos sky active, built-in sky off",
				shared::common::LOG_TYPE::LOG_TYPE_DEFAULT, true);
			if (!is_active) {
				set_exposure(0.0f, set);
			}
		}
		if (!is_active) {
			return;
		}

		const float night = settings::value(settings::night_brightness);
		const bool other = !g_ready || now != g_scene || (now.time == weather::daytime::night && night != g_night);
		const auto make = [now] { painted p; p.look = picture_of(now); p.pixels = paint(p.look); return p; };
		const float fade = settings::value(settings::weather_fade);
		if (other && (at_once || !g_ready || fade <= 0.0f || now.time != g_scene.time || night != g_night))
		{
			if (g_painting.valid()) {
				g_painting.get();
			}
			auto p = make();
			p.texture = std::exchange(g_shown.texture, nullptr);
			g_shown = std::move(p);
			drop(g_next);
			g_share = 1.0f;
			g_ready = true;
			g_scene = now;
			g_night = night;
		}
		else if (other && g_share >= 1.0f && !g_painting.valid())
		{
			g_painting = std::async(std::launch::async, make);
			g_scene = now;
		}

		if (g_painting.valid() && g_painting.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
			g_next = g_painting.get();
			g_share = 0.0f;
		}
		else if (g_share < 1.0f)
		{
			g_share = std::min(g_share + seconds / (std::max)(fade, 0.01f), 1.0f);
			if (g_share >= 1.0f) {
				std::swap(g_shown, g_next);
				drop(g_next);
			}
		}

		set_exposure(g_share < 1.0f ? mix(g_shown.look.exposure, g_next.look.exposure, g_share) : g_shown.look.exposure, set);
	}

	bool draw(IDirect3DDevice9* dev, const D3DVECTOR& camera, const DWORD light)
	{
		if (!g_was_active || !g_ready || !upload(dev, g_shown)) {
			return false;
		}
		auto* mesh = dome_buffer(dev);
		if (!mesh) {
			return false;
		}
		const bool fading = g_share < 1.0f && upload(dev, g_next);

		D3DVIEWPORT9 port{};
		dev->GetViewport(&port);
		auto far_end = port;
		far_end.MinZ = far_end.MaxZ = 1.0f;
		dev->SetViewport(&far_end);
		D3DMATRIX world{};
		world._11 = world._22 = world._33 = world._44 = 1.0f;
		world._41 = camera.x; world._42 = camera.y; world._43 = camera.z;
		dev->SetTransform(D3DTS_WORLD, &world);
		dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
		dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
		dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
		dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
		dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
		dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);

		dev->SetStreamSource(0, mesh, 0, sizeof(vertex));

		const auto layer = [&](IDirect3DTexture9* texture, const float share)
		{
			dev->SetRenderState(D3DRS_ALPHABLENDENABLE, share < 1.0f);
			dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
			dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
			dev->SetRenderState(D3DRS_TEXTUREFACTOR, static_cast<DWORD>(share * 255.0f + 0.5f) << 24 | 0x00FFFFFFu);
			dev->SetTexture(0, texture);
			dev->DrawPrimitive(D3DPT_TRIANGLELIST, 0, static_cast<UINT>(dome().size() / 3));
		};
		layer(g_shown.texture, 1.0f);
		if (fading) {
			layer(g_next.texture, g_share);
		}
		dev->SetViewport(&port);
		dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
		dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);

		const auto& a = g_shown.look;
		const auto& b = fading ? g_next.look : a;
		const float share = fading ? g_share : 0.0f;

		// A fiftieth of what is behind comes through at the end of what can be seen. Thin fog is far fog, so it fades by its density.
		constexpr float UNITS_PER_METER = 21.76f;
		const auto density = [](const picture& p) { return p.visibility > 0.0f ? 1.98f / (p.visibility * UNITS_PER_METER) : 0.0f; };
		set_fog(dev, mix(density(a), density(b), share), mix(a.rim, b.rim, share));

		const auto from = towards(mix(a.up, b.up, share), mix(a.turn, b.turn, share));
		const rgb strength = mix(a.light, b.light, share);
		// Remix keeps a light for good once it has been the same for long, unless the Remix API could tell it not to.
		static bool odd = false;
		odd = !odd;
		const float nudge = g_runtime == runtime::unknown && odd ? 0.0001f : 0.0f;
		D3DLIGHT9 sun{};
		sun.Type = D3DLIGHT_DIRECTIONAL;
		sun.Diffuse = { strength.r, strength.g, strength.b, 1.0f };
		sun.Direction = { -from.x + nudge, -from.y, -from.z };
		return SUCCEEDED(dev->SetLight(light, &sun)) && SUCCEEDED(dev->LightEnable(light, TRUE));
	}
}
