// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// One operation's view of the trees (LLD-06.4 §4.2), for the files that have operations.
#pragma once

#include "internal.hpp"

#include <algorithm>

namespace kaos::kfs {

struct Name {
	bool found = false;
	std::string key; // of the NAME item, or where a new one goes
	u64 ino = 0, sequence = 0;
	u8 type = 0;
	std::string name;
	bool room = true;
};

inline std::string normal(const unicode::Tables& t, std::string_view name)
{
	u8 out[kNameMax * 3 + 3];
	const unicode::Result r = unicode::nfc(t, K(name), out, false);
	return {reinterpret_cast<const char*>(out), r.size};
}

inline u8 type_of(u32 mode)
{
	const u32 type = mode & kModeType;
	return type == kModeDir    ? kDtDir
	       : type == kModeLink ? kDtLink
	       : type == kModeFile ? kDtFile
	                           : 0;
}

// The inodes of one operation: read once, changed in memory, written at the end with what the
// built-in indexes need. So an operation may touch a node twice and still reads before it writes.
struct Op {
	Engine& e;
	i64 now;
	std::map<u64, Inode> was, is;
	std::map<std::string, i64> names;

	Inode* inode(u64 ino)
	{
		if (const auto it = is.find(ino); it != is.end()) {
			return &it->second;
		}
		const std::string* s = e.get(e.nodes(), node_key(ino, kNode));
		if (s == nullptr) {
			return nullptr;
		}
		was[ino] = as<Inode>(*s);
		return &(is[ino] = was[ino]);
	}
	Inode* make(u64 ino) { return &is[ino]; }
	void changed(Inode& n) const
	{
		n.changed = now;
		const u64 floor = e.vol_.sb.mounts << 32;
		n.data_version = std::max(n.data_version + 1, floor);
	}
	// The `name` index counts the names of a node that fold to one value.
	void name(std::string_view name, u64 ino, int delta)
	{
		u8 key[kKeyMax];
		const std::size_t n = encode_index_key(kTypeString, K(name), ino, *e.vol_.tables, key);
		names[std::string(reinterpret_cast<const char*>(key), n)] += delta;
	}
	Error dir(u64 ino, Inode*& out)
	{
		out = inode(ino);
		if (out == nullptr || out->links == 0) {
			return Error::NoEntry;
		}
		return (out->mode & kModeType) == kModeDir ? Error::None : Error::NotDir;
	}
	Name find(u64 dir, std::string_view name) const
	{
		Name out;
		const std::string want = normal(*e.vol_.tables, name);
		const u64 hash = xxh3_64(K(want), e.vol_.sb.secret);
		const KeyBuf prefix = node_key(dir, kName, hash);
		bool used[256] = {};
		std::string key, value;
		KeyBuf from = prefix;
		for (bool first = true; e.next(e.nodes(), from, first, key, value); first = false) {
			if (!starts(key, prefix) || key.size() != 18 || value.size() <= kNameValueSize) {
				break;
			}
			used[u8(key[17])] = true;
			const std::string stored = value.substr(kNameValueSize);
			if (normal(*e.vol_.tables, stored) == want) {
				out.found = true;
				out.key = key;
				out.ino = as<u64>(value);
				out.sequence = as<u64>(value, 8);
				out.type = u8(value[16]);
				out.name = stored;
				return out;
			}
			from = KeyBuf().bytes(K(key));
		}
		const auto n = std::find(used, used + 256, false) - used;
		out.room = n < 256;
		out.key = S(hashed_key(dir, kName, hash, u8(n)));
		return out;
	}
	void enter(u64 dir, Inode& d, const Name& at, std::string_view name, u64 ino, u8 type)
	{
		const u64 sequence = std::max<u64>(d.next_sequence, 1);
		d.next_sequence = sequence + 1;
		d.size++;
		d.modified = now;
		changed(d);
		std::string value = raw(ino) + raw(sequence);
		value.push_back(char(type));
		value += name;
		e.put(e.nodes(), K(at.key), K(value));
		std::string by_sequence = raw(ino);
		by_sequence.push_back(char(type));
		by_sequence += name;
		e.put(e.nodes(), node_key(dir, kSequence, sequence), K(by_sequence));
		e.put(e.nodes(), node_key(ino, kParent, dir, sequence), {});
		this->name(name, ino, +1);
	}
	// The entry goes; the node with it, if that was its last name: into Orphans, out of the
	// indexes.
	Error leave(u64 dir, Inode& d, const Name& at)
	{
		Inode* n = inode(at.ino);
		if (n == nullptr) {
			return Error::Io;
		}
		e.erase(e.nodes(), K(at.key));
		e.erase(e.nodes(), node_key(dir, kSequence, at.sequence));
		e.erase(e.nodes(), node_key(at.ino, kParent, dir, at.sequence));
		d.size--;
		d.modified = now;
		changed(d);
		n->links--;
		n->changed = now;
#if !defined(KAOS_KFS_FLAW_INDEX_LATE)
		name(at.name, at.ino, -1);
#endif
		if (n->links == 0) {
			attr_indexes(at.ino, false);
#if !defined(KAOS_KFS_FLAW_ORPHAN_LOST)
			e.put(e.trees_[kTreeOrphans], root_key(at.ino), {});
			if (!e.dry_) {
				e.orphans_.insert(at.ino);
			}
#endif
		}
		return Error::None;
	}
	// The value of an attribute, from its item or its chunks; of a longer one its first block,
	// which is more than an index looks at.
	std::string attr_value(u64 ino, const std::string& key, const std::string& item) const
	{
		const AttrValue a = as<AttrValue>(item);
		if (a.where == kAttrHere) {
			return item.substr(sizeof a + a.name_length);
		}
		if (a.where == kAttrExtents) {
			std::string head(kAttrHead, '\0');
			std::vector<u64> used;
			if (e.attr_block(attr_extents(ino, key), 0,
			                 {reinterpret_cast<u8*>(head.data()), head.size()},
			                 used) != Error::None) {
				e.failed_ = true;
			}
			return head;
		}
		std::string out;
		for (u32 number = 0; out.size() < a.size; number++) {
			KeyBuf chunk =
			    KeyBuf().be64(ino).u8v(kAttrChunk).bytes(K(key).subspan(9, 9)).be32(number);
			const std::string* part = e.get(e.nodes(), chunk);
			if (part == nullptr) {
				break;
			}
			out += *part;
		}
		return out;
	}
	// Where an attribute is in the index of its name, if there is one that takes its type.
	void attr_index(u64 ino, const std::string& name, u32 type, const std::string& value, bool add)
	{
		Tree* index = e.index(name);
		if (index == nullptr || index->id < kTreeFirstIndex + 4 ||
		    key_class(index->type) != key_class(type)) {
			return;
		}
#if defined(KAOS_KFS_FLAW_BUILD_BLIND)
		if (index->state == kRootBuilding && ino < index->cursor) {
			return; // the control: a change of what is entered already is not
		}
#endif
		u8 key[kKeyMax];
		const std::size_t n = encode_index_key(type, K(value), ino, *e.vol_.tables, key);
		if (n == 0) {
			return;
		}
		if (add) {
			e.put(*index, {key, n}, {});
		} else {
			e.erase(*index, {key, n});
		}
	}
	void attr_indexes(u64 ino, bool add)
	{
		const KeyBuf prefix = node_key(ino, kAttr);
		std::string key, value;
		KeyBuf from = prefix;
		for (bool first = true; e.next(e.nodes(), from, first, key, value); first = false) {
			if (!starts(key, prefix) || value.size() < sizeof(AttrValue)) {
				break;
			}
			const AttrValue a = as<AttrValue>(value);
			const std::string name = value.substr(sizeof a, a.name_length);
			if (e.index(name) != nullptr) {
				attr_index(ino, name, a.type, attr_value(ino, key, value), add);
			}
			from = KeyBuf().bytes(K(key));
		}
	}
	bool find_attr(u64 ino, std::string_view name, std::string& key, std::string& item) const
	{
		const u64 hash = attr_hash(e.vol_.sb.secret, K(name));
		const KeyBuf prefix = node_key(ino, kAttr, hash);
		bool used[256] = {};
		KeyBuf from = prefix;
		for (bool first = true; e.next(e.nodes(), from, first, key, item); first = false) {
			if (!starts(key, prefix) || key.size() != 18 || item.size() < sizeof(AttrValue)) {
				break;
			}
			used[u8(key[17])] = true;
			const AttrValue a = as<AttrValue>(item);
			if (item.compare(sizeof a, a.name_length, name) == 0) {
				return true;
			}
			from = KeyBuf().bytes(K(key));
		}
		const auto n = std::find(used, used + 256, false) - used;
		key = n < 256 ? S(hashed_key(ino, kAttr, hash, u8(n))) : std::string();
		item.clear();
		return false;
	}
	void drop_attr(u64 ino, const std::string& key, const std::string& item) const
	{
		const AttrValue a = as<AttrValue>(item);
		if (a.where == kAttrChunks) {
			for (u32 number = 0; u64{number} * e.chunk() < a.size; number++) {
				e.erase(
				    e.nodes(),
				    KeyBuf().be64(ino).u8v(kAttrChunk).bytes(K(key).subspan(9, 9)).be32(number));
			}
		}
		if (a.where == kAttrExtents) {
			Engine::Extents change;
			(void)e.cut(attr_extents(ino, key), 0, ~std::size_t{0}, change);
		}
		e.erase(e.nodes(), K(key));
	}
	// Everything that was changed goes into the trees.
	void finish()
	{
		for (auto& [ino, n] : is) {
			const auto old = was.find(ino);
			const bool had = old != was.end();
			if (had && std::memcmp(&old->second, &n, sizeof n) == 0) {
				continue;
			}
			n.txn = e.owner_;
			e.put(e.nodes(), node_key(ino, kNode), K(raw(n)));
			const bool before = had && old->second.links != 0, after = n.links != 0;
			const auto index = [&](u64 tree, i64 Inode::* field) {
				const i64 o = had ? old->second.*field : 0, v = n.*field;
				if (before && (!after || o != v)) {
					e.erase(e.trees_[tree], K(number_key(o, ino)));
				}
				if (after && (!before || o != v)) {
					e.put(e.trees_[tree], K(number_key(v, ino)), {});
				}
			};
			index(kTreeModified, &Inode::modified);
			index(kTreeCreated, &Inode::created);
			const i64 o = had ? i64(old->second.size) : 0, v = i64(n.size);
			if (before && (!after || o != v)) {
				e.erase(e.trees_[kTreeSize], K(number_key(o, ino)));
			}
			if (after && (!before || o != v)) {
				e.put(e.trees_[kTreeSize], K(number_key(v, ino)), {});
			}
			if (!e.dry_) {
				e.changed_.insert(ino);
			}
		}
		for (const auto& [key, delta] : names) {
			if (delta == 0) {
				continue;
			}
			const std::string* old = e.get(e.trees_[kTreeName], K(key));
			const i64 count = (old != nullptr ? i64{as<u32>(*old)} : 0) + delta;
			if (count <= 0) {
				e.erase(e.trees_[kTreeName], K(key));
			} else {
				e.put(e.trees_[kTreeName], K(key), K(raw(u32(count))));
			}
		}
	}
};

// An operation, twice (see above). `puts`: about how many items it changes; `data`: blocks of
// file contents that it adds; `freeing`: it may use the reserve.
template <class F> Step Engine::run(F&& f, bool counted)
{
	if (!mounted_ && !formatting_) {
		return Step::fail(Error::NotMounted);
	}
	miss_ = failed_ = false;
	dry_ = true;
	Error error = f();
	dry_ = false;
	if (miss_ && !failed_) {
		return {Step::Miss, Error::None};
	}
	if (failed_) {
		return Step::fail(Error::Io);
	}
	if (error != Error::None) {
		return Step::fail(error);
	}
	error = f();
	if (miss_ || failed_ || error != Error::None) {
		give_up("an operation did not do the second time what it did the first");
		return Step::fail(Error::Io);
	}
	changed_any_ = true;
	if (counted) {
		ops_++;
	}
	return {};
}

} // namespace kaos::kfs
