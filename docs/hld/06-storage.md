<!-- SPDX-License-Identifier: BSD-2-Clause -->
# HLD-06 — Storage

> **Status:** Accepted (2026-12-21). **Implements:** G-1, G-5, G-7; KD-7, KD-8, KD-9,
> KD-12, KD-14, KD-16. **Depends on:** [01-architecture](../01-architecture.md),
> [HLD-02](02-kernel.md) (Paged memory, rings), [HLD-03](03-system-services.md)
> (namespaces, registrar), [HLD-04](04-messaging.md) (messages, capabilities in
> messages), [HLD-05](05-drivers.md) (block drivers, DMA).
> **Detailed by:** the LLDs of §9.

## 1. Scope

**In.** Everything between a block driver's queue and the Storage Kit:

- the **block protocol** that block drivers serve, and partitions;
- the **vfs** server: the system mount table, the virtual root, mount crossing, volumes;
- **fs servers**, one per mounted volume, and the session protocol they serve;
- the **file data path**: reads and writes over rings, mapped files as `Paged` memory,
  the page cache, write-back and `fsync`;
- **KFS**, the native file system (KD-9), at the level of its structures and protocols;
- **attributes, indexes, queries, live queries and node monitoring**;
- other file systems: FAT32, exFAT, ISO 9660, and **bootfs**, the read-only boot image;
- the **Storage Kit**'s mapping onto the protocol, and the hooks the POSIX layer uses.

**Out.** Block device drivers themselves (SDHCI, NVMe, UFS, virtio-blk, USB mass
storage) are [HLD-05](05-drivers.md)'s; this HLD fixes only the protocol they serve.
Who gets which directory capabilities, and the MIME database and sniffer, are
[HLD-03](03-system-services.md)'s (the registrar). `BMessage` transport and how a
capability rides in a message are [HLD-04](04-messaging.md)'s. The POSIX file API's
user-facing shape is [HLD-10](10-posix-and-toolchain.md)'s. `/dev` is served by the
device_manager ([HLD-05](05-drivers.md)) and mounted by the vfs like any volume.

## 2. Requirements

| # | Requirement | Traces to |
|---|---|---|
| R-06.1 | A crash or power loss at any instant leaves every KFS volume mountable without repair, holding a state that existed at some commit | G-5, KD-9 |
| R-06.2 | Data and metadata whose `fsync` (or `B_SYNC`) returned are present after any later crash | G-5 |
| R-06.3 | Every KFS block, metadata and data, is checksummed; a mismatch is reported, never returned as good data | G-5, KD-9 |
| R-06.4 | Typed attributes, indexes, queries, live queries and node monitoring behave as the BeBook describes for BFS, except where §3 says otherwise | G-1, KD-9 |
| R-06.5 | A node, an entry or a query result is reachable only through a capability that covers it. An identifier alone (`node_ref`, `entry_ref` ids) confers no access | KD-8 |
| R-06.6 | Mapped files are `Paged` memory served by the volume's fs server; `read` and `mmap` of one file see one cache | KD-9; Athanor 04 §7 |
| R-06.7 | No storage server blocks on, or is bounded by, a slow or hostile client: every per-client queue is bounded and a full one drops with notice | Arch §1.6 |
| R-06.8 | A storage server that crashes is restarted; its volume is remounted from its last commit; clients learn of it and reconnect | Arch §8 |
| R-06.9 | Every on-disk parser refuses a malformed image without crashing or hanging | G-5, KD-16 |
| R-06.10 | KFS, the vfs and the fs protocol run in host tests against a simulated block device that can crash, reorder and tear writes | G-7, KD-16 |
| R-06.11 | Offsets, sizes and node numbers are 64-bit; a volume may be at least 16 TiB | G-2 |
| R-06.12 | The POSIX calls of Charter §5.2's toolchain (`open`, `openat`, `rename`, `fsync`, `mmap`, `readdir`, `stat`, symbolic links, `O_EXCL`) map onto the protocol with their POSIX meaning | C-5, KD-12 |

## 3. BeOS, and what changes

### 3.1 What BeOS did

BeOS put the VFS and the file systems in the kernel. BFS (Giampaolo, 1999) was a 64-bit
journaled file system with:

- **attributes**: any number of typed name–value pairs on any node, small ones stored
  in the inode's *small data* area;
- **indexes**: B+trees over an attribute's values (`name`, `size`, `last_modified`
  built in; others created with `fs_create_index`), updated in the same transaction as
  the attribute;
- **queries**: a predicate language over attributes (`name == "*.mp3" && size > 1000000`)
  evaluated using an index, and **live queries** that keep sending matches as files
  change;
- **node monitoring** (`watch_node`, `B_WATCH_*`), reported as `B_NODE_MONITOR`
  messages;
- **MIME types** in the `BEOS:TYPE` attribute, set by a sniffer, driving Tracker and the
  roster;
- a **journal of metadata only**. Data blocks were written in place and not checksummed.

The Storage Kit's `entry_ref` is `(device, directory inode, name)` and `node_ref` is
`(device, inode)`. Any program could open any `entry_ref` it could name: the ids were
authority.

### 3.2 Kept `[Be]`

Attributes and their type codes; the three built-in indexes and user indexes; the query
language; live queries; node monitoring and its message format; MIME types in
`BEOS:TYPE`; the Storage Kit's classes; the `/boot` layout; case-sensitive names;
volumes as `BVolume`s with `B_FS_*` capability flags.

### 3.3 Replaced

