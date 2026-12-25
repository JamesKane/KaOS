// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// KFS's engine (LLD-06.4): the trees, transactions and free space of one volume. It has no
// threads, no clock and no system calls: whoever has it calls it, in any order, and the same
// calls give the same run (LLD-12.5 lives on that). An operation that needs something from the
// disk answers Miss; after pump() it is called again from the start. One caller at a time.
#pragma once

#include <deque>
#include <functional>
#include <kaos/kfs/device.hpp>
#include <kaos/kfs/key.hpp>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace kaos::kfs {

enum class Error : u8 {
	None,
	NoEntry,
	Exists,
	NotDir,
	IsDir,
	NotEmpty,
	Full,
	ReadOnly,
	Io,
	BadValue,
	NameTooLong,
	Unsupported,
	Busy,
	NotMounted
};
const char* error_name(Error e);

struct Step {
	enum Kind : u8 { Done, Failed, Miss };
	Kind kind = Done;
	Error error = Error::None;
	bool done() const { return kind == Done; }
	bool miss() const { return kind == Miss; }
	static Step fail(Error e) { return {Failed, e}; }
};

class Clock
{
  public:
	virtual ~Clock() = default;
	virtual i64 now() = 0; // ns since 1970
};

class Events
{
  public:
	virtual ~Events() = default;
	virtual void closed(u64 /*txn*/, u64 /*ops*/) {
	} // this transaction has the first `ops` operations
	virtual void durable(u64 /*txn*/) {}
	virtual void changed(u64 /*txn*/, const std::vector<u64>& /*inos*/) {}
	virtual void log(const std::string& /*text*/) {}          // something is wrong
	virtual void note(const std::string& text) { log(text); } // nothing is
};

struct PageRun {
	u64 first = 0, blocks = 0;
};

// The cache of file contents, in blocks (LLD-06.8 §5). A test has one in plain memory.
class PageStore
{
  public:
	virtual ~PageStore() = default;
	virtual bool has(u64 ino, u64 block) = 0;
	virtual void read(u64 ino, u64 block, std::span<u8> to) = 0;
	virtual void fill(u64 ino, u64 block, Bytes from) = 0; // from the disk: clean
	// Into a block, which is dirty then; one that was not there was zero. True: it was not dirty.
	virtual bool write(u64 ino, u64 block, std::size_t at, Bytes from) = 0;
	virtual void dirty_nodes(std::vector<u64>& inos) = 0;
	virtual void dirty_runs(u64 ino, std::vector<PageRun>& runs) = 0;
	virtual void copy(u64 ino, u64 block, std::span<u8> to) = 0; // and it is clean, and held
	virtual void durable(u64 txn) = 0;                           // what was held may go
	virtual void drop_from(u64 ino, u64 block) = 0;
	// The file's size has changed. Growing: bytes that a mapping left behind the old end, in
	// its block, are zero from now on.
	virtual void resized(u64 /*ino*/, u64 /*old_bytes*/, u64 /*new_bytes*/) {}
	// Somebody may have the file's pages mapped: its contents must stay in pages.
	virtual bool mapped(u64 /*ino*/) { return false; }
	// Pages that a mapping may have stored into, or may store into at any time: every
	// transaction keeps room for them.
	virtual u64 exposed() { return 0; }
};

struct Node;
using Ref = std::shared_ptr<Node>;

// A node of a tree, in memory. After its transaction is closed nobody changes it.
struct Node {
	struct Entry {
		std::string key;
		std::string value; // of a leaf
		Ref child;         // of an inner node, if it is in memory
		Pointer ptr{};     // where the child is, if it has a place
	};
	u64 tree = 0;
	u64 txn = 0; // the only transaction that may change it
	u8 level = 0;
	Pointer disk{}; // zero until it is written
	std::vector<Entry> e;
	std::size_t bytes = 0; // of its items and slots
};

struct Tree {
	u64 id = 0;
	Ref root;
	Pointer ptr{}; // of a root that is not in memory
	u64 items = 0;
	u32 state = kRootReady;
	u64 cursor = 0;
	u64 scrub = 0; // of the Nodes tree: where the scrub is (format.hpp)
	u32 type = 0;  // of an index
	std::string name;
	bool empty() const { return !root && ptr.null(); }
};

