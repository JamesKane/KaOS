// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What a block driver decides (LLD-05.5 §8), without a system: block.checks, block.pool,
// block.fair, and block.durable with block.shared-flush over a disk that forgets all that it may.
#include <deque>
#include <format>
#include <kaos/devices/device.h>
#include <kaos/driver/block_core.hpp>
#include <kaos/ktest/ktest.hpp>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <vector>

using namespace kaos::driver;

namespace {

constexpr uint64_t kUnit = KAOS_BLOCK_POOL_UNIT, kPool = 65536;
constexpr BlockInfo kDisk{.blocks = 1 << 20,
                          .block_size = 512,
                          .physical_size = 4096,
                          .atomic_blocks = 1,
                          .transfer_blocks = 2048,
                          .flags = KAOS_BLOCK_CACHE,
                          .discard_blocks = 8};

kaos_block_request ask(uint16_t op, uint64_t first, uint32_t blocks, uint64_t offset = 0,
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

struct Bench {
	std::unique_ptr<BlockCore> core = std::make_unique<BlockCore>();
	explicit Bench(const BlockInfo& info = kDisk) { core->device(info); }
	uint32_t submit(uint32_t session, const kaos_block_request& r) const
	{
		uint32_t status = 0;
		return core->submit(session, r, status) ? 1000 : status;
	}
};
constexpr uint32_t kTaken = 1000;
// It outlives the case, as a message has to.
template <class... A> const char* text(std::format_string<A...> f, A&&... a)
{
	static std::deque<std::string> all;
	return all.emplace_back(std::format(f, std::forward<A>(a)...)).c_str();
}

} // namespace

KTEST_CASE(block, checks)
{
	Bench b;
	b.core->open(0, {.first = 100, .count = 1000, .access = KAOS_ACCESS_READ | KAOS_ACCESS_WRITE},
	             256, kPool);
	const auto is = [&](const kaos_block_request& r, uint32_t want) {
		CHECK(b.submit(0, r) == want);
	};
	const uint32_t bad = KAOS_DEV_BAD_REQUEST;
	is(ask(KAOS_BLOCK_WRITE, 999, 1), kTaken);
	is(ask(KAOS_BLOCK_WRITE, 1000, 1), bad);
	is(ask(KAOS_BLOCK_WRITE, 999, 2), bad);
	is(ask(KAOS_BLOCK_WRITE, ~uint64_t{0}, 1), bad); // first + blocks is 0
	is(ask(KAOS_BLOCK_WRITE, ~uint64_t{0} - 6, 8), bad);
	is(ask(KAOS_BLOCK_WRITE, 0, 0), bad);
	is(ask(KAOS_BLOCK_WRITE, 0, 128), kTaken); // all of the pool
	is(ask(KAOS_BLOCK_WRITE, 0, 129), bad);
	is(ask(KAOS_BLOCK_WRITE, 0, 8, 15 * kUnit), kTaken);
	is(ask(KAOS_BLOCK_WRITE, 0, 9, 15 * kUnit), bad);
	is(ask(KAOS_BLOCK_WRITE, 0, 1, 16 * kUnit), bad);
	is(ask(KAOS_BLOCK_WRITE, 0, 1, 512), bad);
	is(ask(KAOS_BLOCK_WRITE, 0, 1, ~uint64_t{0} - kUnit + 1), bad);
	is(ask(0, 0, 1), bad);
	is(ask(6, 0, 1), bad);
	is(ask(KAOS_BLOCK_WRITE, 0, 1, 0, 4), bad);
	is(ask(KAOS_BLOCK_READ, 0, 1, 0, KAOS_BLOCK_WITH_FUA), bad);
	is(ask(KAOS_BLOCK_FLUSH, 1, 0), bad);
	is(ask(KAOS_BLOCK_DISCARD, 0, 1), KAOS_DEV_UNSUPPORTED);
	is(ask(KAOS_BLOCK_WRITE_ZEROES, 0, 1), KAOS_DEV_UNSUPPORTED);
	kaos_block_request r = ask(KAOS_BLOCK_WRITE, 0, 1);
	r.reserved[1] = 1;
	is(r, bad);

	// Counted from the start of the device.
	BlockWork w;
	CHECK(b.core->next(w) && w.first == 1099 && w.blocks == 1);

	b.core->open(1, {.first = 0, .count = 8, .access = KAOS_ACCESS_READ}, 4, kPool);
	CHECK(b.submit(1, ask(KAOS_BLOCK_WRITE, 0, 1)) == uint32_t{KAOS_DEV_NOT_ALLOWED});
	CHECK(b.submit(1, ask(KAOS_BLOCK_FLUSH, 0, 0)) == uint32_t{KAOS_DEV_NOT_ALLOWED});
	CHECK(b.submit(1, ask(KAOS_BLOCK_READ, 0, 8)) == kTaken);

	Bench plain({.blocks = 100, .transfer_blocks = 8}); // no cache: nothing to wait for
	plain.core->open(0, {.first = 0, .count = 100, .access = KAOS_ACCESS_ALL}, 4, kPool);
	CHECK(plain.submit(0, ask(KAOS_BLOCK_FLUSH, 0, 0)) == uint32_t{KAOS_DEV_DONE});
	CHECK(plain.submit(0, ask(KAOS_BLOCK_READ, 0, 9)) == bad);
}

KTEST_CASE(block, pool)
{
	Bench b;
	b.core->open(0, {.first = 0, .count = 1000, .access = KAOS_ACCESS_ALL}, 16, kPool);
	const auto over = [](uint32_t, const kaos_block_completion&) {};
	const uint32_t busy = KAOS_DEV_BUSY;
	CHECK(b.submit(0, ask(KAOS_BLOCK_WRITE, 0, 16, kUnit)) == kTaken);
	CHECK(b.submit(0, ask(KAOS_BLOCK_WRITE, 50, 16, 2 * kUnit)) == kTaken); // both read unit 2
	CHECK(b.submit(0, ask(KAOS_BLOCK_READ, 0, 17, 0)) == busy);             // units 0 to 2
	CHECK(b.submit(0, ask(KAOS_BLOCK_READ, 0, 8, 0)) == kTaken);
	CHECK(b.submit(0, ask(KAOS_BLOCK_READ, 0, 1, 0)) == busy);
	CHECK(b.submit(0, ask(KAOS_BLOCK_WRITE, 0, 1, 0)) == busy);
	BlockWork w[3];
	CHECK(b.core->next(w[0]) && b.core->next(w[1]) && b.core->next(w[2]));
	b.core->finish(w[0].token, KAOS_DEV_DONE, 0, over);
	CHECK(b.submit(0, ask(KAOS_BLOCK_READ, 0, 1, 2 * kUnit)) == busy); // the second still has it
	CHECK(b.submit(0, ask(KAOS_BLOCK_READ, 0, 1, kUnit)) == kTaken);
	b.core->finish(w[1].token, KAOS_DEV_DONE, 0, over);
	CHECK(b.submit(0, ask(KAOS_BLOCK_READ, 0, 1, 2 * kUnit)) == kTaken);

	// It ends while the device has a request: the pool is not free before that is over.
	b.core->close(0);
	CHECK(!b.core->idle(0));
	bool told = false;
	b.core->finish(w[2].token, KAOS_DEV_IO_ERROR, 0,
	               [&](uint32_t, const kaos_block_completion&) { told = true; });
	CHECK(!told && b.core->idle(0) && !b.core->next(w[0]));
}

// What passes before a single read's turn, while others have all that they may in the queue.
KTEST_CASE(block, fair)
{
	Bench b;
	for (uint32_t s = 0; s < 3; s++) {
		b.core->open(s, {.first = 0, .count = 1 << 20, .access = KAOS_ACCESS_ALL}, 256, 1 << 20);
	}
	const auto fill = [&](uint32_t session, uint16_t flags) {
		while (b.core->open_jobs(session) < 256) {
			CHECK(b.submit(session, ask(KAOS_BLOCK_WRITE, 0, 2048, 0, flags)) == kTaken);
		}
	};
	uint64_t worst = 0, sync = 0, rest = 0;
	for (uint32_t round = 0; round < 200; round++) {
		fill(0, KAOS_BLOCK_SYNC);
		fill(2, 0);
		if (b.core->open_jobs(1) == 0) { // else the last one still waits
			CHECK(b.submit(1, ask(KAOS_BLOCK_READ, 0, 8, 0, KAOS_BLOCK_SYNC)) == kTaken);
		}
		uint64_t before = 0;
		for (BlockWork w; b.core->next(w);) {
			b.core->finish(w.token, KAOS_DEV_DONE, 0,
			               [](uint32_t, const kaos_block_completion&) {});
			if (w.session == 1) {
				break;
			}
			before += uint64_t{w.blocks} * 512;
			(w.session == 0 ? sync : rest) += uint64_t{w.blocks} * 512;
			if (before > 64 << 20) {
				break;
			}
		}
		worst = before > worst ? before : worst;
	}
	CHECK_MSG(worst <= 2 << 20, text("{} bytes before a read", worst));

	for (uint32_t i = 0; i < 2000; i++) { // the two classes alone
		fill(0, KAOS_BLOCK_SYNC);
		fill(2, 0);
		BlockWork w;
		CHECK(b.core->next(w));
		b.core->finish(w.token, KAOS_DEV_DONE, 0, [](uint32_t, const kaos_block_completion&) {});
		(w.session == 0 ? sync : rest) += uint64_t{w.blocks} * 512;
	}
	CHECK_MSG(rest * 6 < sync && rest * 8 > sync, text("{} to {}", sync, rest));
}

// A disk that keeps in its cache what it may, saves at a flush only what it had when the flush
// began, and drops what a failed flush was for. Each write has a block of its own, so a block is
// durable or it is not. After an answer, the client believes it: that is checked at once, which is
// a power cut at each step.
KTEST_CASE(block, durable)
{
	constexpr uint32_t kSessions = 3;
	uint32_t flushes = 0, failed = 0, told_later = 0;
	for (uint32_t seed = 0; seed < 400; seed++) {
		std::mt19937 rng(seed);
		const auto one_in = [&](uint32_t n) { return rng() % n == 0; };
		BlockInfo info = kDisk;
		info.flags |= seed % 4 == 0 ? uint32_t{KAOS_BLOCK_FUA} : 0U;
		Bench b(info);
		std::set<uint64_t> cache, durable, saving;
		std::vector<BlockWork> device;
		struct Client {
			std::set<uint64_t> done;                     // completed, and in no good flush so far
			std::map<uint64_t, std::set<uint64_t>> asks; // a flush's tag, and what it is for
			std::map<uint64_t, uint64_t> fua;            // tag, block
			std::map<uint64_t, uint64_t> writes;
		} clients[kSessions];
		uint64_t block = 0, tag = 0;
		for (uint32_t s = 0; s < kSessions; s++) {
			b.core->open(s, {.first = 0, .count = 1 << 20, .access = KAOS_ACCESS_ALL}, 16, 1 << 16);
		}
		const auto end = [&](uint32_t s, const kaos_block_completion& c) {
			Client& me = clients[s];
			const bool good = c.status == KAOS_DEV_DONE;
			if (const auto w = me.writes.find(c.tag); w != me.writes.end()) {
				if (good) {
					me.done.insert(w->second);
				}
				me.writes.erase(w);
			} else if (const auto f = me.fua.find(c.tag); f != me.fua.end()) {
				CHECK_MSG(!good || durable.contains(f->second),
				          text("seed {}: FUA, not durable", seed));
				me.fua.erase(f);
			} else {
				const auto a = me.asks.find(c.tag);
				CHECK(a != me.asks.end());
				flushes++;
				for (const uint64_t x : a->second) {
					// Not in `done`: a flush that failed has told of it.
					CHECK_MSG(!good || durable.contains(x) || !me.done.contains(x),
					          text("seed {}: FLUSH, not durable", seed));
				}
				if (good) {
					for (const uint64_t x : a->second) {
						me.done.erase(x);
					}
				} else {
					failed++;
					me.done.clear();
				}
				me.asks.erase(a);
			}
		};
		for (uint32_t step = 0; step < 600; step++) {
			const uint32_t s = rng() % kSessions;
			if (one_in(2) && b.core->open_jobs(s) < 16) {
				Client& me = clients[s];
				uint32_t status = 0;
				tag++;
				const auto sync = uint16_t(one_in(2) ? uint32_t{KAOS_BLOCK_SYNC} : 0U);
				if (one_in(4)) {
					me.asks[tag] = me.done;
					CHECK(b.core->submit(s, ask(KAOS_BLOCK_FLUSH, 0, 0, 0, sync, tag), status));
				} else {
					const bool fua = one_in(4);
					(fua ? me.fua : me.writes)[tag] = block;
					const auto flags = uint16_t(sync | (fua ? uint32_t{KAOS_BLOCK_WITH_FUA} : 0U));
					CHECK(b.core->submit(s, ask(KAOS_BLOCK_WRITE, block++, 1, 0, flags, tag),
					                     status));
				}
			}
			if (BlockWork w; device.size() < 6 && one_in(2) && b.core->next(w)) {
				if (w.token == BlockCore::kFlushToken) {
					saving = std::move(cache);
					cache.clear();
				}
				device.push_back(w);
			}
			if (!device.empty() && one_in(2)) {
				const size_t at = rng() % device.size();
				const BlockWork w = device[at];
				device.erase(device.begin() + long(at));
				const bool good = !one_in(w.token == BlockCore::kFlushToken ? 4 : 10);
				if (w.token == BlockCore::kFlushToken) {
					if (good) {
						durable.insert(saving.begin(), saving.end());
					} else {
						told_later++;
					}
					saving.clear();
				} else if (good) {
					(w.fua ? durable : cache).insert(w.first);
				}
				b.core->finish(w.token, good ? KAOS_DEV_DONE : KAOS_DEV_IO_ERROR, w.first, end);
			}
		}
	}
	CHECK_MSG(flushes > 5000 && failed > 500 && told_later > 500,
	          text("{} {} {}", flushes, failed, told_later));
}
