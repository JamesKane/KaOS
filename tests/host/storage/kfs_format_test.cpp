// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-06.3 §8, the tests that need no engine: `kfs.layout` (the superblock and each way to spoil
// it), `kfs.node` (random edits of nodes against std::map), `kfs.key` (the order of keys is the
// order of values), and the checks of items.
#include "kfs_fixture.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <kaos/ktest/ktest.hpp>
#include <limits>
#include <map>
#include <random>
#include <string>
#include <vector>

using namespace kfs_fixture;

namespace {

struct Vector {
	int n;
	u64 plain, seeded;
};
const Vector kVectors[] = {
#include "xxh3_vectors.inc"
};

using Blob = std::vector<u8>;

Blob blob(Key k)
{
	return {k.begin(), k.end()};
}

struct Less {
	bool operator()(const Blob& a, const Blob& b) const { return compare(a, b) < 0; }
};
using Model = std::map<Blob, Blob, Less>;

std::span<const u8, kSuperSize> bytes_of(const Superblock& sb)
{
	return std::span<const u8, kSuperSize>(reinterpret_cast<const u8*>(&sb), kSuperSize);
}

Damage spoiled(void (*change)(Superblock&), bool sum = true)
{
	Superblock sb = make_super();
	change(sb);
	if (sum) {
		super_sum(sb, sb.sum);
	}
	Superblock out{};
	return check_superblock(bytes_of(sb), kBytes, 0, out);
}

// The node's contents are the model's, and it passes every check.
bool same(const std::vector<u8>& node, const Model& model, const Volume& v, Key low, Key high)
{
	const NodeView view(node);
	if (view.count() != model.size()) {
		return false;
	}
	unsigned i = 0;
	for (const auto& [k, val] : model) {
		if (blob(view.key(i)) != k || blob(view.value(i)) != val) {
			return false;
		}
		i++;
	}
	if (model.empty()) {
		return true;
	}
	std::vector<u8> sealed = node;
	const Pointer p = make_pointer(0);
	NodeEditor(sealed).seal(p.txn, p.at[0], v.sb.uuid);
	return check_node(sealed, p, v, 99, low, high) == Damage::None;
}

Blob index_key(u32 type, Bytes value, u64 ino = 1)
{
	u8 out[kKeyMax];
	const std::size_t n = encode_index_key(type, value, ino, kaos::unicode::latest(), out);
	return {out, out + n};
}

template <class T> Blob key_of(u32 type, T v)
{
	return index_key(type, {reinterpret_cast<const u8*>(&v), sizeof v});
}

Blob string_key(const std::string& s, u64 ino = 1)
{
	return index_key(kTypeString, {reinterpret_cast<const u8*>(s.data()), s.size()}, ino);
}

Bytes text(const char* s)
{
	return {reinterpret_cast<const u8*>(s), std::strlen(s)};
}

} // namespace

KTEST_CASE(kfs_layout, xxh3)
{
	static u8 b[5000];
	for (int i = 0; i < 5000; i++) {
		b[i] = u8(i * 131 + 7);
	}
	for (const Vector& v : kVectors) {
		CHECK(xxh3_64({b, std::size_t(v.n)}) == v.plain);
		CHECK(xxh3_64({b, std::size_t(v.n)}, 0x9E3779B97F4A7C15) == v.seeded);
	}
	static_assert(xxh3_64({}) == 0x2D06800538D394C2);
}

