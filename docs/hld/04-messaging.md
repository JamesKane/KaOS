<!-- SPDX-License-Identifier: BSD-2-Clause -->
# HLD-04 — Messaging and the Application Kit

> **Status:** Accepted, version 2 (2026-12-21). Version 2 adds posts that never block,
> deadlock detection and the shared-document pattern (R-04.10, R-04.11, HLD-04-D9 to D12).
> §4.10 follows LLD-03.4 since 2026-12-23; §4.2, §4.3, §4.8, §4.11 to §4.13 follow LLD-04.1 and 04.3 to 04.5
> since the same day, and §4.2, §4.4 to §4.6, §4.8 and §4.11 follow LLD-04.2.
> **Implements:** G-1, G-4, KD-7, KD-8, KD-11, KD-16.
> **Depends on:** [01-architecture](../01-architecture.md) §5, [HLD-02](02-kernel.md),
> [HLD-03](03-system-services.md). **Used by:** every kit and server.

## 1. Scope

**In:** `BMessage` and its flat format; `BLooper`, `BHandler`, `BMessageFilter`,
`BMessageQueue`; `BMessenger` as a capability; the transport between teams (the
team's message endpoint, message connections on rings, capability deposits);
synchronous sends, replies and timeouts; ordering and flow control; dead-peer
detection; `BApplication`'s life and its handshake with the registrar; the client side
of `BRoster`; `BInvoker`, `BMessageRunner`; the scripting protocol; BeOS ports and
semaphores as libroot objects, and benaphores; the cost of a looper.

**Out:** the registrar's side of `BRoster` ([HLD-03](03-system-services.md) §4.5); the
app_server's drawing protocol, which is not `BMessage`-based ([HLD-07](07-graphics.md));
what an `entry_ref` capability names ([HLD-06](06-storage.md)); the kernel calls and
the ring protocol themselves ([HLD-02](02-kernel.md), Athanor 02, 03).

## 2. Requirements

| # | Requirement | Traces to |
|---|---|---|
| R-04.1 | The BeBook's messaging API keeps its meaning: `PostMessage`, `SendMessage` with and without a reply, `DetachCurrentMessage`, `SendReply`, `B_NO_REPLY`, filters, handler chains, scripting | G-1 |
| R-04.2 | No kernel port object and no data queued in the kernel; messages between teams flow on rings | KD-7, Athanor 03 |
| R-04.3 | A `BMessenger` to another team is a capability: it cannot be forged from integers, and it can target only the looper and handler it was minted for | KD-8, R-03.2 |
| R-04.4 | Messages from one thread to one looper arrive in the order sent | G-1 |
| R-04.5 | A sender learns of the receiver's death and a receiver of the sender's, without polling | Athanor `R.9`, 03 §2 |
| R-04.6 | A message received from another team is copied once and validated before any field is read | Athanor `R.8` |
| R-04.7 | Busy message streams make no system call per message | Athanor `R.6`, G-4 |
| R-04.8 | Capabilities (messengers, file refs, memory) travel inside messages | KD-8 |
| R-04.9 | Everything here runs in host tests over libsys-host | G-7, KD-16 |
| R-04.10 | A message posted within a team is never lost, and never blocks its poster, because a queue is full | G-4, Charter §5.3 rule 3 |
| R-04.11 | A deadlock between loopers of one team is reported with the names of the loopers in it, not left as a silent hang | Charter §5.3 rule 3 |

## 3. BeOS, and what changes

| BeOS | KaOS | Rule (Charter §5.3) |
|---|---|---|
| Each looper owns a **kernel port** with a capacity (100 by default in the BeBook, 200 in Haiku), drained into a `BMessageQueue` with no limit. A full port blocks a sender or fails its send, by timeout | Each team has one **message endpoint**; each looper an in-memory queue fed by calls and by **rings**; the capacity bounds only what other teams send (§4.7) | 1, 3, 4 |
| Locking one window from another can deadlock, with nothing to report it | Lock-order and wait-cycle checks, and one documented pattern for shared documents (§4.14) | 3 |
| A `BMessenger` is `(port_id, token, team)`: three integers anyone can fill in | A badge capability bound to one looper and handler, plus local tokens | 1 |
| The flat format (R5 and Haiku's) is packed, unaligned, 32-bit-sized, with a `B_POINTER_TYPE` that leaks addresses | A versioned, aligned, little-endian format, validated in one pass, with capability fields (§4.2) | 2, 4 |
| Synchronous replies go to a temporary reply port | Replies return on the connection's completion ring (§4.6) | 1 |
| `BMessageRunner` is served by the registrar | A per-team timer thread (§4.9) | 4 |
| Ports and semaphores are kernel objects in global id spaces | libroot objects scoped by capability (§4.11) | 1 |
| Benaphores are a programmer's trick | The native lock, on `addr_wait` | 4 |

The kernel's mechanisms (calls, badges, rings, doorbells) come from Athanor and its
sources: L4's synchronous IPC (Liedtke, SOSP 1993) and the measured cost of Mach-style
messaging (Athanor 03 §1), and the submission/completion queue shape of NVMe, virtio
and `io_uring`. The futex-style lock is Franke, Russell and Kirkwood's (Ottawa Linux
Symposium 2002), which the BeOS benaphore anticipated.

## 4. Design

### 4.1 Objects at a glance

```
 Sending team                                   Receiving team
 ────────────                                   ──────────────
 BMessenger ── badge B (bound: looper L, handler H) ─► team message endpoint E
     │                                                    │ received by the
     │  cold: ipc_call(B, message ≤ 248 B, ≤ 3 caps)      ▼ dispatcher thread
     │                                                  L's queue ◄───┐
     │  hot:  connection C(sender team → L)                           │
     │        SQ ring (sender writes): messages, arena ───────────────┘ drained by L
     │        CQ ring (L writes): replies, credits ──► waiting sender threads
     │        doorbells: sender → L's Signal bit; L → sender's Signal bit
```

- **Team message endpoint.** Every team that links the Application Kit has one
  `Endpoint`, created by libbe at start. Its only receiver is the team's **dispatcher
  thread** (`_msg_dispatch_`), which never runs user code: it accepts connections,
  deposits and cold messages, puts them on loopers' queues, and replies at once.
- **Looper queue.** Each `BLooper` has an in-memory multi-producer queue and one
  `Signal`. Local posters push and raise bit 63 only if the looper is asleep (a waiter
  flag on the queue, as a futex does). The looper waits on a `Wait_Set` holding its
  signal (§4.12 for fan-in).
- **Connection.** A ring pair (Athanor 02 §2) from one sending team to one looper,
  made when traffic is hot (§4.4).

### 4.2 `BMessage` and its flat format

`BMessage` keeps its BeBook interface: a `what` code; named fields, each an array of
items of one type; `Add*`, `Find*`, `Replace*`, `Remove*`; `GetInfo`, `CountNames`;
`Flatten`, `Unflatten`; `WasDelivered`, `IsSourceWaiting`, `ReturnAddress`,
`Previous`. Type codes keep their BeOS values (`B_INT32_TYPE` = `'LONG'`,
`B_STRING_TYPE` = `'CSTR'`, `B_REF_TYPE` = `'RREF'`, `B_MESSENGER_TYPE` = `'MSNG'`, …)
so archived settings and `hey` scripts carry over.

**Changes to types.**

| Type | Change |
|---|---|
| `B_POINTER_TYPE` | Local only. Flattening a message that holds one for another team fails `B_BAD_TYPE`; within a team it is kept for compatibility |
| `B_MESSENGER_TYPE` | A capability field (below) |
| `B_REF_TYPE` (`entry_ref`) | The BeOS `(device, directory, name)` identifiers, plus an optional capability field: the badge the fs server minted when the sender **exported** the node ([HLD-06](06-storage.md) §4 owns `entry_ref`'s new form). Without the capability the ref can be compared and shown, not opened |
| `B_HANDLE_TYPE` `'HNDL'` (new) | Any other capability: a `Memory` (an area), a session badge, a `Signal` |
| `B_INT64` sizes | `ssize_t`, `size_t`, `off_t`, `bigtime_t`, `team_id`, `thread_id` are 64-bit (HLD-03-D4) |

**Flat format, version 1** (HLD-04-D1). All integers little-endian (RV64 and the
development hosts are little-endian; a big-endian reader byte-swaps, but none is
planned). Every offset is from the start of the message, every section 8-aligned, and
every size checked against the total before use.

```
Header (64 bytes)
  +0   magic        u32   'KMSG' (0x4B4D5347)
  +4   version      u16   1
  +6   header_size  u16   64
  +8   total_size   u32   whole message, ≤ the connection's limit
  +12  flags        u32   REPLY_WANTED, IS_REPLY, HAS_OUT_OF_LINE, WAS_DROPPED, ...
  +16  what         u32
  +20  field_count  u32
  +24  fields_off   u32   field table, field_count × 32 bytes
  +28  names_off    u32   UTF-8 names, NUL-terminated
  +32  data_off     u32   items
  +36  data_size    u32
  +40  cap_count    u16   capability slots this message refers to
  +42  specifier    u16   current specifier's index + 1, 0 = none (§4.13)
  +44  reply_id     u32   for REPLY_WANTED / IS_REPLY (§4.6)
  +48  route        u32   on a connection: the receiver's number for the sender's badge (§4.3)
  +52  reserved     u32   0
  +56  cap_base     u16   nested message: its first slot among its parent's
  +58  reply_cap    u16   the return address: slot + 1, 0 = none
  +60  reserved     u32   0
Field entry (32 bytes)
  +0  type u32 | +4 flags u32 (FIXED_SIZE, CAPABILITY) | +8 name_off u32 | +12 name_len u32
  +16 count u32 | +20 data_off u32 (8-aligned) | +24 data_size u32 | +28 name_hash u32
Items
  fixed-size types: count items, packed at their natural alignment
  variable-size types: count × (offset u32, size u32), then the bytes, each 8-aligned
  capability types: count × u32 indices into the message's capability vector;
                    refs are items with such an index beside the identifiers
```

**There is one encoding of each message**, and every other is refused ([LLD-04.1](../lld/04.1-flat-message.md) §3.5).
A message that is flattened to memory or a file has no capabilities: their fields come back empty.

Why not BeOS's format: it was not designed to be read from an untrusted peer. Its sizes
and offsets are unchecked by construction, its items are unaligned (a 64-bit load of a
field is a misaligned access, slow or trapping on RV64), its pointer type leaks addresses,
and it has no place for capabilities. The new format is validated in one linear pass
(every offset where a running sum puts it, every name terminated and different, padding 0, capability
indices in order), after which `Find*` returns pointers into the copy without
further checks. Field lookup uses `name_hash` and a sorted index built on unflatten.

**Capabilities in a message.** The flat bytes hold indices; the handles travel beside
them in a **capability vector**:

- By **call** (§4.4, cold path): up to 3 handles ride the call itself (Athanor 03 §1).
- By **ring**: a ring carries only bytes. The sender first **deposits** the handles with
  one `ipc_call` to the receiving team's endpoint (`DEPOSIT`, up to 3 handles a call,
  repeated as needed); the dispatcher keeps them in a per-connection deposit table under the sender's
  number. The message on the ring then names it. **Capabilities in a reply are kept by the replier, and the asker
  fetches them** (`FETCH`): a server never calls a client, which might not answer ([LLD-04.2](../lld/04.2-transport.md)). A
  deposit not claimed by a message within the connection's life is closed at its end.
- Messages with capabilities therefore cost one call per 3 capabilities. That is the
  price of `R-04.8` on rings; drag and drop, `B_REFS_RECEIVED` and messenger exchanges
  are its main users and are not per-frame traffic.

**Size limits.**

| Path | Largest message |
|---|---|
| Cold call | 256 bytes flat, less 8 for each capability: 248 with a return address |
| Ring, in the arena | A quarter of the arena: 2 KiB with the default 8 KiB arena (changed 2026-12-24) |
| Ring, out of line | Up to 64 MiB: the sender puts the flat bytes in a sealed `Memory` and deposits it (`LARGE`) |
| Anything larger | Send an area (`B_HANDLE_TYPE`) and its size |

### 4.3 `BMessenger`

A `BMessenger` to a looper in **the same team** is `(looper token, handler token)`, as
in BeOS. To a looper in **another team** it holds a **badge** on that team's message
endpoint (Athanor 03 §2) plus cached tokens.

- **The badge binds the target** (HLD-04-D2). The receiving team records, per badge
  value, the looper and handler (or "the looper's preferred handler") it was minted for.
  The dispatcher and the looper use that binding, not tokens from the message, so a
  holder cannot retarget a messenger at another window of the same team. A return address is no
  exception: it names one handler too. On a connection, a message names the badge it comes by with a
  number that the receiver gave out when that badge was presented (header +48).
- **A messenger lets its holder send messages, not commands** ([LLD-04.3](../lld/04.3-loopers.md) §4.2,
  2026-12-23). Every message to another team carries a return address, so scripting, input, quitting and the
  editing commands are accepted only by a grant made for scripting. The registrar hands these out.
- **Minting.** A team mints badges on its own endpoint (it holds `MANAGE`). It mints one
  when it first sends a messenger to one of its own loopers to another team (a
  `ReturnAddress`, a `BMessenger` field, a scripting reply). The value stands for (looper, handler,
  purpose), whoever receives it; each sending mints one more badge with it, and the team keeps none itself, so
  that `BADGE_GONE` speaks of the others. Copying a messenger handle to a third team copies the
  badge: the third team uses the same grant, which the receiver cannot tell apart, by
  design (a badge identifies the grant, not the holder).
- **Getting one** for another application: by being sent one, or from the registrar
  (`BMessenger(signature)`, `BRoster`), subject to HLD-03 §4.4.5.
- **Validity.** `IsValid()` is true while the badge resolves and no `PEER_GONE` or
  `Revoked` has been seen. `Team()` returns the receiver's koid.
- **Badge count.** A busy team can hold thousands of live badge values (Tracker's
  windows × the applications that hold messengers to them). Athanor's built kernel allows
  256 values per endpoint; KaOS needs that limit raised to the object budget
  ([HLD-02](02-kernel.md), reported).

### 4.4 Sending: cold calls and hot connections

**Cold path.** A message to a looper with no connection from this team is sent by
`ipc_call` on the badge, inline if its flat form fits (§4.2), with up to 3 capabilities.
The dispatcher copies, validates, enqueues on the looper's queue and replies at once,
so the sender waits for the dispatcher, never for the looper's current handler.

**Becoming hot** (HLD-04-D3). The kit opens a connection to a looper when:

- a message does not fit a call;
- the looper is at its capacity, and the sender has time to wait (§4.7);
- the team has sent more than 8 messages to that looper in the last second;
- the caller asked (`BMessenger::SetConnection(true)`, a KaOS extension for servers
  that know their clients are chatty).

**Connection protocol.** One call sets it up; after that only doorbells cross the
kernel, and only when a side sleeps.

```
sender:    make region S (sealed Memory: header, SQ tail, slots, arena of 8 KiB; CQ head)
           make doorbell D_s on its own Signal bit for "space or replies"
sender  -> ipc_call(badge, CONNECT { sizes, flags }, caps: [S read-only, D_s, a badge on the sender])
dispatcher: check sizes against the looper's limits and the team's budget
           make region R (sealed: header, CQ tail, CQ slots, arena of 4 KiB; SQ head)
           make doorbell D_r on the looper's Signal, bit chosen per §4.12
           record connection { badge value, S, D_s, R }; hand it to the looper
dispatcher -> reply(ok, caps: [R read-only, D_r, a badge for the connection])
```

- The SQ carries messages, one slot of 32 bytes each (LLD-04.2 §3.3). Flat bytes go in the sender's arena,
  a byte ring that the sender reuses as the looper's `head` advances (messages are taken
  in order, so freed space is always the oldest).
