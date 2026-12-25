// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-06.4 §4.13. One pass over all trees with LLD-06.3 §4.1's checks, one byte for each block,
// and then the comparisons: each block used once; names, sequences and parents agree; sizes and
// counts; each index has exactly the entries that the nodes give.
#include "internal.hpp"

#include <algorithm>
#include <kaos/kfs/check.hpp>

namespace kaos::kfs {

namespace {

enum : u8 { kUnknown, kSlot, kTreeNode, kData, kFree };

struct Checker {
	const ReadAt& read;
	u64 bytes;
	CheckOptions options;
	CheckReport report;
	Volume vol{};
	std::vector<u8> map;
	bool broken = false; // a node could not be read: what follows from it is not reported

	struct Named {
		u64 dir = 0, sequence = 0, ino = 0;
		u8 type = 0;
		std::string name;
	};
	struct AttrSeen {
		u64 ino = 0;
		AttrValue a{};
		std::string name, value;
		u32 chunks = 0;
		u64 end = 0; // of its extents, in blocks
	};
	struct Files {
		u64 blocks = 0, extents = 0, end = 0;
		bool has_inline = false;
		u64 inline_size = 0;
	};
	std::map<u64, Inode> inodes;
	std::vector<Named> names;
	std::map<std::pair<u64, u64>, Named> sequences;
	std::set<std::pair<u64, std::pair<u64, u64>>> parents; // ino, (dir, sequence)
	std::map<std::string, AttrSeen> attrs;                 // by ino, hash, n
	std::map<u64, Files> files;

	Checker(const ReadAt& r, u64 b, const CheckOptions& o) : read(r), bytes(b), options(o) {}

	void problem(const std::string& text)
	{
		if (report.problems.size() < 200) {
			report.problems.push_back(text);
		}
	}
	void mark(u64 at, u64 count, u8 what, const char* who)
	{
		for (u64 b = at; b < at + count; b++) {
			if (b >= map.size()) {
				problem(std::string(who) + ": block " + std::to_string(b) +
				        " is outside of the volume");
				return;
			}
			if (map[b] != kUnknown) {
				problem(std::string(who) + ": block " + std::to_string(b) + " is used twice");
				return;
			}
			map[b] = what;
		}
	}
	bool node(const Pointer& p, u64 tree, Key low, Key high, std::vector<u8>& out)
	{
		out.resize(vol.sb.node_size());
		bool good = false;
		for (unsigned c = 0; c < vol.sb.copies; c++) {
			std::vector<u8> bytes_(vol.sb.node_size());
			u8 sum[kSumSize];
			bool ok = read(p.at[c] * kBlock, bytes_);
			if (ok) {
				sum_of(vol.sb.checksum, bytes_, sum);
				ok = std::memcmp(sum, p.sum, kSumSize) == 0 &&
				     check_node(bytes_, p, vol, tree, low, high) == Damage::None;
			}
			if (ok && !good) {
				out = bytes_;
				good = true;
			} else if (!ok) {
				problem("tree " + std::to_string(tree) + ": copy " + std::to_string(c) +
				        " of the node at block " + std::to_string(p.at[0]) + " is bad");
			}
		}
		return good;
	}
	template <class F> u64 walk(u64 tree, const Pointer& p, Key low, Key high, F&& item)
	{
		if (p.null()) {
			return 0;
		}
		std::vector<u8> bytes_;
		if (!node(p, tree, low, high, bytes_)) {
			broken = true;
			return 0;
		}
		report.tree_nodes++;
		for (unsigned c = 0; c < vol.sb.copies; c++) {
			mark(p.at[c], vol.sb.node_blocks(), kTreeNode, "a node");
			if (options.uses != nullptr) {
				options.uses->push_back({.at = p.at[c],
				                         .blocks = vol.sb.node_blocks(),
				                         .tree = tree,
				                         .copy = c,
				                         .node = p.at[0]});
			}
		}
		const NodeView v(bytes_);
		u64 count = 0;
		for (unsigned i = 0; i < v.count(); i++) {
			if (v.level() != 0) {
				const std::string next = i + 1 < v.count() ? S(v.key(i + 1)) : S(high);
				count += walk(tree, v.child(i), v.key(i), K(next), item);
			} else {
				item(S(v.key(i)), S(v.value(i)));
				count++;
			}
		}
		return count;
	}