KTEST_CASE(kfs_layout, sizes)
{
	// LLD-06.3 §2 with nodes of 16 KiB.
	CHECK(item_max(16384) == 4080);
	CHECK(inline_file_max(16384) == 3072);
	CHECK(inline_attr_max(16384) == 1024);
	CHECK(inline_file_max(4096) == 896);
	// The longest extent item: key of 17 bytes, 24 bytes and a checksum for each block.
	CHECK(item_size(17, sizeof(Extent) + std::size_t{502} * 8) + sizeof(Slot) <= item_max(16384));
	CHECK(item_size(17, sizeof(Extent) + std::size_t{503} * 8) + sizeof(Slot) > item_max(16384));
	CHECK(item_size(17, sizeof(Extent) + std::size_t{125} * 32) + sizeof(Slot) <= item_max(16384));
	// §3.1.
	CHECK(slot_place(kBytes, 0) == 0 && slot_place(kBytes, 1) == kMiB);
	CHECK(slot_place(kBytes, 2) == kBytes - kMiB && slot_place(kBytes, 3) == kBytes - kSlotBytes);
	CHECK(slot_place(kBytes + 4096, 3) == kBytes - kSlotBytes);
	CHECK(pair_of(4) == 0 && pair_of(5) == 1);
	const u8 magic[8] = {'K', 'a', 'O', 'S', 'K', 'F', 'S', '1'};
	CHECK(std::memcmp(&kMagic, magic, 8) == 0);
	CHECK(std::memcmp(&kNodeMagic, "KFSN", 4) == 0);
}

KTEST_CASE(kfs_layout, superblock)
{
	Superblock out{};
	const Superblock good = make_super();
	REQUIRE(check_superblock(bytes_of(good), kBytes, 0, out) == Damage::None);
	CHECK(out.txn == 7 && out.node_size() == 16384 && out.node_blocks() == 4);
	CHECK(check_superblock(bytes_of(good), kBytes, 1, out) == Damage::Range); // another slot's
	CHECK(check_superblock(bytes_of(good), kBytes - 4096, 0, out) == Damage::Range);

	CHECK(spoiled([](Superblock& s) { s.magic++; }) == Damage::Magic);
	CHECK(spoiled([](Superblock& s) { s.size = 512; }) == Damage::Magic);
	CHECK(spoiled([](Superblock& s) { s.txn++; }, false) == Damage::Sum);
	CHECK(spoiled([](Superblock& s) { s.zero1[3599] = 1; }, false) == Damage::Sum);
	CHECK(spoiled([](Superblock& s) { s.version = 2; }) == Damage::Version);
	CHECK(spoiled([](Superblock& s) { s.need = kNeedSnapshots; }) == Damage::Feature);
	CHECK(spoiled([](Superblock& s) { s.need_write = 1; }) == Damage::None); // read-only, then
	CHECK(spoiled([](Superblock& s) { s.block_shift = 11; }) == Damage::Range);
	CHECK(spoiled([](Superblock& s) { s.block_shift = 17; }) == Damage::Range);
	CHECK(spoiled([](Superblock& s) { s.node_shift = 11; }) == Damage::Range);
	CHECK(spoiled([](Superblock& s) { s.node_shift = 17; }) == Damage::Range);
	CHECK(spoiled([](Superblock& s) { s.checksum = 3; }) == Damage::Range);
	CHECK(spoiled([](Superblock& s) { s.copies = 3; }) == Damage::Range);
	CHECK(spoiled([](Superblock& s) { s.blocks = 100; }) == Damage::Range);
	CHECK(spoiled([](Superblock& s) { s.blocks = kBlocksMax + 1; }) == Damage::Range);
	CHECK(spoiled([](Superblock& s) { s.txn = 0; }) == Damage::Range);
	CHECK(spoiled([](Superblock& s) { s.zero0 = 1; }) == Damage::Reserved);
	CHECK(spoiled([](Superblock& s) { s.zero1[0] = 1; }) == Damage::Reserved);
	CHECK(spoiled([](Superblock& s) { s.flags = 4; }) == Damage::Reserved);
	CHECK(spoiled([](Superblock& s) { s.spare = {.at = 0, .blocks = 4}; }) == Damage::Range);
	CHECK(spoiled([](Superblock& s) { std::memset(s.name, 'x', sizeof s.name); }) == Damage::Name);
	CHECK(spoiled([](Superblock& s) { s.name[0] = char(0xFF); }) == Damage::Name);
	CHECK(spoiled([](Superblock& s) { s.name[10] = 'x'; }) == Damage::Name); // behind the NUL
	CHECK(spoiled([](Superblock& s) { s.root = make_pointer(0, 1); }) == Damage::Range);
	CHECK(spoiled([](Superblock& s) { s.root = make_pointer(0); }) == Damage::None);
	CHECK(spoiled([](Superblock& s) { s.root = make_pointer(8); }) == Damage::Level);
}

