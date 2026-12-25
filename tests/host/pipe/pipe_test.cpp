// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// lib/pipe (LLD-10.4 §4.1) in its own size: against a list of writes, and with many threads at
// once, some of which stop in the middle of a write for good.
#include "kaos/pipe/end.hpp"
#include "kaos/sync/native_world.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <deque>
#include <exception>
#include <kaos/ktest/ktest.hpp>
#include <memory>
#include <random>
#include <thread>
#include <vector>

using namespace kaos::pipe;

namespace {

struct Stopped : std::exception {};
thread_local int t_steps = -1; // until this thread stops for good; -1: never

// Bytes go word by word, since a reader may lose the race for them.
struct World : kaos::sync::NativeWorld {
	using Base = kaos::sync::NativeWorld;
	static void step()
	{
		if (t_steps <= 0) {
			return;
		}
		t_steps--;
		if (t_steps == 0) {
			throw Stopped{};
		}
	}
	static u64 load(const void* p, Order o) { return step(), Base::load(p, o); }
	static void store(void* p, u64 v, Order o) { step(), Base::store(p, v, o); }
	static u64 fetch_or(void* p, u64 v, Order o) { return step(), Base::fetch_or(p, v, o); }
	static u64 fetch_and(void* p, u64 v, Order o) { return step(), Base::fetch_and(p, v, o); }
	static bool cas(void* p, u64 e, u64 v, Order o) { return step(), Base::cas(p, e, v, o); }
	static void copy(void* to, const void* from, std::size_t n)
	{
		for (std::size_t i = 0; i < n; i += 8) {
			step();
			// The program's own side may lie anywhere.
			u64 v;
			const auto* const f = static_cast<const std::byte*>(from) + i;
			auto* const t = static_cast<std::byte*>(to) + i;
			if (reinterpret_cast<std::uintptr_t>(f) % 8 == 0) {
				v = Base::load(f, Order::relaxed);
			} else {
				std::memcpy(&v, f, 8);
			}
			if (reinterpret_cast<std::uintptr_t>(t) % 8 == 0) {
				Base::store(t, v, Order::relaxed);
			} else {
				std::memcpy(t, &v, 8);
			}
		}
	}
};
using Pipe = Queue<World>;

struct alignas(4096) Memory {
	std::array<std::byte, Layout<Standard>::kSize> bytes{};
};

} // namespace

KTEST_CASE(pipe, against_a_list)
{
	std::mt19937 rng(unsigned(kt_.seed + 1));
	const auto memory = std::make_unique<Memory>();
	REQUIRE(!Pipe::attach(memory->bytes));
	REQUIRE(Pipe::format(memory->bytes));
	auto q = Pipe::attach(memory->bytes);
	REQUIRE(q);
	std::deque<std::vector<std::byte>> want; // an empty one is a mark
	std::size_t first_done = 0;
	const auto size = [&] {
		const std::array<std::size_t, 4> to{4, 40, 700, 5000};
		return std::size_t{rng() % to[rng() % 4]};
	};
	for (int step = 0; step < 100'000; step++) {
		const u64 chunks = q->free_chunks();
		u64 used = 0;
		for (const auto& w : want) {
			used += w.size() <= kInlineMax ? 0 : (w.size() + 255) / 256;
		}
		REQUIRE(chunks + used == Standard::kChunks);
		REQUIRE(q->readable() == !want.empty());
		if (rng() % 16 < 8 + (step / 5000 % 2 == 0 ? 2U : 0U)) {
			std::vector<std::byte> bytes(size());
			std::ranges::generate(bytes, [&] { return std::byte(rng()); });
			const bool whole = rng() % 2 == 0;
			const std::size_t n = std::min<std::size_t>(bytes.size(), Standard::kWhole);
			const bool room = want.size() < Standard::kEntries;
			const u64 need = n <= kInlineMax ? 0 : (n + 255) / 256;
			const bool writable = q->writable(n);
			const Moved m = q->write(bytes, whole);
			REQUIRE(!m.gave_back);
			if (n == 0) {
				REQUIRE(m.outcome == Outcome::Done && m.bytes == 0);
				if (room && rng() % 4 == 0) {
					REQUIRE(q->write_mark() == Outcome::Done);
					want.emplace_back();
				}
				continue;
			}
			REQUIRE(writable == (room && need <= chunks));
			if (!room || (need > chunks && (whole || chunks == 0))) {
				REQUIRE(m.outcome == Outcome::Blocked && m.bytes == 0);
				continue;
			}
			REQUIRE(m.outcome == Outcome::Done);
			REQUIRE(m.bytes == std::min<std::size_t>(n, need == 0 ? n : chunks * 256));
			bytes.resize(m.bytes);
			want.push_back(std::move(bytes));
		} else {
			std::vector<std::byte> to(size() + 1);
			const bool one = rng() % 2 == 0;
			const Moved m = q->read(to, one);
			std::vector<std::byte> expect;
			Outcome outcome = want.empty() ? Outcome::Blocked : Outcome::Done;
			while (!want.empty() && expect.size() < to.size()) {
				const auto& w = want.front();
				if (w.empty()) {
					if (expect.empty()) {
						outcome = Outcome::Mark;
						want.pop_front();
					}
					break;
				}
				const std::size_t n = std::min(w.size() - first_done, to.size() - expect.size());
				expect.insert(expect.end(), w.begin() + std::ptrdiff_t(first_done),
				              w.begin() + std::ptrdiff_t(first_done + n));
				first_done += n;
				if (first_done == w.size()) {
					first_done = 0;
					want.pop_front();
				}
				if (one) {
					break;
				}
			}
			REQUIRE(m.outcome == outcome);
			REQUIRE(m.bytes == expect.size());
			to.resize(m.bytes);
			REQUIRE(to == expect);
		}
	}
}

