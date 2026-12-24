// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-06.3 §8 `kfs.fuzz.superblock`, `.node`, `.item`. The first byte says which and whether the
// checksum is corrected, so that the checks behind it are reached. What passes is then used as a
// reader would: every key and value read, and the node edited.
#include "kfs_fixture.hpp"

#include <vector>

using namespace kfs_fixture;

namespace {

void use_node(const std::vector<u8>& bytes, const Volume& v)
{
	const NodeView view(bytes);
	u64 sum = 0;
	for (unsigned i = 0; i < view.count(); i++) {
		const std::vector<u8> k(view.key(i).begin(), view.key(i).end());
		const std::vector<u8> val(view.value(i).begin(), view.value(i).end());
		for (const u8 c : k) {
			sum += c;
		}
		for (const u8 c : val) {
			sum += c;
		}
		unsigned at;
		if (!view.find(k, at) || at != i) {
			__builtin_trap();
		}
	}
	// It can be taken apart and put together again, and stays good.
	std::vector<u8> a = bytes, b(bytes.size());
	if (view.count() >= 2) {
		NodeEditor(a).split(b, view.count() / 2);
		if (!NodeEditor(a).join(b) || a != bytes) {
			__builtin_trap();
		}
	}
	while (NodeView(a).count() > 1) {
		NodeEditor(a).erase(unsigned(sum % NodeView(a).count()));
	}
	(void)v;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
	if (size < 2) {
		return 0;
	}
	const unsigned what = data[0] & 3;
	const bool fix = (data[0] & 4) != 0;
	const u64 tree = data[1] % 20;
	data += 2;
	size -= 2;
	Volume v = make_volume();
	if (what == 0) {
		Superblock sb = make_super();
		std::memcpy(&sb, data, size < sizeof sb ? size : sizeof sb);
		if (fix) {
			sb.magic = kMagic;
			sb.size = kSuperSize;
			super_sum(sb, sb.sum);
		}
		Superblock out{};
		const std::span<const u8, kSuperSize> b(reinterpret_cast<const u8*>(&sb), kSuperSize);
		if (check_superblock(b, kBytes, sb.slot & 3u, out) == Damage::None) {
			// What a mount computes from it.
			for (unsigned s = 0; s < 4; s++) {
				if (slot_place(out.blocks << out.block_shift, s) >= out.blocks << out.block_shift) {
					__builtin_trap();
				}
			}
			if (out.node_size() < out.block_size() || out.node_size() > 65536) {
				__builtin_trap();
			}
		}
	} else if (what == 1) {
		std::vector<u8> node(v.sb.node_size());
		std::memcpy(node.data(), data, size < node.size() ? size : node.size());
		Pointer p = make_pointer(node[4] % kLevels);
		if (fix) {
			NodeHeader h{};
			std::memcpy(&h, node.data(), sizeof h);
			h.magic = kNodeMagic;
			h.tree = tree;
			h.low = u32(sizeof(NodeHeader) + sizeof(Slot) * h.count);
			h.zero0 = 0;
			h.zero1 = 0;
			std::memcpy(node.data(), &h, sizeof h);
			NodeEditor(node).seal(p.txn, p.at[0], v.sb.uuid);
		}
		if (check_node(node, p, v, tree, {}, {}) == Damage::None) {
			use_node(node, v);
		}
	} else {
		const std::size_t key = size == 0 ? 0 : data[0] % (size < 40 ? size : 40);
		if (size > 0) {
			const Key k{data + 1, key < size - 1 ? key : size - 1};
			const Bytes val{data + 1 + k.size(), size - 1 - k.size()};
			(void)check_item(v, tree, k, val);
			v.sb.checksum = kSumBlake3;
			(void)check_item(v, tree, k, val);
		}
	}
	return 0;
}
