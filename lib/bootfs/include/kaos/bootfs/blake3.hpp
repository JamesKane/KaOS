// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BLAKE3-256, the plain hash (LLD-01.7 §4.6, §4.8) and the keyed one (LLD-03.1 §4.4), written from
// the BLAKE3 paper's §2: chunks of 1024 bytes, a stack of subtree values, one word at a time. The
// kernel never computes it.
#pragma once

#include "xxh64.hpp"

namespace kaos::bootfs {

class Blake3
{
  public:
	static constexpr u32 kOut = 32;

	constexpr Blake3() = default;
	// The keyed hash (the paper's §2.3): another function for each key.
	constexpr explicit Blake3(const u8 (&key)[kOut]) : mode_(kKeyed)
	{
		for (u32 i = 0; i < 8; i++) {
			key_[i] = u32{key[std::size_t{4} * i]} | u32{key[std::size_t{4} * i + 1]} << 8 |
			          u32{key[std::size_t{4} * i + 2]} << 16 |
			          u32{key[std::size_t{4} * i + 3]} << 24;
		}
		copy(cv_, key_);
	}

	constexpr void update(std::span<const u8> d)
	{
		for (const u8 b : d) {
			if (block_len_ == kBlock) {
				if (blocks_ == kChunkBlocks - 1) {
					end_chunk();
				} else {
					u32 out[16]{};
					compress(cv_, block_, chunk_, kBlock, start(), out);
					copy(cv_, out);
					blocks_++;
					clear_block();
				}
			}
			block_[block_len_++] = b;
		}
	}

	constexpr void finish(u8 (&digest)[kOut]) const
	{
		// The last node is held back from the stack, because it alone is the root.
		u32 cv[8]{};
		u32 block[16]{};
		u32 len = block_len_;
		u32 flags = start() | kChunkEnd;
		u64 counter = chunk_;
		copy(cv, cv_);
		words(block_, block);
		for (u32 i = depth_; i-- > 0;) {
			u32 out[16]{};
			compress_words(cv, block, counter, len, flags, out);
			parent(stack_[i], out, block);
			copy(cv, key_);
			counter = 0;
			len = kBlock;
			flags = kParent | mode_;
		}
		u32 out[16]{};
		compress_words(cv, block, 0, len, flags | kRoot, out);
		for (u32 i = 0; i < kOut; i++) {
			digest[i] = u8(out[i / 4] >> (8 * (i % 4)));
		}
	}

  private:
	static constexpr u32 kBlock = 64;
	static constexpr u32 kChunkBlocks = 16;
	static constexpr u32 kChunkStart = 1;
	static constexpr u32 kChunkEnd = 2;
	static constexpr u32 kParent = 4;
	static constexpr u32 kRoot = 8;
	static constexpr u32 kKeyed = 16;
	static constexpr u32 kIv[8] = {0x6A09E667, 0xBB67AE85, 0x3C6EF372, 0xA54FF53A,
	                               0x510E527F, 0x9B05688C, 0x1F83D9AB, 0x5BE0CD19};

	static constexpr u32 rotr(u32 x, u32 r) { return (x >> r) | (x << (32 - r)); }
	static constexpr void copy(u32 (&to)[8], const u32* from)
	{
		for (u32 i = 0; i < 8; i++) {
			to[i] = from[i];
		}
	}
	static constexpr void words(const u8 (&b)[kBlock], u32 (&w)[16])
	{
		for (u32 i = 0; i < 16; i++) {
			w[i] = u32{b[4 * std::size_t{i}]} | u32{b[std::size_t{4} * i + 1]} << 8 |
			       u32{b[std::size_t{4} * i + 2]} << 16 | u32{b[4 * std::size_t{i} + 3]} << 24;
		}
	}
	static constexpr void parent(const u32 (&left)[8], const u32 (&right)[16], u32 (&block)[16])
	{
		for (u32 i = 0; i < 8; i++) {
			block[i] = left[i];
			block[8 + i] = right[i];
		}
	}

