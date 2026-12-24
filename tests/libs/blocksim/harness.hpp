// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// An engine with what it needs around it, for the tests: a clock that the test sets, a page
// store in memory, and the loop that runs an operation until it no longer misses.
#pragma once

#include "blocksim.hpp"

#include <kaos/kfs/engine.hpp>
#include <kaos/kfs/mempages.hpp>
#include <map>
#include <string>
#include <vector>

namespace kaos::test {

struct TestClock final : kfs::Clock {
	kfs::i64 time = 1'800'000'000'000'000'000;
	kfs::i64 now() override { return time; }
};

struct TestEvents final : kfs::Events {
	std::map<u64, u64> closed_ops; // transaction: operations that it has
	std::vector<std::string> lines;
	u64 last_durable = 0;
	std::function<void(u64, u64)> on_closed;
	void closed(u64 txn, u64 ops) override
	{
		closed_ops[txn] = ops;
		if (on_closed) {
			on_closed(txn, ops);
		}
	}
	void durable(u64 txn) override { last_durable = txn; }
	void log(const std::string& text) override { lines.push_back(text); }
};

// Runs `step` until it is done or has failed. The device must make progress while it misses.
template <class Device, class F> kfs::Step drive(kfs::Engine& engine, Device& device, F&& step)
{
	(void)device;
	for (unsigned turns = 0; turns < 1'000'000; turns++) {
		const kfs::Step s = step();
		if (!s.miss()) {
			return s;
		}
		if (!engine.waiting()) {
			return kfs::Step::fail(kfs::Error::Busy); // it waits for nothing: it would never end
		}
		engine.pump();
	}
	return kfs::Step::fail(kfs::Error::Busy);
}

struct Fs {
	TestClock clock;
	TestEvents events;
	kfs::MemPages pages;
	kfs::BlockDevice& device;
	kfs::Engine engine;

	explicit Fs(kfs::BlockDevice& d) : device(d), engine(d, pages, clock, events) {}

	template <class F> kfs::Step run(F&& step) { return drive(engine, device, step); }
	kfs::Step format(const kfs::FormatOptions& o = {})
	{
		return run([&] { return engine.format(o); });
	}
	kfs::Step mount(bool read_only = false)
	{
		return run([&] { return engine.mount({.read_only = read_only}); });
	}
	kfs::Step unmount()
	{
		return run([&] { return engine.unmount(); });
	}
	kfs::Step commit()
	{
		engine.request_commit();
		return run([&] { return engine.commit_step(); });
	}
	// Everything that waits in the background: burying, building indexes.
	kfs::Step settle()
	{
		for (bool more = true; more;) {
			const kfs::Step s = run([&] { return engine.background_step(more); });
			if (!s.done()) {
				return s;
			}
		}
		return {};
	}
	kfs::Step create(u64 dir, std::string_view name, u32 mode, u64& ino, std::string_view text = {})
	{
		return run([&] { return engine.create(dir, name, mode, text, ino); });
	}
	kfs::Step write(u64 ino, u64 offset, std::string_view data)
	{
		return run([&] {
			return engine.write(ino, offset,
			                    {reinterpret_cast<const u8*>(data.data()), data.size()});
		});
	}
	kfs::Step read_all(u64 ino, std::string& out)
	{
		kfs::Inode inode{};
		kfs::Step s = run([&] { return engine.stat(ino, inode); });
		if (!s.done()) {
			return s;
		}
		out.assign(inode.size, '\0');
		std::size_t got = 0;
		s = run([&] {
			return engine.read(ino, 0, {reinterpret_cast<u8*>(out.data()), out.size()}, got);
		});
		out.resize(got);
		return s;
	}
};

} // namespace kaos::test
