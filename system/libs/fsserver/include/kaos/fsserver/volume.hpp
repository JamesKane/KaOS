// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What a file system implements (LLD-06.2 §5.2). No function waits: one that needs blocks which
// are not there asks for them and says Miss, and is called again with the same arguments. What it
// lacks answers B_NOT_SUPPORTED, and a change on a volume that cannot change B_READ_ONLY_DEVICE.
#pragma once

#include <cstdint>
#include <functional>
#include <kaos/fs/protocol.h>
#include <span>
#include <string>
#include <string_view>

namespace kaos::fsserver {

using Ino = uint64_t;

// status_t's values that the library itself answers with (Errors.h has them all).
inline constexpr int32_t kGeneral = INT32_MIN, kStorage = kGeneral + 0x6000,
                         kPosix = kGeneral + 0x7000;
inline constexpr int32_t kOk = 0, kNoMemory = kGeneral + 0, kIoError = kGeneral + 1,
                         kBadValue = kGeneral + 5, kBusy = kGeneral + 14,
                         kNotAllowed = kGeneral + 15, kFileError = kStorage + 0,
                         kFileExists = kStorage + 2, kEntryNotFound = kStorage + 3,
                         kNameTooLong = kStorage + 4, kNotADirectory = kStorage + 5,
                         kDirectoryNotEmpty = kStorage + 6, kDeviceFull = kStorage + 7,
                         kReadOnlyDevice = kStorage + 8, kIsADirectory = kStorage + 9,
                         kCrossDeviceLink = kStorage + 11, kLinkLimit = kStorage + 12,
                         kIllegalSequence = kPosix + 38, kBufferOverflow = kPosix + 41,
                         kNotSupported = kPosix + 43;

struct Step {
	enum Kind : uint8_t { Done, Failed, Miss };
	Kind kind = Done;
	int32_t status = kOk;
	bool done() const { return kind == Done; }
	bool miss() const { return kind == Miss; }
	static Step fail(int32_t status) { return {Failed, status}; }
	static Step missed() { return {Miss, kOk}; }
};

struct DirEntry {
	Ino ino = 0; // 0: the end
	uint8_t type = 0;
	std::string name;
	uint64_t next = 0; // the cookie of the entry after this one
};
struct AttrEntry {
	std::string name; // empty: the end
	uint32_t type = 0;
	uint64_t size = 0;
	uint64_t next = 0;
};
struct IndexEntry {               // INDEX_LIST
	std::string name;             // empty: the end
	uint32_t type = 0, state = 0; // state: 0 ready, 1 being built, 2 being removed
	uint64_t entries = 0;
	uint32_t built = 0; // in thousandths
	uint64_t next = 0;
};
struct Change { // SET_STAT
	uint32_t mask = 0, mode = 0, uid = 0, gid = 0;
	uint64_t size = 0;
	int64_t created = 0, modified = 0, accessed = 0;
};

class Volume
{
  public:
	virtual ~Volume() = default;
	virtual Ino root() const = 0;
	virtual uint32_t capabilities() const = 0; // KAOS_FS_IS_*, KAOS_FS_HAS_*
	virtual Step info(kaos_fs_info& out) = 0;
	// `rights`, `volume` and the flag COVERED are the library's.
	virtual Step stat(Ino node, kaos_node_info& out) = 0;
	virtual Step lookup(Ino directory, std::string_view name, Ino& out) = 0;
	virtual Step parent(Ino directory, Ino& out) = 0; // of the root: the root
	// A name of the node and the directory that has it; of a directory, the one there is.
	virtual Step name_of(Ino /*node*/, Ino& /*directory*/, std::string& /*name*/)
	{
		return Step::fail(kNotSupported);
	}
	virtual Step read_dir(Ino directory, uint64_t cookie, DirEntry& out) = 0;
	virtual Step read_link(Ino /*node*/, std::string& /*text*/) { return Step::fail(kBadValue); }
	virtual Step read(Ino node, uint64_t offset, std::span<uint8_t> to, uint32_t& count) = 0;

	virtual Step create(Ino, std::string_view, uint32_t /*mode*/, std::string_view /*link's text*/,
	                    Ino&)
	{
		return Step::fail(kReadOnlyDevice);
	}
	virtual Step link(Ino, std::string_view, Ino) { return Step::fail(kReadOnlyDevice); }
	virtual Step remove(Ino, std::string_view) { return Step::fail(kReadOnlyDevice); }
	// Over what is there, if it is a file or an empty directory.
	virtual Step rename(Ino, std::string_view, Ino, std::string_view)
	{
		return Step::fail(kReadOnlyDevice);
	}
	virtual Step write(Ino, uint64_t, std::span<const uint8_t>, uint32_t&)
	{
		return Step::fail(kReadOnlyDevice);
	}
	virtual Step set_stat(Ino, const Change&) { return Step::fail(kReadOnlyDevice); }
	// Room for these bytes of a file, which is at least that long afterwards.
	virtual Step preallocate(Ino, uint64_t /*offset*/, uint64_t /*length*/)
	{
		return Step::fail(kNotSupported);
	}
	virtual Step sync(Ino, bool /*data_only*/) { return {}; }

