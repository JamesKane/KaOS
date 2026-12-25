<!-- SPDX-License-Identifier: BSD-2-Clause -->
# HLD-06 — Storage

> **Status:** Accepted, version 2 (2026-12-21); paths follow HLD-10-D7, and
> `EXECUTE` added, 2026-12-22; §4.2 follows LLD-05.5 since 2026-12-23,
> §4.4 to §4.12 follow LLD-06.2 to 06.9 since 2026-12-24. Version 2 adds fragmentation, case-blind
> queries and copies that would lose attributes (R-06.13 to R-06.15, HLD-06-D14 to D16).
> **Implements:** G-1, G-5, G-7; KD-7, KD-8, KD-9,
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
| R-06.13 | Fragmentation never makes a write fail while the volume has free space, and can be undone while the volume is in use | G-5, Charter §5.3 rule 3 |
| R-06.14 | A query can ignore case without spelling it out letter by letter, and an index still serves it | Charter §5.3 rule 3 |
| R-06.15 | The system's own tools never drop a user's attributes without saying so | G-1, G-5 |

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
`BEOS:TYPE`; the Storage Kit's classes; case-sensitive names;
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
| A badly fragmented file could stop growing with free space left, and no tool undid fragmentation | Extents are tree items with no limit per file; an online defragmenter (§4.8.10) | 3 | Users' accounts of BFS; btrfs's and XFS's online defragmenters |
| Case-blind matching only by `"[mM][pP]3"`, which an index serves badly | The `~=` operator over case-folded index keys (§4.8.6, §4.9.1) | 3 | Unicode default case folding |
| Attributes silently lost on a copy to another file system | The copy asks first, and offers an archive that keeps them (§4.12.1) | 3 | Haiku's experience with foreign file systems and with zip |
| Page cache in the kernel | The page cache is the fs server's `Paged` memory objects (Athanor 04 §7) | 1 | Arch §6 |
| Kernel `B_NODE_MONITOR` delivery with unbounded queues | Bounded per-subscriber queues; an overflow is reported (`B_WATCH_OVERFLOW`, new) so the subscriber rescans | 1 | Arch §1.6; Linux inotify's `IN_Q_OVERFLOW` shows the need |

## 4. Design

### 4.1 The stack

