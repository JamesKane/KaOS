<!-- SPDX-License-Identifier: BSD-2-Clause -->
# HLD-09 — Networking

> **Status:** Accepted (2026-12-21); paths follow HLD-10-D7 since 2026-12-22; §4.5 follows
> LLD-05.6 since 2026-12-23. **Implements:** G-1, G-3, G-6, G-7, KD-7, KD-8,
> KD-12, KD-16, KD-17; answers architecture Q-2. **Depends on:**
> [01-architecture.md](../01-architecture.md) §5, §8; [HLD-03](03-system-services.md)
> (manifests, launch); [HLD-04](04-messaging.md); [HLD-05](05-drivers.md) §4.8
> (network device class); [HLD-10](10-posix-and-toolchain.md) (sockets in libroot).

## 1. Scope

**In.** The `net_server`; the choice of TCP/IP stack; the interface between NIC drivers
and the stack; the socket transport between programs and the server; the POSIX socket
API's back end; the Network Kit; network authority; interface configuration (DHCP,
SLAAC, static); DNS resolution; TLS as a library; targets and tests.

**Out.** NIC drivers themselves ([HLD-05](05-drivers.md)); the POSIX surface as a whole
([HLD-10](10-posix-and-toolchain.md)); the network preferences application's UI;
Wi-Fi (later, §6.4); file sharing and remote file systems (a later HLD).

## 2. Requirements

| # | Requirement | Traces to |
|---|---|---|
| R-09.1 | The TCP/IP stack runs in user space, in `net_server` | KD-6, Arch §8 |
| R-09.2 | IPv4 and IPv6; TCP with SACK, window scaling, timestamps and a modern congestion control (CUBIC by default); UDP; ICMP and ICMPv6; ARP and Neighbour Discovery; loopback; several interfaces; multicast for mDNS | Designer's judgement of a 2026 desktop's needs |
| R-09.3 | Address configuration by DHCPv4, SLAAC (with privacy addresses) and static settings | Same |
| R-09.4 | The BSD socket API needed by the toolchain and ported programs (`socket`, `bind`, `listen`, `accept`, `connect`, `send*`/`recv*`, `getaddrinfo`, `poll`, `setsockopt` for common options) | C-5, KD-12 |
| R-09.5 | The BeOS Network Kit (`BNetEndpoint`, `BNetAddress`, `BNetBuffer`) and Haiku's network classes, over the same transport | G-1 |
| R-09.6 | A program reaches the network only if granted; listening, raw sockets and interface control are separate grants | KD-8 |
| R-09.7 | Data moves on rings with no system call while busy; at most one copy each way between a socket's ring and the NIC's buffers | Arch §1 principle 4 |
| R-09.8 | A crash of net_server or a NIC driver is survived: interfaces come back, sockets report an error, no client hangs | Arch §8 |
| R-09.9 | Only permissively licensed code (KD-17) | C-6 |
| R-09.10 | The stack and the transport run in host tests without a kernel | G-7, KD-16 |
| R-09.11 | **Post-quantum TLS.** Key exchange uses a hybrid post-quantum group (`X25519MLKEM768`) by default wherever the peer supports it; post-quantum signatures (ML-DSA, SLH-DSA) are adopted for certificates as the Web PKI issues them; algorithms are chosen by policy, never hard-coded in programs | KD-21 |

## 3. BeOS, and what changes

| BeOS / Haiku | KaOS | Reason |
|---|---|---|
| BeOS R4–R5: `net_server` in user space, sockets in a separate `libsocket`, not file descriptors; slow and incomplete | `net_server` in user space, sockets **are** file descriptors through libroot | Ported programs need sockets in `poll` beside files |
| BeOS BONE (R5.1, unreleased) and Haiku: the stack moved into the kernel for speed | The stack stays in user space; speed comes from rings (no call per packet while busy) | Charter §5.3 rule 3. BONE fixed a slow IPC path; KaOS's path is not a kernel crossing per packet. netmap (Rizzo 2012) and DPDK show user-space packet paths at line rate |
| Network Kit: `BNetEndpoint`, `BNetAddress`, `BNetBuffer`, `BNetDebug` | Kept, re-implemented over sockets | G-1 |
| Haiku: `BNetworkAddress`, `BNetworkInterface`, `BNetworkRoster`, the Services Kit (`BUrlRequest`) | `BNetworkAddress`, `BNetworkInterface`, `BNetworkRoster` kept; a URL-loading kit later, over the TLS library | Modern programs need them |
| No access control: any program can open any port | Capability grants (§4.7) | KD-8 |
| Settings in `/boot/home/config/settings/network` | `/home/config/settings/network`, read by net_server | Familiar; HLD-10-D7's layout |

