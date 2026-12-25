// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A KFS volume as the file protocol's library sees it (LLD-06.2 §5.2) over the engine
// (LLD-06.4) and the page cache (LLD-06.8). An operation that misses waits here for the disk and
// goes on, so each is done when it returns: one request at a time has the volume. It has no
// system calls of its own: the disk, the kernel's side of the cache and the waiting are given
// to it, and a test gives it others.
#pragma once

#include <functional>
#include <kaos/fsserver/pages.hpp>
#include <kaos/fsserver/volume.hpp>
#include <kaos/kfs/cache_pages.hpp>
#include <kaos/kfs/engine.hpp>
#include <map>
#include <string>
#include <unordered_map>

namespace kaos::kfs {

inline constexpr i64 kCommitEvery = 5'000'000'000; // LLD-06.4 §2
inline constexpr i64 kCommitLive = 2'000'000'000;  // with live queries: LLD-06.5 §4.7
inline constexpr u64 kStoreCall = ~u64{0} - 1;     // whose misses a mapping's stores are
inline constexpr u64 kDirtyMax = 16384;            // pages: 64 MiB
inline constexpr i64 kScrubEvery = i64{30} * 24 * 3600 * 1'000'000'000;
inline constexpr i64 kScrubShare = 8;               // one part in so many of the time
inline constexpr i64 kScrubPause = 1'000'000;       // at least, between two steps
inline constexpr i64 kScrubStepMax = 1'000'000'000; // what a step counts for at most

class Served final : public fsserver::Volume, public Events
{
  public:
	struct Host {
		BlockDevice* device = nullptr;
		fsserver::PageKernel* kernel = nullptr;
		Clock* clock = nullptr;
		// Until a completion of the disk may be there. False: the disk is gone.
		std::function<bool()> wait;
		std::function<void(const std::string&)> log;
		std::function<void(const std::string&)> note{}; // of what is as it should be; else `log`
	};
	Served(const Host& host, const fsserver::CacheOptions& cache);

	// The superblock that is valid, without mounting. False: this is no KFS volume.
	bool probe(Superblock& out);
	bool mount(bool read_only);
	// STOP: everything committed and the volume marked clean. After it nothing works.
	bool unmount();
	// Between requests: a commit when one is due or `now` is asked for, and what waits in the
	// background, a step at a time. True: there is more to do at once.
	// `idle`: no client has asked for anything, so a step of the scrub may be in order.
	bool tend(bool now = false, bool idle = true);
	// When tend() or turn() has something to do next, on the host's clock. `nobody`: nobody
	// waits for an answer. Not "nobody has just asked": a client that asks often would keep the
	// scrub from its turns.
	i64 next_tend(bool nobody = true) const
	{
		const i64 commit = last_commit_ + commit_every();
		return nobody && commit_ == Commit::None && scrub_began_ == 0 &&
		               engine_.scrub_stat().running && (automatic_ || asked_) &&
		               next_scrub_ < commit
		           ? next_scrub_
				   : commit;
	}
	// A page fault of a mapping (§4.7). Refused: a bus error. Later: only between begin() and
	// end(), as for a call that misses.
	enum class Fault : u8 { Done, Refused, Later };
	Fault fault(u64 value, u64 page);

	// A server in which nothing waits for the disk (LLD-06.4 §7). Each turn of its loop:
	// arrived(), and if that is true everybody who missed asks again; then turn(), which goes on
	// with the commit, the background and the scrub as far as they come, and says whether there
	// is more to do at once.
	bool begin(uint64_t call) override;
	void end(uint64_t call, bool answered) override;
	bool arrived();
	bool turn(bool idle);
	// §4.6.
	void memory_share(uint64_t pages) override;
	void pressure(bool critical);
	bool failed() const { return dead_ || cache_.broken(); }
	Engine& engine() { return engine_; }
	fsserver::PageCache& cache() { return cache_; }

