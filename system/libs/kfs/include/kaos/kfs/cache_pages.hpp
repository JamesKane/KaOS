// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The engine's page store over the server library's page cache (LLD-06.8 §5): what the KFS
// server gives its engine.
#pragma once

#include <kaos/fsserver/pages.hpp>
#include <kaos/kfs/engine.hpp>

namespace kaos::kfs {

class CachePages final : public PageStore
{
  public:
	explicit CachePages(fsserver::PageCache& cache) : cache_(cache) {}
	// The transaction that a copy is made for: the engine's open one.
	void use(const Engine& engine) { engine_ = &engine; }

	bool has(u64 ino, u64 block) override { return cache_.has(ino, block); }
	void read(u64 ino, u64 block, std::span<u8> to) override { cache_.read(ino, block, to); }
	void fill(u64 ino, u64 block, Bytes from) override { cache_.fill(ino, block, from); }
	bool write(u64 ino, u64 block, std::size_t at, Bytes from) override
	{
		return cache_.write(ino, block, at, from);
	}
	void dirty_nodes(std::vector<u64>& inos) override { cache_.dirty_nodes(inos); }
	void dirty_runs(u64 ino, std::vector<PageRun>& runs) override
	{
		std::vector<fsserver::PageRun> found;
		cache_.dirty_runs(ino, found);
		for (const fsserver::PageRun& r : found) {
			runs.push_back({.first = r.first, .blocks = r.pages});
		}
	}
	void copy(u64 ino, u64 block, std::span<u8> to) override
	{
		cache_.copy(ino, block, to, engine_ != nullptr ? engine_->open_txn() : 0);
	}
	void durable(u64 txn) override { cache_.durable(txn); }
	void drop_from(u64 ino, u64 block) override { cache_.drop_from(ino, block); }
	void resized(u64 ino, u64 old_bytes, u64 new_bytes) override
	{
		cache_.resized(ino, old_bytes, new_bytes);
	}
	bool mapped(u64 ino) override { return cache_.mapped(ino); }
	u64 exposed() override { return cache_.exposed(); }

  private:
	fsserver::PageCache& cache_;
	const Engine* engine_ = nullptr;
};

} // namespace kaos::kfs
