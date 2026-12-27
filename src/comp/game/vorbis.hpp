#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <vector>

// Reads Ogg Vorbis files, written from the Vorbis I specification. One stream to a file, no floor of
// type 0 (no encoder in use has written it since 2002), and whole files from the start only.
namespace comp::game::vorbis
{
	class decoder
	{
	public:
		bool open(const std::filesystem::path& path)
		{
			*this = {};
			m_file = std::ifstream(path, std::ios::binary);
			if (!m_file || !find_length()) {
				return false;
			}
			if (!next_packet() || !read_identification() || !next_packet() || !next_packet() || !read_setup()) {
				return false;
			}
			// The sound itself starts on a new page.
			m_audio = m_page_end;
			return rewind();
		}

		int32_t channels() const { return m_channels; }
		int32_t rate() const { return m_rate; }
		int64_t length() const { return m_length; }      // in frames

		bool rewind()
		{
			m_file.clear();
			m_file.seekg(m_audio);
			m_page_end = m_audio;
			m_segments.clear();
			m_segment = 0;
			m_position = 0;
			m_previous_size = 0;
			m_ready = m_taken = 0;
			return static_cast<bool>(m_file);
		}

		// Interleaved, between -1 and 1. Returns the number of frames, fewer than asked at the end.
		size_t read(float* out, const size_t frames)
		{
			size_t done = 0;
			while (done < frames)
			{
				if (m_taken == m_ready)
				{
					if (m_position >= m_length || !next_packet()) {
						break;
					}
					m_ready = m_taken = 0;
					decode_packet();       // a broken packet leaves nothing and is passed over
					m_ready = static_cast<size_t>((std::min)(static_cast<int64_t>(m_ready), m_length - m_position));
					m_position += static_cast<int64_t>(m_ready);
					continue;
				}
				const size_t n = (std::min)(frames - done, m_ready - m_taken);
				for (size_t i = 0; i < n; ++i) {
					for (int32_t c = 0; c < m_channels; ++c) {
						*out++ = m_output[c][m_taken + i];
					}
				}
				m_taken += n;
				done += n;
			}
			return done;
		}

	private:
		// --- pages and packets

		bool find_length()
		{
			// The last page says how many frames there are. A page is at most 65307 bytes.
			m_file.seekg(0, std::ios::end);
			const int64_t size = m_file.tellg();
			const int64_t from = (std::max)(int64_t{ 0 }, size - 65307);
			std::vector<char> tail(static_cast<size_t>(size - from));
			m_file.seekg(from);
			m_file.read(tail.data(), static_cast<std::streamsize>(tail.size()));
			for (int64_t i = static_cast<int64_t>(tail.size()) - 27; i >= 0; --i)
			{
				if (memcmp(&tail[static_cast<size_t>(i)], "OggS", 4) == 0)
				{
					memcpy(&m_length, &tail[static_cast<size_t>(i) + 6], 8);
					m_file.clear();
					m_file.seekg(0);
					return m_length > 0;
				}
			}
			return false;
		}

		bool next_page()
		{
			uint8_t head[27];
			m_file.seekg(m_page_end);
			if (!m_file.read(reinterpret_cast<char*>(head), sizeof(head)) || memcmp(head, "OggS", 4) != 0) {
				return false;
			}
			m_segments.resize(head[26]);
			if (!m_file.read(reinterpret_cast<char*>(m_segments.data()), static_cast<std::streamsize>(m_segments.size()))) {
				return false;
			}
			m_segment = 0;
			m_page_end += 27 + static_cast<int64_t>(m_segments.size());
			for (const uint8_t s : m_segments) {
				m_page_end += s;
			}
			return true;
		}

		bool next_packet()
		{
			m_packet.clear();
			m_bit = 0;
			m_ended = false;
			for (;;)
			{
				while (m_segment == m_segments.size()) {
					if (!next_page()) {
						return false;
					}
				}
				const uint8_t size = m_segments[m_segment++];
				const size_t at = m_packet.size();
				m_packet.resize(at + size);
				if (size && !m_file.read(reinterpret_cast<char*>(&m_packet[at]), size)) {
					return false;
				}
				if (size < 255) {
					return true;
				}
			}
		}

