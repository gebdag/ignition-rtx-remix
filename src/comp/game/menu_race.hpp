#pragma once
#include "structs.hpp"

// The race that plays behind the menu.
//
// The game has no 3D scene there. BALTAZAR/DATA/TEST.PFM is a recording of already projected
// triangles, 209 frames of them, which DEFAULT.PSQ cuts into eleven shots shown at 17 frames a
// second. What was filmed is the Canada track with the school bus, the police car and the train,
// so the recording was solved back into 3D offline: the tables here say where the camera and
// everything that moves was in each frame, and the models come from the race's own files.
namespace comp::game::menu_race
{
	inline constexpr int32_t FRAMES = 209;

	struct backdrop_pose   { float pos[3]; float rot[4]; };
	using backdrop_camera = backdrop_pose;   // rot turns world axes into right, down, forward

	// `steer` turns the front wheels on top of `axle`; `lift` is each wheel's height above its place
	// in the car: front pair, then rear pair.
	struct backdrop_car
	{
		bool shown;
		float pos[3];
		float body[4];
		float axle[4];
		float steer;
		float lift[4];
	};

	// Something a car knocked over: which object of the track, from which frame of a shot to its end,
	// and its poses. The last one is held.
	struct backdrop_loose  { int16_t object, start, first, count; };
	struct backdrop_face   { int16_t object, face; int32_t uv[6]; int32_t page; };
	struct backdrop_sprite { int16_t depth, next; };

	struct shot { int32_t start, count; };
	inline constexpr shot SHOTS[] = {
		{ 0, 51 }, { 75, 6 }, { 67, 8 }, { 51, 16 }, { 81, 29 }, { 110, 13 },
		{ 131, 14 }, { 145, 11 }, { 123, 8 }, { 156, 24 }, { 180, 29 },
	};
	inline constexpr int32_t SHOT_COUNT = static_cast<int32_t>(std::size(SHOTS));

	// The recording's camera, in pixels of the 640x400 screen.
	inline constexpr int32_t FOCAL_X = 400, FOCAL_Y = 328, CENTER_X = 320, CENTER_Y = 200;

	// The recording the tables describe.
	inline constexpr uint32_t RECORDING_SIZE = 1294365;
	inline constexpr uint64_t RECORDING_HASH = 0xB3ABECCB17ECE244ull;   // FNV-1a over its bytes

#include "menu_race_data.inc"

	// Objects of CANADA.PLC. The train's cars share one track; the first one leads.
	inline constexpr int32_t TRACK_OBJECTS = 282;
	inline constexpr int32_t TRAIN_SPARE = 208;       // parked outside the scene
	inline constexpr int32_t TRAIN_FIRST = 209;
	inline constexpr float TRAIN_OFFSET[] = { 0.0f, 551.0f, 1058.5f };

	// Lone triangles in the air. They face away from every one of the recording's cameras, so the game
	// never drew them, but a path tracer shows both sides.
	inline constexpr int32_t STRAY_OBJECTS[] = { 214, 243, 247 };

	// Ids in CARS.PLC: ten per car, the body first and its wheels after it.
	inline constexpr int32_t CAR_BUS = 5, CAR_POLICE = 3;

	// --------------
	// playback state in the executable

	constexpr uint32_t ADDR_g_shot = 0x0049359Cu;          // index into DEFAULT.PSQ
	constexpr uint32_t ADDR_g_shotFrame = 0x00493744u;
	constexpr uint32_t ADDR_g_shotTable = 0x004935F0u;     // DEFAULT.PSQ in memory
	constexpr uint32_t ADDR_g_shotTableSize = 0x00493748u;
	constexpr uint32_t ADDR_g_frameTime = 0x00494580u;     // double, ticks since the last frame
	constexpr double FRAME_TICKS = 2.1176470588235294;     // 0x0046D318: 36 / 17

	// Per recorded frame: its face stream, its points in 1/8 pixels, their size.
	struct recorded_frame { const uint8_t* ops; const int16_t* points; int32_t words; };
	constexpr uint32_t ADDR_g_recordedFrames = 0x004A5548u;

	struct recorded_sprite
	{
		int32_t half_w, half_h;      // 24.8, multiplied by the size in the stream
		int32_t u0, v0, u1, v1;      // 24.8 texels
		int32_t tex_id;
		int32_t opacity;
		int32_t opcode;
	};
	static_assert(sizeof(recorded_sprite) == 0x24);
	constexpr uint32_t ADDR_g_recordedSprites = 0x004A5550u;

	// Bytes per record of the recording's face stream, whose opcodes each lead a counted run.
	inline constexpr uint8_t recorded_stride(const uint8_t op)
	{
		switch (op) {
		case 0x07: return 8;
		case 0x0B: return 5;
		case 0x0D: return 7;
		case 0x0F: return 7;
		case 0x11: return 8;
		case 0x12: return 9;
		case 0x13: return 8;
		default:   return 0;
		}
	}
}