class RunSet
{
  public:
	void add(Run r);
	bool remove(Run r); // false, and nothing changed: not all of it is here
	bool contains(Run r) const;
	// From now on no run crosses from a group of `1 << shift` blocks into the next, and each
	// group knows its runs by length. The set is empty.
	void by_groups(unsigned shift, u64 blocks);
	// LLD-06.4 §4.7: up to `want` blocks for whoever would like them at `goal`. `hope`: all that
	// will come after them too, if there is one run for it. False: there is nothing at all.
	bool pick(u64 goal, u64 want, u64 hope, Run& out) const;
	// The one of the 8 groups from `near` on that has the most free.
	u32 emptiest(u32 near) const;
	u64 blocks() const { return blocks_; }
	const std::map<u64, u64>& runs() const { return runs_; }
	void clear()
	{
		runs_.clear();
		blocks_ = 0;
		groups_.clear();
		shift_ = kNoGroups;
	}

  private:
	static constexpr unsigned kNoGroups = 63;
	struct Group {
		std::set<std::pair<u64, u64>> by_length; // blocks, address
		u64 free = 0;
	};
	void insert(u64 at, u64 blocks);
	void erase(std::map<u64, u64>::iterator it);
	void add_piece(Run r);
	bool remove_piece(Run r);

	unsigned shift_ = kNoGroups;
	std::vector<Group> groups_;
	std::map<u64, u64> runs_;
	u64 blocks_ = 0;
};

struct FormatOptions {
	std::string name = "KaOS";
	u8 uuid[16] = {};
	u64 secret = 0;
	i64 time = 0;
	unsigned node_shift = 14;
	bool single = false, blake3 = false, system = false;
};
struct MountOptions {
	bool read_only = false;
};

struct DirEntry {
	u64 ino = 0, sequence = 0;
	u8 type = 0;
	std::string name;
};
struct AttrInfo {
	std::string name;
	u32 type = 0;
	u64 size = 0;
};
struct StatChange {
	enum : u32 { Mode = 1, Uid = 2, Gid = 4, Modified = 8, Created = 16, Accessed = 32 };
	u32 what = 0;
	u32 mode = 0, uid = 0, gid = 0;
	i64 modified = 0, created = 0, accessed = 0;
};
struct VolumeInfo {
	u64 blocks = 0, free_blocks = 0, nodes = 0, txn = 0, durable = 0;
	bool read_only = false;
	std::string name;
};

class Engine
{
  public:
	Engine(BlockDevice& device, PageStore& pages, Clock& clock, Events& events);
	~Engine();

	// A new volume on the device: transaction 1 in all four slots (LLD-06.3 §4.3).
	Step format(const FormatOptions& options);
	Step mount(const MountOptions& options);
	// Everything committed, and a superblock that says CLEAN.
	Step unmount();