		uint32_t bits(const uint32_t count)
		{
			uint32_t v = 0;
			for (uint32_t have = 0; have < count; )
			{
				const size_t at = m_bit >> 3;
				if (at >= m_packet.size()) {
					m_ended = true;
					return 0;
				}
				const uint32_t from = m_bit & 7, n = (std::min)(8 - from, count - have);
				v |= ((m_packet[at] >> from) & ((1u << n) - 1)) << have;
				have += n;
				m_bit += n;
			}
			return v;
		}

		bool flag() { return bits(1) != 0; }

		static uint32_t ilog(uint32_t v)
		{
			uint32_t n = 0;
			for (; v; v >>= 1) {
				++n;
			}
			return n;
		}

		bool header(const uint32_t type)
		{
			constexpr char NAME[] = "vorbis";
			bool ok = bits(8) == type;
			for (int i = 0; i < 6; ++i) {
				ok = bits(8) == static_cast<uint32_t>(NAME[i]) && ok;
			}
			return ok && !m_ended;
		}

		bool read_identification()
		{
			if (!header(1) || bits(32) != 0) {
				return false;
			}
			m_channels = static_cast<int32_t>(bits(8));
			m_rate = static_cast<int32_t>(bits(32));
			bits(32); bits(32); bits(32);
			const uint32_t small_block = bits(4), large_block = bits(4);
			if (!flag() || m_channels < 1 || m_channels > 8 || m_rate < 1 || small_block < 6 || large_block > 13 || small_block > large_block) {
				return false;
			}
			for (int i = 0; i < 2; ++i) {
				m_block[i].prepare(1u << (i ? large_block : small_block));
			}
			return true;
		}

		// --- codebooks

		struct codebook
		{
			uint32_t dimensions = 0, entries = 0;
			std::vector<int32_t> tree;          // pairs: another pair, or ~entry; 0 is no code
			std::vector<float> values;          // entries x dimensions, empty without a lookup
		};

		static float float32(const uint32_t v)
		{
			const auto mantissa = static_cast<double>(v & 0x1FFFFF);
			return static_cast<float>(std::ldexp(v >> 31 ? -mantissa : mantissa, static_cast<int>((v >> 21) & 0x3FF) - 788));
		}

		static bool build_tree(codebook& book, const std::vector<uint8_t>& lengths)
		{
			book.tree.assign(2, 0);
			uint32_t open[33]{};        // the lowest free code of each length, from the top bit down
			bool first = true;
			uint32_t used = 0;
			int32_t last = 0;
			for (uint32_t e = 0; e < book.entries; ++e)
			{
				const uint32_t length = lengths[e];
				if (!length) {
					continue;
				}
				uint32_t code = 0;
				if (first)
				{
					first = false;
					for (uint32_t i = 1; i <= length; ++i) {
						open[i] = 1u << (32 - i);
					}
				}
				else
				{
					uint32_t z = length;
					while (z && !open[z]) {
						--z;
					}
					if (!z) {
						return false;       // more codes than fit
					}
					code = open[z];
					open[z] = 0;
					for (uint32_t y = length; y > z; --y) {
						open[y] = code + (1u << (32 - y));
					}
				}

				size_t node = 0;
				for (uint32_t i = 0; i < length; ++i)
				{
					const size_t side = node + ((code >> (31 - i)) & 1);
					if (i + 1 == length) {
						book.tree[side] = ~static_cast<int32_t>(e);
					}
					else
					{
						if (book.tree[side] <= 0)
						{
							book.tree[side] = static_cast<int32_t>(book.tree.size());
							book.tree.resize(book.tree.size() + 2, 0);
						}
						node = static_cast<size_t>(book.tree[side]);
					}
				}
				++used;
				last = static_cast<int32_t>(e);
			}
			if (used == 1) {
				book.tree = { ~last, ~last };       // whatever the bit says
			}
			return true;
		}

