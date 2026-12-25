// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// From a path to a fid (LLD-06.2 §4.1, §4.5, §5.1): the team's mounts, its session with each
// volume, and what crossing a mount has found. No libroot, no libbe, no heap. Any thread may use
// it. libroot's descriptors and the Storage Kit both stand on the team's one Namespace.
#pragma once

#include <kaos/fs/session.hpp>

namespace kaos::fs {

inline constexpr uint32_t kVolumesMax = 16, kMountsMax = 16, kCrossedMax = 32, kHopsMax = 40;

// A flag of open() and open_at() that no server sees: of the rights that are asked for, those
// that the way there does not have are left out, and the call is not refused for them.
inline constexpr uint32_t kOpenMost = uint32_t{1} << 31;

struct Fid {
	uint32_t volume = 0, number = 0;
	explicit operator bool() const { return volume != 0; }
};

// What open_at() found that no mount has: an absolute path, after the links on the way. It may be a
// directory above mounts, which only the namespace knows of (LLD-10.1 §4.3).
struct Unmounted {
	uint32_t size = 0; // 0: there was no such path
	char text[KAOS_FS_PATH_MAX + 4]{};
	std::string_view view() const { return {text, size}; }
};

// A team has one session with each volume, whoever in it asks: so its fid numbers are divided.
enum class Numbers : uint8_t { Program, RuntimeLoader };

class Namespace
{
  public:
	// `vfs` is slot 4: it stays the caller's.
	explicit Namespace(kaos_handle_t vfs = 0, Numbers whose = Numbers::Program)
	    : vfs_(vfs), whose_(whose)
	{
	}
	~Namespace();
	Namespace(const Namespace&) = delete;
	Namespace& operator=(const Namespace&) = delete;
	void set_vfs(kaos_handle_t vfs) { vfs_ = vfs; }

	// A mount of the team's namespace (LLD-03.1 §3.4): `path` is absolute, without a `/` at its
	// end but for the root. The export is the namespace's to close from here on.
	status_t add_mount(std::string_view path, uint32_t volume, kaos_handle_t exported,
	                   uint32_t rights = 0);
	// A service's: what the vfs says its namespace is.
	status_t load(const Caller& me);

	// `path` is absolute. The fid is to be closed with close().
	status_t open(const Caller& me, std::string_view path, uint32_t flags, uint32_t rights,
	              uint32_t mode, Fid& out, kaos_node_info* info = nullptr);
	// The same from a directory that is open: `path` is relative, and may be empty for the
	// directory itself with other rights. An absolute path is open()'s.
	status_t open_at(const Caller& me, Fid from, std::string_view path, uint32_t flags,
	                 uint32_t rights, uint32_t mode, Fid& out, kaos_node_info* info = nullptr,
	                 Unmounted* unmounted = nullptr);
	status_t close(const Caller& me, Fid fid);
	// The path of the n-th mount of a volume in this namespace, empty for `/`; false: there are
	// fewer.
	bool mount_path(uint32_t volume, uint32_t n, std::string_view& path) const;
	// The path of the n-th of all mounts.
	bool mount_path(uint32_t n, std::string_view& path) const;
	// The n-th mount as it was added, for a team that is to have it too: the export stays the
	// namespace's. False: there are fewer.
	struct Export {
		const char* path; // with a NUL
		uint32_t volume, rights;
		kaos_handle_t directory;
	};
	bool mount_export(uint32_t n, Export& out);
	// An export, as a fid of this team in its volume. The badge stays the caller's.
	status_t redeem(const Caller& me, kaos_handle_t exported, uint32_t to_volume, Fid& out);
	// A fid's path in this namespace, with a NUL: the mount through which the node is found,
	// and its path below that. B_ENTRY_NOT_FOUND: it has no name any more, or none here.
	status_t path_of(const Caller& me, Fid fid, std::span<char> to, size_t& size);
	// A new fid of a volume's root as this team reaches it: where it crossed to it, or its
	// mount. kEntryNotFound: the team has not been there.
	status_t volume_root(const Caller& me, uint32_t volume, Fid& out);
	// Null: the vfs gives no session with it.
	Session* session(const Caller& me, uint32_t volume);
	// A fid of `/dev`: the driver's badge, the caller's to close (LLD-05.4 goes on from there).
	status_t device(const Caller& me, Fid fid, uint32_t access, uint32_t& device_class,
	                kaos_handle_t& driver);

	// Notices of volumes that are mounted and unmounted (LLD-06.6): the ring is made, and all
	// of them are asked for, with `cookie`. Again after the vfs was started again.
	status_t watch_mounts(const Caller& me, uint64_t cookie);
	// The system's volumes, one for each call: `cursor` 0 at first, 0 in `next` at the end.
	status_t volumes(const Caller& me, uint64_t cursor, uint64_t& next, kaos_fs_info& out);
	NoticePort& mount_notices() { return mount_notes_; }

	// For a session's own calls with a number of this namespace's.
	status_t take_number(const Caller& me, uint32_t volume, uint32_t& number);
	void give_number(uint32_t volume, uint32_t number);
	// The next number behind `after` that is taken (0: the first); 0: none. By the time it is
	// used it may be another's: look at what it opens.
	uint32_t next_number(uint32_t volume, uint32_t after);

	// Each session's, and for the vfs: ns, or 0 for ever. Before the first use.
	uint64_t patience = 0;

  private:
	struct Volume {
		uint32_t id = 0;
		Session session;
		uint64_t used[KAOS_FS_FIDS_PER_SESSION / 64]{}; // fid numbers that are taken
	};
	struct Mount {
		uint32_t path_size = 0, volume = 0, rights = 0;
		kaos_handle_t exported = 0;
		Fid root; // redeemed at its first use
		char path[256]{};
	};
	struct Crossed { // a mount id of a volume's server, or 0 for what is above the volume
		uint32_t from = 0, mount = 0;
		Fid to;
	};

	// open_at()'s work. `up`: a relative path left what `from` can reach, and it is to be walked
	// from the mount.
	status_t walk(const Caller& me, Fid from, std::string_view path, uint32_t flags,
	              uint32_t rights, uint32_t mode, Fid& out, kaos_node_info* info,
	              Unmounted* unmounted, bool& up);
	Volume* volume(const Caller& me, uint32_t id);
	bool take(Volume& v, uint32_t& number) const;
	status_t vfs_call(const Caller& me, uint64_t tag, uint32_t words, uint32_t caps,
	                  uint32_t& count, uint32_t& got) const;
	status_t cross(const Caller& me, Fid covered, uint32_t mount, bool can_export,
	               std::string_view again, Fid from, uint32_t links, Fid& out);
	static constexpr uint32_t kAbove = uint32_t{1} << 31; // of Crossed::mount: no volume has such
	status_t above(const Caller& me, uint32_t of, Fid& out, uint32_t nth = 0);
	// path_of()'s work: `at` is above the node, whose path from there is behind `begin`.
	struct Climb;
	status_t climb(const Caller& me, Climb& c, Fid at, size_t begin, uint32_t hop);
	const Crossed* crossed(uint32_t from, uint32_t mount) const;

	kaos_handle_t vfs_;
	Numbers whose_;
	NoticePort mount_notes_;
	service::Lock lock_;
	Volume volumes_[kVolumesMax];
	Mount mounts_[kMountsMax];
	Crossed crossed_[kCrossedMax];
	uint32_t mount_count_ = 0, crossed_count_ = 0;
	status_t refused_ = 0; // why volume() had none
};

} // namespace kaos::fs
