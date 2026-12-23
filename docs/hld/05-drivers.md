<!-- SPDX-License-Identifier: BSD-2-Clause -->
# HLD-05 — Drivers and devices

> **Status:** Accepted (2026-12-21); paths follow HLD-10-D7 since 2026-12-22; §2 to §4, §6, D7, §9
> and §10 follow LLD-05.1 to 05.6 and 05.8 since 2026-12-23. **Implements:** G-2, G-3, G-7, KD-2, KD-4, KD-6,
> KD-16, KD-19. **Depends on:** [00-charter.md](../00-charter.md),
> [01-architecture.md](../01-architecture.md) §6–§7, Athanor 05 (`Ath-05`),
> [HLD-01](01-boot-and-platform.md), [HLD-02](02-kernel.md).
> **Used by:** HLD-06 (block), HLD-07 (display, input), HLD-08 (audio), HLD-09 (network).

## 1. Scope

**In.** The `device_manager` server and its bus managers (devicetree, PCIe, USB); supply
providers (clocks, resets, power domains, regulators); the driver model and the C++
driver library (`libdriver`); DMA, cache maintenance and the trusted-driver list; the
device namespace and the device protocols; driver crash and restart; the device plan for
QEMU `virt`, the Orange Pi RV2 (K1) and the BPI-SM10 (K3); the Device Kit.

**Out.** Interrupt controllers (PLIC, APLIC, IMSIC), the CPU timer, IPIs, SBI calls and
the boot console: the kernel's, in Crucible-RV64 ([HLD-01](01-boot-and-platform.md)).
The objects `Lease`, `Window`, `Line`, `Stream`, `Trap`, `Supply`, `Part` and their
calls: [HLD-02](02-kernel.md). What sits above a device class: file systems
([HLD-06](06-storage.md)), the network stack ([HLD-09](09-networking.md)), the window
and input servers ([HLD-07](07-graphics.md)), the media graph ([HLD-08](08-media.md)).

## 2. Requirements

| # | Requirement | Traces to |
|---|---|---|
| R-05.1 | Every driver runs in user space, in a domain holding only its device's lease and the capabilities its protocol needs | KD-6, G-3 |
| R-05.2 | A driver reaches registers, interrupts and DMA only through objects derived from a lease (`K.2`) | Ath-05 §9 inv. 1 |
| R-05.3 | A driver never computes a bus address; the kernel returns device addresses and refuses pages outside the device's reach | Ath-05 §5 |
| R-05.4 | A driver works unchanged on coherent and non-coherent buses; cache maintenance is in `libdriver`, chosen by the platform report | KD-2, Charter risk 3 |
| R-05.5 | Every device whose DMA is not confined by an IOMMU is listed (`K.49`), and the user can see the list | Arch §1 principle 8 |
| R-05.6 | A device is powered, clocked and out of reset before its driver touches it, and stays so while any lease bound to its supplies is held. In P2 nothing that a device was given is turned off but by its own driver; the kernel's `Supply` objects come with the first power domain (P3.display) | Ath-05 §1, `K.50` |
| R-05.7 | A crashed driver is restarted; its device's DMA frames are quarantined until the device is proven stopped | Ath-05 §5 |
| R-05.8 | Clients reach a device through a class protocol on an endpoint, with bulk data on rings; never through raw registers | Arch §5.1 |
| R-05.9 | Kit code and BeOS-style `/dev` paths reach devices through the device namespace | G-1 |
| R-05.10 | The driver library and each driver's logic run in host tests against a model device | G-7, KD-16 |
| R-05.11 | Probe order follows dependencies, not devicetree order; a driver whose supplier is not ready waits, and does not fail | Designer's judgement |
| R-05.12 | No GPL source is read; hardware facts from GPL code arrive only as wall specs | C-8 |

## 3. BeOS, and what changes

| BeOS (BeBook, Device Drivers chapter) | KaOS | Reason |
|---|---|---|
| Drivers are kernel add-ons loaded into the kernel address space | Drivers are user-space servers, one domain each | Charter §5.3 rule 1; a driver bug is a crash of one program |
| `init_hardware`, `init_driver`, `publish_devices`, `find_device`, `uninit_driver` | The device_manager matches a `Part` to a driver by compatible string or PCI/USB id, starts it, and the driver publishes nodes | Same life cycle, run by a server |
| Device hooks `open`, `close`, `free`, `control`, `read`, `write`, `select`, `readv`, `writev` | The **device protocol** (§4.7): the same operations as messages on an endpoint, bulk on a ring | Keeps the hook vocabulary familiar to driver writers |
| `/dev` populated by `publish_devices`, devfs in the kernel | `/dev` is a directory served by the device_manager through the VFS | Arch §8: VFS is a server |
| Bus managers (`pci`, `usb`, `isa`) as kernel modules | Bus managers inside the device_manager, or USB in the host controller driver (§4.3) | Athanor parts (`Ath-05 §6`) |
| No power management, no IOMMU, no DMA protection | Supplies, leases with ordered end, quarantine, the `K.49` list | Ath-05 |
| `ioctl` codes, often per driver | Typed class protocols (§4.8); `control` kept for driver-private operations | Stable interfaces for kits |

