<!-- SPDX-License-Identifier: BSD-2-Clause -->
# HLD-03 — Processes, Security and System Services

> **Status:** Accepted (2026-12-21); paths follow HLD-10-D7, launch and
> loading follow LLD-03.1 and LLD-03.3, faults LLD-10.2, since 2026-12-22; §4.2, §4.4 to §4.11, D3 and
> §7 to §10 follow LLD-03.2 and LLD-03.4 to 03.7, and §4.2 LLD-05.1 and 05.4, since 2026-12-23.
> **Implements:** G-1, G-3, G-4, KD-1, KD-7, KD-8,
> KD-12, KD-13, KD-16. **Depends on:** [00-charter](../00-charter.md),
> [01-architecture](../01-architecture.md) §3, §4, §8, [HLD-02](02-kernel.md).
> **Used by:** HLD-04 to HLD-11.

## 1. Scope

**In:** the first program (`init`) and boot order; teams as domains and the meaning of
`team_id` and `thread_id`; the launch path from `BRoster::Launch()` to a running
program; the loader service that makes code memory; the authority model (namespaces,
manifests, policy, consent, the powerbox, scripting rights, the kernel authorities);
the mapping of BeOS priorities to scheduling contexts; the registrar (roster, MIME
database, clipboard, launch policy, shutdown); service discovery; server restart;
per-team resource limits; `system_info` and `get_team_info`; crash handling through
`debug_server`; logging; the desktop threat model.

**Out:** the message transport and `BRoster`'s client side ([HLD-04](04-messaging.md));
path resolution and directory capabilities ([HLD-06](06-storage.md)); drivers' leases
([HLD-05](05-drivers.md)); the ELF loader's relocation and symbol logic and POSIX
`posix_spawn` ([HLD-10](10-posix-and-toolchain.md)); the kernel calls themselves
([HLD-02](02-kernel.md)).

## 2. Requirements

| # | Requirement | Traces to |
|---|---|---|
| R-03.1 | A program holds only the capabilities its launcher installed and those it is later sent | KD-8, Athanor `A.1` |
| R-03.2 | No id visible to a program (`team_id`, `thread_id`, `area_id`, `port_id`, `sem_id`) confers authority by itself | KD-8, Charter §5.3 rule 1 |
| R-03.3 | The BeOS launch semantics are kept: signatures, single, exclusive and multiple launch, background apps, `B_ARGV_RECEIVED`, `B_REFS_RECEIVED` | G-1 |
| R-03.4 | A crash of any server other than `init` does not take down applications; the server is restarted and its clients learn of it | Principle 3, 01 §8 |
| R-03.5 | A crash of an application never stops the system and always produces a report the user can see | G-1, G-4 |
| R-03.6 | Real-time scheduling, executable-code creation and hardware access are granted only by policy, never ambiently | KD-8, Athanor 01 §2 |
| R-03.7 | The file panels let the user grant a confined program access to a file it was not given | KD-8 |
| R-03.8 | Boot to Tracker within the budget of 01 §9 (< 5 s after firmware) | G-4 |
| R-03.9 | Every component in this HLD runs in host tests against libsys's host implementation | G-7, KD-16 |
| R-03.10 | Each team's memory and kernel objects are bounded by a budget that the launcher sets | Principle 6, Athanor 01 §4 |

## 3. BeOS, and what changes

| BeOS (BeBook, Kernel Kit and Application Kit) | KaOS | Rule (Charter §5.3) |
|---|---|---|
| `team_id`, `thread_id` are global 32-bit integers; any team may `kill_team()` or `suspend_thread()` any other | Ids are the kernel object's **koid**, 64-bit, informative only; an operation needs a handle with the right in the caller's table | 1 |
| `load_image()` creates a team from a path; the kernel loads the ELF | The **loader service** makes code memory; the caller's runtime_loader builds the team (§4.3) | 1, 4 |
| The registrar keeps the roster, the MIME database and the clipboard | Kept, plus launch policy and capability grants | — |
| No protection: any program can read any file, script any application, read the keyboard | Namespaces, manifests and a powerbox (§4.4) | 1 |
| `app_server`, `registrar`, `input_server` found by well-known port names (`find_port()`) | A bootstrap capability set installed at launch (§4.6) | 1 |
| A crash shows the "team has crashed" alert from the debug server; the kernel debugger handles kernel faults | `debug_server` on Athanor's fault endpoint and `debug` call (§4.9) | — |
| `syslog_daemon` writes `/boot/var/log/syslog` | Kept, fed by the kernel's log ring and by `syslog()` (§4.11) | — |
| Priorities 1–120, real-time from 100, round-robin within a level, no budgets | Scheduling contexts with priority, budget and deadline (§4.7) | 2 |
| No resource limits | Per-team budgets of frames and objects (§4.8) | 1 |

Research behind the authority model: capability systems for desktops (KeyKOS and EROS,
Shapiro et al. 1999), Capsicum (Watson et al., USENIX Security 2010), the powerbox
pattern of Polaris and CapDesk (Stiegler and Miller), and Fuchsia's component framework,
which installs a namespace of directory capabilities per component. The supervision
design follows Erlang/OTP's supervisor trees and launchd's on-demand services, as the
designer's reading of those systems.

## 4. Design

### 4.1 Domains as teams

A team is a `Domain` (01 §4.1). Every team in the system descends from `init`.