| BeOS | KaOS | Rule (Charter §5.3) | Basis |
|---|---|---|---|
| VFS and file systems in the kernel | A `vfs` server and one fs server per volume, in user space | 1 | Arch §1.3; a corrupt image crashes a server, not the machine |
| `entry_ref`/`node_ref` ids are authority | Ids identify; a capability (a session fid or an exported badge) authorises. A query or a monitor reaches only what its capability covers | 1 | KD-8; Capsicum's `openat` beneath a directory (Watson et al. 2010) |
| Metadata journal, data in place, no checksums | Copy-on-write B-trees, every block checksummed, a commit is atomic for data and metadata | 4 | Rodeh 2008; Bonwick et al. (ZFS); Rodeh, Bacik and Mason 2013 (btrfs); bcachefs; APFS |
| Weak crash ordering for data (a renamed file could be empty after a crash) | After a crash the volume holds exactly the operations of some commit prefix | 4 | Pillai et al., OSDI 2014: applications assume ordering that journaled file systems do not give |
| Index built only from writes after `fs_create_index`; old files never indexed | Creating an index builds it in the background over existing files | 3 | BFS's own documented limitation; designer's judgement |
| Byte-exact names, no normalisation | Normalisation-insensitive, preserving names (NFC compare), still case-sensitive | 2 | Unicode UAX #15 and its stability policy; APFS's move to normalisation-insensitive lookup |
| Page cache in the kernel | The page cache is the fs server's `Paged` memory objects (Athanor 04 §7) | 1 | Arch §6 |
| Kernel `B_NODE_MONITOR` delivery with unbounded queues | Bounded per-subscriber queues; an overflow is reported (`B_WATCH_OVERFLOW`, new) so the subscriber rescans | 1 | Arch §1.6; Linux inotify's `IN_Q_OVERFLOW` shows the need |

## 4. Design

### 4.1 The stack

```
 application ── Storage Kit / POSIX (libroot) ─────────────────────────────┐
     │  namespace table: path prefix → directory capability (client side)  │
     │                                                                     │
     │ call: walk, open, export          ring: read, write, readdir        │
     ▼                                                                     │
 ┌──────────────┐  mount crossing   ┌──────┐   change feed for mounts      │
 │ fs server    │◄─────────────────►│ vfs  │◄── watch_node(B_WATCH_MOUNT) ─┘
 │ (kfs, fat,   │                   └──────┘
 │  iso, bootfs)│── pager for its files' Paged Memory (Athanor 04 §7)
 └──────┬───────┘
        │ block ring (one session per volume, restricted to its LBA range)
        ▼
 ┌──────────────┐
 │ block driver │── Stream, Window, Line (HLD-05)
 └──────────────┘
```

Each fs server serves **one volume**. A volume's server is started by the vfs when the
volume is mounted, in its own domain, holding only the block session for its range, an
endpoint for its clients and a capability to report to the vfs.

### 4.2 The block protocol

A block device is served over **queue pairs** in the ring layout of Athanor 02 §2. A
client opens a **session** by a call to the driver's endpoint; the session names an LBA
range, so a partition is a session, not a separate server (§4.3).

| Operation | Meaning |
|---|---|
| `READ(lba, count, buffer)` | Read into a buffer slot |
| `WRITE(lba, count, buffer, flags)` | Write; `FUA` makes it durable before completion |
| `FLUSH` | Every write *completed* before it was submitted is durable when it completes |
| `DISCARD(lba, count)` | The range's contents are no longer needed (TRIM, UNMAP) |
| `WRITE_ZEROES(lba, count)` | The range reads as zeros |
| `INFO` | Logical and physical block size, size, atomic write unit, volatile cache present, FUA supported, discard granularity, queue depth, removable, rotational |

- **No ordering between requests in flight.** Order is made by the client: it waits for
  completions, then issues `FLUSH` or a `FUA` write. This is the model NVMe and virtio
  give, and it lets the driver reorder freely. A driver that lacks native `FUA` emulates
  it with write then flush.
- **Atomic write unit.** `INFO` reports the largest aligned write the device will never
  tear (one logical block unless the device says more). KFS assumes nothing larger.
- **Buffers.** The **driver owns the buffer pool**: a sealed `Memory` it allocates within
  its device's DMA reach (the K1's 2 GiB masters, HLD-05) and attaches to its `Stream`,
  shared read-write with the session's client. A request names a slot by offset. The
  client never needs to know the reach, the bus offset or the coherence of the device.
- **Non-coherent DMA.** Slots are whole cache lines (64 bytes on the X60 and X100) and
  whole logical blocks. The driver library cleans before a device read of memory and
  flushes before and after a device write (`Zicbom`, never `cbo.inval`; HLD-05, LLD-01.3); the client touches a slot only
  between submission and completion as the protocol allows.
- **Errors.** Completions carry `Ok`, `IoError(lba)`, `Medium`, `Gone` (the device was
  removed: the lease ended as `GONE`), `Invalid`, `NoSpace` (thin devices).
- **Scheduling.** Each session has two classes, **sync** (metadata, `fsync`, reads a
  thread waits on) and **async** (write-back, scrub, read-ahead). The driver serves sync
  first and shares between sessions by deficit round robin. SD cards have one queue and
  gain most from this. Nothing more elaborate is built until a board shows the need.

### 4.3 Partitions and volume discovery

The device_manager announces each block device (HLD-05). The **vfs** opens a whole-device
session, reads the **GPT** (or MBR), and for each partition asks the driver for a session
restricted to the partition's range. It identifies the file system by probing with each
fs server's **probe** function, which runs in a throw-away domain on a read-only session,
so a hostile image cannot harm the vfs (R-06.9). It mounts according to policy: the boot
volume always, fixed volumes by default, removable volumes when the user or the policy
says.

### 4.4 The vfs

The vfs does **naming above the volumes**, not file I/O:

| Responsibility | How |
|---|---|
| The virtual root `/` | A tiny synthetic directory of mount points: `/boot`, `/dev`, and one entry per other volume by its name, as BeOS did `[Be]` |
| The mount table | `(covered directory, volume)` pairs; mounting and unmounting; `B_WATCH_MOUNT` notices |
| Volumes | The volume roster (`BVolumeRoster`), `fs_info`, the `B_FS_*` flags |
| Mount crossing | §4.5 |
| Starting fs servers | One per volume, restarted on a crash and remounted from the last commit (R-06.8) |
| The system namespace | A full namespace for the trusted servers that need one (registrar, Tracker) |

### 4.5 Namespaces, sessions and capabilities

**A namespace is a client-side table** in libroot, as Athanor 08 §2 intends: path
prefixes mapped to **directory capabilities**. The launcher builds it ([HLD-03](03-system-services.md)):
an application might get `/boot/home/config/settings/<app>` read-write, `/boot/system`
read-only, and nothing else. A path is resolved by finding the longest prefix and
walking the rest from that directory.

