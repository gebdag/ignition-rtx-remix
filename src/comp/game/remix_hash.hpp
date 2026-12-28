#pragma once

#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <intrin.h>
#include <string>
#include <unordered_set>
#include <vector>

// The numbers Remix knows a draw call by, "mesh_<hash>" in a mod: XXH3 over what is drawn.
namespace comp::game::remix_hash
{
	namespace xxh
	{
		constexpr uint32_t P32_1 = 0x9E3779B1u, P32_2 = 0x85EBCA77u, P32_3 = 0xC2B2AE3Du;
		constexpr uint64_t P64_1 = 0x9E3779B185EBCA87ull, P64_2 = 0xC2B2AE3D27D4EB4Full, P64_3 = 0x165667B19E3779F9ull,
			P64_4 = 0x85EBCA77C2B2AE63ull, P64_5 = 0x27D4EB2F165667C5ull;

		inline constexpr uint8_t SECRET[192] = {
			0xb8, 0xfe, 0x6c, 0x39, 0x23, 0xa4, 0x4b, 0xbe, 0x7c, 0x01, 0x81, 0x2c, 0xf7, 0x21, 0xad, 0x1c, 0xde, 0xd4, 0x6d, 0xe9, 0x83, 0x90, 0x97, 0xdb,
			0x72, 0x40, 0xa4, 0xa4, 0xb7, 0xb3, 0x67, 0x1f, 0xcb, 0x79, 0xe6, 0x4e, 0xcc, 0xc0, 0xe5, 0x78, 0x82, 0x5a, 0xd0, 0x7d, 0xcc, 0xff, 0x72, 0x21,
			0xb8, 0x08, 0x46, 0x74, 0xf7, 0x43, 0x24, 0x8e, 0xe0, 0x35, 0x90, 0xe6, 0x81, 0x3a, 0x26, 0x4c, 0x3c, 0x28, 0x52, 0xbb, 0x91, 0xc3, 0x00, 0xcb,
			0x88, 0xd0, 0x65, 0x8b, 0x1b, 0x53, 0x2e, 0xa3, 0x71, 0x64, 0x48, 0x97, 0xa2, 0x0d, 0xf9, 0x4e, 0x38, 0x19, 0xef, 0x46, 0xa9, 0xde, 0xac, 0xd8,
			0xa8, 0xfa, 0x76, 0x3f, 0xe3, 0x9c, 0x34, 0x3f, 0xf9, 0xdc, 0xbb, 0xc7, 0xc7, 0x0b, 0x4f, 0x1d, 0x8a, 0x51, 0xe0, 0x4b, 0xcd, 0xb4, 0x59, 0x31,
			0xc8, 0x9f, 0x7e, 0xc9, 0xd9, 0x78, 0x73, 0x64, 0xea, 0xc5, 0xac, 0x83, 0x34, 0xd3, 0xeb, 0xc3, 0xc5, 0x81, 0xa0, 0xff, 0xfa, 0x13, 0x63, 0xeb,
			0x17, 0x0d, 0xdd, 0x51, 0xb7, 0xf0, 0xda, 0x49, 0xd3, 0x16, 0x55, 0x26, 0x29, 0xd4, 0x68, 0x9e, 0x2b, 0x16, 0xbe, 0x58, 0x7d, 0x47, 0xa1, 0xfc,
			0x8f, 0xf8, 0xb8, 0xd1, 0x7a, 0xd0, 0x31, 0xce, 0x45, 0xcb, 0x3a, 0x8f, 0x95, 0x16, 0x04, 0x28, 0xaf, 0xd7, 0xfb, 0xca, 0xbb, 0x4b, 0x40, 0x7e
		};

		inline uint32_t r32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return v; }
		inline uint64_t r64(const uint8_t* p) { uint64_t v; memcpy(&v, p, 8); return v; }

		// Both halves of the 128 bit product, folded into one.
		inline uint64_t fold(const uint64_t a, const uint64_t b)
		{
			const auto lo = [](const uint64_t v) { return static_cast<uint32_t>(v); };
			const auto hi = [](const uint64_t v) { return static_cast<uint32_t>(v >> 32); };
			const uint64_t ll = __emulu(lo(a), lo(b)), hl = __emulu(hi(a), lo(b)), lh = __emulu(lo(a), hi(b)), hh = __emulu(hi(a), hi(b));
			const uint64_t cross = (ll >> 32) + lo(hl) + lh;
			return ((cross << 32) | lo(ll)) ^ ((hl >> 32) + (cross >> 32) + hh);
		}

		inline uint64_t avalanche(uint64_t h)
		{
			h ^= h >> 37;
			h *= 0x165667919E3779F9ull;
			return h ^ (h >> 32);
		}