KTEST_CASE(kfs_layout, pointers)
{
	const Superblock sb = make_super();
	CHECK(check_pointer(make_pointer(2), 2, sb) == Damage::None);
	CHECK(check_pointer(make_pointer(2), 1, sb) == Damage::Level);
	// Every slot is out of bounds, and so is the end of the volume.
	for (unsigned s = 0; s < 4; s++) {
		const u64 at = slot_place(kBytes, s) >> 12;
		CHECK(!usable(sb, at, 1));
		CHECK(!usable(sb, at + 15, 1));
		CHECK(!usable(sb, at - 3 + (s == 0 ? 3 : 0), 4));
		CHECK(s == 3 || usable(sb, at + 16, 4));
	}
	CHECK(!usable(sb, sb.blocks - 2, 4));
	CHECK(!usable(sb, ~u64{0} - 1, 4));
	CHECK(!usable(sb, 100, 0));
	Pointer p = make_pointer(0);
	p.txn = 8; // newer than the superblock
	CHECK(check_pointer(p, 0, sb) == Damage::Range);
	p = make_pointer(0);
	p.at[1] = 0;
	CHECK(check_pointer(p, 0, sb) == Damage::Range); // the volume has two copies
	p = make_pointer(0);
	p.at[1] = p.at[0];
	CHECK(check_pointer(p, 0, sb) == Damage::Range);
	p = make_pointer(0);
	p.sum[20] = 1; // an XXH3 has 8 bytes
	CHECK(check_pointer(p, 0, sb) == Damage::Reserved);
	p = make_pointer(0);
	p.zero[3] = 1;
	CHECK(check_pointer(p, 0, sb) == Damage::Reserved);
}

KTEST_CASE(kfs_node, random_edits)
{
	// Inserts, replacements, erasures, splits and joins, a million of them, each compared with a
	// map. Tree 99 is an index: any key of 9 bytes or more, values of 0 or 4 bytes.
	const Volume v = make_volume();
	std::mt19937_64 rng(kt_.seed != 0 ? kt_.seed : 20261224);
	std::vector<u8> node(16384), other(16384);
	NodeEditor::format(node, 0, 99);
	Model model;
	unsigned splits = 0, joins = 0, full = 0;
	for (unsigned step = 0; step < 1'000'000; step++) {
		NodeEditor ed(node);
		const unsigned op = rng() % 100;
		if (op < 55) {
			Blob k(9 + rng() % (rng() % 8 == 0 ? 255 : 24));
			for (u8& c : k) {
				c = u8('a' + rng() % 4);
			}
			const Blob val(rng() % 2 == 0 ? 0 : 4, u8(step));
			unsigned at;
			if (ed.view().find(k, at)) {
				CHECK(ed.replace(at, val));
				model[k] = val;
			} else if (ed.insert(at, k, val)) {
				model[k] = val;
			} else {
				full++;
				CHECK(!ed.fits(k.size(), val.size()));
			}
		} else if (op < 95) {
			if (!model.empty()) {
				auto it = model.begin();
				std::advance(it, rng() % model.size());
				unsigned at = 0;
				CHECK(ed.view().find(it->first, at));
				ed.erase(at);
				model.erase(it);
			}
		} else if (model.size() >= 2) {
			// Split somewhere, look at both halves, and join them again.
			const unsigned from = 1 + unsigned(rng() % (model.size() - 1));
			ed.split(other, from);
			Model left, right;
			unsigned i = 0;
			for (const auto& e : model) {
				(i++ < from ? left : right).insert(e);
			}
			splits++;
			REQUIRE(same(node, left, v, {}, right.begin()->first));
			REQUIRE(same(other, right, v, right.begin()->first, {}));
			CHECK(ed.join(other));
			joins++;
		}
		if (step % 64 == 0 || step > 999'900) {
			REQUIRE(same(node, model, v, {}, {}));
		}
	}
	CHECK(splits > 1000 && joins == splits && full > 0);
	// What is left over is zero again: the same contents are the same bytes.
	while (!model.empty()) {
		NodeEditor(node).erase(0);
		model.erase(model.begin());
	}
	std::vector<u8> fresh(16384);
	NodeEditor::format(fresh, 0, 99);
	CHECK(node == fresh);
}