Haiku keeps BeOS's model and adds its own device manager (`[Haiku]`, kernel-side). KaOS
takes the idea of a device tree of nodes with attributes, moved to user space.

## 4. Design

### 4.1 Components

```
 init ──starts──► device_manager  (root Lease, HARDWARE, devicetree Memory)
                    ├─ dt bus manager ─── Parts for platform devices
                    ├─ feeds ──────────── what a device takes from providers, which are drivers
                    ├─ pcie bus manager ─ Parts per PCI function (ECAM window)
                    ├─ device namespace ─ /dev, served to vfs
                    └─ driver supervisor  start, watch, restart, quarantine proof
                         │
         ┌───────────────┼──────────────────────┬──────────────────────┐
  clock/reset/pd    sdhci driver          xhci driver ──► USB bus     virtio-net driver
  provider drivers  (block protocol)      (hub, enumeration,          (net protocol)
                                          class drivers in-domain)
```

| Component | Domain | Holds |
|---|---|---|
| `device_manager` | one | Root lease, the devicetree as `Memory`, `HARDWARE`, the bus authority (`DMA_DIRECT` right, §4.6) |
| Supply provider driver (K1 APBC/APMU/MPMU, K3 clock units, P1 PMIC) | one per provider | Its lease |
| Device driver | one per driver instance, or one per driver family where devices share state (§4.4) | Child leases (parts), lines, streams, its client endpoint |
| USB host controller driver | one per controller | Its part, plus the USB bus manager and class drivers for devices behind it (D3) |

### 4.2 The device_manager

**Start.** `init` starts it third, after the log and the loader (LLD-03.2 §3.2), with the authority
`HARDWARE`, with which it makes the root lease (Athanor `ROOT`), the devicetree blob the kernel received
(as a read-only `Memory`, [HLD-01](01-boot-and-platform.md)), and the boot image, which has the first drivers.
It is **ready** when every disk that can come has come, or after 8 s; the `vfs` finds the boot volume.

**The device graph.** The manager parses the devicetree with a small FDT library (shared
with the kernel's boot parser, `lib/fdt`) into a graph of **device nodes**. Each node
records: compatible strings, `reg` ranges, interrupts (with their parent controller),
`clocks`, `resets`, `power-domains`, `*-supply` regulators, `dma-ranges` and
`dma-coherent`/`dma-noncoherent`, `iommus`, `status`. Nodes with `status = "disabled"`
are kept but not probed.

**Parts.** For each node the manager divides its lease into a `Part` (Ath-05 §6): the
node's MMIO ranges, its wired interrupts, its DMA identity, its **reach** (from
`dma-ranges`, narrowed to what the board record says), and its coherence. Enabled nodes that
share a page of registers and a driver are one part.
The kernel checks that parts do not overlap (`Conflict`) and lie inside the parent
(`OutOfRange`).

**Matching.** Each driver has a **driver manifest** (LLD-05.3); those of the boot image's drivers are one
table in it, and a driver on a volume will carry the same layout as a resource. It lists
the compatible strings, PCI vendor/device/class triples or USB class triples it
binds, its device class protocol, and its needs (DMA, a real-time context).
The manager keeps a table from match keys to drivers; the most specific match wins
(exact compatible before fallback compatible, as devicetree defines the order).

**Probe ordering.** A node is probed when all its suppliers are **ready**:

1. its parent bus is ready;
2. every supply it names (clock, reset, power domain, regulator) has a provider that runs;
3. every phandle dependency named by the driver manifest (a PHY, a syscon such as the
   K1's APMU, a GPIO line, an I2C bus) has a published provider.

The manager computes this from the graph, so devicetree order does not matter. A devicetree
is static, so a node whose supplier can never come is known and reported at once, and nothing is
retried in a loop. This is the same idea as Linux's `fw_devlink` and FreeBSD's
`EARLY_DRIVER_MODULE` passes, done once from the graph (designer's judgement; neither
source is copied).

### 4.3 Bus managers

| Bus | Where | What it does |
|---|---|---|
| **Devicetree (platform)** | In the device_manager | §4.2 |
| **PCIe** | In the device_manager, once a host-bridge driver has published the ECAM window and its root ports | Walks configuration space through a `Window` on the ECAM, sizes and places BARs (the kernel does not, Athanor D18), programs the command register, allocates MSI/MSI-X vectors (Athanor D17), makes one `Part` per function. The K1's and K3's host bridges are DesignWare PCIe with SoC glue; QEMU `virt` has a generic ECAM bridge |
| **USB** | Inside each host controller driver's domain (D3) | Root hub, hubs, enumeration, descriptors; class drivers (HID, mass storage, CDC Ethernet, audio) run as libraries in the same domain and publish their own nodes |
| **I2C, SPI, MDIO** | In the controller's driver | Child nodes from the devicetree (the P1 PMIC, PHYs) are reached through the controller's bus protocol (§4.8); a child driver may run in the controller's domain (PMIC) or its own |

### 4.4 Driver model

A driver is an ELF program linked with `libdriver`. Its life cycle:

```
started(part, namespace) → prove the device stopped → attach() → publish nodes → serve
   on lease Quiescing: suspend()/detach(), save state, lease DONE
   on supply end: same as lease end
   on crash: supervisor restarts (§4.9)
```

**One domain per driver instance** is the default. **One domain per driver family**
is allowed when instances share hardware state that cannot be split (the K1's two
EHCI hosts sharing one PHY block; a PMIC's regulators, RTC and power key) — the manifest
says so. It is the rule when their registers share a page, as the K1's nine UARTs do: a lease covers whole
pages. Class drivers behind a USB host controller live in its domain (D3).

**Threads.** A driver has one **interrupt thread per line** at a `Fixed` priority above
normal work, and request threads that serve its endpoint. `libdriver` gives a default
event loop on a `Wait_Set` (lines, endpoint, doorbells) for simple drivers.

### 4.5 libdriver

A C++23 library, BSD-2-Clause, generic over a `Platform` parameter so the same driver
code builds against the kernel (`libsys`) or a host model (§7).

| Facility | Interface | Notes |
|---|---|---|
| MMIO | `Mmio<Regs>`: a `Window` mapped `Device`; typed register fields with `read<F>()`, `write<F>(v)` | Accesses are volatile and ordered; `Device` attribute where `Svpbmt` exists, else the platform's fixed PMA (both boards' device ranges are I/O PMAs, *board check*) |
| Interrupts | `Line`: `wait()`, `ack()`, `mask()`/`unmask()`, timestamp | Kernel masks on delivery; driver acks after draining (Athanor as built) |
| DMA memory | `DmaBuffer`: a `Memory` attached to the device's `Stream`, with device addresses from `ATTACH` | Contiguous when the stream is Direct and the device needs one run (descriptor rings); pages otherwise |
| Reach | Taken from the part; buffers come from the **contiguous pool** below the reach limit when RAM above it exists | K1: USB and other `storage-bus` masters reach only bus `0x0`–`0x7FFF_FFFF` (2 GiB); the EMAC reaches below 4 GiB (K1 specs 06, 07, 08) |
| Cache maintenance | `sync_for_device(range)`, `sync_for_cpu(range)` around every transfer, no-ops on coherent streams | `Zicbom` `cbo.clean` (to device) and `cbo.flush` (before a device write and before the CPU reads what it wrote) by cache block, **never `cbo.inval`** (LLD-01.3 §4.5); the block size from the support page; executed in user mode where the kernel enables it (`senvcfg.CBCFE`), else `lease STREAM_SYNC`, one kernel call per batch (Athanor `R.11`, LLD-02.1) |
| Device fence | `dma_fence()` before a doorbell write | `fence ow, ow` / `fence w, o` sequence named by the support page (Athanor `R.10`) |
| Rings | Athanor ring library (`lib/ring`) for software clients; device rings keep the device's layout (Athanor 02 §7) | |
| Supplies | Clocks, resets and voltages are on before the driver starts: the device_manager has its providers do it; a driver asks for **rate** changes through the provider's protocol (a clock rate for SD speed modes) | |
| Timers | `sleep_for`, `poll_until(cond, timeout)` on the support-page clock | Spinning only for documented short waits (µs); longer waits sleep |
| Logging | Structured log lines to the system log through `logclient`; drivers do not use `libroot` | |

**Non-coherent DMA is the common case.** Every DMA master on the K1 and K3 is behind a
`dma-noncoherent` bus (K1 specs 03, 06, 07, 08, 09, 15, 20; K3 03, 08, 17). Descriptor
rings live in **uncached** memory (`Svpbmt` `NC`, from the kernel's attribute pool, Athanor 04 §5), which
all targets have. There is no way with cached rings: two descriptors in one cache block would have two
owners. Data buffers stay cached with maintenance. QEMU
models coherent DMA, so host tests run the cache calls against a **checking model** that
records which ranges were cleaned or flushed and fails a test that reads or hands
over a range out of order (§7).

### 4.6 Trust, quarantine and the `K.49` list

| Stream kind | Where | Driver trusted with all memory? |
|---|---|---|
| Direct | K1 (no IOMMU); QEMU without `iommu`; K3 until its IOMMU driver exists | Yes |
| Translated | K3 with the RISC-V IOMMU (`0xC0F00000`, later); QEMU `virt` with `riscv-iommu` | No |

- The device_manager holds the `DMA_DIRECT` right and passes it only to drivers whose
  manifest asks for DMA, on a part that has no IOMMU. It records each such grant.
- The list is published as a node in the device namespace (`/dev/system/trusted`),
  readable by the registrar and shown in the **Devices** preferences panel and in a
  Deskbar warning the first time a newly installed driver is trusted ([HLD-03](03-system-services.md)).
- **Quarantine** (Ath-05 §5, S6's rule): when a Direct driver dies, its frames stay on loan. **The next
  instance of the driver** proves the stop before anything else: `STOP_BEGIN`, the device's own reset,
  `STOP_PROVED` (LLD-05.2 §4.6); only that proof releases the frames. This runs at every start, also the
  first. A device that cannot be stopped so leaves its frames quarantined and counted until reboot. A reset
  from outside, by a provider, can be added when a board's reset line is known to stop a transfer.
- **Interrupts with MSI and no IOMMU** are unconfined (Athanor D17): such a device can
  forge any vector. The list says so per device.

### 4.7 The device namespace and the device protocol

The `vfs` makes the directory `/dev` from the device_manager's list of nodes ([HLD-06](06-storage.md),
LLD-05.1 §3.3); the manager does not speak the file protocol. A driver
**publishes** a node by name and class (`disk/sdhci/0/raw`, `net/emac/0`,
`input/hid/1`, `audio/hda/0`, `ports/serial/0`); the manager records the driver's
endpoint and the node's attributes (class, vendor, model, serial, removable).

Opening a node ends at the manager, which mints a **badge** on the driver's endpoint per open: the
caller gets a session, the driver learns of a crashed client by `BADGE_GONE` (Athanor
03 §2). The **generic device protocol** carries BeOS's hooks:

| BeOS hook | Message | Bulk |
|---|---|---|
| `open(name, flags)` | The open itself (VFS → device_manager); the driver is not asked | — |
| `close` / `free` | Badge closed | — |
| `read(pos, len)` / `write(pos, len)` | `READ`/`WRITE` with offset and length into the session's data region | Inline, or a shared region of 64 KiB; no ring |
| `readv` / `writev` | One call for each piece | The same |
| `control(op, args)` | `CONTROL` with a 32-bit op, up to 216 bytes inline, up to 3 capabilities | — |
| `select(event)` | A bell that a call arms when it answers `WOULD_BLOCK` | — |

The generic protocol is for character-like devices and POSIX file descriptors on
`/dev`. Device **classes** have typed protocols (§4.8) that kits and servers use
directly; the generic `read`/`write` maps onto them where meaningful (a raw disk).

### 4.8 Device classes

| Class | Protocol shape | Primary client | Notes |
|---|---|---|---|
| **Block** | Queue pair per client: requests `READ`, `WRITE` with a flag `FUA`, `FLUSH`, `DISCARD`, `WRITE_ZEROES`; data in a shared buffer region; geometry and limits by call | fs servers ([HLD-06](06-storage.md)) | Ordering: a `FLUSH` covers every write *completed* before it was submitted (HLD-06 §4.2); KFS depends on it |
| **Network** | TX, TX-completion, RX-free and RX rings; packet buffers in a sealed pool the driver makes within the device's reach, attached to its stream and mapped by the net_server; link state on a signal | net_server ([HLD-09](09-networking.md) §4.5) | Checksum and segmentation offload declared as features |
| **Input / HID** | Event ring of typed events with timestamps (key, pointer relative/absolute, touch, buttons); HID report descriptors parsed in the driver | input_server ([HLD-07](07-graphics.md)) | USB HID, virtio-input, GPIO keys, the P1 power key |
| **Audio** | Per stream: a period ring over a DMA buffer, a timeline signal advanced per period, format negotiation by call | media_server ([HLD-08](08-media.md)) | Deadline context for the stream thread |
| **Display** | Modes and connectors by call; scanout of a client-provided sealed buffer; vblank as a `Line`-backed timeline | app_server ([HLD-07](07-graphics.md)) | Software composition first (KD-10) |
| **GPU** | Later; slices per Athanor 05 §7 | app_server | Charter risk 2 |
| **Serial** | Generic protocol; `CONTROL` ops for baud, parity, flow control | Device Kit `BSerialPort`, terminal | ns16550 family |
| **GPIO** | The provider protocol (LLD-05.8), no node under `/dev`. Lines by index: direction, value, edge events on a signal | Drivers (card detect, PHY reset, Wi-Fi power) | K1: 128 lines on one interrupt (spec 02) |
| **I2C / SPI** | The provider protocol, no node. Transfers by call; small transfers inline | PMIC, codec, sensors | K1 TWSI (spec 04) |
| **Clock / reset / power domain / regulator** | The provider protocol (§4.10, LLD-05.8), with rate and voltage calls; no node | device_manager, drivers | |
| **RNG** | `READ` only | `random` server / libroot | K1 RNG not credited as entropy yet (spec 18) |
| **Thermal / sensors** | Readings and trip-point events | power policy | |

Each class protocol is an LLD (§9). Messages are fixed-layout C structs in
`include/kaos/devices/`, versioned by a header word.

### 4.9 Crash and restart

- A driver domain's death is seen by the supervisor through a `Wait_Set` on the
  `Domain` (bit 0). Its lease goes to **Severing** (Athanor 05 §4): windows unmapped,
  lines masked, streams blocked.
- Clients see `PEER_GONE` on doorbells and failed calls; the kits and servers reopen the
  node after the supervisor republishes it. The block protocol's clients (fs servers)
  retry outstanding requests that the driver had not completed; writes are idempotent at
  the block layer, so a retry is safe.
- The supervisor restarts a driver at most 3 times in 60 s, then leaves the device
  disabled and reports it. Each restart gets a fresh lease divided from the same part.
- Quarantine (§4.6) must finish before the restart gets the frames back.

### 4.10 Supplies and power

**Providers are drivers.** A clock and reset unit (K1 MPMU/APBC/APMU, K3 APBS/MPMU/APBC/
APMU/DCIU), the power-domain controller and the P1 PMIC's regulators are drivers. All that one
device takes from one provider is a **feed**; the device_manager has the provider turn it on before the
device's driver starts (LLD-05.1 §4.3, LLD-05.8). A provider may crash and come back under its consumers:
the registers keep their values, and it is told what it had fed.

**In P2 a feed that is on stays on**, and there are no `Supply` objects: nothing has to be turned off under
way. They come with the first device that has a power domain (P3.display), held by the device_manager, one for
a device and a provider: the RV2's SD host has six edges, and a lease takes four supplies. What follows under
**Order** holds from then on.

**Order.** Parents are fixed at creation (Athanor `K.50`): a gate clock's supply names its
parent PLL's; a device's power domain names the regulator behind it. Ending a supply ends
its dependents first, then its leases, then lets the provider cut it.

**Reset sequencing.** A driver's start sequence is clock on, reset deassert, delay per
spec; the providers do it when the device_manager turns a feed on, so
drivers do not repeat it.

**Firmware-mediated registers.** On the K3, S-mode cannot touch the APMU page
`0xD4282000`; OpenSBI traps each access (K3 spec 20 §20.6). The K3 clock provider keeps
those accesses off hot paths and fences each.

**Runtime power and suspend.** Later (Phase P4+). The power policy (a registrar
component, [HLD-03](03-system-services.md)) ends supplies of idle devices; a doorbell or
window fault on a sleeping device goes to its driver, which brings it back (Athanor 05
§7). System suspend follows Athanor 05 §8. CPU frequency (K1 spec 14, K3 spec 20) is a
supply the power policy holds.

### 4.11 The Device Kit

| BeOS class | KaOS |
|---|---|
| `BSerialPort` | Kept. Opens `/dev/ports/<name>`; `SetDataRate`, `SetFlowControl` etc. become `CONTROL` ops |
| `BJoystick` | Kept as a thin layer over the input_server's game-controller events; no direct device access |
| `BDigitalPort`, `BA2D`, `BD2A` | Dropped (BeBox hardware). GPIO is reached through a new `BGPIOLine` only by programs granted it |
| `BUSBRoster`, `BUSBDevice` (Haiku) | Kept for user-space USB class drivers that a manifest permits; talk to the host controller driver's USB protocol |

## 5. Interfaces

| Provided | To | Form |
|---|---|---|
| `/dev` tree, node open | vfs, libroot, kits | device_manager endpoint |
| Class protocols (§4.8) | fs servers, net_server, input_server, media_server, app_server | Driver endpoints + rings |
| Trusted-driver list, device events (added, removed) | registrar, Tracker, preferences | Messages to subscribed messengers |
| Supply control | power policy | device_manager calls |

| Used | From |
|---|---|
| `lease`, `supply`, `mem`, `vm_map`, `Wait_Set`, ring calls | Kernel ([HLD-02](02-kernel.md)) |
| Devicetree blob, platform report (coherence, `Zicbom`, `Svpbmt`, cache-block size) | Kernel / Crucible-RV64 ([HLD-01](01-boot-and-platform.md)) |
| Launch, restart, namespaces | init, registrar ([HLD-03](03-system-services.md)) |

## 6. Targets

### 6.1 QEMU `virt`

| Device | Driver | BSD reference |
|---|---|---|
| ns16550a UART | `uart16550` | FreeBSD `dev/uart/uart_dev_ns8250.c` |
| virtio-mmio transport, virtio-pci transport | `virtio` library (transport + virtqueue) | FreeBSD `dev/virtio/{mmio,pci,virtqueue.c}` |
| virtio-blk | `virtio_block` (block class) | FreeBSD `dev/virtio/block` |
| virtio-net | `virtio_net` (network class) | FreeBSD `dev/virtio/network` |
| virtio-gpu (2D) | `virtio_gpu` (display class) | FreeBSD `dev/virtio/gpu` |
| virtio-input | `virtio_input` (input class) | Virtio 1.2 specification |
| virtio-sound | `virtio_sound` (audio class) | Virtio 1.2 specification |
| goldfish RTC | `goldfish_rtc` (time only) | FreeBSD `dev/goldfish/goldfish_rtc.c` |
| virtio-rng, virtio-console | `virtio_rng`, `virtio_console` | FreeBSD `dev/virtio/{random,console}` |
| PCIe generic ECAM host | bus manager | FreeBSD `dev/pci/pci_host_generic*.c` |
| xHCI (`qemu-xhci`), USB HID, mass storage | `xhci` + class libraries | FreeBSD `dev/usb/controller/xhci.c`, `generic_xhci*.c` |
| RISC-V IOMMU (`riscv-iommu-pci`) | Kernel, later ([HLD-02](02-kernel.md)) | FreeBSD `riscv/iommu/` (BSD-2-Clause) |
| PLIC, APLIC/IMSIC, ACLINT | Kernel (Crucible-RV64) | — |

The virtio set is the first driver work (Phase P2): it gives block, network, display,
input and sound behind one transport, and exercises the whole driver model.

### 6.2 Orange Pi RV2 (K1)

Order follows the K1 spec's bring-up order (README): 01, 02, 11, 04, 06, 03, 05, 10,
15, 13, 14, 08, 07, 09, 16, 17, 18, then 20–24 for the desktop.

| Spec § | Block | Driver | Permissive source first |
|---|---|---|---|
| 01 | Clocks and resets (MPMU, APBC, APMU) | `k1_ccu` supply provider | FreeBSD `dev/clk/spacemit/k1_{clk,pll,apmu}.c` (BSD); devicetree clock/reset headers (GPL-2.0 OR BSD-2) |
| 02 | Pin controller, GPIO | `k1_pinctrl`, `k1_gpio` | Spec; devicetree `k1-pinctrl.dtsi` (GPL-2.0 OR MIT) |
| 11 | UART (16550 + extensions) | `uart16550` with a K1 quirk table | FreeBSD ns8250 |
| 04 | I2C (TWSI) | `k1_twsi` | Spec; FreeBSD `dev/iicbus/controller/twsi/` (Marvell TWSI family, *check fit*) |
| 06 | EMAC + YT8531 PHY | `k1_emac` (network class), MDIO, PHY library | Spec (SpacemiT-specific MAC); FreeBSD `dev/mii/` for PHY handling |
| 03 | SD/MMC (SDHCI deltas) | `sdhci` + K1 glue, MMC/SD stack | FreeBSD `dev/sdhci/sdhci.c`, `sdhci_fdt_spacemit.c` (BSD-2-Clause), `dev/mmc/` |
| 05, 16 | P1 PMIC: regulators, RTC, power off, power key, ADC | `p1_pmic` (supply provider, RTC, input) | Spec |
| 10 | Watchdog reset | `k1_wdt`; it resets the board, since the firmware's reset hangs there. Its node is added to KaOS's copy of the devicetree (LLD-05.8 §4.11) | Spec |
| 15 | QSPI + SPI-NOR, PDMA | `k1_qspi`, `k1_pdma` | Spec; FreeBSD `dev/flash/` for SPI-NOR commands |
| 13, 14 | Thermal sensor, CPU DVFS | `k1_thermal`; DVFS as a supply | Spec |
| 08 | USB 3 (DWC3 in host mode) + hub power | `xhci` with DWC3 glue | FreeBSD `dev/usb/controller/dwc3/`, `xhci.c` |
| 07 | USB 2 PHY + ChipIdea EHCI hosts | `ehci` with K1 glue | FreeBSD `dev/usb/controller/ehci.c`, `generic_ehci_fdt.c` |
| 09 | PCIe (DesignWare) + MSI + PHYs | `dw_pcie` host bridge driver, then the PCIe bus manager | FreeBSD `dev/pci/pci_dw.c` |
| 17 | Wi-Fi/BT module power sequencing | Later | Spec |
| 18 | RNG | `k1_rng`, not credited as entropy | Spec |
| 12, 20–24 | Power domains, HDMI display, GPU glue, audio, VPU, V2D | Desktop phase P3–P4 | Spec; PowerVR kernel driver (dual MIT/GPL) for the GPU core |

K1 facts that shape the design: **no IOMMU**; **DMA non-coherent** on every bus; USB and
other `storage-bus` masters reach only the first 2 GiB of bus space, EMAC the first
4 GiB; RAM above those limits needs the contiguous pool (Athanor 04 §2). *Board check:*
the exact `dma-ranges` offset between bus and CPU addresses on the RV2's devicetree.

### 6.3 BPI-SM10 (K3)

Order follows the K3 spec's bring-up order: 01, 02, 03, 06, 04, 07, 08, 17, 13, 19, 14.

| Spec § | Block | Driver | Permissive source first |
|---|---|---|---|
| 01 | Clocks/resets (APBS PLLs, MPMU, APBC, APMU, DCIU) | `k3_ccu` provider; APMU via firmware trap path | SpacemiT edk2-platforms (BSD-2-Clause-Patent) |
| 02 | Pinctrl, GPIO | `k3_pinctrl`, `k3_gpio` | edk2-platforms |
| 03 | SDHCI | `sdhci` + K3 glue | FreeBSD sdhci; edk2-platforms |
| 06 | Ethernet (DW EQoS) + RTL8211F | `eqos` | FreeBSD `dev/eqos/` (`if_eqos*.c`); edk2-platforms except the excluded `GenphyDxeUtil.c` |
| 04 | I2C | shared TWSI driver | |
| 07, 08 | USB PHYs, DWC3 | `xhci` + DWC3 glue | FreeBSD dwc3, xhci |
| 17 | UFS | `ufshci` (block class) | FreeBSD `dev/ufshci/`; excluded: edk2 `UfsHcDxe` |
| 13 | PCIe Gen3 | `dw_pcie` + K3 glue; IOMMU bypass bits per port (spec 13 §13.7) | FreeBSD `pci_dw.c` |
| 19 | Reset, watchdog, RTC, power key via RPMI | `rpmi` client over SBI MPXY | RISC-V RPMI and SBI MPXY specifications; SpacemiT OpenSBI and ESOS (BSD-2, Apache-2.0) |
| 14, 20 | Power domains, CPU DVFS | Providers | Spec |
| 16, 22 | Display (DP), GPU | Desktop phase | Spec; mainline PowerVR driver (dual MIT/GPL) |
| — | RISC-V IOMMU | Kernel, when Translated streams are built | RISC-V IOMMU specification; FreeBSD `riscv/iommu/` |

K3 facts that shape the design: interrupts only through the APLIC in **MSI mode** to the
IMSIC (the kernel's job, [HLD-01](01-boot-and-platform.md)); all DMA non-coherent; an
IOMMU exists but the vendor devicetree attaches no masters, so streams start Direct;
some PCIe ports have an IOMMU bypass bit that must be set while the IOMMU is off (spec
13). The A100 harts stay off (KD-19).

## 7. Testing

| Level | What |
|---|---|
| **Host** | `libdriver` against a **model platform**: model MMIO (register files with scripted behaviour), model lines, a model stream that checks reach and records cache maintenance. Each driver's state machine runs against a model device (virtio devices first, since the virtio spec defines them fully). The device_manager's graph, matching and probe-ordering logic run on devicetree blobs of QEMU `virt`, the RV2 and the SM10. Protocol encoders and decoders are fuzzed |
| **Host, cache model** | A test fails if a driver reads a DMA range the device wrote without `sync_for_cpu`, or rings a doorbell before `sync_for_device` and `dma_fence` |
| **QEMU** | The virtio set, ns16550, xHCI with USB HID and storage, PCIe enumeration, IOMMU (riscv-iommu-pci) once built. Fault injection: kill a driver mid-transfer, check restart, client recovery and quarantine accounting |
| **Board** | Each K1/K3 block in bring-up order, with a scripted check per spec section (a clock rate read back, an SD card read, a ping). S6-style kill-during-DMA test on the RV2's SD and EMAC |

## 8. Decisions

| # | Decision | Alternatives | Why |
|---|---|---|---|
| **HLD-05-D1** | **One device_manager holds the root lease and contains the devicetree and PCIe bus managers** | A separate server per bus | One place computes the dependency graph and divides the lease; buses are small |
| **HLD-05-D2** | **One domain per driver instance by default; per family when hardware state is shared** | One domain for all drivers; one per device always | Isolation per device, without forcing artificial splits (PMIC, shared PHYs) |
| **HLD-05-D3** | **USB lives in the host controller driver's domain** (bus manager and class drivers as libraries), with a USB protocol for user-space class drivers that a manifest permits | A separate USB server | USB class drivers share the controller's DMA and transfer scheduling; crossing a domain per transfer would cost a call each |
| **HLD-05-D4** | **Probe order from the dependency graph**, waiting rather than failing | Devicetree order with retries (deferred probe) | Deterministic, no retry loops, a clear report of what never appeared |
| **HLD-05-D5** | **Cache maintenance in libdriver, from the stream's coherence**, with a checking model in host tests | Every driver does its own | Charter risk 3; drivers stay unchanged between coherent QEMU and non-coherent boards |
| **HLD-05-D6** | **Typed class protocols, plus a generic hook protocol for `/dev`** | Only `ioctl`-style control | Kits and servers get stable interfaces; BeOS-style paths still work |
| **HLD-05-D7** | **Supply providers are ordinary drivers**; the device_manager holds the `Supply` objects, from P3.display on | Clocks in the kernel; clocks in the device_manager | Keeps SoC knowledge out of the kernel (`K.46`) and out of the manager |
| **HLD-05-D8** | **Restart limit: 3 restarts in 60 s**, then disable and report | Unlimited restarts | A driver that crashes on attach would otherwise loop |
| **HLD-05-D9** | **virtio first**, then the K1 in spec order, then the K3 | Board first | C-7; virtio covers every device class behind one transport |

## 9. LLDs needed

| LLD | Must settle |
|---|---|
| LLD-05.1 device_manager | Graph structures, matching rules, probe state machine, supervisor, quarantine proof flow, namespace protocol |
| LLD-05.2 libdriver | `Platform` concept, MMIO register DSL, DMA buffer and pool API, cache-maintenance rules, host model |
| LLD-05.3 Driver manifest | Text, the boot image's table, match keys, needs |
| LLD-05.4 Generic device protocol | Message layouts for open/read/write/control/select |
| LLD-05.5 Block protocol (also LLD-06.1) | Request ring layout, ordering and flush semantics, error reporting |
| LLD-05.6 Network device protocol | Also LLD-09.3 ([HLD-09](09-networking.md) §9) |
| LLD-05.7 Input, audio, display protocols | Shared with HLD-07 and HLD-08 |
| LLD-05.8 Providers, and the K1's clocks and supplies | The provider protocol; K1 specs 01, 02, 04, 05, 10 mapped to it |
| LLD-05.9 PCIe bus manager | BAR allocation, bridge windows, MSI/MSI-X allocation, hotplug (later) |
| LLD-05.10 USB stack | xHCI/EHCI drivers, enumeration, class library interfaces |

## 10. Open questions

| # | Question |
|---|---|
| Q-05.1 | Can user mode run `Zicbom` instructions on the K1 and K3 (does the kernel set `senvcfg.CBCFE`/`CBIE` per domain), or must each batch call the kernel? Depends on how firmware sets `menvcfg` (*board check*) |
| Q-05.2 | Is `Svpbmt`'s `NC` attribute honoured for descriptor rings on the K1, or is cached memory with explicit maintenance faster there? Measure |
| Q-05.3 | **Answered** (2026-12-23, LLD-05.8 §4.8): one driver. Should the K1's GPIO block (128 lines, one interrupt) be one driver domain that every GPIO consumer calls, or a library in each consumer? Latency of card-detect and PHY reset decides |
| Q-05.4 | How does the user approve a newly trusted (Direct) driver — once per driver, per device, or never asked on a fixed board? [HLD-03](03-system-services.md) policy |
| Q-05.5 | Does the K3's RISC-V IOMMU work with the vendor firmware's settings, and which PCIe ports sit behind it (K3 spec 13 open question)? |
| Q-05.6 | A user-space USB class driver per Haiku's `BUSBDevice`: worth the protocol in P4, or later? |

## 11. References

- Athanor design, 02 §7 (device rings), 04 §2 and §5 (contiguous and attribute pools), 05 (hardware, supply, lease, stream, quarantine), 09 S6 and S8.
- SpacemiT K1 and K3 functional specifications, `../chinese-wall/specs/spacemit-k1/`, `spacemit-k3/`.
- Be Inc., *The Be Book*, "Device Drivers" chapter (driver hooks and `publish_devices`).
- OASIS, *Virtual I/O Device (VIRTIO) Version 1.2*.
- RISC-V International: *RISC-V IOMMU Architecture Specification*; *Advanced Interrupt Architecture*; `Zicbom` (CMO) extension specification; *RPMI* and the SBI MPXY extension.
- FreeBSD source: `sys/dev/virtio`, `sys/dev/sdhci`, `sys/dev/usb/controller`, `sys/dev/pci/pci_dw.c`, `sys/dev/clk/spacemit`, `sys/riscv/iommu` (BSD-licensed; check each file's SPDX line before use).
- Devicetree Specification (devicetree.org), and the `dma-ranges`, `dma-coherent` bindings.