		bool read_codebook(codebook& book)
		{
			if (bits(24) != 0x564342) {
				return false;
			}
			book.dimensions = bits(16);
			book.entries = bits(24);
			if (!book.dimensions || !book.entries || book.entries > 1u << 20) {
				return false;
			}

			std::vector<uint8_t> lengths(book.entries, 0);
			if (flag())
			{
				uint32_t length = bits(5) + 1;
				for (uint32_t e = 0; e < book.entries; ++length)
				{
					const uint32_t n = bits(ilog(book.entries - e));
					if (length > 32 || n > book.entries - e || m_ended) {
						return false;
					}
					std::fill_n(lengths.begin() + static_cast<std::ptrdiff_t>(e), n, static_cast<uint8_t>(length));
					e += n;
				}
			}
			else
			{
				const bool sparse = flag();
				for (auto& l : lengths) {
					if (!sparse || flag()) {
						l = static_cast<uint8_t>(bits(5) + 1);
					}
				}
			}
			if (m_ended || !build_tree(book, lengths)) {
				return false;
			}

			const uint32_t lookup = bits(4);
			if (lookup > 2) {
				return false;
			}
			if (lookup)
			{
				const float minimum = float32(bits(32)), delta = float32(bits(32));
				const uint32_t width = bits(4) + 1;
				const bool sequence = flag();

				uint64_t count = static_cast<uint64_t>(book.entries) * book.dimensions;
				if (count > 1u << 24) {
					return false;
				}
				if (lookup == 1)
				{
					// The most values a side with which every entry still has a place of its own.
					const auto fits = [&](const uint64_t side) {
						uint64_t all = 1;
						for (uint32_t d = 0; d < book.dimensions && all <= book.entries; ++d) {
							all *= side;
						}
						return all <= book.entries;
					};
					count = 1;
					while (fits(count + 1)) {
						++count;
					}
				}
				std::vector<uint32_t> steps(static_cast<size_t>(count));
				for (auto& s : steps) {
					s = bits(width);
				}

				book.values.resize(static_cast<size_t>(book.entries) * book.dimensions);
				for (uint32_t e = 0; e < book.entries; ++e)
				{
					float last = 0.0f;
					uint64_t divisor = 1;
					for (uint32_t d = 0; d < book.dimensions; ++d)
					{
						const size_t at = lookup == 1 ? static_cast<size_t>(e / divisor % count)
							: static_cast<size_t>(e) * book.dimensions + d;
						const float v = static_cast<float>(steps[at]) * delta + minimum + last;
						book.values[static_cast<size_t>(e) * book.dimensions + d] = v;
						if (sequence) {
							last = v;
						}
						divisor = (std::min)(divisor * count, uint64_t{ 1 } << 32);
					}
				}
			}
			return !m_ended;
		}

		// Negative at the end of the packet.
		int32_t entry(const codebook& book)
		{
			int32_t node = 0;
			do {
				node = book.tree[static_cast<size_t>(node) + bits(1)];
				if (m_ended || node == 0) {
					m_ended = true;
					return -1;
				}
			} while (node > 0);
			return ~node;
		}

		// --- the rest of the setup

		struct floor1
		{
			struct part { uint32_t dimensions, subclasses, master; int32_t books[8]; };
			std::vector<uint32_t> partitions;
			std::vector<part> classes;
			uint32_t multiplier = 1;
			std::vector<uint32_t> x;
			std::vector<uint32_t> order, low, high;      // by x; and each point's neighbours among those before it
		};

		struct residue
		{
			uint32_t type, begin, end, partition, classifications, book;
			std::vector<std::array<int32_t, 8>> books;
		};

		struct mapping
		{
			std::vector<std::pair<uint32_t, uint32_t>> coupling;
			std::vector<uint32_t> mux;
			std::vector<std::pair<uint32_t, uint32_t>> submaps;      // floor, residue
		};

		struct mode { bool large; uint32_t mapping; };