	static constexpr void mix(u32 (&v)[16], u32 a, u32 b, u32 c, u32 d, u32 x, u32 y)
	{
		v[a] += v[b] + x;
		v[d] = rotr(v[d] ^ v[a], 16);
		v[c] += v[d];
		v[b] = rotr(v[b] ^ v[c], 12);
		v[a] += v[b] + y;
		v[d] = rotr(v[d] ^ v[a], 8);
		v[c] += v[d];
		v[b] = rotr(v[b] ^ v[c], 7);
	}

	static constexpr void compress_words(const u32 (&cv)[8], const u32 (&block)[16], u64 counter,
	                                     u32 len, u32 flags, u32 (&out)[16])
	{
		constexpr u8 kPermute[16] = {2, 6, 3, 10, 7, 0, 4, 13, 1, 11, 12, 5, 9, 14, 15, 8};
		u32 v[16] = {cv[0], cv[1],  cv[2],  cv[3],  cv[4],  cv[5],        cv[6],
		             cv[7], kIv[0], kIv[1], kIv[2], kIv[3], u32(counter), u32(counter >> 32),
		             len,   flags};
		u32 m[16]{};
		for (u32 i = 0; i < 16; i++) {
			m[i] = block[i];
		}
		for (u32 r = 0; r < 7; r++) {
			mix(v, 0, 4, 8, 12, m[0], m[1]);
			mix(v, 1, 5, 9, 13, m[2], m[3]);
			mix(v, 2, 6, 10, 14, m[4], m[5]);
			mix(v, 3, 7, 11, 15, m[6], m[7]);
			mix(v, 0, 5, 10, 15, m[8], m[9]);
			mix(v, 1, 6, 11, 12, m[10], m[11]);
			mix(v, 2, 7, 8, 13, m[12], m[13]);
			mix(v, 3, 4, 9, 14, m[14], m[15]);
			u32 next[16]{};
			for (u32 i = 0; i < 16; i++) {
				next[i] = m[kPermute[i]];
			}
			for (u32 i = 0; i < 16; i++) {
				m[i] = next[i];
			}
		}
		for (u32 i = 0; i < 8; i++) {
			out[i] = v[i] ^ v[i + 8];
			out[i + 8] = v[i + 8] ^ cv[i];
		}
	}
	static constexpr void compress(const u32 (&cv)[8], const u8 (&block)[kBlock], u64 counter,
	                               u32 len, u32 flags, u32 (&out)[16])
	{
		u32 w[16]{};
		words(block, w);
		compress_words(cv, w, counter, len, flags, out);
	}

	constexpr u32 start() const { return mode_ | (blocks_ == 0 ? kChunkStart : 0); }
	constexpr void clear_block()
	{
		for (u8& b : block_) {
			b = 0;
		}
		block_len_ = 0;
	}

	// The chunk is full and more bytes follow, so it is not the root: its value goes on the stack,
	// joined with every finished subtree of its size.
	constexpr void end_chunk()
	{
		u32 out[16]{};
		compress(cv_, block_, chunk_, kBlock, start() | kChunkEnd, out);
		chunk_++;
		for (u64 n = chunk_; (n & 1) == 0; n >>= 1) {
			u32 block[16]{};
			parent(stack_[--depth_], out, block);
			compress_words(key_, block, 0, kBlock, kParent | mode_, out);
		}
		copy(stack_[depth_++], out);
		copy(cv_, key_);
		blocks_ = 0;
		clear_block();
	}

	u32 mode_ = 0;
	u32 key_[8] = {kIv[0], kIv[1], kIv[2], kIv[3], kIv[4], kIv[5], kIv[6], kIv[7]};
	u32 cv_[8] = {kIv[0], kIv[1], kIv[2], kIv[3], kIv[4], kIv[5], kIv[6], kIv[7]};
	u8 block_[kBlock]{};
	u32 block_len_ = 0;
	u32 blocks_ = 0; // compressed in this chunk
	u64 chunk_ = 0;
	u32 stack_[54][8]{};
	u32 depth_ = 0;
};

} // namespace kaos::bootfs