	virtual Step attr_info(Ino, std::string_view, uint32_t& /*type*/, uint64_t& /*size*/)
	{
		return Step::fail(kEntryNotFound);
	}
	virtual Step attr_read(Ino, std::string_view, uint64_t, std::span<uint8_t>, uint32_t& /*type*/,
	                       uint64_t& /*size*/, uint32_t& /*count*/)
	{
		return Step::fail(kEntryNotFound);
	}
	virtual Step attr_write(Ino, std::string_view, uint32_t /*type*/, uint64_t,
	                        std::span<const uint8_t>, bool /*truncate*/, uint32_t& /*count*/)
	{
		return Step::fail(kReadOnlyDevice);
	}
	virtual Step attr_remove(Ino, std::string_view) { return Step::fail(kReadOnlyDevice); }
	virtual Step attr_rename(Ino, std::string_view, std::string_view)
	{
		return Step::fail(kReadOnlyDevice);
	}
	virtual Step attr_list(Ino, uint64_t /*cookie*/, AttrEntry& out)
	{
		out.name.clear();
		return {};
	}

	// MAP (LLD-06.8 §4.7): the memory that has the offset, as a handle that goes to the client
	// and is its own from then on. `first`, `bytes`: the part of the file that it is.
	virtual Step map(Ino, uint64_t /*offset*/, bool /*write*/, uint64_t& /*first*/,
	                 uint64_t& /*bytes*/, uint64_t& /*memory*/)
	{
		return Step::fail(kNotSupported);
	}

	// Indexes and what a query walks (LLD-06.5). A volume without indexes has none of these, and
	// its queries are scans.
	virtual Step index_create(std::string_view, uint32_t /*type*/)
	{
		return Step::fail(kNotSupported);
	}
	virtual Step index_remove(std::string_view) { return Step::fail(kNotSupported); }
	virtual Step index_list(uint64_t /*cookie*/, IndexEntry& out)
	{
		out.name.clear();
		return {};
	}
	// False: there is none of that name.
	virtual bool index_info(std::string_view, uint32_t& /*type*/, bool& /*ready*/) { return false; }
	// The first key behind `after` in the index that is `wanted`, with the node's number as its
	// last 8 bytes; empty: the end. `wanted` may be asked about a key more than once.
	using Wanted = std::function<bool(std::string_view key)>;
	virtual Step index_next(std::string_view, std::span<const uint8_t> /*after*/, std::string& key,
	                        const Wanted& /*wanted*/)
	{
		key.clear();
		return Step::fail(kNotSupported);
	}
	// What is asked from now on may read the disk behind what others wait for: a scan.
	virtual void behind(bool /*on*/) {}
	// The node with the next number behind `after`; 0: the end.
	virtual Step node_next(Ino /*after*/, Ino& out)
	{
		out = 0;
		return Step::fail(kNotSupported);
	}
	// Each name of a node. `cookie`: 0 for the first, then what the call before gave; `next`
	// 0: this was the last. A directory of 0: the node has no name.
	virtual Step names_of(Ino node, uint64_t cookie[2], Ino& directory, std::string& name,
	                      bool& more)
	{
		more = false;
		directory = 0;
		if (cookie[0] != 0) {
			return {};
		}
		const Step s = name_of(node, directory, name);
		cookie[0] = 1;
		if (!s.done() && !s.miss()) {
			directory = 0;
			return {};
		}
		return s;
	}

	// The scrub (LLD-06.4 §4.11): to start or to stop it, and what it is doing. `bad`: the bad
	// blocks of files from the number `from` on, as many as there is room for; `count`: so many.
	virtual Step scrub(bool /*start*/) { return Step::fail(kNotSupported); }
	// May the volume do by itself what can wait? Not on battery.
	virtual Step automatic(bool /*on*/) { return Step::fail(kNotSupported); }
	virtual Step scrub_state(uint64_t /*from*/, std::span<kaos_fs_bad> /*bad*/, size_t& /*count*/,
	                         kaos_fs_tend& /*out*/)
	{
		return Step::fail(kNotSupported);
	}

	// How many pages the vfs lets this server's cache have (LLD-06.8 §2).
	virtual void memory_share(uint64_t /*pages*/) {}

	// After a Miss: until something that was asked for may have come.
	virtual void pump() {}
	// A server that has other work while a call waits says which call it is about to ask, for the
	// first time or again. True: the volume takes part: what misses is to be asked again when the
	// server has seen the disk answer. False: pump() until it is there.
	virtual bool begin(uint64_t /*call*/) { return false; }
	virtual void end(uint64_t /*call*/, bool /*answered*/) {}
	// A node that a fid or an export has stays, also without a name.
	virtual void hold(Ino) {}
	virtual void release(Ino) {}
	virtual bool exists(Ino node)
	{
		kaos_node_info i{};
		return stat(node, i).done();
	}
	// The transaction that is open, and the last that is durable: for writes that were lost.
	virtual uint64_t open_txn() const { return 0; }
	virtual uint64_t durable_txn() const { return 0; }
	// The last one that was there when the volume was mounted: a mount may commit too.
	virtual uint64_t mounted_txn() const { return durable_txn(); }
	// Somebody waits for what a commit brings (LLD-06.5 §4.7): commits come more often.
	virtual void live(bool /*on*/) {}
	// Who is asked about a change that no call made: what a mapping has stored gives the file a
	// new time. `change` makes it; it is not called if the answer is a miss.
	class Observer
	{
	  public:
		virtual Step storing(Ino node, const std::function<Step()>& change) = 0;

	  protected:
		~Observer() = default;
	};
	Observer* observer = nullptr;
};

} // namespace kaos::fsserver