		bool read_floor(floor1& f)
		{
			if (bits(16) != 1) {
				return false;
			}
			f.partitions.resize(bits(5));
			uint32_t classes = 0;
			for (auto& p : f.partitions) {
				p = bits(4);
				classes = (std::max)(classes, p + 1);
			}
			f.classes.resize(classes);
			for (auto& c : f.classes)
			{
				c.dimensions = bits(3) + 1;
				c.subclasses = bits(2);
				c.master = c.subclasses ? bits(8) : 0;
				if (c.master >= m_books.size()) {
					return false;
				}
				for (uint32_t i = 0; i < 1u << c.subclasses; ++i) {
					c.books[i] = static_cast<int32_t>(bits(8)) - 1;
					if (c.books[i] >= static_cast<int32_t>(m_books.size())) {
						return false;
					}
				}
			}
			f.multiplier = bits(2) + 1;
			const uint32_t range = bits(4);
			f.x = { 0, 1u << range };
			for (const uint32_t p : f.partitions) {
				for (uint32_t i = 0; i < f.classes[p].dimensions; ++i) {
					f.x.push_back(bits(range));
				}
			}

			const auto n = static_cast<uint32_t>(f.x.size());
			for (uint32_t i = 0; i < n; ++i) {
				f.order.push_back(i);
			}
			std::sort(f.order.begin(), f.order.end(), [&](const uint32_t a, const uint32_t b) { return f.x[a] < f.x[b]; });
			f.low.assign(n, 0);
			f.high.assign(n, 1);
			for (uint32_t i = 2; i < n; ++i) {
				for (uint32_t j = 0; j < i; ++j) {
					if (f.x[j] < f.x[i] && f.x[j] > f.x[f.low[i]]) {
						f.low[i] = j;
					}
					if (f.x[j] > f.x[i] && f.x[j] < f.x[f.high[i]]) {
						f.high[i] = j;
					}
				}
			}
			for (uint32_t i = 1; i < n; ++i) {
				if (f.x[f.order[i]] == f.x[f.order[i - 1]]) {
					return false;
				}
			}
			return !m_ended;
		}

		bool read_residue(residue& r)
		{
			r.type = bits(16);
			r.begin = bits(24);
			r.end = bits(24);
			r.partition = bits(24) + 1;
			r.classifications = bits(6) + 1;
			r.book = bits(8);
			if (r.type > 2 || r.end < r.begin || r.book >= m_books.size()) {
				return false;
			}
			std::vector<uint32_t> cascade(r.classifications);
			for (auto& c : cascade) {
				c = bits(3);
				if (flag()) {
					c |= bits(5) << 3;
				}
			}
			for (const uint32_t c : cascade)
			{
				std::array<int32_t, 8> books{};
				for (uint32_t i = 0; i < 8; ++i)
				{
					books[i] = c >> i & 1 ? static_cast<int32_t>(bits(8)) : -1;
					if (books[i] >= static_cast<int32_t>(m_books.size()) || (books[i] >= 0 && m_books[static_cast<size_t>(books[i])].values.empty())) {
						return false;
					}
				}
				r.books.push_back(books);
			}
			return !m_ended;
		}

		bool read_mapping(mapping& m)
		{
			if (bits(16) != 0) {
				return false;
			}
			const uint32_t submaps = flag() ? bits(4) + 1 : 1;
			const auto channels = static_cast<uint32_t>(m_channels);
			if (flag())
			{
				m.coupling.resize(bits(8) + 1);
				for (auto& [magnitude, angle] : m.coupling)
				{
					magnitude = bits(ilog(channels - 1));
					angle = bits(ilog(channels - 1));
					if (magnitude == angle || magnitude >= channels || angle >= channels) {
						return false;
					}
				}
			}
			if (bits(2) != 0) {
				return false;
			}
			m.mux.assign(channels, 0);
			if (submaps > 1) {
				for (auto& s : m.mux) {
					s = bits(4);
					if (s >= submaps) {
						return false;
					}
				}
			}
			m.submaps.resize(submaps);
			for (auto& [floor, residue] : m.submaps)
			{
				bits(8);
				floor = bits(8);
				residue = bits(8);
				if (floor >= m_floors.size() || residue >= m_residues.size()) {
					return false;
				}
			}
			return !m_ended;
		}

