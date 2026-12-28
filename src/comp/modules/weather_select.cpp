#include "std_include.hpp"
#include "weather_select.hpp"

#include "comp/game/game.hpp"
#include "comp/settings.hpp"

namespace comp::weather_select
{
	namespace
	{
		#include "weather_pictures.inc"

		/*
		 * The game's menu is all tables. A page is a list of items, and every language has its own set of pages. A second table
		 * holds the ways through the menu: each row is one, and each step of it names what has to be selected there (0: anything)
		 * and the page that follows, or a negative number for a function. The last step to a race is { 0, START_RACE }.
		 */
#pragma pack(push, 1)
		struct text_frame
		{
			void* sprite;
			int16_t x, y, w, h, flags;
			const char* text;
			int16_t text_x, text_y, font;
		};
		static_assert(sizeof(text_frame) == 0x18);

		struct item
		{
			int32_t* value;
			int32_t from, to;
			const text_frame* frames;       // selected, not selected, and the same two while it cannot be selected
			int16_t callback;
			int32_t argument;
			void* edit;
			int16_t enabled;
		};
		static_assert(sizeof(item) == 0x1C);

		struct page
		{
			void(__cdecl* draw)();
			void* input;
			const void* keys;
			int32_t items;
			item* item;
			int32_t selected;
		};
		static_assert(sizeof(page) == 0x18);

		struct step
		{
			int16_t selected, next;
			bool operator==(const step&) const = default;
		};
#pragma pack(pop)

		constexpr uint32_t ADDR_pages[] = { 0x004730A0u, 0x00475CC8u, 0x004788F0u, 0x0047B518u, 0x0047E140u, 0x00480D68u };
		constexpr uint32_t ADDR_paths = 0x004811C0u;
		constexpr uint32_t ADDR_drawPage = 0x004071D0u, ADDR_pageInput = 0x004067C0u, ADDR_pageKeys = 0x0046F928u;
		constexpr uint32_t ADDR_g_page = 0x0049F408u, ADDR_g_pageEntered = 0x0049F41Eu;
		constexpr uint32_t ADDR_g_credits = 0x00493558u;             // double, shown from 1080 on
		constexpr uint32_t ADDR_createSprite = 0x004555A0u, ADDR_drawSpriteAt = 0x004474C0u;
		constexpr uint32_t ADDR_g_spriteInfo = 0x00493720u, ADDR_g_trackPicture = 0x00494568u;

		constexpr int LANGUAGES = 6, MOST_CHOICES = 4, STEPS = 16;
		constexpr int FIRST_ROWS = 8;                                // the ways to a race that is not played over a network
		constexpr int16_t START_RACE = -2;

		enum picture { DAY, SUNSET, NIGHT, CHANGING, FOG, STORM };

		// The two pages, in the order they come up. The first choice of each is what the game does by itself. In the letters of the
		// game's font b and h are the umlauts of A and U, and a is the Swedish A with a ring.
		struct screen
		{
			int16_t number;          // of the page, unused by the game
			settings::id setting;
			int choices;
			picture pictures[MOST_CHOICES];
			const char* names[LANGUAGES][MOST_CHOICES];
		};
		constexpr screen SCREENS[] = {
			{ 113, settings::time_of_day, 3, { DAY, SUNSET, NIGHT }, {
				{ "DAY", "SUNSET", "NIGHT" },
				{ "TAG", "ABENDROT", "NACHT" },
				{ "GIORNO", "TRAMONTO", "NOTTE" },
				{ "DIA", "ATARDECER", "NOCHE" },
				{ "DAG", "SOLNEDGaNG", "NATT" },
				{ "JOUR", "CREPUSCULE", "NUIT" } } },
			{ 114, settings::race_weather, 4, { CHANGING, DAY, FOG, STORM }, {
				{ "DEFAULT", "CLEAR", "FOG", "STORM" },
				{ "STANDARD", "KLAR", "NEBEL", "UNWETTER" },
				{ "STANDARD", "SERENO", "NEBBIA", "TEMPESTA" },
				{ "ORIGINAL", "DESPEJADO", "NIEBLA", "TORMENTA" },
				{ "STANDARD", "KLART", "DIMMA", "OVbDER" },
				{ "STANDARD", "DEGAGE", "BROUILLARD", "TEMPETE" } } },
		};
		constexpr int PAGES = static_cast<int>(std::size(SCREENS));

		constexpr int16_t LEFT = -142, MIDDLE = 1, ROW = 19, TEXT_LEFT = LEFT + 16;
		constexpr int16_t FONT = 0, FONT_SELECTED = 1, FONT_DISABLED = 4;
		// Level with the middle of the rows, where the page before has the map of the track.
		constexpr int PICTURE_X = 451, PICTURE_Y = 210;

		text_frame s_frames[PAGES][LANGUAGES][MOST_CHOICES][4];
		item s_items[PAGES][LANGUAGES][MOST_CHOICES];
		page s_pages[PAGES][LANGUAGES];
		int s_shown = -1;
		bool s_ready = false, s_linked = false;

		template <typename T>
		T& game_value(const uint32_t address) { return *reinterpret_cast<T*>(game::rebase(address)); }

