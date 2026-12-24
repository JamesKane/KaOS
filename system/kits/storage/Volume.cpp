// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BVolume: a volume's INFO (HLD-06 §5.2).
#include "private/storage.hpp"

#include <Directory.h>
#include <Volume.h>
#include <cstring>

using namespace BPrivate::Storage;

namespace {

bool info_of(dev_t device, kaos_fs_info& info)
{
	kaos::fs::Session* const s = int32(device) > 0 ? session(uint32(device)) : nullptr;
	return s != nullptr && s->info(me(), info) == B_OK;
}

} // namespace

BVolume::BVolume() : fDevice(B_NO_INIT)
{
}
BVolume::BVolume(dev_t device) : fDevice(B_NO_INIT)
{
	(void)SetTo(device);
}
BVolume::BVolume(const BVolume& volume) = default;
BVolume::~BVolume() = default;
BVolume& BVolume::operator=(const BVolume& volume) = default;

status_t BVolume::InitCheck() const
{
	return fDevice < 0 ? fDevice : B_OK;
}

status_t BVolume::SetTo(dev_t device)
{
	kaos_fs_info info{};
	fDevice = info_of(device, info) ? int32(device) : B_BAD_VALUE;
	return InitCheck();
}

void BVolume::Unset()
{
	fDevice = B_NO_INIT;
}

dev_t BVolume::Device() const
{
	return fDevice < 0 ? -1 : fDevice;
}

status_t BVolume::GetRootDirectory(BDirectory* directory) const
{
	if (InitCheck() != B_OK || directory == nullptr) {
		return InitCheck() != B_OK ? InitCheck() : B_BAD_VALUE;
	}
	Fid root;
	const status_t s = names()->volume_root(me(), uint32(fDevice), root);
	return directory->set_to(root.volume, root.number, s);
}

off_t BVolume::Capacity() const
{
	kaos_fs_info info{};
	return info_of(fDevice, info) ? off_t(info.blocks * info.block_size) : off_t(B_BAD_VALUE);
}
off_t BVolume::FreeBytes() const
{
	kaos_fs_info info{};
	return info_of(fDevice, info) ? off_t(info.free_blocks * info.block_size) : off_t(B_BAD_VALUE);
}
off_t BVolume::BlockSize() const
{
	kaos_fs_info info{};
	return info_of(fDevice, info) ? off_t(info.block_size) : off_t(B_BAD_VALUE);
}

status_t BVolume::GetName(char* name) const
{
	kaos_fs_info info{};
	if (name == nullptr || !info_of(fDevice, info)) {
		return name == nullptr ? B_BAD_VALUE : InitCheck() != B_OK ? InitCheck() : B_BAD_VALUE;
	}
	info.volume_name[sizeof info.volume_name - 1] = 0;
	std::memcpy(name, info.volume_name, std::strlen(info.volume_name) + 1); // 40 bytes at most
	return B_OK;
}

namespace {

bool has(dev_t device, uint32 flag)
{
	kaos_fs_info info{};
	return info_of(device, info) && (info.flags & flag) != 0;
}

} // namespace

bool BVolume::IsReadOnly() const
{
	return has(fDevice, KAOS_FS_IS_READONLY);
}
bool BVolume::IsPersistent() const
{
	return has(fDevice, KAOS_FS_IS_PERSISTENT);
}
bool BVolume::KnowsAttr() const
{
	return has(fDevice, KAOS_FS_HAS_ATTR);
}
bool BVolume::KnowsMime() const
{
	return has(fDevice, KAOS_FS_HAS_MIME);
}
bool BVolume::KnowsQuery() const
{
	return has(fDevice, KAOS_FS_HAS_QUERY);
}

bool BVolume::operator==(const BVolume& volume) const
{
	return fDevice == volume.fDevice;
}
bool BVolume::operator!=(const BVolume& volume) const
{
	return fDevice != volume.fDevice;
}