		bool read_setup()
		{
			if (!header(5)) {
				return false;
			}
			m_books.resize(bits(8) + 1);
			for (auto& b : m_books) {
				if (!read_codebook(b)) {
					return false;
				}
			}
			for (uint32_t n = bits(6) + 1; n; --n) {
				if (bits(16) != 0) {
					return false;
				}
			}
			m_floors.resize(bits(6) + 1);
			for (auto& f : m_floors) {
				if (!read_floor(f)) {
					return false;
				}
			}
			m_residues.resize(bits(6) + 1);
			for (auto& r : m_residues) {
				if (!read_residue(r)) {
					return false;
				}
			}
			m_mappings.resize(bits(6) + 1);
			for (auto& m : m_mappings) {
				if (!read_mapping(m)) {
					return false;
				}
			}
			m_modes.resize(bits(6) + 1);
			for (auto& m : m_modes)
			{
				m.large = flag();
				if (bits(32) != 0) {
					return false;
				}
				m.mapping = bits(8);
				if (m.mapping >= m_mappings.size()) {
					return false;
				}
			}
			return flag() && !m_ended;
		}

		// --- sound

		// Back from frequencies, and the slopes blocks overlap with.
		struct block
		{
			using complex = std::complex<float>;

			uint32_t size = 0;
			std::vector<float> slope;           // rising, half a block long
			std::vector<complex> twist, roots, work;
			std::vector<uint32_t> reversed;

			void prepare(const uint32_t n)
			{
				constexpr double PI = 3.14159265358979323846;
				size = n;
				slope.resize(n / 2);
				for (uint32_t i = 0; i < n / 2; ++i) {
					const double s = sin((i + 0.5) / (n / 2) * PI / 2.0);
					slope[i] = static_cast<float>(sin(PI / 2.0 * s * s));
				}
				const uint32_t quarter = n / 4;
				for (uint32_t i = 0; i < quarter; ++i) {
					twist.push_back(static_cast<complex>(std::polar(1.0, -PI * (4.0 * i + 0.5) / (2.0 * n))));
				}
				for (uint32_t i = 0; i < quarter / 2; ++i) {
					roots.push_back(static_cast<complex>(std::polar(1.0, -2.0 * PI * i / quarter)));
				}
				reversed.assign(quarter, 0);
				for (uint32_t i = 1; i < quarter; ++i) {
					reversed[i] = reversed[i / 2] / 2 + (i & 1 ? quarter / 2 : 0);
				}
				work.resize(quarter);
			}

			static complex times(const complex a, const complex b) {
				return { a.real() * b.real() - a.imag() * b.imag(), a.real() * b.imag() + a.imag() * b.real() };
			}

			// size / 2 frequencies to size samples: a DCT of type 4 through a complex FFT, unfolded.
			void inverse(const float* in, float* out)
			{
				const uint32_t half = size / 2, quarter = size / 4;
				for (uint32_t i = 0; i < quarter; ++i) {
					work[reversed[i]] = times({ in[2 * i], in[half - 1 - 2 * i] }, twist[i]);
				}
				for (uint32_t span = 1; span < quarter; span *= 2) {
					for (uint32_t from = 0; from < quarter; from += 2 * span) {
						for (uint32_t i = 0; i < span; ++i)
						{
							const auto a = work[from + i], b = times(work[from + i + span], roots[i * (quarter / 2 / span)]);
							work[from + i] = a + b;
							work[from + i + span] = a - b;
						}
					}
				}

				// Every value lands in two places.
				const auto put = [&](const uint32_t i, const float v)
				{
					if (i >= quarter) {
						out[i - quarter] = v;
						out[3 * quarter - 1 - i] = -v;
					}
					else {
						out[3 * quarter + i] = -v;
						out[3 * quarter - 1 - i] = -v;
					}
				};
				for (uint32_t i = 0; i < quarter; ++i) {
					const auto v = times(work[i], twist[i]);
					put(2 * i, v.real());
					put(half - 1 - 2 * i, -v.imag());
				}
			}
		};

