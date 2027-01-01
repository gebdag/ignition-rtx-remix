#include "std_include.hpp"
#include "lights.hpp"

namespace comp::lights
{
	namespace
	{
		// As in remix_c.h. The last two values of light_info are only read by Remix Plus.
		enum struct_type : int32_t { LIGHT_INFO = 6, DISTANT = 7, SPHERE = 11 };

		struct light_info
		{
			int32_t type = LIGHT_INFO;
			void* next = nullptr;
			uint64_t hash = 0;
			D3DVECTOR radiance{};
			uint32_t dynamic = 1, ignore_view_model = 0;
		};

		struct sphere_info
		{
			int32_t type = SPHERE;
			void* next = nullptr;
			D3DVECTOR position{};
			float radius = 0.0f;
			uint32_t shaped = 0;
			D3DVECTOR direction{};
			float cone_degrees = 180.0f, cone_softness = 0.0f, focus = 0.0f;
			float volumetric = 1.0f;
		};

		struct distant_info
		{
			int32_t type = DISTANT;
			void* next = nullptr;
			D3DVECTOR direction{};
			float degrees = 2.0f;
			float volumetric = 1.0f;
		};

		using handle = void*;
		int(__stdcall* create)(const light_info*, handle*) = nullptr;
		int(__stdcall* update)(handle, const light_info*) = nullptr;
		int(__stdcall* destroy)(handle) = nullptr;
		int(__stdcall* draw)(handle) = nullptr;
		int(__stdcall* apply)() = nullptr;

		struct light { handle made = nullptr; bool wanted = false; };
		std::unordered_map<uint32_t, light> all;

		D3DVECTOR normalized(const D3DVECTOR& v)
		{
			const float length = sqrtf(v.x * v.x + v.y * v.y + v.z * v.z);
			return length > 1e-6f ? D3DVECTOR{ v.x / length, v.y / length, v.z / length } : D3DVECTOR{ 0.0f, -1.0f, 0.0f };
		}

		void show(const uint32_t id, light_info& info)
		{
			constexpr uint64_t OURS = 0x49474E4C00000000ull;
			info.hash = OURS | id;
			auto& l = all[id];
			if (l.made && update) {
				update(l.made, &info);
			}
			else
			{
				if (l.made) {
					destroy(std::exchange(l.made, nullptr));
				}
				if (create(&info, &l.made) != 0) {
					l.made = nullptr;
				}
			}
			if (l.made) {
				draw(l.made);
			}
			l.wanted = true;
		}
	}

	void connect(void* create_, void* update_, void* destroy_, void* draw_, void* apply_)
	{
		create = reinterpret_cast<decltype(create)>(create_);
		update = reinterpret_cast<decltype(update)>(update_);
		destroy = reinterpret_cast<decltype(destroy)>(destroy_);
		draw = reinterpret_cast<decltype(draw)>(draw_);
		apply = reinterpret_cast<decltype(apply)>(apply_);
	}

	void add(const uint32_t id, const D3DVECTOR& at, const float radius, const float reach, const D3DVECTOR& colour, const cone* shape)
	{
		if (!create) {
			return;
		}
		// What Remix itself takes for the end of a light.
		constexpr float LEFT_AT_THE_END = 0.01f, PI = 3.14159265f;
		const float strength = LEFT_AT_THE_END * reach * reach / (PI * radius * radius);

		sphere_info sphere;
		sphere.position = at;
		sphere.radius = radius;
		if (shape)
		{
			sphere.shaped = 1;
			sphere.direction = normalized(shape->direction);
			sphere.cone_degrees = shape->outer * 90.0f / PI;
			sphere.cone_softness = cosf(shape->inner * 0.5f) - cosf(shape->outer * 0.5f);
			sphere.focus = 1.0f;
		}
		light_info info;
		info.next = &sphere;
		info.radiance = { colour.x * strength, colour.y * strength, colour.z * strength };
		show(id, info);
	}

	void add_distant(const uint32_t id, const D3DVECTOR& direction, const D3DVECTOR& radiance)
	{
		if (!create) {
			return;
		}
		distant_info distant;
		distant.direction = normalized(direction);
		light_info info;
		info.next = &distant;
		info.radiance = radiance;
		show(id, info);
	}

	void finish()
	{
		const bool any = !all.empty();
		for (auto it = all.begin(); it != all.end();)
		{
			if (std::exchange(it->second.wanted, false)) {
				++it;
				continue;
			}
			if (it->second.made) {
				destroy(it->second.made);
			}
			it = all.erase(it);
		}
		// Remix collects changes and only takes them over once the frame is drawn. A light would then be a frame behind what it
		// belongs to: headlights end up inside the moving car. This takes them over at once.
		if (any && apply) {
			apply();
		}
	}
}
