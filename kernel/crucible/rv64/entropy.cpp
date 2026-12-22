// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Entropy at boot: see entropy.hpp.
#include "entropy.hpp"

#include "facts/facts.hpp"
#include "facts/report.hpp"
#include "kmem.hpp"
#include "time.hpp"

#include <kaos/bootfs/blake3.hpp>

extern "C" kaos::crucible::u64 guarded_seed(kaos::crucible::u32* word);

namespace kaos::crucible {
namespace {

using bootfs::Blake3;

constexpr u32 kZkrSamples = 32; // of 16 bits, at half a bit each at least: 32 bytes credited
constexpr u32 kZkrCredit = 32;
constexpr u32 kZkrTries = 100'000;
constexpr u32 kJitterSamples = 128;

constinit Entropy g_entropy{};
constinit u8 g_key[Blake3::kOut]{};

void wipe(void* p, u64 n)
{
	auto* b = static_cast<volatile u8*>(p);
	for (u64 i = 0; i < n; i++) {
		b[i] = 0;
	}
}

template <class T> void absorb(Blake3& h, const T& v)
{
	h.update({reinterpret_cast<const u8*>(&v), sizeof(v)});
}

// Is the CSR there; `got` counts the samples that passed.
bool zkr_samples(Blake3& h, u32& got)
{
	enum : u32 { Bist = 0, Wait = 1, Es16 = 2, Dead = 3 };
	got = 0;
	for (u32 i = 0; i < kZkrTries && got < kZkrSamples; i++) {
		u32 word = 0;
		if (guarded_seed(&word) != 0) {
			return false;
		}
		if (word >> 30 == Dead) {
			break;
		}
		if (word >> 30 == Es16) {
			absorb(h, u16(word));
			got++;
		}
	}
	return true;
}

// How many turns of a loop fit in one tick, again and again.
void jitter(Blake3& h)
{
	u64 last = time_now();
	for (u32 i = 0; i < kJitterSamples; i++) {
		u32 turns = 0;
		u64 now = 0;
		while ((now = time_now()) == last) {
			turns++;
		}
		absorb(h, now);
		absorb(h, turns);
		last = now;
	}
}

void derive(const char (&label)[8], u8 (&out)[Blake3::kOut])
{
	Blake3 h;
	h.update(g_key);
	absorb(h, label);
	h.finish(out);
	wipe(&h, sizeof(h));
}

} // namespace

const Entropy& entropy()
{
	return g_entropy;
}

void entropy_gather(boot::BootFacts& f, boot::Report& report)
{
	Blake3 h;
	h.update({f.rng_seed, f.rng_seed_len});
	Entropy e{f.rng_seed_len, f.rng_seed_len != 0 ? u32{KAOS_ENTROPY_RNG_SEED} : 0};
	wipe(f.rng_seed, sizeof(f.rng_seed));

	boot::ExtSet& ext = f.harts[f.boot_index].ext;
	u32 samples = 0;
	const bool zkr = zkr_samples(h, samples);
	if (zkr != ext.has(boot::Ext::zkr)) {
		report.add(boot::ReportKind::ExtProbed, boot::Severity::Info, u32(boot::Ext::zkr),
		           zkr ? 1 : 0, 0, zkr ? "zkr not listed but usable" : "zkr listed but not usable");
		zkr ? ext.add(boot::Ext::zkr) : ext.remove(boot::Ext::zkr);
	}
	if (samples == kZkrSamples) {
		e.credited += kZkrCredit;
		e.sources |= KAOS_ENTROPY_ZKR;
	}
	jitter(h);
	e.sources |= KAOS_ENTROPY_JITTER;
	h.finish(g_key);
	wipe(&h, sizeof(h));

	report.add(boot::ReportKind::Entropy,
	           e.credited >= kCreditedSeed ? boot::Severity::Info : boot::Severity::Degraded, 0,
	           e.credited, e.sources, "%u credited bytes%s%s", e.credited,
	           (e.sources & KAOS_ENTROPY_ZKR) != 0 ? " zkr" : "",
	           (e.sources & KAOS_ENTROPY_RNG_SEED) != 0 ? " rng-seed" : "");
	g_entropy = e;
}

uptr entropy_canary()
{
	u8 out[Blake3::kOut]{};
	derive("canary ", out);
	uptr v = 0;
	__builtin_memcpy(&v, out, sizeof(v));
	return v & ~uptr{0xFF}; // no string copy writes it whole
}

u64 entropy_wait_secret()
{
	u8 out[Blake3::kOut]{};
	derive("waits  ", out);
	u64 v = 0;
	__builtin_memcpy(&v, out, sizeof(v));
	wipe(out, sizeof(out));
	return v;
}

void entropy_hand_over(kaos_entropy_page& page)
{
	page.magic = KAOS_ENTROPY_MAGIC;
	page.length = 2 * Blake3::kOut;
	page.credited = g_entropy.credited >= kCreditedSeed ? 1 : 0;
	page.sources = g_entropy.sources;
	u8 out[Blake3::kOut]{};
	derive("init  1", out);
	__builtin_memcpy(page.seed, out, sizeof(out));
	derive("init  2", out);
	__builtin_memcpy(page.seed + sizeof(out), out, sizeof(out));
	wipe(out, sizeof(out));
	wipe(g_key, sizeof(g_key));
}

} // namespace kaos::crucible