| Name | Meaning in KaOS |
|---|---|
| `team_id` | The domain's **koid** (Athanor 01 §1), widened to `int64`. Never reused. Printing, comparing and looking up information only |
| `thread_id` | The thread's koid, `int64` |
| `B_CURRENT_TEAM` | 0, as in BeOS; resolved to the caller's own `Domain` handle |
| An operation on a team (`kill_team`, `get_team_info` beyond the public fields, `debug`) | libroot maps the koid to a `Domain` handle **in the caller's own table** (a koid → handle cache filled by every handle the team receives). No handle with the needed right: `B_PERMISSION_DENIED` |

`int64` ids break source compatibility with code that stores them in `int32`. That is
accepted (NG-2): the compiler flags each narrowing.

**Why the domain tree is flat under `init`** (HLD-03-D2). Athanor kills a domain with
its parent (01 §2). If the registrar created applications, its crash would kill every
application. So `init` creates every long-lived domain through its **domain factory**
call, and hands the requester (the registrar, a shell, the debugger) a `Domain` handle
with the rights it needs. Short-lived helpers that should die with their creator (a
compiler's subprocesses under a build tool) may be created by the creator directly: the
factory is for services and applications, not mandatory.

### 4.2 `init`

`init` is the first program (Athanor 08 §1). It starts with its own `Domain`, the boot
file system as a `Memory`, the system log's ring, and the `HARDWARE`, `LOG` and
`MINT_EXEC` authorities. It is statically linked, small, and holds no user-facing code,
so it is the one component whose crash is fatal (the kernel then panics and the panic
record reports it, Athanor 10 §11).

Its jobs:

1. **Load the boot services** from the boot file system, using the same loader code as
   the loader service (§4.3) linked in statically.
2. **Supervise.** Each service has an entry in `init`'s service table (in the boot image, then
   extended by the registrar from `/system/settings/services`; the registrar also launches what is
   on the volume, and `init` supervises it, [LLD-03.2](../lld/03.2-init-and-services.md) §4.5): its image, its parent capability set,
   its restart policy and its dependencies.
3. **Be the domain factory** (§4.1) and the **budget root** (§4.8).
4. **Stand in** for `syslog_daemon` and `debug_server` while they are down (LLD-03.2 §4.4).
5. **End the system** when the registrar asks (§4.5.4).

**Boot order.** Each step waits for the readiness of what it needs, which is a call to `init`, with a
deadline; a missed deadline is logged and the service is restarted under its policy.

| Step | Service | Given | Ready when |
|---|---|---|---|
| 1 | `syslog_daemon` | The log ring (read-only). The console driver writes the ring to the serial port (LLD-05.4 §4.5) | It has drained the ring |
| 2 | `loader` (§4.3) | `MINT_EXEC`, a read-only directory capability on the boot file system | It can serve loads |
| 3 | `device_manager` | `HARDWARE` and the root lease, the devicetree as `Memory` | Every disk that can come is published, or 8 s are over; the `vfs` finds the boot volume (LLD-05.1 §4.4) |
| 4 | `vfs` and the boot volume's fs server | The block device's capability | The boot volume is mounted: `/system`, `/apps`, `/home`, `/var` ([HLD-06](06-storage.md)) |
| 5 | `debug_server` | `INSPECT` and `DEBUG` on every domain it is told of | It takes faults (§4.9) |
| 6 | `registrar` | The domain factory, the boot volume's capabilities, the policy store | The roster and MIME database are loaded |
| 7 | `app_server`, `input_server` | Their devices from `device_manager` | First frame shown |
| 8 | `net_server`, `media_server`, `media_addon_server` | Their devices | Parallel with 7; nothing waits on them |
| 9 | The user session: `Tracker`, `Deskbar`, `/home/config/settings/boot/launch` entries | Launched by the registrar | — |

Steps 7 and 8 run in parallel. Step 9 starts as soon as step 7 is ready. To meet the
boot budget (R-03.8), nothing in steps 1 to 7 may wait on the network or on a USB device
other than the boot volume.

**Restart policy** (HLD-03-D3). Each service is `critical`, `restart` or `once`:

| Policy | On exit or crash | Examples |
|---|---|---|
| `critical` | Restart; at the third failure in 60 s stop everything and start again in the safe-mode profile, without a reboot (no user add-ons, software composition; LLD-03.2 §4.6) | `loader`, `device_manager`, `vfs`, `registrar` |
| `restart` | Restart with back-off (0, 1, 2, 4 … 60 s) | `app_server`, `input_server`, `net_server`, `media_server`, `syslog_daemon`, `debug_server` |
| `once` | Logged, not restarted | Boot scripts |

A restarted server gets a fresh domain and fresh capabilities. Its clients learn of the
death from `BADGE_GONE` and `PEER_GONE` ([HLD-04](04-messaging.md) §4.8) and reconnect
through service discovery (§4.6). Each server's HLD says what state its clients must
re-establish (windows, sockets, media nodes).

### 4.3 Making code: the loader service

Athanor makes executable memory only with `mem_create`'s `Exec` flag, which needs
`MINT_EXEC` (D9). If every team held `MINT_EXEC` to load its own libraries, every team
could write and run arbitrary code, and `W^X` would protect nothing. So (HLD-03-D1):

- One **loader** service holds `MINT_EXEC`. Given a file capability for an ELF image, it
  checks the image (ELF64, RV64, the KaOS ABI note, the floor ISA of KD-2 or a declared
  extension the machine has), makes one `Exec` `Memory` for its text, writes it,
  attenuates the handle to `MAP_READ | MAP_EXEC`, and returns it.
- **Only a file held with the `EXECUTE` right** ([HLD-06](06-storage.md) §4.5) is loaded. A
  confined application gets that right nowhere it can write (§4.4.2), so it cannot run code
  it wrote itself ([LLD-03.3](../lld/03.3-loader-service.md) §4.1).
