// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A team's random numbers (LLD-03.1 §4.4): the ChaCha20 stream of RFC 8439 under one key, a block
// at a time. After 1 MiB, and after every request, the key is replaced by the stream itself, so
// what was handed out cannot be computed from the state left behind.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace kaos {

class ChaCha20
{
  public:
	static constexpr uint32_t kKey = 32, kBlock = 64;

	constexpr void seed(const uint8_t (&key)[kKey])
	{
		for (uint32_t i = 0; i < 8; i++) {
			key_[i] = 0;
			for (uint32_t k = 0; k < 4; k++) {
				key_[i] |= uint32_t{key[4 * i + k]} << (8 * k);
			}
		}
		counter_ = 0;
	}

	constexpr void fill(uint8_t* out, size_t size)
	{
		uint32_t block[16]{};
		while (size != 0) {
			next(block);
			for (uint32_t i = 0; i < kBlock && size != 0; i++, size--) {
				*out++ = static_cast<uint8_t>(block[i / 4] >> (8 * (i % 4)));
			}
			if (counter_ >= kRekeyBlocks) {
				rekey();
			}
		}
		rekey();
	}

	constexpr uint64_t word()
	{
		uint8_t b[8]{};
		fill(b, sizeof b);
		uint64_t v = 0;
		for (uint32_t i = 0; i < 8; i++) {
			v |= uint64_t{b[i]} << (8 * i);
		}
		return v;
	}

	// RFC 8439 §2.3: one block for a key, a counter and a nonce.
	static constexpr void block(const uint32_t (&key)[8], uint32_t counter,
	                            const uint32_t (&nonce)[3], uint32_t (&out)[16])
	{
		const uint32_t in[16] = {0x61707865, 0x3320646e, 0x79622d32, 0x6b206574, key[0], key[1],
		                         key[2],     key[3],     key[4],     key[5],     key[6], key[7],
		                         counter,    nonce[0],   nonce[1],   nonce[2]};
		for (uint32_t i = 0; i < 16; i++) {
			out[i] = in[i];
		}
		for (uint32_t r = 0; r < 10; r++) {
			quarter(out, 0, 4, 8, 12);
			quarter(out, 1, 5, 9, 13);
			quarter(out, 2, 6, 10, 14);
			quarter(out, 3, 7, 11, 15);
			quarter(out, 0, 5, 10, 15);
			quarter(out, 1, 6, 11, 12);
			quarter(out, 2, 7, 8, 13);
			quarter(out, 3, 4, 9, 14);
		}
		for (uint32_t i = 0; i < 16; i++) {
			out[i] += in[i];
		}
	}

  private:
	static constexpr uint32_t kRekeyBlocks = (1 << 20) / kBlock;

	static constexpr void turn(uint32_t (&v)[16], uint32_t a, uint32_t b, uint32_t d, uint32_t by)
	{
		v[a] += v[b];
		const uint32_t x = v[d] ^ v[a];
		v[d] = x << by | x >> (32 - by);
	}
	static constexpr void quarter(uint32_t (&v)[16], uint32_t a, uint32_t b, uint32_t c, uint32_t d)
	{
		turn(v, a, b, d, 16);
		turn(v, c, d, b, 12);
		turn(v, a, b, d, 8);
		turn(v, c, d, b, 7);
	}
	constexpr void next(uint32_t (&out)[16])
	{
		constexpr uint32_t kNonce[3] = {};
		block(key_, counter_++, kNonce, out);
	}
	constexpr void rekey()
	{
		uint32_t b[16]{};
		next(b);
		for (uint32_t i = 0; i < 8; i++) {
			key_[i] = b[i];
		}
		counter_ = 0;
	}

	uint32_t key_[8]{};
	uint32_t counter_ = 0;
};

} // namespace kaos