	Step stat(u64 ino, Inode& out);
	Step lookup(u64 dir, std::string_view name, DirEntry& out);
	Step read_dir(u64 dir, u64 after, DirEntry& out, bool& end);
	// A name of the node and the directory that has it: of a directory the one there is, of a
	// file with several the first. NoEntry: the root, or a file whose names are gone.
	Step name_of(u64 ino, u64& dir, std::string& name);
	// A file, a directory or a link, by the mode's type. `text`: of a link.
	Step create(u64 dir, std::string_view name, u32 mode, std::string_view text, u64& ino);
	Step link(u64 dir, std::string_view name, u64 ino);
	Step remove(u64 dir, std::string_view name);
	Step rename(u64 from, std::string_view name, u64 to, std::string_view new_name);
	Step write(u64 ino, u64 offset, Bytes data);
	Step read(u64 ino, u64 offset, std::span<u8> out, std::size_t& got);
	Step set_size(u64 ino, u64 size);
	// Room for [offset, offset + length) of the file: writing there cannot fail for want of it.
	// The file is at least that long afterwards; what nobody wrote reads as zero.
	Step preallocate(u64 ino, u64 offset, u64 length);
	// LLD-06.8 §4.7, for the pager and for MAP. Blocks [first, first + blocks) of the file are
	// in the page store afterwards, holes as zeros; what is behind the file's end is left out.
	Step page_in(u64 ino, u64 first, u64 blocks);
	// A mapping has stored into the file: its time and its data_version say so.
	Step stored(u64 ino);
	// A file that is kept in the tree gets pages: a mapping needs them.
	Step outline(u64 ino);
	// Is there room for so many more pages that a mapping may store into without a call
	// (PageStore::exposed())?
	bool room_for_mapped(u64 blocks) { return room(0, blocks, false); }
	Step set_stat(u64 ino, const StatChange& change);
	Step set_attr(u64 ino, std::string_view name, u32 type, Bytes value);
	// A part of the value, which grows to it if it is shorter. `truncate`: nothing is kept of
	// what was there. A value above kAttrChunksMax is in extents, as a file's contents are.
	Step attr_write(u64 ino, std::string_view name, u32 type, u64 offset, Bytes data,
	                bool truncate);
	Step get_attr(u64 ino, std::string_view name, u32& type, std::string& value);
	Step attr_read(u64 ino, std::string_view name, u64 offset, std::span<u8> out, u32& type,
	               u64& size, std::size_t& got);
	Step remove_attr(u64 ino, std::string_view name);
	Step list_attrs(u64 ino, std::vector<AttrInfo>& out);
	Step create_index(std::string_view name, u32 type);
	Step remove_index(std::string_view name);
	// The entry of an index behind `after` (an encoded key, or empty for the first).
	// With `wanted`: the first one that it wants; those of one leaf are asked without a walk each.
	Step index_next(std::string_view name, Bytes after, std::string& key, bool& end,
	                const std::function<bool(std::string_view)>& wanted = {});
	bool index_type(std::string_view name, u32& type) const;
	// For queries (LLD-06.5). The index behind tree `after` (0: the first); false: there is no
	// more.
	struct IndexStat {
		u64 id = 0, entries = 0, cursor = 0;
		u32 type = 0, state = 0;
		std::string name;
	};
	bool index_stat(u64 after, IndexStat& out) const;
	// The number that the next new node gets.
	u64 next_ino() const { return trees_.at(kTreeNodes).cursor; }
	// The node with the next number behind `after` that has a name.
	Step next_node(u64 after, u64& ino, bool& end);
	// Each name of a node: the one behind (`dir`, `sequence`), which are 0 for the first.
	Step names_of(u64 ino, u64& dir, u64& sequence, std::string& name, bool& end);

	// A node that somebody has open is not buried when its last name goes.
	void hold(u64 ino);
	void release(u64 ino);
	// Burying, a step at a time. Done with `more` false: there is nothing left to do.
	Step background_step(bool& more);

	// LLD-06.4 §4.11: the scrub. It walks the trees: both copies of every node are read, and a
	// node with a bad copy is written again; every block of data is read and compared with its
	// checksum. scrub_start() begins a pass unless one is under way (a mount goes on with the
	// one that it finds). scrub_step() does one piece: a leaf's nodes, or 64 blocks of data; a
	// miss as anywhere: pump() and again. `more` false: the pass is over.
	struct ScrubBad {
		u64 ino = 0, offset = 0; // a block of the file's data that is bad
	};
	struct ScrubStat {
		bool running = false;
		u64 nodes = 0, healed = 0, lost = 0, blocks = 0, bad = 0;
	};
	void scrub_start();
	void scrub_stop(); // the pass is over where it is; it does not count as one
	Step scrub_step(bool& more);
	// When the last pass ended, in ns since 1970. A volume that had none, or one from the
	// future, counts from now on.
	i64 scrub_last();
	const std::vector<ScrubBad>& scrub_bad() const { return scrub_bad_; }
	ScrubStat scrub_stat() const;

	// A commit of the open transaction is wanted. commit_step() runs it until it must wait
	// (Miss) or nothing is left to do (Done).
	void request_commit() { want_commit_ = true; }
	// Somebody waits for the commit that is under way, or for the next one.
	void hurry() { hurry_ = true; }
	// While one lives, nobody waits for what the engine asks the disk for: the driver serves it
	// behind the rest (HLD-06 §4.2). Background work and scrubbing say so themselves.
	class Later
	{
	  public:
		explicit Later(Engine& engine, bool on = true) : engine_(engine), was_(engine.later_)
		{
			engine_.later_ = was_ || on;
		}
		~Later() { engine_.later_ = was_; }
		Later(const Later&) = delete;
		Later& operator=(const Later&) = delete;

