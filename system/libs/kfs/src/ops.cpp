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
	const std::string* entry = nullptr;
	if (next(nodes(), from, first, key, value) && starts(key, prefix)) {
		dir = be64_at(K(key), 9);
		sequence = be64_at(K(key), 17);
		entry = get(nodes(), node_key(dir, kSequence, sequence));
	}
	if (miss_ || failed_) {
		return failed_ ? Step::fail(Error::Io) : Step{Step::Miss, Error::None};
	}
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
		n.links = 1;
		n.size = text.size();
		n.created = n.modified = n.changed = n.accessed = now;
		n.data_version = vol_.sb.mounts << 32;
		n.next_sequence = 1;
		n.flags = text.empty() ? 0 : kInodeInline;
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
	if (read_only_) {
		return Step::fail(Error::ReadOnly);
	}
	if (name.empty() || name.size() > kNameMax || !unicode::utf8_valid(K(name)) ||
	    name.find('\0') != std::string_view::npos) {
		return Step::fail(Error::BadValue);
	}
	if (value.size() > kAttrMax) {
		return Step::fail(Error::Unsupported); // attributes in extents: not yet
	}
	if (!room(8 + value.size() / chunk(), 0, false)) {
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
		if (op.find_attr(ino, name, key, item)) {
			if (n->links != 0) {
				const AttrValue a = as<AttrValue>(item);
				op.attr_index(ino, std::string(name), a.type, op.attr_value(ino, key, item), false);
			}
			op.drop_attr(ino, key, item);
		} else if (key.empty()) {
			return Error::Full;
		}
		const bool here = value.size() <= inline_attr_max(vol_.sb.node_size());
		const AttrValue a{.type = type,
		                  .name_length = u8(name.size()),
		                  .where = u8(here ? kAttrHere : kAttrChunks),
		                  .zero = 0,
		                  .size = value.size()};
		std::string made = raw(a);
		made += name;
		if (here) {
			made += S(value);
		} else {
			for (u32 number = 0; u64{number} * chunk() < value.size(); number++) {
				const std::size_t at = std::size_t{number} * chunk();
				put(nodes(),
				    KeyBuf().be64(ino).u8v(kAttrChunk).bytes(K(key).subspan(9, 9)).be32(number),
				    value.subspan(at, std::min(chunk(), value.size() - at)));
			}
		}
		put(nodes(), K(key), K(made));
		if (n->links != 0) {
			op.attr_index(ino, std::string(name), type, S(value), true);
		}
		n->flags |= kInodeAttrs;
		n->changed = now;
		op.finish();
		return Error::None;
	});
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
	if (!mounted_) {
		return Step::fail(Error::NotMounted);
	}
	miss_ = failed_ = false;
	Op op{*this, 0, {}, {}, {}};
	std::string key, item;
	const bool exists = op.inode(ino) != nullptr;
	const bool found = exists && op.find_attr(ino, name, key, item);
	std::string out;
	if (found) {
		out = op.attr_value(ino, key, item);
	}
	if (miss_ || failed_) {
		return failed_ ? Step::fail(Error::Io) : Step{Step::Miss, Error::None};
	}
	if (!found) {
		return Step::fail(Error::NoEntry);
	}
	type = as<AttrValue>(item).type;
	value = std::move(out);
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

Step Engine::index_next(std::string_view name, Bytes after, std::string& key, bool& end)
{
	Tree* t = index(name);
	if (t == nullptr) {
		return Step::fail(Error::NoEntry);
	}
	miss_ = failed_ = false;
	std::string value;
	const bool more = next(*t, after, false, key, value);
	if (miss_ || failed_) {
		return failed_ ? Step::fail(Error::Io) : Step{Step::Miss, Error::None};
	}
	end = !more;
	return {};
}

} // namespace kaos::kfs
