// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-06.4 §4.4: the commit, and the requests to the disk. The order is the whole point: every
// node and block of the transaction, then FLUSH, then the superblock with FUA to the pair that
// the transaction before did not use.
#include "internal.hpp"

namespace kaos::kfs {

u32 Engine::send(BlockRequest::Op op, u64 block, u64 blocks, Io&& io, bool fua)
{
	const u32 id = next_id_++;
#if !defined(KAOS_KFS_FLAW_ONE_CLASS) // the control: all of it is waited for
	io.later = io.later || later_;
#endif
	Io& kept = io_[id] = std::move(io);
	const BlockRequest r{.id = id,
	                     .op = op,
	                     .fua = fua,
	                     .sync = !kept.later,
	                     .first = block * units_,
	                     .units = u32(blocks * units_),
	                     .data = kept.buffer.data()};
	if (!outgoing_.empty() || !dev_.submit(r)) {
		outgoing_.push_back(r);
	}
	return id;
}

bool Engine::pump()
{
	ask();
	BlockCompletion c;
	bool any = false;
	while (dev_.next(c)) {
		completed(c);
		any = true;
	}
	while (!outgoing_.empty() && dev_.submit(outgoing_.front())) {
		outgoing_.pop_front();
	}
	return any;
}

void Engine::completed(const BlockCompletion& c)
{
	const auto it = io_.find(c.id);
	if (it == io_.end()) {
		return;
	}
	Io io = std::move(it->second);
	io_.erase(it);
	if (io.kind == Io::NodeRead && !passed_.empty()) {
		const u64 at = io.ptr.at[0];
		if (passed_.erase(at) != 0) {
			reading_.erase(at); // the block is somebody else's by now: who wants it asks again
			return;
		}
	}
	switch (io.kind) {
	case Io::NodeRead: {
		bool good = false;
		if (c.ok) {
			u8 sum[kSumSize];
			sum_of(vol_.sb.checksum, io.buffer, sum);
			good =
			    std::memcmp(sum, io.ptr.sum, kSumSize) == 0 &&
			    check_node(io.buffer, io.ptr, vol_, io.tree, K(io.low), K(io.high)) == Damage::None;
		}
		if (good) {
			arrived_[io.ptr.at[0]] = parse(io.buffer, io.ptr);
#if !defined(KAOS_KFS_FLAW_NO_HEAL)
			if (io.copy != 0) {
				heal_.push_back({.tree = io.tree, .key = io.low, .level = io.ptr.level});
			}
#endif
			reading_.erase(io.ptr.at[0]);
		} else if (io.copy == 0 && vol_.sb.copies == 2) {
			events_.log("kfs: the first copy of the node at block " + std::to_string(io.ptr.at[0]) +
			            " is bad");
			const u64 second = io.ptr.at[1];
			io.copy = 1;
			send(BlockRequest::Read, second, vol_.sb.node_blocks(), std::move(io));
		} else {
			events_.log("kfs: the node at block " + std::to_string(io.ptr.at[0]) + " is lost");
			bad_.insert(io.ptr.at[0]);
			reading_.erase(io.ptr.at[0]);
		}
		break;
	}
	case Io::DataRead: {
		const u64 blocks = io.buffer.size() / kBlock;
		const auto all = std::make_shared<const std::vector<u8>>(std::move(io.buffer));
		for (u64 b = io.at; b < io.at + blocks; b++) {
			if (passed_.erase(b) != 0) {
				reading_.erase(b); // it is somebody else's by now: who wants it asks again
			} else if (c.ok) {
				reading_.erase(b);
				data_[b] = {.of = all, .from = (b - io.at) * kBlock};
			} else if (blocks == 1) {
				reading_.erase(b);
				bad_.insert(b);
			} else {
				const Later quiet(*this, io.later);
				read_run(b, 1); // which of them is it?
			}
		}
		break;
	}
	case Io::SlotRead: {
		Superblock sb{};
		if (c.ok) {
			const Damage d =
			    check_superblock(std::span<const u8, kSuperSize>(io.buffer.data(), kSuperSize),
				                 disk_.units * disk_.unit, unsigned(io.at), sb);
			if (d == Damage::None) {
				slots_.push_back(sb);
			} else if (d == Damage::Version || d == Damage::Feature) {
				unsupported_ = true;
			}
		}
		slots_open_--;
		break;
	}
	case Io::Write:
		data_writes_.erase(io.at);
		writes_open_--;
		if (!c.ok && c.medium && !formatting_) {
			lost_.push_back(std::move(io)); // the commit finds another place
		} else {
			write_failed_ = write_failed_ || !c.ok;
		}
		break;
	case Io::Flush:
		flush_done_ = true;
		write_failed_ = write_failed_ || !c.ok;
		break;
	case Io::Super:
		supers_open_--;
		supers_ok_ += c.ok ? 1 : 0;
		break;
	case Io::Scrub:
		scrub_answer(io, c.ok);
		break;
	}
}

void Engine::read_run(u64 at, u64 blocks)
{
	Io io{.kind = Io::DataRead,
	      .buffer = std::vector<u8>(blocks * kBlock),
	      .ptr = {},
	      .tree = 0,
	      .at = at,
	      .low = {},
	      .high = {},
	      .copy = 0};
	send(BlockRequest::Read, at, blocks, std::move(io));
}

// What fetch() wanted, as few requests: blocks that are neighbours on the disk go together.
void Engine::ask()
{
	const Later quiet(*this, asked_later_);
	for (auto it = asked_.begin(); it != asked_.end();) {
		const u64 at = *it;
		u64 n = 1;
#if defined(KAOS_KFS_FLAW_ONE_BY_ONE)
		++it; // the control: a request for each block
#else
		for (++it; it != asked_.end() && *it == at + n && n < kReadBlocks; ++it) {
			n++;
		}
#endif
		read_run(at, n);
	}
	asked_.clear();
	asked_later_ = true;
}

// One block of a file from the disk. Empty: it is on its way (a miss), or it cannot be read.
Bytes Engine::fetch(u64 at)
{
	const auto there = [](const Arrived& a) { return Bytes(a.of->data() + a.from, kBlock); };
	if (const auto it = data_.find(at); it != data_.end()) {
		return there(it->second);
	}
	if (bad_.contains(at)) {
		failed_ = true;
		return {};
	}
	// A block that is on its way to the disk: a read could pass it.
	const auto copy = [&](const Io& io) -> Bytes {
		if (at < io.at || at >= io.at + io.buffer.size() / kBlock || io.stream.empty()) {
			return {};
		}
		const auto from = io.buffer.begin() + std::ptrdiff_t((at - io.at) * kBlock);
		Arrived& a = data_[at];
		a = {.of = std::make_shared<const std::vector<u8>>(from, from + std::ptrdiff_t(kBlock)),
		     .from = 0};
		return there(a);
	};
	if (const auto w = data_writes_.upper_bound(at); w != data_writes_.begin()) {
		if (const Bytes data = copy(io_.at(std::prev(w)->second)); !data.empty()) {
			return data;
		}
	}
	for (const Io& io : lost_) { // it never got there
		if (const Bytes data = copy(io); !data.empty()) {
			return data;
		}
	}
#if defined(KAOS_KFS_FLAW_ASK_AGAIN)
	reading_.erase(at); // the control: whoever misses asks the disk, also for what is on its way
#endif
	if (reading_.insert(at).second) {
		asked_.insert(at);
		asked_later_ = asked_later_ && later_;
	}
	miss_ = true;
	return {};
}

// Contents, of a file at its commit or of an attribute at once (LLD-06.4 §4.3).
void Engine::send_data(u64 at, std::vector<u8>&& bytes, const KeyBuf& stream, u64 first)
{
	const u64 blocks = bytes.size() / kBlock;
	Io io{.kind = Io::Write,
	      .buffer = std::move(bytes),
	      .ptr = {},
	      .tree = 0,
	      .at = at,
	      .low = {},
	      .high = {},
	      .copy = 0,
	      .stream = S(stream),
	      .first = first};
	writes_open_++;
	const u32 id = send(BlockRequest::Write, at, blocks, std::move(io));
	data_writes_[at] = id;
}

// LLD-06.4 §4.9: the commit is given up and the volume is for reading from now on. What is on
// the disk is the transaction before, whole.
void Engine::give_up(const std::string& why)
{
	events_.log("kfs: " + why + ": the volume is read-only now");
	read_only_ = true;
	want_commit_ = false;
	copying_ = false;
	phase_ = Phase::Idle;
}

bool Engine::anything_changed()
{
	if (changed_any_ || !open_dead_.empty() || !open_freed_.empty()) {
		return true;
	}
	std::vector<u64> inos;
	pages_.dirty_nodes(inos);
	return !inos.empty();
}

// Dirty pages get their places, go to the disk, and their extents into the trees, as part of
// the open transaction. Until none is left: a size in the trees without its data would be a lie.
Step Engine::flush_pages()
{
	const u64 most = extent_blocks();
	const std::size_t sum_size = vol_.sb.sum_size();
#if defined(KAOS_KFS_FLAW_ONE_GO)
	const u64 share = ~u64{0}; // the control: all of it at once, and nobody else's turn
#else
	const u64 share = kCloseBlocks;
#endif
	u64 step = 0;
	for (;;) {
		std::vector<u64> inos;
		pages_.dirty_nodes(inos);
		if (inos.empty()) {
			unplaced_ = 0;
			copying_ = false;
			hint_ = {{0, hint_[0]}}; // the extents say where a file ends
			return {};
		}
		if (!copying_) {
			copying_ = true;
			copied_ = found_ = 0;
			std::vector<PageRun> all;
			for (const u64 ino : inos) {
				all.clear();
				pages_.dirty_runs(ino, all);
				for (const PageRun& run : all) {
					found_ += run.blocks;
				}
			}
		}
		for (const u64 ino : inos) {
			std::vector<PageRun> runs;
			pages_.dirty_runs(ino, runs);
			bool gone = false;
			for (const PageRun& run : runs) {
				u64 first = run.first, left = run.blocks;
				while (left != 0 && !gone) {
					if (step >= share) {
						return {Step::Miss, Error::None}; // others have their turn
					}
					u64 n = std::min(left, most);
					miss_ = failed_ = false;
					// Blocks with a place that was kept for them go there: nothing on the disk
					// says yet that it has contents.
					const std::string* const before = get(nodes(), node_key(ino, kNode));
					Run r{};
					const bool kept = before != nullptr &&
					                  (as<Inode>(*before).flags & kInodePreallocated) != 0 &&
					                  unwritten_at(ino, first, r.at, n);
					const u64 goal = kept ? 0 : goal_of(ino, first);
					dry_ = true;
					const Error ready = enter_extent(ino, first, n, 0, nullptr);
					dry_ = false;
					if (miss_) {
						return {Step::Miss, Error::None};
					}
					if (failed_) {
						give_up("a node that the commit needs cannot be read");
						return Step::fail(Error::Io);
					}
					if (ready == Error::NoEntry) {
						gone = true; // the file was buried with pages still dirty
						break;
					}
					const std::string* const inode = get(nodes(), node_key(ino, kNode));
					const u64 bytes = inode != nullptr ? as<Inode>(*inode).size : 0;
					const u64 rest = (bytes + kBlock - 1) / kBlock;
					if (kept) {
						r.blocks = n;
					} else if (!allocate(goal, n, r, rest > first ? rest - first : 0)) {
						give_up("no room for a file's data");
						return Step::fail(Error::Full);
					}
					n = r.blocks;
					std::vector<u8> bytes_out(n * kBlock);
					std::string sums(n * sum_size, '\0');
					for (u64 i = 0; i < n; i++) {
						const std::span<u8> block(bytes_out.data() + i * kBlock, kBlock);
						// The copy first, then its checksum: a mapping may be written to meanwhile.
						pages_.copy(ino, first + i, block);
						if ((first + i + 1) * kBlock > bytes) {
							// Never on the disk: what a mapping stored behind the file's end.
							const u64 keep = bytes > (first + i) * kBlock ? bytes % kBlock : 0;
							std::memset(block.data() + keep, 0, kBlock - keep);
						}
						u8 sum[kSumSize];
						sum_of(vol_.sb.checksum, block, sum);
						std::memcpy(sums.data() + i * sum_size, sum, sum_size);
					}
					send_data(r.at, std::move(bytes_out), extents_of(ino), first);
					if (enter_extent(ino, first, n, r.at,
					                 reinterpret_cast<const u8*>(sums.data())) != Error::None) {
						give_up("an extent could not be entered");
						return Step::fail(Error::Io);
					}
					hint_[ino] = r.at + n;
					first += n;
					left -= n;
					step += n;
					copied_ += n;
				}
			}
			if (gone) {
				pages_.drop_from(ino, 0);
			}
		}
	}
}

// Closing: the roots are taken, and the next transaction is open.
void Engine::close()
{
	data_.clear(); // whoever still wants a block of it asks again
	closing_.number = open_;
	closing_.ops = ops_;
	closing_.nodes = node_count_;
	closing_.trees = trees_;
	closing_.dead = std::move(open_dead_);
	closing_.freed = std::move(open_freed_);
	closing_.changed.assign(changed_.begin(), changed_.end());
	open_dead_.clear();
	open_freed_.clear();
	changed_.clear();
	events_.closed(open_, ops_);
	open_++;
	owner_ = open_;
	dirty_nodes_ = 0;
	changed_any_ = false;
}

// Writing, steps 1 to 3: the nodes of the closed transaction, then Space, then Root.
bool Engine::write_all()
{
	owner_ = closing_.number;
	dead_ = &closing_.dead;
	freed_ = &closing_.freed;
	const bool changed = changed_any_;
	bool ok = true;
	for (auto& [id, t] : closing_.trees) {
		ok = ok && write_tree(t, nullptr, nullptr);
	}
	// Root gets its final shape first: an item for each tree, of the size that it will have.
	std::set<u64> known;
	std::string key, value;
	for (KeyBuf from; next(root_tree_, from, false, key, value); from = KeyBuf().bytes(K(key))) {
		known.insert(be64_at(K(key), 0));
	}
	for (const u64 id : known) {
		if (id != kTreeSpace && !closing_.trees.contains(id)) {
			erase(root_tree_, root_key(id));
			erase(root_tree_, index_info_key(id));
		}
	}
	const Root blank{};
	put(root_tree_, root_key(kTreeSpace), K(raw(blank)));
	for (const auto& [id, t] : closing_.trees) {
		put(root_tree_, root_key(id), K(raw(blank)));
		if (id >= kTreeFirstIndex) {
			const IndexInfo info{.type = t.type, .zero = 0};
			put(root_tree_, index_info_key(id), K(raw(info) + t.name));
		}
	}
	ok = ok && space_commit();
	if (ok) {
		// The values, in place: the leaves are this transaction's own by now.
		const auto set = [&](const Tree& t) {
			Root r{};
			r.pointer = t.root ? t.root->disk : t.ptr;
			r.items = t.items;
			r.state = t.state;
			r.cursor = t.cursor;
			r.scrub = t.id == kTreeNodes ? t.scrub : 0;
			const std::string* item = get(root_tree_, root_key(t.id));
			*const_cast<std::string*>(item) = raw(r);
		};
		set(space_tree_);
		for (const auto& [id, t] : closing_.trees) {
			set(t);
		}
		ok = write_tree(root_tree_, keep_, nullptr);
	}
	owner_ = open_;
	dead_ = &open_dead_;
	freed_ = &open_freed_;
	changed_any_ = changed; // what the commit itself did to Root and Space is no change
	return ok;
}

Superblock Engine::next_super(u64 txn, u16 flags) const
{
	Superblock sb = vol_.sb;
	sb.txn = txn;
	sb.time = clock_.now();
	sb.flags = u16((u32{sb.flags} & u32{kSuperSystem}) | flags);
	if (!super_only_) {
		sb.root = root_tree_.root ? root_tree_.root->disk : root_tree_.ptr;
		sb.free = tree_free_.blocks();
		sb.nodes = closing_.nodes;
		sb.spare = {};
	}
	return sb;
}

void Engine::send_super(u16 flags)
{
	pending_super_ = next_super(closing_.number, flags);
#if defined(KAOS_KFS_FLAW_SAME_PAIR)
	const unsigned pair = 0; // the control: the only good superblock is overwritten
#else
	const unsigned pair = pair_of(pending_super_.txn);
#endif
	const u64 bytes = vol_.sb.blocks << vol_.sb.block_shift;
	for (const unsigned slot : {pair, pair + 2}) {
		Superblock sb = pending_super_;
		sb.slot = u8(slot);
		super_sum(sb, sb.sum);
		Io io{.kind = Io::Super,
		      .buffer = std::vector<u8>(kSuperSize),
		      .ptr = {},
		      .tree = 0,
		      .at = slot,
		      .low = {},
		      .high = {},
		      .copy = 0};
		std::memcpy(io.buffer.data(), &sb, sizeof sb);
#if defined(KAOS_KFS_FLAW_NO_FUA)
		send(BlockRequest::Write, slot_place(bytes, slot) / kBlock, 1, std::move(io), false);
#else
		send(BlockRequest::Write, slot_place(bytes, slot) / kBlock, 1, std::move(io), disk_.fua);
#endif
	}
	supers_open_ = 2;
	supers_ok_ = 0;
}

void Engine::made_durable()
{
	const u64 txn = closing_.number;
	vol_.sb = pending_super_;
	durable_ = txn;
	// What the transaction before this one freed may be used now: the commit of grace.
	while (!grace_.empty() && grace_.front().first < txn) {
#if !defined(KAOS_KFS_FLAW_FREE_EARLY)
		for (const Run& r : grace_.front().second) {
			make_usable(r);
		}
#endif
		grace_.pop_front();
	}
	grace_.emplace_back(txn, std::move(closing_.freed));
	pages_.durable(txn);
	events_.durable(txn);
	if (!closing_.changed.empty()) {
		events_.changed(txn, closing_.changed);
	}
	closing_ = Closing{};
	tries_ = 0;
	super_only_ = false;
	phase_ = Phase::Idle;
}

Step Engine::commit_step()
{
	const Later quiet(*this, !hurry_);
	const Step wait{Step::Miss, Error::None};
	for (;;) {
		switch (phase_) {
		case Phase::Idle:
			if (read_only_ || !want_commit_) {
				want_commit_ = hurry_ = false;
				return {};
			}
			want_commit_ = false;
			if (super_only_) {
				closing_ = Closing{};
				closing_.number = open_++;
				owner_ = open_;
				send_super(super_flags_);
				phase_ = Phase::Super;
				break;
			}
			// Room that waits for the commit of grace needs one, if nothing changed or not.
			if (!anything_changed() && (!hasten_ || grace_.empty())) {
				hurry_ = false;
				return {};
			}
			hasten_ = false;
			phase_ = Phase::Flushing;
			break;
		case Phase::Flushing: {
#if defined(KAOS_KFS_FLAW_SIZE_FIRST)
			// The control: every other transaction closes with the sizes and without the data.
			if (open_ % 2 == 0) {
#endif
				const Step s = flush_pages();
				if (!s.done()) {
					return s;
				}
#if defined(KAOS_KFS_FLAW_SIZE_FIRST)
			}
#endif
			close();
			if (!write_all()) {
				give_up("no room for the commit's own nodes");
				return Step::fail(Error::Full);
			}
			phase_ = Phase::Writes;
#if defined(KAOS_KFS_FLAW_FLUSH_EARLY)
			flush_done_ = false;
			send(BlockRequest::Flush, 0, 0,
			     Io{.kind = Io::Flush,
			        .buffer = {},
			        .ptr = {},
			        .tree = 0,
			        .at = 0,
			        .low = {},
			        .high = {},
			        .copy = 0});
#endif
			break;
		}
		case Phase::Writes:
			if (writes_open_ != 0) {
				return wait;
			}
			if (write_failed_) {
				give_up("a write failed");
				return Step::fail(Error::Io);
			}
			if (!lost_.empty()) {
				if (++tries_ == kWriteTries) {
					give_up("the medium took it nowhere");
					return Step::fail(Error::Io);
				}
				fold();
				phase_ = Phase::Moving;
				break;
			}
#if defined(KAOS_KFS_FLAW_NO_FLUSH)
			send_super(0);
			phase_ = Phase::Super;
#elif defined(KAOS_KFS_FLAW_FLUSH_EARLY)
			phase_ = Phase::Flush;
#else
			if (disk_.cache) {
				flush_done_ = false;
				send(BlockRequest::Flush, 0, 0,
				     Io{.kind = Io::Flush,
				        .buffer = {},
				        .ptr = {},
				        .tree = 0,
				        .at = 0,
				        .low = {},
				        .high = {},
				        .copy = 0});
				phase_ = Phase::Flush;
			} else {
				send_super(0);
				phase_ = Phase::Super;
			}
#endif
			break;
		case Phase::Moving: {
			const Step s = move_lost();
			if (s.miss()) {
				return s;
			}
			if (!s.done()) {
				give_up("no other place for what the medium did not take");
				return s;
			}
			phase_ = Phase::Idle;
			want_commit_ = true;
			break;
		}
		case Phase::Flush:
			if (!flush_done_) {
				return wait;
			}
#if defined(KAOS_KFS_FLAW_FLUSH_RETRY)
			if (write_failed_) { // the control: the second FLUSH is believed
				write_failed_ = false;
				flush_done_ = false;
				send(BlockRequest::Flush, 0, 0,
				     Io{.kind = Io::Flush,
				        .buffer = {},
				        .ptr = {},
				        .tree = 0,
				        .at = 0,
				        .low = {},
				        .high = {},
				        .copy = 0});
				return wait;
			}
#endif
			if (write_failed_) {
				// No second attempt: many disks throw away what they could not write.
				give_up("a flush failed");
				return Step::fail(Error::Io);
			}
			send_super(0);
			phase_ = Phase::Super;
			break;
		case Phase::Super:
#if defined(KAOS_KFS_FLAW_SYNC_EARLY)
			if (supers_open_ != 0 && !told_early_ && !super_only_ && durable_ >= 2) {
				told_early_ =
				    true; // the control: the caller hears "done" with the superblock on its way
				return {};
			}
			told_early_ = supers_open_ != 0;
#endif
			if (supers_open_ != 0) {
				return wait;
			}
			if (supers_ok_ == 0) {
				give_up("the superblock could not be written");
				return Step::fail(Error::Io);
			}
			if (supers_ok_ == 1) {
				events_.log("kfs: one slot of the superblock could not be written");
			}
			if (disk_.cache && !disk_.fua) {
				flush_done_ = false;
				send(BlockRequest::Flush, 0, 0,
				     Io{.kind = Io::Flush,
				        .buffer = {},
				        .ptr = {},
				        .tree = 0,
				        .at = 0,
				        .low = {},
				        .high = {},
				        .copy = 0});
				phase_ = Phase::SuperFlush;
				break;
			}
			made_durable();
			break;
		case Phase::SuperFlush:
			if (!flush_done_) {
				return wait;
			}
			if (write_failed_) {
				give_up("a flush failed");
				return Step::fail(Error::Io);
			}
			made_durable();
			break;
		case Phase::Writing:
			phase_ = Phase::Writes;
			break;
		}
	}
}

} // namespace kaos::kfs