// Writers of whole lines, each of which says whose it is, which one, and how long. One of each
// ends at a random step of its write, and that line is there whole or not at all.
KTEST_CASE(pipe, threads)
{
	constexpr unsigned kWriters = 6, kReaders = 4, kLines = 20'000, kLost = 1;
	const auto memory = std::make_unique<Memory>();
	REQUIRE(Pipe::format(memory->bytes));
	std::atomic<unsigned> writing{kWriters};
	std::atomic<bool> bad{false};
	std::vector<std::vector<std::atomic<std::uint8_t>>> got(kWriters);
	std::vector<std::vector<std::uint8_t>> sure(kWriters, std::vector<std::uint8_t>(kLines));
	for (auto& g : got) {
		g = std::vector<std::atomic<std::uint8_t>>(kLines);
	}
	struct Head {
		std::uint32_t writer, line, size, check;
	};
	std::vector<std::thread> all;
	all.reserve(kWriters + kReaders);
	for (unsigned w = 0; w < kWriters; w++) {
		all.emplace_back([&, w] {
			std::mt19937 rng(unsigned(kt_.seed) + w);
			auto q = Pipe::attach(memory->bytes);
			unsigned lost = 0;
			std::vector<std::byte> bytes;
			for (unsigned i = 0; i < kLines; i++) {
				const Head h{w, i, unsigned(sizeof(Head) + rng() % (rng() % 8 == 0 ? 4080 : 300)),
				             (w * 77 + i) & 0xFF};
				bytes.assign(h.size, std::byte(h.check));
				std::memcpy(bytes.data(), &h, sizeof h);
				if (lost < kLost && rng() % 1000 == 0) {
					lost++;
					t_steps = 1 + int(rng() % 60);
				}
				try {
					Moved m;
					while ((m = q->write(bytes, true)).outcome == Outcome::Blocked) {
						t_steps = -1;
						std::this_thread::yield();
					}
					sure[w][i] = 1;
					bad = bad || m.outcome != Outcome::Done || m.bytes != h.size;
				} catch (const Stopped&) {
					t_steps = -1; // as if killed: what it held stays held
				}
				t_steps = -1;
			}
			writing--;
		});
	}
	for (unsigned r = 0; r < kReaders; r++) {
		all.emplace_back([&] {
			auto q = Pipe::attach(memory->bytes);
			std::vector<std::byte> to(4096);
			while (!bad) {
				const bool last = writing == 0;
				const Moved m = q->read(to, true);
				if (m.outcome == Outcome::Blocked) {
					if (last) {
						return;
					}
					std::this_thread::yield();
					continue;
				}
				Head h{};
				std::memcpy(&h, to.data(), sizeof h);
				if (m.outcome != Outcome::Done || h.writer >= kWriters || h.line >= kLines ||
				    h.size != m.bytes || h.check != ((h.writer * 77 + h.line) & 0xFF) ||
				    !std::all_of(to.begin() + sizeof h, to.begin() + std::ptrdiff_t(m.bytes),
				                 [&](std::byte b) { return b == std::byte(h.check); }) ||
				    got[h.writer][h.line].fetch_add(1) != 0) {
					bad = true;
				}
			}
		});
	}
	for (auto& t : all) {
		t.join();
	}
	REQUIRE(!bad);
	unsigned missing = 0;
	for (unsigned w = 0; w < kWriters; w++) {
		for (unsigned i = 0; i < kLines; i++) {
			missing += sure[w][i] == 1 && got[w][i] == 0 ? 1 : 0;
		}
	}
	REQUIRE(missing == 0);
}
