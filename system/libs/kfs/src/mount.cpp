// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-06.3 §4.2, §4.3: a new volume, and choosing the superblock of an old one. A mount writes
// one superblock pair and nothing else, so two pairs take turns and one of them is whole.
#include "internal.hpp"

#include <algorithm>

namespace kaos::kfs {

const char* error_name(Error e)
{
	constexpr const char* kNames[] = {
	    "none",          "no entry",    "exists",    "not a directory", "is a directory",
	    "not empty",     "full",        "read-only", "i/o error",       "bad value",
	    "name too long", "unsupported", "busy",      "not mounted"};
	return kNames[unsigned(e)];
}

Engine::Engine(BlockDevice& device, PageStore& pages, Clock& clock, Events& events)
    : dev_(device), pages_(pages), clock_(clock), events_(events)
{
	reset();
}

Engine::~Engine()
{
	// Nodes count themselves down through the engine: they go first.
	reset();
}

void Engine::reset()
{
	trees_.clear();
	root_tree_ = make_tree(kTreeRoot);
	space_tree_ = make_tree(kTreeSpace);
	closing_ = Closing{};
	open_dead_.clear();
	open_freed_.clear();
	arrived_.clear();
	dead_ = &open_dead_;
	freed_ = &open_freed_;
	changed_.clear();
	tree_free_.clear();
	usable_.clear();
	keep_[0].clear();
	keep_[1].clear();
	grace_.clear();
	touched_.clear();
	hint_.clear();
	data_.clear();
	asked_.clear();
	asked_later_ = true;
	later_ = hurry_ = false;
	data_writes_.clear();
	lost_.clear();
	passed_.clear();
	copying_ = false;
	bad_places_.clear();
	tries_ = 0;
	heal_.clear();
	held_.clear();
	orphans_.clear();
	orphans_read_ = false;
	slots_.clear();
	slots_asked_ = super_sent_ = unsupported_ = clean_sent_ = false;
	candidate_ = 0;
	newest_seen_ = 0;
	dry_ = miss_ = failed_ = false;
	write_failed_ = false;
	node_count_ = 0;
	format_stage_ = 0;
	mounted_ = read_only_ = formatting_ = false;
	phase_ = Phase::Idle;
	want_commit_ = super_only_ = false;
	dirty_nodes_ = 0;
	unplaced_ = 0;
	changed_any_ = false;
	ops_ = 0;
	scrub_ = Scrubbing{};
	scrub_bad_.clear();
	space_heal_.clear();
}

Step Engine::format(const FormatOptions& options)
{
	const Step wait{Step::Miss, Error::None};
	if (format_stage_ == 0) {
		reset();
		disk_ = dev_.info();
		units_ = unsigned(kBlock / disk_.unit);
		const u64 bytes = disk_.units * disk_.unit / kSlotBytes * kSlotBytes;
		if (bytes < kVolumeMin || options.node_shift < 12 || options.node_shift > 16 ||
		    options.name.size() > 255 || !unicode::utf8_valid(K(options.name))) {
			return Step::fail(Error::BadValue);
		}
		Superblock& sb = vol_.sb = Superblock{};
		sb.magic = kMagic;
		sb.version = kVersion;
		sb.size = kSuperSize;
		sb.block_shift = 12;
		sb.node_shift = u8(options.node_shift);
		sb.group_shift = bytes < 32768 * kMiB ? 15 : 18; // 128 MiB, 1 GiB
		sb.checksum = options.blake3 ? kSumBlake3 : kSumXxh3;
		sb.copies = options.single ? 1 : 2;
		sb.flags = options.system ? kSuperSystem : 0;
		sb.unicode = unicode::latest().version;
		sb.blocks = bytes / kBlock;
		std::memcpy(sb.uuid, options.uuid, sizeof sb.uuid);
		sb.secret = options.secret;
		std::memcpy(sb.name, options.name.data(), options.name.size());
		vol_.tables = &unicode::latest();
		usable_.by_groups(sb.group_shift, sb.blocks);
		// Everything is free but the four slots.
		const u64 slot = kSlotBytes / kBlock, mib = kMiB / kBlock;
		for (const Run r : {Run{slot, mib - slot}, Run{mib + slot, sb.blocks - 2 * mib - slot},
		                    Run{sb.blocks - mib + slot, mib - 2 * slot}}) {
			tree_free_.add(r);
			usable_.add(r);
			touch(r);
		}
		open_ = owner_ = 1;
		durable_ = 0;
		formatting_ = true;
		trees_[kTreeNodes] = make_tree(kTreeNodes, 0, {}, 2);
		trees_[kTreeOrphans] = make_tree(kTreeOrphans);
		trees_[kTreeName] = make_tree(kTreeName, kTypeString, "name");
		trees_[kTreeSize] = make_tree(kTreeSize, kTypeOff, "size");
		trees_[kTreeModified] = make_tree(kTreeModified, kTypeTime, "last_modified");
		trees_[kTreeCreated] = make_tree(kTreeCreated, kTypeTime, "created");
		Inode root{};
		root.mode = kModeDir | 0755;
		root.uid = root.gid = kUser;
		root.links = 1;
		root.created = root.modified = root.changed = root.accessed = options.time;
		root.txn = 1;
		root.next_sequence = 1;
		put(nodes(), node_key(kRootIno, kNode), K(raw(root)));
		put(trees_[kTreeSize], K(number_key(0, kRootIno)), {});
		put(trees_[kTreeModified], K(number_key(options.time, kRootIno)), {});
		put(trees_[kTreeCreated], K(number_key(options.time, kRootIno)), {});
		node_count_ = 1;
		want_commit_ = true;
		format_stage_ = 1;
	}
	if (format_stage_ == 1) {
		hurry_ = true;
		const Step s = commit_step();
		if (!s.done()) {
			return s;
		}
		if (read_only_ || durable_ != 1) {
			format_stage_ = 0;
			return Step::fail(Error::Io);
		}
		// The other pair too, so that all four slots are valid from the start.
		const u64 bytes = vol_.sb.blocks << vol_.sb.block_shift;
		for (const unsigned slot : {0u, 2u}) {
			Superblock sb = vol_.sb;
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
			send(BlockRequest::Write, slot_place(bytes, slot) / kBlock, 1, std::move(io),
			     disk_.fua);
		}
		supers_open_ = 2;
		supers_ok_ = 0;
		format_stage_ = 2;
	}
	if (format_stage_ == 2) {
		if (supers_open_ != 0) {
			return wait;
		}
		flush_done_ = !disk_.cache;
		if (disk_.cache) {
			send(BlockRequest::Flush, 0, 0,
			     Io{.kind = Io::Flush,
			        .buffer = {},
			        .ptr = {},
			        .tree = 0,
			        .at = 0,
			        .low = {},
			        .high = {},
			        .copy = 0});
		}
		format_stage_ = 3;
	}
	if (!flush_done_) {
		return wait;
	}
	const bool ok = supers_ok_ == 2 && !write_failed_;
	reset();
	return ok ? Step{} : Step::fail(Error::Io);
}

// Every node that the newest transaction wrote: a disk that lies about FLUSH leaves a superblock
// without them, and then the transaction before is the volume.
bool Engine::verify_new(Tree& t, const Ref& n, u64 txn)
{
	bool all = true;
	for (std::size_t i = 0; n->level != 0 && i < n->e.size(); i++) {
		if (n->e[i].ptr.txn != txn && !n->e[i].child) {
			continue;
		}
		if (child_of(t, *n, i, false) == nullptr) {
			all = false;
		} else {
			all = verify_new(t, n->e[i].child, txn) && all;
		}
	}
	return all;
}

Step Engine::try_volume(const Superblock& sb)
{
	vol_.sb = sb;
	vol_.tables = unicode::tables(sb.unicode);
	if (sb.block_shift != 12) {
		return Step::fail(Error::Unsupported); // larger blocks: not yet
	}
	miss_ = failed_ = false;
	dry_ = true;
	if (root_tree_.empty()) {
		root_tree_ = make_tree(kTreeRoot);
		root_tree_.ptr = sb.root;
	}
	if (!walk_all(root_tree_, nullptr)) {
		return miss_ && !failed_ ? Step{Step::Miss, Error::None} : Step::fail(Error::Io);
	}
	if (trees_.empty()) {
		std::string key, value;
		for (KeyBuf from; next(root_tree_, from, false, key, value);
		     from = KeyBuf().bytes(K(key))) {
			const u64 id = be64_at(K(key), 0);
			Tree& t = id == kTreeSpace ? space_tree_ : trees_[id];
			t.id = id;
			if (key.size() == 8) {
				const Root r = as<Root>(value);
				t.ptr = r.pointer;
				t.items = r.items;
				t.state = r.state;
				t.cursor = r.cursor;
				t.scrub = id == kTreeNodes ? r.scrub : 0;
			} else {
				t.type = as<IndexInfo>(value).type;
				t.name = value.substr(sizeof(IndexInfo));
			}
		}
		for (const u64 id : {u64{kTreeNodes}, u64{kTreeOrphans}, kTreeName, kTreeSize,
		                     kTreeModified, kTreeCreated}) {
			if (!trees_.contains(id)) {
				return Step::fail(Error::Io);
			}
		}
	}
	bool all = true;
	const bool clean = (sb.flags & kSuperClean) != 0;
	for (auto& [id, t] : trees_) {
		if (!t.empty() &&
		    (root_of(t, false) == nullptr || (!clean && !verify_new(t, t.root, sb.txn)))) {
			all = false;
		}
	}
	all = walk_all(space_tree_, nullptr) && all;
	if (!all) {
		return miss_ && !failed_ ? Step{Step::Miss, Error::None} : Step::fail(Error::Io);
	}
	tree_free_.clear();
	std::string key, value;
	for (KeyBuf from = free_key(0); next(space_tree_, from, true, key, value);
	     from = free_key(be64_at(K(key), 1) + 1)) {
		tree_free_.add({.at = be64_at(K(key), 1), .blocks = as<u64>(value)});
	}
	if (tree_free_.blocks() != sb.free) {
		events_.log("kfs: the count of free blocks is not what the Space tree says");
		return Step::fail(Error::Io);
	}
	usable_.by_groups(sb.group_shift, sb.blocks);
	for (const auto& [at, blocks] : tree_free_.runs()) {
		usable_.add({.at = at, .blocks = blocks});
	}
	node_count_ = sb.nodes;
	return {};
}

Step Engine::mount(const MountOptions& options)
{
	const Step wait{Step::Miss, Error::None};
	if (mounted_) {
		return {};
	}
	if (!slots_asked_) {
		reset();
		mount_options_ = options;
		disk_ = dev_.info();
		units_ = unsigned(kBlock / disk_.unit);
		const u64 bytes = disk_.units * disk_.unit;
		if (bytes < kVolumeMin) {
			return Step::fail(Error::BadValue);
		}
		for (unsigned slot = 0; slot < 4; slot++) {
			Io io{.kind = Io::SlotRead,
			      .buffer = std::vector<u8>(kBlock),
			      .ptr = {},
			      .tree = 0,
			      .at = slot,
			      .low = {},
			      .high = {},
			      .copy = 0};
			send(BlockRequest::Read, slot_place(bytes, slot) / kBlock, 1, std::move(io));
		}
		slots_open_ = 4;
		slots_asked_ = true;
	}
	if (slots_open_ != 0) {
		return wait;
	}
	if (!super_sent_) {
		if (candidate_ == 0 && newest_seen_ == 0) {
			std::sort(slots_.begin(), slots_.end(),
			          [](const Superblock& a, const Superblock& b) { return a.txn > b.txn; });
			slots_.erase(std::unique(slots_.begin(), slots_.end(),
			                         [](const Superblock& a, const Superblock& b) {
				                         return a.txn == b.txn;
			                         }),
			             slots_.end());
			if (slots_.empty()) {
				const bool unsupported = unsupported_;
				reset();
				return Step::fail(unsupported ? Error::Unsupported : Error::BadValue);
			}
			newest_seen_ = slots_[0].txn;
		}
		// The newest, or once the one before it (LLD-06.3 §4.2).
		Step s = Step::fail(Error::Io);
		for (; candidate_ < slots_.size() && candidate_ < 2; candidate_++) {
			s = try_volume(slots_[candidate_]);
			dry_ = false;
			if (s.miss()) {
				return s;
			}
			if (s.done()) {
				break;
			}
			if (candidate_ == 0) {
				events_.log("kfs: the last commit is not whole: the disk said it was");
			}
			trees_.clear();
			root_tree_ = make_tree(kTreeRoot);
			space_tree_ = make_tree(kTreeSpace);
		}
		if (!s.done()) {
			const Error e = s.error;
			newest_seen_ = 0;
			reset();
			return Step::fail(e);
		}
		dry_ = false;
		durable_ = vol_.sb.txn;
		mounted_txn_ = vol_.sb.txn;
		// The next transaction goes to the pair that the mounted one is not in.
		open_ = newest_seen_ + 1;
		while (pair_of(open_) == pair_of(vol_.sb.txn)) {
			open_++;
		}
		owner_ = open_;
		read_only_ = mount_options_.read_only || vol_.tables == nullptr ||
		             (vol_.sb.need_write & ~kNeedWriteKnown) != 0;
		hint_[0] = 0;
		if (vol_.sb.spare.blocks != 0) {
			release_run(vol_.sb.spare);
		}
		if (!read_only_) {
			vol_.sb.mounts++;
			super_only_ = true;
			super_flags_ = 0;
			want_commit_ = true;
		}
		super_sent_ = true;
	}
	hurry_ = true;
	const Step s = commit_step();
	if (!s.done()) {
		return s;
	}
	newest_seen_ = 0;
	if (read_only_ && !mount_options_.read_only && vol_.tables != nullptr &&
	    (vol_.sb.need_write & ~kNeedWriteKnown) == 0) {
		reset(); // the first superblock could not be written
		return Step::fail(Error::Io);
	}
	mounted_ = true;
	// A pass of the scrub that was under way goes on where it was (§4.11).
	if (const u64 at = nodes().scrub; (at & kScrubWhat) != 0) {
		scrub_.active = true;
		const bool others = (at & kScrubWhat) == kScrubOthers;
		scrub_.tree = others ? kTreeRoot : kTreeNodes;
		scrub_.key = others ? std::string() : S(KeyBuf().be64(at & ~kScrubWhat));
	}
	return {};
}

Step Engine::unmount()
{
	if (!mounted_) {
		return {};
	}
	if (!read_only_) {
		if (!clean_sent_) {
			if (scrub_.active && !committing()) { // once, and not at each return after a miss
				changed_any_ = true;              // its place
			}
			request_commit();
			hurry_ = true;
			const Step s = commit_step();
			if (s.miss()) {
				return s;
			}
			if (!read_only_) {
				super_only_ = true;
				super_flags_ = kSuperClean;
				want_commit_ = true;
				clean_sent_ = true;
			}
		}
		hurry_ = true;
		const Step s = commit_step();
		if (s.miss()) {
			return s;
		}
	}
	reset();
	return {};
}

void Engine::hold(u64 ino)
{
	held_[ino]++;
}

void Engine::release(u64 ino)
{
	const auto it = held_.find(ino);
	if (it != held_.end() && --it->second == 0) {
		held_.erase(it);
	}
}

VolumeInfo Engine::info() const
{
	VolumeInfo v;
	v.blocks = vol_.sb.blocks;
	u64 waiting = 0;
	for (const auto& [txn, runs] : grace_) {
		for (const Run& r : runs) {
			waiting += r.blocks;
		}
	}
	const u64 have = usable_.blocks() + waiting;
	const u64 need =
	    reserve_blocks() + dirty_nodes_ * vol_.sb.node_blocks() * vol_.sb.copies + unplaced_;
	v.free_blocks = have > need ? have - need : 0;
	v.nodes = node_count_;
	v.txn = open_;
	v.durable = durable_;
	v.read_only = read_only_;
	v.name = vol_.sb.name;
	return v;
}

} // namespace kaos::kfs
