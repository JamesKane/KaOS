// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BVolumeRoster, <fs_info.h> and <fs_index.h>: the system's volumes and a volume's indexes
// (HLD-06 §5.2, LLD-06.5 §4.1).
#include "private/storage.hpp"

#include <Entry.h>
#include <NodeMonitor.h>
#include <Volume.h>
#include <VolumeRoster.h>
#include <cstring>
#include <fs_index.h>
#include <fs_info.h>

using namespace BPrivate::Storage;

namespace BPrivate {
struct VolumeRosterData {
	uint64 cursor = 0;
	bool done = false;
	BMessenger target;
};
} // namespace BPrivate

namespace {

// One volume of the vfs's list. `next` 0: it was the last.
status_t listed(uint64 cursor, uint64& next, kaos_fs_info& info)
{
	kaos::fs::Namespace* const ns = names();
	return ns != nullptr ? ns->volumes(me(), cursor, next, info) : B_NO_INIT;
}

void copy_text(char* to, size_t room, const char* from)
{
	const size_t size = std::min(std::strlen(from), room - 1);
	std::memcpy(to, from, size);
	to[size] = 0;
}

} // namespace

dev_t dev_for_path(const char* path)
{
	struct stat st; // NOLINT(cppcoreguidelines-pro-type-member-init): filled in
	const BEntry entry(path, true);
	if (const status_t s = entry.InitCheck(); s != B_OK) {
		return dev_t(s);
	}
	const status_t s = entry.GetStat(&st);
	return s == B_OK ? dev_t(st.st_dev) : dev_t(s);
}

dev_t next_dev(int32* pos)
{
	if (pos == nullptr || *pos < 0) {
		return dev_t(B_BAD_VALUE);
	}
	uint64 next = 0;
	kaos_fs_info info{};
	if (const status_t s = listed(uint64(*pos), next, info); s != B_OK) {
		*pos = -1;
		return dev_t(s == B_ENTRY_NOT_FOUND ? B_BAD_VALUE : s);
	}
	*pos = next == 0 ? -1 : int32(next);
	return dev_t(info.volume);
}

status_t fs_stat_dev(dev_t dev, fs_info* info)
{
	if (info == nullptr || int32(dev) <= 0) {
		return B_BAD_VALUE;
	}
	kaos_fs_info own{};
	kaos::fs::Session* const s = session(uint32(dev));
	if (s == nullptr || s->info(me(), own) != B_OK) {
		// Not this team's to reach: what the vfs says of it.
		uint64 next = 0;
		if (const status_t found = listed(uint64(dev), next, own);
		    found != B_OK || own.volume != uint32(dev)) {
			return found != B_OK ? found : B_BAD_VALUE;
		}
	}
	*info = {};
	info->dev = dev;
	info->root = ino_t(own.root);
	info->flags = own.flags;
	info->block_size = off_t(own.block_size);
	info->io_size = off_t(own.block_size);
	info->total_blocks = off_t(own.blocks);
	info->free_blocks = off_t(own.free_blocks);
	info->total_nodes = off_t(own.nodes);
	info->free_nodes = off_t(own.free_nodes);
	own.volume_name[sizeof own.volume_name - 1] = 0;
	own.fs_name[sizeof own.fs_name - 1] = 0;
	copy_text(info->volume_name, sizeof info->volume_name, own.volume_name);
	copy_text(info->fsh_name, sizeof info->fsh_name, own.fs_name);
	return B_OK;
}

// ---- BVolumeRoster ----

BVolumeRoster::BVolumeRoster() : fData(new BPrivate::VolumeRosterData)
{
}
BVolumeRoster::~BVolumeRoster()
{
	StopWatching();
	delete fData;
}

status_t BVolumeRoster::GetNextVolume(BVolume* volume)
{
	if (volume == nullptr) {
		return B_BAD_VALUE;
	}
	while (!fData->done) {
		uint64 next = 0;
		kaos_fs_info info{};
		if (const status_t s = listed(fData->cursor, next, info); s != B_OK) {
			fData->done = true;
			return s == B_ENTRY_NOT_FOUND ? B_BAD_VALUE : s;
		}
		fData->cursor = next;
		fData->done = next == 0;
		if (volume->SetTo(dev_t(info.volume)) == B_OK) {
			return B_OK;
		}
	}
	return B_BAD_VALUE;
}