KTEST_CASE(kfs_node, canonical)
{
	// Two orders of the same edits give the same bytes.
	std::vector<u8> a(16384), b(16384);
	NodeEditor::format(a, 0, 99);
	NodeEditor::format(b, 0, 99);
	std::vector<Blob> keys;
	keys.reserve(100);
	for (u64 i = 0; i < 100; i++) {
		keys.push_back(blob(KeyBuf().be64(i * 7).u8v(u8(i))));
	}
	for (const Blob& k : keys) {
		unsigned at;
		NodeEditor(a).view().find(k, at);
		CHECK(NodeEditor(a).insert(at, k, {}));
	}
	std::mt19937_64 rng(kt_.seed + 3);
	std::shuffle(keys.begin(), keys.end(), rng);
	for (const Blob& k : keys) {
		unsigned at;
		NodeEditor(b).view().find(k, at);
		CHECK(NodeEditor(b).insert(at, k, {}));
	}
	CHECK(a == b);
}

KTEST_CASE(kfs_node, checks)
{
	const Volume v = make_volume();
	const Pointer p = make_pointer(0);
	std::vector<u8> good(16384);
	NodeEditor::format(good, 0, kTreeOrphans);
	for (u64 ino = 10; ino < 20; ino++) {
		NodeEditor(good).insert(unsigned(ino - 10), KeyBuf().be64(ino), {});
	}
	NodeEditor(good).seal(p.txn, p.at[0], v.sb.uuid);
	const auto check = [&](const std::vector<u8>& n) {
		return check_node(n, p, v, kTreeOrphans, {}, {});
	};
	REQUIRE(check(good) == Damage::None);
	const auto with = [&](std::size_t at, u8 value) {
		std::vector<u8> n = good;
		n[at] = value;
		return check(n);
	};
	CHECK(with(0, 'X') == Damage::Magic);
	CHECK(with(4, 1) == Damage::Level);
	CHECK(with(5, 1) == Damage::Reserved);
	CHECK(with(8, 3) == Damage::Range);  // another tree's node
	CHECK(with(16, 6) == Damage::Range); // another transaction's
	CHECK(with(24, 1) == Damage::Range); // written for another place
	CHECK(with(32, 0) == Damage::Range); // another volume's
	CHECK(with(6, 9) == Damage::Range);  // fewer slots than the header's end says
	CHECK(with(60, 1) == Damage::Reserved);
	CHECK(with(64 + 12 * 10 + 4, 1) == Damage::Reserved); // in the free space
	CHECK(with(64, 8) == Damage::Overlap);                // slot 0's offset
	CHECK(with(64 + 4, 9) == Damage::Overlap);            // slot 0's key is longer than its place
	CHECK(with(64 + 6, 1) == Damage::Reserved);
	CHECK(with(16384 - 1, 30) == Damage::Order); // key 0 is now behind key 1
	CHECK(check_node(good, p, v, kTreeOrphans, KeyBuf().be64(11), {}) == Damage::Order);
	CHECK(check_node(good, p, v, kTreeOrphans, {}, KeyBuf().be64(19)) == Damage::Order);
	CHECK(check_node(good, p, v, kTreeOrphans, KeyBuf().be64(10), KeyBuf().be64(20)) ==
	      Damage::None);
	std::vector<u8> small(8192);
	CHECK(check_node(small, p, v, kTreeOrphans, {}, {}) == Damage::Range);

	// An inner node: its values are pointers one level down.
	std::vector<u8> inner(16384);
	NodeEditor::format(inner, 1, kTreeOrphans);
	Pointer child = make_pointer(0, 2048);
	const Pointer up = make_pointer(1);
	NodeEditor(inner).insert(0, {}, {reinterpret_cast<const u8*>(&child), sizeof child});
	NodeEditor(inner).seal(up.txn, up.at[0], v.sb.uuid);
	CHECK(check_node(inner, up, v, kTreeOrphans, {}, {}) == Damage::None);
	child.level = 1; // not below
	NodeEditor(inner).replace(0, {reinterpret_cast<const u8*>(&child), sizeof child});
	CHECK(check_node(inner, up, v, kTreeOrphans, {}, {}) == Damage::Level);
	NodeEditor(inner).replace(0, text("12345678"));
	CHECK(check_node(inner, up, v, kTreeOrphans, {}, {}) == Damage::Item);
}