- The CQ carries replies and credits back (§4.6).
- Default sizes: 64 SQ slots, 8 KiB arena, 64 CQ slots, and 4 KiB for replies: 20 KiB per connection, about 30 with
  the kernel's objects. (Changed 2026-12-24 from 16 KiB: 500 connections took more than §4.12's 16 MiB.)
  A looper may ask for more on its endpoint (the app_server's and media_server's do).
- The dead-peer rules of §4.8 rely on `BADGE_GONE` only, in both directions.

**Senders within a team.** A ring has one producer (`R.1`). Threads of the sending team
that send to the same looper share the connection under a benaphore on the producer side.
Contention is rare (one window thread usually talks to one peer). A thread that finds the lock held waits for it, and
never goes round it by a cold call: its own earlier message may still be in the ring (changed 2026-12-23).

**Idle connections** are closed after 30 s without traffic by the sender. A receiver with too many takes a silent one
back; a word in its region settles who was first ([LLD-04.2](../lld/04.2-transport.md) §4.9). The regions go back to their owners' budgets.

### 4.5 Ordering

- **Per thread, per looper, FIFO** (R-04.4). The cold path completes before the call
  returns (the message is on the looper's queue), and the hot path is a FIFO ring. A
  thread that switches from cold to hot therefore never reorders its own messages.
- **Across threads** of one team, or across teams, no order is promised, as in BeOS,
  where two writers to one port interleaved arbitrarily.
- **Local messages** (same team) go straight to the looper's queue in posting order.
- A looper drains its connections round-robin, one message each per turn, so one chatty
  peer cannot starve another. Local messages go to the queue at once.

### 4.6 Synchronous sends and replies

`SendMessage(msg, &reply, deliveryTimeout, replyTimeout)` (HLD-04-D4):

0. **Without a connection, a message that fits goes by one `ipc_call`**, and the looper's answer is that call's reply
   ([LLD-04.2](../lld/04.2-transport.md) §4.3; since 2026-12-23). Both timeouts together are the call's deadline, which
   covers the answer too (`BOUNDED`). Most questions are asked once. What follows is for a connection.
1. Open a connection if the message needs one (§4.4).
2. Take a **reply id** from the connection (a counter) and a per-thread reply slot (a
   word the thread waits on with `addr_wait`, plus a pointer for the reply).
3. Put the message on the SQ with `REPLY_WANTED` and the reply id. Wait for SQ space up
   to `deliveryTimeout` (`B_TIMED_OUT` if none).
4. Wait for the reply up to `replyTimeout`. Whichever sending thread wakes on the
   connection's doorbell drains the CQ and hands each reply to its waiting slot. A reply
   for an id nobody waits on (its waiter timed out) is dropped.
5. On the receiver's side, `BMessage::SendReply()` puts the reply on that connection's CQ
   with `IS_REPLY` and the id. A message deleted without a reply while `REPLY_WANTED` is
   set sends `B_NO_REPLY` automatically, as BeOS does.

**Completions always fit** (Athanor 02 §4): a sender keeps at most `cq.count` replies
outstanding on a connection, and waits for a slot otherwise.

**Why not `ipc_call` for all synchronous sends.** A stream of them on a connection needs no kernel entry while
both sides are busy. Version 2 used the CQ always, because a taken call dropped its deadline (Athanor D18).
That turned out to be a hole for every call, cold messages too: a program that takes calls and never
answers would hold the registrar. So the kernel gets `BOUNDED` calls.

**Asynchronous replies.** `SendMessage(msg, replyTo)` sends a messenger for `replyTo`
in the message (minting a badge if it is in this team, §4.3); the reply is an ordinary
message to it.

### 4.7 Flow control

BeOS programmers' most repeated complaint was of **lost messages**: a full port or an
exhausted kernel pool failed the send, and few programs checked. Haiku's `PostMessage()`
sends with a timeout of 0, so it still fails on a full port. Blocking instead is no cure:
two windows with full queues that post to each other would hang. KaOS separates the two
cases.

**Within a team, a post always succeeds** (R-04.10, HLD-04-D9). `PostMessage()`, and an
asynchronous `BMessenger::SendMessage()` to a local looper, append to the looper's queue
whatever its length and whatever the timeout. They never block and never return
`B_WOULD_BLOCK`. This matches the BeBook, whose `BMessageQueue` is "virtually unlimited".

- The bound is the **team's memory budget** (HLD-03 §4.8): a post fails, with
  `B_NO_MEMORY`, only when the team is out of memory. No other team is affected.
- A debug build reports a looper whose queue passes its capacity, and again at each
  doubling, with the looper's name and the commonest `what` code in the queue.
- **Pulses do not pile up.** `B_PULSE`, and a `BMessageRunner` firing whose predecessor is
  still queued at a local looper, are skipped, not queued. A skipped firing does not count
  against the runner's count. A runner aimed at another team sends with a timeout of 0, so
  that one full peer never delays the timer thread; a firing that does not fit is skipped
  by the same rule.

**Between teams, the receiver limits the sender.** A looper's **capacity**
(`B_LOOPER_PORT_DEFAULT_CAPACITY`, 200 as in Haiku) is the number of messages **from other
teams** queued but not yet handled. Local messages do not count, so a busy team cannot
shut out its peers.

- At capacity the looper **stops draining its rings**. Their SQs fill,
  and senders wait for space (Athanor `R.7`, with a deadline) or get `B_WOULD_BLOCK` /
  `B_TIMED_OUT` for a timeout of 0 or a finite one, as `write_port` behaved.
- The **cold path** cannot block the dispatcher. A cold message to a full looper is
  answered `B_WOULD_BLOCK`; the kit then opens a connection and waits on its ring
  according to the caller's timeout.
- A send that fails returns its status, as in BeOS. The Kit's own code checks every one.
- Two teams whose loopers each wait without a timeout on the other's full queue can still
  hang each other. Neither team can see the whole cycle. The rule for programs is a finite
  delivery timeout on any send to another team from a looper's thread; whether the Kit
  should enforce one is Q-04.6.

**Ports** (§4.11) keep their BeOS capacity and blocking, because their callers choose both.

### 4.8 Dead peers

| Event | The other side learns by | Kit's response |
|---|---|---|
| Receiving team dies | `BADGE_GONE` for the badge that the looper's side holds on the sender; a cold call fails `Revoked` | Messenger invalid; waiting senders return `B_BAD_PORT_ID`; pending replies `B_NO_REPLY` |
| Sending team dies | `BADGE_GONE` for the badge that each connection has (§4.12), and for a grant when its last holder goes | What is in the ring is still taken, then the connection is torn down, unclaimed deposits closed; `REPLY_WANTED` messages still queued are discarded silently |
| A looper quits, the team lives | The looper's connections are marked closed; its badges are revoked (`badge_revoke`) | Senders see `B_BAD_PORT_ID` |
| A peer writes garbage | `R.8`: the ring closes for good | Same as the peer's death, and a syslog record |

A server restarted by `init` comes back with a new endpoint (HLD-03 §4.6), so old
messengers fail and clients look the server up again.

### 4.9 `BLooper`, `BHandler`, filters, `BInvoker`, `BMessageRunner`

These keep the BeBook's semantics; the notes below are what the transport changes.

- **`BLooper`** runs one thread. Its loop: wait on its `Wait_Set`; drain local posts and
  connections into the queue; take one message; run filters; `DispatchMessage()`;
  delete or keep (`DetachCurrentMessage`). `Lock()` is a benaphore (§4.11).
  `B_QUIT_REQUESTED` and `Quit()` are unchanged.
- **`BHandler`** chains, `SetNextHandler`, `MessageReceived`, `ResolveSpecifier`,
  `GetSupportedSuites`, `StartWatching` / `SendNotices` are unchanged. Watching across
  teams sends a messenger, so it is subject to §4.3.
- **`BMessageFilter`** and **`BMessageQueue`**: unchanged, in-team only.
- **`BInvoker`**: unchanged; its target is a `BMessenger`.
- **`BMessageRunner`** (HLD-04-D5): BeOS asked the registrar to send the messages.
  KaOS runs one **timer thread per team** (`_msg_runner_`), started on first use, with a
  heap of runners and one kernel deadline wait (`signal_wait` with a deadline, Athanor
  06 §4) for the soonest. Each firing is an ordinary send. Rationale: no registrar round
  trip per tick, no registrar state to rebuild after a restart, and the runner dies with
  its team. `B_PULSE` (`SetPulseRate`) uses it.

### 4.10 `BApplication`, `BRoster` and the registrar handshake

**Start.** `BApplication(signature)`:

1. libroot has already read the startup block (HLD-03 §4.4.1): the registrar's
   messenger and the lookup badge are known.
2. Create the team endpoint, the dispatcher thread, the application looper.
3. `REGISTER { signature, flags, app messenger, a thread's handle }` to the registrar, synchronously
   (the handle proves which team this is, [LLD-03.4](../lld/03.4-registrar-protocols.md) §4.2). The
   registrar may answer "already running" for single or exclusive launch: the constructor
   then forwards `argv` and refs to the running instance and sets its status to
   `B_ALREADY_RUNNING`, as in BeOS.
4. `Run()` delivers `B_ARGV_RECEIVED`, `B_REFS_RECEIVED` (queued by the registrar), then
   `ReadyToRun()`, then the loop.

**Connections to other servers** are made lazily: the app_server's on the first
`BWindow` ([HLD-07](07-graphics.md)), the media_server's on the first Media Kit call.

**End.** `B_QUIT_REQUESTED` asks every window, then the application; `Quit()` unregisters
from the registrar. A team that ends without unregistering is removed by the registrar
when its domain ends (HLD-03 §4.5.1).

**`BRoster`** is a client of the registrar's loopers: `IsRunning`, `TeamFor`,
`GetAppInfo`, `GetAppList`, `Launch`, `FindApp`, `ActivateApp`, `Broadcast`,
`StartWatching`, `AddToRecentDocuments`, `GetRecentDocuments`. `Broadcast` is a request
to the registrar, which sends to each application on the sender's behalf only if the
sender's manifest allows broadcasting (`script:any`; otherwise to the sender's own team only).