		// XXH3 of 4 to 16 bytes.
		inline uint64_t brief(const void* data, const size_t n, uint64_t seed)
		{
			const auto* p = static_cast<const uint8_t*>(data);
			if (n > 8)
			{
				const uint64_t lo = r64(p) ^ ((r64(SECRET + 24) ^ r64(SECRET + 32)) + seed);
				const uint64_t hi = r64(p + n - 8) ^ ((r64(SECRET + 40) ^ r64(SECRET + 48)) - seed);
				return avalanche(n + _byteswap_uint64(lo) + hi + fold(lo, hi));
			}
			seed ^= static_cast<uint64_t>(_byteswap_ulong(static_cast<uint32_t>(seed))) << 32;
			uint64_t h = (r32(p + n - 4) + (static_cast<uint64_t>(r32(p)) << 32)) ^ ((r64(SECRET + 8) ^ r64(SECRET + 16)) - seed);
			h ^= _rotl64(h, 49) ^ _rotl64(h, 24);
			h *= 0x9FB21C651E98DF25ull;
			h ^= (h >> 35) + n;
			h *= 0x9FB21C651E98DF25ull;
			return h ^ (h >> 28);
		}

		// XXH3 of more than 240 bytes, without a seed.
		inline uint64_t lengthy(const void* data, const size_t n)
		{
			constexpr size_t STRIPE = 64, STRIPES = (sizeof(SECRET) - STRIPE) / 8, BLOCK = STRIPE * STRIPES;
			const auto* p = static_cast<const uint8_t*>(data);
			uint64_t acc[8] = { P32_3, P64_1, P64_2, P64_3, P64_4, P32_2, P64_5, P32_1 };
			const auto add = [&acc](const uint8_t* in, const uint8_t* secret)
			{
				for (size_t i = 0; i < 8; ++i)
				{
					const uint64_t v = r64(in + i * 8), k = v ^ r64(secret + i * 8);
					acc[i ^ 1] += v;
					acc[i] += __emulu(static_cast<uint32_t>(k), static_cast<uint32_t>(k >> 32));
				}
			};
			const size_t blocks = (n - 1) / BLOCK;
			for (size_t b = 0; b < blocks; ++b)
			{
				for (size_t s = 0; s < STRIPES; ++s) {
					add(p + b * BLOCK + s * STRIPE, SECRET + s * 8);
				}
				for (size_t i = 0; i < 8; ++i) {
					acc[i] = ((acc[i] ^ (acc[i] >> 47)) ^ r64(SECRET + sizeof(SECRET) - STRIPE + i * 8)) * P32_1;
				}
			}
			for (size_t s = 0; s < (n - 1 - BLOCK * blocks) / STRIPE; ++s) {
				add(p + blocks * BLOCK + s * STRIPE, SECRET + s * 8);
			}
			add(p + n - STRIPE, SECRET + sizeof(SECRET) - STRIPE - 7);

			uint64_t h = n * P64_1;
			for (size_t i = 0; i < 4; ++i) {
				h += fold(acc[i * 2] ^ r64(SECRET + 11 + i * 16), acc[i * 2 + 1] ^ r64(SECRET + 19 + i * 16));
			}
			return avalanche(h);
		}

		// The older XXH64, of one 64 bit number.
		inline uint64_t mix(const uint64_t v, const uint64_t seed)
		{
			uint64_t h = seed + P64_5 + 8;
			h ^= _rotl64(v * P64_2, 31) * P64_1;
			h = _rotl64(h, 27) * P64_1 + P64_4;
			h = (h ^ (h >> 33)) * P64_2;
			h = (h ^ (h >> 29)) * P64_3;
			return h ^ (h >> 32);
		}
	}

	inline uint64_t texture(const void* texels, const size_t bytes) {
		return bytes > 240 ? xxh::lengthy(texels, bytes) : xxh::brief(texels, bytes, 0);
	}

	// Of a list of triangles without indices. `stride` in bytes, from one position to the next.
	inline uint64_t geometry(const void* positions, const size_t count, const size_t stride)
	{
		uint64_t h = 0;
		const auto* p = static_cast<const uint8_t*>(positions);
		for (size_t i = 0; i < count; ++i) {
			h = xxh::brief(p + i * stride, 12, h);
		}
		uint64_t d = 0;
		for (const uint32_t v : { 0u, static_cast<uint32_t>(count), 3u, 0u }) {
			d = xxh::brief(&v, 4, d);
		}
		return xxh::mix(d, xxh::mix(0, h));
	}

	// Every mesh that a mod names. Only the readable kind of file is searched, which is what the Toolkit writes.
	inline std::unordered_set<uint64_t> named_in(const std::filesystem::path& mods)
	{
		std::unordered_set<uint64_t> out;
		std::error_code error;
		for (std::filesystem::recursive_directory_iterator i(mods, error), end; !error && i != end; i.increment(error))
		{
			std::error_code none;
			if (i->path().extension() != ".usda" || i->file_size(none) > (64u << 20) || none) {
				continue;
			}
			std::ifstream in(i->path(), std::ios::binary);
			std::string text(static_cast<size_t>(i->file_size(none)), '\0');
			in.read(text.data(), static_cast<std::streamsize>(text.size()));
			for (size_t at = 0; (at = text.find("mesh_", at)) != std::string::npos; )
			{
				at += 5;
				char* stop = nullptr;
				const uint64_t hash = strtoull(text.c_str() + at, &stop, 16);
				if (stop == text.c_str() + at + 16) {
					out.insert(hash);
				}
			}
		}
		return out;
	}
}