**Sessions and fids.** A client team holds **one session per fs server it uses**: a
`Badge` on the server's endpoint, minted when the team first receives a capability on
that volume. Within a session the server keeps a **fid table**, as 9P does: a fid names
an open node and carries rights and a **floor** (below). Badges therefore scale with
teams, not with files, which matters because an endpoint holds a bounded number of live
badge values (256 in Athanor's build).

**Rights on a fid.** `READ`, `WRITE`, `APPEND_ONLY`, `CREATE`, `DELETE`, `RENAME`,
`READ_ATTR`, `WRITE_ATTR`, `QUERY`, `WATCH`, `EXPORT`. They only shrink, as capability
rights do.

**The floor.** A directory fid granted to a client confines it: walking `..` above the
directory the capability was granted for is refused, and an absolute symbolic link is
resolved against the client's namespace root, not the volume's. This is Capsicum's
"beneath" rule.

**Passing a node to another team.** A fid is not a kernel capability and cannot be sent.
To pass one (a `BMessage` carrying an `entry_ref`, the powerbox handing a chosen file to an
application) the holder asks its fs server to **export** the fid: the server mints a
`Badge` whose value names the node, the rights and the floor, and the holder sends that
handle ([HLD-04](04-messaging.md) carries it in the message). The receiver **redeems** it
in its own session for a fid. A badge's last close tells the server to forget the export
(Athanor 03 §2).

**`entry_ref` and `node_ref` become identifiers.** They keep their BeBook fields for
comparison, hashing and display: `node_ref = (dev_t, ino_t)`, `entry_ref = (dev_t, ino_t
directory, name)`. A `dev_t` is the vfs's volume number and an `ino_t` the volume's node
number, never reused on a KFS volume. KaOS adds a **capability slot** to `entry_ref`: when
present, the ref can be opened; when absent (a ref read from a log, typed in, or received
without the capability) it can be compared but opening it is refused `B_NOT_ALLOWED`. Only
holders of a volume's **`OPEN_BY_ID`** right (the registrar, Tracker with the user's
consent) can open by ids alone (R-06.5).

**Walks.** `walk(fid, path, flags) → (fid', stat)` resolves **several components in one
call**, as VectraOS's protocol did (Athanor 08 §2), and returns early with:

| Result | Meaning | Client then |
|---|---|---|
| `Done(fid)` | Resolved | Uses the fid |
| `Link(target, rest)` | A symbolic link | Substitutes and walks again, at most 32 links |
| `Mount(mount_id, rest)` | A directory another volume covers | Calls the vfs `cross(mount_id, proof)`, gets a session and the root fid of that volume, walks `rest` there |
| `Up(rest)` | `..` from the volume's root, and the floor allows it | Asks the vfs for the covering directory, walks `rest` there |

The **proof** in `cross` is an export of the covered directory's fid, so a client crosses
only into mounts below directories it already holds.

### 4.6 The file data path

**Control** goes by call: `walk`, `open`, `create`, `stat`, `rename`, `remove`,
attribute operations, `export`, `redeem`. **Data** goes by ring: each session has one
queue pair per client thread-group that does I/O (Athanor 02 §4: one pair per submitting
thread or its own lock).

| Ring operation | Notes |
|---|---|
| `READ(fid, offset, length)` | Data returned in the server region's data area |
| `WRITE(fid, offset, length)`, `APPEND(fid, length)` | Data in the client region's data area. `APPEND` is atomic with respect to other appenders (`O_APPEND`) |
| `READDIR(fid, cookie, max)` | Entries with stable cookies (§4.8.4) |
| `SYNC(fid, data_only)` | `fsync` and `fdatasync`; completes when durable (§4.7) |
| `READ_ATTR`, `WRITE_ATTR` | Large attribute values; small ones go by call |

A transfer larger than the data area is split by the library. Requests carry 64-bit
tags and complete out of order (Athanor 02 §4).

**Mapped files.** For each open regular file the fs server holds a **`Paged`, resizable
`Memory`** naming itself as pager (Athanor 04 §7, `K.57`). `mmap` gives the client a
capability for that object (read-only, or read-write for a writable fid), which it maps.
A fault on a hole becomes a page request to the fs server, which reads the blocks and
fills the page with `mem` `SUPPLY`.

**One cache.** Ring reads and writes are served from the same `Memory` object, so `read`
and `mmap` agree (R-06.6). The **page cache is the set of these objects**. The fs server
maps them too, but a pager must not fault on its own memory (Athanor 04 §7; the kernel
makes it a `Bus` fault), so the server **never touches a page it has not supplied**: it
keeps a residency map per object and supplies before it copies.

**Write-back.** Dirty pages are found with `mem_scan(DIRTY, clear)` and written by
Athanor's protocol: clear, copy, mark clean only if still clean, so a write during
write-back is not lost (04 §7). A KFS write never overwrites in place: write-back
allocates new blocks (§4.8). Write-back runs at commit (§4.7) and under memory pressure.

**Memory pressure.** On the kernel's pressure signal the fs server discards clean pages
of objects nobody maps (`mem_discard`), oldest first, and shrinks its read-ahead. A
volume's cache is charged to the fs server's budget, which its launcher sets.

**Truncate and extend** are `mem_resize` on the object plus the on-disk change in one
transaction. The kernel severs mappings beyond a shrink (Athanor 04 §7.1).

### 4.7 Durability: transactions, commits and `fsync`

KFS groups all changes into **transactions**. A transaction commits when **5 seconds**
have passed, when its dirty data passes a size threshold, or when a client asks for
durability. A commit:

1. stops admitting changes to the transaction (a new one opens at once, so writers do
   not wait);
2. writes every dirty data block and every changed tree node to **newly allocated
   blocks**;
3. issues `FLUSH`;
4. writes the next **superblock** slot (§4.8.2) with the new tree roots, the transaction
   number and a checksum, with `FUA`;
5. releases the blocks freed by this transaction for reuse **after** step 4 completes,
   never before.