### 4.11 Ports, semaphores and locks in libroot

**Benaphore** (the native lock, HLD-04-D6). A 32-bit word: 0 free, 1 held, 2 held with
waiters. Acquire is one atomic compare-exchange when free; on contention it sets 2 and
calls `addr_wait`; release is one atomic exchange, and `addr_wake` only if it was 2
(Drepper's three-state mutex). `BLocker` is a recursive benaphore with an owner thread.

**Semaphores.** `create_sem(count, name)` returns a `sem_id` naming a libroot object: a count, and the
waiting threads in their order, each asleep on a word of its own ([LLD-04.4](../lld/04.4-sync-objects.md) §4.3).
`acquire_sem_etc(id, n, flags, timeout)` honours `B_TIMEOUT`, `B_RELATIVE_TIMEOUT`,
`B_ABSOLUTE_TIMEOUT` and `B_CAN_INTERRUPT`; `release_sem_etc` honours
`B_DO_NOT_RESCHEDULE` (no wake-and-switch: KaOS never switches on a wake anyway).
`delete_sem` sets the flag and wakes all; waiters return `B_BAD_SEM_ID`.

- A semaphore **shared between teams** is POSIX's `sem_t`, a count without an order, in a sealed `Memory` that both map; it is
  passed by capability (`B_HANDLE_TYPE`). This needs `addr_wait` keyed by (memory object,
  offset), which Athanor specifies and has not built (03 §4); KaOS needs it built
  ([HLD-02](02-kernel.md), reported), and needs the wait-record pool charged per domain
  (Athanor Q28).
- `sem_id` is a per-team number. There is no `get_next_sem_info` over other teams.

**Ports.** `create_port(capacity, name)` makes a **port object**: an inbox with the same
capacity rule as a looper's (a queue fed by the team endpoint's dispatcher; no
connections, since no thread would drain them), carrying `(int32 code, bytes)` messages instead of `BMessage`s. It is in libroot; libbe adds the
road to other teams, so a program without libbe has ports for itself.
`write_port_etc`, `read_port_etc`, `port_count`, `port_buffer_size_etc`, `close_port`,
`delete_port` keep their semantics, timeouts and capacity rule. Differences:

