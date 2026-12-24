// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A page store in plain memory (LLD-06.8 §5): what the tools and the tests give the engine. It
// never lets a page go but when the engine says so.
#pragma once

#include <array>
#include <cstring>
#include <kaos/kfs/engine.hpp>

namespace kaos::kfs {

class MemPages final : public PageStore
{
  public:
	bool has(u64 ino, u64 block) override { return pages_.contains({ino, block}); }
	void read(u64 ino, u64 block, std::span<u8> to) override
	{
		std::memcpy(to.data(), pages_.at({ino, block}).bytes.data(), 4096);
	}
	void fill(u64 ino, u64 block, Bytes from) override
	{
		Page& p = pages_[{ino, block}];
		std::memcpy(p.bytes.data(), from.data(), 4096);
	}
	bool write(u64 ino, u64 block, std::size_t at, Bytes from) override
	{
		Page& p = pages_[{ino, block}];
		std::memcpy(p.bytes.data() + at, from.data(), from.size());
		const bool was = p.dirty;
		p.dirty = true;
		return !was;
	}
	void dirty_nodes(std::vector<u64>& inos) override
	{
		for (const auto& [key, p] : pages_) {
			if (p.dirty && (inos.empty() || inos.back() != key.first)) {
				inos.push_back(key.first);
			}
		}
	}
	void dirty_runs(u64 ino, std::vector<PageRun>& runs) override
	{
		for (auto it = pages_.lower_bound({ino, 0}); it != pages_.end() && it->first.first == ino;
		     ++it) {
			if (!it->second.dirty) {
				continue;
			}
			if (!runs.empty() && runs.back().first + runs.back().blocks == it->first.second) {
				runs.back().blocks++;
			} else {
				runs.push_back({.first = it->first.second, .blocks = 1});
			}
		}
	}
	void copy(u64 ino, u64 block, std::span<u8> to) override
	{
		Page& p = pages_.at({ino, block});
		std::memcpy(to.data(), p.bytes.data(), 4096);
		p.dirty = false;
	}
	void durable(u64 /*txn*/) override {}
	void drop_from(u64 ino, u64 block) override
	{
		auto it = pages_.lower_bound({ino, block});
		while (it != pages_.end() && it->first.first == ino) {
			it = pages_.erase(it);
		}
	}
	// Tests: clean pages go, so that the next read comes from the disk.
	void forget()
	{
		std::erase_if(pages_, [](const auto& e) { return !e.second.dirty; });
	}

  private:
	struct Page {
		std::array<u8, 4096> bytes{};
		bool dirty = false;
	};
	std::map<std::pair<u64, u64>, Page> pages_;
};

} // namespace kaos::kfs