- It **caches** text by (volume, inode, data version) and by content: every team that loads `libbe.so`
  maps the same frames. On a 2 GiB board this is the difference between one copy of the
  kits and forty.
- **Data segments**: the loader returns their contents read-only, from the same reading of the
  file as the text. The team's runtime_loader copies them into its
  own writable memory and relocates them there. Text is position independent and never
  relocated (the RV64 psABI forbids text relocations in PIE).
- A program whose manifest declares `jit` (a JavaScript engine, an emulator) is given
  `MINT_EXEC` itself by policy (§4.4.3), and makes JIT memory as Athanor D9 describes.

`init` links the same loading code statically, so the loader is not needed to load the
loader.

### 4.4 Authority

#### 4.4.1 What a team holds at start

The launcher installs a **startup capability table** with `cap_copy` into the new
domain (Athanor 01 §1) and describes it in the **startup block**, a read-only `Memory`
whose address is passed in `a0` to the first thread ([LLD-03.1](../lld/03.1-startup-block.md)):

| Slot | Capability | Present |
|---|---|---|
| 0 | The team's own `Domain`, with `MANAGE`, `INSPECT` and `KILL` (to end itself at once); never `GRANT` | Always |
| 1 | A `BMessenger` capability to the registrar (a badge naming this team) | Always |
| 2 | The loader (a badge) | Always |
| 3 | `syslog_daemon` (a badge) | Always |
| 4 | The team's namespace (§4.4.2), as a `vfs` session badge | Always |
| 5 | A service-lookup badge on the registrar (§4.6) | Always |
| 6–11 | Its first `Thread` and `Sched_Context`; its executable (text, image, file); the boot image for boot services | LLD-03.1 §3.3 |
| 12 | `debug_server` (the badge its faults are bound to) | Always |
| 13–15 | Reserved | — |
| 16 … | Capabilities the manifest asked for and policy granted; capabilities the parent passed explicitly (`posix_spawn` file actions, a pipe, a terminal) | As granted |

The startup block also carries `argv`, `envp`, the team's signature and launch flags,
and a table naming each slot (`"registrar"`, `"namespace"`, `"fd:0"`, …). libroot reads it
before `main()`; the kits find their servers there ([HLD-04](04-messaging.md) §4.10).
Its format is an LLD (§9).

#### 4.4.2 Namespaces

A program sees paths, as BeOS programs did, but a path resolves inside the program's
**namespace**: a table of mount points, each a directory capability ([HLD-06](06-storage.md)
owns resolution). The registrar builds a namespace per launch:

| Mount | Default for a confined application | Default for a trusted tool (§4.4.3) |
|---|---|---|
| `/system` | Read-only | Read-only |
| `/apps/<its own directory>` | Read-only | — (covered by `/apps`) |
| `/apps` | Absent: other installed applications are not visible | Read-write |
| `/var/log` | Absent | Read-only |
| `/home/config/settings/<signature>` | Read-write, created on demand | — (covered by `/home`) |
| `/home/config/cache/<signature>` | Read-write | — |
| `/home/config/lib`, `/home/config/add-ons` | Read-only | — (covered by `/home`) |
| `/home` | Absent | Read-write |
| Files the user opened with it | Each file alone, by powerbox or by `B_REFS_RECEIVED`; under `/opened` for a program that takes paths | — |
| `/dev` | Absent; devices through their servers | The terminal's devices only |
| `/tmp` | A private directory per team | The user's shared `/tmp` |

**`EXECUTE`** goes with the read-only mounts, and for a trusted tool with `/apps`, `/home` and `/tmp` as well.
A confined application's settings, cache and `/tmp`, and files the user opened with it, are without it.

The layout is [HLD-10](10-posix-and-toolchain.md) §4.9's (HLD-10-D7), without BeOS's `/boot`
prefix. Code that asks `find_directory()` for its settings directory works unchanged; code with a
BeOS path written into it must be changed.

#### 4.4.3 Manifests and policy

An application's **manifest** is a flattened `BMessage` in its resources
(`.kaos.rsrc`, KD-13) under the type `application/x-vnd.kaos-manifest`. It names what
the program wants:

| Entry | Grants |
|---|---|
| `files:home` | Every directory in `/home` but `config`, read-write. `/home/config` holds the policy itself and code that other programs load |
| `files:documents` | `/home/Documents` (and the like) read-write |
| `files:apps` | `/apps` read-only |
| `net:client`, `net:listen:<port>` | A `net_server` session allowing outgoing, or also listening, sockets |
| `media:playback`, `media:capture` | A `media_server` session; capture includes microphones and cameras |
| `input:monitor` | An input filter or global key monitor in `input_server` |
| `screen:capture` | `BScreen::GetBitmap()` and screen recording |
| `realtime` | `Fixed` contexts in the real-time band and `Deadline` contexts, within a budget (§4.7). The registrar makes them and hands them over; the program does **not** get the kernel's `REALTIME` authority, with which it could make its own without a budget ([LLD-03.6](../lld/03.6-priorities.md) §4.4) |
| `jit` | `MINT_EXEC` |
| `script:<signature>` or `script:any` | Messengers to other applications' loopers for scripting (§4.4.5); `any` also broadcasting |
| `system:<what>` | Rights of the system's own programs, such as shutdown. Only for programs in `/system` |
| `launch:<signature>` | Launching other applications by signature with arguments |
| `trusted-tool` | The whole of `/home`, the shared `/tmp`, and launching anything (a shell, a terminal, a compiler, `make`) |