		bool decode_floor(const floor1& f, std::vector<int32_t>& y)
		{
			y.clear();
			if (!flag()) {
				return false;
			}
			constexpr uint32_t RANGES[4] = { 256, 128, 86, 64 };
			const uint32_t range = RANGES[f.multiplier - 1];
			std::vector<int32_t> raw{ static_cast<int32_t>(bits(ilog(range - 1))), static_cast<int32_t>(bits(ilog(range - 1))) };
			for (const uint32_t p : f.partitions)
			{
				const auto& c = f.classes[p];
				uint32_t choice = 0;
				if (c.subclasses) {
					choice = static_cast<uint32_t>((std::max)(0, entry(m_books[c.master])));
				}
				for (uint32_t i = 0; i < c.dimensions; ++i)
				{
					const int32_t book = c.books[choice & ((1u << c.subclasses) - 1)];
					choice >>= c.subclasses;
					raw.push_back(book >= 0 ? entry(m_books[static_cast<size_t>(book)]) : 0);
				}
			}
			if (m_ended) {
				return false;
			}

			// Each point is stored as its distance from the line between its neighbours.
			y.assign(f.x.size(), 0);
			std::vector<bool> used(f.x.size(), false);
			y[0] = raw[0];
			y[1] = raw[1];
			used[0] = used[1] = true;
			for (size_t i = 2; i < f.x.size(); ++i)
			{
				const uint32_t low = f.low[i], high = f.high[i];
				const int32_t predicted = on_line(f.x[low], y[low], f.x[high], y[high], f.x[i]);
				const int32_t above = static_cast<int32_t>(range) - predicted, below = predicted;
				const int32_t room = 2 * (std::min)(above, below), v = raw[i];
				if (!v) {
					y[i] = predicted;
					continue;
				}
				used[low] = used[high] = used[i] = true;
				if (v >= room) {
					y[i] = above > below ? v - below + predicted : predicted - v + above - 1;
				}
				else {
					y[i] = v & 1 ? predicted - (v + 1) / 2 : predicted + v / 2;
				}
				y[i] = std::clamp(y[i], 0, static_cast<int32_t>(range) - 1);
			}
			for (size_t i = 0; i < y.size(); ++i) {
				y[i] = used[i] ? y[i] * static_cast<int32_t>(f.multiplier) : -1;
			}
			return true;
		}

		static int32_t on_line(const uint32_t x0, const int32_t y0, const uint32_t x1, const int32_t y1, const uint32_t x)
		{
			const int32_t dy = y1 - y0;
			const int32_t off = static_cast<int32_t>(static_cast<int64_t>(std::abs(dy)) * (x - x0) / (x1 - x0));
			return dy < 0 ? y0 - off : y0 + off;
		}

		static float level(const int32_t i)
		{
			static const auto table = [] {
				std::array<float, 256> t{};
				for (int k = 0; k < 256; ++k) {
					t[static_cast<size_t>(k)] = static_cast<float>(pow(10.0, 7.0 * (k - 255) / 256.0));
				}
				return t;
			}();
			return table[static_cast<size_t>(std::clamp(i, 0, 255))];
		}

		// Multiplies the spectrum by the curve through the points.
		static void apply_floor(const floor1& f, const std::vector<int32_t>& y, float* spectrum, const uint32_t n)
		{
			uint32_t x0 = 0;
			int32_t y0 = y[0];
			for (size_t k = 1; k < f.order.size(); ++k)
			{
				const uint32_t i = f.order[k];
				if (y[i] < 0) {
					continue;
				}
				const uint32_t x1 = f.x[i];
				const int32_t dy = y[i] - y0, dx = static_cast<int32_t>(x1 - x0), base = dy / dx;
				const int32_t rest = std::abs(dy) - std::abs(base) * dx, step = dy < 0 ? base - 1 : base + 1;
				int32_t at = y0, error = 0;
				for (uint32_t x = x0; x < (std::min)(x1, n); ++x)
				{
					if (x > x0)
					{
						error += rest;
						if (error >= dx) {
							error -= dx;
							at += step;
						}
						else {
							at += base;
						}
					}
					spectrum[x] *= level(at);
				}
				x0 = x1;
				y0 = y[i];
			}
			for (uint32_t x = x0; x < n; ++x) {
				spectrum[x] *= level(y0);
			}
		}

