#pragma once

#include "structs.hpp"
#include "wheels.hpp"

// Where the cars have their lamps, for driving at night. The game has no lights at all.
namespace comp::game::headlights
{
	constexpr uint32_t ADDR_g_bodies = 0x005C226Cu;              // placement*, one per car
	constexpr uint32_t ADDR_g_carCount = 0x00600650u;

	// Where the game wants a car's body to be. It copies this into the object with MoveObject, 0x0044B2A0.
	struct placement
	{
		const ign_object* object;
		int32_t pos[3], rot[3];
		int32_t active;
	};
	static_assert(sizeof(placement) == 0x20, "placement layout drifted");

	// Centre and half size of a lamp on one side of the car; the other side mirrors it. In the space of the car's body: x forward, y up.
	struct lamp { float x, y, z, half_width, half_height; };

	struct car
	{
		float up, middle;            // how a race body sits on the measurements below, see RACE_UP and CENTRE_Z in remaster/<car>/spec.py
		lamp front, rear;
	};

	// Measured on the remastered cars, which keep to the size of the originals.
	constexpr car CARS[wheels::CAR_TYPES] = {
		{ 2.0f, -0.5f, { 35.8f, 11.9f, 13.2f, 3.4f, 3.4f }, { -30.7f, 5.8f, 15.1f, 1.5f, 2.3f } },       // Mini
		{ 2.0f, 0.0f, { 35.8f, 10.9f, 14.0f, 2.5f, 2.3f }, { -43.9f, 7.4f, 13.0f, 1.6f, 0.8f } },        // 911
		{ 7.0f, -0.5f, { 22.0f, 11.9f, 7.65f, 2.0f, 2.0f }, { -44.4f, 10.3f, 14.2f, 1.1f, 1.1f } },      // jeep
		{ 3.0f, -1.0f, { 39.1f, 9.05f, 11.1f, 2.9f, 1.4f }, { -37.3f, 9.35f, 10.15f, 4.6f, 0.9f } },     // police cruiser
		{ 1.0f, 0.0f, { 45.1f, 11.75f, 14.55f, 1.9f, 1.9f }, { -37.5f, 10.75f, 13.75f, 1.8f, 1.4f } },   // Mustang
		{ 4.5f, 0.5f, { 48.4f, 14.0f, 8.95f, 2.4f, 2.4f }, { -85.4f, 14.5f, 14.9f, 4.4f, 2.0f } },       // school bus
		{ -3.0f, -0.5f, { 39.7f, 33.55f, 14.05f, 2.2f, 1.8f }, { -49.3f, 31.1f, 17.55f, 1.3f, 3.4f } },  // van
		{ 2.5f, 0.0f, { 34.1f, 8.95f, 13.25f, 2.1f, 2.0f }, { -32.9f, 9.65f, 14.15f, 1.2f, 1.5f } },     // Beetle
		{ 2.0f, 0.5f, { 39.2f, 10.7f, 18.9f, 3.2f, 1.7f }, { -87.8f, 3.5f, 12.9f, 3.3f, 1.4f } },        // truck
		{ 4.5f, -0.5f, { 38.6f, 9.55f, 12.35f, 3.2f, 1.5f }, { -36.9f, 10.95f, 10.3f, 5.6f, 1.1f } },    // muscle car
		{ 2.0f, 0.0f, { 39.6f, 11.0f, 12.0f, 2.1f, 0.9f }, { -36.0f, 12.65f, 13.8f, 1.8f, 1.4f } },      // stock car
	};

	// Which car's body this is, or -1.
	inline int32_t car_of(const ign_object* obj)
	{
		const auto* bodies = wheels::value<const placement*>(ADDR_g_bodies);
		const auto count = bodies ? (std::min)(wheels::value<int32_t>(ADDR_g_carCount), static_cast<int32_t>(wheels::MAX_CARS)) : 0;
		for (int32_t i = 0; i < count; ++i) {
			if (bodies[i].object == obj) {
				return i;
			}
		}
		return -1;
	}

	inline const car* type_of(const int32_t car)
	{
		const auto* players = wheels::value<const uint8_t*>(wheels::ADDR_g_players);
		if (!players || car < 0) {
			return nullptr;
		}
		const auto type = *reinterpret_cast<const int32_t*>(players + car * wheels::PLAYER_SIZE);
		return type >= 0 && type < wheels::CAR_TYPES ? &CARS[type] : nullptr;
	}
}