- Another team writes to a port only with a capability for it, sent in a message, or
  published by the owner through the registrar's named-port service (by policy).
  `find_port(name)` searches the caller's own team, then that service.
- `set_port_owner` across teams is refused: ownership moves only by capability.
- The largest port message is 256 KiB, as in BeOS; above 240 bytes it goes to another team in a `Memory`.

### 4.12 What a looper costs, and fan-in (architecture Q-1)

**Cost of one looper** (an estimate to be measured):

| Item | Cost |
|---|---|
| Kernel objects | One `Thread`, one `Signal`, one `Wait_Set` (and a share of the team's `Sched_Context`) |
| Stack | 256 KiB reserved as `Zero` memory, typically 8–16 KiB touched |
| Queue and handler tables | Under 4 KiB |
| Each connection to it | 20 KiB of sealed memory, split between the two teams |

A window is a looper, so Tracker with 50 windows costs roughly 50 threads and 1–2 MiB.
Athanor's built arenas hold 511 objects of a kind for the whole machine, which a desktop
exceeds at once; KaOS needs the arena sizing profile (`K.40`, [HLD-02](02-kernel.md),
reported).

**Fan-in.** A `Signal` has 64 bits. A looper gives each connection's doorbell one of 62 (two are its
own); past 62 connections, connections share bits (bit = connection number
mod 62), and a wake on a shared bit scans that bit's connections' cursors, which costs a
few cache-line reads each. The registrar and app_server are the only loopers expected past 62.
A looper cannot watch each doorbell for `PEER_GONE`: a `Wait_Set` holds at most 63 registrations (Athanor 03
§5). So `CONNECT`'s answer gives the sender a badge that stands for the connection, and `BADGE_GONE` tells
the dispatcher of its end, for any number of them (changed 2026-12-23, LLD-04.3 §4.4).

