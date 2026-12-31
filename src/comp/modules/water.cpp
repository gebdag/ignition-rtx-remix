#include "std_include.hpp"

#include "water.hpp"
#include "comp/game/frame_times.hpp"
#include "comp/settings.hpp"

#include <filesystem>
#include <fstream>

namespace comp::water
{
	namespace
	{
		// What a mod's materials for the two go by: the hashes of these single texels.
		constexpr uint32_t WATER_TEXEL = 0xFF1A6E7Eu, FOAM_TEXEL = 0xFFEAF2F0u;

		constexpr float GRAVITY = 9.81f;
		constexpr float SINK = 15.0f;                 // how deep boats lie in the water, from where the game has them
		constexpr float HULL = 130.0f;                // waves are felt over this much of the water around a boat
		constexpr float FOAM_ABOVE = 1.2f;
		constexpr float WASH = 11.0f;                 // how far the foam runs up and down the beach
		constexpr float WASH_SECONDS = 6.5f;

		struct vertex { float x, y, z, nx, ny, nz, u, v; };
		struct wave { float k, height, dir_x, dir_z, sharp; };
		struct foam_point { float x, z, out_x, out_z, u, v; };

		// A mesh and what each of its corners has of each wave: height times sine and cosine of where it is in it.
		struct body
		{
			std::vector<vertex> rest, now;
			std::vector<uint32_t> indices;
			std::vector<std::vector<float>> sines, cosines;
			std::vector<float> rise, move_x, move_z, slope_x, slope_z;
			IDirect3DVertexBuffer9* vertices = nullptr;
			IDirect3DIndexBuffer9* triangles = nullptr;
			IDirect3DTexture9* texture = nullptr;
			bool filled = false;
		};

		struct sea
		{
			std::vector<wave> waves;
			body surface, foam;
			std::vector<foam_point> strip;
			uint32_t bed = ~0u;
			std::vector<uint32_t> floating;
			float level = 0.0f, repeat = 1.0f, metre = 1.0f;
		};

		struct { bool shown = false, known = false, computed = false, still = false; float at[3]{}; } s_now;

		void settle(body& b, const std::vector<wave>& waves, const std::vector<float>& shares)
		{
			const size_t n = b.rest.size(), w = waves.size();
			b.now = b.rest;
			b.sines.assign(w, std::vector<float>(n));
			b.cosines.assign(w, std::vector<float>(n));
			for (size_t k = 0; k < w; ++k)
			{
				for (size_t i = 0; i < n; ++i)
				{
					const double at = waves[k].k * (static_cast<double>(b.rest[i].x) * waves[k].dir_x + static_cast<double>(b.rest[i].z) * waves[k].dir_z);
					const double a = waves[k].height * shares[i * w + k];
					b.sines[k][i] = static_cast<float>(a * sin(at));
					b.cosines[k][i] = static_cast<float>(a * cos(at));
				}
			}
			for (auto* v : { &b.rise, &b.move_x, &b.move_z, &b.slope_x, &b.slope_z }) {
				v->assign(n, 0.0f);
			}
		}

		bool read(const std::filesystem::path& path, sea& s)
		{
			std::ifstream in(path, std::ios::binary);
			const auto take = [&in](void* to, const size_t bytes) { return static_cast<bool>(in.read(static_cast<char*>(to), static_cast<std::streamsize>(bytes))); };
			char magic[4]{};
			struct { uint32_t waves, corners, indices, foam_corners, foam_indices, bed, floating; float level, repeat, metre; } head{};
			if (!take(magic, 4) || memcmp(magic, "IGW1", 4) != 0 || !take(&head, sizeof(head)) || !head.waves || head.waves > 16 || !head.corners || head.corners > 500000
				|| head.indices > 3000000 || head.indices % 3 || head.foam_corners > 500000 || head.foam_indices > 3000000 || head.foam_indices % 3 || head.floating > 256
				|| head.repeat <= 0.0f || head.metre <= 0.0f) {
				return false;
			}
			s.waves.resize(head.waves);
			std::vector<float> corners(head.corners * (2 + head.waves)), foam(head.foam_corners * (6 + head.waves));
			s.surface.indices.resize(head.indices);
			s.foam.indices.resize(head.foam_indices);
			s.floating.resize(head.floating);
			if (!take(s.waves.data(), s.waves.size() * sizeof(wave)) || !take(corners.data(), corners.size() * 4) || !take(s.surface.indices.data(), head.indices * 4)
				|| !take(foam.data(), foam.size() * 4) || !take(s.foam.indices.data(), head.foam_indices * 4) || (head.floating && !take(s.floating.data(), head.floating * 4))
				|| std::ranges::any_of(s.surface.indices, [&](const uint32_t i) { return i >= head.corners; })
				|| std::ranges::any_of(s.foam.indices, [&](const uint32_t i) { return i >= head.foam_corners; })) {
				return false;
			}
			s.level = head.level;
			s.repeat = head.repeat;
			s.metre = head.metre;

			std::vector<float> shares;
			for (size_t i = 0; i < head.corners; ++i)
			{
				const float* c = &corners[i * (2 + head.waves)];
				s.surface.rest.push_back({ c[0], s.level, c[1], 0.0f, 1.0f, 0.0f, c[0] / s.repeat, c[1] / s.repeat });
				shares.insert(shares.end(), c + 2, c + 2 + head.waves);
			}
			settle(s.surface, s.waves, shares);
			shares.clear();
			for (size_t i = 0; i < head.foam_corners; ++i)
			{
				const float* c = &foam[i * (6 + head.waves)];
				s.strip.push_back({ c[0], c[1], c[2], c[3], c[4], c[5] });
				s.foam.rest.push_back({ c[0], s.level + FOAM_ABOVE, c[1], 0.0f, 1.0f, 0.0f, c[4], c[5] });
				shares.insert(shares.end(), c + 6, c + 6 + head.waves);
			}
			settle(s.foam, s.waves, shares);
			s.bed = head.bed;
			return true;
		}

