/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* The system's volumes, and the word of those that come and go (HLD-06 §5.2). */
#ifndef _VOLUME_ROSTER_H
#define _VOLUME_ROSTER_H

#include <Messenger.h>
#include <StorageDefs.h>

class BVolume;
namespace BPrivate {
struct VolumeRosterData;
}

class B_PUBLIC BVolumeRoster
{
  public:
	BVolumeRoster();
	~BVolumeRoster();
	BVolumeRoster(const BVolumeRoster&) = delete;
	BVolumeRoster& operator=(const BVolumeRoster&) = delete;

	/* B_BAD_VALUE after the last. A volume that this team may not reach is left out. */
	status_t GetNextVolume(BVolume* volume);
	void Rewind();
	/* The volume that has /system. */
	status_t GetBootVolume(BVolume* volume);

	/* B_NODE_MONITOR with B_DEVICE_MOUNTED and B_DEVICE_UNMOUNTED (<NodeMonitor.h>). */
	status_t StartWatching(); /* be_app_messenger */
	status_t StartWatching(BMessenger target);
	/* As in BeOS it ends every watch of that target, a node's too. */
	void StopWatching();
	BMessenger Messenger() const;

  private:
	BPrivate::VolumeRosterData* fData;
};

#endif /* _VOLUME_ROSTER_H */
