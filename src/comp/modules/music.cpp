#include "std_include.hpp"

#include <atomic>
#include <mutex>
#include <mmsystem.h>
#pragma comment(lib, "winmm.lib")

#include "music.hpp"
#include "comp/game/game.hpp"
#include "comp/game/vorbis.hpp"
#include "shared/common/config.hpp"

namespace comp::music
{
	namespace
	{
		// CD time: 75 frames a second, written as minutes:seconds:frames.
		constexpr int32_t SECOND = 75;

		// Track 1 holds the game's data. Its length only has to be there.
		struct track { std::filesystem::path file; int32_t start, length; };
		std::vector<track> s_tracks;            // s_tracks[0] is track 1

		// Music goes round without a gap. The short piece at the end of a race plays once, and the
		// game puts its race track back on when it finds the CD stopped.
		constexpr int32_t LOOPED_FROM = 60 * SECOND;

		struct request { int32_t track, from; };        // from: in CD frames, from the track's start

		std::mutex s_lock;
		std::optional<request> s_request;               // track 0 to stop
		HANDLE s_wake = nullptr;
		std::atomic<int32_t> s_track = 1, s_position = 0;
		std::atomic<bool> s_playing = false, s_muted = false;
		float s_volume = 1.0f;

		using mci_send_string_t = DWORD(WINAPI*)(const char*, char*, UINT, HWND);
		mci_send_string_t s_mci_send_string = nullptr;

		class output
		{
		public:
			~output() { close(); }

			bool open(const int32_t rate, const int32_t channels)
			{
				close();
				WAVEFORMATEX f{};
				f.wFormatTag = WAVE_FORMAT_PCM;
				f.nChannels = static_cast<WORD>(channels);
				f.nSamplesPerSec = static_cast<DWORD>(rate);
				f.wBitsPerSample = 16;
				f.nBlockAlign = static_cast<WORD>(channels * 2);
				f.nAvgBytesPerSec = f.nSamplesPerSec * f.nBlockAlign;
				if (waveOutOpen(&m_device, WAVE_MAPPER, &f, reinterpret_cast<DWORD_PTR>(s_wake), 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) {
					m_device = nullptr;
					return false;
				}
				m_channels = channels;
				const size_t frames = static_cast<size_t>(rate / 20);
				for (auto& b : m_buffers)
				{
					b.samples.resize(frames * static_cast<size_t>(channels));
					b.header = {};
					b.header.lpData = reinterpret_cast<char*>(b.samples.data());
					b.header.dwBufferLength = static_cast<DWORD>(b.samples.size() * 2);
					waveOutPrepareHeader(m_device, &b.header, sizeof(WAVEHDR));
				}
				m_mixed.resize(m_buffers[0].samples.size());
				return true;
			}

			void close()
			{
				if (!m_device) {
					return;
				}
				waveOutReset(m_device);
				for (auto& b : m_buffers) {
					waveOutUnprepareHeader(m_device, &b.header, sizeof(WAVEHDR));
				}
				waveOutClose(m_device);
				m_device = nullptr;
			}

			// Fills the buffers that have been played. `more` puts up to that many frames into the given
			// place and says how many. False when it has no more and all is played.
			template <typename Source>
			bool feed(Source&& more)
			{
				bool busy = false;
				for (auto& b : m_buffers)
				{
					if (b.header.dwFlags & WHDR_INQUEUE) {
						busy = true;
						continue;
					}
					const size_t frames = more(m_mixed.data(), m_mixed.size() / static_cast<size_t>(m_channels));
					if (!frames) {
						continue;
					}
					const size_t samples = frames * static_cast<size_t>(m_channels);
					const float gain = s_muted ? 0.0f : s_volume * 32767.0f;
					for (size_t i = 0; i < samples; ++i) {
						b.samples[i] = static_cast<int16_t>(std::clamp(m_mixed[i] * gain, -32768.0f, 32767.0f));
					}
					b.header.dwBufferLength = static_cast<DWORD>(samples * 2);
					busy = waveOutWrite(m_device, &b.header, sizeof(WAVEHDR)) == MMSYSERR_NOERROR || busy;
				}
				return busy;
			}

		private:
			struct buffer { std::vector<int16_t> samples; WAVEHDR header; };

			HWAVEOUT m_device = nullptr;
			int32_t m_channels = 0;
			std::array<buffer, 6> m_buffers{};      // 50 ms each
			std::vector<float> m_mixed;
		};