**Answer to Q-1** (HLD-04-D7): **one connection per (sending team, receiving looper),
made only when hot (§4.4) and closed when idle.** Most pairs never get one: a
notification to 30 watchers goes by 30 cold calls. The alternative, one ring per team
pair drained by the receiving team's dispatcher, saves memory but adds a thread hop to
every message, which costs a cross-core wake (Athanor 07 §9: about 2–3 µs) on the
latency-critical path to a window.

**Measurement plan** (spike M-1, before P2 exits). The transport is built first with
HLD-04-D7's connections, and its LLD keeps the choice of ring behind one interface, so that
a failure changes that part alone (changed 2026-12-23: the work goes on in QEMU, whose times
prove nothing here). On the Orange Pi RV2, with
1, 10, 100 and 500 sending teams to one looper: messages per second, p50 and p99 latency
from post to `MessageReceived`, memory per connection, and the same for the team-pair
alternative. Pass rule: per-looper connections keep p99 below 100 µs at 100 senders and
use under 16 MiB at 500. If they fail, servers (registrar, app_server) get the team-pair
ring and windows keep per-looper connections.

### 4.13 Scripting

The BeBook's scripting protocol is kept whole `[Be]`:

- **Commands**: `B_GET_PROPERTY`, `B_SET_PROPERTY`, `B_CREATE_PROPERTY`,
  `B_DELETE_PROPERTY`, `B_COUNT_PROPERTIES`, `B_EXECUTE_PROPERTY`,
  `B_GET_SUPPORTED_SUITES`.
