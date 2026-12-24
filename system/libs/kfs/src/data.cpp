// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-06.4 §4.3, §4.10: the contents of files. A write puts bytes into the cache and changes
// only the inode; places are given out at the commit. A small file is an item of the tree.
#include "op.hpp"

namespace kaos::kfs {

// The extent that has the block.
bool Engine::cover(u64 ino, u64 block, u64& first, Extent& x, std::string& sums)
{
	std::string key, value;
	const KeyBuf prefix = node_key(ino, kExtent);
	if (!prev(nodes(), node_key(ino, kExtent, block), true, key, value) || !starts(key, prefix) ||
	    key.size() != 17 || value.size() < sizeof(Extent)) {
		return false;
	}
	first = be64_at(K(key), 9);
	x = as<Extent>(value);
	sums = value.substr(sizeof(Extent));
	return block < first + x.blocks;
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
	if (!cover(ino, block, first, x, sums) || (x.flags & kExtentUnwritten) != 0) {
		return Error::None;
	}
	const u64 at = x.at + (block - first);
	const std::vector<u8>* data = fetch(at, false);
	if (data == nullptr) {
		return Error::None; // a miss, or it cannot be read: noted
	}
#if !defined(KAOS_KFS_FLAW_NO_DATA_SUM)
	u8 sum[kSumSize];
	sum_of(vol_.sb.checksum, *data, sum);
	const std::size_t size = vol_.sb.sum_size();
	if (std::memcmp(sum, sums.data() + (block - first) * size, size) != 0) {
		data_.erase(at);
		events_.log("kfs: node " + std::to_string(ino) + ", block " + std::to_string(block) +
		            ": the checksum is wrong");
		return Error::Io; // never the bytes
	}
#endif
	pages_.fill(ino, block, *data);
	data_.erase(at);
	return Error::None;
}

// Blocks [first, first + blocks) of the node are at `at` now. What was there before is free.
Error Engine::enter_extent(u64 ino, u64 first, u64 blocks, u64 at, const u8* sums)
{
	const std::string* s = get(nodes(), node_key(ino, kNode));
	if (s == nullptr) {
		return Error::NoEntry;
	}
	Inode n = as<Inode>(*s);
	const std::size_t size = vol_.sb.sum_size();
	const KeyBuf prefix = node_key(ino, kExtent);
	std::vector<std::pair<u64, std::string>> old;
	std::string key, value;
	if (prev(nodes(), node_key(ino, kExtent, first), true, key, value) && starts(key, prefix) &&
	    key.size() == 17 && be64_at(K(key), 9) + as<Extent>(value).blocks > first) {
		old.emplace_back(be64_at(K(key), 9), value);
	}
	KeyBuf from = node_key(ino, kExtent, first);
	while (next(nodes(), from, false, key, value) && starts(key, prefix) && key.size() == 17 &&
	       be64_at(K(key), 9) < first + blocks) {
		old.emplace_back(be64_at(K(key), 9), value);
		from = KeyBuf().bytes(K(key));
	}
	for (const auto& [start, item] : old) {
		const Extent x = as<Extent>(item);
		const bool unwritten = (x.flags & kExtentUnwritten) != 0;
		const std::string all = item.substr(sizeof(Extent));
		erase(nodes(), node_key(ino, kExtent, start));
		n.extents--;
		if (start < first) {
			Extent left = x;
			left.blocks = u32(first - start);
			put(nodes(), node_key(ino, kExtent, start),
			    K(raw(left) + (unwritten ? std::string() : all.substr(0, left.blocks * size))));
			n.extents++;
		}
		const u64 end = start + x.blocks;
		if (end > first + blocks) {
			const u64 skip = first + blocks - start;
			Extent right = x;
			right.at += skip;
			right.blocks = u32(end - (first + blocks));
			put(nodes(), node_key(ino, kExtent, first + blocks),
			    K(raw(right) + (unwritten ? std::string() : all.substr(skip * size))));
			n.extents++;
		}
		const u64 lo = std::max(start, first), hi = std::min(end, first + blocks);
		if (!dry_) {
			release_run({.at = x.at + (lo - start), .blocks = hi - lo});
		}
		n.allocated -= hi - lo;
	}
	const Extent x{.at = at, .txn = owner_, .blocks = u32(blocks), .flags = 0};
	std::string made = raw(x);
	if (sums != nullptr) {
		made.append(reinterpret_cast<const char*>(sums), blocks * size);
	} else {
		made.append(blocks * size, '\0');
	}
	put(nodes(), node_key(ino, kExtent, first), K(made));
	n.extents++;
	n.allocated += blocks;
	n.flags &= ~u32{kInodeInline};
	n.txn = owner_;
	put(nodes(), node_key(ino, kNode), K(raw(n)));
	return Error::None;
}

// Every block from `from` on is free.
void Engine::drop_extents(u64 ino, u64 from_block, Inode& inode)
{
	const KeyBuf prefix = node_key(ino, kExtent);
	const std::size_t size = vol_.sb.sum_size();
	std::string key, value;
	if (from_block != 0 && prev(nodes(), node_key(ino, kExtent, from_block), false, key, value) &&
	    starts(key, prefix) && key.size() == 17) {
		const u64 start = be64_at(K(key), 9);
		Extent x = as<Extent>(value);
		if (start + x.blocks > from_block) {
			const u64 keep = from_block - start, gone = x.blocks - keep;
			if (!dry_) {
				release_run({.at = x.at + keep, .blocks = gone});
			}
			const bool unwritten = (x.flags & kExtentUnwritten) != 0;
			x.blocks = u32(keep);
			put(nodes(), K(key),
			    K(raw(x) +
			      (unwritten ? std::string() : value.substr(sizeof(Extent), keep * size))));
			inode.allocated -= gone;
		}
	}
	std::vector<std::string> keys;
	KeyBuf from = node_key(ino, kExtent, from_block);
	for (bool first = true; next(nodes(), from, first, key, value); first = false) {
		if (!starts(key, prefix) || key.size() != 17) {
			break;
		}
		const Extent x = as<Extent>(value);
		if (!dry_) {
			release_run({.at = x.at, .blocks = x.blocks});
		}
		inode.allocated -= x.blocks;
		inode.extents--;
		keys.push_back(key);
		from = KeyBuf().bytes(K(key));
	}
	for (const std::string& k : keys) {
		erase(nodes(), K(k));
	}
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
	if (!room(6, lb - fb + 1, false)) {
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
			for (u64 b = fb; !dry_ && b <= lb; b++) {
				const u64 from = std::max(offset, b * kBlock), to = std::min(end, (b + 1) * kBlock);
				if (pages_.write(ino, b, from - b * kBlock,
				                 data.subspan(from - offset, to - from))) {
					unplaced_++;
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
			drop_extents(ino, keep, *n);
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
	if (read_only_) {
		return Step::fail(Error::ReadOnly);
	}
	if (!room(4, 1, false)) {
		return Step::fail(Error::Full);
	}
	const i64 now = clock_.now();
	return run([&] {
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

// LLD-06.4 §4.10: a node without a name and without anybody who has it open goes.
Error Engine::bury(u64 ino)
{
	const std::string* s = get(nodes(), node_key(ino, kNode));
	if (s != nullptr && as<Inode>(*s).links == 0) {
		Inode n = as<Inode>(*s);
		if (n.extents > kFreeStep) {
			// A step: the last ones of a large file. It stays an orphan until the rest has gone,
			// in as many transactions as there is time for.
			const KeyBuf prefix = node_key(ino, kExtent);
			std::vector<std::string> keys;
			std::string key, value;
			KeyBuf from = node_key(ino, kExtent, ~u64{0});
			while (keys.size() < kFreeStep && prev(nodes(), from, false, key, value) &&
			       starts(key, prefix) && key.size() == 17) {
				const Extent x = as<Extent>(value);
				if (!dry_) {
					release_run({.at = x.at, .blocks = x.blocks});
				}
				n.allocated -= x.blocks;
				n.extents--;
				keys.push_back(key);
				from = KeyBuf().bytes(K(key));
			}
			for (const std::string& k : keys) {
				erase(nodes(), K(k));
			}
			put(nodes(), node_key(ino, kNode), K(raw(n)));
			if (!dry_) {
				pages_.drop_from(ino, 0); // nobody reads it: no page of it goes to the disk
			}
			return keys.empty() && !miss_ ? Error::Io : Error::None;
		}
		drop_extents(ino, 0, n);
		std::vector<std::string> keys;
		const KeyBuf prefix = KeyBuf().be64(ino);
		std::string key, value;
		KeyBuf from = prefix;
		for (bool first = true; next(nodes(), from, first, key, value); first = false) {
			if (!starts(key, prefix)) {
				break;
			}
			keys.push_back(key);
			from = KeyBuf().bytes(K(key));
		}
		for (const std::string& k : keys) {
			erase(nodes(), K(k));
		}
		erase(trees_[kTreeSize], K(number_key(i64(n.size), ino))); // none is there: it had no name
		if (!dry_) {
			node_count_--;
			pages_.drop_from(ino, 0);
			hint_.erase(ino);
		}
	}
	erase(trees_[kTreeOrphans], root_key(ino));
	if (!dry_) {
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
		if (!held_.contains(ino)) {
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