A crash before step 4 completes leaves the previous superblock, whose trees were never
overwritten. A crash after leaves the new one. So **every crash lands on a commit**, and
because a transaction holds data and metadata together, the recovered state is a
**prefix** of the history at transaction granularity: a file written and then renamed
over another is never seen renamed but empty (R-06.1, §3.3).

**`fsync` in the first version commits the whole transaction** (HLD-06-D5). That is
correct and simple; its cost is the write of every changed tree path, which on an SD
card may be tens of milliseconds. A per-file **intent log** (as ZFS's ZIL or btrfs's log
tree) that makes `fsync` write only the file's changes is planned when measurement shows
the need (Q-06.2).

**Directory durability.** `fsync` on a directory, and `rename`, `create` and `unlink`
followed by `fsync` of the parent, are durable on return, as POSIX tools expect.

### 4.8 KFS

KFS is designed in detail by LLD-06.3 and LLD-06.4. This section fixes the shape.

#### 4.8.1 Structure

Everything on disk except the superblocks is in **copy-on-write B+trees** (Rodeh 2008):
a change copies the leaf and every node up to the root, and the new root is published by
the commit. Trees:

| Tree | Key | Holds |
|---|---|---|
| **Root** | tree id | The roots of the other trees |
| **Node** | `(ino, item kind, sub-key)` | Inode items; small inline data; attribute items; directory entries by name hash and by sequence; back-references from a node to each directory entry naming it; extent items |
| **Space** | `(offset)` and `(length, offset)` | Free extents (two orders: by place and by size) |
| **Index** (one per index) | `(typed value, ino)` | One entry per node that has the attribute |
| **Orphans** | `ino` | Nodes unlinked while still open, freed at last close or at mount |

