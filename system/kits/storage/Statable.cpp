// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "../app/message/caps.hpp"
#include "private/storage.hpp"

#include <Node.h>
#include <Statable.h>
#include <Volume.h>

using namespace BPrivate::Storage;

namespace {

// The node of a statable, open for one call.
struct Opened {
	Fid fid;
	bool close = false;
	status_t status;
	Opened(status_t s, uint32 volume, uint32 number, bool close_)
	    : fid{volume, number}, close(close_), status(s)
	{
	}
	~Opened()
	{
		if (close) {
			BPrivate::Storage::close(fid);
		}
	}
	Opened(const Opened&) = delete;
	Opened& operator=(const Opened&) = delete;
};

} // namespace

#define OPENED(name)                                                                               \
	uint32 volume_ = 0, number_ = 0;                                                               \
	bool close_ = false;                                                                           \
	const status_t opened_ = node_of(&volume_, &number_, &close_);                                 \
	const Opened name(opened_, volume_, number_, opened_ == B_OK && close_);                       \
	if (opened_ != B_OK) {                                                                         \
		return opened_;                                                                            \
	}

BStatable::BStatable() = default;
BStatable::~BStatable() = default;
BStatable::BStatable(const BStatable&) = default;
BStatable& BStatable::operator=(const BStatable&) = default;

bool BStatable::IsFile() const
{
	struct stat st; // NOLINT(cppcoreguidelines-pro-type-member-init): filled in
	return GetStat(&st) == B_OK && S_ISREG(st.st_mode);
}
bool BStatable::IsDirectory() const
{
	struct stat st; // NOLINT(cppcoreguidelines-pro-type-member-init): filled in
	return GetStat(&st) == B_OK && S_ISDIR(st.st_mode);
}
bool BStatable::IsSymLink() const
{
	struct stat st; // NOLINT(cppcoreguidelines-pro-type-member-init): filled in
	return GetStat(&st) == B_OK && S_ISLNK(st.st_mode);
}

status_t BStatable::GetNodeRef(node_ref* ref) const
{
	if (ref == nullptr) {
		return B_BAD_VALUE;
	}
	OPENED(node)
	kaos_node_info info{};
	if (const status_t s = stat(node.fid, info); s != B_OK) {
		return s;
	}
	node_ref made(dev_t(info.volume), ino_t(info.ino));
	// What opens it goes along, if this one may hand it on.
	kaos_handle_t badge = 0;
	if ((info.rights & KAOS_FS_EXPORT) != 0 &&
	    session(node.fid.volume)
	            ->export_node(me(), node.fid.number, info.rights & kRefRights, badge) == B_OK) {
		made.cap = new (std::nothrow) BPrivate::SharedHandle(badge);
		if (made.cap == nullptr) {
			BPrivate::close_handle(badge);
			return B_NO_MEMORY;
		}
	}
	*ref = made;
	return B_OK;
}

namespace {

status_t get(const BStatable& of, struct stat& st)
{
	return of.GetStat(&st);
}

} // namespace

status_t BStatable::GetOwner(uid_t* owner) const
{
	struct stat st; // NOLINT(cppcoreguidelines-pro-type-member-init): filled in
	const status_t s = owner != nullptr ? get(*this, st) : B_BAD_VALUE;
	if (s == B_OK) {
		*owner = st.st_uid;
	}
	return s;
}
status_t BStatable::GetGroup(gid_t* group) const
{
	struct stat st; // NOLINT(cppcoreguidelines-pro-type-member-init): filled in
	const status_t s = group != nullptr ? get(*this, st) : B_BAD_VALUE;
	if (s == B_OK) {
		*group = st.st_gid;
	}
	return s;
}
status_t BStatable::GetPermissions(mode_t* permissions) const
{
	struct stat st; // NOLINT(cppcoreguidelines-pro-type-member-init): filled in
	const status_t s = permissions != nullptr ? get(*this, st) : B_BAD_VALUE;
	if (s == B_OK) {
		*permissions = st.st_mode & 07777;
	}
	return s;
}
status_t BStatable::GetSize(off_t* size) const
{
	struct stat st; // NOLINT(cppcoreguidelines-pro-type-member-init): filled in
	const status_t s = size != nullptr ? get(*this, st) : B_BAD_VALUE;
	if (s == B_OK) {
		*size = st.st_size;
	}
	return s;
}
status_t BStatable::GetModificationTime(time_t* mtime) const
{
	struct stat st; // NOLINT(cppcoreguidelines-pro-type-member-init): filled in
	const status_t s = mtime != nullptr ? get(*this, st) : B_BAD_VALUE;
	if (s == B_OK) {
		*mtime = st.st_mtim.tv_sec;
	}
	return s;
}
status_t BStatable::GetAccessTime(time_t* atime) const
{
	struct stat st; // NOLINT(cppcoreguidelines-pro-type-member-init): filled in
	const status_t s = atime != nullptr ? get(*this, st) : B_BAD_VALUE;
	if (s == B_OK) {
		*atime = st.st_atim.tv_sec;
	}
	return s;
}
// struct stat has no time of creation: the node is asked.
status_t BStatable::GetCreationTime(time_t* ctime) const
{
	if (ctime == nullptr) {
		return B_BAD_VALUE;
	}
	OPENED(node)
	kaos_node_info info{};
	const status_t s = stat(node.fid, info);
	if (s == B_OK) {
		*ctime = time_t(info.created / 1'000'000'000);
	}
	return s;
}

namespace {

status_t set(Fid fid, uint32 mask, const kaos_node_info& with)
{
	kaos::fs::Session* const s = session(fid.volume);
	return s == nullptr ? B_NO_INIT : s->set_stat(me(), fid.number, mask, with);
}

} // namespace

status_t BStatable::SetOwner(uid_t owner)
{
	OPENED(node)
	kaos_node_info with{};
	with.uid = owner;
	return set(node.fid, KAOS_FS_SET_UID, with);
}
status_t BStatable::SetGroup(gid_t group)
{
	OPENED(node)
	kaos_node_info with{};
	with.gid = group;
	return set(node.fid, KAOS_FS_SET_GID, with);
}
status_t BStatable::SetPermissions(mode_t permissions)
{
	OPENED(node)
	kaos_node_info with{};
	with.mode = permissions & 07777;
	return set(node.fid, KAOS_FS_SET_MODE, with);
}
status_t BStatable::SetModificationTime(time_t mtime)
{
	OPENED(node)
	kaos_node_info with{};
	with.modified = int64(mtime) * 1'000'000'000;
	return set(node.fid, KAOS_FS_SET_MODIFIED, with);
}
status_t BStatable::SetCreationTime(time_t ctime)
{
	OPENED(node)
	kaos_node_info with{};
	with.created = int64(ctime) * 1'000'000'000;
	return set(node.fid, KAOS_FS_SET_CREATED, with);
}
status_t BStatable::SetAccessTime(time_t atime)
{
	OPENED(node)
	kaos_node_info with{};
	with.accessed = int64(atime) * 1'000'000'000;
	return set(node.fid, KAOS_FS_SET_ACCESSED, with);
}

status_t BStatable::GetVolume(BVolume* volume) const
{
	struct stat st; // NOLINT(cppcoreguidelines-pro-type-member-init): filled in
	const status_t s = volume != nullptr ? get(*this, st) : B_BAD_VALUE;
	return s == B_OK ? volume->SetTo(st.st_dev) : s;
}
