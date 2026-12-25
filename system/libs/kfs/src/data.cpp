// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-06.4 §4.3, §4.10: the contents of files. A write puts bytes into the cache and changes
// only the inode; places are given out at the commit. A small file is an item of the tree.
#include "op.hpp"

namespace kaos::kfs {

// The extent that has the block.
bool Engine::cover(const KeyBuf& stream, u64 block, u64& first, Extent& x, std::string& sums)
{
	std::string key, value;
	if (!prev(nodes(), at_block(stream, block), true, key, value) || !starts(key, stream) ||
	    key.size() != stream.size() + 8 || value.size() < sizeof(Extent)) {
		return false;
	}
	first = be64_at(K(key), stream.size());
	x = as<Extent>(value);
	sums = value.substr(sizeof(Extent));
	return block < first + x.blocks;
}

// The block at `at` with the right checksum, or nullptr: a miss, or it cannot be read (noted).
Error Engine::block_of(u64 ino, u64 block, u64 at, [[maybe_unused]] const u8* want,
                       const std::vector<u8>*& data)
{
	data = fetch(at, false);
#if !defined(KAOS_KFS_FLAW_NO_DATA_SUM)
	if (data != nullptr) {
		u8 sum[kSumSize];
		sum_of(vol_.sb.checksum, *data, sum);
		if (std::memcmp(sum, want, vol_.sb.sum_size()) != 0) {
			data_.erase(at);
			data = nullptr;
			events_.log("kfs: node " + std::to_string(ino) + ", block " + std::to_string(block) +
			            ": the checksum is wrong");
			return Error::Io; // never the bytes
		}
	}
#else
	(void)ino;
	(void)block;
#endif
	return Error::None;
}

// The block into the cache, if the disk has contents for it and the cache has not.
Error Engine::block_for_change(u64 ino, u64 block)
{
	if (pages_.has(ino, block)) {
		return Error::None;
	}
	u64 first = 0;
	Extent x{};
	std::string sums;
	if (!cover(extents_of(ino), block, first, x, sums) || (x.flags & kExtentUnwritten) != 0) {
		return Error::None;
	}
	const u64 at = x.at + (block - first);
	const u8* const sum = K(sums).data() + (block - first) * vol_.sb.sum_size();
	const std::vector<u8>* data = nullptr;
	if (const Error error = block_of(ino, block, at, sum, data); error != Error::None) {
		return error;
	}
	if (data != nullptr) {
		pages_.fill(ino, block, *data);
		data_.erase(at);
	}
	return Error::None;
}

// Blocks [first, first + x.blocks) of a file or an attribute are where `x` says. What was there
// before is free, but for a place that was kept for them and is used now.
Engine::Extents Engine::enter(const KeyBuf& stream, u64 first, const Extent& x, const u8* sums)
{
	Extents change;
	const std::size_t size = vol_.sb.sum_size();
	const u64 behind = first + x.blocks;
	std::vector<std::pair<u64, std::string>> old;
	std::string key, value;
	const auto number = [&] { return be64_at(K(key), stream.size()); };
	const auto ours = [&] { return starts(key, stream) && key.size() == stream.size() + 8; };
	if (prev(nodes(), at_block(stream, first), true, key, value) && ours() &&
	    number() + as<Extent>(value).blocks > first) {
		old.emplace_back(number(), value);
	}
	KeyBuf from = at_block(stream, first);
	while (next(nodes(), from, false, key, value) && ours() && number() < behind) {
		old.emplace_back(number(), value);
		from = KeyBuf().bytes(K(key));
	}
	for (const auto& [start, item] : old) {
		const Extent o = as<Extent>(item);
		const bool unwritten = (o.flags & kExtentUnwritten) != 0;
		const std::string all = item.substr(sizeof(Extent));
		erase(nodes(), at_block(stream, start));
		change.count--;
		if (start < first) {
			Extent left = o;
			left.blocks = u32(first - start);
			put(nodes(), at_block(stream, start),
			    K(raw(left) + (unwritten ? std::string() : all.substr(0, left.blocks * size))));
			change.count++;
		}
		const u64 end = start + o.blocks;
		if (end > behind) {
			const u64 skip = behind - start;
			Extent right = o;
			right.at += skip;
			right.blocks = u32(end - behind);
			put(nodes(), at_block(stream, behind),
			    K(raw(right) + (unwritten ? std::string() : all.substr(skip * size))));
			change.count++;
		}
		const u64 lo = std::max(start, first), hi = std::min(end, behind);
		const u64 was = o.at + (lo - start);
		if (!dry_ && !(unwritten && was == x.at + (lo - first))) {
			release_run({.at = was, .blocks = hi - lo});
		}
		change.blocks -= i64(hi - lo);
	}
	std::string made = raw(x);
	if (sums != nullptr) {
		made.append(reinterpret_cast<const char*>(sums), x.blocks * size);
	} else if ((x.flags & kExtentUnwritten) == 0) {
		made.append(x.blocks * size, '\0');
	}
	put(nodes(), at_block(stream, first), K(made));
	change.count++;
	change.blocks += x.blocks;
	return change;
}

// The same for a file, whose inode counts them.
Error Engine::enter_extent(u64 ino, u64 first, u64 blocks, u64 at, const u8* sums)
{
	const std::string* s = get(nodes(), node_key(ino, kNode));
	if (s == nullptr) {
		return Error::NoEntry;
	}
	Inode n = as<Inode>(*s);
	const Extents change = enter(
	    extents_of(ino), first, {.at = at, .txn = owner_, .blocks = u32(blocks), .flags = 0}, sums);
	n.extents = u32(i64{n.extents} + change.count);
	n.allocated = u64(i64(n.allocated) + change.blocks);
	n.flags &= ~u32{kInodeInline};
	n.txn = owner_;
	put(nodes(), node_key(ino, kNode), K(raw(n)));
	return Error::None;
}

// Every block from `keep` on is free, from the end on, but not more than `most` extents at a
// time. True: that was all.
bool Engine::cut(const KeyBuf& stream, u64 keep, std::size_t most, Extents& change)
{
	const std::size_t size = vol_.sb.sum_size();
	std::vector<std::string> keys;
	std::string key, value;
	KeyBuf from = at_block(stream, ~u64{0});
	bool all = true;
	while (prev(nodes(), from, false, key, value) && starts(key, stream) &&
	       key.size() == stream.size() + 8) {
		const u64 start = be64_at(K(key), stream.size());
		Extent x = as<Extent>(value);
		if (start + x.blocks <= keep) {
			break;
		}
		if (keys.size() == most) {
			all = false;
			break;
		}
		if (start < keep) {
			const u64 left = keep - start, gone = x.blocks - left;
			if (!dry_) {
				release_run({.at = x.at + left, .blocks = gone});
			}
			const bool unwritten = (x.flags & kExtentUnwritten) != 0;
			x.blocks = u32(left);
			put(nodes(), K(key),
			    K(raw(x) +
			      (unwritten ? std::string() : value.substr(sizeof(Extent), left * size))));
			change.blocks -= i64(gone);
			break;
		}
		if (!dry_) {
			release_run({.at = x.at, .blocks = x.blocks});
		}
		change.blocks -= x.blocks;
		change.count--;
		keys.push_back(key);
		from = KeyBuf().bytes(K(key));
	}
	for (const std::string& k : keys) {
		erase(nodes(), K(k));
	}
	return all;
}

// A step of what a truncation left to do: extents behind the file's end.
Error Engine::cut_rest(u64 ino, Inode& n)
{
	if ((n.flags & kInodeCut) == 0) {
		return Error::None;
	}
	Extents change;
	const bool all = cut(extents_of(ino), (n.size + kBlock - 1) / kBlock, kFreeStep, change);
	n.extents = u32(i64{n.extents} + change.count);
	n.allocated = u64(i64(n.allocated) + change.blocks);
	if (all) {
		n.flags &= ~u32{kInodeCut};
		if (n.links != 0) {
			erase(trees_[kTreeOrphans], root_key(ino));
			if (!dry_) {
				orphans_.erase(ino);
			}
		}
	}
	put(nodes(), node_key(ino, kNode), K(raw(n)));
	return Error::None;
}

// All of it, before the file grows again: what is behind its end must not come back.
Step Engine::finish_cut(u64 ino)
{
	for (;;) {
		miss_ = failed_ = false;
		const std::string* s = get(nodes(), node_key(ino, kNode));
		if (s == nullptr) {
			return miss_     ? Step{Step::Miss, Error::None}
			       : failed_ ? Step::fail(Error::Io)
			                 : Step{}; // whoever asked finds out that it is not there
		}
		if ((as<Inode>(*s).flags & kInodeCut) == 0) {
			return {};
		}
#if defined(KAOS_KFS_FLAW_CUT_LATE)
		return {}; // the control: the file grows over them, and they are its contents again
#else
		const Step step = run(
		    [&] {
			    const std::string* item = get(nodes(), node_key(ino, kNode));
			    if (item == nullptr) {
				    return Error::NoEntry;
			    }
			    Inode n = as<Inode>(*item);
			    return cut_rest(ino, n);
		    },
		    false);
		if (!step.done()) {
			return step;
		}
#endif
	}
}

// True: the block has a place that nothing was written to, at `at`, and so have the `blocks` that
// begin with it. False: the next `blocks` have none (as far as was asked).
bool Engine::unwritten_at(u64 ino, u64 block, u64& at, u64& blocks)
{
	const KeyBuf stream = extents_of(ino);
	u64 first = 0;
	Extent x{};
	std::string sums, key, value;
	const bool there = cover(stream, block, first, x, sums);
#if defined(KAOS_KFS_FLAW_IN_PLACE)
	// The control: a block that has contents already is written where it is.
	if (there) {
#else
	if (there && (x.flags & kExtentUnwritten) != 0) {
#endif
		at = x.at + (block - first);
		blocks = std::min(blocks, first + x.blocks - block);
		return true;
	}
	KeyBuf from = at_block(stream, block);
	while (next(nodes(), from, false, key, value) && starts(key, stream) &&
	       key.size() == stream.size() + 8) {
		const u64 start = be64_at(K(key), stream.size());
		if (start >= block + blocks) {
			break;
		}
		if ((as<Extent>(value).flags & kExtentUnwritten) != 0) {
			blocks = start - block;
			break;
		}
		from = KeyBuf().bytes(K(key));
	}
	return false;
}

// LLD-06.4 §4.7: behind what was written last; else behind the extent before; else where the
// file's group begins.
u64 Engine::goal_of(u64 ino, u64 first)
{
	if (const auto it = hint_.find(ino); it != hint_.end()) {
		return it->second;
	}
	std::string key, value;
	const KeyBuf stream = extents_of(ino);
	if (prev(nodes(), at_block(stream, first), false, key, value) && starts(key, stream)) {
		const Extent x = as<Extent>(value);
		return x.at + x.blocks;
	}
	const std::string* s = get(nodes(), node_key(ino, kNode));
	return s != nullptr ? u64{as<Inode>(*s).group} << vol_.sb.group_shift : 0;
}

Step Engine::write(u64 ino, u64 offset, Bytes data)
{
	if (read_only_) {
		return Step::fail(Error::ReadOnly);
	}
	if (data.empty()) {
		return {};
	}
	if (offset + data.size() < offset || offset + data.size() > (u64{1} << 60)) {
		return Step::fail(Error::BadValue);
	}
	const u64 end = offset + data.size();
	const u64 fb = offset / kBlock, lb = (end - 1) / kBlock;
	// Blocks that have a place already need none (PREALLOCATE).
	std::vector<Run> kept;
	miss_ = failed_ = false;
	u64 need = lb - fb + 1;
	if (const std::string* s = get(nodes(), node_key(ino, kNode)); s != nullptr) {
		const Inode n = as<Inode>(*s);
		if (end > n.size && (n.flags & kInodeCut) != 0) {
			if (const Step step = finish_cut(ino); !step.done()) {
				return step;
			}
		}
		for (u64 b = fb; (n.flags & kInodePreallocated) != 0 && b <= lb;) {
			u64 at = 0, blocks = lb - b + 1;
			if (unwritten_at(ino, b, at, blocks)) {
				kept.push_back({.at = b, .blocks = blocks});
				need -= blocks;
			}
			b += blocks;
		}
	}
	if (miss_ || failed_) {
		return failed_ ? Step::fail(Error::Io) : Step{Step::Miss, Error::None};
	}
	if (!room(6, need, need == 0)) {
		return Step::fail(Error::Full);
	}
	const i64 now = clock_.now();
	const std::size_t small = inline_file_max(vol_.sb.node_size());
	return run([&] {
		Op op{*this, now, {}, {}, {}};
		Inode* n = op.inode(ino);
		if (n == nullptr) {
			return Error::NoEntry;
		}
		if ((n->mode & kModeType) != kModeFile) {
			return (n->mode & kModeType) == kModeDir ? Error::IsDir : Error::BadValue;
		}
		const u64 size = std::max(n->size, end);
		const bool is_inline = (n->flags & kInodeInline) != 0;
		std::string inside;
		if (is_inline) {
			const std::string* s = get(nodes(), node_key(ino, kInline));
			inside = s != nullptr ? *s : std::string();
		}
		if (size <= small && !pages_.mapped(ino) &&
		    (is_inline || (n->size == 0 && n->allocated == 0 && !pages_.has(ino, 0)))) {
			inside.resize(size, '\0');
			std::memcpy(inside.data() + offset, data.data(), data.size());
			put(nodes(), node_key(ino, kInline), K(inside));
			n->flags |= kInodeInline;
		} else {
			if (is_inline) {
				// It has outgrown the tree: its bytes go to the cache, and from there to blocks.
				erase(nodes(), node_key(ino, kInline));
				n->flags &= ~u32{kInodeInline};
				if (!dry_ && !inside.empty() && pages_.write(ino, 0, 0, K(inside))) {
					unplaced_++;
				}
			} else {
				// A block that is written in part needs what the disk has for the rest.
				for (const u64 b : {fb, lb}) {
					const bool whole = offset <= b * kBlock && end >= (b + 1) * kBlock;
					if (!whole && b * kBlock < n->size) {
						if (const Error error = block_for_change(ino, b); error != Error::None) {
							return error;
						}
					}
				}
			}
			if (!dry_ && size != n->size) {
				pages_.resized(ino, n->size,
				               size); // before the bytes: it clears behind the old end
			}
			std::size_t k = 0;
			for (u64 b = fb; !dry_ && b <= lb; b++) {
				while (k < kept.size() && b >= kept[k].at + kept[k].blocks) {
					k++;
				}
				const u64 from = std::max(offset, b * kBlock), to = std::min(end, (b + 1) * kBlock);
				if (pages_.write(ino, b, from - b * kBlock,
				                 data.subspan(from - offset, to - from))) {
					unplaced_ += k < kept.size() && b >= kept[k].at ? 0 : 1;
				}
			}
		}
		n->size = size;
		n->modified = now;
		op.changed(*n);
		op.finish();
		return Error::None;
	});
}

Step Engine::read(u64 ino, u64 offset, std::span<u8> out, std::size_t& got)
{
	if (!mounted_) {
		return Step::fail(Error::NotMounted);
	}
	miss_ = failed_ = false;
	got = 0;
	const std::string* s = get(nodes(), node_key(ino, kNode));
	if (s == nullptr) {
		return miss_ ? Step{Step::Miss, Error::None}
		             : Step::fail(failed_ ? Error::Io : Error::NoEntry);
	}
	const Inode n = as<Inode>(*s);
	if ((n.mode & kModeType) == kModeDir) {
		return Step::fail(Error::IsDir);
	}
	if (offset >= n.size || out.empty()) {
		return {};
	}
	const std::size_t length = std::size_t(std::min<u64>(out.size(), n.size - offset));
	Error error = Error::None;
	if ((n.flags & kInodeInline) != 0) {
		const std::string* inside = get(nodes(), node_key(ino, kInline));
		if (inside != nullptr && inside->size() >= offset + length) {
			std::memcpy(out.data(), inside->data() + offset, length);
		} else if (!miss_) {
			error = Error::Io;
		}
	} else {
		const u64 end = offset + length;
		for (u64 b = offset / kBlock; b <= (end - 1) / kBlock; b++) {
			// Every block is asked for before the first miss is answered: they come together.
			if (const Error e = block_for_change(ino, b); e != Error::None) {
				error = e;
			}
			if (miss_ || failed_ || error != Error::None) {
				continue;
			}
			u8 block[kBlock] = {};
			if (pages_.has(ino, b)) {
				pages_.read(ino, b, block);
			}
			const u64 from = std::max(offset, b * kBlock), to = std::min(end, (b + 1) * kBlock);
			std::memcpy(out.data() + (from - offset), block + (from - b * kBlock), to - from);
		}
	}
	if (error != Error::None || failed_) {
		return Step::fail(Error::Io);
	}
	if (miss_) {
		return {Step::Miss, Error::None};
	}
	got = length;
	return {};
}

Step Engine::set_size(u64 ino, u64 size)
{
	if (read_only_) {
		return Step::fail(Error::ReadOnly);
	}
	if (size > (u64{1} << 60)) {
		return Step::fail(Error::BadValue);
	}
	if (!room(8, 1, true)) {
		return Step::fail(Error::Full);
	}
	miss_ = failed_ = false;
	if (const std::string* s = get(nodes(), node_key(ino, kNode));
	    s != nullptr && size > as<Inode>(*s).size) {
		if (const Step step = finish_cut(ino); !step.done()) {
			return step;
		}
	}
	const i64 now = clock_.now();
	const std::size_t small = inline_file_max(vol_.sb.node_size());
	return run([&] {
		Op op{*this, now, {}, {}, {}};
		Inode* n = op.inode(ino);
		if (n == nullptr) {
			return Error::NoEntry;
		}
		if ((n->mode & kModeType) != kModeFile) {
			return (n->mode & kModeType) == kModeDir ? Error::IsDir : Error::BadValue;
		}
		if ((n->flags & kInodeInline) != 0) {
			const std::string* s = get(nodes(), node_key(ino, kInline));
			std::string inside = s != nullptr ? *s : std::string();
			if (size == 0 || size > small || pages_.mapped(ino)) {
				erase(nodes(), node_key(ino, kInline));
				n->flags &= ~u32{kInodeInline};
				if (size != 0 && !dry_ && !inside.empty() && pages_.write(ino, 0, 0, K(inside))) {
					unplaced_++;
				}
			} else {
				inside.resize(size, '\0');
				put(nodes(), node_key(ino, kInline), K(inside));
			}
		} else if (size < n->size) {
			const u64 keep = (size + kBlock - 1) / kBlock;
			if (size % kBlock != 0) {
				// What is behind the new end in its block must read as zero if the file grows
				// again.
				const u64 b = size / kBlock;
				if (const Error error = block_for_change(ino, b); error != Error::None) {
					return error;
				}
				static const u8 zero[kBlock] = {};
				if (!dry_ && pages_.has(ino, b) &&
				    pages_.write(ino, b, size % kBlock, {zero, kBlock - size % kBlock})) {
					unplaced_++;
				}
			}
			if (!dry_) {
				pages_.drop_from(ino, keep);
			}
			// The size first; what is left of a large file goes in steps, in the background.
			Extents change;
			const bool all = cut(extents_of(ino), keep, kFreeStep, change);
			n->extents = u32(i64{n->extents} + change.count);
			n->allocated = u64(i64(n->allocated) + change.blocks);
			if (!all) {
				n->flags |= kInodeCut;
				put(trees_[kTreeOrphans], root_key(ino), {});
				if (!dry_) {
					orphans_.insert(ino);
				}
			}
		}
		if (!dry_ && size != n->size) {
			pages_.resized(ino, n->size, size);
		}
		n->size = size;
		n->modified = now;
		op.changed(*n);
		op.finish();
		return Error::None;
	});
}

Step Engine::page_in(u64 ino, u64 first, u64 blocks)
{
	if (!mounted_) {
		return Step::fail(Error::NotMounted);
	}
	miss_ = failed_ = false;
	const std::string* s = get(nodes(), node_key(ino, kNode));
	if (s == nullptr) {
		return miss_ ? Step{Step::Miss, Error::None}
		             : Step::fail(failed_ ? Error::Io : Error::NoEntry);
	}
	const Inode n = as<Inode>(*s);
	if ((n.mode & kModeType) != kModeFile) {
		return Step::fail(Error::BadValue);
	}
	const u64 end = std::min(first + blocks, (n.size + kBlock - 1) / kBlock);
	Error error = Error::None;
	if ((n.flags & kInodeInline) != 0) {
		const std::string* inside = get(nodes(), node_key(ino, kInline));
		if (inside != nullptr && first == 0 && end != 0 && !pages_.has(ino, 0)) {
			pages_.fill(ino, 0, K(*inside)); // read only: a store needs outline() first
		}
	} else {
		static const u8 zero[kBlock] = {};
		for (u64 b = first; b < end; b++) {
			if (pages_.has(ino, b)) {
				continue;
			}
			if (const Error e = block_for_change(ino, b); e != Error::None) {
				error = e;
			}
			if (!miss_ && !failed_ && error == Error::None && !pages_.has(ino, b)) {
				pages_.fill(ino, b, zero); // a hole
			}
		}
	}
	if (error != Error::None || failed_) {
		return Step::fail(Error::Io);
	}
	return miss_ ? Step{Step::Miss, Error::None} : Step{};
}

Step Engine::outline(u64 ino)
{
	return outline(ino, true);
}

Step Engine::outline(u64 ino, bool counted)
{
	if (read_only_) {
		return Step::fail(Error::ReadOnly);
	}
	if (!room(4, 1, false)) {
		return Step::fail(Error::Full);
	}
	const i64 now = clock_.now();
	return run(
	    [&] {
		    Op op{*this, now, {}, {}, {}};
		    Inode* n = op.inode(ino);
		    if (n == nullptr) {
			    return Error::NoEntry;
		    }
		    if ((n->flags & kInodeInline) == 0) {
			    return Error::None;
		    }
		    const std::string* s = get(nodes(), node_key(ino, kInline));
		    const std::string inside = s != nullptr ? *s : std::string();
		    erase(nodes(), node_key(ino, kInline));
		    n->flags &= ~u32{kInodeInline};
		    if (!dry_ && !inside.empty() && pages_.write(ino, 0, 0, K(inside))) {
			    unplaced_++;
		    }
		    op.changed(*n);
		    op.finish();
		    return Error::None;
	    },
	    counted);
}

Step Engine::preallocate(u64 ino, u64 offset, u64 length)
{
	if (read_only_) {
		return Step::fail(Error::ReadOnly);
	}
	const u64 end = offset + length;
	if (length == 0 || end < offset || end > (u64{1} << 60)) {
		return Step::fail(Error::BadValue);
	}
	miss_ = failed_ = false;
	const std::string* s = get(nodes(), node_key(ino, kNode));
	if (s == nullptr) {
		return miss_     ? Step{Step::Miss, Error::None}
		       : failed_ ? Step::fail(Error::Io)
		                 : Step::fail(Error::NoEntry);
	}
	const Inode was = as<Inode>(*s);
	if ((was.mode & kModeType) != kModeFile) {
		return Step::fail((was.mode & kModeType) == kModeDir ? Error::IsDir : Error::BadValue);
	}
	if (end > was.size && (was.flags & kInodeCut) != 0) {
		if (const Step step = finish_cut(ino); !step.done()) {
			return step;
		}
	}
	if ((was.flags & kInodeInline) != 0) {
		if (const Step step = outline(ino, false); !step.done()) {
			return step;
		}
	}
	// What has no place yet. After a miss it begins again, with what it did already in place.
	miss_ = failed_ = false;
	const KeyBuf stream = extents_of(ino);
	std::vector<Run> holes;
	u64 at = offset / kBlock, need = 0;
	const u64 behind = (end + kBlock - 1) / kBlock;
	const auto hole = [&](u64 to) {
		if (to > at) {
			holes.push_back({.at = at, .blocks = to - at});
			need += to - at;
		}
	};
	std::string key, value, sums;
	u64 first = 0;
	Extent x{};
	if (cover(stream, at, first, x, sums)) {
		at = first + x.blocks;
	}
	KeyBuf from = at_block(stream, offset / kBlock);
	while (at < behind && next(nodes(), from, false, key, value) && starts(key, stream) &&
	       key.size() == stream.size() + 8) {
		const u64 start = be64_at(K(key), stream.size());
		hole(std::min(start, behind));
		at = std::max(at, start + as<Extent>(value).blocks);
		from = KeyBuf().bytes(K(key));
	}
	hole(behind);
	if (miss_ || failed_) {
		return failed_ ? Step::fail(Error::Io) : Step{Step::Miss, Error::None};
	}
	if (!room(8 + holes.size(), need, false)) {
		return Step::fail(Error::Full);
	}
	for (Run h : holes) {
		while (h.blocks != 0) {
			std::vector<Run> places;
			if (!take(goal_of(ino, h.at), h.blocks, 1U << 31, kFreeStep, places)) {
				give_back(places);
				return Step::fail(Error::Full);
			}
			u64 done = 0;
			const Step step = run(
			    [&] {
				    const std::string* item = get(nodes(), node_key(ino, kNode));
				    if (item == nullptr) {
					    return Error::NoEntry;
				    }
				    Inode n = as<Inode>(*item);
				    done = 0;
				    for (const Run& r : places) {
					    const Extents change = enter(stream, h.at + done,
						                             {.at = r.at,
						                              .txn = owner_,
						                              .blocks = u32(r.blocks),
						                              .flags = kExtentUnwritten},
						                             nullptr);
					    n.extents = u32(i64{n.extents} + change.count);
					    n.allocated = u64(i64(n.allocated) + change.blocks);
					    done += r.blocks;
				    }
				    n.flags |= kInodePreallocated;
				    n.txn = owner_;
				    put(nodes(), node_key(ino, kNode), K(raw(n)));
				    return Error::None;
			    },
			    false);
			if (!step.done()) {
				give_back(places);
				return step;
			}
			h = {.at = h.at + done, .blocks = h.blocks - done};
		}
	}
	const i64 now = clock_.now();
	return run([&] {
		Op op{*this, now, {}, {}, {}};
		Inode* n = op.inode(ino);
		if (n == nullptr) {
			return Error::NoEntry;
		}
		if (end > n->size) {
			if (!dry_) {
				pages_.resized(ino, n->size, end);
			}
			n->size = end;
			n->modified = now;
		}
		op.changed(*n);
		op.finish();
		return Error::None;
	});
}

bool Engine::reserve_mapped(u64 blocks)
{
	if (!room(0, blocks, false)) {
		return false;
	}
	mapped_blocks_ += blocks;
	return true;
}

// LLD-06.4 §4.10: a step of what waits in Orphans. A node without a name and without anybody who
// has it open goes: its extents from the end on, then its attributes, then the inode, in as many
// transactions as there is time for. One that was only cut shorter loses what is behind its end.
Error Engine::bury(u64 ino)
{
	const std::string* s = get(nodes(), node_key(ino, kNode));
	if (s == nullptr) {
		erase(trees_[kTreeOrphans], root_key(ino));
		if (!dry_) {
			orphans_.erase(ino);
		}
		return Error::None;
	}
	Inode n = as<Inode>(*s);
	if (n.links != 0 || held_.contains(ino)) {
		return cut_rest(ino, n);
	}
	Extents change;
	const bool all = cut(extents_of(ino), 0, kFreeStep, change);
	n.extents = u32(i64{n.extents} + change.count);
	n.allocated = u64(i64(n.allocated) + change.blocks);
	put(nodes(), node_key(ino, kNode), K(raw(n)));
	if (!dry_) {
		pages_.drop_from(ino, 0); // nobody reads it: no page of it goes to the disk
	}
	if (!all) {
		return Error::None;
	}
	std::vector<std::string> keys;
	const KeyBuf prefix = KeyBuf().be64(ino);
	std::string key, value;
	KeyBuf from = KeyBuf().be64(ino).u8v(0xFF);
	bool last = false;
	while (!last && keys.size() < kFreeStep && prev(nodes(), from, false, key, value) &&
	       starts(key, prefix) && key.size() >= 9) {
		last = u8(key[8]) == kNode;
		if (!dry_ && u8(key[8]) == kAttrExtent) {
			const Extent x = as<Extent>(value);
			release_run({.at = x.at, .blocks = x.blocks});
		}
		if (u8(key[8]) != kExtent) { // the dry run still sees those
			keys.push_back(key);
		}
		from = KeyBuf().bytes(K(key));
	}
	for (const std::string& k : keys) {
		erase(nodes(), K(k));
	}
	if (!last) {
		return Error::None;
	}
	erase(trees_[kTreeSize], K(number_key(i64(n.size), ino))); // none is there: it had no name
	erase(trees_[kTreeOrphans], root_key(ino));
	if (!dry_) {
		node_count_--;
		hint_.erase(ino);
		orphans_.erase(ino);
	}
	return Error::None;
}

// One node gets the entries of a new index, if it has the attribute.
Step Engine::build_index_step(Tree& t)
{
	return run(
	    [&] {
		    std::string key, value;
		    if (!next(nodes(), KeyBuf().be64(t.cursor), true, key, value)) {
			    if (!dry_) {
				    t.state = kRootReady;
			    }
			    return Error::None; // or a miss
		    }
		    const u64 ino = be64_at(K(key), 0);
		    Op op{*this, 0, {}, {}, {}};
		    const Inode* n = op.inode(ino);
		    std::string item;
		    if (n != nullptr && n->links != 0 && op.find_attr(ino, t.name, key, item)) {
			    const AttrValue a = as<AttrValue>(item);
			    op.attr_index(ino, t.name, a.type, op.attr_value(ino, key, item), true);
		    }
		    if (!dry_) {
			    t.cursor = ino + 1;
		    }
		    return Error::None;
	    },
	    false);
}

Step Engine::background_step(bool& more)
{
	more = false;
	if (!mounted_ || read_only_) {
		return {};
	}
	if (!heal_.empty() && room(8, 0, true)) {
		const Step s = heal_step();
		more = s.done();
		return s;
	}
	if (!orphans_read_) {
		miss_ = failed_ = false;
		std::set<u64> all;
		std::string key, value;
		for (KeyBuf from; next(trees_[kTreeOrphans], from, false, key, value);
		     from = KeyBuf().bytes(K(key))) {
			all.insert(be64_at(K(key), 0));
		}
		if (miss_ || failed_) {
			return failed_ ? Step::fail(Error::Io) : Step{Step::Miss, Error::None};
		}
		orphans_.insert(all.begin(), all.end());
		orphans_read_ = true;
	}
	for (const u64 ino : orphans_) {
		bool ready = !held_.contains(ino);
		if (!ready) { // it is open; if it was cut shorter, that goes on
			miss_ = failed_ = false;
			const std::string* n = get(nodes(), node_key(ino, kNode));
			if (miss_ || failed_) {
				return failed_ ? Step::fail(Error::Io) : Step{Step::Miss, Error::None};
			}
			ready = n != nullptr && (as<Inode>(*n).flags & kInodeCut) != 0;
		}
		if (ready) {
			const Step s = run([&] { return bury(ino); }, false);
			more = s.done();
			return s;
		}
	}
	for (auto& [id, t] : trees_) {
		if (t.state == kRootBuilding) {
			const Step s = build_index_step(t);
			more = s.done();
			return s;
		}
	}
	return {};
}

} // namespace kaos::kfs