```
 application ── Storage Kit / POSIX (libroot) ─────────────────────────────┐
     │  namespace table: path prefix → directory capability (client side)  │
     │                                                                     │
     │ call: walk, open, export   ring: read, write, readdir; notices      │
     ▼                                                                     │
 ┌──────────────┐  mount crossing   ┌──────┐   change feed for mounts      │
 │ fs server    │◄─────────────────►│ vfs  │◄── mounts (B_WATCH_MOUNT) ────┘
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
client opens a **session** by a call on a badge, and the badge has an LBA range, so a partition is a badge,
not a separate server (§4.3). LLD-05.5 has the details.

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
- **The driver's death.** The pool goes with the driver, so a client keeps the data of a write until its
  completion, and submits what was open again. If the driver's restart may have lost the device's cache
  (`CACHE_KEPT` is not set), all writes since the last good flush count as lost (LLD-05.5 §4.7).

### 4.3 Partitions and volume discovery

The device_manager announces each block device (HLD-05). The **vfs** opens a whole-device
session, reads the **GPT** (or MBR), and for each partition asks the driver for a session
restricted to the partition's range. (The table's reader is small and fuzzed, and the vfs needs its
result to hand out ranges, so it is in the vfs: LLD-06.2 D-8.) It identifies the file system by probing with each
fs server's **probe** function, which runs in a throw-away domain on a read-only session,
so a hostile image cannot harm the vfs (R-06.9). It mounts according to policy: the boot
volume always, fixed volumes by default, removable volumes when the user or the policy
says.

### 4.4 The vfs

The vfs does **naming above the volumes**, not file I/O:

| Responsibility | How |
|---|---|
| The virtual root `/` | A tiny synthetic directory: the boot volume's `/system`, `/apps`, `/home` and `/var` (HLD-10-D7), `/dev`, and one entry per other volume by its name, as BeOS did `[Be]` |
| The mount table | `(covered directory, volume)` pairs; mounting and unmounting; `B_WATCH_MOUNT` notices |
| Volumes | The volume roster (`BVolumeRoster`), `fs_info`, the `B_FS_*` flags |
| Mount crossing | §4.5 |
| Starting fs servers | One per volume, restarted on a crash and remounted from the last commit (R-06.8) |
| The system namespace | A full namespace for the trusted servers that need one (registrar, Tracker) |

### 4.5 Namespaces, sessions and capabilities

**A namespace is a client-side table** in libroot, as Athanor 08 §2 intends: path
prefixes mapped to **directory capabilities**. The launcher builds it ([HLD-03](03-system-services.md)):
an application might get `/home/config/settings/<app>` read-write, `/system`
read-only, and nothing else. A path is resolved by finding the longest prefix and
walking the rest from that directory.

**Sessions and fids.** A client team holds **one session per fs server it uses**: a
`Badge` on the server's endpoint, which the vfs gets for it when the team first uses that
volume. A session by itself grants nothing: it can only redeem exports. Within a session the server keeps a **fid table**, as 9P does: a fid names
an open node and carries rights and a **floor** (below). Badges therefore scale with
teams, not with files, which matters because an endpoint holds a bounded number of live
badges. The client chooses the numbers of its fids, so an interrupted call leaks none.

**Rights on a fid.** `READ`, `WRITE`, `APPEND_ONLY`, `CREATE`, `DELETE`, `RENAME`,
`READ_ATTR`, `WRITE_ATTR`, `QUERY`, `WATCH`, `EXPORT`, `EXECUTE`. They only shrink, as capability
rights do. `EXECUTE` lets the loader make the file's text executable
([LLD-03.3](../lld/03.3-loader-service.md) §4.1).

**The floor.** A directory fid granted to a client confines it: walking `..` above the
directory the capability was granted for is refused, and an absolute symbolic link is
resolved against the client's namespace root, not the volume's. This is Capsicum's
"beneath" rule.

**Passing a node to another team.** A fid is not a kernel capability and cannot be sent.
To pass one (a `BMessage` carrying an `entry_ref`, the powerbox handing a chosen file to an
application) the holder asks its fs server to **export** the fid: the server mints a
`Badge` whose value names the node, the rights and the floor, and the holder sends that
handle ([HLD-04](04-messaging.md) carries it in the message). The receiver **redeems** it
in its own session for a fid. The server recognises the badge by its koid, among those it
minted; a receiver never calls a badge it was sent. A badge's last close tells the server to forget the export
(Athanor 03 §2). An export names either a **node**, or an **entry**: a directory and a name, looked up when it
is redeemed. `entry_ref` carries the second, so a file saved by rename-over is still what the ref opens.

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
| `Up(rest)` | `..` from the volume's root or the floor | Goes back to the directory it crossed from, which it remembers, or to its own namespace. The vfs tells the covering directory only to the system namespace |

The **proof** in `cross` is an export of the covered directory's fid, so a client crosses
only into mounts below directories it already holds. Relative symbolic links are followed by the
server; only absolute ones come back as `Link`.

**A server's restart** (R-06.8). The vfs keeps the server's endpoint and a small `Memory` in which the server
records sessions, fids and exports. The next server reads it, so all of them stay good. Writes since the last
commit are lost, and each fid that made some is told so once, with `B_IO_ERROR` (LLD-06.2 §4.12).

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
`Memory`** naming itself as pager (Athanor 04 §7, `K.57`); a large file has several, by size (LLD-06.8 §4.1). `mmap` gives the client a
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

1. writes most dirty data while changes still come in, then stops admitting them, copies the
   last (at most 1 MiB) and opens a new transaction: writers wait for a millisecond or two;
2. has every dirty data block and every changed tree node written to **newly allocated
   blocks**;
3. issues `FLUSH`;
4. writes the next pair of **superblock** slots (§4.8.2) with the new tree roots, the transaction
   number and a checksum, with `FUA`;
5. releases blocks for reuse: those that the transaction **before** this one freed. That is one
   commit more than a truthful disk needs. With one that lost a "flushed" commit, the volume before it
   is still whole, and the mount goes one back (LLD-06.4 §4.5).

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
| **Space** | `(offset)` | Free extents by place, and a summary for each allocation group. The order by size is in memory only (LLD-06.3 D-2) |
| **Index** (one per index) | `(typed value, ino)` | One entry per node that has the attribute |
| **Orphans** | `ino` | Nodes unlinked while still open, freed at last close or at mount |

**Block pointers carry checksums** (ZFS's design): a pointer to a block holds its
address, its checksum and the transaction that wrote it. The tree is therefore
self-validating: a block read back is checked against its parent's record, which catches
corruption, lost writes and writes that landed at the wrong address. The superblock
checks itself.

**Data** is in **extents** of whole blocks. Each extent item holds the checksums of its
blocks. A block size of **4 KiB** is the default and the minimum; volumes may choose up
to 64 KiB. Tree nodes are 16 KiB by default, so that trees are flat: a commit writes paths.

#### 4.8.2 Superblocks

A ring of **four superblock slots** at fixed places (the start of the volume, 1 MiB, and
two near the end). Each commit writes two of them, one at each end, and the next commit the other two. Mount reads all four and takes the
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
- **String keys are case-folded** (Unicode default folding, then NFC) before they are cut
  to 255 bytes (HLD-06-D15), by the volume's fixed tables (HLD-06-D7). One index so
  serves both `==` and `~=`: it finds the candidates, and the node's own value decides.
  Directory lookup does not use these indexes and stays case-sensitive. The cost falls on
  a case-sensitive **range** over strings (`name > "m"`), whose order the folded keys do
  not follow: it walks the whole index. It gives the same answers, more slowly.
- **Creating an index builds it in the background** over existing nodes (§3.3). Until
  it is built, the index is *building*: a query that needs it fails `B_BUSY` unless the
  caller asks for a scan.
- Removing an index drops its tree in a background step per commit.

#### 4.8.7 Free space

- The space tree records free extents. **Blocks freed in a transaction are not reusable
  until its commit and the next are durable** (step 5 of §4.7), or the previous commit's trees could
  be overwritten.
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

Read-only snapshots are not in the first version. They will use **birth times and dead lists**, as ZFS does
(Q-06.5): every pointer and extent has the transaction that wrote it anyway, so the first version writes
nothing extra for them. The format reserves two tree ids and a feature flag (LLD-06.3 §3.9).

#### 4.8.10 Fragmentation

Copy-on-write moves every rewritten block, so a file written at random places (a database,
a disk image) breaks into many extents. KFS plans for it (R-06.13, HLD-06-D14).

- **It never blocks a write.** Extents are items in a tree, so a file has no greatest
  number of them. Data takes several extents when no free run is long enough.
- **Avoid it.** Blocks are allocated at commit, not at `write`, so everything a file
  gained in a transaction is placed together. A program that knows a file's final size
  says so (`BFile::SetSize`, or a new `BFile::Preallocate`), and the allocator looks for
  one run.
- **Undo it.** The fs server has an **online defragmenter**. It rewrites a file's extents
  into longer runs through ordinary transactions, so a crash in the middle is an ordinary
  crash. It runs in the background I/O class, and stops while clients are waiting.
- **When it runs.** The server counts extents per file as it writes them. It considers
  only files whose average extent is short, that are read often enough to matter, and that
  have not changed lately. It never runs on battery. On flash, where a seek costs little
  and a rewrite costs wear, the threshold is far higher. LLD-06.4 sets the numbers from
  measurement.
- **Snapshots.** Rewriting an extent that a snapshot shares would store it twice, so the
  defragmenter skips shared extents (those not younger than the newest snapshot, §4.8.9).
- **Free space** is joined up by the same mechanism: emptying a nearly empty allocation
  group is a rewrite of the files in it.
- The user can ask for it per file, folder or volume from the volume's preferences and
  from a command, both of which show the state before and after.

### 4.9 Queries

#### 4.9.1 Language

BFS's query language `[Be]`, defined by LLD-06.5:

```
query      := or_expr
or_expr    := and_expr ( "||" and_expr )*
and_expr   := unary ( "&&" unary )*
unary      := "!" unary | "(" or_expr ")" | term
term       := attribute op value
op         := "==" | "!=" | "~=" | "!~=" | "<" | "<=" | ">" | ">="
attribute  := name | quoted name
value      := number | quoted string | time
```

String values with `==`, `!=`, `~=` and `!~=` may use `*` and `?` wildcards and `[...]`
classes, as BFS's did. `BQuery`'s push API (`PushAttr`, `PushOp`, `PushString`) builds the
same tree.

**`~=` and `!~=`** are `==` and `!=` ignoring case (HLD-06-D15): `name ~= "*.mp3"` finds
`Song.MP3`. Both sides are folded as index keys are (§4.8.6). They are a KaOS addition; on
a value that is not a string they are refused `B_BAD_VALUE`. Folding is Unicode's
default, the same in every locale, so a query's answer does not depend on the user's
language. Tracker's Find window uses `~=` unless the user asks to match case. The old
`"[mM][pP]3"` form still works.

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
sees a state that a crash could take back. What a query had of a node is found out before the node's first
change in a transaction, so no list of matches is kept. While a live query is open commits come every 2 s
(LLD-06.5 §4.7). Delivery is by §4.10's bounded queues.

### 4.10 Node monitoring

`watch_node(node_ref, flags, messenger)` `[Be]`, with `B_WATCH_NAME`, `B_WATCH_STAT`,
`B_WATCH_ATTR`, `B_WATCH_DIRECTORY`, `B_WATCH_ALL` and `B_WATCH_MOUNT`, and messages
`B_NODE_MONITOR` with opcodes `B_ENTRY_CREATED`, `B_ENTRY_REMOVED`, `B_ENTRY_MOVED`,
`B_STAT_CHANGED`, `B_ATTR_CHANGED`, `B_DEVICE_MOUNTED` and `B_DEVICE_UNMOUNTED`.

- A watch is registered **with the fs server that owns the node**, through a fid with
  `WATCH`, so a team watches only what it can reach. Mount watches are registered with
  the vfs, which owns mounts.
- The fs server puts notices into **a ring of the subscriber's session**, not through the vfs: one hop
  fewer, and the vfs is not a bottleneck for every change on every volume (HLD-06-D9). The subscriber's
  own kit makes the `BMessage` and posts it to the target. So the server never calls a program
  (LLD-06.6 §1).
- **Bounded.** The ring has room for about 1000 notices for each session.
  The fs server never waits for a subscriber. When the queue is full, the server drops
  further notices for that subscriber and, once it drains, sends one
  **`B_WATCH_OVERFLOW`** (new) so the subscriber rescans what it watches (R-06.7).
- Notices are sent at **write time** for stat and attribute changes (Tracker shows a
  file growing) and carry the transaction number, so a subscriber that also runs live
  queries can relate the two.
- A subscriber's death is learned from its session's badge closing; its watches go.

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
each **aligned to a page**, so its server can hand out a file as a sub-range of the
boot `Memory` without copying. It is built on the host by the image tool ([HLD-12](12-build-and-test.md)). The vfs serves it
itself: `init` has checked the image, and it needs no disk (LLD-06.7).

Each non-KFS file system is a separate fs server program sharing a **fs server library**
(sessions, fids, rings, the pager loop, notices) with KFS.

#### 4.12.1 Copies that would lose attributes

D10 stands: KaOS does not hide attributes in files of its own on other systems' disks. But
the user must not lose them unawares (R-06.15, HLD-06-D16).

- **The Storage Kit's copy** looks before it writes. If the target's `KnowsAttr()` is
  false and a source has attributes that KaOS cannot recompute, it returns the list before
  copying anything. `BEOS:TYPE`, when the registrar would compute the same type, and
  Tracker's own window and icon positions do not count.
- **Tracker** then asks **once for the whole operation**, naming the volume and what would
  be lost: **Copy as archive**, **Copy without attributes**, or **Cancel**. "Do the same for
  this volume" is offered.
- **The archive** is a **pax tar** file. Each attribute is an extended-header record under
  a KaOS vendor keyword, holding its name, type code and value. It has no 64 KiB limit, as
  zip's extra field has (Haiku's zip leaves out attributes beyond it); large values are members
  of their own, because other readers limit the header (LLD-06.9 §4.4). Other systems' `tar`
  still unpacks the files and ignores the records.
- **`cp` and `mv`** print one warning naming the count of files affected. `mv` to such a
  volume removes the source, so it **refuses** unless told to go on.
- **Drives in mixed use** keep working: nothing is added to the card that the user did not
  choose.

The same check serves any target without attributes, including a network file system later.

### 4.13 Threads and state in an fs server

KFS's server does all of this in one thread that never waits for the disk (LLD-06.4 §7): each row below is a kind of
work there, and what misses is parked. More threads come if the board's measurements ask for them.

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
| Block protocol | fs servers, vfs | Session call + queue pairs (LLD-05.5) |
| vfs protocol | Storage Kit, libroot, launcher, registrar, Tracker | Calls: `cross`, `up`, `mount`, `unmount`, `volumes`, `fs_info`, `watch_mounts` (LLD-06.2) |
| fs session protocol | Storage Kit, libroot | Calls for control, rings for data (LLD-06.2) |
| `Paged` file memory | Any client that maps | `Memory` capability from `open`/`mmap` |
| Node monitor and live query notices | Subscribers | A ring in the session; `BMessage`s made by the subscriber's kit (LLD-06.6) |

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

**As built (P2.storage, the classes).** `BStatable`, `BNode`, `BEntry`, `BEntryList`, `BDirectory`, `BFile`, `BSymLink`,
`BPath` and `BVolume` are in libbe (`system/kits/storage`), on the file protocol's client library
(`system/libs/fs`), which is linked into it. Each class has one private pointer (LLD-11.1 §4.2). What the table
does not say:

- **The team has one namespace**, loaded from the vfs at the first use. A call is made with the calling thread's
  own message page, so the classes may be used from any thread; an object is not locked, as in BeOS.
- **A fid is opened with as many rights as the way there has** (`kOpenMost` of `Namespace::open_at`): a class
  cannot know beforehand what a mount or a ref lets it do, and a call that needs a right that is not there is
  refused by the server then. `B_READ_ONLY` and `B_WRITE_ONLY` take rights away.
- **The working directory is libroot's.** A relative path without a `BDirectory` begins there. The kit takes the
  directory's path as text at that moment, so one that is moved meanwhile is not followed; a `BDirectory` is.
- **Refs.** `GetRef()` and `GetNodeRef()` put an export of the name or node into the ref, if the fid may export.
  A ref without one grants nothing: `B_NOT_ALLOWED`. A `BEntry` from a ref is that name alone, without its
  directory: `GetPath()`, `GetParent()`, `Rename()`, `MoveTo()` and `Remove()` are `B_NOT_ALLOWED`, because
  the server does not say where an exported name is (LLD-06.2 §4.6). A `BFile` from a ref makes the file if the
  name is gone and `B_CREATE_FILE` is asked for.
- **`BEntry::GetPath()`** is the directory's path, rebuilt by the server beneath its floor, with the paths of
  the directories that volumes cover before it, and then looked up again: an entry that this team's namespace
  does not reach has no path.
- **`BNode::WriteAttr()` at offset 0 replaces the value**, as BFS did; at another offset it writes a part.
- **`BVolume`** is the volume number of the team's namespace (`st_dev`). `GetRootDirectory()` finds a volume
  that the team has walked into or has as a mount.
- **`BQuery`** asks beneath a directory that the program has: `SetDirectory()`, or `SetVolume()` for the
  volume's root as the program reaches it. The predicate is LLD-06.5's text, also when it is built with the
  `Push` calls. A query that no index helps is refused unless `SetFlags(B_QUERY_SCAN)` allows the walk;
  `Fault()` and `FaultPlace()` say what is wrong with a predicate. Every ref it gives has what opens the entry.
  `PushDate()` takes seconds as a number, or words ("yesterday", "3 days ago"), which stay in the predicate as
  `%yesterday%` and become a number at each `Fetch()`.
- **The node monitor** (`<NodeMonitor.h>`) is LLD-06.6 §5.1's: `watch_node()` needs a `node_ref` that has its
  export, or a node that the program has open.
- **`BVolumeRoster`, `<fs_info.h>`** list the system's volumes as the vfs names them (`VOLUMES`); a volume that
  the team may not reach is left out by the roster, and `fs_stat_dev()` says its number and name only. The boot
  volume is the one that has `/system`.
- **`<fs_index.h>`**: `fs_create_index()`, `fs_remove_index()`, `fs_stat_index()` and, in place of the `DIR`
  functions, which need libroot, `fs_next_index()`. They answer the status itself, not −1 with `errno`. A query
  that needs an index that is still being built answers `B_BUSY`.
- **`BNodeInfo`** has the type, the preferred application and the program's place, which are attributes; a value
  that is no media type is not taken for one. Icons as bitmaps are not built yet (D-185).
- **`BMimeType`** reads the database's three directories itself, by the registrar's own rules
  (`servers/registrar/mime.cpp` is linked into libbe), and sends changes as messages. `B_OK` for a change by a confined
  program does not say that it counts (LLD-03.4 §4.8). A guess at a type uses rules and extensions that are at most 3 s
  old. `GetAppHint()` asks the registrar (`FIND_APP`); nobody can set it.
- **`BAppFileInfo`** shows a program's resources before its attributes, which is what the registrar goes by. What the
  program's own resources say cannot be set (`B_NOT_ALLOWED`); BeOS changed them.
- **`BResources`** reads the section of a program or library, and never writes one: that is the build's, and the
  registrar knows a program by its digest. A file that has only resources can be made and changed.
- **One namespace in a team.** Two would give out the same fid numbers on one session. A server that opens files
  by the client library and uses these classes gives the library the kit's (`Files::share()` in the registrar).

Tests: `h3_kfs` case `storage_kit` (libbe's sources in a service of `init`, against the vfs and KFS's server,
with the controls *one message page for all threads* and *`B_READ_ONLY` takes nothing away*, and those of
LLD-06.6 §5.1 for the monitor; its scenario `volumes` has the roster, the indexes and `BNodeInfo`), and
`qemu.storagekit` (a program with libbe and libroot; the disk is checked after the system was turned off).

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
| Kernel | `mem_scan` that also tells how many references a memory has, so that the pager knows when nobody maps a file any more (LLD-06.8 §4.7) |
| [HLD-03](03-system-services.md) | Namespaces built by the launcher; the registrar's MIME database; the `OPEN_BY_ID` policy |
| [HLD-04](04-messaging.md) | Capabilities in `BMessage`s; delivery to a looper in the subscriber's own team |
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
`~=` through an index against a scan, over names whose folding changes their length.
Attributes of every type and of sizes up to several MiB through the pax archive and back,
and the archive unpacked by the host's `tar`.

**Ageing.** A volume filled to 95 % and rewritten at random for many times its size: no
write fails for want of a long run, and the defragmenter restores read speed to a stated
share of a fresh volume's. The crash oracle runs with the defragmenter active.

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
| **HLD-06-D4** | **Commit whole transactions; a commit is the only durability point**; two pairs of superblocks | Metadata journal (BFS); log-structured (Rosenblum and Ousterhout 1992); soft updates (McKusick and Ganger) | Data and metadata atomic together; recovered state is a commit prefix; no replay |
| **HLD-06-D5** | **`fsync` commits the transaction** in the first version; an intent log later if measured necessary | Intent log from the start | Correctness first; the log is an optimisation with its own crash cases |
| **HLD-06-D6** | The page cache is the fs server's `Paged` memory objects; the server never touches a page it has not supplied | A private cache in the fs server plus separate paged objects (two caches, coherence problems) | One cache for `read` and `mmap` (R-06.6); Athanor's pager rule |
| **HLD-06-D7** | Names are **case-sensitive, normalisation-insensitive (NFC compare), preserving**; tables fixed per volume by Unicode version | Byte-exact (BFS); case-insensitive (FAT, APFS default) | Archives from other systems carry NFD names; BFS was case-sensitive and the toolchain expects it |
| **HLD-06-D8** | A query is opened on a directory capability and returns only nodes beneath it, redeemable by result tokens | Volume-wide queries for anyone (BFS) | R-06.5; a query is otherwise a way to list a whole disk |
| **HLD-06-D9** | Node monitor notices go **directly from the fs server** to subscribers over a bounded ring in the session, with an overflow notice; the vfs handles only mount notices | A change feed from every fs server through the vfs | One hop fewer; the vfs carries no per-change load; bounding is per subscriber either way |
| **HLD-06-D10** | **No attribute emulation** on FAT and exFAT | Sidecar files; a hidden attribute directory | Cards are shared with other systems; BeOS did not emulate |
| **HLD-06-D11** | Live queries are matched **at commit**, not at every write | At every write (BFS) | Bounded work; subscribers never see a state a crash can undo |
| **HLD-06-D12** | Partitions are **range-restricted sessions** on the block driver, not a partition server in the I/O path | A partition server forwarding requests | No extra hop; the driver checks the range |
| **HLD-06-D13** | Metadata written twice on single-device volumes by default | Single copy | A single bad sector on an SD card should not lose a directory; cost is metadata writes only |
| **HLD-06-D14** | **An online defragmenter from the first version**, rewriting through ordinary transactions, in the background, skipping shared extents | None (BFS); an offline tool; defragment as files are written (btrfs `autodefrag`) | Copy-on-write fragments more than BFS did, and BFS's users complained of it. Ordinary transactions need no new crash case |
| **HLD-06-D15** | **`~=` ignores case, and all string index keys are folded** | Case-sensitive only (BFS); a second, folded index per attribute | One index serves both. BFS was criticised for the I/O its indexes already cost, so a second is the wrong price. Case-sensitive string ranges are rare |
| **HLD-06-D16** | **Ask before a copy that loses attributes, and offer a pax tar archive** | Silent loss (BeOS, Haiku); sidecar files (refused by D10); zip | The user decides. pax records have no size limit that matters and other systems still read the files |

## 9. LLDs needed

| LLD | Must settle |
|---|---|
| **LLD-06.1 Block protocol** (= LLD-05.5) | Session call, ring slot layouts, the buffer pool and its slot rules for non-coherent devices, `INFO` fields, error codes, scheduling classes, range-restricted sessions |
| **LLD-06.2 vfs and fs session protocol** | Every call and ring operation with its arguments and statuses; fids, rights and floors; `walk` results; export and redeem; mount crossing; restart and reconnection after a server crash; limits |
| **LLD-06.3 KFS on-disk format** | Superblock, block pointer, tree node and every item layout; feature flags; checksum fields; inline data and attribute sizes; index key encoding per type, with case folding; the reserved snapshot fields |
| **LLD-06.4 KFS transactions and allocation** | Transaction life cycle, commit steps and their ordering, deferred frees, allocation groups, reservation arithmetic, metadata duplication, orphan handling, scrub, the defragmenter's choice of files and its thresholds, `kfs_check` |
| **LLD-06.5 Query language** | Grammar, value types and coercion, wildcard semantics, `~=` and `!~=` (folding, wildcards and classes under folding, their `BQuery` operators), index selection, the scan mode, result tokens, live query matching |
| **LLD-06.6 Notifications** | Node monitor and live query message fields, queue bounds, overflow notice, ordering guarantees |
| **LLD-06.7 bootfs server** | How the bootfs server serves the image to the vfs and Storage Kit. The **format** is [LLD-01.7](../lld/01.7-bootfs.md) |
| **LLD-06.9 Attribute archive** | The pax keyword and its value encoding (names, type codes, binary values), what the lossy-copy check ignores, the Storage Kit call and its result |
| **LLD-06.8 Page cache and pager** | Residency maps, the supply path (copy or move, Q-06.1), read-ahead, write-back with `mem_scan`, pressure response, resize |
| **LLD-06.10 Other file systems** (P3) | FAT32, exFAT and ISO 9660: the order of writes without transactions, names, times, what is refused |

## 10. Open questions

| # | Question | Leaning |
|---|---|---|
| Q-06.1 | `mem` `SUPPLY` copies pages from a source `Memory`. Should the kernel offer a variant that **moves** frames, so a DMA buffer becomes a cache page without a copy? | **Settled** (LLD-06.8 §4.3): copy. The pages are the driver's, so they cannot be moved. Another way for NVMe is Q-LLD-06.8.1 |
| Q-06.2 | When does `fsync` need an intent log? | When the toolchain's or a database's `fsync` latency on SD or NVMe misses a budget |
| Q-06.3 | Are four fs server ring threads right, or one per core? | Measure on the K3 with NVMe |
| Q-06.4 | Is duplicated metadata worth its write cost on NVMe and UFS, where the device already protects its media? | `mkfs.kfs` writes two copies unless told otherwise. Off for NVMe and UFS if measurement agrees |
| Q-06.5 | Snapshots: Rodeh's reference-counted clones, or ZFS's birth-time and dead lists? | **Settled** (LLD-06.3 §3.9): birth times and dead lists |
| Q-06.6 | Should KFS support multiple devices (mirroring) to repair data, not only detect? | Not in the first version |
| Q-06.7 | `B_WATCH_OVERFLOW` is new to the BeBook's API. Is a separate message right, or a flag on the next notice? | **Settled** (LLD-06.6 §4.3): a separate message |
| Q-06.8 | Which file locks do the toolchain's programs actually use? | Measure on the host with the port's test suite before building range locks |
| Q-06.9 | Does Tracker need `OPEN_BY_ID` for the whole system volume, or can it work from the user's home capability plus the powerbox? | HLD-03 and HLD-07 to decide |
| Q-06.10 | Is the defragmenter worth running unasked on flash at all, or only when the user asks? | Measure read speed by extent size on the RV2's SD card and NVMe and the K3's UFS |
| Q-06.11 | Which pax library: libarchive (BSD) in the Storage Kit's helper domain, or a small writer and reader of our own? | **Settled** (LLD-06.9 §4.6): our own |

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
- M. Tsai, "Be File System Retrospective" (2018), quoting Hacker News comments: BFS's
  fragmentation, "disk full" on appending to a fragmented file, the cost and case of its
  indexes. Users' accounts, not measured.
- Haiku ticket 11023 (zip loses attributes beyond 64 KiB); the paper on Haiku's metadata
  at DC-2011 (attributes lost on copying to most foreign file systems).
- IEEE Std 1003.1, *pax* (the extended header format).
- The Unicode Standard, default case folding (`CaseFolding.txt`).