void BVolumeRoster::Rewind()
{
	fData->cursor = 0;
	fData->done = false;
}

status_t BVolumeRoster::GetBootVolume(BVolume* volume)
{
	if (volume == nullptr) {
		return B_BAD_VALUE;
	}
	const dev_t dev = dev_for_path("/system");
	return int32(dev) > 0 ? volume->SetTo(dev) : status_t(dev);
}

status_t BVolumeRoster::StartWatching()
{
	return StartWatching(be_app_messenger);
}

status_t BVolumeRoster::StartWatching(BMessenger target)
{
	StopWatching();
	const status_t s = watch_volume(-1, B_WATCH_MOUNT, target);
	if (s == B_OK) {
		fData->target = std::move(target);
	}
	return s;
}

void BVolumeRoster::StopWatching()
{
	if (fData->target.IsValid()) {
		(void)stop_watching(fData->target);
		fData->target = BMessenger();
	}
}

BMessenger BVolumeRoster::Messenger() const
{
	return fData->target;
}

// ---- Indexes ----

namespace {

// The volume's root as this team reaches it, for one call.
template <typename Call> status_t at_root(dev_t device, const char* name, Call call)
{
	if (name == nullptr || name[0] == 0 || int32(device) <= 0) {
		return B_BAD_VALUE;
	}
	kaos::fs::Namespace* const ns = names();
	if (ns == nullptr) {
		return B_NO_INIT;
	}
	Fid root;
	if (const status_t s = ns->volume_root(me(), uint32(device), root); s != B_OK) {
		return s;
	}
	kaos::fs::Session* const s = session(root.volume);
	const status_t done = s != nullptr ? call(*s, root.number) : B_NO_INIT;
	close(root);
	return done;
}

} // namespace

status_t fs_create_index(dev_t device, const char* name, uint32 type, uint32 flags)
{
	if (flags != 0) {
		return B_BAD_VALUE;
	}
	return at_root(device, name, [&](kaos::fs::Session& s, uint32 root) {
		return s.index_create(me(), root, name, type);
	});
}

status_t fs_remove_index(dev_t device, const char* name)
{
	return at_root(device, name, [&](kaos::fs::Session& s, uint32 root) {
		return s.index_remove(me(), root, name);
	});
}

status_t fs_next_index(dev_t device, uint64* cookie, char* name)
{
	kaos::fs::Session* const s = int32(device) > 0 ? session(uint32(device)) : nullptr;
	if (s == nullptr || cookie == nullptr || name == nullptr) {
		return B_BAD_VALUE;
	}
	if (*cookie == UINT64_MAX) {
		return B_ENTRY_NOT_FOUND;
	}
	uint64 next = 0;
	kaos::fs::IndexInfo one;
	if (const status_t got = s->index_list(me(), *cookie, next, one); got != B_OK) {
		*cookie = UINT64_MAX;
		return got;
	}
	*cookie = next == 0 ? UINT64_MAX : next;
	copy_text(name, B_ATTR_NAME_LENGTH + 1, one.name);
	return B_OK;
}

status_t fs_stat_index(dev_t device, const char* name, index_info* info)
{
	kaos::fs::Session* const s = int32(device) > 0 ? session(uint32(device)) : nullptr;
	if (s == nullptr || name == nullptr || info == nullptr) {
		return B_BAD_VALUE;
	}
	for (uint64 cookie = 0;;) {
		uint64 next = 0;
		kaos::fs::IndexInfo one;
		if (const status_t got = s->index_list(me(), cookie, next, one); got != B_OK) {
			return got;
		}
		if (std::strcmp(one.name, name) == 0) {
			*info = {};
			info->type = one.type;
			info->size = off_t(one.entries);
			return B_OK;
		}
		if (next == 0) {
			return B_ENTRY_NOT_FOUND;
		}
		cookie = next;
	}
}
