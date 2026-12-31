#include "std_include.hpp"

#include "rain.hpp"
#include "weather.hpp"

#include <array>

namespace comp::rain
{
	namespace
	{
		constexpr int DROPS = 5000;
		constexpr float SIDE = 1500.0f, HEIGHT = 1000.0f;       // of the box
		constexpr float BELOW = 170.0f, AHEAD = 420.0f;         // where its middle is, from the camera
		constexpr float SPEED = 850.0f;                         // units per second
		constexpr float WIND_X = 0.11f, WIND_Z = 0.06f;         // as shares of that
		constexpr float EXPOSURE = 1.0f / 28.0f;                // the time a streak shows
		constexpr float CAMERA_SHARE = 0.5f, CAMERA_FASTEST = 1400.0f, CAMERA_CUT = 400.0f;
		constexpr float WIDTH = 0.8f;
		constexpr float THINNEST = 0.75f;                       // of 640; what is thinner is drawn this wide, but fainter
		constexpr float NEAR_FROM = 45.0f, NEAR_TO = 150.0f, FAR_FROM = 650.0f, FAR_TO = 1100.0f;

		// The texture has a column for every brightness, since a vertex has no colour here.
		constexpr int LEVELS = 32, ACROSS = 8, ALONG = 32;
		constexpr uint32_t COLOUR = 0x00CCDDF2u, STRENGTH = 0xC0u;

		struct vertex { float x, y, z, nx, ny, nz, u, v; };
		struct drop { float x, y, z, speed, light; };

		IDirect3DTexture9* s_texture = nullptr;
		std::vector<vertex> s_vertices;

		const std::array<drop, DROPS>& drops()
		{
			static const auto all = []
			{
				std::array<drop, DROPS> a{};
				uint32_t seed = 12345;
				const auto random = [&] {
					seed = seed * 1103515245u + 12345u;
					return static_cast<float>((seed >> 16) & 0x7FFFu) / 32768.0f;
				};
				for (auto& d : a) {
					d = { random() * SIDE, random() * HEIGHT, random() * SIDE, 0.85f + random() * 0.3f, 0.45f + random() * 0.55f };
				}
				return a;
			}();
			return all;
		}

		bool ensure_texture(IDirect3DDevice9* dev)
		{
			if (s_texture) {
				return true;
			}
			D3DLOCKED_RECT rect{};
			if (FAILED(dev->CreateTexture(LEVELS * ACROSS, ALONG, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &s_texture, nullptr))) {
				s_texture = nullptr;
				return false;
			}
			if (FAILED(s_texture->LockRect(0, &rect, nullptr, 0))) {
				release();
				return false;
			}
			for (int y = 0; y < ALONG; ++y)
			{
				auto* row = reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(rect.pBits) + y * rect.Pitch);
				// thins out towards the upper end, short and round at the lower one
				const float t = static_cast<float>(y) / (ALONG - 1);
				const float along = std::min(t / 0.55f, 1.0f) * std::min((1.0f - t) / 0.12f, 1.0f);
				for (int x = 0; x < LEVELS * ACROSS; ++x)
				{
					const float s = static_cast<float>(x % ACROSS) / (ACROSS - 1) * 2.0f - 1.0f;
					const float share = along * (1.0f - s * s) * static_cast<float>(x / ACROSS + 1) / LEVELS;
					row[x] = (static_cast<uint32_t>(share * 255.0f + 0.5f) << 24) | 0x00FFFFFFu;
				}
			}
			s_texture->UnlockRect(0);
			return true;
		}

		float smooth(const float from, const float to, const float at)
		{
			const float t = std::clamp((at - from) / (to - from), 0.0f, 1.0f);
			return t * t * (3.0f - 2.0f * t);
		}

		// To the copy of `at` that is nearest to `middle`, with copies every `size`.
		float around(const double at, const float middle, const float size)
		{
			const double from = static_cast<double>(middle) - size * 0.5;
			return static_cast<float>(from + (at - from) - std::floor((at - from) / size) * size);
		}

		// How far the rain has fallen, and how the camera moves, evened out.
		struct motion
		{
			double fallen = 0.0;
			D3DVECTOR camera{};
		};

		const motion& advance(const D3DVECTOR& eye)
		{
			static motion now;
			static D3DVECTOR last = eye;
			static auto then = std::chrono::steady_clock::now();
			const auto time = std::chrono::steady_clock::now();
			const float seconds = std::chrono::duration<float>(time - then).count();
			if (seconds < 0.001f) {
				return now;
			}
			then = time;
			const D3DVECTOR step{ eye.x - last.x, eye.y - last.y, eye.z - last.z };
			last = eye;
			now.fallen += std::min(seconds, 0.1f) * SPEED;

			const float length = sqrtf(step.x * step.x + step.y * step.y + step.z * step.z);
			if (length > CAMERA_CUT || seconds > 0.25f) {
				now.camera = {};
				return now;
			}
			const float limit = std::min(1.0f, CAMERA_FASTEST * seconds / std::max(length, 0.001f)) / seconds;
			const float share = 1.0f - expf(-seconds / 0.2f);
			now.camera.x += (step.x * limit - now.camera.x) * share;
			now.camera.y += (step.y * limit - now.camera.y) * share;
			now.camera.z += (step.z * limit - now.camera.z) * share;
			return now;
		}

