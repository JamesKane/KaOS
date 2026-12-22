// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// XXH64 (LLD-01.7 §4.8), written from the published description of the algorithm ("xxHash fast
// digest algorithm", specification v0.1.1). It finds truncated and damaged metadata; it is not a
// security measure. In pieces or in one go.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace kaos::bootfs {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

class Xxh64
{
  public:
	constexpr explicit Xxh64(u64 seed)
	    : seed_(seed), v_{seed + kP1 + kP2, seed + kP2, seed, seed - kP1}
	{
	}

	constexpr void update(std::span<const u8> d)
	{
		total_ += d.size();
		std::size_t i = 0;
		if (held_ != 0) {
			while (held_ < 32 && i < d.size()) {
				buf_[held_++] = d[i++];
			}
			if (held_ < 32) {
				return;
			}
			stripe(buf_);
			held_ = 0;
		}
		for (; d.size() - i >= 32; i += 32) {
			stripe(d.data() + i);
		}
		while (i < d.size()) {
			buf_[held_++] = d[i++];
		}
	}

	constexpr u64 digest() const
	{
		u64 h = seed_ + kP5;
		if (total_ >= 32) {
			h = rotl(v_[0], 1) + rotl(v_[1], 7) + rotl(v_[2], 12) + rotl(v_[3], 18);
			for (const u64 v : v_) {
				h = (h ^ round(0, v)) * kP1 + kP4;
			}
		}
		h += total_;
		u32 i = 0;
		for (; held_ - i >= 8; i += 8) {
			h = rotl(h ^ round(0, load(buf_ + i, 8)), 27) * kP1 + kP4;
		}
		if (held_ - i >= 4) {
			h = rotl(h ^ (load(buf_ + i, 4) * kP1), 23) * kP2 + kP3;
			i += 4;
		}
		for (; i < held_; i++) {
			h = rotl(h ^ (buf_[i] * kP5), 11) * kP1;
		}
		h = (h ^ (h >> 33)) * kP2;
		h = (h ^ (h >> 29)) * kP3;
		return h ^ (h >> 32);
	}

  private:
	static constexpr u64 kP1 = 0x9E3779B185EBCA87;
	static constexpr u64 kP2 = 0xC2B2AE3D27D4EB4F;
	static constexpr u64 kP3 = 0x165667B19E3779F9;
	static constexpr u64 kP4 = 0x85EBCA77C2B2AE63;
	static constexpr u64 kP5 = 0x27D4EB2F165667C5;

	static constexpr u64 rotl(u64 x, u32 r) { return (x << r) | (x >> (64 - r)); }
	static constexpr u64 load(const u8* p, u32 n)
	{
		u64 v = 0;
		for (u32 i = 0; i < n; i++) {
			v |= u64{p[i]} << (8 * i);
		}
		return v;
	}
	static constexpr u64 round(u64 acc, u64 lane) { return rotl(acc + lane * kP2, 31) * kP1; }
	constexpr void stripe(const u8* p)
	{
		for (u32 i = 0; i < 4; i++) {
			v_[i] = round(v_[i], load(p + 8 * std::size_t{i}, 8));
		}
	}

	u64 seed_;
	u64 v_[4];
	u64 total_ = 0;
	u8 buf_[32]{};
	u32 held_ = 0;
};

constexpr u64 xxh64(std::span<const u8> data, u64 seed)
{
	Xxh64 h(seed);
	h.update(data);
	return h.digest();
}

} // namespace kaos::bootfs