		// Null when no mod has any.
		sea* loaded()
		{
			static sea s;
			static const bool found = [] {
				std::error_code error;
				const auto mods = std::filesystem::path(shared::globals::root_path) / "rtx-remix" / "mods";
				for (std::filesystem::directory_iterator i(mods, error), end; !error && i != end; i.increment(error))
				{
					if (sea one; read(i->path() / "water.bin", one))
					{
						s = std::move(one);
						shared::common::log("Water", std::format("loaded a water surface with {} triangles and {} waves", s.surface.indices.size() / 3, s.waves.size()),
							shared::common::LOG_TYPE::LOG_TYPE_GREEN, true);
						return true;
					}
				}
				return false;
			}();
			return found ? &s : nullptr;
		}

		void compute(body& b, const std::vector<wave>& waves, const float metre, const double seconds)
		{
			const size_t n = b.rest.size();
			for (auto* v : { &b.rise, &b.move_x, &b.move_z, &b.slope_x, &b.slope_z }) {
				std::ranges::fill(*v, 0.0f);
			}
			float* const rise = b.rise.data(), * const mx = b.move_x.data(), * const mz = b.move_z.data(), * const sx = b.slope_x.data(), * const sz = b.slope_z.data();
			for (size_t k = 0; k < waves.size(); ++k)
			{
				const auto& w = waves[k];
				const double turn = fmod(sqrt(static_cast<double>(GRAVITY) * metre * w.k) * seconds, 6.283185307179586);     // of waves on deep water
				const float c = static_cast<float>(cos(turn)), s = static_cast<float>(sin(turn));
				const float px = -w.sharp * w.dir_x, pz = -w.sharp * w.dir_z, gx = w.k * w.dir_x, gz = w.k * w.dir_z;
				const float* const sine = b.sines[k].data(), * const cosine = b.cosines[k].data();
				for (size_t i = 0; i < n; ++i)
				{
					const float up = sine[i] * c - cosine[i] * s, along = cosine[i] * c + sine[i] * s;
					rise[i] += up;
					// crests are drawn together: a corner ahead of one moves back, one behind it forward
					mx[i] -= px * along; mz[i] -= pz * along;
					sx[i] += gx * along; sz[i] += gz * along;
				}
			}
			for (size_t i = 0; i < n; ++i)
			{
				const auto& from = b.rest[i];
				auto& to = b.now[i];
				to.x = from.x + mx[i];
				to.y = from.y + rise[i];
				to.z = from.z + mz[i];
				const float l = 1.0f / sqrtf(1.0f + sx[i] * sx[i] + sz[i] * sz[i]);
				to.nx = -sx[i] * l; to.ny = l; to.nz = -sz[i] * l;
			}
			b.filled = false;
		}

		void compute(sea& s)
		{
			if (std::exchange(s_now.computed, true)) {
				return;
			}
			if (!settings::on(settings::water_waves))
			{
				if (!std::exchange(s_now.still, true)) {
					for (auto* b : { &s.surface, &s.foam }) {
						b->now = b->rest;
						b->filled = false;
					}
				}
				return;
			}
			s_now.still = false;
			static const double start = game::frame_times::now();
			const double seconds = (game::frame_times::now() - start) / 1000.0;
			compute(s.surface, s.waves, s.metre, seconds);
			compute(s.foam, s.waves, s.metre, seconds);
			for (size_t i = 0; i < s.strip.size(); ++i)
			{
				const auto& p = s.strip[i];
				const float at = static_cast<float>(fmod(seconds / WASH_SECONDS, 1.0)) * 6.2831853f;
				const float wash = WASH * (0.7f * sinf(at + p.u * 1.9f) + 0.3f * sinf(2.0f * at - p.u * 3.1f));
				s.foam.now[i].x += p.out_x * wash;
				s.foam.now[i].z += p.out_z * wash;
			}
		}