**Block pointers carry checksums** (ZFS's design): a pointer to a block holds its
address, its checksum and the transaction that wrote it. The tree is therefore
self-validating: a block read back is checked against its parent's record, which catches
corruption, lost writes and writes that landed at the wrong address. The superblock
checks itself.

**Data** is in **extents** of whole blocks. Each extent item holds the checksums of its
blocks. A block size of **4 KiB** is the default and the minimum; volumes may choose up
to 64 KiB.

#### 4.8.2 Superblocks

A ring of **four superblock slots** at fixed places (the start of the volume, 1 MiB, and
two near the end). Each commit writes the next slot. Mount reads all four and takes the
one with a valid checksum and the highest transaction number. A torn superblock fails its
checksum and the previous one is used. The superblock holds the format version, feature
flags (required and optional, as Athanor 02's ring header does), the block size, the
checksum algorithm, the Unicode version of the name normalisation tables, the root tree's
pointer and the volume's UUID and name.

#### 4.8.3 Checksums

**XXH3-64** by default for metadata and data (HLD-06-D3). The pointer's checksum field is
**32 bytes**, so a volume can be made with **BLAKE3-256** instead, for users who want
tamper evidence or, later, deduplication.

| Algorithm | Bits | Software speed on RV64 | Notes |
|---|---|---|---|
| CRC-32C | 32 | Fast with `Zbc` carry-less multiply; both boards have it | 32 bits is thin for a whole volume's lifetime of reads |
| **XXH3-64** | 64 | Fast in scalar code, faster with vectors | BSD-2-Clause; not cryptographic |
| BLAKE3-256 | 256 | Several times slower than XXH3 | Cryptographic; tree-hashing suits large extents |

#### 4.8.4 Nodes, names and directories

- **Node numbers** are 64-bit, allocated in increasing order and never reused on a
  volume, so `ino_t` stays a stable identity.
- **Small files** up to about 3 KiB of data are stored **inline** in the node's leaf.
- **Directory entries** are indexed twice: by a hash of the normalised name (lookup) and
  by a per-directory sequence number (iteration), so `readdir` cookies stay valid across
  inserts and removals.
- **Hard links** are supported (the toolchain's `install` and `ln` use them). Each node
  keeps a back-reference to every entry that names it, which also lets a query check
  ancestry (§4.9.3).
- **Symbolic links** are supported; BFS had them and LLVM's lock files use them.
- **Names** are UTF-8, at most 255 bytes, never containing `/` or NUL. A name that is not
  valid UTF-8 is refused. Names are **stored as given and compared after NFC
  normalisation**, case-sensitively (HLD-06-D7). The normalisation tables are fixed per
  volume by the Unicode version in the superblock; UAX #15's stability policy keeps
  assigned characters' forms fixed, and unassigned code points compare as themselves.
- **Permissions.** POSIX mode bits, owner and group are stored and reported by `stat`
  for the toolchain's sake. **They are not authority**: capabilities are (KD-8).
- **Times** are 64-bit nanoseconds: created, modified, status changed, accessed (accessed
  updated lazily, at most once a day per node, to spare flash).

#### 4.8.5 Attributes

An attribute is `(name, type code, value)`, as in BFS:

- **Names** up to 255 bytes of UTF-8. The `BEOS:` prefix is kept for system attributes
  (`BEOS:TYPE`, `BEOS:APP_SIG`) `[Be]`.
- **Type codes** are BeOS's 32-bit four-character codes: `B_STRING_TYPE` (`'CSTR'`),
  `B_MIME_STRING_TYPE` (`'MIMS'`), `B_INT32_TYPE` (`'LONG'`), `B_INT64_TYPE` (`'LLNG'`),
  `B_TIME_TYPE`, `B_FLOAT_TYPE`, `B_DOUBLE_TYPE`, `B_BOOL_TYPE`, `B_RAW_TYPE` and the rest
  of the Support Kit's list. KFS stores the code; only indexed types are interpreted.
- **Storage.** Values up to about 1 KiB are stored **inline** with the node (BFS's small
  data); larger ones in their own items, and over 64 KiB in extents. The limit is
  **2^32 − 1 bytes** a value.
- An attribute write is part of the transaction that changes its indexes, so an index
  never disagrees with the attributes after a crash.

#### 4.8.6 Indexes

- Built in: **`name`**, **`size`**, **`last_modified`** `[Be]`, plus `created`.
- User indexes: `fs_create_index(dev, name, type)` for `int32`, `int64`, `uint32`,
  `uint64`, `float`, `double`, `string`, `mime string` and `time`.
- An index tree's key is `(value, ino)`; string keys are the first **255 bytes** of the
  value. A value longer than that is indexed by its prefix and checked against the node
  during a query.
- **Creating an index builds it in the background** over existing nodes (§3.3). Until
  it is built, the index is *building*: a query that needs it fails `B_BUSY` unless the
  caller asks for a scan.
- Removing an index drops its tree in a background step per commit.

#### 4.8.7 Free space

- The space tree records free extents. **Blocks freed in a transaction are not reusable
  until its commit is durable** (step 5 of §4.7), or the previous commit's trees could be
  overwritten.
- Allocation is by **allocation groups** (fixed regions of the volume) to keep a file's
  extents and a directory's nodes near each other; each fs server thread allocates from
  its own group to avoid sharing a lock.
- A copy-on-write file system needs space to delete. KFS **reserves** a few percent of
  the volume (at least enough for one commit's worst metadata change) that only deletes
  and the commit may use, so a full volume can always be emptied.
- `DISCARD` is issued for freed extents in batches after their commit, when the device
  supports it.

#### 4.8.8 Redundancy, scrub and check

- **Metadata is written twice** on single-device volumes by default (two copies at
  distant addresses), so a single bad sector does not lose a directory. Data is written
  once. A volume may be made without the second copy (Q-06.4).
- **Scrub** reads every allocated block in the background at low priority and checks it.
  A bad metadata copy is rewritten from the good one; a bad data block is reported with
  the files that use it.
- **`kfs_check`** verifies the whole structure offline (and on the host): every pointer,
  checksum, back-reference, index entry and free extent. It repairs only what it can
  prove; there is no "best effort" repair that guesses.

#### 4.8.9 Snapshots, later

Read-only snapshots (Rodeh's clones of copy-on-write trees) are not in the first version.
The format **reserves** what they need: a tree-of-snapshots id in the root tree and a
per-extent reference count in the space tree's extent items, maintained from the first
version, so adding them is not a format change (Q-06.5).

### 4.9 Queries

#### 4.9.1 Language

BFS's query language `[Be]`, defined by LLD-06.5:

```
query      := or_expr
or_expr    := and_expr ( "||" and_expr )*
and_expr   := unary ( "&&" unary )*
unary      := "!" unary | "(" or_expr ")" | term
term       := attribute op value
op         := "==" | "!=" | "<" | "<=" | ">" | ">="
attribute  := name | quoted name
value      := number | quoted string | time
```

String values with `==` and `!=` may use `*` and `?` wildcards and `[...]` classes
(`"[mM][pP]3"` for a case-blind match), as BFS's did. `BQuery`'s push API
(`PushAttr`, `PushOp`, `PushString`) builds the same tree.

#### 4.9.2 Evaluation

The fs server parses the query into a tree and picks, for each `||` branch, the **most
selective indexed term** (equality before range, a range on a narrow index before a wide
one, using the index's entry count). It iterates that index's range and evaluates the
whole predicate on each candidate. As in BFS, a query in which some branch has **no
indexed term** is refused `B_BAD_VALUE`, unless the caller asks for a **scan**, which
walks the node tree in the async I/O class and is reported as such.

#### 4.9.3 Authority

A query is opened on a **directory fid with `QUERY`**, not on a volume. Results are
filtered to nodes **beneath that directory**, checked through the back-references
(§4.8.4). A query over the whole volume needs a fid for the volume root, which only
trusted servers hold. Results are returned as `entry_ref`s with **result tokens**: each
can be redeemed in the same session for a fid with the query fid's rights, and only for
nodes the query returned (R-06.5).

#### 4.9.4 Live queries

`BQuery::SetTarget()` makes the query **live** `[Be]`. The fs server keeps the query's
predicate and, after each **commit**, tests every node the commit changed against each
live query on that volume, sending `B_QUERY_UPDATE` with `B_ENTRY_CREATED` (now matches)
or `B_ENTRY_REMOVED` (no longer matches). Matching at commit, not at every write, bounds
the work to one test per changed node per query per commit, and means a subscriber never
sees a state that a crash could take back. Delivery is by §4.10's bounded queues.

### 4.10 Node monitoring

`watch_node(node_ref, flags, messenger)` `[Be]`, with `B_WATCH_NAME`, `B_WATCH_STAT`,
`B_WATCH_ATTR`, `B_WATCH_DIRECTORY`, `B_WATCH_ALL` and `B_WATCH_MOUNT`, and messages
`B_NODE_MONITOR` with opcodes `B_ENTRY_CREATED`, `B_ENTRY_REMOVED`, `B_ENTRY_MOVED`,
`B_STAT_CHANGED`, `B_ATTR_CHANGED`, `B_DEVICE_MOUNTED` and `B_DEVICE_UNMOUNTED`.

- A watch is registered **with the fs server that owns the node**, through a fid with
  `WATCH`, so a team watches only what it can reach. Mount watches are registered with
  the vfs, which owns mounts.
- The fs server delivers **directly** to the subscriber's messenger, over a message
  connection ([HLD-04](04-messaging.md)), not through the vfs: one hop fewer, and the vfs
  is not a bottleneck for every change on every volume (HLD-06-D9).
- **Bounded.** Each subscriber has a queue of at most 1024 notices in the fs server.
  The fs server never waits for a subscriber. When the queue is full, the server drops
  further notices for that subscriber and, once it drains, sends one
  **`B_WATCH_OVERFLOW`** (new; Q-06.7) so the subscriber rescans what it watches (R-06.7).
- Notices are sent at **write time** for stat and attribute changes (Tracker shows a
  file growing) and carry the transaction number, so a subscriber that also runs live
  queries can relate the two.
- A subscriber's death is learned from its messenger's badge closing; its watches go.

### 4.11 MIME types

A file's type is its **`BEOS:TYPE`** attribute (`B_MIME_STRING_TYPE`) `[Be]`. The file
system does not sniff. `update_mime_info()` and `BNodeInfo` ask the **registrar**, which
holds the MIME database and the sniffer rules ([HLD-03](03-system-services.md)), and which
writes the attribute through a fid the caller supplies. Volumes without attributes report
a type computed by the registrar from the name and contents, not stored.

### 4.12 Other file systems

| File system | Use | Support | Attributes |
|---|---|---|---|
| **FAT32** | SD cards, the boards' boot partitions, USB sticks | Read-write | None; `BEOS:TYPE` is computed (§4.11) |
| **exFAT** | Large SD cards and sticks | Read-write (Microsoft published the specification in 2019) | None |
| **ISO 9660** with Joliet and Rock Ridge | Install media, QEMU | Read-only | Rock Ridge's POSIX attributes only |
| **bootfs** | The boot image the kernel hands `init` (Athanor 08 §1) | Read-only, `[New]` ([LLD-01.7](../lld/01.7-bootfs.md)) | Yes: application signatures and types are needed before KFS mounts |

**No attribute emulation** on FAT or exFAT (HLD-06-D10). Sidecar files would litter cards
that other systems read, and BeOS did not do it. A write of an attribute there fails
`B_NOT_SUPPORTED`, and `BVolume::KnowsAttr()` says so in advance.

**bootfs** is a flat image: a header, a directory table, attribute records and files
each **aligned to a page**, so the boot server can hand out a file as a sub-range of the
boot `Memory` without copying. It is built on the host by the image tool ([HLD-12](12-build-and-test.md)).

Each non-KFS file system is a separate fs server program sharing a **fs server library**
(sessions, fids, rings, the pager loop, notices) with KFS.

### 4.13 Threads and state in an fs server

| Thread | Does |
|---|---|
| Endpoint thread | Receives calls: walk, open, attributes, export, queries; `ipc_reply_recv` loop |
| Ring threads (one per core in use, up to 4) | Drain clients' data rings, serve from the cache, submit block I/O |
| Pager thread | Page requests from the kernel; reads blocks and supplies |
| Commit thread | Timer and threshold; write-back, commit, live-query matching |
| Background thread | Index builds, scrub, discard, orphan cleanup; async I/O class |

A ring thread **never waits on a block read while holding a lock** another client needs;
a miss is parked as a continuation keyed by the block request's tag. The server's own
memory and threads are bounded by its configuration: sessions, fids per session, queries
and watches per session each have a limit, and a client past a limit is refused
`B_NO_MEMORY` (R-06.7).

## 5. Interfaces

### 5.1 Provided

| Interface | To | Form |
|---|---|---|
| Block protocol | fs servers, vfs | Session call + queue pairs (LLD-06.1) |
| vfs protocol | Storage Kit, libroot, launcher, registrar, Tracker | Calls: `cross`, `up`, `mount`, `unmount`, `volumes`, `fs_info`, `watch_mounts` (LLD-06.2) |
| fs session protocol | Storage Kit, libroot | Calls for control, rings for data (LLD-06.2) |
| `Paged` file memory | Any client that maps | `Memory` capability from `open`/`mmap` |
| Node monitor and live query messages | Subscribers | `BMessage`s over message connections ([HLD-04](04-messaging.md)) |

### 5.2 Storage Kit mapping

| Class | Maps to |
|---|---|
| `BEntry` | An `entry_ref` plus a fid for its directory; `Exists`, `GetStat`, `Rename`, `MoveTo`, `Remove` are calls on that fid |
| `BNode` | A fid; attribute calls (`ReadAttr`, `WriteAttr`, `GetAttrInfo`, `GetNextAttrName`, `RemoveAttr`) and `Lock` (an fs server lock on the node, `B_BUSY` if held) |
| `BFile` | A fid with a data ring; `Read`, `Write`, `ReadAt`, `WriteAt`, `Seek` (client side), `SetSize` |
| `BDirectory` | A directory fid; `GetNextEntry` over `READDIR`; `CreateFile`, `CreateDirectory`, `CreateSymLink` |
| `BSymLink` | A link fid; `ReadLink` |
| `BPath` | A client-side string; normalisation resolves through the namespace (it holds no authority) |
| `BVolume`, `BVolumeRoster` | vfs `volumes` and `fs_info`; `KnowsAttr`, `KnowsQuery`, `KnowsMime` from the `B_FS_*` flags |
| `BQuery` | A query on a directory fid (§4.9); `SetVolume` is replaced by `SetDirectory` with a `SetVolume` convenience that uses the namespace's root for that volume |
| `BNodeInfo`, `BMimeType`, `BAppFileInfo` | Attributes plus calls to the registrar (§4.11) |
| `BResources` | The ELF resource section of KD-13, read through a `BFile` |
| `watch_node`, `stop_watching` | §4.10 |
| `fs_create_index`, `fs_remove_index`, `fs_open_index_dir` | Calls on a volume-root fid with `MANAGE` |

### 5.3 Hooks for the POSIX layer ([HLD-10](10-posix-and-toolchain.md))

| POSIX | Maps to |
|---|---|
| File descriptor | `(session, fid, offset, flags)` in libroot; `dup` shares the offset as POSIX requires |
| `open`, `openat`, `O_CREAT`, `O_EXCL`, `O_TRUNC`, `O_DIRECTORY`, `O_NOFOLLOW` | `walk` + `open`/`create` with flags; `O_EXCL` is atomic in the server |
| `read`, `write`, `pread`, `pwrite`, `O_APPEND` | Ring `READ`, `WRITE`, `APPEND` |
| `fstat`, `stat`, `lstat` | `stat`; mode bits and ids are reported, not enforced |
| `fsync`, `fdatasync` | Ring `SYNC` |
| `rename`, `renameat` | Atomic within a volume; `EXDEV` across volumes |
| `link`, `symlink`, `readlink`, `unlink`, `mkdir`, `rmdir` | Calls on directory fids |
| `opendir`, `readdir` | `READDIR` with cookies |
| `mmap`, `msync`, `munmap` | The file's `Paged` memory; `msync(MS_SYNC)` = `SYNC` |
| `ftruncate` | `SetSize` (resize + transaction) |
| `realpath`, `getcwd` | The namespace's view; a fid's path is rebuilt from back-references, bounded by the floor |
| `flock`, `fcntl(F_SETLK)` | Whole-file and range locks held in the fs server, released when the fid closes (Q-06.8) |

### 5.4 Required from other subsystems

| From | Needs |
|---|---|
| Kernel ([HLD-02](02-kernel.md)) | `Paged` resizable memory, `mem` `SUPPLY`, `mem_scan`, `mem_discard`, `mem_resize`, sealed memory, badges with last-close notice, `Doorbell`s. Athanor marks `mem_scan`, `mem_discard`, sealing and `Doorbell` as not yet built: KaOS must build them before KFS's write-back (§9) |
| Kernel | A **`SUPPLY` that moves frames** instead of copying, so a page read by DMA into a buffer becomes the cache page with no copy (Q-06.1) |
| [HLD-03](03-system-services.md) | Namespaces built by the launcher; the registrar's MIME database; the `OPEN_BY_ID` policy |
| [HLD-04](04-messaging.md) | Capabilities in `BMessage`s; message connections the fs server can send on without blocking |
| [HLD-05](05-drivers.md) | Block drivers serving §4.2; device announcements; DMA reach and cache maintenance in the driver library |

## 6. Targets

| Target | Block devices | Notes |
|---|---|---|
| QEMU `virt` | virtio-blk (flush via `VIRTIO_BLK_F_FLUSH`, discard, write zeroes), NVMe | Host tests of crash behaviour use QEMU's `cache=writeback` and kill the QEMU process |
| Orange Pi RV2 (K1) | microSD (SDHCI), NVMe in the M.2 slots, USB mass storage | DMA not coherent and several masters limited to 2 GiB (HLD-05). SD cards often have no reliable flush and may corrupt sectors near a write on power loss: checksums detect it, the metadata copy may recover it |
| BPI-SM10 (K3) | UFS on the module, microSD, NVMe (PCIe Gen3) | UFS has real `FUA` and cache flush; NVMe may report an atomic write unit above one block |

The boot partition the boards' U-Boot reads is **FAT32** and holds the kernel `Image`,
the devicetree and the bootfs image ([HLD-01](01-boot-and-platform.md)). The system
volume is KFS.

## 7. Testing

**Host** (R-06.10). KFS, the fs server library, the vfs and the Storage Kit compile for
the host and run against **`blocksim`**, a simulated block device that models a volatile
write cache:

- writes complete into the cache; `FLUSH` and `FUA` make them durable;
- at a **crash point**, the durable state is the flushed writes plus **any subset** of the
  unflushed ones, each possibly **torn** at the atomic write unit;
- optional faults: bit flips, lost writes, misdirected writes, read errors.

A workload records its operations and its `fsync` returns. After each simulated crash and
remount the **oracle** checks: the volume mounts; `kfs_check` passes; the state equals
the state at some commit at or after the last durable `fsync`; every `fsync`ed file has
its contents. Crash points are enumerated exhaustively for short workloads and sampled for
long ones, after CrashMonkey's bounded black-box approach (Mohan et al., OSDI 2018) and
ALICE's application workloads (Pillai et al., OSDI 2014: rename-over, append-and-fsync,
directory creation chains, the toolchain's own patterns).

**Fuzzing.** libFuzzer targets for every on-disk parser (KFS superblock, nodes and tree
blocks, FAT, exFAT, ISO 9660, bootfs, GPT and MBR) and for the query parser. The rule is
R-06.9: refuse, never crash or hang. Found inputs join the regression corpus.

**Model checking.** The commit protocol and the free-after-durable rule of §4.8.7 are
modelled on the host checker that KaOS carries from Athanor's `lib/check` ([HLD-12](12-build-and-test.md)),
with a deliberate flaw for each rule (free blocks before the superblock is durable;
superblock without `FLUSH`) that the checker must catch.

**Property tests.** Queries against a brute-force evaluator; live queries against a
re-run after every commit; normalisation against UAX #15's conformance file.

**QEMU.** The whole stack with virtio-blk: a build of a kit under load, killed at random
times, then remounted and checked. Node monitor and live query delivery under a slow
subscriber (overflow path).

**Boards.** Power-pull tests on the RV2's microSD and NVMe and the K3's UFS, driven by a
relay on the owner's bench, with the same oracle. Throughput and `fsync` latency are
measured there and set §9 of the architecture's budget.

## 8. Decisions

| # | Decision | Alternatives | Why |
|---|---|---|---|
| **HLD-06-D1** | The vfs does naming above volumes only; data and per-node control go directly to the volume's fs server | Every call through the vfs (one more hop on every operation) | Two entries per call (Athanor 03 §1); the vfs is not a bottleneck or a single point of failure for I/O |
| **HLD-06-D2** | One session (badge) per client team and fs server, with a server-side fid table; a fid is passed to another team only by **export** into a badge | A badge per open node | Athanor bounds badge values per endpoint; most nodes are never passed on. 9P's fids show the model |
| **HLD-06-D3** | **XXH3-64** checksums by default, a 32-byte field allowing **BLAKE3-256** per volume | CRC-32C; BLAKE3 always | 64 bits for a volume's lifetime of reads at high speed; a cryptographic option without a format change |
| **HLD-06-D4** | **Commit whole transactions; a commit is the only durability point**; superblock ring of four | Metadata journal (BFS); log-structured (Rosenblum and Ousterhout 1992); soft updates (McKusick and Ganger) | Data and metadata atomic together; recovered state is a commit prefix; no replay |
| **HLD-06-D5** | **`fsync` commits the transaction** in the first version; an intent log later if measured necessary | Intent log from the start | Correctness first; the log is an optimisation with its own crash cases |
| **HLD-06-D6** | The page cache is the fs server's `Paged` memory objects; the server never touches a page it has not supplied | A private cache in the fs server plus separate paged objects (two caches, coherence problems) | One cache for `read` and `mmap` (R-06.6); Athanor's pager rule |
| **HLD-06-D7** | Names are **case-sensitive, normalisation-insensitive (NFC compare), preserving**; tables fixed per volume by Unicode version | Byte-exact (BFS); case-insensitive (FAT, APFS default) | Archives from other systems carry NFD names; BFS was case-sensitive and the toolchain expects it |
| **HLD-06-D8** | A query is opened on a directory capability and returns only nodes beneath it, redeemable by result tokens | Volume-wide queries for anyone (BFS) | R-06.5; a query is otherwise a way to list a whole disk |
| **HLD-06-D9** | Node monitor notices go **directly from the fs server** to subscribers over bounded queues, with an overflow notice; the vfs handles only mount notices | A change feed from every fs server through the vfs | One hop fewer; the vfs carries no per-change load; bounding is per subscriber either way |
| **HLD-06-D10** | **No attribute emulation** on FAT and exFAT | Sidecar files; a hidden attribute directory | Cards are shared with other systems; BeOS did not emulate |
| **HLD-06-D11** | Live queries are matched **at commit**, not at every write | At every write (BFS) | Bounded work; subscribers never see a state a crash can undo |
| **HLD-06-D12** | Partitions are **range-restricted sessions** on the block driver, not a partition server in the I/O path | A partition server forwarding requests | No extra hop; the driver checks the range |
| **HLD-06-D13** | Metadata written twice on single-device volumes by default | Single copy | A single bad sector on an SD card should not lose a directory; cost is metadata writes only |

## 9. LLDs needed

| LLD | Must settle |
|---|---|
| **LLD-06.1 Block protocol** | Session call, ring slot layouts, the buffer pool and its slot rules for non-coherent devices, `INFO` fields, error codes, scheduling classes, range-restricted sessions |
| **LLD-06.2 vfs and fs session protocol** | Every call and ring operation with its arguments and statuses; fids, rights and floors; `walk` results; export and redeem; mount crossing; restart and reconnection after a server crash; limits |
| **LLD-06.3 KFS on-disk format** | Superblock, block pointer, tree node and every item layout; feature flags; checksum fields; inline data and attribute sizes; index key encoding per type; the reserved snapshot fields |
| **LLD-06.4 KFS transactions and allocation** | Transaction life cycle, commit steps and their ordering, deferred frees, allocation groups, reservation arithmetic, metadata duplication, orphan handling, scrub, `kfs_check` |
| **LLD-06.5 Query language** | Grammar, value types and coercion, wildcard semantics, index selection, the scan mode, result tokens, live query matching |
| **LLD-06.6 Notifications** | Node monitor and live query message fields, queue bounds, overflow notice, ordering guarantees |
| **LLD-06.7 bootfs server** | How the bootfs server serves the image to the vfs and Storage Kit. The **format** is [LLD-01.7](../lld/01.7-bootfs.md) |
| **LLD-06.8 Page cache and pager** | Residency maps, the supply path (copy or move, Q-06.1), read-ahead, write-back with `mem_scan`, pressure response, resize |

## 10. Open questions

| # | Question | Leaning |
|---|---|---|
| Q-06.1 | `mem` `SUPPLY` copies pages from a source `Memory`. Should the kernel offer a variant that **moves** frames, so a DMA buffer becomes a cache page without a copy? | Yes; ask [HLD-02](02-kernel.md). Measure the copy first on the RV2 |
| Q-06.2 | When does `fsync` need an intent log? | When the toolchain's or a database's `fsync` latency on SD or NVMe misses a budget |
| Q-06.3 | Are four fs server ring threads right, or one per core? | Measure on the K3 with NVMe |
| Q-06.4 | Is duplicated metadata worth its write cost on NVMe and UFS, where the device already protects its media? | Default on for SD and USB; off for NVMe and UFS, if measurement agrees |
| Q-06.5 | Snapshots: Rodeh's reference-counted clones, or ZFS's birth-time and dead lists? | Decide before LLD-06.3 freezes the reserved fields |
| Q-06.6 | Should KFS support multiple devices (mirroring) to repair data, not only detect? | Not in the first version |
| Q-06.7 | `B_WATCH_OVERFLOW` is new to the BeBook's API. Is a separate message right, or a flag on the next notice? | A separate message; HLD-11 to confirm |
| Q-06.8 | Which file locks do the toolchain's programs actually use? | Measure on the host with the port's test suite before building range locks |
| Q-06.9 | Does Tracker need `OPEN_BY_ID` for the whole system volume, or can it work from the user's home capability plus the powerbox? | HLD-03 and HLD-07 to decide |

## 11. References

- D. Giampaolo, *Practical File System Design with the Be File System*, Morgan Kaufmann, 1999.
- Be Inc., *The Be Book*: the Storage Kit and the Node Monitor.
- O. Rodeh, "B-trees, Shadowing, and Clones", *ACM Transactions on Storage*, 2008.
- O. Rodeh, J. Bacik, C. Mason, "BTRFS: The Linux B-tree Filesystem", *ACM Transactions on Storage*, 2013.
- J. Bonwick et al., the ZFS design (Sun Microsystems): checksums in block pointers, the uberblock ring, the ZIL.
- K. Overstreet, bcachefs design documentation.
- Apple, *Apple File System Reference*.
- M. Rosenblum, J. Ousterhout, "The Design and Implementation of a Log-Structured File System", *ACM TOCS*, 1992.
- M. K. McKusick, G. Ganger, "Soft Updates: A Technique for Eliminating Most Synchronous Writes in the Fast Filesystem", USENIX ATC (FREENIX), 1999.
- T. S. Pillai et al., "All File Systems Are Not Created Equal: On the Complexity of Crafting Crash-Consistent Applications", OSDI 2014.
- V. Chidambaram et al., "Optimistic Crash Consistency", SOSP 2013.
- J. Mohan et al., "Finding Crash-Consistency Bugs with Bounded Black-Box Crash Testing" (CrashMonkey), OSDI 2018.
- R. Watson, J. Anderson, B. Laurie, K. Kennaway, "Capsicum: Practical Capabilities for UNIX", USENIX Security 2010.
- Unicode Standard Annex #15, *Unicode Normalization Forms*, and the Unicode normalisation stability policy.
- Bell Labs, Plan 9 *intro(5)*: the 9P protocol and fids.
- Athanor design: 02 (rings), 03 §2 (badges), 04 §4, §7, §7.1 (sealing, paging, resize).
