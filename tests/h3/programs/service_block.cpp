// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Clients of the block protocol (LLD-05.5 §8), over virtio_block: on the host its disk is
// tests/h3/virtio_model.hpp, in QEMU the one that tools/qemu-run makes. Sector n of both holds the
// bytes n, n + 1, ...
#include "service_devices.hpp"

#include <iterator>
#include <kaos/abi/ipc.h>
#include <kaos/deviceclient/device.hpp>
#include <kaos/deviceclient/disk.hpp>

namespace scenario {

using namespace kaos;
using devices::Disk;

namespace {

constexpr const char *kName = "disk/virtio_block/0/raw", *kFake = "disk/fake_block/0/raw";
constexpr uint32_t kPage = 4096;

// While its driver starts again, it is not there.
kaos_handle_t open(uint32_t access = KAOS_ACCESS_ALL, const char* name = kName)
{
	for (const uint64_t until = now() + 200 * kSecond;; pause_ms(20)) {
		devices::NodeRecord n;
		kaos_handle_t h = 0;
		uint32_t tag = manager().find(service::me(), name, n);
		tag = tag == KAOS_DEV_DONE ? manager().open(service::me(), n.id, access, h) : tag;
		if (tag == KAOS_DEV_DONE) {
			return h;
		}
		NEED(now() < until, tag);
	}
}
kaos_block_request request(uint16_t op, uint64_t first, uint32_t blocks, uint64_t offset = 0,
                           uint16_t flags = 0, uint64_t tag = 0)
{
	return {.tag = tag,
	        .op = op,
	        .flags = flags,
	        .blocks = blocks,
	        .first = first,
	        .offset = offset,
	        .reserved = {}};
}
// One request, to its end.
kaos_block_completion one(Disk& d, const kaos_block_request& r)
{
	NEED(d.submit(r), r.op);
	kaos_block_completion c{};
	while (!d.next(c)) {
		const uint32_t w = d.wait(now() + 100 * kSecond);
		NEED(w == KAOS_DEV_DONE, w);
	}
	NEED(c.tag == r.tag, c.tag);
	return c;
}
uint32_t status(Disk& d, const kaos_block_request& r)
{
	return one(d, r).status;
}
std::byte first_byte(uint64_t sector, uint32_t i)
{
	return static_cast<std::byte>(sector + i / 512 + i % 512);
}
// What a client writes: the block, whose it is and which time.
void fill(std::span<std::byte> to, uint64_t sector, uint32_t who, uint32_t round)
{
	auto* const w = reinterpret_cast<uint64_t*>(to.data());
	for (size_t i = 0; i < to.size() / 8; i++) {
		w[i] = (sector + i / 64) * 0x9E37'79B9'7F4A'7C15 ^ uint64_t { who } << 32 ^
		       uint64_t { round } << 40 ^ i;
	}
}
bool holds(std::span<const std::byte> at, uint64_t sector, uint32_t who, uint32_t round)
{
	const auto* const w = reinterpret_cast<const uint64_t*>(at.data());
	for (size_t i = 0; i < at.size() / 8; i++) {
		if (w[i] != ((sector + i / 64) * 0x9E37'79B9'7F4A'7C15 ^ uint64_t{who} << 32 ^
		             uint64_t{round} << 40 ^ i)) {
			return false;
		}
	}
	return true;
}

// ---- Calls and ranges ---------------------------------------------------------------------------

void block_calls()
{
	const Caller me = service::me();
	Disk all(open()), reader(open(KAOS_ACCESS_READ));
	kaos_block_info i{};
	NEED(all.info(me, i) == KAOS_DEV_DONE, 0);
	NEED(i.blocks >= 128 && i.blocks == i.device_blocks && i.block_size == 512 &&
	         (i.flags & KAOS_BLOCK_CACHE) != 0 && i.transfer_blocks >= 64 && i.start_number == 1,
	     i.blocks);
	kaos_handle_t h = 0;
	NEED(reader.range(me, 0, 1, KAOS_ACCESS_READ, h) == KAOS_DEV_NOT_ALLOWED, 0);
	NEED(all.range(me, 0, i.blocks + 1, KAOS_ACCESS_READ, h) == KAOS_DEV_BAD_REQUEST, 0);
	NEED(all.range(me, ~uint64_t{0}, 2, KAOS_ACCESS_READ, h) == KAOS_DEV_BAD_REQUEST, 0);
	NEED(all.range(me, 1, 0, KAOS_ACCESS_READ, h) == KAOS_DEV_BAD_REQUEST, 0);
	NEED(all.open(me, 3) == KAOS_DEV_BAD_REQUEST, 0);
	NEED(all.open(me, 4, 4096) == KAOS_DEV_BAD_REQUEST, 0);

	// A range of a range.
	NEED(all.range(me, 16, 100, KAOS_ACCESS_ALL, h) == KAOS_DEV_DONE, 0);
	Disk part(h);
	NEED(part.range(me, 93, 8, KAOS_ACCESS_READ, h) == KAOS_DEV_BAD_REQUEST, 0);
	NEED(part.range(me, 8, 32, uint32_t{KAOS_ACCESS_READ} | KAOS_ACCESS_WRITE, h) == KAOS_DEV_DONE,
	     0);
	Disk inner(h);
	NEED(inner.range(me, 0, 1, KAOS_ACCESS_READ, h) == KAOS_DEV_NOT_ALLOWED, 0); // no CONTROL
	NEED(inner.info(me, i) == KAOS_DEV_DONE && i.blocks == 32 && i.device_blocks >= 128, i.blocks);
	NEED(inner.open(me, 4, 65536) == KAOS_DEV_DONE, 0);
	NEED(status(inner, request(KAOS_BLOCK_READ, 0, 8)) == KAOS_DEV_DONE, 0);
	for (uint32_t k = 0; k < 8 * 512; k++) {
		NEED(inner.pool()[k] == first_byte(24, k), k);
	}
	NEED(status(inner, request(KAOS_BLOCK_READ, 31, 1)) == KAOS_DEV_DONE, 0);
	NEED(status(inner, request(KAOS_BLOCK_READ, 31, 2)) == KAOS_DEV_BAD_REQUEST, 0);
	NEED(status(inner, request(KAOS_BLOCK_WRITE, 32, 1)) == KAOS_DEV_BAD_REQUEST, 0);

	NEED(reader.open(me, 4, 65536) == KAOS_DEV_DONE, 0);
	NEED(status(reader, request(KAOS_BLOCK_WRITE, 0, 1)) == KAOS_DEV_NOT_ALLOWED, 0);
	NEED(status(reader, request(KAOS_BLOCK_FLUSH, 0, 0)) == KAOS_DEV_NOT_ALLOWED, 0);
	NEED(status(reader, request(KAOS_BLOCK_READ, 0, 1)) == KAOS_DEV_DONE, 0);

	// One session for a badge; and pools and badges come back, however often.
	NEED(all.open(me, 4, 65536) == KAOS_DEV_DONE, 0);
	words()[0] = KAOS_BLOCK_VERSION;
	for (uint32_t k = 0; k < 100; k++) {
		NEED(all.range(me, k % 16, 8, KAOS_ACCESS_READ, h) == KAOS_DEV_DONE, k);
		Disk d(h);
		uint32_t tag = d.open(me, 256, KAOS_BLOCK_POOL_MAX);
		for (uint32_t t = 0; tag == KAOS_DEV_NO_MEMORY && t < 100; t++) {
			pause_ms(10); // the kernel takes the old pools apart in the background
			tag = d.open(me, 256, KAOS_BLOCK_POOL_MAX);
		}
		NEED(tag == KAOS_DEV_DONE && d.pool().size() == KAOS_BLOCK_POOL_MAX, tag);
		NEED(status(d, request(KAOS_BLOCK_READ, 0, 8, KAOS_BLOCK_POOL_MAX - 4096)) == KAOS_DEV_DONE,
		     k);
		NEED(d.pool()[KAOS_BLOCK_POOL_MAX - 4096] == first_byte(k % 16, 0), k);
	}
}

// ---- Data ---------------------------------------------------------------------------------------

// A part of the disk by itself: writes, flushes, reads, with as many open as there may be.
void churn(Disk& d, uint64_t blocks, uint32_t who, uint32_t rounds)
{
	const Caller me = service::me();
	const uint32_t tag = d.open(me, 32, uint64_t{32} * 16384);
	NEED(tag == KAOS_DEV_DONE, tag);
	const auto pieces = static_cast<uint32_t>(blocks / 8);
	NEED(pieces >= 4 && d.pool().size() == size_t{32} * 16384, pieces);
	for (uint32_t round = 0; round < rounds; round++) {
		for (const uint16_t op : {uint16_t{KAOS_BLOCK_WRITE}, uint16_t{KAOS_BLOCK_READ}}) {
			uint32_t sent = 0, done = 0;
			bool busy[32]{};
			while (done < pieces) {
				for (uint32_t slot = 0; slot < 32 && sent < pieces; slot++) {
					if (busy[slot]) {
						continue;
					}
					const uint64_t first = uint64_t{sent} * 8, at = uint64_t{slot} * 16384;
					if (op == KAOS_BLOCK_WRITE) {
						fill(d.pool().subspan(at, kPage), first, who, round);
					}
					const auto flags = static_cast<uint16_t>(
					    (sent % 3 == 0 ? uint32_t{KAOS_BLOCK_SYNC} : 0U) |
					    (sent % 7 == 0 && op == KAOS_BLOCK_WRITE ? uint32_t{KAOS_BLOCK_WITH_FUA}
						                                         : 0U));
					if (!d.submit(request(op, first, 8, at, flags, uint64_t{sent} << 8 | slot))) {
						break;
					}
					busy[slot] = true;
					sent++;
				}
				const uint32_t w = d.wait(now() + 100 * kSecond);
				NEED(w == KAOS_DEV_DONE, w);
				for (kaos_block_completion c{}; d.next(c);) {
					const uint64_t slot = c.tag & 0xFF, piece = c.tag >> 8;
					NEED(slot < 32 && busy[slot] && c.status == KAOS_DEV_DONE, c.status);
					NEED(op == KAOS_BLOCK_WRITE ||
					         holds(d.pool().subspan(slot * 16384, kPage), piece * 8, who, round),
					     piece);
					busy[slot] = false;
					done++;
				}
				NEED(!d.broken(), done);
			}
			NEED(status(d, request(KAOS_BLOCK_FLUSH, 0, 0)) == KAOS_DEV_DONE, round);
		}
	}
}

constexpr uint32_t kWorkers = 4;
kaos_handle_t g_part[kWorkers];
uint64_t g_blocks = 0;
uint32_t g_done = 0;

// Four sessions at once, each with a quarter of the disk; then LLD-05.4's calls see what they
// wrote.
void block_io()
{
	const Caller me = service::me();
	Disk all(open());
	kaos_block_info i{};
	NEED(all.info(me, i) == KAOS_DEV_DONE, 0);
	g_blocks = i.blocks / kWorkers / 8 * 8;
	for (uint32_t w = 0; w < kWorkers; w++) {
		// Out of another range, which is closed before this one is used.
		kaos_handle_t h = 0;
		NEED(all.range(me, w * g_blocks, i.blocks - w * g_blocks, KAOS_ACCESS_ALL, h) ==
		         KAOS_DEV_DONE,
		     w);
		Disk outer(h);
		NEED(outer.range(me, 0, g_blocks, uint32_t{KAOS_ACCESS_READ} | KAOS_ACCESS_WRITE,
		                 g_part[w]) == KAOS_DEV_DONE,
		     w);
	}
	for (uint32_t w = 0; w < kWorkers; w++) {
		NEED(service::spawn(
		         [](uint64_t n) {
			         {
				         Disk d(g_part[n]);
				         churn(d, g_blocks, static_cast<uint32_t>(n), 4);
			         }
			         __atomic_fetch_add(&g_done, 1, __ATOMIC_RELEASE);
			         for (;;) {
				         pause_ms(1'000'000);
			         }
		         },
		         w, 90, "churn"),
		     w);
	}
	for (const uint64_t until = now() + 300 * kSecond;
	     __atomic_load_n(&g_done, __ATOMIC_ACQUIRE) != kWorkers; pause_ms(5)) {
		NEED(now() < until, g_done);
	}

	devices::Device plain(open());
	static std::byte bytes[65536];
	const auto again = [&](uint32_t what, auto&& f) {
		uint32_t n = 0;
		for (;;) {
			const uint32_t tag = f(n);
			if (tag != KAOS_DEV_WOULD_BLOCK) {
				NEED(tag == KAOS_DEV_DONE, tag);
				return n;
			}
			const uint32_t w = plain.wait(me, what, now() + 100 * kSecond);
			NEED(w == KAOS_DEV_DONE, w);
		}
	};
	using devices::Device;
	const uint64_t size = i.blocks * 512;
	uint64_t at = 0;
	for (;;) {
		const uint32_t n =
		    again(Device::kReadable, [&](uint32_t& c) { return plain.read(me, at, bytes, c); });
		if (n == 0) {
			break; // the end
		}
		for (uint32_t k = 0; k < n; k += kPage) {
			const uint64_t block = (at + k) / 512, who = block / g_blocks;
			NEED(who >= kWorkers ||
			         holds({bytes + k, kPage}, block % g_blocks, static_cast<uint32_t>(who), 3),
			     block);
		}
		at += n;
	}
	NEED(at == size, at);
	fill({bytes, 8192}, 40, 9, 9);
	NEED(again(Device::kWritable,
	           [&](uint32_t& c) {
		           return plain.write(me, uint64_t{40} * 512, std::span(bytes).first(8192), c);
	           }) == 8192,
	     0);
	(void)again(Device::kWritable,
	            [&](uint32_t& c) { return plain.control(me, KAOS_BLOCK_OP_FLUSH, {}, {}, c); });
	NEED(all.open(me) == KAOS_DEV_DONE, 0);
	NEED(status(all, request(KAOS_BLOCK_READ, 40, 16)) == KAOS_DEV_DONE, 0);
	NEED(holds(all.pool().first(8192), 40, 9, 9), 0);
	if ((i.flags & KAOS_BLOCK_ZEROES) != 0) {
		NEED(status(all, request(KAOS_BLOCK_WRITE_ZEROES, 40, 8)) == KAOS_DEV_DONE, 0);
		NEED(status(all, request(KAOS_BLOCK_READ, 40, 16)) == KAOS_DEV_DONE, 0);
		for (uint32_t k = 0; k < kPage; k++) {
			NEED(all.pool()[k] == std::byte{0}, k);
		}
	}
	// The largest there is, with a pool whose pages lie anywhere.
	const uint32_t most = i.transfer_blocks < i.blocks ? i.transfer_blocks : uint32_t(i.blocks);
	fill(all.pool().first(size_t{most} * 512), 0, 5, 5);
	NEED(status(all, request(KAOS_BLOCK_WRITE, 0, most)) == KAOS_DEV_DONE, most);
	__builtin_memset(all.pool().data(), 0, size_t{most} * 512);
	NEED(status(all, request(KAOS_BLOCK_READ, 0, most)) == KAOS_DEV_DONE, most);
	NEED(holds(all.pool().first(size_t{most} * 512), 0, 5, 5), most);
}

// ---- A driver that ends -------------------------------------------------------------------------

// Every start of the driver ends one system call later than the last. The client has a copy of
// what is open, and gives it to the next one (§4.7).
// The power goes in the middle of command k of start k, for k from 1 to kCuts. Each block says
// which write it is from. After it, a block has the last write that a flush or FUA had to save, or
// a later one: whole, of this block, and none that was never given to it.
void block_power()
{
	const Caller me = service::me();
	constexpr uint32_t kCuts = 60, kBlocks = 96, kOpen = 8;
	struct Stamp {
		uint64_t block, write, again[62];
	};
	static_assert(sizeof(Stamp) == 512);
	static struct {
		uint64_t safe, told, newest; // writes: the file has it; its end was told; it was given
		bool busy;
	} b[kBlocks];
	struct Ask {
		uint32_t op, first, blocks;
		uint64_t write;
		bool fua, open;
	};
	static uint64_t covered[kOpen][kBlocks]; // by a FLUSH: the writes that had been told
	uint64_t writes = 0, chance = 12345, last = 0;
	uint32_t ends = 0;
	const auto pick = [&chance](uint32_t n) {
		chance = chance * 6'364'136'223'846'793'005 + 1;
		return static_cast<uint32_t>((chance >> 33) % n);
	};
	while (last <= kCuts) {
		Disk d(open(KAOS_ACCESS_ALL, kFake));
		kaos_block_info i{};
		if (d.info(me, i) != KAOS_DEV_DONE || d.open(me, kOpen, 65536) != KAOS_DEV_DONE) {
			continue;
		}
		NEED(i.blocks >= kBlocks && (i.flags & KAOS_BLOCK_FUA) == 0, i.flags);
		last = i.start_number;
		for (uint32_t n = 0; n < kBlocks; n++) {
			NEED(status(d, request(KAOS_BLOCK_READ, n, 1)) == KAOS_DEV_DONE, n);
			Stamp s{};
			__builtin_memcpy(&s, d.pool().data(), sizeof s);
			for (const uint64_t w : s.again) {
				NEED(w == s.write, n);
			}
			NEED(s.write == 0 || s.block == n, n);
			NEED(s.write >= b[n].safe && s.write <= b[n].newest, last * 1000 + n);
			b[n] = {s.write, s.write, s.write, false};
		}
		Ask a[kOpen]{};
		for (uint32_t done = 0; last <= kCuts || done < 300;) {
			for (uint32_t k = 0; k < kOpen; k++) {
				if (a[k].open) {
					continue;
				}
				Ask& r = a[k];
				r = {.op = KAOS_BLOCK_FLUSH,
				     .first = 0,
				     .blocks = 0,
				     .write = 0,
				     .fua = false,
				     .open = true};
				if (pick(5) == 0) {
					for (uint32_t n = 0; n < kBlocks; n++) {
						covered[k][n] = b[n].told;
					}
				} else {
					const uint32_t blocks = 1 + pick(8), first = pick(kBlocks - blocks);
					bool free = true; // of two writes at once to a block, either may be the last
					for (uint32_t n = first; n < first + blocks; n++) {
						free = free && !b[n].busy;
					}
					if (!free) {
						r.open = false;
						continue;
					}
					r.op = KAOS_BLOCK_WRITE;
					r.first = first;
					r.blocks = blocks;
					r.write = ++writes;
					r.fua = pick(4) == 0;
					for (uint32_t n = first; n < first + blocks; n++) {
						Stamp s{};
						s.block = n;
						s.write = r.write;
						for (uint64_t& w : s.again) {
							w = r.write;
						}
						__builtin_memcpy(d.pool().data() + size_t{k} * kPage +
						                     size_t{n - first} * 512,
						                 &s, sizeof s);
						b[n].busy = true;
						b[n].newest = r.write;
					}
				}
				NEED(d.submit(request(static_cast<uint16_t>(r.op), r.first, r.blocks,
				                      r.blocks != 0 ? uint64_t{k} * kPage : 0,
				                      r.fua ? uint16_t{KAOS_BLOCK_WITH_FUA} : uint16_t{0}, k)),
				     k);
			}
			const uint32_t w = d.wait(now() + 100 * kSecond);
			if (w == KAOS_DEV_NOT_READY) {
				NEED(!d.broken(), last);
				ends++;
				pause_ms(31'000); // three ends in a minute are a failure
				break;
			}
			NEED(w == KAOS_DEV_DONE, last * 1000 + done);
			for (kaos_block_completion c{}; d.next(c); done++) {
				NEED(c.tag < kOpen && a[c.tag].open && c.status == KAOS_DEV_DONE, c.status);
				Ask& r = a[c.tag];
				r.open = false;
				for (uint32_t n = 0; r.op == KAOS_BLOCK_FLUSH && n < kBlocks; n++) {
					b[n].safe = covered[c.tag][n] > b[n].safe ? covered[c.tag][n] : b[n].safe;
				}
				for (uint32_t n = r.first; n < r.first + r.blocks; n++) {
					b[n].busy = false;
					b[n].told = r.write;
					b[n].safe = r.fua ? r.write : b[n].safe;
				}
			}
		}
	}
	NEED(ends >= kCuts / 2, ends);
}

void block_death()
{
	const Caller me = service::me();
	// Each start has places of its own, so that no later write hides one that was lost.
	constexpr uint32_t kOpen = 8, kPlaces = kOpen * 2 * (KAOS_DIES + 2);
	static uint32_t round[kPlaces];
	uint32_t starts = 0, last = 0;
	uint64_t writes = 0;
	struct {
		uint32_t place, round;
		bool is;
	} open_now[kOpen]{};
	while (last <= KAOS_DIES) {
		Disk d(open());
		kaos_block_info i{};
		if (d.info(me, i) != KAOS_DEV_DONE || d.open(me, kOpen, 65536) != KAOS_DEV_DONE) {
			continue;
		}
		NEED(i.blocks >= uint64_t{kPlaces} * 8 && (i.flags & KAOS_BLOCK_CACHE_KEPT) != 0, i.flags);
		starts++;
		last = i.start_number;
		NEED(last < KAOS_DIES + 2, last);
#ifdef KAOS_TEST_FLAW_NOT_AGAIN
		for (auto& o : open_now) {
			o.is = false;
		}
#endif
		const auto give = [&](uint32_t slot) {
			const auto& o = open_now[slot];
			fill(d.pool().subspan(size_t{slot} * kPage, kPage), uint64_t{o.place} * 8, 1, o.round);
			(void)d.submit(request(KAOS_BLOCK_WRITE, uint64_t{o.place} * 8, 8,
			                       uint64_t{slot} * kPage, 0, slot));
		};
		for (uint32_t s = 0; s < kOpen; s++) {
			if (open_now[s].is) {
				give(s);
			}
		}
		for (uint32_t n = 0; last <= KAOS_DIES || n < 100; n++) {
			for (uint32_t s = 0; s < kOpen; s++) {
				if (!open_now[s].is) { // two places for each slot: no two writes for one at once
					const uint32_t place =
					    last * kOpen * 2 + s * 2 + static_cast<uint32_t>(writes++ % 2);
					open_now[s] = {place, ++round[place], true};
					give(s);
				}
			}
			const uint32_t w = d.wait(now() + 100 * kSecond);
			if (w == KAOS_DEV_NOT_READY) {
				NEED(!d.broken(), starts);
				break;
			}
			NEED(w == KAOS_DEV_DONE,
			     uint64_t{last} * 1000000 + uint64_t{n} * 100 + d.open_requests());
			for (kaos_block_completion c{}; d.next(c);) {
				NEED(c.tag < kOpen && c.status == KAOS_DEV_DONE, c.status);
				open_now[c.tag].is = false;
			}
		}
	}
	// All that was completed is there, and what is open either way.
	Disk d(open());
	NEED(d.open(me, kOpen, 65536) == KAOS_DEV_DONE, 0);
	for (uint32_t p = 0; p < kPlaces; p++) {
		bool open_here = false;
		for (const auto& o : open_now) {
			open_here = open_here || (o.is && o.place == p);
		}
		NEED(status(d, request(KAOS_BLOCK_READ, uint64_t{p} * 8, 8)) == KAOS_DEV_DONE, p);
		const auto at = d.pool().first(kPage);
		NEED(round[p] == 0 || holds(at, uint64_t{p} * 8, 1, round[p]) ||
		         (open_here && (round[p] == 1 || holds(at, uint64_t{p} * 8, 1, round[p] - 1))),
		     p);
	}
	NEED(starts >= KAOS_DIES / 2, starts);
}

// ---- A disk that does not answer (§4.6) ---------------------------------------------------------

// Once: nothing is seen of it.
void block_slow()
{
	Disk d(open());
	NEED(d.open(service::me()) == KAOS_DEV_DONE, 0);
	const uint64_t from = now();
	NEED(status(d, request(KAOS_BLOCK_READ, 7, 1)) == KAOS_DEV_DONE, 0);
	NEED(d.pool()[0] == first_byte(7, 0), 0);
	NEED(now() - from >= 10 * kSecond && now() - from < 13 * kSecond, now() - from);
}
// Twice in a minute: IO_ERROR.
void block_slower()
{
	Disk d(open());
	NEED(d.open(service::me()) == KAOS_DEV_DONE, 0);
	NEED(status(d, request(KAOS_BLOCK_READ, 7, 1)) == KAOS_DEV_IO_ERROR, 0);
	NEED(status(d, request(KAOS_BLOCK_READ, 7, 1)) == KAOS_DEV_DONE, 0);
}
// Three times: another driver.
void block_slowest()
{
	Disk d(open());
	NEED(d.open(service::me()) == KAOS_DEV_DONE, 0);
	NEED(status(d, request(KAOS_BLOCK_READ, 7, 1)) == KAOS_DEV_IO_ERROR, 0);
	NEED(d.submit(request(KAOS_BLOCK_READ, 7, 1)), 0);
	const uint32_t w = d.wait(now() + 100 * kSecond);
	NEED(w == KAOS_DEV_NOT_READY, w);
	Disk next(open());
	kaos_block_info i{};
	NEED(next.info(service::me(), i) == KAOS_DEV_DONE && i.start_number == 2, i.start_number);
	NEED(next.open(service::me()) == KAOS_DEV_DONE, 0);
	NEED(status(next, request(KAOS_BLOCK_READ, 7, 1)) == KAOS_DEV_DONE, 0);
}
// Sector 100 of this disk is bad.
void block_bad()
{
	Disk d(open());
	NEED(d.open(service::me()) == KAOS_DEV_DONE, 0);
	NEED(status(d, request(KAOS_BLOCK_READ, 100, 1)) == KAOS_BLOCK_MEDIUM, 0);
	NEED(status(d, request(KAOS_BLOCK_WRITE, 96, 8)) == KAOS_BLOCK_MEDIUM, 0);
	NEED(status(d, request(KAOS_BLOCK_READ, 101, 1)) == KAOS_DEV_DONE, 0);
}

// ---- A client that does not hold to the protocol ------------------------------------------------

// The rings by hand.
struct Rough {
	using In = ring::Consumer<ring::UserWorld>;
	using Out = ring::Producer<ring::UserWorld>;
	static constexpr uint64_t kDepth = 64;
	service::Mapped mine, theirs, pool;
	kaos_handle_t signal = 0, bell = 0, ringer = 0;
	std::optional<Out> out;
	std::optional<In> in;

	uint32_t open(kaos_handle_t to, uint64_t format = KAOS_BLOCK_REQUESTS, bool sealed = true)
	{
		const uint64_t requests = kaos_block_requests_bytes(kDepth),
		               completions = kaos_block_completions_bytes(kDepth);
		signal = kcall(KAOS_SYS_SIGNAL_CREATE).r1;
		const kaos_sysret b = kcall(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_CREATE, signal, 1);
		bell = b.r1;
		NEED(mine.make(requests + kPage) &&
		         Out::format(mine.at, requests, sizeof(kaos_block_request), kDepth, format) &&
		         In::format(mine.at + requests, kPage) && (!sealed || mine.seal()),
		     0);
		words()[0] = KAOS_BLOCK_VERSION;
		words()[1] = kDepth;
		words()[2] = 65536;
		words()[3] = service::copy_for(mine.memory, false);
		words()[4] = b.r2;
		const kaos_sysret r = call(to, KAOS_BLOCK_SESSION, 5, 2);
		NEED(r.status == KAOS_OK, r.status);
		if (r.r1 != KAOS_DEV_DONE) {
			return static_cast<uint32_t>(r.r1);
		}
		kaos_handle_t view = words()[3], data = words()[5];
		ringer = words()[4];
		NEED(theirs.take(view, completions + kPage, KAOS_PROT_READ) &&
		         pool.take(data, 65536, uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE),
		     0);
		service::close(view);
		service::close(data);
		out = Out::attach(mine.at, requests, theirs.at + completions, kPage,
		                  sizeof(kaos_block_request), KAOS_BLOCK_REQUESTS);
		in = In::attach(mine.at + requests, kPage, theirs.at, completions,
		                sizeof(kaos_block_completion), KAOS_BLOCK_COMPLETIONS);
		NEED(out && in, 0);
		return KAOS_DEV_DONE;
	}
	void ring() const { (void)kcall(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_RING, ringer); }
	~Rough()
	{
		mine.drop();
		theirs.drop();
		pool.drop();
		service::close(bell);
		service::close(ringer);
		service::close(signal);
	}
};

void block_hostile()
{
	const Caller me = service::me();
	Disk all(open());
	kaos_handle_t h = open();
	{
		Rough r;
		NEED(r.open(h, 0x1234) == KAOS_DEV_BAD_REQUEST, 0);
	}
	{
		Rough r;
		NEED(r.open(h, KAOS_BLOCK_REQUESTS, false) == KAOS_DEV_BAD_REQUEST, 0);
	}
	// Cursors that run away end the session, and only that. The badge may open another.
	for (uint32_t i = 0; i < 40; i++) {
		Rough r, twice;
		uint32_t tag = KAOS_DEV_EXISTS;
		for (uint32_t k = 0; k < 1000 && tag == KAOS_DEV_EXISTS; k++, pause_ms(1)) {
			tag = r.open(h); // until the driver has seen what became of the last one
			if (tag == KAOS_DEV_EXISTS) {
				r.mine.drop();
				service::close(r.bell);
				service::close(r.signal);
			}
		}
		NEED(tag == KAOS_DEV_DONE, i);
		NEED(twice.open(h) == KAOS_DEV_EXISTS, i);
		const uint64_t requests = kaos_block_requests_bytes(Rough::kDepth);
		const uint64_t bad = i % 4 == 0   ? 65
		                     : i % 4 == 1 ? (i % 8 == 1 ? ~uint64_t{0} : 5)
		                     : i % 4 == 2 ? uint64_t{1} << 63
		                                  : 1 + Rough::kDepth;
		__atomic_store_n(
		    reinterpret_cast<uint64_t*>(r.mine.at + (i % 8 < 4 ? uint64_t{KAOS_RING_OFF_TAIL}
			                                                   : requests + KAOS_RING_OFF_HEAD)),
		    bad, __ATOMIC_RELEASE);
		r.ring();
	}
	service::close(h);

	// Any slots at all, in a range that is all it may touch: each gets one answer, and nothing
	// outside is written.
	kaos_handle_t small = 0;
	NEED(all.range(me, 64, 32, KAOS_ACCESS_ALL, small) == KAOS_DEV_DONE, 0);
	Rough r;
	NEED(r.open(small) == KAOS_DEV_DONE, 0);
	uint64_t x = 0x9E37'79B9'7F4A'7C15, sent = 0, came = 0, good = 0;
	const auto next = [&x](uint64_t below) {
		x ^= x << 13;
		x ^= x >> 7;
		x ^= x << 17;
		return x % below;
	};
	constexpr uint64_t kEdges[] = {0,
	                               1,
	                               7,
	                               8,
	                               31,
	                               32,
	                               33,
	                               4096,
	                               4095,
	                               61440,
	                               65536,
	                               ~uint64_t{0},
	                               ~uint64_t{0} - 7,
	                               uint64_t{1} << 63,
	                               24,
	                               28672};
	for (const uint64_t until = now() + 300 * kSecond; came < 20'000;) {
		uint64_t room = ring::there(r.out).space(), n = 0;
		for (; n < room && sent < 20'000; n++) {
			const auto edge = [&] {
				return next(8) == 0 ? next(~uint64_t{0}) : kEdges[next(std::size(kEdges))];
			};
			kaos_block_request q =
			    request(static_cast<uint16_t>(next(7)), edge(), static_cast<uint32_t>(edge()),
				        edge(), static_cast<uint16_t>(next(6)), sent++);
			if (next(2) == 0) { // nearly right
				q.first = next(33);
				q.blocks = static_cast<uint32_t>(next(9));
				q.offset = next(17) * 4096;
				q.flags = static_cast<uint16_t>(next(2) * 2);
			}
			q.reserved[0] = next(50) == 0 ? 1 : 0;
			ring::there(r.out).put(n, &q);
		}
		if (n != 0) {
			(void)ring::there(r.out).publish(n);
			r.ring();
		}
		const uint64_t ready = ring::there(r.in).ready();
		for (uint64_t i = 0; i < ready; i++) {
			kaos_block_completion c{};
			ring::there(r.in).get(i, &c);
			came++;
			good += c.status == KAOS_DEV_DONE ? 1 : 0;
			NEED(c.status <= KAOS_DEV_GONE, c.status);
		}
		if (ready != 0 && ring::there(r.in).release(ready)) {
			r.ring();
		}
		NEED(!ring::there(r.in).broken() && !ring::there(r.out).broken(), came);
		NEED(now() < until, came);
		if (ready == 0) {
			pause_ms(1);
		}
	}
	NEED(good > 1000, good);
	service::close(small);
	kaos_block_info i{};
	NEED(all.info(me, i) == KAOS_DEV_DONE && i.start_number == 1, i.start_number);
	NEED(all.open(me) == KAOS_DEV_DONE, 0);
	NEED(status(all, request(KAOS_BLOCK_READ, 0, 128)) == KAOS_DEV_DONE, 0);
	for (uint32_t k = 0; k < 65536; k++) {
		NEED((k / 512 >= 64 && k / 512 < 96) || all.pool()[k] == first_byte(0, k), k);
	}
}

// Its driver answers a request that nobody made.
void block_liar()
{
	Disk d(open());
	NEED(d.open(service::me()) == KAOS_DEV_DONE, 0);
	NEED(d.submit(request(KAOS_BLOCK_READ, 0, 1)), 0);
	kaos_block_completion c{};
	uint32_t w = KAOS_DEV_DONE;
	while (w == KAOS_DEV_DONE) {
		NEED(!d.next(c), c.tag);
		w = d.wait(now() + 100 * kSecond);
	}
	NEED(w == KAOS_DEV_NOT_READY && d.broken(), w);
}

} // namespace

const Scenario kBlockScenarios[] = {
    {"block-calls", block_calls},     {"block-io", block_io},     {"block-power", block_power},
    {"block-death", block_death},     {"block-slow", block_slow}, {"block-slower", block_slower},
    {"block-slowest", block_slowest}, {"block-bad", block_bad},   {"block-hostile", block_hostile},
    {"block-liar", block_liar},       {nullptr, nullptr}};

} // namespace scenario