- **Specifiers**: `B_DIRECT_SPECIFIER`, `B_INDEX_SPECIFIER`,
  `B_REVERSE_INDEX_SPECIFIER`, `B_RANGE_SPECIFIER`, `B_REVERSE_RANGE_SPECIFIER`,
  `B_NAME_SPECIFIER`, `B_ID_SPECIFIER`, stacked in the `"specifiers"` field and popped by
  `ResolveSpecifier()` along the handler chain.
- **Suites**: `suite/vnd.Be-application`, `-window`, `-view`, `-handler`, and the
  controls' suites, described by `BPropertyInfo`. Replies carry `"result"` and `"error"`.
- **`hey`** is shipped as a command-line tool. It obtains its target's messenger from
  the registrar (`BRoster`), so it is subject to the `script:` grant (HLD-03 §4.4.5); in
  a Terminal it is a trusted tool and may script any application by default.
- **A messenger is not enough**: scripting needs a grant made for it (§4.3). One that came with a message can be
  answered.
- Properties that would hand out capabilities (`"Messenger"` of a window) return a badge
  minted for the asker, so a scripting client never gains more than a messenger to what it
  could already reach.

### 4.14 Deadlocks, and sharing a document between windows

A thread per window (G-1) makes every program with two windows a concurrent program.
BeOS's porters and its larger applications suffered most from one thing: windows that lock
each other. KaOS keeps the model and adds a check and a pattern.