	  private:
		Engine& engine_;
		bool was_;
	};
	Step commit_step();
	bool committing() const { return phase_ != Phase::Idle; }
	// commit_step() missed, and not only because of the disk: it has more to copy at once.
	bool copying() const { return copying_; }
	// LLD-06.4 §4.4: the commit has copied what was dirty when it began. Whoever writes contents
	// now waits until it has closed, or a program that is faster than the disk keeps it open.
	bool crowded() const { return copying_ && copied_ >= found_; }
	// Completions from the device, to whoever waits for them. False: there was none.
	bool pump();
	// The disk has something to do for somebody. To be asked after each miss: it also sends what
	// the operation wanted, all of it together.
	bool waiting()
	{
		ask();
		return !io_.empty();
	}

	u64 open_txn() const
	{
		return open_;
	} // what is written now is in it: it closes with no page dirty
	u64 durable_txn() const { return durable_; }
	u64 mounted_txn() const { return mounted_txn_; } // the transaction that the mount found
	u64 ops() const { return ops_; }
	bool read_only() const { return read_only_; }
	bool mounted() const { return mounted_; }
	VolumeInfo info() const;
	const Superblock& superblock() const { return vol_.sb; }
	// Clean nodes beyond this many are let go; reading them again is a Miss like any other.
	void trim(std::size_t keep);
	std::size_t nodes_in_memory() const { return live_nodes_; }
	// After Error::Full: will commits bring the room? hasten(): the next one is made for that.
	bool room_coming();
	void hasten() { hasten_ = true; }
	std::size_t unburied() const { return orphans_.size(); }
	// Tests: the free runs as the next commit's Space tree will have them.
	const RunSet& tree_free() const { return tree_free_; }

  private:
	friend struct Op;
	enum class Phase : u8 { Idle, Flushing, Writing, Writes, Moving, Flush, Super, SuperFlush };
	struct Io {
		enum Kind : u8 { NodeRead, DataRead, SlotRead, Write, Flush, Super, Scrub } kind = NodeRead;
		std::vector<u8> buffer;
		Pointer ptr{};
		u64 tree = 0, at = 0;
		std::string low, high;
		unsigned copy = 0;
		std::string stream{}; // of contents: whose they are, and the first of their blocks
		u64 first = 0;
		bool later = false; // nobody waits for it
	};
	struct Heal { // a node whose first copy is bad: the way to it
		u64 tree = 0;
		std::string key;
		unsigned level = 0;
	};
	struct Closing {
		u64 number = 0, ops = 0, nodes = 0;
		std::map<u64, Tree> trees;
		std::vector<Ref> dead;
		std::vector<Run> freed;
		std::vector<u64> changed;
	};

	// tree.cpp
	Ref make_node(u64 tree, unsigned level);
	Ref parse(Bytes bytes, const Pointer& p);
	void serialize(const Node& n, std::span<u8> out) const;
	Ref load(const Pointer& p, u64 tree, Key low, Key high);
	Node* root_of(Tree& t, bool change);
	Node* child_of(Tree& t, Node& n, std::size_t i, bool change);
	void own(Ref& slot);
	std::size_t capacity() const { return vol_.sb.node_size() - sizeof(NodeHeader); }
	// The largest pieces that fit into an item of this volume's nodes.
	std::size_t chunk() const
	{
		const std::size_t most = (item_max(vol_.sb.node_size()) - 40) & ~std::size_t{7};
		return most < 3072 ? most : 3072;
	}
	u64 extent_blocks() const
	{
		const u64 most = (item_max(vol_.sb.node_size()) - 60) / vol_.sb.sum_size();
		return most < 256 ? most : 256; // 1 MiB at a time goes to the disk
	}
	const std::string* get(Tree& t, Key key);
	bool seek(Tree& t, Key from, bool inclusive, Node*& leaf, std::size_t& at);
	bool next(Tree& t, Key from, bool inclusive, std::string& key, std::string& value);
	bool prev(Tree& t, Key from, bool inclusive, std::string& key, std::string& value);
	void put(Tree& t, Key key, Bytes value);
	void erase(Tree& t, Key key);
	void split(Tree& t, std::vector<std::pair<Node*, std::size_t>>& path, Node* n);
	std::size_t dirty_count(const Ref& n) const;
	bool walk_all(Tree& t, std::vector<Ref>* nodes);
	unsigned height(const Tree& t) const;

