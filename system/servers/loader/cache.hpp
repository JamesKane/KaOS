// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The loader's memory of what it has loaded, and for whom (LLD-03.3 §4.3, §4.6). An image is found
// by its file (volume, node and the version of its contents) or by its contents. It makes no
// system call and has no lock: the caller holds one, and closes what take_dead() gives, later.
#pragma once

#include "image.hpp"

#include <list>
#include <memory>
#include <unordered_map>
#include <vector>

namespace kaos::loader {

inline constexpr uint64_t kSessionImages = 1024, kSessionText = kTextMax;
inline constexpr uint32_t kFamilyShares = 4; // a tool with all it started: so many times one share
inline constexpr size_t kFilesOfImage = 64;  // more copies of one content are read again
// The ids below are the boot image's: an entry's index and one.
inline constexpr uint64_t kFirstId = uint64_t{1} << 32;

struct FileKey {
	uint64_t volume = 0, node = 0;
	bool operator==(const FileKey&) const = default;
};

// Of a file and not of an image, as its digest is.
struct Resources {
	kaos_handle_t memory = 0; // 0: it has none
	uint64_t size = 0;
};

struct Entry {
	Image image; // its handles are the cache's
	uint64_t bytes = 0;
	Hash content{};
	uint32_t sessions = 0; // that use it
	uint32_t pins = 0;     // answers that are on their way
	std::vector<FileKey> files;
	std::list<Entry*>::iterator idle_at;
	bool idle = false;
};

class Cache
{
  public:
	struct Limits {
		uint64_t idle = 0; // bytes that no team uses
		uint64_t text = kSessionText, images = kSessionImages;
	};
	explicit Cache(const Limits& limits) : limits_(limits) {}

	// ---- Sessions: a team each ----
	// `family`: of the first tool that opened one for another; 0: of its own.
	struct Session {
		uint32_t flags = 0;
		uint64_t team = 0, family = 0;
		std::unordered_map<uint64_t, uint32_t> uses; // by the image's id: how many loads
	};
	Session& open(uint64_t key, uint32_t flags, uint64_t team, uint64_t family);
	Session* find(uint64_t key);
	void gone(uint64_t key);
	// The family that a session opened by `key` belongs to: from now on `key` does too.
	uint64_t family_of(uint64_t key);
	size_t sessions() const { return sessions_.size(); }

	// ---- Images ----
	// Null: not known, or of another version. With `digest`, one whose file's digest is known.
	// The same with `rsrc`; the handle stays the cache's.
	Entry* by_file(FileKey file, uint64_t version, Hash* digest, Resources* rsrc = nullptr);
	Entry* by_content(const Hash& content);
	Entry& add(const Image& image, uint64_t bytes, const Hash& content);
	// `file` has this version of its contents. `digest`: null if nobody asked for it.
	// The handle of `rsrc` is the cache's then.
	void identify(FileKey file, uint64_t version, Entry& e, const Hash* digest,
	              const Resources* rsrc = nullptr);
	void forget_volume(uint64_t volume);

	// One use more. False: that is above its share. A session that is gone has none.
	bool use(uint64_t session, Entry& e);
	// One less. An id that it does not use is nothing.
	void release(uint64_t session, uint64_t id);
	Entry* used_by(uint64_t session, uint64_t id);
	// While an answer has its handles.
	static void pin(Entry& e) { e.pins++; }
	void unpin(Entry& e);

	void trim(uint64_t most);
	void trim() { trim(limits_.idle); }
	size_t images() const { return entries_.size(); }
	uint64_t idle_bytes() const { return idle_bytes_; }
	std::vector<kaos_handle_t> take_dead() { return std::move(dead_); }

  private:
	struct FileHash {
		size_t operator()(const FileKey& k) const
		{
			return size_t((k.volume * 0x9E37'79B9'7F4A'7C15 ^ k.node) * 0x9E37'79B9'7F4A'7C15);
		}
	};
	struct ContentHash {
		size_t operator()(const Hash& h) const;
	};
	struct File {
		uint64_t version = 0;
		Entry* entry = nullptr;
		bool has_digest = false, has_rsrc = false;
		Hash digest{};
		Resources rsrc;
	};
	using Files = std::unordered_map<FileKey, File, FileHash>;
	struct Share {
		uint64_t bytes = 0, images = 0;
	};
	Share share_of(const Session& s) const;
	void left(Entry& e); // a use or a pin is no more
	void busy(Entry& e);
	void drop(Entry& e);
	void forget(FileKey file, const Entry& e);
	Files::iterator erase(Files::iterator it);
	void drop_rsrc(File& f);
	void grow(Entry& e, uint64_t bytes);

	Limits limits_;
	std::unordered_map<uint64_t, Session> sessions_;
	std::unordered_map<uint64_t, std::vector<uint64_t>> families_;
	std::unordered_map<uint64_t, std::unique_ptr<Entry>> entries_;
	Files files_;
	std::unordered_map<Hash, Entry*, ContentHash> contents_;
	std::list<Entry*> idle_; // the one that was used last is the last
	uint64_t idle_bytes_ = 0, next_id_ = kFirstId;
	std::vector<kaos_handle_t> dead_;
};

} // namespace kaos::loader
