#pragma once

#include <array>
#include <cmath>
#include <filesystem>
#include <vector>

#include "structs.hpp"

// The steered front wheels of the cars in a race.
//
// The game steers by writing every corner of the wheel anew (0x0043C900), rounded to whole units. To Remix each angle is a
// shape of its own, so a replacement had to be listed for every one of them, some 57,000 entries for eleven cars. Here the
// wheel stays as it is straight ahead and its transform turns instead.
namespace comp::game::wheels
{
	constexpr uint32_t ADDR_g_wheelMeshes = 0x0053AA20u;         // four to a car, front ones first
	constexpr uint32_t MESH_SIZE = 0x820u;
	constexpr int32_t MAX_CARS = 8, WHEELS = 4, CAR_TYPES = 11;
	constexpr uint32_t ADDR_g_cars = 0x005C222Cu, CAR_SIZE = 0x4858u, CAR_STEERING = 0xB0u, CAR_SQUASHED = 0x55Cu;
	constexpr uint32_t ADDR_g_players = 0x0053A228u, PLAYER_SIZE = 0x4Cu;   // starts with the type of car
	// for each type of car, then each wheel:
	constexpr uint32_t ADDR_g_sourceMesh = 0x0053A080u, ADDR_g_offsetX = 0x0053A600u, ADDR_g_offsetZ = 0x0053A540u;

	// The game turns the wheels by up to 40 degrees, right through the wings of its cars. Those of the remastered cars turn as
	// far as they clear: remaster/<car>/spec.py, STEER.
	constexpr double FULL_LOCK = 40.0;
	constexpr double REMASTER_LOCK[CAR_TYPES] = { 35, 20, 20, 26, 16, 18, 20, 20, 15, 16, 16 };

	struct steering
	{
		bool turned = false;
		float x = 0.0f, z = 0.0f;                 // the pivot, in the car's space
		float sine = 0.0f, cosine = 1.0f;
	};

	template <typename T>
	T value(const uint32_t address) { return *reinterpret_cast<const T*>(rebase(address)); }

	// The mesh to draw for `mesh`: itself, or for a front wheel the same one straight ahead, and then how it is turned.
	inline const ign_mesh* straight(const ign_mesh* mesh, const bool remastered, steering& out)
	{
		out = {};
		const auto offset = reinterpret_cast<uintptr_t>(mesh) - rebase(ADDR_g_wheelMeshes);
		if (offset >= MESH_SIZE * WHEELS * MAX_CARS || offset % MESH_SIZE != 0) {
			return mesh;
		}
		const auto car = static_cast<int32_t>(offset / MESH_SIZE) / WHEELS, wheel = static_cast<int32_t>(offset / MESH_SIZE) % WHEELS;
		const auto* cars = value<const uint8_t*>(ADDR_g_cars);
		const auto* players = value<const uint8_t*>(ADDR_g_players);
		if (wheel > 1 || !cars || !players) {
			return mesh;
		}
		cars += car * CAR_SIZE;
		const auto type = *reinterpret_cast<const int32_t*>(players + car * PLAYER_SIZE);
		if (type < 0 || type >= CAR_TYPES || *reinterpret_cast<const int32_t*>(cars + CAR_SQUASHED) != 0) {
			return mesh;
		}

		const auto at = static_cast<uint32_t>(type * WHEELS + wheel) * 4;
		const auto* source = value<const ign_mesh*>(ADDR_g_sourceMesh + at);
		const auto x = value<int32_t>(ADDR_g_offsetX + at), z = value<int32_t>(ADDR_g_offsetZ + at);
		if (!source || source->vertex_count != mesh->vertex_count || mesh->vertex_count <= 0
			|| mesh->vertex_count > static_cast<int32_t>((MESH_SIZE - 8) / sizeof(ign_vertex))) {
			return mesh;
		}

		// Everything but the two coordinates the game rewrites is taken as it stands.
		static std::array<std::array<uint32_t, MESH_SIZE / 4>, MAX_CARS * WHEELS> copies;
		auto& copy = copies[static_cast<size_t>(car * WHEELS + wheel)];
		memcpy(copy.data(), mesh, MESH_SIZE);
		auto* v = reinterpret_cast<ign_vertex*>(copy.data() + 2);
		const auto* s = mesh_vertices(source);
		for (int32_t i = 0; i < mesh->vertex_count; ++i) {
			v[i].x = s[i].x + x;
			v[i].z = s[i].z + z;
		}

		double degrees = *reinterpret_cast<const double*>(cars + CAR_STEERING);
		if (!std::isfinite(degrees)) {
			degrees = 0.0;
		}
		if (remastered) {
			degrees = std::clamp(degrees, -FULL_LOCK, FULL_LOCK) * REMASTER_LOCK[type] / FULL_LOCK;
		}
		const double a = degrees * 3.14159265358979 / 180.0;
		out = { true, static_cast<float>(x), static_cast<float>(z), static_cast<float>(std::sin(a)), static_cast<float>(std::cos(a)) };
		return reinterpret_cast<const ign_mesh*>(copy.data());
	}

	// Turns a wheel about its pivot before `world` places the car. Row vectors.
	inline void turn(D3DMATRIX& world, const steering& s)
	{
		if (!s.turned) {
			return;
		}
		const float local[4][3] = {
			{ s.cosine, 0.0f, s.sine }, { 0.0f, 1.0f, 0.0f }, { -s.sine, 0.0f, s.cosine },
			{ s.x - s.x * s.cosine + s.z * s.sine, 0.0f, s.z - s.x * s.sine - s.z * s.cosine },
		};
		const D3DMATRIX w = world;
		for (int r = 0; r < 4; ++r) {
			for (int c = 0; c < 3; ++c) {
				world.m[r][c] = local[r][0] * w.m[0][c] + local[r][1] * w.m[1][c] + local[r][2] * w.m[2][c] + (r == 3 ? w.m[3][c] : 0.0f);
			}
		}
	}
}