**Wait cycles** (HLD-04-D10). A thread that must wait for a looper's lock, or for a
synchronous reply from a local looper, first records what it waits for in a table of its
team. It then follows the chain: the lock's owner, or the looper's thread, and what that
waits for. This runs only when the thread is about to sleep, so an uncontended lock pays
nothing.

| Cycle | Every build | Debug build, also |
|---|---|---|
| A synchronous send whose reply can never come, because every wait in the cycle has no timeout. Includes a looper that sends to itself and waits | The send fails with **`B_WOULD_DEADLOCK`** (new; the value of `EDEADLK`) | A report naming each looper and what it waits for |
| Looper locks only, with no timeout | The wait goes on, since `Lock()` fails only when the looper is gone and callers rely on that. One syslog record names the loopers | `debugger()` with the same report |
| Any wait in the cycle has a timeout | Nothing; it resolves itself | A report |

**Lock order.** Debug builds also record the order in which looper locks are taken, and
report the first time two loopers are locked in opposite orders, **even if no hang
happened**. This finds the deadlock that appears once a month on a user's machine. The
technique is that of FreeBSD's `WITNESS`. A synchronous send made while holding another
looper's lock is reported too.

**The shared-document pattern** (HLD-04-D11). The KaOS Book documents one way for several
windows to show one document, and the system's own applications use it:

1. The document is a **`BLooper` with no window**. It alone changes the data.
2. A window asks for a change by **posting a command** to the document.
3. The document tells its windows with `SendNotices()`; they watch with `StartWatching()`.
4. For drawing, a window holds an **immutable snapshot** (`std::shared_ptr<const T>`) that
   arrives with, or is fetched after, the notice. `Draw()` takes no lock but its window's.
5. A window **never locks another window** and never waits for one.

It needs no new class. A program ported from a one-thread toolkit cannot easily take this
shape; one lock around the whole program is what BeOS's ports used. Several
windows may not share one looper thread (HLD-04-D12).

## 5. Interfaces

| This HLD provides | To |
|---|---|
| libbe's transport: the team endpoint protocol (`MESSAGE`, `ASK`, `CONNECT`, `JOIN`, `DEPOSIT`, `FETCH`, `PORT`) and the connection ring layout | Every kit and server; the registrar; HLD-07, HLD-08, HLD-09 use connections for their own protocols |
| The flat `BMessage` format v1 | Archiving (`BArchivable`), settings files, the clipboard, drag and drop, attributes holding messages ([HLD-06](06-storage.md)) |
| Benaphores, semaphores and ports in libroot | Every program, the POSIX layer's `pthread_mutex` and condition variables ([HLD-10](10-posix-and-toolchain.md)) |

| This HLD uses | From |
|---|---|
| `ipc_call`, `ipc_recv`, `ipc_reply`, badges, `badge_revoke`, `Signal`, `Wait_Set`, `Doorbell`, sealed `Memory`, `addr_wait` keyed by memory object | [HLD-02](02-kernel.md) |
| The ring library (Athanor 02, `lib/ring`) | `lib/` ([01](../01-architecture.md) §11) |
| The startup block, registrar protocols, lookup | [HLD-03](03-system-services.md) |
| `entry_ref` as a capability | [HLD-06](06-storage.md) |

## 6. Targets

