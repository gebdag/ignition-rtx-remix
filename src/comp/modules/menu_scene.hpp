#pragma once

// Rebuilds the race behind the menu in 3D, from the tables in game/menu_race.hpp and the track and
// car files of the user's own installation.
namespace comp::menu_scene
{
	// Texture pages of the race files, numbered outside the range Glide hands out.
	inline constexpr int32_t TEX_TRACK = 0x10000;
	inline constexpr int32_t TEX_CARS = 0x10100;

	enum class kind : uint8_t { track, loose, car };

	struct instance
	{
		game::ign_mesh* mesh;
		D3DMATRIX world;
		int32_t tex_base;
		kind type;
		bool ground = false;         // the track or the land around it
	};

	struct sprite
	{
		float pos[3];
		float half_w, half_h;        // world units
		float u0, v0, u1, v1;
		int32_t tex_id, opcode;
		uint8_t opacity;
	};

	struct frame
	{
		float eye[3];
		D3DMATRIX view;
		std::vector<instance> instances;
		std::vector<sprite> sprites;
	};

	// Receives a 256x256 page of palette indices and its 256 RGB triplets.
	using add_page = std::function<void(int32_t id, const uint8_t* pixels, const uint8_t* rgb)>;

	// Loads everything on the first call. False when switched off or when the files are not the ones
	// the tables were made for; the menu then stays as the game draws it.
	bool available(const add_page& add);

	// The scene as it stands at this moment of the playback, between the recorded frames.
	void build(frame& out);
}