		// Which of the two pages the menu shows, or -1.
		int open_page()
		{
			const auto* current = game_value<const page*>(ADDR_g_page);
			const auto* first = &s_pages[0][0];
			return current >= first && current < first + PAGES * LANGUAGES ? static_cast<int>(current - first) / LANGUAGES : -1;
		}

		void __cdecl draw_page()
		{
			reinterpret_cast<void(__cdecl*)()>(game::rebase(ADDR_drawPage))();
			const int open = open_page();
			if (open < 0 || game_value<double>(ADDR_g_credits) >= 1080.0) {
				return;
			}

			const auto& s = SCREENS[open];
			const int choice = std::clamp(game_value<const page*>(ADDR_g_page)->selected, 0, s.choices - 1), picture = s.pictures[choice];
			auto& option = settings::get(s.setting);
			auto*& sprite = game_value<void*>(ADDR_g_trackPicture);
			if (game_value<int16_t>(ADDR_g_pageEntered) != 0) {
				s_shown = -1;
			}
			if (picture != s_shown)
			{
				// The sprite of the track's map, which has the same size. That page makes its own again when it opens.
				int32_t info[8];
				memcpy(info, &game_value<int32_t>(ADDR_g_spriteInfo), sizeof(info));
				info[1] = PICTURE_W;
				info[2] = PICTURE_H;
				info[4] = static_cast<int32_t>(reinterpret_cast<uintptr_t>(PICTURES[picture]));
				info[5] = PICTURE_W;
				info[6] = PICTURE_W * 256 / 2;
				info[7] = PICTURE_H * 256 / 2;
				sprite = reinterpret_cast<void*(__cdecl*)(const int32_t*, void*)>(game::rebase(ADDR_createSprite))(info, sprite);
				s_shown = picture;
			}
			if (static_cast<int>(option.value) != choice) {
				option.value = static_cast<float>(choice);
				settings::changed(option);
			}
			if (sprite) {
				reinterpret_cast<void(__cdecl*)(void*, int, int)>(game::rebase(ADDR_drawSpriteAt))(sprite, PICTURE_X, PICTURE_Y);
			}
		}

		step* row(const int n) { return &game_value<step>(ADDR_paths) + n * STEPS; }

		// Puts the pages before the start of a race, or takes them out again.
		void link(const bool on)
		{
			for (int r = 0; r < FIRST_ROWS; ++r)
			{
				auto* steps = row(r);
				auto* start = std::find(steps, steps + STEPS, step{ 0, START_RACE });
				if (on)
				{
					std::move_backward(start, steps + STEPS - PAGES, steps + STEPS);
					for (const auto& s : SCREENS) {
						*start++ = { 0, s.number };
					}
				}
				else
				{
					std::fill(std::move(start, steps + STEPS, start - PAGES), steps + STEPS, step{ -1, -1 });
				}
			}
			s_linked = on;
		}

		bool expected()
		{
			for (int r = 0; r < FIRST_ROWS; ++r)
			{
				const auto* steps = row(r);
				if (std::count(steps, steps + STEPS, step{ 0, START_RACE }) != 1 || std::count(steps + STEPS - PAGES, steps + STEPS, step{ -1, -1 }) != PAGES) {
					return false;
				}
			}
			return std::ranges::all_of(ADDR_pages, [](const uint32_t pages) {
				return std::ranges::all_of(SCREENS, [&](const screen& s) { return !(&game_value<page*>(pages))[s.number]; });
			});
		}
	}

	void install()
	{
		if (!expected())
		{
			shared::common::log("IgnMenu", "unknown menu layout, selection screens disabled", shared::common::LOG_TYPE::LOG_TYPE_WARN, true);
			return;
		}
		for (int n = 0; n < PAGES; ++n)
		{
			const auto& s = SCREENS[n];
			for (int l = 0; l < LANGUAGES; ++l)
			{
				for (int c = 0; c < s.choices; ++c)
				{
					auto& frames = s_frames[n][l][c];
					const auto y = static_cast<int16_t>(MIDDLE - (s.choices - 1) * ROW / 2 + c * ROW);
					for (int f = 0; f < 4; ++f)
					{
						frames[f] = { nullptr, LEFT, y, 16, 16, 0x80, s.names[l][c], TEXT_LEFT, y,
							f == 0 ? FONT_SELECTED : f == 1 ? FONT : FONT_DISABLED };
					}
					s_items[n][l][c] = { nullptr, 0, 0, frames, 0, 0, nullptr, 1 };
				}
				s_pages[n][l] = { draw_page, reinterpret_cast<void*>(game::rebase(ADDR_pageInput)), reinterpret_cast<void*>(game::rebase(ADDR_pageKeys)),
					s.choices, s_items[n][l], 0 };
				(&game_value<page*>(ADDR_pages[l]))[s.number] = &s_pages[n][l];
			}
		}
		s_ready = true;
		update();
	}

	void update()
	{
		if (!s_ready || open_page() >= 0) {
			return;
		}
		const bool wanted = settings::on(settings::weather) && settings::on(settings::weather_screen);
		if (wanted != s_linked) {
			link(wanted);
		}
		// Coming from the track they start at what the game does by itself. Going back and forth between them keeps the choice.
		for (auto& languages : s_pages) {
			for (auto& p : languages) {
				p.selected = 0;
			}
		}
	}
}