KTEST_CASE(kfs_node, items)
{
	const Volume v = make_volume();
	const auto nodes = [&](Key k, Bytes val) { return check_item(v, kTreeNodes, k, val); };
	Inode inode{};
	inode.mode = kModeFile | 0644;
	const Bytes ib{reinterpret_cast<const u8*>(&inode), sizeof inode};
	CHECK(nodes(node_key(5, kNode), ib) == Damage::None);
	CHECK(nodes(node_key(0, kNode), ib) == Damage::Item);
	CHECK(nodes(node_key(5, kNode), ib.first(100)) == Damage::Item);
	inode.mode = 0644;
	CHECK(nodes(node_key(5, kNode), ib) == Damage::Item);
	inode.mode = kModeDir | 0755;
	inode.zero[5] = 1;
	CHECK(nodes(node_key(5, kNode), ib) == Damage::Reserved);
	CHECK(nodes(node_key(5, 9), {}) == Damage::Item);

	// A name: its hash is in the key, and the NFC form is what is hashed.
	const auto name_item = [&](const char* name, const char* hashed) {
		Blob val(kNameValueSize);
		const u64 ino = 9, seq = 3;
		std::memcpy(val.data(), &ino, 8);
		std::memcpy(val.data() + 8, &seq, 8);
		val[16] = kDtFile;
		val.insert(val.end(), name, name + std::strlen(name));
		const u64 h = name_hash(*v.tables, v.sb.secret, text(hashed));
		return nodes(hashed_key(5, kName, h, 0), val);
	};
	CHECK(name_item("hello.txt", "hello.txt") == Damage::None);
	CHECK(name_item("hello.txt", "Hello.txt") == Damage::Name);
	CHECK(name_item("e\xCC\x81", "\xC3\xA9") == Damage::None); // NFD and NFC are one name
	CHECK(name_item("a/b", "a/b") == Damage::Name);
	CHECK(name_item("..", "..") == Damage::Name);
	CHECK(name_item("\xFF", "\xFF") == Damage::Name);
	CHECK(!name_ok({}) && !name_ok(text(".")) && name_ok(text("...")));
	CHECK(name_ok(Blob(255, 'x')) && !name_ok(Blob(256, 'x')));

	// Extents.
	Blob e(sizeof(Extent) + 24);
	Extent ext{.at = 5000, .txn = 4, .blocks = 3, .flags = 0};
	std::memcpy(e.data(), &ext, sizeof ext);
	CHECK(nodes(node_key(5, kExtent, 0), e) == Damage::None);
	e.resize(sizeof(Extent) + 16);
	CHECK(nodes(node_key(5, kExtent, 0), e) == Damage::Item);
	ext.flags = kExtentUnwritten;
	std::memcpy(e.data(), &ext, sizeof ext);
	CHECK(nodes(node_key(5, kExtent, 0), e) == Damage::Item);
	e.resize(sizeof(Extent));
	CHECK(nodes(node_key(5, kExtent, 0), e) == Damage::None);
	ext.at = 0; // in slot 0
	std::memcpy(e.data(), &ext, sizeof ext);
	CHECK(nodes(node_key(5, kExtent, 0), e) == Damage::Range);
	ext = {.at = 5000, .txn = 8, .blocks = 3, .flags = kExtentUnwritten};
	std::memcpy(e.data(), &ext, sizeof ext);
	CHECK(nodes(node_key(5, kExtent, 0), e) == Damage::Range); // from the future

	// Attributes.
	const auto attr = [&](const char* name, u8 where, u64 size, std::size_t here) {
		AttrValue a{.type = kTypeString,
		            .name_length = u8(std::strlen(name)),
		            .where = where,
		            .zero = 0,
		            .size = size};
		Blob val(sizeof a);
		std::memcpy(val.data(), &a, sizeof a);
		val.insert(val.end(), name, name + std::strlen(name));
		val.resize(val.size() + here, 'v');
		return nodes(hashed_key(5, kAttr, attr_hash(v.sb.secret, text(name)), 0), val);
	};
	CHECK(attr("BEOS:TYPE", kAttrHere, 10, 10) == Damage::None);
	CHECK(attr("BEOS:TYPE", kAttrHere, 10, 9) == Damage::Item);
	CHECK(attr("BEOS:TYPE", kAttrHere, 1025, 1025) == Damage::Item);
	CHECK(attr("BEOS:TYPE", kAttrChunks, 5000, 0) == Damage::None);
	CHECK(attr("BEOS:TYPE", kAttrChunks, 5000, 1) == Damage::Item);
	CHECK(attr("big", kAttrExtents, u64{1} << 32, 0) == Damage::Item);

	// The other trees.
	Root r{};
	const Bytes rb{reinterpret_cast<const u8*>(&r), sizeof r};
	CHECK(check_item(v, kTreeRoot, root_key(kTreeNodes), rb) == Damage::None);
	CHECK(check_item(v, kTreeRoot, root_key(kTreeSnapshots), rb) == Damage::Item);
	CHECK(check_item(v, kTreeRoot, root_key(16), rb) == Damage::None);
	r.state = 3;
	CHECK(check_item(v, kTreeRoot, root_key(16), rb) == Damage::Item);
	r.state = 0;
	r.pointer.txn = 3; // a null pointer is all zero
	CHECK(check_item(v, kTreeRoot, root_key(16), rb) == Damage::Reserved);
	Blob info(8);
	const u32 type = kTypeString;
	std::memcpy(info.data(), &type, 4);
	info.insert(info.end(), {'n', 'a', 'm', 'e'});
	CHECK(check_item(v, kTreeRoot, index_info_key(16), info) == Damage::None);
	CHECK(check_item(v, kTreeRoot, index_info_key(4), info) == Damage::Item);
	const u64 blocks = 16;
	const Bytes bb{reinterpret_cast<const u8*>(&blocks), 8};
	CHECK(check_item(v, kTreeSpace, free_key(4096), bb) == Damage::None);
	CHECK(check_item(v, kTreeSpace, free_key(250), bb) == Damage::Range); // runs into slot 1
	CHECK(check_item(v, kTreeSpace, group_key(0), rb.first(16)) == Damage::None);
	CHECK(check_item(v, kTreeOrphans, root_key(12), {}) == Damage::None);
	CHECK(check_item(v, kTreeOrphans, root_key(12), bb) == Damage::Item);
	CHECK(check_item(v, 7, root_key(12), {}) == Damage::Item);
}