Nothing differs between targets except speed. On the K1 a cache line moves between cores
in about 130 ns (Athanor 07 §9 notes VectraOS's RISC-V figure), so the ring round trip
is near 1 µs and the doorbell's avoidance of system calls matters more than on arm64.
QEMU's TCG does not reorder memory, so ordering bugs show only on the boards (§7).

## 7. Testing

| Where | What |
|---|---|
| Host | Flat format: round trips, a fuzzer feeding random and mutated bytes to the validator (no read outside the buffer, no crash), compatibility of type codes |
| Host | Transport over libsys-host: cold and hot paths, the switch between them, ordering per thread, flow control at capacity, timeouts, `B_NO_REPLY`, deposits, idle close, every dead-peer case of §4.8 |
| Host | The ring and benaphore under the interleaving checker carried over from Athanor's S1 (re-run in C++, [HLD-02](02-kernel.md) §8) |
| Host | R-04.10: two loopers that post 10⁵ messages to each other while neither handles any; every message arrives, in order, and neither poster waits. The same with a runner and with `B_PULSE`, whose queues stay bounded |
| Host | R-04.11: each row of §4.14's table for cycles of one, two and three loopers; opposite lock orders that never collide are still reported; a correct program is never reported. The wait table itself runs under the interleaving checker, with a control that records the wait after sleeping |
| QEMU | Cross-team messaging between real domains; a looper with 500 connections; `hey` against a test application |
| Board | Spike M-1 (§4.12); weak-ordering stress of rings and benaphores on the X60's real memory model |

## 8. Decisions

| # | Decision | Alternatives | Why |
|---|---|---|---|
| HLD-04-D1 | **A new flat format, versioned, aligned, little-endian, with capability fields** | BeOS R5's or Haiku's format | Must be validated from a hostile peer and read on RV64 without misaligned loads; must carry capabilities |
| HLD-04-D2 | **A badge binds its looper and handler**, and says whether commands are accepted by it | Tokens in the message, as BeOS | A messenger must not be retargeted within a team (R-04.3) |
| HLD-04-D3 | **Cold calls first, rings when hot** | Always a ring; always a call | Most pairs exchange a few messages; streams need no system calls |
| HLD-04-D4 | **Synchronous replies on the connection's completion ring if there is a connection, else as the reply of one bounded call** (changed 2026-12-23) | Always a connection (version 2) | 20 KiB and seven kernel objects for one question |
| HLD-04-D5 | **A per-team timer thread for `BMessageRunner`** | The registrar, as BeOS | No round trip per tick; no state to rebuild after a registrar restart |
| HLD-04-D6 | **Benaphores on `addr_wait` are the native lock**; semaphores and ports are libroot objects | Kernel semaphores and ports | KD-7; the uncontended path makes no system call |
| HLD-04-D7 | **One connection per (sending team, looper)**, lazily made, idle-closed; measured by M-1 | One ring per team pair with a dispatcher hop | Lowest latency to a window; memory bounded by laziness |
| HLD-04-D8 | **One dispatcher thread per team receives all calls on the team endpoint** | An endpoint per looper received by the looper | A cold send never waits for a busy looper's handler; one endpoint per team keeps badges and setup in one place |
| HLD-04-D9 | **A post within a team never blocks and never fails for a full queue**; capacity bounds only other teams' messages | Block when full (version 1): mutual posts deadlock. Fail when full (Haiku, `PostMessage()` with timeout 0): messages are lost | BeOS's most repeated complaint. The team's own memory is the honest bound on its own posts |
| HLD-04-D10 | **Wait cycles are found at the moment of sleeping**, in every build; lock order is checked in debug builds | Documentation only (BeOS); a watchdog that guesses from time | Exact, free when uncontended, and names the culprits |
| HLD-04-D11 | **One documented pattern for shared documents**: a windowless looper owns the data, windows hold snapshots | Leave it to each program (BeOS); a document framework class | The complaint was that no obvious correct way existed; a pattern shows it without a framework |
| HLD-04-D12 | **Every window has its own looper thread; windows cannot share one** (the owner, 2026-12-21). Reopened only when a real port needs it | Sharing by the program's choice, to ease ports from one-thread toolkits | G-1; one slow window would stall its siblings |

## 9. LLDs needed

| LLD | Must settle |
|---|---|
| Flat `BMessage` v1 | Byte-exact layout, the validator, the field index, archive compatibility rules, how `BArchivable` instantiation finds add-ons |
| libbe transport | Team endpoint protocol tags and payloads, connection ring layout (slot and arena), deposit table, reply ids, idle close, the hot/cold heuristics' constants |
| Looper internals | Queue structure, wait set use, signal-bit allocation for fan-in, draining policy, lock ordering with `BWindow`, the wait table and its cycle walk, the lock-order record, pulse and runner skipping |
| libroot sync objects | Benaphore, `BLocker`, semaphores (local and shared), ports, their interaction with POSIX threads |
| Scripting | `BPropertyInfo` layout, the standard suites' property lists, `hey`'s grammar |

## 10. Open questions

| # | Question |
|---|---|
| Q-04.1 | Is the dispatcher thread a latency problem for cold sends when the team's cores are busy? It runs at the team's highest window priority; measure with M-1 |
| Q-04.2 | Should the kit coalesce deposits (send capabilities ahead in batches) for drag-and-drop of many files? |
| Q-04.3 | Can the app_server's event delivery (mouse moves at 1 kHz) use the same connections, or does it need its own ring ([HLD-07](07-graphics.md))? |
| Q-04.4 | `B_POINTER_TYPE` within a team: keep, or remove and break the few programs that use it? |
| Q-04.5 | Shared `Signal` bits beyond 64 connections cost a scan; is a per-looper "ready list" in shared memory (written by senders) worth it for the registrar? |
| Q-04.6 | Two teams' loopers that wait on each other's full queues (§4.7): should an asynchronous send from a looper's thread to another team wait at most a fixed time, whatever the caller asked, or spill to an outbox charged to the sender's budget? Lean: the outbox, if a real program meets this |
| Q-04.7 | **Answered (HLD-04-D12, the owner, 2026-12-21):** windows of one team may not share a looper thread, until a port needs it |

## 11. References

- Be Inc., *The Be Book*: Application Kit (`BMessage`, `BLooper`, `BHandler`,
  `BMessenger`, `BApplication`, `BRoster`, `BMessageRunner`, scripting), Kernel Kit
  (ports, semaphores).
- Athanor draft 4: 02 (rings, `R.1`–`R.9`, doorbells), 03 (calls, badges, signals,
  address wait, wait sets, D18), 07 §9.
- J. Liedtke, "Improving IPC by kernel design", SOSP 1993.
- H. Franke, R. Russell, M. Kirkwood, "Fuss, futexes and furwocks: fast user-level
  locking in Linux", Ottawa Linux Symposium 2002.
- U. Drepper, "Futexes are tricky", 2004 (the three-state mutex).
- NVM Express base specification and the OASIS virtio specification (submission and
  completion queues).
- Haiku's `BMessage` and app kit reimplementation (MIT), for the behaviours BeOS left
  undocumented.
- Haiku, `src/kits/app/Looper.cpp` (`_PostMessage()` sends with a timeout of 0) and
  `headers/os/app/Looper.h` (a default capacity of 200).
- E. Loli, "Interview with the AtheOS creator, Kurt Skauen" (August 2001) and "Making the
  Case for BeOS's Pervasive Multithreading" (October 2001), OSNews, with their comments:
  lost messages, pool exhaustion, large applications. Developers' accounts, not measured,
  and disputed by other developers in the same threads.
- OpenBeOS Newsletter 18 (May 2002): Larsson on deadlocks in the Opera port.
- FreeBSD, *witness(4)* (lock-order checking).