	// io.cpp
	u32 send(BlockRequest::Op op, u64 block, u64 blocks, Io&& io, bool fua = false);
	void completed(const BlockCompletion& c);
	Bytes fetch(u64 at);
	void read_run(u64 at, u64 blocks);
	void ask();
	void give_up(const std::string& why);
	void fold();
	Step move_lost();
	Step heal_step();

	// space.cpp
	bool allocate(u64 goal, u64 want, Run& out, u64 hope = 0);
	// Several runs, at most `most` blocks each and `count` of them, that no operation has yet.
	bool take(u64 goal, u64 blocks, u64 most, std::size_t count, std::vector<Run>& out);
	void give_back(const std::vector<Run>& runs);
	void make_usable(Run r);
	void release_run(Run r);
	void touch(Run r);
	bool space_commit();
	bool space_group(u32 group);
	bool write_tree(Tree& t, RunSet* from, u64* next);
	bool write_node(const Ref& n, RunSet* from);
	void resolve_dead();
	u64 reserve_blocks() const;
	bool room(std::size_t puts, u64 data, bool freeing);

	// commit.cpp
	bool anything_changed();
	Step flush_pages();
	void close();
	bool write_all();
	void send_super(u16 flags);
	void made_durable();
	Superblock next_super(u64 txn, u16 flags) const;

	// mount.cpp
	Step try_volume(const Superblock& sb);
	bool verify_new(Tree& t, const Ref& n, u64 txn);
	void reset();

	// ops.cpp, data.cpp
	template <class F> Step run(F&& f, bool counted = true);
	Tree& nodes() { return trees_[kTreeNodes]; }
	Tree* index(std::string_view name);
	// Extents of a file or of an attribute: `stream` is their key without the first block.
	struct Extents {
		i64 count = 0, blocks = 0; // how many more there are now
	};
	Extents enter(const KeyBuf& stream, u64 first, const Extent& x, const u8* sums);
	bool cut(const KeyBuf& stream, u64 keep, std::size_t most, Extents& change);
	Error enter_extent(u64 ino, u64 first, u64 blocks, u64 at, const u8* sums);
	Error cut_rest(u64 ino, Inode& n);
	Step finish_cut(u64 ino);
	bool unwritten_at(u64 ino, u64 block, u64& at, u64& blocks);
	u64 goal_of(u64 ino, u64 first);
	Error block_for_change(u64 ino, u64 block);
	Error attr_block(const KeyBuf& stream, u64 block, std::span<u8> out, std::vector<u64>& used);
	Error block_of(u64 ino, u64 block, u64 at, const u8* sum, Bytes& data);
	Step outline(u64 ino, bool counted);
	void send_data(u64 at, std::vector<u8>&& bytes, const KeyBuf& stream, u64 first);
	Error bury(u64 ino);
	Step build_index_step(Tree& t);
	Tree* scrub_tree(u64 id);
	void scrub_next_tree();
	void scrub_answer(const Io& io, bool ok);
	bool cover(const KeyBuf& stream, u64 block, u64& first, Extent& x, std::string& sums);

	BlockDevice& dev_;
	PageStore& pages_;
	Clock& clock_;
	Events& events_;
	Volume vol_{};
	BlockInfo disk_{};
	unsigned units_ = 8; // of the device in a block
	bool mounted_ = false, read_only_ = false, formatting_ = false;