	fsserver::Ino root() const override { return kRootIno; }
	uint32_t capabilities() const override;
	fsserver::Step info(kaos_fs_info& out) override;
	fsserver::Step stat(fsserver::Ino node, kaos_node_info& out) override;
	fsserver::Step lookup(fsserver::Ino directory, std::string_view name,
	                      fsserver::Ino& out) override;
	fsserver::Step parent(fsserver::Ino directory, fsserver::Ino& out) override;
	fsserver::Step index_create(std::string_view name, uint32_t type) override;
	fsserver::Step index_remove(std::string_view name) override;
	void behind(bool on) override { behind_ = on; }
	void live(bool on) override { live_ = on; }
	fsserver::Step index_list(uint64_t cookie, fsserver::IndexEntry& out) override;
	bool index_info(std::string_view name, uint32_t& type, bool& ready) override;
	fsserver::Step index_next(std::string_view name, std::span<const uint8_t> after,
	                          std::string& key, const Wanted& wanted) override;
	fsserver::Step scrub(bool start) override;
	fsserver::Step automatic(bool on) override;
	fsserver::Step scrub_state(uint64_t from, std::span<kaos_fs_bad> bad, size_t& count,
	                           kaos_fs_tend& out) override;
	fsserver::Step node_next(fsserver::Ino after, fsserver::Ino& out) override;
	fsserver::Step names_of(fsserver::Ino node, uint64_t cookie[2], fsserver::Ino& directory,
	                        std::string& name, bool& more) override;
	fsserver::Step name_of(fsserver::Ino node, fsserver::Ino& directory,
	                       std::string& name) override;
	fsserver::Step read_dir(fsserver::Ino directory, uint64_t cookie,
	                        fsserver::DirEntry& out) override;
	fsserver::Step read_link(fsserver::Ino node, std::string& text) override;
	fsserver::Step read(fsserver::Ino node, uint64_t offset, std::span<uint8_t> to,
	                    uint32_t& count) override;
	fsserver::Step create(fsserver::Ino directory, std::string_view name, uint32_t mode,
	                      std::string_view text, fsserver::Ino& out) override;
	fsserver::Step link(fsserver::Ino directory, std::string_view name,
	                    fsserver::Ino node) override;
	fsserver::Step remove(fsserver::Ino directory, std::string_view name) override;
	fsserver::Step rename(fsserver::Ino from, std::string_view name, fsserver::Ino to,
	                      std::string_view new_name) override;
	fsserver::Step write(fsserver::Ino node, uint64_t offset, std::span<const uint8_t> from,
	                     uint32_t& count) override;
	fsserver::Step set_stat(fsserver::Ino node, const fsserver::Change& change) override;
	fsserver::Step preallocate(fsserver::Ino node, uint64_t offset, uint64_t length) override;
	fsserver::Step sync(fsserver::Ino node, bool data_only) override;
	fsserver::Step attr_info(fsserver::Ino node, std::string_view name, uint32_t& type,
	                         uint64_t& size) override;
	fsserver::Step attr_read(fsserver::Ino node, std::string_view name, uint64_t offset,
	                         std::span<uint8_t> to, uint32_t& type, uint64_t& size,
	                         uint32_t& count) override;
	fsserver::Step attr_write(fsserver::Ino node, std::string_view name, uint32_t type,
	                          uint64_t offset, std::span<const uint8_t> from, bool truncate,
	                          uint32_t& count) override;
	fsserver::Step attr_remove(fsserver::Ino node, std::string_view name) override;
	fsserver::Step attr_rename(fsserver::Ino node, std::string_view from,
	                           std::string_view to) override;
	fsserver::Step attr_list(fsserver::Ino node, uint64_t cookie,
	                         fsserver::AttrEntry& out) override;
	fsserver::Step map(fsserver::Ino node, uint64_t offset, bool write, uint64_t& first,
	                   uint64_t& bytes, uint64_t& memory) override;
	void hold(fsserver::Ino node) override { engine_.hold(node); }
	void release(fsserver::Ino node) override { engine_.release(node); }
	uint64_t open_txn() const override { return engine_.open_txn(); }
	uint64_t durable_txn() const override { return engine_.durable_txn(); }
	uint64_t mounted_txn() const override { return engine_.mounted_txn(); }

	void log(const std::string& text) override;
	void note(const std::string& text) override;

  private:
	template <class F> fsserver::Step drive(F&& step);
	fsserver::Step room_to_expose(u64 pages);
	// LLD-06.4 §4.8: after an answer that there is no room.
	enum class Room : u8 { None, Again, Later };
	Room await_room();
	bool bury();
	bool commit();
	void commit_wanted() { wanted_ = true; }
	void commit_turn();
	fsserver::Step store(u64 ino);
	bool commit_due() const;
	i64 commit_every() const { return live_ ? kCommitLive : kCommitEvery; }

	Host host_;
	fsserver::PageCache cache_;
	CachePages pages_;
	Engine engine_;
	bool dead_ = false, more_ = false, behind_ = false, live_ = false;
	void scrub_piece(bool wait);
	i64 scrub_began_ = 0; // the step that waits for the disk; 0: none
	i64 last_commit_ = 0, next_scrub_ = 0;
	bool automatic_ = true, asked_ = false; // the scrub that is under way was asked for
	// The commit that is under way: what it does now, and the files that mappings stored into.
	enum class Commit : u8 { None, Stored, Engine } commit_ = Commit::None;
	std::vector<u64> stored_;
	u64 begun_ = 0, finished_ = 0, failed_ = 0; // numbers of commits
	bool wanted_ = false, news_ = false;
	bool starved_ = false, making_room_ = false;
	// The calls that wait: how often each has missed, and the commit that a SYNC waits for.
	struct Waits {
		u32 misses = 0;
		u64 commit = 0;
		u64 room = 0; // the last commit that it waits for room
	};
	std::unordered_map<u64, Waits> waits_;
	u64 call_ = 0; // the one that is asked now; 0: whoever misses waits here
	u64 ops_before_ = 0;
	std::unordered_map<u64, fsserver::ReadAhead> readers_;
};

} // namespace kaos::kfs