		void decode_residue(const residue& r, const std::vector<float*>& to, const std::vector<bool>& silent, const uint32_t n)
		{
			// Type 2 has the channels woven into one long vector.
			const bool woven = r.type == 2;
			if (std::all_of(silent.begin(), silent.end(), [](const bool s) { return s; })) {
				return;
			}
			const auto channels = static_cast<uint32_t>(to.size());
			const uint32_t vectors = woven ? 1 : channels, length = woven ? n * channels : n;
			const uint32_t begin = (std::min)(r.begin, length), end = (std::min)(r.end, length);
			const uint32_t partitions = (end - begin) / r.partition;
			const auto& classbook = m_books[r.book];
			std::vector<std::vector<uint32_t>> classes(vectors, std::vector<uint32_t>(partitions + classbook.dimensions, 0));

			for (uint32_t pass = 0; pass < 8; ++pass)
			{
				for (uint32_t p = 0; p < partitions; )
				{
					if (pass == 0)
					{
						for (uint32_t v = 0; v < vectors; ++v)
						{
							if (!woven && silent[v]) {
								continue;
							}
							int32_t packed = entry(classbook);
							if (packed < 0) {
								return;
							}
							for (uint32_t i = classbook.dimensions; i-- > 0; ) {
								classes[v][p + i] = static_cast<uint32_t>(packed) % r.classifications;
								packed /= static_cast<int32_t>(r.classifications);
							}
						}
					}
					for (uint32_t i = 0; i < classbook.dimensions && p < partitions; ++i, ++p)
					{
						for (uint32_t v = 0; v < vectors; ++v)
						{
							const int32_t which = !woven && silent[v] ? -1 : r.books[classes[v][p]][pass];
							if (which < 0) {
								continue;
							}
							const auto& book = m_books[static_cast<size_t>(which)];
							const uint32_t at = begin + p * r.partition, steps = r.partition / book.dimensions;
							const auto count = r.type == 0 ? steps : (r.partition + book.dimensions - 1) / book.dimensions;
							for (uint32_t s = 0; s < count; ++s)
							{
								const int32_t e = entry(book);
								if (e < 0) {
									return;
								}
								const float* values = &book.values[static_cast<size_t>(e) * book.dimensions];
								for (uint32_t d = 0; d < book.dimensions; ++d)
								{
									const uint32_t x = at + (r.type == 0 ? s + d * steps : s * book.dimensions + d);
									if (x < length) {
										(woven ? to[x % channels][x / channels] : to[v][x]) += values[d];
									}
								}
							}
						}
					}
				}
			}
		}

