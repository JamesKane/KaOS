// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-06.3 §4.1: what is checked before a byte of a volume is believed, and the editor of nodes.
// After these checks a tree cannot make a reader loop: the level falls by one at each step.
#include <kaos/bootfs/blake3.hpp>
#include <kaos/kfs/key.hpp>
#include <kaos/kfs/node.hpp>

namespace kaos::kfs {

namespace {

bool zero(Bytes b)
{
	for (const u8 c : b) {
		if (c != 0) {
			return false;
		}
	}
	return true;
}

template <class T> T get(Bytes b, std::size_t at = 0)
{
	T v{};
	__builtin_memcpy(&v, b.data() + at, sizeof v);
	return v;
}

Damage check_extent(const Volume& v, Bytes value)
{
	if (value.size() < sizeof(Extent)) {
		return Damage::Item;
	}
	const Extent e = get<Extent>(value);
	if ((e.flags & ~kExtentUnwritten) != 0 || e.blocks == 0) {
		return Damage::Item;
	}
	const std::size_t sums = (e.flags & kExtentUnwritten) != 0 ? 0 : e.blocks * v.sb.sum_size();
	if (value.size() != sizeof(Extent) + sums) {
		return Damage::Item;
	}
	if (!usable(v.sb, e.at, e.blocks) || e.txn > v.sb.txn) {
		return Damage::Range;
	}
	return Damage::None;
}

Damage check_node_item(const Volume& v, Key key, Bytes value)
{
	if (key.size() < 9 || be64_at(key, 0) == 0) {
		return Damage::Item;
	}
	const std::size_t rest = key.size() - 9;
	const std::size_t node_size = v.sb.node_size();
	switch (key[8]) {
	case kNode: {
		if (rest != 0 || value.size() != sizeof(Inode)) {
			return Damage::Item;
		}
		const Inode i = get<Inode>(value);
		const u32 type = i.mode & kModeType;
		if (type != kModeFile && type != kModeDir && type != kModeLink) {
			return Damage::Item;
		}
		if ((i.flags & ~(kInodeInline | kInodeAttrs | kInodePreallocated | kInodeCut)) != 0 ||
		    (i.mode & ~(kModeType | 07777u)) != 0) {
			return Damage::Item;
		}
		if (u64{i.group} << v.sb.group_shift >= v.sb.blocks) {
			return Damage::Range;
		}
		return zero({i.zero, sizeof i.zero}) ? Damage::None : Damage::Reserved;
	}
	case kInline:
		return rest == 0 && value.size() <= inline_file_max(node_size) ? Damage::None
		                                                               : Damage::Item;
	case kParent:
		return rest == 16 && value.empty() && be64_at(key, 9) != 0 ? Damage::None : Damage::Item;
	case kName: {
		if (rest != 9 || value.size() <= kNameValueSize) {
			return Damage::Item;
		}
		const Bytes name = value.subspan(kNameValueSize);
		const u8 type = value[16];
		if (get<u64>(value) == 0 || get<u64>(value, 8) == 0 ||
		    (type != kDtDir && type != kDtFile && type != kDtLink)) {
			return Damage::Item;
		}
		if (!name_ok(name)) {
			return Damage::Name;
		}
		if (v.tables != nullptr && name_hash(*v.tables, v.sb.secret, name) != be64_at(key, 9)) {
			return Damage::Name;
		}
		return Damage::None;
	}
	case kSequence: {
		if (rest != 8 || value.size() <= kSequenceValueSize || be64_at(key, 9) == 0) {
			return Damage::Item;
		}
		const u8 type = value[8];
		if (get<u64>(value) == 0 || (type != kDtDir && type != kDtFile && type != kDtLink)) {
			return Damage::Item;
		}
		return name_ok(value.subspan(kSequenceValueSize)) ? Damage::None : Damage::Name;
	}
	case kExtent:
		if (rest != 8 || be64_at(key, 9) > ~u64{0} - 0xFFFFFFFF) {
			return Damage::Item;
		}
		return check_extent(v, value);
	case kAttr: {
		if (rest != 9 || value.size() < sizeof(AttrValue) + 1) {
			return Damage::Item;
		}
		const AttrValue a = get<AttrValue>(value);
		if (a.zero != 0) {
			return Damage::Reserved;
		}
		if (a.name_length == 0 || a.where > kAttrExtents || a.size > 0xFFFFFFFF ||
		    value.size() < sizeof(AttrValue) + a.name_length) {
			return Damage::Item;
		}
		const Bytes name = value.subspan(sizeof(AttrValue), a.name_length);
		for (const u8 c : name) {
			if (c == 0) {
				return Damage::Name;
			}
		}
		if (!unicode::utf8_valid(name) || attr_hash(v.sb.secret, name) != be64_at(key, 9)) {
			return Damage::Name;
		}
		const std::size_t here = value.size() - sizeof(AttrValue) - a.name_length;
		if (a.where == kAttrHere ? (here != a.size || here > inline_attr_max(node_size))
		                         : here != 0) {
			return Damage::Item;
		}
		return Damage::None;
	}
	case kAttrChunk:
		return rest == 13 && !value.empty() ? Damage::None : Damage::Item;
	case kAttrExtent:
		return rest == 17 ? check_extent(v, value) : Damage::Item;
	default:
		return Damage::Item;
	}
}

} // namespace

const char* damage_name(Damage d)
{
	constexpr const char* kNames[] = {"none", "magic", "version", "feature", "range", "reserved",
	                                  "sum",  "level", "order",   "overlap", "name",  "item"};
	return kNames[unsigned(d)];
}

void super_sum(const Superblock& sb, u8 out[kSumSize])
{
	bootfs::Blake3 b;
	b.update({reinterpret_cast<const u8*>(&sb), offsetof(Superblock, sum)});
	u8 d[bootfs::Blake3::kOut];
	b.finish(d);
	__builtin_memcpy(out, d, kSumSize);
}

void sum_of(u8 algorithm, Bytes data, u8 out[kSumSize])
{
	if (algorithm == kSumBlake3) {
		bootfs::Blake3 b;
		b.update(data);
		u8 d[bootfs::Blake3::kOut];
		b.finish(d);
		__builtin_memcpy(out, d, kSumSize);
		return;
	}
	const u64 h = xxh3_64(data);
	__builtin_memset(out, 0, kSumSize);
	__builtin_memcpy(out, &h, sizeof h);
}

bool usable(const Superblock& sb, u64 at, u64 count)
{
	if (count == 0 || at >= sb.blocks || count > sb.blocks - at) {
		return false;
	}
	const u64 bytes = sb.blocks << sb.block_shift;
	const u64 first = at << sb.block_shift, end = (at + count) << sb.block_shift;
	for (unsigned s = 0; s < 4; s++) {
		const u64 place = slot_place(bytes, s);
		if (first < place + kSlotBytes && place < end) {
			return false;
		}
	}
	return true;
}

Damage check_superblock(std::span<const u8, kSuperSize> bytes, u64 bytes_there, unsigned slot,
                        Superblock& out)
{
	Superblock& sb = out;
	__builtin_memcpy(&sb, bytes.data(), sizeof sb);
	if (sb.magic != kMagic || sb.size != kSuperSize) {
		return Damage::Magic;
	}
	u8 sum[kSumSize];
	super_sum(sb, sum);
	if (__builtin_memcmp(sum, sb.sum, kSumSize) != 0) {
		return Damage::Sum;
	}
	if (sb.version != kVersion) {
		return Damage::Version;
	}
	if ((sb.need & ~kNeedKnown) != 0) {
		return Damage::Feature;
	}
	if (sb.block_shift < 12 || sb.block_shift > 16 || sb.node_shift < sb.block_shift ||
	    sb.node_shift > 16 || sb.group_shift < 8 || sb.group_shift > 32 ||
	    (sb.checksum != kSumXxh3 && sb.checksum != kSumBlake3) ||
	    (sb.copies != 1 && sb.copies != 2) || sb.slot != slot || slot > 3) {
		return Damage::Range;
	}
	if (sb.blocks > kBlocksMax || (sb.blocks << sb.block_shift) < kVolumeMin ||
	    (sb.blocks << sb.block_shift) > bytes_there || sb.txn == 0 || sb.free > sb.blocks) {
		return Damage::Range;
	}
	if (sb.zero0 != 0 || !zero({sb.zero1, sizeof sb.zero1}) ||
	    (sb.flags & ~u32{kSuperClean | kSuperSystem}) != 0) {
		return Damage::Reserved;
	}
	if (!sb.root.null()) {
		// The Root tree may be of any height; its level is checked against its node.
		if (const Damage d = check_pointer(sb.root, sb.root.level, sb); d != Damage::None) {
			return d;
		}
	}
	if (sb.spare.blocks != 0 && !usable(sb, sb.spare.at, sb.spare.blocks)) {
		return Damage::Range;
	}
	std::size_t n = 0;
	while (n < sizeof sb.name && sb.name[n] != 0) {
		n++;
	}
	if (n == sizeof sb.name || !unicode::utf8_valid({reinterpret_cast<const u8*>(sb.name), n}) ||
	    !zero({reinterpret_cast<const u8*>(sb.name) + n, sizeof sb.name - n})) {
		return Damage::Name;
	}
	return Damage::None;
}

Damage check_pointer(const Pointer& p, unsigned level, const Superblock& sb)
{
	if (p.level != level || level >= kLevels) {
		return Damage::Level;
	}
	if (!zero({p.zero, sizeof p.zero}) ||
	    (sb.checksum == kSumXxh3 && !zero({p.sum + 8, kSumSize - 8}))) {
		return Damage::Reserved;
	}
	if (!usable(sb, p.at[0], sb.node_blocks()) || p.txn == 0 || p.txn > sb.txn) {
		return Damage::Range;
	}
	if (sb.copies == 1 ? p.at[1] != 0
	                   : (!usable(sb, p.at[1], sb.node_blocks()) || p.at[1] == p.at[0])) {
		return Damage::Range;
	}
	return Damage::None;
}

unsigned NodeView::lower(Key k) const
{
	unsigned lo = 0, hi = count();
	while (lo < hi) {
		const unsigned mid = (lo + hi) / 2;
		if (compare(key(mid), k) < 0) {
			lo = mid + 1;
		} else {
			hi = mid;
		}
	}
	return lo;
}

unsigned NodeView::child_for(Key k) const
{
	const unsigned at = lower(k);
	if (at < count() && compare(key(at), k) == 0) {
		return at;
	}
	return at == 0 ? 0 : at - 1;
}

Damage check_item(const Volume& v, u64 tree, Key key, Bytes value)
{
	switch (tree) {
	case kTreeRoot:
		if (key.size() == 8) {
			if (value.size() != sizeof(Root)) {
				return Damage::Item;
			}
			const Root r = get<Root>(value);
			const u64 id = be64_at(key, 0);
			if (id < kTreeNodes || id == kTreeSnapshots || id == kTreeDead ||
			    (id > kTreeOrphans && id < kTreeFirstIndex) || r.state > kRootRemoving) {
				return Damage::Item;
			}
			if (r.zero0 != 0 || (r.scrub != 0 && id != kTreeNodes) ||
			    (r.scrub & kScrubWhat) == kScrubWhat) {
				return Damage::Reserved;
			}
			return r.pointer.null()
			           ? (zero(value.first(sizeof(Pointer))) ? Damage::None : Damage::Reserved)
					   : check_pointer(r.pointer, r.pointer.level, v.sb);
		}
		if (key.size() == 9 && key[8] == 1 && be64_at(key, 0) >= kTreeFirstIndex) {
			if (value.size() <= sizeof(IndexInfo) || value.size() > sizeof(IndexInfo) + kNameMax) {
				return Damage::Item;
			}
			const IndexInfo info = get<IndexInfo>(value);
			if (info.zero != 0) {
				return Damage::Reserved;
			}
			const Bytes name = value.subspan(sizeof(IndexInfo));
			for (const u8 c : name) {
				if (c == 0) {
					return Damage::Name;
				}
			}
			return key_class(info.type) != KeyClass::None && unicode::utf8_valid(name)
			           ? Damage::None
					   : Damage::Name;
		}
		return Damage::Item;
	case kTreeNodes:
		return check_node_item(v, key, value);
	case kTreeSpace:
		if (key.size() == 5 && key[0] == 0) {
			return value.size() == sizeof(GroupSummary) ? Damage::None : Damage::Item;
		}
		if (key.size() == 9 && key[0] == 1 && value.size() == 8) {
			return usable(v.sb, be64_at(key, 1), get<u64>(value)) ? Damage::None : Damage::Range;
		}
		return Damage::Item;
	case kTreeOrphans:
		return key.size() == 8 && value.empty() && be64_at(key, 0) != 0 ? Damage::None
		                                                                : Damage::Item;
	default:
		if (tree < kTreeFirstIndex) {
			return Damage::Item;
		}
		// An index: an encoded value and the ino; for `name` a count.
		return key.size() >= 9 && (value.empty() || value.size() == 4) ? Damage::None
		                                                               : Damage::Item;
	}
}

Damage check_node(Bytes node, const Pointer& p, const Volume& v, u64 tree, Key low, Key high)
{
	const std::size_t size = v.sb.node_size();
	if (node.size() != size) {
		return Damage::Range;
	}
	const NodeView view(node);
	const NodeHeader& h = view.header();
	if (h.magic != kNodeMagic) {
		return Damage::Magic;
	}
	if (h.level != p.level || h.level >= kLevels) {
		return Damage::Level;
	}
	if (h.zero0 != 0 || h.zero1 != 0) {
		return Damage::Reserved;
	}
	if (h.tree != tree || h.txn != p.txn || h.at != p.at[0] ||
	    __builtin_memcmp(h.uuid, v.sb.uuid, sizeof h.uuid) != 0) {
		return Damage::Range;
	}
	if (h.count == 0 || h.low != sizeof(NodeHeader) + sizeof(Slot) * std::size_t{h.count} ||
	    h.low > h.high || h.high > size || h.high % 8 != 0) {
		return Damage::Range;
	}
	if (!zero(node.subspan(h.low, h.high - h.low))) {
		return Damage::Reserved;
	}
	// Items stand packed from the end in the order of the slots: nothing overlaps, nothing is
	// left out.
	std::size_t end = size;
	for (unsigned i = 0; i < h.count; i++) {
		const Slot s = view.slot(i);
		const std::size_t item = item_size(s.key, s.value);
		if (s.zero != 0) {
			return Damage::Reserved;
		}
#if defined(KAOS_KFS_FLAW_NO_PLACE)
		if (s.key > kKeyMax || item == 0) { // the control: an item may be anywhere
			return Damage::Overlap;
		}
#else
		if (s.key > kKeyMax || s.value > size || item + sizeof(Slot) > item_max(size) ||
		    item > end - h.high || s.offset != end - item) {
			return Damage::Overlap;
		}
#endif
		end = s.offset;
		if (!zero(node.subspan(s.offset + s.key, pad8(s.key) - s.key)) ||
		    !zero(node.subspan(s.offset + pad8(s.key) + s.value, pad8(s.value) - s.value))) {
			return Damage::Reserved;
		}
	}
	if (end != h.high) {
		return Damage::Overlap;
	}
	for (unsigned i = 0; i < h.count; i++) {
		const Key k = view.key(i);
#if defined(KAOS_KFS_FLAW_NO_ORDER)
		if (i == 0 && compare(k, low) < 0) { // the control: the keys may stand in any order
			return Damage::Order;
		}
#else
		if (i == 0 ? compare(k, low) < 0 : compare(view.key(i - 1), k) >= 0) {
			return Damage::Order;
		}
#endif
		if (!high.empty() && compare(k, high) >= 0) {
			return Damage::Order;
		}
		if (h.level != 0) {
			if (view.slot(i).value != sizeof(Pointer)) {
				return Damage::Item;
			}
			if (const Damage d = check_pointer(view.child(i), h.level - 1u, v.sb);
			    d != Damage::None) {
				return d;
			}
		} else if (const Damage d = check_item(v, tree, k, view.value(i)); d != Damage::None) {
			return d;
		}
	}
	return Damage::None;
}

void NodeEditor::format(std::span<u8> node, unsigned level, u64 tree)
{
	__builtin_memset(node.data(), 0, node.size());
	NodeHeader h{};
	h.magic = kNodeMagic;
	h.level = u8(level);
	h.tree = tree;
	h.low = sizeof(NodeHeader);
	h.high = u32(node.size());
	__builtin_memcpy(node.data(), &h, sizeof h);
}

std::size_t NodeEditor::end_of(unsigned i) const
{
	return i == 0 ? node_.size() : view().slot(i - 1).offset;
}

bool NodeEditor::insert(unsigned i, Key key, Bytes value)
{
	const std::size_t item = item_size(key.size(), value.size());
	NodeHeader& h = header();
	if (h.high - h.low < item + sizeof(Slot) || item + sizeof(Slot) > item_max(node_.size())) {
		return false;
	}
	const std::size_t end = end_of(i);
	u8* base = node_.data();
	__builtin_memmove(base + h.high - item, base + h.high, end - h.high);
	u8* at = base + end - item;
	__builtin_memset(at, 0, item);
	__builtin_memcpy(at, key.data(), key.size());
	__builtin_memcpy(at + pad8(key.size()), value.data(), value.size());
	u8* slots = base + sizeof(NodeHeader);
	__builtin_memmove(slots + sizeof(Slot) * (i + 1), slots + sizeof(Slot) * i,
	                  sizeof(Slot) * (h.count - i));
	h.count++;
	h.low += sizeof(Slot);
	h.high -= u32(item);
	put_slot(
	    i,
	    {.offset = u32(end - item), .key = u16(key.size()), .zero = 0, .value = u32(value.size())});
	for (unsigned j = i + 1; j < h.count; j++) {
		Slot s = view().slot(j);
		s.offset -= u32(item);
		put_slot(j, s);
	}
	return true;
}

void NodeEditor::erase(unsigned i)
{
	NodeHeader& h = header();
	const Slot gone = view().slot(i);
	const std::size_t item = item_size(gone.key, gone.value);
	u8* base = node_.data();
	__builtin_memmove(base + h.high + item, base + h.high, gone.offset - h.high);
	__builtin_memset(base + h.high, 0, item);
	u8* slots = base + sizeof(NodeHeader);
	__builtin_memmove(slots + sizeof(Slot) * i, slots + sizeof(Slot) * (i + 1),
	                  sizeof(Slot) * (h.count - i - 1));
	h.count--;
	h.low -= sizeof(Slot);
	h.high += u32(item);
	__builtin_memset(base + h.low, 0, sizeof(Slot));
	for (unsigned j = i; j < h.count; j++) {
		Slot s = view().slot(j);
		s.offset += u32(item);
		put_slot(j, s);
	}
}

bool NodeEditor::replace(unsigned i, Bytes value)
{
	Slot s = view().slot(i);
	if (pad8(value.size()) == pad8(s.value)) {
		u8* at = node_.data() + s.offset + pad8(s.key);
		__builtin_memset(at, 0, pad8(s.value));
		__builtin_memcpy(at, value.data(), value.size());
		s.value = u32(value.size());
		put_slot(i, s);
		return true;
	}
	const std::size_t now = item_size(s.key, s.value), then = item_size(s.key, value.size());
	if (then > now && view().free() < then - now) {
		return false;
	}
	if (then + sizeof(Slot) > item_max(node_.size())) {
		return false;
	}
	u8 key[kKeyMax];
	__builtin_memcpy(key, node_.data() + s.offset, s.key);
	erase(i);
	return insert(i, {key, s.key}, value);
}

void NodeEditor::split(std::span<u8> right, unsigned from)
{
	const NodeView v = view();
	format(right, v.level(), v.header().tree);
	NodeEditor r(right);
#if defined(KAOS_KFS_FLAW_SPLIT)
	for (unsigned j = from + 1; j < v.count(); j++) { // the control: the middle item is lost
		r.insert(j - from - 1, v.key(j), v.value(j));
	}
#else
	for (unsigned j = from; j < v.count(); j++) {
		r.insert(j - from, v.key(j), v.value(j));
	}
#endif
	for (unsigned j = v.count(); j > from; j--) {
		erase(j - 1);
	}
}

bool NodeEditor::join(Bytes right)
{
	const NodeView r(right);
	std::size_t need = 0;
	for (unsigned j = 0; j < r.count(); j++) {
		const Slot s = r.slot(j);
		need += item_size(s.key, s.value) + sizeof(Slot);
	}
	if (need > view().free()) {
		return false;
	}
	for (unsigned j = 0; j < r.count(); j++) {
		insert(view().count(), r.key(j), r.value(j));
	}
	return true;
}

void NodeEditor::seal(u64 txn, u64 at, const u8 uuid[16])
{
	NodeHeader& h = header();
	h.txn = txn;
	h.at = at;
	__builtin_memcpy(h.uuid, uuid, sizeof h.uuid);
}

bool name_ok(Bytes name)
{
	if (name.empty() || name.size() > kNameMax || !unicode::utf8_valid(name)) {
		return false;
	}
	if (name[0] == '.' && (name.size() == 1 || (name.size() == 2 && name[1] == '.'))) {
		return false;
	}
	for (const u8 c : name) {
		if (c == '/' || c == 0) {
			return false;
		}
	}
	return true;
}

u64 name_hash(const unicode::Tables& t, u64 secret, Bytes name)
{
	u8 normal[kNameMax * 3 + 3];
	const unicode::Result r = unicode::nfc(t, name, normal, false);
	return xxh3_64({normal, r.size}, secret);
}

} // namespace kaos::kfs