**Policy** lives in the registrar's policy store (`/home/config/settings/kaos_policy`),
keyed by signature, place and path, since any file can carry any signature. Outside `/system` and `/apps`, where
other programs can write, the **BLAKE3-256** hash of the executable (the digest `bootfs` already carries,
LLD-01.7) must match too ([LLD-03.5](../lld/03.5-policy-and-manifest.md) §4.2). Each entry is `allow`, `deny` or
`ask`. Defaults: entries a system package declares are `allow`; everything else in a
user-installed program is `ask` the first time. `jit`, `media:capture`,
`input:monitor`, `screen:capture` and `realtime` always ask the first time, whatever the package says; so does
`trusted-tool`, except for programs in `/system`.

**Consent** dialogs are drawn by a team of the registrar's, `registrar_ui`, through `app_server` with a **trusted
indicator**: a window decoration only `app_server` can draw for the session that team
holds, which a program cannot imitate (HLD-07 owns the decoration). The answer is stored
in policy.

`Terminal` is a trusted tool, and so is every program a shell started inside it: the
command line is the POSIX world (Charter §5.2), and a confined `cc` would be useless.
This is a deliberate hole, visible to the user: Deskbar marks trusted-tool teams.

**Kernel authorities** (Athanor 01 §2), who has them:

| Authority | Held by |
|---|---|
| `HARDWARE` | `init`, `device_manager`. Drivers receive leases, not the authority |
| `LOG` | `init`, `syslog_daemon` |
| `MINT_EXEC` | `init`, `loader`, programs whose manifest says `jit` and whose policy allows it |
| `PAGER` | fs servers, the `vfs`, `media_server` (for file-backed buffers) |
| `RESERVE` | `media_server` only (core reservation for low-latency audio, if HLD-08 needs it) |

#### 4.4.4 The powerbox

`BFilePanel` keeps its BeBook API. It no longer runs in the application: the kit sends
a request to the registrar's **file panel service**, which shows the panel in
`registrar_ui` with the user's full view of the disk. When the user picks a file or folder, the
registrar mints a capability for exactly that entry and sends it to the application in
the `B_REFS_RECEIVED` or `B_SAVE_REQUESTED` message, as BeOS did (with an `entry_ref`
that now carries a capability, [HLD-04](04-messaging.md) §4.2, [HLD-06](06-storage.md)).
Dropping a file from Tracker onto an application does the same: Tracker is trusted, and
the drag message's refs carry capabilities the drop grants.

Recently opened files: the registrar keeps the recent-documents list and grants
reopening a file the user opened with that application before.

#### 4.4.5 Scripting