	void extent(u64 ino, u64 first, const std::string& value, bool of_file)
	{
		const Extent x = as<Extent>(value);
		mark(x.at, x.blocks, kData, "an extent");
		report.data_blocks += x.blocks;
		if (options.uses != nullptr) {
			options.uses->push_back({.at = x.at,
			                         .blocks = x.blocks,
			                         .ino = ino,
			                         .first = first,
			                         .written = of_file && (x.flags & kExtentUnwritten) == 0});
		}
		if (of_file) {
			Files& f = files[ino];
			if (first < f.end) {
				problem("node " + std::to_string(ino) + ": two extents have block " +
				        std::to_string(first));
			}
			f.end = first + x.blocks;
			f.blocks += x.blocks;
			f.extents++;
		}
		if (options.data && (x.flags & kExtentUnwritten) == 0) {
			const std::size_t size = vol.sb.sum_size();
			std::vector<u8> block(kBlock);
			for (u32 i = 0; i < x.blocks; i++) {
				u8 sum[kSumSize];
				bool ok = read((x.at + i) * kBlock, block);
				if (ok) {
					sum_of(vol.sb.checksum, block, sum);
					ok = std::memcmp(sum, value.data() + sizeof(Extent) + i * size, size) == 0;
				}
				if (!ok) {
					problem("node " + std::to_string(ino) + ": block " + std::to_string(first + i) +
					        (of_file ? " of its data is bad" : " of an attribute is bad"));
				}
			}
		}
	}

	void node_item(const std::string& key, const std::string& value)
	{
		const u64 ino = be64_at(K(key), 0);
		switch (key[8]) {
		case kNode:
			inodes[ino] = as<Inode>(value);
			break;
		case kInline:
			files[ino].has_inline = true;
			files[ino].inline_size = value.size();
			break;
		case kParent:
			parents.insert({ino, {be64_at(K(key), 9), be64_at(K(key), 17)}});
			break;
		case kName:
			names.push_back({ino, as<u64>(value, 8), as<u64>(value), u8(value[16]),
			                 value.substr(kNameValueSize)});
			break;
		case kSequence:
			sequences[{ino, be64_at(K(key), 9)}] = {ino, be64_at(K(key), 9), as<u64>(value),
			                                        u8(value[8]), value.substr(kSequenceValueSize)};
			break;
		case kExtent:
			extent(ino, be64_at(K(key), 9), value, true);
			break;
		case kAttr: {
			const AttrValue a = as<AttrValue>(value);
			AttrSeen& seen = attrs[key.substr(0, 8) + key.substr(9)];
			seen = {ino, a, value.substr(sizeof a, a.name_length), {}, 0, 0};
			if (a.where == kAttrHere) {
				seen.value = value.substr(sizeof a + a.name_length);
			}
			break;
		}
		case kAttrChunk: {
			const auto it = attrs.find(key.substr(0, 8) + key.substr(9, 9));
			if (it == attrs.end() || it->second.a.where != kAttrChunks ||
			    be32_at(K(key), 18) != it->second.chunks) {
				problem("node " + std::to_string(ino) +
				        ": a chunk of an attribute without its place");
			} else {
				it->second.value += value;
				it->second.chunks++;
			}
			break;
		}
		case kAttrExtent: {
			const u64 first = be64_at(K(key), 18);
			const Extent x = as<Extent>(value);
			extent(ino, first, value, false);
			const auto it = attrs.find(key.substr(0, 8) + key.substr(9, 9));
			if (it == attrs.end() || it->second.a.where != kAttrExtents || first < it->second.end ||
			    first + x.blocks > (it->second.a.size + kBlock - 1) / kBlock) {
				problem("node " + std::to_string(ino) +
				        ": an extent of an attribute without its place");
				break;
			}
			it->second.end = first + x.blocks;
			if (first == 0 && (x.flags & kExtentUnwritten) == 0) { // what an index sees of it
				std::vector<u8> block(kBlock);
				if (read(x.at * kBlock, block)) {
					it->second.value = S(block);
				}
			}
			break;
		}
		default:
			break;
		}
	}

