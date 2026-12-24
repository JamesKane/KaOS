// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// XXH3-64 (HLD-06-D3), written from the published description of the algorithm ("XXH3", in
// xxHash's specification, with its default secret). KFS's checksum of nodes and data, and with a
// seed the hash of names. It finds damage; it is not a security measure.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace kaos::kfs {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using i64 = std::int64_t;

namespace xxh3 {

// clang-format off
inline constexpr u8 kSecret[192] = {
	0xb8, 0xfe, 0x6c, 0x39, 0x23, 0xa4, 0x4b, 0xbe, 0x7c, 0x01, 0x81, 0x2c,
	0xf7, 0x21, 0xad, 0x1c, 0xde, 0xd4, 0x6d, 0xe9, 0x83, 0x90, 0x97, 0xdb,
	0x72, 0x40, 0xa4, 0xa4, 0xb7, 0xb3, 0x67, 0x1f, 0xcb, 0x79, 0xe6, 0x4e,
	0xcc, 0xc0, 0xe5, 0x78, 0x82, 0x5a, 0xd0, 0x7d, 0xcc, 0xff, 0x72, 0x21,
	0xb8, 0x08, 0x46, 0x74, 0xf7, 0x43, 0x24, 0x8e, 0xe0, 0x35, 0x90, 0xe6,
	0x81, 0x3a, 0x26, 0x4c, 0x3c, 0x28, 0x52, 0xbb, 0x91, 0xc3, 0x00, 0xcb,
	0x88, 0xd0, 0x65, 0x8b, 0x1b, 0x53, 0x2e, 0xa3, 0x71, 0x64, 0x48, 0x97,
	0xa2, 0x0d, 0xf9, 0x4e, 0x38, 0x19, 0xef, 0x46, 0xa9, 0xde, 0xac, 0xd8,
	0xa8, 0xfa, 0x76, 0x3f, 0xe3, 0x9c, 0x34, 0x3f, 0xf9, 0xdc, 0xbb, 0xc7,
	0xc7, 0x0b, 0x4f, 0x1d, 0x8a, 0x51, 0xe0, 0x4b, 0xcd, 0xb4, 0x59, 0x31,
	0xc8, 0x9f, 0x7e, 0xc9, 0xd9, 0x78, 0x73, 0x64, 0xea, 0xc5, 0xac, 0x83,
	0x34, 0xd3, 0xeb, 0xc3, 0xc5, 0x81, 0xa0, 0xff, 0xfa, 0x13, 0x63, 0xeb,
	0x17, 0x0d, 0xdd, 0x51, 0xb7, 0xf0, 0xda, 0x49, 0xd3, 0x16, 0x55, 0x26,
	0x29, 0xd4, 0x68, 0x9e, 0x2b, 0x16, 0xbe, 0x58, 0x7d, 0x47, 0xa1, 0xfc,
	0x8f, 0xf8, 0xb8, 0xd1, 0x7a, 0xd0, 0x31, 0xce, 0x45, 0xcb, 0x3a, 0x8f,
	0x95, 0x16, 0x04, 0x28, 0xaf, 0xd7, 0xfb, 0xca, 0xbb, 0x4b, 0x40, 0x7e,
};
// clang-format on

inline constexpr u64 kP32_1 = 0x9E3779B1, kP32_2 = 0x85EBCA77, kP32_3 = 0xC2B2AE3D;
inline constexpr u64 kP64_1 = 0x9E3779B185EBCA87, kP64_2 = 0xC2B2AE3D27D4EB4F;
inline constexpr u64 kP64_3 = 0x165667B19E3779F9, kP64_4 = 0x85EBCA77C2B2AE63;
inline constexpr u64 kP64_5 = 0x27D4EB2F165667C5;
inline constexpr u64 kMx1 = 0x165667919E3779F9, kMx2 = 0x9FB21C651E98DF25;

constexpr u64 r64(const u8* p)
{
	u64 v = 0;
	for (std::size_t i = 8; i-- > 0;) {
		v = (v << 8) | p[i];
	}
	return v;
}
constexpr u64 r32(const u8* p)
{
	return u64{p[0]} | u64{p[1]} << 8 | u64{p[2]} << 16 | u64{p[3]} << 24;
}
constexpr u64 rotl(u64 v, unsigned n)
{
	return (v << n) | (v >> (64 - n));
}
constexpr u64 swap64(u64 v)
{
	u64 r = 0;
	for (std::size_t i = 0; i < 8; i++) {
		r = (r << 8) | ((v >> (8 * i)) & 0xFF);
	}
	return r;
}
constexpr u64 fold(u64 a, u64 b)
{
	const unsigned __int128 p = static_cast<unsigned __int128>(a) * b;
	return u64(p) ^ u64(p >> 64);
}
constexpr u64 avalanche(u64 h)
{
	h ^= h >> 37;
	h *= kMx1;
	return h ^ (h >> 32);
}
constexpr u64 avalanche64(u64 h)
{
	h ^= h >> 33;
	h *= kP64_2;
	h ^= h >> 29;
	h *= kP64_3;
	return h ^ (h >> 32);
}
constexpr u64 mix16(const u8* in, const u8* secret, u64 seed)
{
	return fold(r64(in) ^ (r64(secret) + seed), r64(in + 8) ^ (r64(secret + 8) - seed));
}

constexpr u64 up_to_16(const u8* in, std::size_t n, u64 seed)
{
	const u8* s = kSecret;
	if (n > 8) {
		const u64 lo = r64(in) ^ ((r64(s + 24) ^ r64(s + 32)) + seed);
		const u64 hi = r64(in + n - 8) ^ ((r64(s + 40) ^ r64(s + 48)) - seed);
		return avalanche(n + swap64(lo) + hi + fold(lo, hi));
	}
	if (n >= 4) {
		seed ^= swap64(seed & 0xFFFFFFFF);
		const u64 keyed = (r32(in + n - 4) + (r32(in) << 32)) ^ ((r64(s + 8) ^ r64(s + 16)) - seed);
		u64 h = keyed ^ rotl(keyed, 49) ^ rotl(keyed, 24);
		h *= kMx2;
		h ^= (h >> 35) + n;
		h *= kMx2;
		return h ^ (h >> 28);
	}
	if (n > 0) {
		const u64 combined = u64{in[0]} << 16 | u64{in[n >> 1]} << 24 | in[n - 1] | u64{n} << 8;
		return avalanche64(combined ^ (((r32(s) ^ r32(s + 4)) + seed) & 0xFFFFFFFF'FFFFFFFF));
	}
	return avalanche64(seed ^ r64(s + 56) ^ r64(s + 64));
}

constexpr void accumulate(u64 acc[8], const u8* in, const u8* secret)
{
	for (std::size_t i = 0; i < 8; i++) {
		const u64 v = r64(in + 8 * i);
		const u64 k = v ^ r64(secret + 8 * i);
		acc[i ^ 1] += v;
		acc[i] += (k & 0xFFFFFFFF) * (k >> 32);
	}
}

constexpr u64 longer(const u8* in, std::size_t n, u64 seed)
{
	u8 own[192]{};
	const u8* secret = kSecret;
	if (seed != 0) {
		for (std::size_t i = 0; i < 12; i++) {
			const u64 lo = r64(kSecret + 16 * i) + seed, hi = r64(kSecret + 16 * i + 8) - seed;
			for (std::size_t b = 0; b < 8; b++) {
				own[16 * i + b] = u8(lo >> (8 * b));
				own[16 * i + 8 + b] = u8(hi >> (8 * b));
			}
		}
		secret = own;
	}
	u64 acc[8] = {kP32_3, kP64_1, kP64_2, kP64_3, kP64_4, kP32_2, kP64_5, kP32_1};
	const std::size_t blocks = (n - 1) / 1024;
	for (std::size_t b = 0; b < blocks; b++) {
		for (std::size_t s = 0; s < 16; s++) {
			accumulate(acc, in + b * 1024 + s * 64, secret + s * 8);
		}
		for (std::size_t i = 0; i < 8; i++) {
			acc[i] = (acc[i] ^ (acc[i] >> 47) ^ r64(secret + 128 + 8 * i)) * kP32_1;
		}
	}
	const std::size_t stripes = ((n - 1) - 1024 * blocks) / 64;
	for (std::size_t s = 0; s < stripes; s++) {
		accumulate(acc, in + blocks * 1024 + s * 64, secret + s * 8);
	}
	accumulate(acc, in + n - 64, secret + 192 - 64 - 7);
	u64 h = n * kP64_1;
	for (std::size_t i = 0; i < 4; i++) {
		h += fold(acc[2 * i] ^ r64(secret + 11 + 16 * i),
		          acc[2 * i + 1] ^ r64(secret + 19 + 16 * i));
	}
	return avalanche(h);
}

} // namespace xxh3

constexpr u64 xxh3_64(std::span<const u8> data, u64 seed = 0)
{
	using namespace xxh3;
	const u8* in = data.data();
	const std::size_t n = data.size();
	if (n <= 16) {
		return up_to_16(in, n, seed);
	}
	if (n <= 128) {
		u64 acc = n * kP64_1;
		if (n > 32) {
			if (n > 64) {
				if (n > 96) {
					acc += mix16(in + 48, kSecret + 96, seed) +
					       mix16(in + n - 64, kSecret + 112, seed);
				}
				acc += mix16(in + 32, kSecret + 64, seed) + mix16(in + n - 48, kSecret + 80, seed);
			}
			acc += mix16(in + 16, kSecret + 32, seed) + mix16(in + n - 32, kSecret + 48, seed);
		}
		return avalanche(acc + mix16(in, kSecret, seed) + mix16(in + n - 16, kSecret + 16, seed));
	}
	if (n <= 240) {
		u64 acc = n * kP64_1;
		for (std::size_t i = 0; i < 8; i++) {
			acc += mix16(in + 16 * i, kSecret + 16 * i, seed);
		}
		acc = avalanche(acc);
		for (std::size_t i = 8; i < n / 16; i++) {
			acc += mix16(in + 16 * i, kSecret + 16 * (i - 8) + 3, seed);
		}
		return avalanche(acc + mix16(in + n - 16, kSecret + 119, seed));
	}
	return longer(in, n, seed);
}

} // namespace kaos::kfs