`hey` and every scripting client need a `BMessenger` for the target. A messenger to an
application's `BApplication` looper is obtained only from the registrar
(`BRoster`'s lookup by signature or team), which checks the requester's manifest
(`script:`) and policy. Tracker, Deskbar and trusted tools get them by default; so does a
program for the applications it launched. A messenger a program received in a message
(a reply target, a drag source) can be answered without asking, but not scripted: every message carries a
return address, and its sender did not choose to be read by whoever gets it
([LLD-04.3](../lld/04.3-loopers.md) §4.2; changed 2026-12-23).

### 4.5 The registrar

The registrar is one team with one looper per service: roster, MIME, clipboard, launch,
file panel, policy, shutdown. It is `critical` (§4.2) and keeps its state in files, so a
restart reloads it; running applications re-register (§4.5.1). Dialogs run in a team of their own,
`registrar_ui`, whose crash does not matter. The protocols are
[LLD-03.4](../lld/03.4-registrar-protocols.md)'s; service lookup is one by words, since libroot and
`runtime_loader` need it.

#### 4.5.1 The roster

The roster is the list of running applications: team, signature, flags, the
`BApplication` messenger, the executable's ref, the launch time. `BRoster` queries it
([HLD-04](04-messaging.md) §4.10). Watchers (`StartWatching`) get `B_SOME_APP_LAUNCHED`,
`B_SOME_APP_QUIT` and `B_SOME_APP_ACTIVATED`. The registrar learns of a team's end from
a `Wait_Set` watching its `Domain` (Athanor 03 §5, bit 0), so a crashed application
leaves the roster even if it never said goodbye.

#### 4.5.2 Launching

```
BRoster::Launch(signature or ref, message or argv)
  1. kit -> registrar (launch looper):   LAUNCH { app, args, refs }
  2. registrar: resolve signature to an executable through the MIME database
  3. registrar -> loader: LOAD the executable: its text, data, digest and resources, from one
         reading; read the manifest in the resources
  4. registrar: single or exclusive launch? an instance already running?
         yes -> send B_ARGV_RECEIVED / B_REFS_RECEIVED to it, reply with its team
  5. registrar: policy check on that digest; ask the user if an entry says ask
  6. registrar -> init (domain factory):  CREATE_DOMAIN { budget, authorities }
         init -> registrar:              Domain handle (MANAGE, KILL, INSPECT, DEBUG)
  7. registrar -> loader, vfs, syslog_daemon, debug_server: sessions for the new team
  8. registrar: install the startup capability table (cap_copy into the domain);
                write and map the startup block; map runtime_loader's text;
                create the first thread at runtime_loader's entry; fault_bind to debug_server
  9. registrar: thread_start; record the team as "launching"
 10. runtime_loader (in the new team): load the libraries, map all, copy and
     relocate data, run initialisers, call main()
 11. BApplication constructor -> registrar: REGISTER { signature, messenger }
     (HLD-04 §4.10); registrar marks the team "running" and delivers queued arguments
```

The launch flags keep their BeOS meanings:

| Flag | Meaning |
|---|---|
| `B_SINGLE_LAUNCH` | One instance per executable file |
| `B_EXCLUSIVE_LAUNCH` | One instance per signature |
| `B_MULTIPLE_LAUNCH` | No limit |
| `B_BACKGROUND_APP` | No Deskbar entry |
| `B_ARGV_ONLY` | Receives only `B_ARGV_RECEIVED`, never refs |

A team that does not register within 10 s is still a team (a command-line program never
registers); it simply never receives queued messages. `posix_spawn` and `load_image()`
follow steps 6 to 10 only, with the caller as the requester and the caller's own
namespace and capabilities passed down ([HLD-10](10-posix-and-toolchain.md)): a trusted
tool's children are trusted tools.

#### 4.5.3 MIME database and clipboard

**MIME database.** Two layers, as in BeOS, and a third below them for what confined programs say of
themselves (a program cannot make itself the reader of a type that the system or the user has settled,
LLD-03.4 §4.8): system types in `/system/data/mime_db`
(read-only, installed with the system) and the user's in
`/home/config/settings/mime_db`, which overrides. Each type is a KFS file whose
attributes hold its fields (short and long description, icons, preferred application,
supported types, sniffer rule, extensions, attribute info), as BeOS stored them. Only
the registrar writes the database; `BMimeType` setters are messages to it, and readers
may read the files directly through a read-only capability every team gets in
`/system` and its own read-only view of the user layer. Sniffing (`BMimeType::GuessMimeType`)
runs in the client over the sniffer rules, so it never needs the registrar to read a
file the client holds. Changes are broadcast to MIME watchers.

**Clipboard.** As in BeOS: named clipboards (`"system"` and others), each a `BMessage`
the registrar holds, with a count that changes on every write, and watchers. Writes are
open to all. **Reads are restricted** (HLD-03-D6): the system clipboard is readable by
the application that has focus (the `app_server` tells the registrar at each change), by trusted tools, and
by programs whose manifest says `clipboard:read`; others get an empty clipboard. Named
clipboards other than `"system"` are scoped to the team that created them unless shared
by capability.

#### 4.5.4 Shutdown and reboot

`BRoster` asks the registrar (`_ShutDown(reboot, confirm)`), which runs BeOS's sequence
with one addition at the end:

1. Ask the user, if asked to confirm.
2. Send `B_QUIT_REQUESTED` to user applications, in reverse launch order, each with a
   10 s deadline. A refusal or a timeout shows the BeOS "Kill / Cancel" alert.
3. The same to background and system applications (Tracker, Deskbar last).
4. Tell `init` to stop services in reverse boot order: `net_server`, `media_server`,
   `input_server`, `app_server`, `registrar` itself saves its state.
5. `init` tells `vfs` to stop: it unmounts everything (each fs server commits and flushes,
   [HLD-06](06-storage.md)) and exits; then `device_manager`, which quiesces devices and ends supplies
   (Athanor 05 §4, §8) and exits.
6. `init` calls its own reset or power-off `Trap`. Where the kernel has none (the RV2), the
   `device_manager` does it as its last act (LLD-03.2 §4.8).

**Force quit** uses step 2's alert for one application. When the user closes a window that is
not responding ([HLD-07](07-graphics.md) §4.6, HLD-07-D23), the app_server sends the
registrar a request naming the team. The registrar accepts it from the app_server only,
shows the alert (**Force quit** or **Cancel**, saying that all the program's windows will
close), and on Force quit ends the team with the `Domain` handle it has held since launch
(§4.5.2). If the window responds first, the app_server withdraws the request and the alert
closes. The app_server never holds `KILL`, and nothing but the user's answer ends the team.

### 4.6 Service discovery

A program never names a server by a guessable id (R-03.2). It finds:

- **The registrar, the loader, syslog and its namespace** in its startup table (§4.4.1).
- **Every other server** by asking the registrar's service-lookup looper:
  `LOOKUP { "application/x-vnd.Be-APPS" }` (the app_server's BeOS signature, kept)
  returns a messenger or a session badge if the team's manifest and policy allow it.
  `app_server` is allowed to every team that links the Interface Kit; `net_server` and
  `media_server` follow §4.4.3.
- **A restarted server**: the lookup is repeated. The registrar's table is updated by
  `init`'s supervisor as each service becomes ready, and a lookup for a server that is
  restarting waits (with the caller's timeout) until it is ready.

Servers publish themselves by registering with the registrar like applications, with a
flag saying they are services. `init` gives each server, at start, an endpoint pre-made
for it, so a client's badge minted before a restart is invalid after it (it names the
old endpoint) and the client always re-looks-up. **Three endpoints outlive their servers:** those of the
registrar, `debug_server` and `syslog_daemon`, which a team could not find again (LLD-03.2 §4.4).

### 4.7 Priorities and scheduling contexts

BeOS's constants (checked against the BeBook and Haiku's `OS.h`, [LLD-03.6](../lld/03.6-priorities.md) §1):

| Constant | Value |
|---|---|
| `B_IDLE_PRIORITY` | 0 |
| `B_LOWEST_ACTIVE_PRIORITY` | 1 |
| `B_LOW_PRIORITY` | 5 |
| `B_NORMAL_PRIORITY` | 10 |
| `B_DISPLAY_PRIORITY` | 15 |
| `B_URGENT_DISPLAY_PRIORITY` | 20 |
| `B_REAL_TIME_DISPLAY_PRIORITY` | 100 (`B_FIRST_REAL_TIME_PRIORITY`) |
| `B_URGENT_PRIORITY` | 110 |
| `B_REAL_TIME_PRIORITY` | 120 (the maximum) |

So `B_URGENT_PRIORITY` (110) **is in the real-time range**, and architecture §4.2's
table, which puts it in 21–99 and calls 1–4 "`B_LOW_PRIORITY` and below" (it is 5), needs
correcting (reported to the owner).

BeOS ran real-time threads (≥ 100) strictly by priority and the rest by priority with
round-robin and some favouring of higher levels. KaOS maps the 0–120 range onto
Athanor's 256 levels and context kinds:

| BeOS priority | KaOS context | Athanor priority | Notes |
|---|---|---|---|
| 0 | Idle: `Timeshare`, efficiency hint, runs only when nothing else does | 0 | |
| 1–19 | `Timeshare` | `1 + 4·(p − 1)`, so 1–73 | `B_NORMAL_PRIORITY` → 37, `B_DISPLAY_PRIORITY` → 57 |
| 20–99 | `Fixed`, below the real-time band | `80 + (p − 20)`, so 80–159 | `B_URGENT_DISPLAY_PRIORITY` → 80; the window threads' default |
| 100–120 | `Fixed` in the **real-time band**, or `Deadline` (below) | `192 + 3·(p − 100)`, so 192–252 | Needs `realtime` (§4.4.3) |

- Athanor caps priority lending just below the real-time band (03 §1.1). The band starts
  at 192, so servers lent priority by real-time callers run at most at 191.
- A team without `realtime` that asks for ≥ 100 gets 99 (`Fixed`, 159) and
  `B_PERMISSION_DENIED` from `set_thread_priority()` only if it used the KaOS
  extension that reports it; the BeOS call silently clamps, as Haiku does for unprivileged
  callers.
- **Deadline contexts** are reached through a KaOS extension,
  `set_thread_deadline(period, budget, deadline)`, used by the Media Kit
  ([HLD-08](08-media.md)); BeOS had no equivalent.
- **Budgets.** Every team's threads share one `Timeshare` context per priority level the
  team uses. At 20 to 99 each thread has its own context, with 90 % of a core: a shared budget would
  be at most one core for all of them. Sharing a context shares its **budget**, but not its **share** of a core: the
  P1 scheduler's virtual time is per thread ([LLD-02.5](../lld/02.5-scheduler.md) §4.4), so
  a team that creates more threads at one level still gets more CPU. Group
  fairness in the scheduler closes that, in P2 (Q-03.7).
  Real-time contexts are made by the registrar with a budget from policy (default:
  25 % of one core per team; the `media_server` makes its own). A real-time thread that spins
  is throttled, not able to freeze the machine as on BeOS.
- **Core classes** (K3, KD-19): `B_LOW_PRIORITY` and below get the efficiency hint;
  window threads the balanced hint; real-time the performance hint.

The numbers are LLD-03.6's; this table fixes the shape. Which levels BeOS treated as
"display" (15, 20) matters to responsiveness: window threads default to
`B_DISPLAY_PRIORITY` in BeOS and to 20 (`Fixed`, 80) here, so a window thread is never
starved by a compute-bound `Timeshare` thread (HLD-03-D5).

### 4.8 Resource limits

Each domain has an Athanor budget (01 §4): a reserve and a limit of frames, and an
object budget. The registrar chooses them at launch from the manifest and a default:

| Class | Frame reserve | Frame limit | Objects |
|---|---|---|---|
| Boot services | Set per service in `init`'s table | Set per service | Per service |
| Application, default | 4 MiB | 50 % of RAM | 4096 |
| Trusted tool | 4 MiB | 90 % of RAM | 16384 |
| Background app | 1 MiB | 10 % of RAM | 1024 |

All are carved from `init`'s budget (§4.1). The OS's memory manager (in `init`, HLD-02
owns its interface to the kernel's pressure signal) asks applications to free memory
(`B_LOW_MEMORY` message, a KaOS addition) before it kills the largest non-system team on
critical pressure; the user sees an alert. Athanor's kernel does not choose victims
(04 §7); `init` does.

### 4.9 Crashes and debugging

Every team's fault endpoint (Athanor 01 §6) is a badge on `debug_server`'s endpoint,
bound by the launcher (`fault_bind`), with the badge value naming the team.

1. A thread faults. The kernel calls `debug_server` with the 8-word fault record and
   parks the thread.
2. A team with its own handler (a POSIX `SIGSEGV` handler, a language runtime) has bound its faults to
   itself. What it does not handle it gives back: it binds `debug_server` again and lets the thread
   fault once more ([LLD-10.2](../lld/10.2-signals.md) §4.5). `debug_server` forwards nothing to teams.
3. `debug_server` always writes a **crash report** (registers with `REGS_GET`, the
   stack and code around `pc` with `MEM_READ`, the loaded images from the team's
   runtime_loader table, the roster entry) to
   `/home/config/settings/debug/crash_reports/`, and shows the BeOS alert: "*Team
   has crashed*" with **Debug**, **Show report** and **OK** (kill).
4. **Debug** launches the debugger and hands it `DEBUG` and `INSPECT` handles for the
   stopped team (Athanor 10 §1), to look at. Debugging a team that runs needs the interposer
   (Athanor `debug_interpose`) and comes with it ([LLD-03.7](../lld/03.7-crash-reports-and-log.md) §4.6).
5. **OK** replies "end the domain", with the exit code of the fault's signal.

The teams that writing a file depends on (the loader, `syslog_daemon`, the `device_manager` and its drivers,
the `vfs` and the file system servers) have their faults at `init`, which logs them and ends the team.

Programs ask for a debugger with `debug_thread()` / `debugger()` as in BeOS; it becomes
a fault of kind "breakpoint" with the message in the record.

`debug_server` holds `INSPECT` on every team (given at launch with the fault binding),
which also serves the process list (`ProcessController`, `ps`) and `get_team_info`
beyond the public fields. `DEBUG` on another user's team is granted only to the debugger
the user chose, per crash or per attach (policy: `ask`).

### 4.10 System information

| BeOS call | Source in KaOS |
|---|---|
| `get_system_info()` | The kernel's **support page** (cores online, frames total and free, time, Athanor 07 §3) and the registrar's counts (teams, threads); `used_threads` and `used_teams` are approximate |
| `get_cpu_info()`, load | The support page's per-core load words (`K.60`) |
| `get_team_info()`, `get_next_team_info()` | Applications: public fields (team, `argv[0]`, thread count, signature) from the registrar's roster. All teams: `debug_server`'s list, for trusted tools; `area_count`, image list and memory use only with `INSPECT` on the domain (`domain_info`, the team's runtime_loader table through `debug_server`) |
| `get_thread_info()` | Own team: `thread_info`. Other teams: `debug` `THREADS`, needing `INSPECT` |
| `get_area_info()` | Own team only, from libroot's area table (Athanor has no call listing another domain's mappings yet, 10 §10) |

### 4.11 Logging

- The **kernel log ring** (Athanor 02 §10: 512 records of 64 bytes, overwrite, polled)
  is read by `syslog_daemon`, from its first start on.
- `syslog()`, `openlog()` and `log_write`-style calls in libroot send records by
  `ipc_call` with a short deadline to `syslog_daemon` (libroot has no `BMessage`); a record that does
  not get through is dropped and counted rather than blocking the caller.
- `syslog_daemon` writes `/var/log/syslog` with rotation, and keeps the last
  1000 lines in memory for a log viewer. Records carry the sender's team koid and
  name, which the daemon takes from the badge, not from the record.
- `init` writes to the kernel's log, and `syslog_daemon` what is an error or worse; the kernel's console
  shows it.

### 4.12 Threat model for a desktop

Refines Athanor 00 §7.

| Party | May be malicious? | What holds |
|---|---|---|
| A confined application | Yes | Reaches its namespace, its granted sessions and messengers it was given. Cannot read other teams' memory, the keyboard while unfocused, the screen, the clipboard (unfocused) or other applications' files |
| A trusted tool (`Terminal`, a shell, a compiler) | Not assumed | Has the user's whole home. The user chose it; Deskbar shows it |
| A document | Yes | Opened by a confined program, it reaches only that program's grants |
| Another application scripting this one | Yes | Needs a messenger the registrar granted or this application sent |
| A program faking a consent dialog or a file panel | Yes | The trusted decoration (§4.4.3) cannot be drawn by a client |
| A program injecting input | Yes | Only `input_server` posts input events; `input:monitor` grants filters, not injection; synthetic input for automation is a separate grant |
| A server (`registrar`, `app_server`, `vfs`, fs servers, `net_server`) | No | Trusted with what it manages; each holds only that |
| A driver with no IOMMU (all on the K1) | No: trusted with all memory | Listed (Athanor `K.49`); the Device preferences show the list |
| `init`, `loader` | No | Trusted with everything |
| The user | — | Decides policy; cannot be locked out of their own machine |
| Firmware, physical access | Out of scope | — |

## 5. Interfaces

| This HLD provides | To |
|---|---|
| The startup block and startup capability table (format: LLD) | libroot, runtime_loader ([HLD-10](10-posix-and-toolchain.md)), the kits ([HLD-04](04-messaging.md)) |
| The domain factory call on `init` | registrar, shells, `posix_spawn` |
| The loader service protocol (image → text `Memory`) | runtime_loader, `dlopen`, `load_add_on` |
| Registrar protocols: roster, launch, lookup, MIME, clipboard, file panel, policy, shutdown | `BRoster`, `BMimeType`, `BClipboard`, `BFilePanel`, every server |
| `debug_server`'s list of teams and its handing over of a crashed one | Debuggers, `ps` |
| `syslog_daemon`'s record protocol | libroot |

| This HLD uses | From |
|---|---|
| `domain_create`, `cap_copy`, `fault_bind`, `mem_create` (`Exec`), `sched_*`, `debug`, `domain_info`, the support page | [HLD-02](02-kernel.md) |
| Message connections, `BMessage` | [HLD-04](04-messaging.md) |
| Directory and file capabilities, mount namespaces | [HLD-06](06-storage.md) |
| The trusted window decoration | [HLD-07](07-graphics.md) |
| Reset and power-off `Trap`, supplies | [HLD-05](05-drivers.md) |

## 6. Targets

Nothing here is board-specific except the boot budget: the Orange Pi RV2 boots from SD
or eMMC, which bounds step 4. The K3's A100 harts are off (KD-19); when core classes are
built, efficiency hints (§4.7) are how background work reaches them.

## 7. Testing

| Where | What |
|---|---|
| Host | `init`'s supervisor (restart policy, back-off, ordering, deadlines) against libsys-host with fake services; the launch path end to end with libsys-host's domains; the priority mapping table; policy decisions; manifest parsing; the MIME database over a host directory; the shutdown sequence with fake applications that refuse or hang |
| Host | Authority properties: a launched team's capability table holds exactly the manifest's grants (a check on every test launch); no startup slot carries `MINT_EXEC` unless `jit` |
| QEMU | Boot order and the boot-time budget (logged per step); killing each `restart` service and checking its clients reconnect; killing a `critical` service three times reaches safe mode; a crashing test program produces a report |
| Board | Boot-to-Tracker time on the RV2; a real-time audio thread throttled by its budget under a spin |

## 8. Decisions

| # | Decision | Alternatives | Why |
|---|---|---|---|
| HLD-03-D1 | **One loader service holds `MINT_EXEC`** and makes all code memory; teams relocate their own data | Every team holds `MINT_EXEC` (no `W^X` guarantee); the kernel loads ELF (Athanor's non-goal) | Keeps `MINT_EXEC` rare; shares text across teams |
| HLD-03-D2 | **`init` is the parent of every long-lived domain** (domain factory) | The registrar creates applications | A domain dies with its parent; the registrar is larger and more likely to crash |
| HLD-03-D3 | **Three restart policies**, `critical` leads to safe mode after 3 failures in 60 s, without a reboot | Always restart; never restart | Safe mode recovers from a broken add-on or driver without a recovery medium |
| HLD-03-D4 | **Ids are koids widened to `int64`**, informative only | Keep `int32` ids as per-team indices | Stable across teams for tools and logs; no authority; 64-bit clean |
| HLD-03-D5 | **Window threads run `Fixed` at the urgent-display level**, every team's ordinary threads share a `Timeshare` context per level | Per-thread contexts for all | Windows stay responsive under compile load (G-4); a team cannot outrun others by spawning threads only once group fairness exists (Q-03.7) |
| HLD-03-D6 | **Clipboard reads are restricted to the focused application** and grantees | BeOS's open clipboard | Clipboard sniffing is a common desktop leak; paste needs focus anyway |
| HLD-03-D7 | **Terminal and its children are trusted tools**, marked in Deskbar | Confine shells | The POSIX world assumes the user's files; confinement there costs usability for no gain |
| HLD-03-D8 | **Servers are found by registrar lookup**, re-looked-up after a restart | Well-known endpoints in every team's startup table | Restart without stale capabilities; policy at the lookup |

## 9. LLDs needed

| LLD | Must settle |
|---|---|
| Startup block and capability table | Exact layout, versioning, the slot-name table, how `argv`/`envp` and inherited file descriptors are encoded |
| `init` service table and supervisor ([LLD-03.2](../lld/03.2-init-and-services.md)) | File format, dependency and readiness protocol, safe mode profile |
| Loader service protocol | Requests, the text cache key and invalidation, the checks on an image, add-on loading |
| Registrar protocols ([LLD-03.4](../lld/03.4-registrar-protocols.md)) | Message codes and fields for roster, launch, lookup, MIME, clipboard, policy, shutdown, force quit (request and withdrawal) |
| Policy store and manifest ([LLD-03.5](../lld/03.5-policy-and-manifest.md)) | Manifest schema, policy file format, the BLAKE3-256 hash of an executable, the consent dialog's flow |
| Priority mapping ([LLD-03.6](../lld/03.6-priorities.md)) | Final numbers, the real-time budget defaults, the core-class hints |
| Crash report ([LLD-03.7](../lld/03.7-crash-reports-and-log.md)) | File format; the exit code of a team ended for a fault (`KAOS_EXIT_SIGNALED + n`, LLD-10.2 §2.2) |

## 10. Open questions

| # | Question |
|---|---|
| Q-03.1 | Does the domain factory in `init` become a bottleneck at launch storms (session start)? It is one call per launch; measure on the RV2 |
| Q-03.2 | Should text sharing be keyed by content hash rather than inode? **Answered** ([LLD-03.3](../lld/03.3-loader-service.md) §4.3): by both; policy keeps the digest of the whole file |
| Q-03.3 | What does a confined application see for `/home/Desktop` and drag-and-drop to the Desktop? Tracker owns the Desktop; a drop grants a capability, but saving to the Desktop needs the powerbox |
| Q-03.4 | Multiple user profiles (NG-4 says later): which parts of the registrar's state are per profile? Keep them under `/home` so the answer is "all of it" |
| Q-03.5 | Is a shared `Timeshare` context per level per team fair enough against a team that uses several levels? |
| Q-03.7 | Should a team's threads at one level compete as one entity (group fairness: one scheduling entity per context per core, threads ordered inside it), so that more threads do not buy more CPU? **Answered** (LLD-03.6 §4.7): yes, in P2 ([LLD-02.5](../lld/02.5-scheduler.md) Q-LLD-02.5.5) |
| Q-03.6 | The kernel's support for per-domain budgets is not yet built in Athanor (01 §4); until HLD-02 builds it, §4.8 is policy without enforcement |

## 11. References

- Be Inc., *The Be Book* (Kernel Kit: Teams, Threads; Application Kit: `BRoster`,
  `BApplication`, `BClipboard`), 1997–2000.
- Athanor draft 4: 00 §7, 01 §1–§6, 03 §1.1, 04 §3 (D9), 06, 07 §3, 08 §1, 10.
- R. N. M. Watson, J. Anderson, B. Laurie, K. Kennaway, "Capsicum: practical
  capabilities for UNIX", USENIX Security 2010.
- J. S. Shapiro, J. M. Smith, D. J. Farber, "EROS: a fast capability system", SOSP 1999.
- M. Stiegler, M. S. Miller, the Polaris and CapDesk projects (the powerbox pattern).
- Fuchsia component framework: component namespaces and capability routing.
- Erlang/OTP supervision principles; Apple's launchd.
- Haiku: the registrar, `debug_server` and launch daemon as reimplemented (MIT).
