/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * Watching nodes and volumes (LLD-06.6). A file system's server writes notices into a ring of
 * this program; the kit has one thread that makes B_NODE_MONITOR messages of them and posts them
 * to the targets. A notice grants nothing: to open what it names, walk from a directory that the
 * program has.
 */
#ifndef _NODE_MONITOR_H
#define _NODE_MONITOR_H

#include <Messenger.h>
#include <StorageDefs.h>

class BHandler;
class BLooper;
struct node_ref;

/* watch_node()'s flags. */
enum : uint32 {
	B_STOP_WATCHING = 0x0000,
	B_WATCH_NAME = 0x0001,
	B_WATCH_STAT = 0x0002,
	B_WATCH_ATTR = 0x0004,
	B_WATCH_DIRECTORY = 0x0008,
	B_WATCH_ALL = 0x000f,
	B_WATCH_MOUNT = 0x0010,
	/* A file that is being written tells its size ten times a second at most. */
	B_WATCH_INTERIM_STAT = 0x0020,
	/* Of a directory: the stat and attribute changes of what is in it. */
	B_WATCH_CHILDREN = 0x0040,
};

/* The field `opcode` of a B_NODE_MONITOR message, and of a B_QUERY_UPDATE. */
enum : int32 {
	B_ENTRY_CREATED = 1,
	B_ENTRY_REMOVED = 2,
	B_ENTRY_MOVED = 3,
	B_STAT_CHANGED = 4,
	B_ATTR_CHANGED = 5,
	B_DEVICE_MOUNTED = 6,
	B_DEVICE_UNMOUNTED = 7,
	/*
	 * Something on the volume `device` was not told: look again at what you watch there. A query's
	 * target asks again with a new Fetch().
	 */
	B_WATCH_OVERFLOW = 16,
	/* A live query's directory is no more. */
	B_QUERY_ENDED = 17,
};

/* The field `fields` of B_STAT_CHANGED. */
enum : uint32 {
	B_STAT_MODE = 0x0001,
	B_STAT_UID = 0x0002,
	B_STAT_GID = 0x0004,
	B_STAT_SIZE = 0x0008,
	B_STAT_ACCESS_TIME = 0x0010,
	B_STAT_MODIFICATION_TIME = 0x0020,
	B_STAT_CREATION_TIME = 0x0040,
	B_STAT_CHANGE_TIME = 0x0080,
	B_STAT_INTERIM_UPDATE = 0x1000,
};

/* The field `cause` of B_ATTR_CHANGED: these two, or B_ATTR_CHANGED itself for a new value. */
enum : int32 {
	B_ATTR_CREATED = 1,
	B_ATTR_REMOVED = 2,
};

/*
 * `node` has what opens it (BStatable::GetNodeRef() puts it there), or this program has the node
 * open; else B_NOT_ALLOWED. With B_WATCH_MOUNT alone `node` may be null. B_STOP_WATCHING ends the
 * target's watch of this node. A second call for the same node and target sets the flags anew.
 */
B_PUBLIC status_t watch_node(const node_ref* node, uint32 flags, BMessenger target);
B_PUBLIC status_t watch_node(const node_ref* node, uint32 flags, const BHandler* handler,
                             const BLooper* looper = nullptr);
/*
 * Volumes that are mounted and unmounted: B_DEVICE_MOUNTED, B_DEVICE_UNMOUNTED. `flags` is
 * B_WATCH_MOUNT; KaOS has no watch of all of a volume's nodes.
 */
B_PUBLIC status_t watch_volume(dev_t volume, uint32 flags, BMessenger target);
/* All of the target's watches. Nothing comes to it after this has returned. */
B_PUBLIC status_t stop_watching(BMessenger target);
B_PUBLIC status_t stop_watching(const BHandler* handler, const BLooper* looper = nullptr);

#endif /* _NODE_MONITOR_H */