KTEST_CASE(kfs_key, order)
{
	// For pairs of values of every type, the order of the keys is the order of the values.
	std::mt19937_64 rng(kt_.seed + 11);
	const auto less = [](const Blob& a, const Blob& b) { return compare(a, b) < 0; };
	for (unsigned i = 0; i < 20000; i++) {
		const auto a = std::int64_t(rng() >> (rng() % 64)) * (rng() % 2 != 0 ? 1 : -1);
		const auto b = std::int64_t(rng() >> (rng() % 64)) * (rng() % 2 != 0 ? 1 : -1);
		CHECK((a < b) == less(key_of(kTypeInt64, a), key_of(kTypeInt64, b)));
		CHECK((std::int32_t(a) < std::int32_t(b)) ==
		      less(key_of(kTypeInt32, std::int32_t(a)), key_of(kTypeInt32, std::int32_t(b))));
		CHECK((std::int8_t(a) < std::int8_t(b)) ==
		      less(key_of(kTypeInt8, std::int8_t(a)), key_of(kTypeInt8, std::int8_t(b))));
		CHECK((u64(a) < u64(b)) == less(key_of(kTypeUInt64, u64(a)), key_of(kTypeUInt64, u64(b))));
		CHECK((u16(a) < u16(b)) == less(key_of(kTypeUInt16, u16(a)), key_of(kTypeUInt16, u16(b))));
		double x, y;
		std::memcpy(&x, &a, 8);
		std::memcpy(&y, &b, 8);
		if (!std::isnan(x) && !std::isnan(y)) {
			CHECK((x < y) == less(key_of(kTypeDouble, x), key_of(kTypeDouble, y)));
			CHECK((float(x) < float(y)) ==
			      less(key_of(kTypeFloat, float(x)), key_of(kTypeFloat, float(y))));
		}
	}
	CHECK(key_of(kTypeDouble, 0.0) == key_of(kTypeDouble, -0.0));
	CHECK(key_of(kTypeDouble, std::numeric_limits<double>::quiet_NaN()).empty());
	CHECK(less(key_of(kTypeDouble, -std::numeric_limits<double>::infinity()),
	           key_of(kTypeDouble, -1e300)));
	// The same number is the same key, whatever its width; times of 4 and of 8 bytes too.
	CHECK(key_of(kTypeInt8, std::int8_t(-3)) == key_of(kTypeInt64, std::int64_t(-3)));
	CHECK(key_of(kTypeTime, std::int32_t(77)) == key_of(kTypeTime, std::int64_t(77)));
	// A size that does not fit the type is not in the index.
	CHECK(key_of(kTypeInt32, std::int64_t(1)).empty());
	CHECK(key_of(kTypeDouble, 1.0f).empty());
	CHECK(key_of(0x52415754, u64(1)).empty()); // 'RAWT'
}