		bool fill(IDirect3DDevice9* dev, body& b, const uint32_t texel)
		{
			if (b.rest.empty() || b.indices.empty()) {
				return false;
			}
			const auto bytes = static_cast<UINT>(b.now.size() * sizeof(vertex)), index_bytes = static_cast<UINT>(b.indices.size() * sizeof(uint32_t));
			void* to = nullptr;
			if (!b.vertices)
			{
				b.filled = false;
				if (FAILED(dev->CreateVertexBuffer(bytes, D3DUSAGE_WRITEONLY, 0, D3DPOOL_MANAGED, &b.vertices, nullptr))) {
					b.vertices = nullptr;
					return false;
				}
			}
			if (!b.triangles)
			{
				if (FAILED(dev->CreateIndexBuffer(index_bytes, D3DUSAGE_WRITEONLY, D3DFMT_INDEX32, D3DPOOL_MANAGED, &b.triangles, nullptr))) {
					b.triangles = nullptr;
					return false;
				}
				if (FAILED(b.triangles->Lock(0, index_bytes, &to, 0))) {
					b.triangles->Release();
					b.triangles = nullptr;
					return false;
				}
				memcpy(to, b.indices.data(), index_bytes);
				b.triangles->Unlock();
			}
			if (!b.texture)
			{
				D3DLOCKED_RECT rect{};
				if (FAILED(dev->CreateTexture(1, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &b.texture, nullptr))) {
					b.texture = nullptr;
					return false;
				}
				if (SUCCEEDED(b.texture->LockRect(0, &rect, nullptr, 0))) {
					*static_cast<uint32_t*>(rect.pBits) = texel;
					b.texture->UnlockRect(0);
				}
			}
			if (!b.filled)
			{
				if (FAILED(b.vertices->Lock(0, bytes, &to, 0))) {
					return false;
				}
				memcpy(to, b.now.data(), bytes);
				b.vertices->Unlock();
				b.filled = true;
			}
			return true;
		}
	}

	bool is_bed(const uint32_t asset)
	{
		const auto* s = loaded();
		return s && s->bed == asset;
	}

	bool place(const D3DMATRIX& world)
	{
		if (std::exchange(s_now.shown, true)) {
			return false;
		}
		s_now.known = true;
		for (int c = 0; c < 3; ++c) {
			s_now.at[c] = world.m[3][c];
		}
		return true;
	}

	void float_on(const uint32_t asset, D3DMATRIX& world)
	{
		auto* s = loaded();
		if (!s || !s_now.known || !std::ranges::contains(s->floating, asset)) {
			return;
		}
		compute(*s);
		const auto& b = s->surface;
		const float x = world._41 - s_now.at[0], z = world._43 - s_now.at[2];
		float total = 0.0f, rise = 0.0f, tilt_x = 0.0f, tilt_z = 0.0f;
		if (!s_now.still)
		{
			for (size_t i = 0; i < b.rest.size(); ++i)
			{
				const float dx = b.rest[i].x - x, dz = b.rest[i].z - z, near_by = 1.0f - (dx * dx + dz * dz) / (HULL * HULL);
				if (near_by > 0.0f) {
					total += near_by; rise += near_by * b.rise[i]; tilt_x += near_by * b.slope_x[i]; tilt_z += near_by * b.slope_z[i];
				}
			}
			if (total > 0.0f) {
				rise /= total; tilt_x /= total; tilt_z /= total;
			}
		}
		// leaning with the slope of the water; for angles this small a shear does
		for (int r = 0; r < 3; ++r)
		{
			const float vx = world.m[r][0], vy = world.m[r][1], vz = world.m[r][2];
			world.m[r][0] = vx - tilt_x * vy;
			world.m[r][1] = vy + tilt_x * vx + tilt_z * vz;
			world.m[r][2] = vz - tilt_z * vy;
		}
		world._42 += rise - SINK;
	}

	void draw(IDirect3DDevice9* dev)
	{
		s_now.computed = false;
		auto* s = loaded();
		if (!s || !std::exchange(s_now.shown, false)) {
			return;
		}
		compute(*s);
		s_now.computed = false;

		D3DMATRIX world{};
		world._11 = world._22 = world._33 = world._44 = 1.0f;
		world._41 = s_now.at[0]; world._42 = s_now.at[1]; world._43 = s_now.at[2];
		dev->SetTransform(D3DTS_WORLD, &world);
		dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
		dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
		dev->SetRenderState(D3DRS_TEXTUREFACTOR, 0xFFFFFFFFu);
		dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
		dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
		dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ZERO);
		dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
		for (auto* b : { &s->surface, &s->foam })
		{
			if (!fill(dev, *b, b == &s->foam ? FOAM_TEXEL : WATER_TEXEL)) {
				continue;
			}
			dev->SetTexture(0, b->texture);
			dev->SetStreamSource(0, b->vertices, 0, sizeof(vertex));
			dev->SetIndices(b->triangles);
			dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, static_cast<UINT>(b->now.size()), 0, static_cast<UINT>(b->indices.size() / 3));
		}
	}

	void release()
	{
		if (auto* s = loaded())
		{
			for (auto* b : { &s->surface, &s->foam })
			{
				if (b->vertices) { b->vertices->Release(); b->vertices = nullptr; }
				if (b->triangles) { b->triangles->Release(); b->triangles = nullptr; }
				if (b->texture) { b->texture->Release(); b->texture = nullptr; }
			}
		}
	}
}