		bool decode_packet()
		{
			if (flag()) {
				return false;       // not sound
			}
			const uint32_t which = bits(ilog(static_cast<uint32_t>(m_modes.size()) - 1));
			if (m_ended || which >= m_modes.size()) {
				return false;
			}
			const auto& mode = m_modes[which];
			auto& block = m_block[mode.large];
			const uint32_t n = block.size, half = n / 2;
			const bool long_before = mode.large && flag(), long_after = mode.large && flag();
			if (m_ended) {
				return false;
			}

			const auto& map = m_mappings[mode.mapping];
			const auto channels = static_cast<size_t>(m_channels);
			std::vector<std::vector<int32_t>> curves(channels);
			std::vector<std::vector<float>> spectra(channels, std::vector<float>(half, 0.0f));
			std::vector<bool> silent(channels), skipped(channels);
			for (size_t c = 0; c < channels; ++c)
			{
				silent[c] = !decode_floor(m_floors[map.submaps[map.mux[c]].first], curves[c]);
				if (m_ended) {
					break;              // the rest of the block is silent
				}
			}
			if (m_ended) {
				std::fill(silent.begin(), silent.end(), true);
			}
			skipped = silent;
			for (const auto& [magnitude, angle] : map.coupling) {
				if (!skipped[magnitude] || !skipped[angle]) {
					skipped[magnitude] = skipped[angle] = false;
				}
			}
			for (uint32_t s = 0; s < map.submaps.size(); ++s)
			{
				std::vector<float*> to;
				std::vector<bool> skip;
				for (size_t c = 0; c < channels; ++c) {
					if (map.mux[c] == s) {
						to.push_back(spectra[c].data());
						skip.push_back(skipped[c]);
					}
				}
				if (!to.empty()) {
					decode_residue(m_residues[map.submaps[s].second], to, skip, half);
				}
			}
			for (size_t i = map.coupling.size(); i-- > 0; )
			{
				auto& magnitude = spectra[map.coupling[i].first];
				auto& angle = spectra[map.coupling[i].second];
				for (uint32_t x = 0; x < half; ++x)
				{
					const float m = magnitude[x], a = angle[x];
					if (m > 0.0f) {
						magnitude[x] = a > 0.0f ? m : m + a;
						angle[x] = a > 0.0f ? m - a : m;
					}
					else {
						magnitude[x] = a > 0.0f ? m : m - a;
						angle[x] = a > 0.0f ? m + a : m;
					}
				}
			}

			// A long block next to a short one overlaps only as far as the short one reaches.
			const auto slope_before = mode.large && !long_before ? &m_block[0] : &block;
			const auto slope_after = mode.large && !long_after ? &m_block[0] : &block;
			const uint32_t before = m_previous_size / 4, ready = m_previous_size ? before + n / 4 : 0;
			std::vector<float> samples(n);
			for (size_t c = 0; c < channels; ++c)
			{
				if (silent[c]) {
					std::fill(samples.begin(), samples.end(), 0.0f);
				}
				else {
					apply_floor(m_floors[map.submaps[map.mux[c]].first], curves[c], spectra[c].data(), half);
					block.inverse(spectra[c].data(), samples.data());
				}
				window(samples.data(), half, slope_before->slope, false);
				window(samples.data() + half, half, slope_after->slope, true);

				auto& out = m_output[c];
				auto& tail = m_tail[c];
				out.assign(ready, 0.0f);
				for (uint32_t i = 0; i < ready; ++i)
				{
					if (i < tail.size()) {
						out[i] = tail[i];
					}
					if (i + n / 4 >= before && i + n / 4 - before < half) {
						out[i] += samples[i + n / 4 - before];
					}
				}
				tail.assign(samples.begin() + half, samples.end());
			}
			m_previous_size = n;
			m_ready = ready;
			return true;
		}

		// Half a block, with the slope in its middle.
		static void window(float* half_block, const uint32_t half, const std::vector<float>& slope, const bool falling)
		{
			const auto length = static_cast<uint32_t>(slope.size());
			const uint32_t from = (half - length) / 2;
			for (uint32_t i = 0; i < half; ++i)
			{
				const uint32_t k = falling ? half - 1 - i : i;
				half_block[i] *= k < from ? 0.0f : k < from + length ? slope[k - from] : 1.0f;
			}
		}

		std::ifstream m_file;
		int64_t m_page_end = 0, m_audio = 0, m_length = 0, m_position = 0;
		std::vector<uint8_t> m_segments, m_packet;
		size_t m_segment = 0, m_bit = 0;
		bool m_ended = false;

		int32_t m_channels = 0, m_rate = 0;
		block m_block[2];
		std::vector<codebook> m_books;
		std::vector<floor1> m_floors;
		std::vector<residue> m_residues;
		std::vector<mapping> m_mappings;
		std::vector<mode> m_modes;

		uint32_t m_previous_size = 0;
		std::vector<float> m_output[8], m_tail[8];
		size_t m_ready = 0, m_taken = 0;
	};
}
