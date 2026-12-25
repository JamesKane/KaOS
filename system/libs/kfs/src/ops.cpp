// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-06.4 §4.2: the operations. Each is a function over the trees that is run twice: once
// without changing anything, which reads every node that the change will touch, and then, when
// nothing was missing and there is room, for real. So there is never anything to undo. All that
// belongs together is one operation: an entry with its index entries, a rename with the entry
// that it replaces.
#include "op.hpp"

namespace kaos::kfs {

Tree* Engine::index(std::string_view name)
{
	for (auto& [id, t] : trees_) {
		if (id >= kTreeFirstIndex && t.name == name) {
			return &t;
		}
	}
	return nullptr;
}

bool Engine::index_type(std::string_view name, u32& type) const
{
	for (const auto& [id, t] : trees_) {
		if (id >= kTreeFirstIndex && t.name == name) {
			type = t.type;
			return true;
		}
	}
	return false;
}

Step Engine::stat(u64 ino, Inode& out)
{
	if (!mounted_) {
		return Step::fail(Error::NotMounted);
	}
	miss_ = failed_ = false;
	const std::string* s = get(nodes(), node_key(ino, kNode));
	if (miss_ || failed_) {
		return failed_ ? Step::fail(Error::Io) : Step{Step::Miss, Error::None};
	}
	if (s == nullptr) {
		return Step::fail(Error::NoEntry);
	}
	out = as<Inode>(*s);
	return {};
}

Step Engine::lookup(u64 dir, std::string_view name, DirEntry& out)
{
	if (!mounted_) {
		return Step::fail(Error::NotMounted);
	}
	miss_ = failed_ = false;
	Op op{*this, 0, {}, {}, {}};
	Inode* d = nullptr;
	Error error = op.dir(dir, d);
	Name at;
	if (error == Error::None) {
		at = op.find(dir, name);
		error = at.found ? Error::None : Error::NoEntry;
	}
	if (miss_ || failed_) {
		return failed_ ? Step::fail(Error::Io) : Step{Step::Miss, Error::None};
	}
	if (error != Error::None) {
		return Step::fail(error);
	}
	out = {.ino = at.ino, .sequence = at.sequence, .type = at.type, .name = at.name};
	return {};
}

Step Engine::name_of(u64 ino, u64& dir, std::string& name)
{
	if (!mounted_) {
		return Step::fail(Error::NotMounted);
	}
	miss_ = failed_ = false;
	std::string key, value;
	const KeyBuf prefix = node_key(ino, kParent);
	const std::string* node = get(nodes(), node_key(ino, kNode));
	bool there = node != nullptr && next(nodes(), prefix, true, key, value) && starts(key, prefix);
	const std::string* entry = nullptr;
	if (there) {
		dir = be64_at(K(key), 9);
		entry = get(nodes(), node_key(dir, kSequence, be64_at(K(key), 17)));
		there = entry != nullptr && entry->size() > kSequenceValueSize;
	}
	if (miss_ || failed_) {
		return failed_ ? Step::fail(Error::Io) : Step{Step::Miss, Error::None};
	}
	if (!there) {
		return Step::fail(Error::NoEntry); // no such node, the root, or a file without a name
	}
	name = entry->substr(kSequenceValueSize);
	return {};
}

bool Engine::index_stat(u64 after, IndexStat& out) const
{
	const auto it = trees_.upper_bound(std::max<u64>(after, kTreeFirstIndex - 1));
	if (it == trees_.end()) {
		return false;
	}
	const Tree& t = it->second;
	out = {.id = t.id,
	       .entries = t.items,
	       .cursor = t.cursor,
	       .type = t.type,
	       .state = t.state,
	       .name = t.name};
	return true;
}

Step Engine::next_node(u64 after, u64& ino, bool& end)
{
	if (!mounted_) {
		return Step::fail(Error::NotMounted);
	}
	miss_ = failed_ = false;
	end = true;
	std::string key, value;
	for (u64 from = after + 1; from != 0 && next(nodes(), KeyBuf().be64(from), true, key, value);) {
		const u64 found = be64_at(K(key), 0);
		const std::string* node = get(nodes(), node_key(found, kNode));
		if (node != nullptr && as<Inode>(*node).links != 0) {
			ino = found;
			end = false;
			break;
		}
		from = found + 1;
	}
	if (miss_ || failed_) {
		return failed_ ? Step::fail(Error::Io) : Step{Step::Miss, Error::None};
	}
	return {};
}

Step Engine::names_of(u64 ino, u64& dir, u64& sequence, std::string& name, bool& end)
{
	if (!mounted_) {
		return Step::fail(Error::NotMounted);
	}
	miss_ = failed_ = false;
	end = true;
	std::string key, value;
	const KeyBuf prefix = node_key(ino, kParent);
	const bool first = dir == 0 && sequence == 0;
	const KeyBuf from = first ? prefix : node_key(ino, kParent, dir, sequence);
	u64 in = dir, at = sequence;
	const std::string* entry = nullptr;
	if (next(nodes(), from, first, key, value) && starts(key, prefix)) {
		in = be64_at(K(key), 9);
		at = be64_at(K(key), 17);
		entry = get(nodes(), node_key(in, kSequence, at));
	}
	if (miss_ || failed_) {
		return failed_ ? Step::fail(Error::Io) : Step{Step::Miss, Error::None};
	}
	// Only now: the call that comes again after a miss has to begin at the same place.
	dir = in;
	sequence = at;
	if (entry != nullptr && entry->size() > kSequenceValueSize) {
		name = entry->substr(kSequenceValueSize);
		end = false;
	}
	return {};
}

Step Engine::read_dir(u64 dir, u64 after, DirEntry& out, bool& end)
{
	if (!mounted_) {
		return Step::fail(Error::NotMounted);
	}
	miss_ = failed_ = false;
	Op op{*this, 0, {}, {}, {}};
	Inode* d = nullptr;
	const Error error = op.dir(dir, d);
	std::string key, value;
	const KeyBuf prefix = node_key(dir, kSequence);
	const bool more =
	    error == Error::None && next(nodes(), node_key(dir, kSequence, after), false, key, value);
	if (miss_ || failed_) {
		return failed_ ? Step::fail(Error::Io) : Step{Step::Miss, Error::None};
	}
	if (error != Error::None) {
		return Step::fail(error);
	}
	end = !more || !starts(key, prefix) || value.size() <= kSequenceValueSize;
	if (!end) {
		out = {.ino = as<u64>(value),
		       .sequence = be64_at(K(key), 9),
		       .type = u8(value[8]),
		       .name = value.substr(kSequenceValueSize)};
	}
	return {};
}

Step Engine::create(u64 dir, std::string_view name, u32 mode, std::string_view text, u64& ino)
{
	if (read_only_) {
		return Step::fail(Error::ReadOnly);
	}
	if (name.size() > kNameMax || text.size() > inline_file_max(vol_.sb.node_size())) {
		return Step::fail(Error::NameTooLong);
	}
	const u8 type = type_of(mode);
	if (!name_ok(K(name)) || type == 0 || (mode & ~(kModeType | 07777u)) != 0 ||
	    (type != kDtLink && !text.empty())) {
		return Step::fail(Error::BadValue);
	}
	if (!room(8, 0, false)) {
		return Step::fail(Error::Full);
	}
	const i64 now = clock_.now();
	u64 made = 0;
	const Step s = run([&] {
		Op op{*this, now, {}, {}, {}};
		Inode* d = nullptr;
		if (const Error error = op.dir(dir, d); error != Error::None) {
			return error;
		}
		const Name at = op.find(dir, name);
		if (at.found) {
			return Error::Exists;
		}
		if (!at.room) {
			return Error::Full;
		}
		made = std::max<u64>(nodes().cursor, 2);
		Inode& n = *op.make(made);
		n.mode = mode;
		n.uid = n.gid = kUser;
		n.links = 1;
		n.size = text.size();
		n.created = n.modified = n.changed = n.accessed = now;
		n.data_version = vol_.sb.mounts << 32;
		n.next_sequence = 1;
		n.flags = text.empty() ? 0 : kInodeInline;
		// LLD-06.4 §4.7: a directory gets the emptiest group near its parent's; a file its
		// directory's.
		n.group = type == kDtDir ? usable_.emptiest(d->group) : d->group;
		op.enter(dir, *d, at, name, made, type);
		if (!text.empty()) {
			put(nodes(), node_key(made, kInline), K(text));
		}
		if (!dry_) {
			nodes().cursor = made + 1;
			node_count_++;
		}
		op.finish();
		return Error::None;
	});
	if (s.done()) {
		ino = made;
	}
	return s;
}

Step Engine::link(u64 dir, std::string_view name, u64 ino)
{
	if (read_only_) {
		return Step::fail(Error::ReadOnly);
	}
	if (name.size() > kNameMax) {
		return Step::fail(Error::NameTooLong);
	}
	if (!name_ok(K(name))) {
		return Step::fail(Error::BadValue);
	}
	if (!room(8, 0, false)) {
		return Step::fail(Error::Full);
	}
	const i64 now = clock_.now();
	return run([&] {
		Op op{*this, now, {}, {}, {}};
		Inode* d = nullptr;
		if (const Error error = op.dir(dir, d); error != Error::None) {
			return error;
		}
		Inode* n = op.inode(ino);
		if (n == nullptr || n->links == 0) {
			return Error::NoEntry;
		}
		if ((n->mode & kModeType) == kModeDir) {
			return Error::IsDir;
		}
		const Name at = op.find(dir, name);
		if (at.found) {
			return Error::Exists;
		}
		if (!at.room) {
			return Error::Full;
		}
		n->links++;
		n->changed = now;
		op.enter(dir, *d, at, name, ino, type_of(n->mode));
		op.finish();
		return Error::None;
	});
}

Step Engine::remove(u64 dir, std::string_view name)
{
	if (read_only_) {
		return Step::fail(Error::ReadOnly);
	}
	if (!room(8, 0, true)) {
		return Step::fail(Error::Full);
	}
	const i64 now = clock_.now();
	return run([&] {
		Op op{*this, now, {}, {}, {}};
		Inode* d = nullptr;
		if (const Error error = op.dir(dir, d); error != Error::None) {
			return error;
		}
		const Name at = op.find(dir, name);
		if (!at.found) {
			return Error::NoEntry;
		}
		const Inode* n = op.inode(at.ino);
		if (n != nullptr && (n->mode & kModeType) == kModeDir && n->size != 0) {
			return Error::NotEmpty;
		}
		if (const Error error = op.leave(dir, *d, at); error != Error::None) {
			return error;
		}
		op.finish();
		return Error::None;
	});
}

Step Engine::rename(u64 from, std::string_view name, u64 to, std::string_view new_name)
{
	if (read_only_) {
		return Step::fail(Error::ReadOnly);
	}
	if (new_name.size() > kNameMax) {
		return Step::fail(Error::NameTooLong);
	}
	if (!name_ok(K(new_name))) {
		return Step::fail(Error::BadValue);
	}
	if (!room(16, 0, true)) {
		return Step::fail(Error::Full);
	}
	const i64 now = clock_.now();
	return run([&] {
		Op op{*this, now, {}, {}, {}};
		Inode *d1 = nullptr, *d2 = nullptr;
		if (const Error error = op.dir(from, d1); error != Error::None) {
			return error;
		}
		if (const Error error = op.dir(to, d2); error != Error::None) {
			return error;
		}
		const Name old = op.find(from, name);
		if (!old.found) {
			return Error::NoEntry;
		}
		Name at = op.find(to, new_name);
		if (at.found && at.ino == old.ino) {
			return Error::None; // two names of one node: nothing to do
		}
		Inode* n = op.inode(old.ino);
		if (n == nullptr) {
			return Error::Io;
		}
		const bool is_dir = (n->mode & kModeType) == kModeDir;
		if (is_dir) {
			// Not into itself or below itself.
			u64 up = to;
			for (unsigned steps = 0; up != kRootIno; steps++) {
				if (up == old.ino || steps > 4096) {
					return Error::BadValue;
				}
				std::string key, value;
				const KeyBuf prefix = node_key(up, kParent);
				if (!next(nodes(), prefix, true, key, value) || !starts(key, prefix)) {
					return Error::Io; // or a miss
				}
				up = be64_at(K(key), 9);
			}
		}
		if (at.found) {
			const Inode* victim = op.inode(at.ino);
			if (victim == nullptr) {
				return Error::Io;
			}
			if ((victim->mode & kModeType) == kModeDir) {
				if (!is_dir) {
					return Error::IsDir;
				}
				if (victim->size != 0) {
					return Error::NotEmpty;
				}
			} else if (is_dir) {
				return Error::NotDir;
			}
			if (const Error error = op.leave(to, *d2, at); error != Error::None) {
				return error;
			}
		} else if (!at.room) {
			return Error::Full;
		}
		erase(nodes(), K(old.key));
		erase(nodes(), node_key(from, kSequence, old.sequence));
		erase(nodes(), node_key(old.ino, kParent, from, old.sequence));
		d1->size--;
		d1->modified = now;
		op.changed(*d1);
		op.name(old.name, old.ino, -1);
		n->changed = now;
		op.enter(to, *d2, at, new_name, old.ino, old.type);
		op.finish();
		return Error::None;
	});
}

// A mapping has stored into the file: no call said so, and the commit that found it does.
Step Engine::stored(u64 ino)
{
	// Its mapping may have ended: then nobody else keeps room for what it has stored.
	std::vector<PageRun> runs;
	pages_.dirty_runs(ino, runs);
	if (read_only_) {
		return Step::fail(Error::ReadOnly);
	}
	if (!room(4, 0, true)) {
		return Step::fail(Error::Full);
	}
	const i64 now = clock_.now();
	return run([&] {
		Op op{*this, now, {}, {}, {}};
		Inode* n = op.inode(ino);
		if (n == nullptr) {
			return Error::NoEntry;
		}
		n->modified = now;
		op.changed(*n);
		op.finish();
		for (const PageRun& run : runs) {
			unplaced_ += dry_ ? 0 : run.blocks;
		}
		return Error::None;
	});
}

Step Engine::set_stat(u64 ino, const StatChange& change)
{
	if (read_only_) {
		return Step::fail(Error::ReadOnly);
	}
	if ((change.what & StatChange::Mode) != 0 && (change.mode & ~07777u) != 0) {
		return Step::fail(Error::BadValue);
	}
	if (!room(6, 0, false)) {
		return Step::fail(Error::Full);
	}
	const i64 now = clock_.now();
	return run([&] {
		Op op{*this, now, {}, {}, {}};
		Inode* n = op.inode(ino);
		if (n == nullptr) {
			return Error::NoEntry;
		}
		if ((change.what & StatChange::Mode) != 0) {
			n->mode = (n->mode & kModeType) | change.mode;
		}
		if ((change.what & StatChange::Uid) != 0) {
			n->uid = change.uid;
		}
		if ((change.what & StatChange::Gid) != 0) {
			n->gid = change.gid;
		}
		if ((change.what & StatChange::Modified) != 0) {
			n->modified = change.modified;
		}
		if ((change.what & StatChange::Created) != 0) {
			n->created = change.created;
		}
		if ((change.what & StatChange::Accessed) != 0) {
			n->accessed = change.accessed;
		}
		n->changed = now;
		op.finish();
		return Error::None;
	});
}

Step Engine::set_attr(u64 ino, std::string_view name, u32 type, Bytes value)
{
	return attr_write(ino, name, type, 0, value, true);
}

// A block of an attribute that is in extents; one that nobody wrote is zero. `used`: what may go
// from the blocks that were read when the operation is done.
Error Engine::attr_block(const KeyBuf& stream, u64 block, std::span<u8> out, std::vector<u64>& used)
{
	std::memset(out.data(), 0, out.size());
	u64 first = 0;
	Extent x{};
	std::string sums;
	if (!cover(stream, block, first, x, sums) || (x.flags & kExtentUnwritten) != 0) {
		return Error::None;
	}
	const u64 at = x.at + (block - first);
	Bytes data;
	const Error error = block_of(be64_at(stream.key(), 0), block, at,
	                             K(sums).data() + (block - first) * vol_.sb.sum_size(), data);
	if (!data.empty()) {
		std::memcpy(out.data(), data.data(), out.size());
		used.push_back(at);
	}
	return error;
}

Step Engine::attr_write(u64 ino, std::string_view name, u32 type, u64 offset, Bytes data,
                        bool truncate)
{
	if (read_only_) {
		return Step::fail(Error::ReadOnly);
	}
	if (!mounted_) {
		return Step::fail(Error::NotMounted);
	}
	if (name.empty() || name.size() > kNameMax || !unicode::utf8_valid(K(name)) ||
	    name.find('\0') != std::string_view::npos) {
		return Step::fail(Error::BadValue);
	}
	if (offset > kAttrMax || data.size() > kAttrMax - offset) {
		return Step::fail(Error::Full);
	}
	// What is there now.
	miss_ = failed_ = false;
	const u64 end = offset + data.size();
	u64 size = end;
	bool extents = false; // it is in extents and stays there
	std::string key, item, old_head, inside;
	u32 old_type = 0;
	u64 group = 0;
	bool found = false;
	std::vector<u64> used;
	const auto trouble = [&](Error error) {
		return failed_ || error == Error::Io ? Step::fail(Error::Io)
		       : miss_                       ? Step{Step::Miss, Error::None}
		                                     : Step::fail(error);
	};
	{
		Op op{*this, 0, {}, {}, {}};
		const Inode* n = op.inode(ino);
		if (n == nullptr) {
			return trouble(Error::NoEntry);
		}
		group = n->group;
		found = op.find_attr(ino, name, key, item);
		if (key.empty()) {
			return trouble(Error::Full);
		}
		if (found) {
			const AttrValue a = as<AttrValue>(item);
			old_type = a.type;
			old_head = op.attr_value(ino, key, item);
			if (!truncate) {
				size = std::max(size, a.size);
				extents = a.where == kAttrExtents;
				if (!extents) {
					inside = old_head;
				}
			}
		}
		if (miss_ || failed_) {
			return trouble(Error::None);
		}
	}
	const KeyBuf stream = attr_extents(ino, key);
	// The blocks that are written, if it is a long one: those of `data`, and all that there was
	// in the tree.
	struct Piece {
		u64 first = 0;
		std::vector<u8> bytes;
		std::vector<Run> places;
		std::string sums;
	};
	std::vector<Piece> pieces;
	std::string head; // what an index sees of the new value
	const bool is_long = size > kAttrChunksMax;
	u64 blocks = 0;
	if (!is_long) {
		inside.resize(size, '\0');
		if (!data.empty()) {
			std::memcpy(inside.data() + offset, data.data(), data.size());
		}
		head = inside;
	} else {
		const auto up = [](u64 bytes) { return (bytes + kBlock - 1) / kBlock; };
		const u64 from = data.empty() ? up(offset) : offset / kBlock,
		          to = data.empty() ? from : up(end), inner = up(inside.size());
		const auto piece = [&](u64 a, u64 b) {
			if (a < b) {
				pieces.push_back({.first = a,
				                  .bytes = std::vector<u8>((b - a) * kBlock),
				                  .places = {},
				                  .sums = {}});
				blocks += b - a;
			}
		};
		if (inner >= from) {
			piece(0, std::max(inner, to));
		} else {
			piece(0, inner);
			piece(from, to);
		}
		for (Piece& p : pieces) {
			const u64 a = p.first * kBlock, b = a + p.bytes.size();
			if (extents) { // the ends of what is written in part
				for (const u64 block : {from, to - 1}) {
					const u64 at = block * kBlock;
					if ((offset > at || end < at + kBlock) && at < size) {
						const Error error = attr_block(
						    stream, block, std::span(p.bytes).subspan(at - a, kBlock), used);
						if (error != Error::None) {
							return trouble(error);
						}
					}
				}
			}
			if (a < inside.size()) {
				std::memcpy(p.bytes.data(), inside.data() + a, std::min<u64>(inside.size(), b) - a);
			}
			if (const u64 lo = std::max(a, offset), hi = std::min(b, end); lo < hi) {
				std::memcpy(p.bytes.data() + (lo - a), data.data() + (lo - offset), hi - lo);
			}
		}
		if (miss_ || failed_) {
			return trouble(Error::None);
		}
		if (!pieces.empty() && pieces[0].first == 0) {
			head = S(Bytes(pieces[0].bytes).first(kAttrHead));
		} else {
			head = extents ? old_head : std::string(kAttrHead, '\0');
		}
	}
	if (!room(8 + (is_long ? 2 * (blocks / extent_blocks() + 2) : size / chunk()), blocks, false)) {
		return Step::fail(Error::Full);
	}
	const auto give_all_back = [&] {
		for (const Piece& p : pieces) {
			give_back(p.places);
		}
	};
	for (Piece& p : pieces) {
		const u64 n = p.bytes.size() / kBlock;
		u64 goal = group << vol_.sb.group_shift, first = 0;
		Extent x{};
		std::string sums;
		if (extents && p.first != 0 && cover(stream, p.first - 1, first, x, sums)) {
			goal = x.at + x.blocks;
		}
		if (miss_ || failed_ || !take(goal, n, extent_blocks(), ~std::size_t{0}, p.places)) {
			give_all_back();
			return miss_ || failed_ ? trouble(Error::None) : Step::fail(Error::Full);
		}
		for (u64 b = 0; b < n; b++) {
			u8 sum[kSumSize];
			sum_of(vol_.sb.checksum, Bytes(p.bytes).subspan(b * kBlock, kBlock), sum);
			p.sums.append(reinterpret_cast<const char*>(sum), vol_.sb.sum_size());
		}
	}
	const i64 now = clock_.now();
	const Step s = run([&] {
		Op op{*this, now, {}, {}, {}};
		Inode* n = op.inode(ino);
		if (n == nullptr) {
			return Error::NoEntry;
		}
		if (found) {
			if (n->links != 0) {
				op.attr_index(ino, std::string(name), old_type, old_head, false);
			}
			if (!extents) {
				op.drop_attr(ino, key, item);
			}
		}
		const bool here = size <= inline_attr_max(vol_.sb.node_size());
		const AttrValue a{.type = type,
		                  .name_length = u8(name.size()),
		                  .where = u8(is_long ? kAttrExtents
		                              : here  ? kAttrHere
		                                      : kAttrChunks),
		                  .zero = 0,
		                  .size = size};
		std::string made = raw(a);
		made += name;
		if (here) {
			made += inside;
		} else if (!is_long) {
			for (u32 number = 0; u64{number} * chunk() < size; number++) {
				const std::size_t at = std::size_t{number} * chunk();
				put(nodes(),
				    KeyBuf().be64(ino).u8v(kAttrChunk).bytes(K(key).subspan(9, 9)).be32(number),
				    K(inside).subspan(at, std::min<std::size_t>(chunk(), size - at)));
			}
		}
		for (const Piece& p : pieces) {
			u64 done = 0;
			for (const Run& r : p.places) {
				enter(stream, p.first + done,
				      {.at = r.at, .txn = owner_, .blocks = u32(r.blocks), .flags = 0},
				      K(p.sums).data() + done * vol_.sb.sum_size());
				done += r.blocks;
			}
		}
		put(nodes(), K(key), K(made));
		if (n->links != 0) {
			op.attr_index(ino, std::string(name), type, head, true);
		}
		n->flags |= kInodeAttrs;
		n->changed = now;
		op.finish();
		return Error::None;
	});
	if (!s.done()) {
		give_all_back();
		return s;
	}
	for (const Piece& p : pieces) {
		auto from = p.bytes.begin();
		u64 first = p.first;
		for (const Run& r : p.places) {
			const auto to = from + std::ptrdiff_t(r.blocks * kBlock);
			send_data(r.at, std::vector<u8>(from, to), stream, first);
			first += r.blocks;
			from = to;
		}
	}
	for (const u64 at : used) {
		data_.erase(at);
	}
	return s;
}

Step Engine::remove_attr(u64 ino, std::string_view name)
{
	if (read_only_) {
		return Step::fail(Error::ReadOnly);
	}
	if (!room(8, 0, true)) {
		return Step::fail(Error::Full);
	}
	const i64 now = clock_.now();
	return run([&] {
		Op op{*this, now, {}, {}, {}};
		Inode* n = op.inode(ino);
		if (n == nullptr) {
			return Error::NoEntry;
		}
		std::string key, item;
		if (!op.find_attr(ino, name, key, item)) {
			return Error::NoEntry;
		}
		if (n->links != 0) {
			const AttrValue a = as<AttrValue>(item);
			op.attr_index(ino, std::string(name), a.type, op.attr_value(ino, key, item), false);
		}
		op.drop_attr(ino, key, item);
		n->changed = now;
		op.finish();
		return Error::None;
	});
}

Step Engine::get_attr(u64 ino, std::string_view name, u32& type, std::string& value)
{
	u64 size = 0;
	std::size_t got = 0;
	const Step s = attr_read(ino, name, 0, {}, type, size, got);
	if (!s.done()) {
		return s;
	}
	std::string out(size, '\0');
	const Step all =
	    attr_read(ino, name, 0, {reinterpret_cast<u8*>(out.data()), out.size()}, type, size, got);
	if (all.done()) {
		value = std::move(out);
	}
	return all;
}

Step Engine::attr_read(u64 ino, std::string_view name, u64 offset, std::span<u8> out, u32& type,
                       u64& size, std::size_t& got)
{
	if (!mounted_) {
		return Step::fail(Error::NotMounted);
	}
	miss_ = failed_ = false;
	Op op{*this, 0, {}, {}, {}};
	std::string key, item, inside;
	std::vector<u64> used;
	const bool found = op.inode(ino) != nullptr && op.find_attr(ino, name, key, item);
	std::size_t length = 0;
	if (found) {
		const AttrValue a = as<AttrValue>(item);
		length = offset < a.size ? std::size_t(std::min<u64>(out.size(), a.size - offset)) : 0;
		if (length != 0 && a.where != kAttrExtents) {
			inside = op.attr_value(ino, key, item);
			if (inside.size() == a.size) {
				std::memcpy(out.data(), inside.data() + offset, length);
			} else if (!miss_) {
				failed_ = true;
			}
		} else if (length != 0) {
			// All are asked for before the first miss is answered.
			const KeyBuf stream = attr_extents(ino, key);
			const u64 end = offset + length;
			for (u64 b = offset / kBlock; b <= (end - 1) / kBlock; b++) {
				u8 block[kBlock];
				if (attr_block(stream, b, block, used) != Error::None) {
					failed_ = true;
				}
				const u64 from = std::max(offset, b * kBlock), to = std::min(end, (b + 1) * kBlock);
				std::memcpy(out.data() + (from - offset), block + (from - b * kBlock), to - from);
			}
		}
		type = a.type;
		size = a.size;
	}
	if (miss_ || failed_) {
		return failed_ ? Step::fail(Error::Io) : Step{Step::Miss, Error::None};
	}
	for (const u64 at : used) {
		data_.erase(at);
	}
	if (!found) {
		return Step::fail(Error::NoEntry);
	}
	got = length;
	return {};
}

Step Engine::list_attrs(u64 ino, std::vector<AttrInfo>& out)
{
	if (!mounted_) {
		return Step::fail(Error::NotMounted);
	}
	miss_ = failed_ = false;
	out.clear();
	const bool exists = get(nodes(), node_key(ino, kNode)) != nullptr;
	const KeyBuf prefix = node_key(ino, kAttr);
	std::string key, value;
	KeyBuf from = prefix;
	for (bool first = true; exists && next(nodes(), from, first, key, value); first = false) {
		if (!starts(key, prefix) || value.size() < sizeof(AttrValue)) {
			break;
		}
		const AttrValue a = as<AttrValue>(value);
		out.push_back(
		    {.name = value.substr(sizeof a, a.name_length), .type = a.type, .size = a.size});
		from = KeyBuf().bytes(K(key));
	}
	if (miss_ || failed_) {
		return failed_ ? Step::fail(Error::Io) : Step{Step::Miss, Error::None};
	}
	return exists ? Step{} : Step::fail(Error::NoEntry);
}

Step Engine::create_index(std::string_view name, u32 type)
{
	if (read_only_) {
		return Step::fail(Error::ReadOnly);
	}
	if (!mounted_) {
		return Step::fail(Error::NotMounted);
	}
	if (name.empty() || name.size() > kNameMax || !unicode::utf8_valid(K(name)) ||
	    name.find('\0') != std::string_view::npos || key_class(type) == KeyClass::None) {
		return Step::fail(Error::BadValue);
	}
	if (index(name) != nullptr) {
		return Step::fail(Error::Exists);
	}
	// Nodes that have the attribute already are entered in the background, from the first on.
	const u64 id = std::max<u64>(trees_.rbegin()->first + 1, kTreeFirstIndex + 4);
	trees_[id] = make_tree(id, type, std::string(name), 0, kRootBuilding);
	changed_any_ = true;
	ops_++;
	return {};
}

Step Engine::remove_index(std::string_view name)
{
	if (read_only_) {
		return Step::fail(Error::ReadOnly);
	}
	Tree* t = index(name);
	if (t == nullptr) {
		return Step::fail(Error::NoEntry);
	}
	if (t->id < kTreeFirstIndex + 4) {
		return Step::fail(Error::BadValue); // the four that every volume has
	}
	miss_ = failed_ = false;
	std::vector<Ref> all;
	if (!walk_all(*t, &all)) {
		return failed_ ? Step::fail(Error::Io) : Step{Step::Miss, Error::None};
	}
	for (const Ref& n : all) {
		dead_->push_back(n);
	}
	trees_.erase(t->id);
	changed_any_ = true;
	ops_++;
	return {};
}

Step Engine::index_next(std::string_view name, Bytes after, std::string& key, bool& end,
                        const std::function<bool(std::string_view)>& wanted)
{
	Tree* t = index(name);
	if (t == nullptr) {
		return Step::fail(Error::NoEntry);
	}
	miss_ = failed_ = false;
	Node* n = nullptr;
	std::size_t at = 0;
	bool more = seek(*t, after, false, n, at);
	while (more && wanted && !wanted(n->e[at].key)) {
		if (++at == n->e.size()) {
			more = seek(*t, K(n->e[at - 1].key), false, n, at);
		}
	}
	if (more) {
		key = n->e[at].key;
	}
	if (miss_ || failed_) {
		return failed_ ? Step::fail(Error::Io) : Step{Step::Miss, Error::None};
	}
	end = !more;
	return {};
}

} // namespace kaos::kfs
