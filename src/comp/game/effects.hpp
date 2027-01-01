#pragma once

#include "game.hpp"

// The game's running effects: 200 records, each with an object of its own.
namespace comp::game::effects
{
	constexpr uint32_t ADDR_g_effects = 0x005C2280u;
	constexpr int32_t COUNT = 200, WORDS = 25;

	// The sprites among them (kind 1, updated at 0x0042C640) get their mesh in this table, by the number of the record.
	constexpr uint32_t ADDR_g_spriteMeshes = 0x0050FA20u, SPRITE_MESH_SIZE = 800u;
	constexpr int32_t KIND_SPRITE = 1, WORD_FRAMES = 14;

	// The lamp of a traffic cone: three frames of 16 bytes, two apart, which only the cones use (0x00426710).
	constexpr uint32_t ADDR_coneFrames = 0x004897E8u, CONE_FRAMES_SIZE = 0x50u;

	// The number of the effect if this is the mesh of a cone lamp, otherwise -1.
	inline int32_t cone_lamp(const ign_mesh* mesh)
	{
		const uint32_t from = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(mesh)) - static_cast<uint32_t>(rebase(ADDR_g_spriteMeshes));
		if (from >= COUNT * SPRITE_MESH_SIZE || from % SPRITE_MESH_SIZE) {
			return -1;
		}
		const auto* e = reinterpret_cast<const uint32_t*>(rebase(ADDR_g_effects)) + from / SPRITE_MESH_SIZE * WORDS;
		return e[0] == KIND_SPRITE && e[WORD_FRAMES] - static_cast<uint32_t>(rebase(ADDR_coneFrames)) < CONE_FRAMES_SIZE
			? static_cast<int32_t>(from / SPRITE_MESH_SIZE) : -1;
	}
}