KTEST_CASE(kfs_key, strings)
{
	// Folded and normalised; a byte 0 ends the text, so "ab" of a high ino is before "abc".
	CHECK(string_key("Song.MP3") == string_key("song.mp3"));
	CHECK(string_key("e\xCC\x81t\xC3\xA9") == string_key("\xC3\x89T\xC3\x89"));
	CHECK(compare(string_key("ab", 5), string_key("abc", 3)) < 0);
	CHECK(compare(string_key("ab", 3), string_key("ab", 5)) < 0);
	CHECK(string_key(std::string("abc\0def", 7), 1) == string_key("abc", 1));
	CHECK(string_key("") == Blob({0, 0, 0, 0, 0, 0, 0, 0, 1}));
	CHECK(string_key("\xFF").empty());
	// Cut to 255 bytes at the end of a code point: 127 times two bytes, and one more byte fits.
	std::string longer;
	for (int i = 0; i < 200; i++) {
		longer += "\xC3\xA9";
	}
	const Blob k = string_key(longer);
	CHECK(k.size() == 254 + 1 + 8);
	CHECK(k[253] == 0xA9 && k[254] == 0);
	CHECK(string_key("x" + longer).size() == 255 + 1 + 8);
	u8 prefix[kKeyMax];
	const std::size_t n = encode_prefix(kaos::unicode::latest(), text("SONG"), prefix);
	CHECK(n == 4 && std::memcmp(prefix, "song", 4) == 0);
	CHECK(key_class(kTypeMime) == KeyClass::String && key_class(kTypeBool) == KeyClass::UInt);
	CHECK(key_class(0) == KeyClass::None);
}