	u64 open_ = 0, durable_ = 0, ops_ = 0, node_count_ = 0;
	u64 owner_ = 0; // whose nodes are changed now: open_, or the closing one during its commit
	std::map<u64, Tree> trees_;
	Tree root_tree_, space_tree_;
	std::vector<Ref>* dead_ = nullptr;
	std::vector<Ref> open_dead_;
	std::vector<Run> open_freed_;
	std::vector<Run>* freed_ = nullptr;
	std::set<u64> changed_;
	std::size_t dirty_nodes_ = 0, live_nodes_ = 0;
	u64 unplaced_ = 0; // blocks of dirty pages that have no place yet
	bool changed_any_ = false;

	RunSet tree_free_, usable_;
	RunSet keep_[2]; // places for the new nodes of Space and Root, for each copy
	std::deque<std::pair<u64, std::vector<Run>>> grace_;
	std::set<u32> touched_;
	std::map<u64, u64> hint_; // ino: behind what this commit wrote of it; 0: the trees' nodes

	bool dry_ = false, miss_ = false, failed_ = false;
	u32 next_id_ = 1;
	std::unordered_map<u32, Io> io_;
	std::deque<BlockRequest> outgoing_;
	std::unordered_map<u64, Ref> arrived_;
	struct Arrived { // a block of a read of several
		std::shared_ptr<const std::vector<u8>> of;
		u64 from = 0;
	};
	std::unordered_map<u64, Arrived> data_;
	std::set<u64> asked_;     // blocks that are wanted, and of which no request is made yet
	bool asked_later_ = true; // nobody waits for any of them
	bool later_ = false, hurry_ = false;
	std::map<u64, u32> data_writes_; // the first block of each that is on its way; its request
	// LLD-06.4 §4.9: writes that the medium did not take, and where; nobody writes there again
	// until the next mount.
	std::vector<Io> lost_;
	std::set<u64> bad_places_;
	unsigned tries_ = 0;
	std::vector<Heal> heal_;
	std::set<u64> reading_, bad_;
	std::size_t writes_open_ = 0;
	bool write_failed_ = false, flush_done_ = false;
	bool told_early_ = false; // only the control `sync-early` sets it
	unsigned supers_open_ = 0, supers_ok_ = 0;

	bool copying_ = false;
	u64 copied_ = 0, found_ = 0; // blocks: of this commit, and that were dirty at its start
	std::set<u64> passed_;       // places whose reads are of an owner that is no more
	Phase phase_ = Phase::Idle;
	bool want_commit_ = false;
	Closing closing_;
	Run spare_{}; // of the last superblock: the open transaction frees it
	u16 super_flags_ = 0;
	bool super_only_ = false;

	struct Scrubbing {
		struct Verdict {
			u8 sum[kSumSize] = {}; // of the node that was asked for
			unsigned open = 0;     // answers that are not there yet
			u8 bad = 0;            // bit c: copy c is bad
		};
		bool active = false;
		u64 tree = kTreeNodes;
		std::string key;              // the leaf that has it is the next
		std::set<u64> done;           // the nodes of the last path, by their first block
		std::map<u64, Verdict> nodes; // by their first block
		// The data of the leaf: the extent in work and the blocks of it that are done.
		std::string extent, asked_value;
		u64 block = 0, asked_at = 0, asked_from = 0;
		bool asked = false, answered = false;
		std::vector<bool> bad_blocks;
		u64 last = 0;  // what a pass that is stopped puts back
		u64 since = 0; // reads since the place was last given to a commit
		ScrubStat stat;
	};
	Scrubbing scrub_;
	std::vector<ScrubBad> scrub_bad_;
	std::vector<std::string> space_heal_; // keys of Space whose path the commit writes again

	std::map<u64, unsigned> held_;
	std::set<u64> orphans_;
	bool orphans_read_ = false;
	u64 short_ = 0;       // blocks that the last operation lacked
	bool hasten_ = false; // the next commit is made for the room that it brings

	// mount
	std::vector<Superblock> slots_;
	unsigned slots_open_ = 0;
	bool slots_asked_ = false, super_sent_ = false;
	bool unsupported_ = false, clean_sent_ = false;
	unsigned format_stage_ = 0;
	Superblock pending_super_{};
	u64 newest_seen_ = 0;
	std::size_t candidate_ = 0;
	MountOptions mount_options_;
	u64 mounted_txn_ = 0;
};

} // namespace kaos::kfs