		// Rain has no colour of its own: it shows the light around it.
		float daylight()
		{
			switch (weather::chosen_time())
			{
			case weather::daytime::night: return 0.075f;
			case weather::daytime::sunset: return 0.26f;
			default: return 0.40f;
			}
		}

		float lamplight(const D3DVECTOR& at, const std::span<const lamp> lamps)
		{
			float sum = 0.0f;
			for (const auto& l : lamps)
			{
				const float x = at.x - l.centre.x, y = at.y - l.centre.y, z = at.z - l.centre.z;
				const float squared = x * x + y * y + z * z;
				const float ahead = x * l.ahead.x + y * l.ahead.y + z * l.ahead.z;
				if (ahead <= 0.0f || squared > 1000.0f * 1000.0f) {
					continue;
				}
				sum += smooth(0.80f, 0.97f, ahead / sqrtf(squared + 1.0f)) / (1.0f + squared / (260.0f * 260.0f));
			}
			return sum * 1.4f;
		}
	}

	void draw(IDirect3DDevice9* dev, const D3DMATRIX& view, const D3DVECTOR& eye, const float focal, const float amount,
	          const std::span<const lamp> lamps)
	{
		const auto& moved = advance(eye);
		const int count = static_cast<int>(std::clamp(amount, 0.0f, 1.0f) * DROPS);
		if (count <= 0 || focal <= 0.0f || !ensure_texture(dev)) {
			return;
		}

		// The box sits ahead of the camera, along the ground.
		const float flat = std::max(sqrtf(view._13 * view._13 + view._33 * view._33), 0.001f);
		const D3DVECTOR middle{ eye.x + view._13 / flat * AHEAD, eye.y - BELOW, eye.z + view._33 / flat * AHEAD };
		const float day = daylight();
		const float thinnest = THINNEST / focal;

		s_vertices.clear();
		for (int i = 0; i < count; ++i)
		{
			const auto& d = drops()[static_cast<size_t>(i)];
			const double fallen = moved.fallen * d.speed;
			const D3DVECTOR low{ around(d.x + fallen * WIND_X, middle.x, SIDE), around(d.y - fallen, middle.y, HEIGHT),
				around(d.z + fallen * WIND_Z, middle.z, SIDE) };
			const float depth = low.x * view._13 + low.y * view._23 + low.z * view._33 + view._43;
			const float shown = smooth(NEAR_FROM, NEAR_TO, depth) * (1.0f - smooth(FAR_FROM, FAR_TO, depth));
			if (shown <= 0.0f) {
				continue;
			}

			// Along the way it moves past the camera.
			const float speed = SPEED * d.speed;
			const D3DVECTOR streak{ (speed * WIND_X - moved.camera.x * CAMERA_SHARE) * EXPOSURE, (-speed - moved.camera.y * CAMERA_SHARE) * EXPOSURE,
				(speed * WIND_Z - moved.camera.z * CAMERA_SHARE) * EXPOSURE };
			const D3DVECTOR high{ low.x - streak.x, low.y - streak.y, low.z - streak.z };

			// Across it and across the line of sight.
			const D3DVECTOR sight{ low.x - eye.x, low.y - eye.y, low.z - eye.z };
			D3DVECTOR side{ streak.y * sight.z - streak.z * sight.y, streak.z * sight.x - streak.x * sight.z, streak.x * sight.y - streak.y * sight.x };
			const float length = sqrtf(side.x * side.x + side.y * side.y + side.z * side.z);
			if (length < 0.01f) {
				continue;
			}
			const float width = std::max(WIDTH, thinnest * depth);
			const float half = width * 0.5f / length;
			side = { side.x * half, side.y * half, side.z * half };

			const float light = (day + lamplight(low, lamps)) * d.light * shown * std::max(WIDTH / width, 0.35f);
			const int level = static_cast<int>(light * LEVELS + 0.5f) - 1;
			if (level < 0) {
				continue;
			}
			const float column = static_cast<float>(std::min(level, LEVELS - 1) * ACROSS);
			const float left = (column + 0.5f) / (LEVELS * ACROSS), right = (column + ACROSS - 0.5f) / (LEVELS * ACROSS);
			const auto corner = [&](const D3DVECTOR& at, const float s, const float v) {
				return vertex{ at.x + side.x * s, at.y + side.y * s, at.z + side.z * s, -view._13, -view._23, -view._33, s < 0.0f ? left : right, v };
			};
			constexpr float TOP = 0.5f / ALONG, BOTTOM = 1.0f - TOP;
			const vertex a = corner(high, -1.0f, TOP), b = corner(high, 1.0f, TOP), c = corner(low, 1.0f, BOTTOM), e = corner(low, -1.0f, BOTTOM);
			s_vertices.insert(s_vertices.end(), { a, b, c, a, c, e });
		}
		if (s_vertices.empty()) {
			return;
		}

		D3DMATRIX world{};
		world._11 = world._22 = world._33 = world._44 = 1.0f;
		dev->SetTransform(D3DTS_WORLD, &world);
		dev->SetTexture(0, s_texture);
		dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
		dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
		dev->SetRenderState(D3DRS_TEXTUREFACTOR, (STRENGTH << 24) | COLOUR);
		dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
		dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
		dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
		dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
		dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, static_cast<UINT>(s_vertices.size() / 3), s_vertices.data(), sizeof(vertex));
	}

	void release()
	{
		if (s_texture) {
			s_texture->Release();
			s_texture = nullptr;
		}
	}
}