	bool try_super(const Superblock& sb)
	{
		vol.sb = sb;
		vol.tables = unicode::tables(sb.unicode);
		map.assign(sb.blocks, kUnknown);
		broken = false;
		report.problems.clear();
		report.tree_nodes = report.data_blocks = 0;
		inodes.clear();
		names.clear();
		sequences.clear();
		parents.clear();
		attrs.clear();
		files.clear();
		for (unsigned s = 0; s < 4; s++) {
			mark(slot_place(sb.blocks * kBlock, s) / kBlock, kSlotBytes / kBlock, kSlot, "a slot");
		}
		if (sb.spare.blocks != 0) {
			mark(sb.spare.at, sb.spare.blocks, kTreeNode, "the spare run");
		}
		// Root: the trees.
		struct Seen {
			Root root{};
			bool has = false;
			u32 type = 0;
			std::string name;
		};
		std::map<u64, Seen> trees;
		walk(kTreeRoot, sb.root, {}, {}, [&](const std::string& key, const std::string& value) {
			Seen& t = trees[be64_at(K(key), 0)];
			if (key.size() == 8) {
				t.root = as<Root>(value);
				t.has = true;
			} else {
				t.type = as<IndexInfo>(value).type;
				t.name = value.substr(sizeof(IndexInfo));
			}
		});
		if (broken) {
			return false;
		}
		for (const u64 id : {u64{kTreeNodes}, u64{kTreeSpace}, u64{kTreeOrphans}, kTreeName,
		                     kTreeSize, kTreeModified, kTreeCreated}) {
			if (!trees[id].has) {
				problem("tree " + std::to_string(id) + " is missing");
				return true;
			}
		}
		std::map<u64, std::map<std::string, std::string>> index;
		std::set<u64> orphans;
		std::vector<Run> runs;
		std::map<u32, GroupSummary> summaries;
		for (const auto& [id, t] : trees) {
			if (!t.has) {
				problem("tree " + std::to_string(id) + " has a description and no root");
				continue;
			}
			const u64 count = walk(
			    id, t.root.pointer, {}, {}, [&](const std::string& key, const std::string& value) {
				    if (id == kTreeNodes) {
					    node_item(key, value);
				    } else if (id == kTreeSpace) {
					    if (key[0] == 0) {
						    summaries[be32_at(K(key), 1)] = as<GroupSummary>(value);
					    } else {
						    runs.push_back({.at = be64_at(K(key), 1), .blocks = as<u64>(value)});
					    }
				    } else if (id == kTreeOrphans) {
					    orphans.insert(be64_at(K(key), 0));
				    } else {
					    index[id][key] = value;
				    }
			    });
			if (!broken && count != t.root.items) {
				problem("tree " + std::to_string(id) + " has " + std::to_string(count) +
				        " items and says " + std::to_string(t.root.items));
			}
		}
		if (broken) {
			return false;
		}
		// 1. Each block once.
		std::map<u32, GroupSummary> real;
		u64 free = 0, before = 0;
		for (const Run& r : runs) {
			const u32 group = u32(r.at >> sb.group_shift);
			if (((r.at + r.blocks - 1) >> sb.group_shift) != group) {
				problem("the free run at " + std::to_string(r.at) + " crosses into another group");
			}
			if (r.at == before && (r.at & ((u64{1} << sb.group_shift) - 1)) != 0) {
				problem("two free runs touch at " + std::to_string(r.at));
			}
			before = r.at + r.blocks;
			mark(r.at, r.blocks, kFree, "a free run");
			free += r.blocks;
			real[group].free += r.blocks;
			real[group].longest = std::max(real[group].longest, r.blocks);
		}
		for (u64 b = 0; b < map.size(); b++) {
			if (map[b] == kUnknown) {
				problem("block " + std::to_string(b) + " is lost: neither used nor free");
				break;
			}
		}
		for (const auto& [group, s] : summaries) {
			if (s.free != real[group].free || s.longest < real[group].longest) {
				problem("the summary of group " + std::to_string(group) + " is wrong");
			}
		}
		for (const auto& [group, s] : real) {
			if (!summaries.contains(group)) {
				problem("group " + std::to_string(group) + " has no summary");
			}
		}
		if (free != sb.free) {
			problem("the superblock says " + std::to_string(sb.free) + " free blocks; there are " +
			        std::to_string(free));
		}
		report.free_blocks = free;
		// 2. Names, sequences, parents.
		std::map<u64, u64> entries, links, parent_of;
		std::map<std::string, i64> name_keys;
		for (const Named& n : names) {
			const auto s = sequences.find({n.dir, n.sequence});
			if (s == sequences.end() || s->second.ino != n.ino || s->second.name != n.name ||
			    s->second.type != n.type) {
				problem("the name '" + n.name + "' in " + std::to_string(n.dir) +
				        " has no sequence");
			}
			if (!parents.contains({n.ino, {n.dir, n.sequence}})) {
				problem("node " + std::to_string(n.ino) + " does not know its name '" + n.name +
				        "'");
			}
			const auto target = inodes.find(n.ino);
			if (target == inodes.end()) {
				problem("the name '" + n.name + "' leads to no node");
			} else {
				const u32 type = target->second.mode & kModeType;
				const u8 want = type == kModeDir ? kDtDir : type == kModeLink ? kDtLink : kDtFile;
				if (want != n.type) {
					problem("the name '" + n.name + "' has the wrong type");
				}
			}
			entries[n.dir]++;
			links[n.ino]++;
			parent_of[n.ino] = n.dir;
			if (vol.tables != nullptr) {
				u8 key[kKeyMax];
				const std::size_t size =
				    encode_index_key(kTypeString, K(n.name), n.ino, *vol.tables, key);
				name_keys[std::string(reinterpret_cast<const char*>(key), size)]++;
			}
		}
		if (sequences.size() != names.size() || parents.size() != names.size()) {
			problem("names, sequences and parents are not the same number");
		}
		// 3. Sizes and counts.
		u64 highest = 1;
		std::map<u64, std::set<std::string>> numbers; // tree: expected keys
		for (const auto& [ino, n] : inodes) {
			highest = std::max(highest, ino);
			const std::string who = "node " + std::to_string(ino);
			const u32 type = n.mode & kModeType;
			const u64 want_links = ino == kRootIno ? 1 : links[ino];
			if (n.links != want_links) {
				problem(who + " says " + std::to_string(n.links) + " links and has " +
				        std::to_string(links[ino]));
			}
			const bool cut = (n.flags & kInodeCut) != 0; // a truncation that is not done
			if ((n.links == 0 || cut) != orphans.contains(ino)) {
				problem(who + (n.links == 0 ? " has no name and is no orphan"
				               : cut        ? " was cut shorter and nobody will do the rest"
				                            : " is an orphan with a name"));
			}
			const Files f = files.contains(ino) ? files[ino] : Files{};
			if (type == kModeDir) {
				if (n.size != entries[ino]) {
					problem(who + " says " + std::to_string(n.size) + " entries and has " +
					        std::to_string(entries[ino]));
				}
				// From every directory one gets to the root.
				u64 up = ino;
				for (unsigned steps = 0; up != kRootIno && n.links != 0; steps++) {
					if (!parent_of.contains(up) || steps > 100000) {
						problem(who + " does not lead to the root");
						break;
					}
					up = parent_of[up];
				}
			} else {
				const bool is_inline = (n.flags & kInodeInline) != 0;
				if (is_inline != f.has_inline || (is_inline && f.inline_size != n.size)) {
					problem(who + ": its contents in the tree are not what it says");
				}
				if (is_inline && f.extents != 0) {
					problem(who + " has its contents twice");
				}
				if (f.end > (n.size + kBlock - 1) / kBlock &&
				    (n.flags & (kInodePreallocated | kInodeCut)) == 0) {
					problem(who + " has blocks behind its end");
				}
			}
			if (n.allocated != f.blocks || n.extents != f.extents) {
				problem(who + " says " + std::to_string(n.allocated) + " blocks in " +
				        std::to_string(n.extents) + " extents and has " + std::to_string(f.blocks) +
				        " in " + std::to_string(f.extents));
			}
			if (n.links != 0) {
				numbers[kTreeSize].insert(number_key(i64(n.size), ino));
				numbers[kTreeModified].insert(number_key(n.modified, ino));
				numbers[kTreeCreated].insert(number_key(n.created, ino));
			}
		}
		for (const auto& [ino, count] : links) {
			if (!inodes.contains(ino)) {
				problem("node " + std::to_string(ino) + " has names and is not there");
			}
		}
		for (const auto& [ino, f] : files) {
			if (!inodes.contains(ino)) {
				problem("node " + std::to_string(ino) + " has contents and is not there");
			}
		}
		if (inodes.size() != sb.nodes) {
			problem("the superblock says " + std::to_string(sb.nodes) + " nodes; there are " +
			        std::to_string(inodes.size()));
		}
		if (trees[kTreeNodes].root.cursor <= highest) {
			problem("the next node number is not above the highest");
		}
		report.nodes = inodes.size();
		// 4. The indexes.
		for (const auto& [key, a] : attrs) {
			if (!inodes.contains(a.ino)) {
				problem("node " + std::to_string(a.ino) + " has attributes and is not there");
				continue;
			}
			if (a.a.where != kAttrExtents && a.value.size() != a.a.size &&
			    inodes[a.ino].links != 0) { // one that is being buried loses its end first
				problem("node " + std::to_string(a.ino) + ": the attribute '" + a.name +
				        "' is not whole");
			}
			for (const auto& [id, t] : trees) {
				if (id >= kTreeFirstIndex + 4 && t.name == a.name && vol.tables != nullptr &&
				    key_class(t.type) == key_class(a.a.type) && inodes[a.ino].links != 0) {
					u8 out[kKeyMax];
					const std::size_t size =
					    encode_index_key(a.a.type, K(a.value), a.ino, *vol.tables, out);
					if (size != 0) {
						numbers[id].insert(std::string(reinterpret_cast<const char*>(out), size));
					}
				}
			}
		}
		for (const auto& [id, t] : trees) {
			if (id < kTreeFirstIndex) {
				continue;
			}
			const std::string which = "the index '" + t.name + "'";
			const auto& have = index[id];
			if (id == kTreeName) {
				for (const auto& [key, count] : name_keys) {
					const auto it = have.find(key);
					if (it == have.end() || as<u32>(it->second) != count) {
						problem(which + " lacks a name, or counts it wrong");
					}
				}
				if (vol.tables != nullptr && have.size() != name_keys.size()) {
					problem(which + " has an entry for a name that is gone");
				}
				continue;
			}
			const auto& want = numbers[id];
			for (const auto& [key, value] : have) {
				if (!want.contains(key)) {
					problem(which + " has an entry that no node gives");
				}
			}
			if (t.root.state == kRootReady && have.size() < want.size()) {
				problem(which + " lacks an entry");
			}
		}
		return true;
	}
};

} // namespace

CheckReport check_volume(const ReadAt& read, u64 bytes, const CheckOptions& options)
{
	Checker c(read, bytes, options);
	std::vector<Superblock> slots;
	for (unsigned s = 0; s < 4 && bytes >= kVolumeMin; s++) {
		std::vector<u8> block(kSuperSize);
		Superblock sb{};
		if (read(slot_place(bytes, s), block) &&
		    check_superblock(std::span<const u8, kSuperSize>(block.data(), kSuperSize), bytes, s,
		                     sb) == Damage::None) {
			slots.push_back(sb);
		}
	}
	std::sort(slots.begin(), slots.end(),
	          [](const Superblock& a, const Superblock& b) { return a.txn > b.txn; });
	slots.erase(
	    std::unique(slots.begin(), slots.end(),
		            [](const Superblock& a, const Superblock& b) { return a.txn == b.txn; }),
	    slots.end());
	if (slots.empty()) {
		c.report.problems.emplace_back("no valid superblock");
		return c.report;
	}
	for (std::size_t i = 0; i < slots.size() && i < 2; i++) {
		c.report.txn = slots[i].txn;
		c.report.stepped_back = i == 1;
		if (c.try_super(slots[i])) {
			return c.report;
		}
	}
	c.report.problems.insert(c.report.problems.begin(), "no transaction is whole");
	return c.report;
}

} // namespace kaos::kfs