		DWORD WINAPI play_thread(void*)
		{
			output out;
			game::vorbis::decoder source;
			bool looped = false;
			int64_t decoded = 0;

			for (;;)
			{
				WaitForSingleObject(s_wake, s_playing ? 100 : INFINITE);

				std::optional<request> wanted;
				{
					const std::lock_guard lock(s_lock);
					wanted = std::exchange(s_request, std::nullopt);
				}
				if (wanted)
				{
					out.close();
					decoded = 0;
					if (wanted->track)
					{
						const auto& t = s_tracks[static_cast<size_t>(wanted->track) - 1];
						looped = t.length >= LOOPED_FROM;
						bool ok = source.open(t.file) && out.open(source.rate(), source.channels());
						if (ok && wanted->from)
						{
							std::vector<float> skipped(static_cast<size_t>(source.rate() / SECOND * source.channels()));
							for (int32_t i = 0; i < wanted->from; ++i) {
								decoded += static_cast<int64_t>(source.read(skipped.data(), static_cast<size_t>(source.rate() / SECOND)));
							}
						}
						if (!ok)
						{
							shared::common::log("IgnMusic", std::format("failed to play {}", t.file.string()),
								shared::common::LOG_TYPE::LOG_TYPE_ERROR, true);
							const std::lock_guard lock(s_lock);
							s_playing = s_request.has_value() && s_request->track;
							continue;
						}
					}
				}
				if (!s_playing) {
					continue;
				}

				const bool busy = out.feed([&](float* to, const size_t frames)
				{
					size_t n = source.read(to, frames);
					if (n < frames && looped && source.rewind()) {
						n += source.read(to + n * static_cast<size_t>(source.channels()), frames - n);
						decoded = 0;
					}
					decoded += static_cast<int64_t>(n);
					return n;
				});
				s_position = static_cast<int32_t>(decoded * SECOND / source.rate());
				if (!busy)
				{
					const std::lock_guard lock(s_lock);
					if (!s_request) {
						s_playing = false;
					}
				}
			}
		}

		void ask(const int32_t track, const int32_t from)
		{
			{
				const std::lock_guard lock(s_lock);
				s_request = request{ track, from };
				s_playing = track != 0;
				if (track) {
					s_track = track;
				}
				s_position = from;
			}
			SetEvent(s_wake);
		}

		std::string time(const int32_t frames) {
			return std::format("{:02}:{:02}:{:02}", frames / (60 * SECOND), frames / SECOND % 60, frames % SECOND);
		}

		// Of an "mm:ss:ff", or -1.
		int32_t frames(const char* text)
		{
			int m = 0, s = 0, f = 0;
			return sscanf_s(text, "%d:%d:%d", &m, &s, &f) == 3 ? (m * 60 + s) * SECOND + f : -1;
		}

		void play(const int32_t at)
		{
			for (size_t i = s_tracks.size(); i-- > 0; )
			{
				if (at < s_tracks[i].start) {
					continue;
				}
				if (i > 0) {
					ask(static_cast<int32_t>(i) + 1, at - s_tracks[i].start);
				}
				else
				{
					// The game's random choice counts the data track, too.
					std::vector<int32_t> music;
					for (size_t k = 1; k < s_tracks.size(); ++k) {
						if (s_tracks[k].length >= LOOPED_FROM) {
							music.push_back(static_cast<int32_t>(k) + 1);
						}
					}
					ask(music.empty() ? 2 : music[GetTickCount() % music.size()], 0);
				}
				return;
			}
		}

		DWORD WINAPI hk_mci_send_string(const char* command, char* answer, const UINT size, const HWND window)
		{
			const std::string_view c = command ? command : "";
			if (c.find(" cdaudio") == std::string_view::npos) {
				return s_mci_send_string(command, answer, size, window);
			}

			std::string out;
			constexpr std::string_view POSITION_OF = "status cdaudio position track ";
			if (c.starts_with("play cdaudio from "))
			{
				const int32_t at = frames(command + strlen("play cdaudio from "));
				if (at < 0) {
					return MCIERR_OUTOFRANGE;
				}
				play(at);
			}
			else if (c.starts_with("stop ") || c.starts_with("close ") || c.starts_with("seek ")) {
				ask(0, 0);
			}
			else if (c == "set cdaudio audio all off") {
				s_muted = true;
			}
			else if (c == "set cdaudio audio all on") {
				s_muted = false;
			}
			else if (c == "status cdaudio media present") {
				out = "true";
			}
			else if (c == "status cdaudio mode") {
				out = s_playing ? "playing" : "stopped";
			}
			else if (c == "status cdaudio number of tracks") {
				out = std::to_string(s_tracks.size());
			}
			else if (c == "status cdaudio current track") {
				out = std::to_string(s_track.load());
			}
			else if (c == "status cdaudio length") {
				out = time(s_tracks.back().start + s_tracks.back().length - s_tracks.front().start);
			}
			else if (c == "status cdaudio position") {
				out = time(s_tracks[static_cast<size_t>(s_track) - 1].start + s_position);
			}
			else if (c.starts_with(POSITION_OF))
			{
				const int32_t t = atoi(command + POSITION_OF.size());
				if (t < 1 || t > static_cast<int32_t>(s_tracks.size())) {
					return MCIERR_OUTOFRANGE;
				}
				out = time(s_tracks[static_cast<size_t>(t) - 1].start);
			}
			if (answer && size) {
				strncpy_s(answer, size, out.c_str(), _TRUNCATE);
			}
			return 0;
		}