## 4. Design

### 4.1 Overview

```
 program ── libroot sockets / Network Kit ──┐
                                            │ session (call) + per-socket rings + readiness page
                                            ▼
                         net_server ─ stack (IPv4/6, TCP, UDP, ICMP, ND, ARP)
                            │  ├─ DHCP client, SLAAC, interface config
                            │  └─ DNS configuration for the resolver library
                            │ TX / TX-done / RX-free / RX rings, shared packet pool
                            ▼
                      NIC driver (virtio-net, k1_emac, eqos, USB CDC)
```

### 4.2 Stack choice (answers Q-2)

| Option | Licence | Features against R-09.2 | Cost |
|---|---|---|---|
| **lwIP** | BSD-3-Clause | IPv4/IPv6, TCP, UDP, DHCP, autoconfiguration, DNS client. Built for small devices: simple congestion control, one core thread, small windows by default | Small; easy to host. Weak at desktop throughput and modern TCP |
| **FreeBSD `netinet`/`netinet6` in user space** | BSD-2-Clause and BSD-3-Clause (checked: `tcp_input.c`, `nd6.c` BSD-3; `cc_cubic.c` BSD-2) | Everything in R-09.2: CUBIC (default) and NewReno modules, SACK, ECN, RACK, TSO/LRO hooks, ND, privacy addresses, multicast | Large: needs a shim for mbufs, locks, epoch, callouts, `sysctl`, `ifnet`. Prior art: libuinet and F-Stack (both run FreeBSD's stack in user space) |
| **A new stack** | BSD-2-Clause | Whatever is written | TCP correctness is years of work; rejected |

**Decision (HLD-09-D1): port FreeBSD's stack into net_server through a kernel-environment
shim**, gated by a spike (S-NET, §7) that must run TCP over the shim on the host first.
If the spike fails its rule, lwIP is the fallback, accepting weaker TCP for P4.

What is taken: `netinet`, `netinet6`, `netinet/cc`, the `net/` routing and interface
core, `if_loop`, `if_ethersubr`, `kern/uipc_mbuf.c`. What is not: the socket layer
(`uipc_socket.c` is replaced by the KaOS transport, §4.4), `sysctl` (replaced by a
settings table), `pf` and `ipfw` (a firewall is later), drivers (they are KaOS NIC
drivers behind §4.5).

**The shim** gives the stack what the FreeBSD kernel would: `malloc`/`uma` on net_server's
heap with per-zone limits; mutexes and rwlocks on libroot locks; `epoch` (network epoch
for lockless reads) with a simple per-thread quiescent-state scheme; callouts on a timer
wheel driven by one timer thread; `ifnet` instances backed by §4.5's rings; random from
the system RNG.

**Threads.** One stack thread per core given to net_server (up to 4 by default), each
owning RSS-like hash buckets of connections; a driver RX queue is read by the thread that
owns it. Under load the threads spin briefly before sleeping on their wait set (Athanor
02 §3, "spin, then sleep").

### 4.3 net_server

| Part | Role |
|---|---|
| Session endpoint | One badge per client team: opens sockets, sets options, holds the team's grants (§4.7) |
| Stack threads | Protocol processing |
| Interface manager | Watches the device namespace for `net/*` nodes, attaches each as an `ifnet`, brings it up per settings |
| DHCPv4 client | In the server, as Haiku's net_server does (designer's judgement; FreeBSD's `dhclient` is the reference for behaviour) |
| SLAAC, RA, privacy addresses | In the stack (`nd6`, `in6_ifattach`) |
| DNS configuration | Nameservers from DHCP, RA (RDNSS) and settings, published to the resolver library (§4.8) |
| Roster | Interface list, addresses, routes, link changes: published to subscribers as `BMessage`s (`BNetworkRoster`) |

net_server runs at `Timeshare` priority with a generous unlimited context (Athanor 03
§1.1: a shared server pays for its clients' work). It limits each client by its badge:
sockets per team (default 1024), buffer memory per team, pending accepts.

### 4.4 The socket transport

Three things per client team:

1. **A session** (call): `SOCKET`, `BIND`, `LISTEN`, `ACCEPT`, `CONNECT`, `SHUTDOWN`,
   `CLOSE`, `GET/SETSOCKOPT`, `GETNAME`, interface and route queries. Accepting returns
   a new socket id and its rings in one reply.
2. **Per socket, a queue pair** (Athanor 02 §2): the client's region carries send data
   and send requests (`SEND` with optional address for UDP, `URGENT`); the server's
   region carries received data and events (`DATA`, `EOF`, `RESET`, `ERROR`, an
   accepted connection). Default ring: 64 KiB of data per direction for TCP, 16 KiB for
   UDP; `SO_SNDBUF`/`SO_RCVBUF` resize by reopening the pair. Regions are sealed
   (`K.51`) so a peer's death never faults the survivor.
3. **A readiness page**: a sealed region the server writes, one 64-bit word per socket
   (readable, writable, error, hang-up, plus a sequence count), and **one `Doorbell`** on
   a team `Signal` that the server rings when any word changes from not-ready to ready.
   `poll`, `select` and the kit's waits read the words, then sleep on the signal; that is
   one wakeup source however many sockets a team has (Athanor 02 §5).

**Copies.** Send: the program's buffer → the socket ring (copy 1, in libroot) → the
stack's mbuf chain references the ring bytes as external storage until acknowledged
(no copy) → the NIC pool (copy 2, at segmentation; zero-copy into the NIC pool is
later). Receive: NIC pool → stack (no copy; mbufs point into the pool) → socket ring
(copy 1) → program buffer (copy 2, in libroot). That meets R-09.7's one copy between
ring and NIC.

**Why rings per socket, not one ring per team.** A TCP stream's back-pressure is its
ring's fullness; one shared ring would let a stalled socket block the others. The cost
is two pages per socket pair (Athanor 02 §2: 8 KiB at 4 KiB pages), acceptable at
the default limit. Q-09.2 asks whether servers with thousands of sockets need
something else.

**Blocking calls.** A blocking `recv` spins briefly on the ring, then waits on the team
signal with the socket's threshold set (Athanor `R.7`). `SO_RCVTIMEO` is the wait's
deadline.

### 4.5 The NIC interface

The network device class of [HLD-05](05-drivers.md) §4.8, shaped after netmap
(Rizzo 2012) and virtio-net:

| Ring | Writer | Entries |
|---|---|---|
| TX | net_server | Buffer index, length, offload flags (checksum, TSO segment size) |
| TX-done | driver | Buffer index, status |
| RX-free | net_server | Buffer index |
| RX | driver | Buffer index, length, checksum status, RSS hash, timestamp |

- **The packet pool** is made by the **driver**, because only it knows the device's
  reach (the K1 EMAC reaches below 4 GiB, its USB below 2 GiB): a sealed `Memory` of
  2 KiB buffers (default 2048 buffers, 4 MiB), attached to the driver's `Stream`, mapped
  read-write by net_server. Buffer ownership passes by index on the rings, and each side
  writes a buffer only while it owns it (`R.1` at buffer granularity, not enforced by the MMU). The driver
  checks who has a buffer, and a client that breaks the rule loses its session (LLD-05.6 §4.1).
- **Cache maintenance** for non-coherent buses is the driver's (libdriver, HLD-05 §4.5);
  net_server never sees it.
- **Doorbells**: one per direction, rung only when a ring crosses its peer's threshold
  (`R.6`).
- **Several queues**: a driver may offer one ring set per hardware queue; net_server
  gives each to a stack thread.
- **Link state, MAC address, MTU, offloads** by call on the driver's endpoint, link
  changes on a signal bit.
- **Driver death**: the interface goes down, sockets bound to its addresses keep their
  state for a grace period (30 s), and the interface manager reattaches when the
  device_manager republishes the node.

### 4.6 Loopback

Loopback is the stack's `if_loop`, entirely inside net_server. A same-host connection
still pays two socket rings; programs that want fast local messaging use `BMessage`
([HLD-04](04-messaging.md)).

### 4.7 Authority

Network access is a **grant on the team's session badge**, set by the registrar at
launch from the application's manifest and the user's policy ([HLD-03](03-system-services.md)):

| Grant | Allows |
|---|---|
| `net.client` | Outgoing TCP and UDP to any address, and receiving replies |
| `net.local` | The same, restricted to loopback and link-local and private ranges |
| `net.listen` | `listen` and unconnected UDP receive, on ports the manifest lists or any port if it lists `*` |
| `net.raw` | Raw IP and ICMP sockets (ping, traceroute) |
| `net.admin` | Interface, address and route changes; given to the network preferences and to `ifconfig`-style tools |

There is no privileged port range. A program without a session cannot open a socket at
all: libroot's `socket()` fails `EACCES`. The toolchain (G-6) needs no network.

### 4.8 Name resolution

- A **stub resolver library** in libroot implements `getaddrinfo`, `getnameinfo` and
  `res_*`, reading `/etc/hosts` and the nameservers net_server publishes (a small sealed
  configuration page, updated with a sequence word). It sends DNS queries over ordinary
  UDP/TCP sockets of the calling team, so DNS needs `net.client` or `net.local`.
- FreeBSD's libc resolver (BSD) is the reference implementation to port
  ([HLD-10](10-posix-and-toolchain.md) owns the choice of libc base, Q-3).
- A caching resolver and mDNS responder are later; when built they are a separate
  `dns` server, not part of net_server, so a DNS bug cannot reach the stack.

### 4.9 TLS

TLS is a **library**, linked by the programs that need it, never a server: the keys stay
in the program's domain.

| Option | Licence | TLS 1.3 | Notes |
|---|---|---|---|
| **LibreSSL** (libcrypto, libssl, libtls) | OpenSSL and SSLeay licences for old code, ISC for new | Yes | OpenSSL-compatible API for ported programs plus the simple `libtls` API; tracked in OpenBSD's tree (`../openbsd-src/lib/libssl`, `libtls`) |
| OpenSSL 3 | Apache-2.0 | Yes | Largest compatibility; large |
| Mbed TLS | Apache-2.0 (or GPL-2.0-or-later, at the user's choice) | Yes | Small; non-OpenSSL API |
| BearSSL | MIT | No (TLS 1.2 at most) | Rejected for lack of TLS 1.3 |

**Decision (HLD-09-D5): LibreSSL**, for its OpenSSL-compatible API and its small `libtls`
interface. This needs **KD-17's licence list extended** to name the OpenSSL and SSLeay
licences (BSD-style, with an acknowledgement clause); if the owner declines, OpenSSL 3
under Apache-2.0 is the alternative, which also needs Apache-2.0 named in KD-17. Root
certificates come from the Mozilla CA set (MPL-2.0 data, shipped as a data file, not
linked code; accepted by the owner, 2026-12-21).

#### 4.9.1 Post-quantum cryptography and agility (KD-21)

Classical public-key algorithms (RSA, finite-field and elliptic-curve Diffie-Hellman,
ECDSA, EdDSA) are expected to fall to a large quantum computer, and traffic recorded today
can be decrypted then ("harvest now, decrypt later"). Cryptanalysis is also speeding up, with
automated and machine-assisted tools now part of it. NIST has standardised replacements
(FIPS 203 ML-KEM, FIPS 204 ML-DSA, FIPS 205 SLH-DSA, August 2024) and proposes deprecating
the classical algorithms from 2030 and disallowing them from 2035 (NIST IR 8547, draft). So:

| Use | KaOS rule | State of the art the rule rests on |
|---|---|---|
| **TLS key exchange** | **Hybrid `X25519MLKEM768` first** in the client's and server's group lists; plain X25519 and the NIST curves only as fallbacks for peers that lack it. A system policy can make the hybrid **required** for chosen destinations | LibreSSL's tree at the pinned revision implements ML-KEM and offers `X25519MLKEM768` (codepoint 4588) first by default (`../openbsd-src/lib/libssl/t1_lib.c`, `tls_key_share.c`); the major browsers and CDNs negotiate it by default |
| **TLS authentication** | ECDSA and RSA certificates as the Web PKI issues them today; **ML-DSA and SLH-DSA certificates, alone or composite, as soon as CAs and the IETF settle them**. The verifier accepts them as soon as the library does | LibreSSL's libcrypto carries an ML-DSA implementation (`lib/libcrypto/mldsa`); its use in TLS is not yet wired (to confirm at import) |
| **KaOS's own signatures** (updates, packages, a future verified boot) | **Hybrid from the first release**: Ed25519 + ML-DSA-65, both checked; SLH-DSA as the conservative fallback for long-lived roots | Hybrids stay secure while either half holds |
| **Symmetric and hashes** | AES-256-GCM or ChaCha20-Poly1305; SHA-384/512, SHA-3, BLAKE3 (already KaOS's file digest) | Grover's algorithm only halves symmetric strength; 256-bit keys keep a 128-bit margin |

**Agility.** Programs ask the TLS library for "the system policy", not for algorithms. The
policy lives in one settings file the registrar distributes (HLD-03), so retiring an
algorithm, or making the hybrid mandatory, is a policy update, not a rebuild. Every
algorithm choice the system makes (TLS, signatures, KFS checksums) names its algorithm in
its data, so a successor can be added beside it.

**Library choice stands, with a watch item.** LibreSSL (HLD-09-D5) already meets the key
exchange rule. If it falls behind on post-quantum signatures, OpenSSL 3.5 or later
(Apache-2.0, permissive under KD-17), which ships ML-KEM, ML-DSA and SLH-DSA, is the
replacement (Q-09.7).

### 4.10 The Network Kit

| Class | Origin | KaOS |
|---|---|---|
| `BNetEndpoint` | `[Be]` | Kept; wraps a socket descriptor; `Connect`, `Bind`, `Listen`, `Accept`, `Send`, `Receive`, `IsDataPending` |
| `BNetAddress` | `[Be]` | Kept for source familiarity; deprecated in favour of `BNetworkAddress` |
| `BNetBuffer` | `[Be]` | Kept |
| `BNetDebug` | `[Be]` | Dropped (the system log serves) |
| `BNetworkAddress`, `BNetworkInterface`, `BNetworkRoster`, `BNetworkDevice` | `[Haiku]` | Kept; interface classes need `net.admin` to change anything |
| URL loading (`BUrlRequest` family) | `[Haiku]` | Later, after TLS; an HLD of its own |

Kit classes are archivable and messaging-aware as in BeOS: link and address changes
arrive as `BMessage`s to a `BMessenger` the program registers with `BNetworkRoster`.

## 5. Interfaces

| Provided | To | Form |
|---|---|---|
| Session protocol, socket rings, readiness page | libroot sockets, Network Kit | net_server endpoint |
| Interface/route/address roster | Network preferences, Deskbar replicant | `BMessage` subscriptions |
| Resolver configuration page | libroot resolver | Sealed `Memory`, sequence word |

| Used | From |
|---|---|
| Network device class (§4.5) | NIC drivers, via the device namespace ([HLD-05](05-drivers.md)) |
| Grants on the session badge | registrar ([HLD-03](03-system-services.md)) |
| Settings files | vfs ([HLD-06](06-storage.md)) |
| Rings, signals, doorbells, sealed memory | Kernel via libsys ([HLD-02](02-kernel.md)) |

## 6. Targets

| Target | NIC | Notes |
|---|---|---|
| **QEMU `virt`** | virtio-net (mmio or pci) | `-netdev user` for simple tests, `-netdev tap` for real addresses and throughput; multiqueue virtio-net exercises several stack threads |
| **Orange Pi RV2 (K1)** | Two `k1_emac` gigabit MACs with YT8531 PHYs (K1 spec 06) | No checksum offload assumed until the spec shows one; pool below 4 GiB; non-coherent DMA |
| **BPI-SM10 (K3)** | One DW EQoS MAC with RTL8211F (K3 spec 06) | EQoS checksum offload; non-coherent |
| **USB Ethernet** | CDC-ECM/NCM class in the xHCI driver's domain | Any target |

### 6.4 Wi-Fi

Out of scope until P4 is done. Both boards' radios sit on PCIe or SDIO (the SM10's
RTL8852BE in the M.2 E-key slot; the RV2's module, K1 spec 17). When it comes, the
802.11 layer is a library in the Wi-Fi driver's domain (FreeBSD's `net80211`, BSD, is
the reference), exposing the same network class plus a scan and association protocol;
WPA supplicant logic needs a permissive implementation (Q-09.4).

### 6.5 Budgets (proposals, to be measured)

| Path | Target |
|---|---|
| UDP round trip over loopback, both sides busy | < 20 µs |
| Added latency, NIC ring to socket ring, idle system | < 50 µs |
| TCP receive, RV2 gigabit port, one stream | ≥ 600 Mb/s |
| TCP send, RV2, one stream | ≥ 600 Mb/s |
| Sockets per team before a resource limit | 1024 (default policy) |

## 7. Testing

| Level | What |
|---|---|
| **Host: stack** | net_server's stack and shim built for the host. Two stacks in one process joined by a model link with loss, delay and reordering; a third against the host's TAP device so the host's own stack is the peer. Scripted TCP conformance tests in the style of packetdrill run on the host only (external tools are never shipped) |
| **Host: transport** | The socket rings and readiness page with libsys's host implementation: a hostile client (bad cursors, `R.8`), a client that dies mid-send, ring-full back-pressure |
| **Spike S-NET** | **Rule, written before it runs:** on the host, FreeBSD's TCP over the shim completes a 1 GiB transfer through the lossy model link with CUBIC, SACK and IPv6, with no shim function stubbed to abort, within **8 person-weeks** of shim work. **If not:** lwIP, and Q-09.1 reopens |
| **QEMU** | DHCP and SLAAC against QEMU's user network; DNS lookups; `iperf3`-style throughput over tap; kill net_server and the NIC driver mid-transfer, check clients see errors and interfaces return |
| **Board** | Throughput and latency budgets (§6.5) on the RV2's two ports and the SM10's port; link up/down; long-run soak |

## 8. Decisions

| # | Decision | Alternatives | Why |
|---|---|---|---|
| **HLD-09-D1** | **FreeBSD's stack in user space through a shim**, gated by S-NET, lwIP as fallback | lwIP first; a new stack | R-09.2's TCP and IPv6 features exist and are maintained there; BSD licences |
| **HLD-09-D2** | **Sockets are file descriptors** in libroot | BeOS R5's separate socket handles | Ported programs mix sockets and files in `poll` |
| **HLD-09-D3** | **A queue pair per socket plus a per-team readiness page and one doorbell** | One ring per team; a call per operation | Per-socket back-pressure; one wakeup source per team for `poll` |
| **HLD-09-D4** | **NIC packet pool made by the driver within its reach**, buffer ownership by index | Pool made by net_server | Only the driver knows reach and coherence (K1's 2 GiB and 4 GiB limits) |
| **HLD-09-D5** | **LibreSSL as the TLS library**, linked into programs | OpenSSL 3, Mbed TLS, BearSSL; a TLS server | API compatibility; keys stay in the program's domain |
| **HLD-09-D6** | **Network access is a set of grants on the session badge**; no privileged ports | Unix-style port privilege; no control | KD-8 |
| **HLD-09-D7** | **Stub resolver in libroot**; a caching resolver later as its own server | Resolver in net_server | Keeps DNS parsing out of the stack's domain |
| **HLD-09-D8** | **DHCP client inside net_server** | A separate daemon | Fewer moving parts at boot; it is already the interface owner |
| **HLD-09-D9** | **Hybrid post-quantum key exchange by default; PQ signatures as the PKI adopts them; algorithms set by system policy** (§4.9.1) | Classical only until PQ is mandatory; PQ-only now | Recorded traffic is at risk today; hybrids keep classical security if a new algorithm breaks; policy makes the next change cheap |

## 9. LLDs needed

| LLD | Must settle |
|---|---|
| LLD-09.1 Shim | The FreeBSD kernel interfaces the stack uses and how each is provided; the files imported; the update procedure from upstream |
| LLD-09.2 Socket transport | Session messages, ring layouts and entry formats, readiness page, limits, error mapping to `errno` |
| LLD-09.3 NIC protocol | Ring entries, pool layout, offload flags, multiqueue, link events (= LLD-05.6) |
| LLD-09.4 Configuration | Settings file format, DHCP and SLAAC behaviour, roster messages |
| LLD-09.5 Network grants | Manifest keys, how the registrar sets them, how net_server checks them |

## 10. Open questions

| # | Question |
|---|---|
| Q-09.1 | If S-NET fails, is lwIP's TCP acceptable for P4, or does the shim get more time? |
| Q-09.2 | Does a server with thousands of connections need a shared-ring mode (one ring per thread, `io_uring`-like) instead of a pair per socket? Decide when one exists |
| Q-09.3 | Zero-copy send from the socket ring to the NIC pool: worth the DMA-loan complexity (the ring would be attached to the NIC's stream)? Measure after P4 |
| Q-09.4 | A permissive WPA supplicant for Wi-Fi (the common one is BSD-3 but large); or write one? |
| Q-09.5 | **Answered (KD-17):** the OpenSSL/SSLeay licences (LibreSSL) are accepted and the Mozilla CA bundle ships as data. GPL test tools such as packetdrill may be used (C-6) |
| Q-09.6 | A firewall (`pf`, BSD) inside net_server: needed for a personal machine with grants per program? |
| Q-09.7 | Does LibreSSL at import time support ML-DSA/SLH-DSA in TLS and X.509? If not when the Web PKI needs them, switch to OpenSSL 3.5+ (§4.9.1) |

## 11. References

- L. Rizzo, "netmap: a novel framework for fast packet I/O", USENIX ATC 2012.
- FreeBSD source: `sys/netinet`, `sys/netinet6`, `sys/netinet/cc`, `sys/net`, `sys/kern/uipc_mbuf.c` (BSD-2-Clause and BSD-3-Clause; each file's SPDX line checked before import).
- lwIP, the lightweight TCP/IP stack (BSD-3-Clause), the fallback.
- NIST FIPS 203 (ML-KEM), FIPS 204 (ML-DSA), FIPS 205 (SLH-DSA), August 2024.
- NIST IR 8547 (initial public draft, 2024), *Transition to Post-Quantum Cryptography Standards*.
- IETF TLS working group, hybrid ECDHE-MLKEM key agreement for TLS 1.3 (the `X25519MLKEM768` group).
- F-Stack and libuinet: FreeBSD's network stack run in user space (prior art for the shim).
- LibreSSL (OpenBSD project): `lib/libcrypto`, `lib/libssl`, `lib/libtls`.
- RFC 9293 (TCP), RFC 8312 (CUBIC), RFC 2018 (SACK), RFC 7323 (TCP extensions for high performance), RFC 4861 (Neighbour Discovery), RFC 4862 (SLAAC), RFC 8981 (temporary IPv6 addresses), RFC 2131 (DHCP), RFC 8106 (RDNSS).
- Be Inc., *The Be Book*, "The Network Kit"; Haiku API documentation for `BNetworkAddress`, `BNetworkInterface`, `BNetworkRoster`.
- Athanor design 02 (rings, doorbells), 03 §1.1 (servers pay), 04 §4 (sealed memory).
