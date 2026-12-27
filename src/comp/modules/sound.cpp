#include "std_include.hpp"

#include "sound.hpp"
#include "music.hpp"
#include "comp/game/game.hpp"
#include "shared/common/config.hpp"

namespace comp::sound
{
	namespace
	{
		constexpr int32_t LEAD_BLOCKS = 10;     // of 10 ms; what the game itself uses in a race
		constexpr DWORD PUMP_EVERY_MS = 4;

		CRITICAL_SECTION s_mixer;               // recursive: the bank loader calls the set loader
		struct mixer_lock
		{
			mixer_lock() { EnterCriticalSection(&s_mixer); }
			~mixer_lock() { LeaveCriticalSection(&s_mixer); }
			mixer_lock(const mixer_lock&) = delete;
			mixer_lock& operator=(const mixer_lock&) = delete;
		};

		int32_t& global(const uint32_t address) {
			return *reinterpret_cast<int32_t*>(game::rebase(address));
		}

		// One of the mixer's functions, called with the lock held.
		template <uint32_t Address, typename... Args>
		struct locked
		{
			using function = int(__cdecl*)(Args...);
			static inline function original = nullptr;

			static int __cdecl hook(Args... args)
			{
				const mixer_lock lock;
				return original(args...);
			}
			static bool install() {
				return shared::utils::hook::detour(game::rebase(Address), hook, reinterpret_cast<void**>(&original));
			}
		};

		using open = locked<game::ADDR_SoundOpen, void*>;
		using close = locked<game::ADDR_SoundClose>;
		using pump = locked<game::ADDR_SoundPump>;
		using silence = locked<game::ADDR_SoundSilence>;
		using play = locked<game::ADDR_SoundPlay, void*>;
		using unload_sample = locked<game::ADDR_SoundUnloadSample, int, int, int>;
		using load_set = locked<game::ADDR_SoundLoadSet, char*, int, int>;
		using load_bank = locked<game::ADDR_SoundLoadBank, char*, int>;

		// The menu asks for half of this. More would be heard as delay, and past the buffer's size the
		// mixer would run into what is being played.
		void raise_lead()
		{
			const int32_t block = global(game::ADDR_g_soundFrameSize) * global(game::ADDR_g_soundBlockFrames);
			const int32_t most = global(game::ADDR_g_soundBufferSize) - 2 * block;
			const int32_t wanted = (std::min)(LEAD_BLOCKS * block, most);
			auto& lead = global(game::ADDR_g_soundLead);
			if (block > 0 && lead < wanted) {
				lead = wanted;
			}
		}

		DWORD WINAPI pump_thread(void*)
		{
			for (;;)
			{
				Sleep(PUMP_EVERY_MS);
				const mixer_lock lock;
				if (global(game::ADDR_g_soundState) != -1 && global(game::ADDR_g_soundReady) == 1) {
					raise_lead();
					pump::original();
				}
			}
		}

		using cd_is_playing_t = int(__cdecl*)();
		using mci_send_string_t = DWORD(WINAPI*)(const char*, char*, UINT, HWND);
		cd_is_playing_t o_cd_is_playing = nullptr;
		mci_send_string_t s_mci_send_string = nullptr;

		int __cdecl hk_cd_is_playing()
		{
			if (music::available()) {
				return o_cd_is_playing();
			}
			static bool no_cd = false;
			if (no_cd) {
				return 1;
			}
			if (o_cd_is_playing()) {
				return 1;
			}

			char answer[64]{};
			const bool present = s_mci_send_string("status cdaudio media present", answer, sizeof(answer), nullptr) == 0
				&& _stricmp(answer, "true") == 0;
			char tracks[64]{};
			if (!present || s_mci_send_string("status cdaudio number of tracks", tracks, sizeof(tracks), nullptr) != 0 || atoi(tracks) < 2)
			{
				no_cd = true;
				shared::common::log("IgnSound", "no music CD - the game no longer restarts its sound to look for one",
					shared::common::LOG_TYPE::LOG_TYPE_GREEN, true);
				return 1;
			}
			return 0;
		}
	}

	void install()
	{
		if (!shared::common::config::get().get_bool("Ignition", "SteadySound", true)) {
			return;
		}

		const auto winmm = LoadLibraryA("winmm.dll");
		s_mci_send_string = winmm ? reinterpret_cast<mci_send_string_t>(GetProcAddress(winmm, "mciSendStringA")) : nullptr;
		if (!s_mci_send_string || !shared::utils::hook::detour(game::rebase(game::ADDR_CdIsPlaying), hk_cd_is_playing,
			reinterpret_cast<void**>(&o_cd_is_playing)))
		{
			shared::common::log("IgnSound", "failed to hook the CD check", shared::common::LOG_TYPE::LOG_TYPE_ERROR, true);
		}

		// The thread may only run once everything it shares the mixer with takes turns.
		InitializeCriticalSection(&s_mixer);
		if (!open::install() || !close::install() || !pump::install() || !silence::install() || !play::install()
			|| !unload_sample::install() || !load_set::install() || !load_bank::install())
		{
			shared::common::log("IgnSound", "failed to hook the mixer - it stays on the main thread",
				shared::common::LOG_TYPE::LOG_TYPE_ERROR, true);
			return;
		}
		if (const auto thread = CreateThread(nullptr, 0, pump_thread, nullptr, 0, nullptr)) {
			SetThreadPriority(thread, THREAD_PRIORITY_TIME_CRITICAL);
			CloseHandle(thread);
			shared::common::log("IgnSound", "the mixer runs on its own thread", shared::common::LOG_TYPE::LOG_TYPE_GREEN, true);
		}
	}
}