		// Where the game keeps the address of one of its imports.
		void** import_slot(const char* module, const char* name)
		{
			auto* const base = reinterpret_cast<uint8_t*>(shared::globals::exe_module_addr);
			const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
			const auto& directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
			if (!directory.VirtualAddress) {
				return nullptr;
			}
			for (const auto* d = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + directory.VirtualAddress); d->Name; ++d)
			{
				if (_stricmp(reinterpret_cast<const char*>(base + d->Name), module) != 0 || !d->OriginalFirstThunk) {
					continue;
				}
				const auto* names = reinterpret_cast<const IMAGE_THUNK_DATA32*>(base + d->OriginalFirstThunk);
				auto* slots = reinterpret_cast<void**>(base + d->FirstThunk);
				for (; names->u1.AddressOfData; ++names, ++slots)
				{
					if (!IMAGE_SNAP_BY_ORDINAL32(names->u1.Ordinal)
						&& strcmp(reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData)->Name, name) == 0) {
						return slots;
					}
				}
			}
			return nullptr;
		}

		void find_tracks()
		{
			std::vector<track> found{ { {}, 2 * SECOND, 2 * SECOND } };
			for (int32_t n = 2; n <= 99; ++n)
			{
				const auto file = std::filesystem::path(shared::globals::root_path) / "MUSIC" / std::format("Track{:02}.ogg", n);
				game::vorbis::decoder d;
				if (!d.open(file)) {
					break;
				}
				found.push_back({ file, found.back().start + found.back().length, static_cast<int32_t>(d.length() * SECOND / d.rate()) });
			}
			if (found.size() > 1) {
				s_tracks = std::move(found);
			}
		}
	}

	bool available() { return !s_tracks.empty(); }

	void install()
	{
		auto& config = shared::common::config::get();
		if (!config.get_bool("Ignition", "Music", true)) {
			return;
		}
		s_volume = std::clamp(config.get_float("Ignition", "MusicVolume", 100.0f), 0.0f, 100.0f) / 100.0f;

		void** const slot = import_slot("winmm.dll", "mciSendStringA");
		if (!slot) {
			shared::common::log("IgnMusic", "the game's CD commands were not found - no music from files",
				shared::common::LOG_TYPE::LOG_TYPE_ERROR, true);
			return;
		}

		find_tracks();
		if (s_tracks.empty()) {
			shared::common::log("IgnMusic", "no MUSIC/Track02.ogg - music only from a CD", shared::common::LOG_TYPE::LOG_TYPE_DEFAULT, true);
			return;
		}

		s_wake = CreateEventA(nullptr, FALSE, FALSE, nullptr);
		const auto thread = s_wake ? CreateThread(nullptr, 0, play_thread, nullptr, 0, nullptr) : nullptr;
		DWORD access = 0;
		if (!thread || !VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &access)) {
			s_tracks.clear();
			shared::common::log("IgnMusic", "failed to start", shared::common::LOG_TYPE::LOG_TYPE_ERROR, true);
			return;
		}
		SetThreadPriority(thread, THREAD_PRIORITY_HIGHEST);
		CloseHandle(thread);
		s_mci_send_string = reinterpret_cast<mci_send_string_t>(*slot);
		*slot = reinterpret_cast<void*>(hk_mci_send_string);
		VirtualProtect(slot, sizeof(*slot), access, &access);
		shared::common::log("IgnMusic", std::format("{} music tracks from the MUSIC folder", s_tracks.size() - 1),
			shared::common::LOG_TYPE::LOG_TYPE_GREEN, true);
	}
}
