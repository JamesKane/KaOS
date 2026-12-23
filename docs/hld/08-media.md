<!-- SPDX-License-Identifier: BSD-2-Clause -->
# HLD-08 — Media

> **Status:** Accepted (2026-12-21); §4.7 follows LLD-03.6 since 2026-12-23. **Implements:** G-1, G-4, KD-7, KD-8, KD-15, KD-16,
> KD-17. **Depends on:** [01-architecture](../01-architecture.md),
> [HLD-02](02-kernel.md) (sealed memory, timelines, doorbells, `Deadline` contexts),
> [HLD-03](03-system-services.md) (manifests, scheduling rights),
> [HLD-04](04-messaging.md) (loopers), [HLD-05](05-drivers.md) (audio drivers),
> [HLD-07](07-graphics.md) (video sub-surfaces).

## 1. Scope

**In:** the `media_server` and `media_addon_server`, the Media Kit (nodes, buffers, time
sources, the roster, add-ons, parameters), the audio path from application to hardware,
the mixer, resampling, clocks, the audio driver interface, MIDI, codecs and
`BMediaFile`/`BMediaTrack`, the video playback path to the app_server, and the simple APIs
(`BSoundPlayer`, `BSound`, `BGameSound`'s successor).

**Out:** display and composition ([HLD-07](07-graphics.md)); the driver framework, leases
and supplies ([HLD-05](05-drivers.md)); the kernel's deadline scheduler ([HLD-02](02-kernel.md));
the Translation Kit's still images ([HLD-11](11-api-and-kits.md)); cameras (later, with the
K1's and K3's camera pipelines, which their specs leave to Tier C).

## 2. Requirements

| # | Requirement | Traces to |
|---|---|---|
| R-08.1 | The Media Kit's model is kept: nodes, buffers, format negotiation, time sources, latency, run modes, parameter webs, add-ons | G-1 |
| R-08.2 | Audio plays with a **5 ms period** (240 frames at 48 kHz) and no underrun while all cores compile | G-4, 01 §9 |
| R-08.3 | A crashing node (an application, a third-party add-on, a codec) never stops another application's audio or the system mixer | KD-8, G-4 |
| R-08.4 | Buffers move between domains without copies, as sealed shared memory, with completion fences | KD-7, Athanor `K.51` |
| R-08.5 | An application captures audio (microphone, other programs' output) only with a capability | KD-8 |
| R-08.6 | Real-time scheduling is granted, not taken: only holders of a scheduling right get `Deadline` contexts | 01 §4.2 |
| R-08.7 | Clocks of different devices are reconciled without audible drift or glitches | G-4 |
| R-08.8 | Codecs are permissively licensed (KD-17), and untrusted media is parsed in a confined domain | KD-8, KD-17 |
| R-08.9 | Video frames are presented at their timestamps, synchronised to the audio clock | G-1 |
| R-08.10 | The media server, its graph and its nodes run and are tested on the host with simulated devices | G-7, KD-16 |

## 3. BeOS, and what changes

### 3.1 What BeOS did

The BeOS Media Kit (R4, 1998) is a graph of **nodes** (`BMediaNode`) living in
applications, in the `media_addon_server` (nodes from add-ons, `BMediaAddOn`) or in the
`media_server` (the system mixer, time sources). A producer (`BBufferProducer`) and a
consumer (`BBufferConsumer`) negotiate a `media_format`, then the producer sends
**`BBuffer`s** (slices of shared areas owned by a `BBufferGroup`) with a **performance
time** stamp. Each node runs its own thread, usually a `BMediaEventLooper` that sleeps
until each event's time minus its latency. **Latency** is explicit: a producer asks its
consumers for downstream latency, adds its own, and starts that early. A **run mode**
(`B_OFFLINE`, `B_DECREASE_PRECISION`, `B_INCREASE_LATENCY`, `B_DROP_DATA`,
`B_RECORDING`) says what to do when late. **Time sources** (`BTimeSource`) map
performance time to real time, normally driven by the sound card. `BMediaRoster` connects
nodes; `BParameterWeb` describes controls; `BMediaFile`/`BMediaTrack` read and write files
through codec add-ons; `BSoundPlayer` hides all of it behind a buffer callback.

### 3.2 Kept

| Kept | Why |
|---|---|
| The node graph, `media_format` negotiation, `BMediaRoster`, `BParameterWeb`, `BControllable` | Clear, general, and close to what PipeWire rebuilt twenty years later |
| Explicit latency, performance time, time sources, run modes | Correct ideas; the base of A/V synchronisation |
| `BMediaEventLooper`-style timed nodes for files, video and offline work | Fits non-real-time media well |
| `BMediaFile`, `BMediaTrack`, `BMediaFormats`, encoder and decoder add-ons | API familiarity |
| `BSoundPlayer`, `BSound`, the simple game sound API | Most programs need only these |
| The media_server / media_addon_server split | The right instinct; KaOS takes it further (§4.6) |

### 3.3 Replaced

| BeOS | KaOS | Rule (Charter §5.3) and source |
|---|---|---|
| Every node wakes itself on its own timer, so a chain of N nodes is N independently scheduled wakeups racing a deadline | **Live audio runs in driver-paced cycles**: the output device's period wakes the graph, which processes its nodes in dependency order within one period | Rule 3 and 4. JACK (Davis) and PipeWire (Taymans) both drive the graph from the device; CoreAudio's HAL calls the IO procedure from the device's clock. Haiku's experience with per-node timing is of hard-to-reproduce glitches |
| Buffers in areas anyone could clone by id, announced over ports | **Sealed `Memory` pools** shared by capability, announced on rings, completed by **timeline** values | Rule 1; Athanor 02, 03 §3 |
| Add-on nodes from many vendors in one `media_addon_server`; one crash takes them all | **One host domain per add-on**, restarted on its own | Rule 1 and 3 |
| Real-time priority for anyone who asks (`B_REAL_TIME_PRIORITY`) | **`Deadline` contexts** (Athanor 06 §5) for those granted the right; others get larger buffers | Rule 1 |
| Formats chosen per node, conversions where needed | **float32 interleaved internally**, converted only at the device and file edges | Rule 2; PipeWire, CoreAudio |
| Time source drift handled by each node | One **delay-locked loop** per device clock, in the media_server (Adriaensen, "Using a DLL to filter time", 2005) | Rule 4 |
| Codecs of the 1990s, some proprietary | Royalty-free, permissively licensed codecs (§4.9) | KD-17 |

**Answer to Q-6.** The Media Kit's *API* survives nearly whole. Its *execution model*
splits in two: **cycle mode** for live audio (§4.3) and **timed mode**, the BeOS model, for
files, video and offline rendering (§4.4). A BeOS-style `BBufferProducer`/`BBufferConsumer`
node keeps working in a live graph through an adapter that costs it one period of latency
(§4.3). New audio nodes implement one `Process()` hook and get cycle mode for free.

## 4. Design

### 4.1 Components

```
 application domain               media_server domain                 audio driver domain
 ┌─────────────────────┐          ┌──────────────────────────┐        ┌──────────────────┐
 │ BSoundPlayer /       │═ ring ══►│ graph: roster, formats,  │        │ DMA cyclic buffer│
 │ BMediaNode (client)  │◄═ wake ══│ latency, links           │═══════►│ position record  │
 │ cycle thread (DL)    │          │ cycle driver thread (DL) │◄─ sig ─│ period Line/IRQ  │
 └─────────────────────┘          │ system mixer, resampler  │        └──────────────────┘
                                  │ clock DLLs, xrun counts  │
 add-on host domain (one/add-on)  └──────────────────────────┘
 ┌─────────────────────┐                    ▲
 │ BMediaAddOn nodes    │═══ ring ══════════╝      codec host domains (decoders, demuxers)
 └─────────────────────┘
```

| Component | Domain | Job |
|---|---|---|
| `media_server` | own | The roster, the graph, format and latency negotiation, the system mixer, clocks, cycle driving, device nodes for each audio driver |
| Add-on hosts (successor of `media_addon_server`) | one per add-on | Run `BMediaAddOn` nodes; started on demand by the media_server, restarted on a crash |
| Codec hosts | one per open media file or decoder instance | Demux and decode untrusted data (R-08.8) |
| Audio drivers | own ([HLD-05](05-drivers.md)) | A cyclic DMA buffer, a position record, a period signal |
| `libmedia` | in applications | The Media Kit API, client-side nodes, the cycle runtime |

### 4.2 Buffers

- A **buffer pool** is one sealed `Memory` (Athanor `K.51`) cut into equal buffers. Its
  creator (usually the producer, or the media_server for the mixer) shares read-only or
  read-write handles with the parties of one connection only, never by id (R-08.4).
  `BBufferGroup` is the kit's view of a pool; `BBuffer` is (pool, index, size, header).
- A connection carries **buffer descriptors** on a ring: pool, index, frames, performance
  time, flags. Bytes never cross the ring.
- **Ownership** follows the BeOS rule: a buffer belongs to the consumer from send until it
  calls `Recycle()`, which is a descriptor back on the return ring.
- **Fences.** In timed mode a descriptor may carry a timeline value that must be reached
  before its contents are valid (a hardware decoder, a GPU filter). In cycle mode the cycle
  itself orders writer before reader and no fence is needed.
- **Formats.** Audio inside the graph is **float32, interleaved**, at the graph's rate.
  Other formats (`int16`, `int32`, 24-bit packed) appear only at device nodes and in file
  nodes, which convert. `media_raw_audio_format` keeps its fields.

### 4.3 Cycle mode: the live audio graph

The **graph clock** of a live graph is its output device (or, for a capture-only graph,
its input device). One period of that device is one **cycle**.

```
period signal from the driver (DMA descriptor end, or position crossing a period)
  └─► media_server cycle driver thread (Deadline context, period = device period)
        read the device position record, update the clock DLL
        for each node in topological order:
            if the node is local: call its Process(cycle)
            else: ring its doorbell; it runs Process() in its own domain and rings back
        write the mixer's output into the DMA buffer ahead of the hardware position
        clean the written lines to memory (non-coherent DMA), or write through a WC mapping
```

- **The cycle record.** Each node in another domain shares a small sealed page with the
  media_server: its activation state, the cycle number, the frames to produce, the
  performance time and the deadline. It is written by one side per field (Athanor `R.1`).
  This is PipeWire's activation-record idea on Athanor's ring discipline.
- **Waking a remote node** is a doorbell raise and its completion another; a cross-domain
  wake budget of 2 µs (01 §9) means even ten remote nodes cost a small part of a 5 ms
  period. Independent branches of the graph run in parallel on different cores; a node
  waits only for its inputs' completion counts.
- **A node that misses** its part of the cycle is skipped for that cycle: its inputs to the
  mixer are treated as silence, its miss is counted and raised on its `Signal`, and the
  graph does not wait (R-08.3). Three misses in a row disconnect it, with a notice to its
  owner.
- **Adapter for BeOS nodes.** A `BBufferProducer`/`BBufferConsumer` node that does not
  implement `Process()` is wrapped: the adapter queues its buffers and feeds the cycle one
  period later. Its reported latency rises by one period, which the latency negotiation
  sees, so timing stays correct.

### 4.4 Timed mode: files, video and offline work

Nodes that are not in a live audio graph keep the BeOS model: a `BMediaEventLooper` thread
per node, events sorted by performance time, latency negotiated with `GetLatency()` and
`LatencyChanged()`, run modes honoured. Offline rendering (`B_OFFLINE`) runs as fast as the
CPU allows, with no clock. Video producers and file readers run in timed mode and feed live
graphs through a buffer queue at the boundary.

### 4.5 Time

| Concept | KaOS |
|---|---|
| System time | The kernel's monotonic nanoseconds; `system_time()` stays microseconds (KD-15); the kit adds `system_time_nsecs()` |
| Device clock | Each audio device's frame counter, read from its position record |
| Clock model | A **delay-locked loop** per device fits (system time, frame position) pairs taken at each period, giving rate and phase with jitter filtered out |
| `BTimeSource` | The DLL of the graph's master device, or the system clock for graphs with no device. `Now()`, `PerformanceTimeFor()`, `RealTimeFor()` keep their meaning |
| Slave devices | A device on another clock (a USB microphone, HDMI or DP audio) joins the graph through an **adaptive resampler** whose ratio is steered by the difference of the two DLLs, keeping its buffer half full |

Resampling uses the **SpeexDSP** resampler (BSD-3-Clause) at quality 4–6 for live paths and
quality 10 for offline conversion, with RVV kernels added for the inner loop (HLD-08-D6).

### 4.6 Isolation and failure

| Failure | Effect | Recovery |
|---|---|---|
| An application's node crashes | Its doorbell's last-ringer notice (`PEER_GONE`) and its badge's `BADGE_GONE` reach the media_server; the node is removed at the next cycle; its mixer input goes silent | Nothing else changes |
| An add-on host crashes | Its nodes are removed; connected applications get `B_NODE_FAILED` (a new notification) | The media_server restarts the host on the next request for its nodes |
| A codec host crashes | The `BMediaTrack` read fails with an error | The application decides; nothing else is affected |
| The media_server crashes | Audio stops; drivers stop their DMA when the media_server's session ends (they hold silence) | `init` restarts it; the kit reconnects `BSoundPlayer`s and re-creates their nodes; long-lived graphs made by applications are rebuilt by them on `B_MEDIA_SERVER_STARTED` |
| A driver crashes | The device node reports `B_NODE_FAILED`; the mixer moves streams to the default device | The device manager restarts the driver ([HLD-05](05-drivers.md)) |

### 4.7 Scheduling

- The **cycle driver thread** and each **cycle thread** of a live node run on a **`Deadline`
  context** (Athanor 06 §5): period = device period, budget measured at connection time from
  the node's declared cost plus a margin, admitted to one core under the 85 % cap.
- **Who may have one** (R-08.6): the media_server holds the **real-time scheduling right**
  from `init`. An application gets a `Deadline` context for its own nodes only if its
  manifest asks for real-time audio and the registrar's policy grants it
  ([HLD-03](03-system-services.md)). The media_server creates the context in the client's
  name, so admission is checked in one place.
- **An application without the right** still plays audio: its `BSoundPlayer` runs on a
  `Fixed` context at priority 99, below the real-time band ([LLD-03.6](../lld/03.6-priorities.md) §4.4), and the media_server gives it a ring
  **four periods deep** (20 ms at the default period) between it and the mixer, so it may be
  late by up to three periods without a gap.
- **Misses** are counted per node and per graph and raised on a `Signal`; the Media
  preferences show them.
- Until `Deadline` contexts are built (Athanor: not yet built), cycle threads use `Fixed`
  contexts at the top of the real-time band; R-08.2 is then a target, not a promise.

### 4.8 The audio driver interface

A driver ([HLD-05](05-drivers.md)) exposes each PCM stream to the media_server as:

| Part | Form |
|---|---|
| Discovery | Endpoint calls: formats, rates, channel maps, period sizes, buffer sizes, latency of the converter, jack and hot-plug state |
| Cyclic buffer | A `Memory` attached to the device's `Stream`, shared with the media_server, mapped by it read-write (playback) or read-only (capture). The media_server writes and reads samples **directly**: no copy through the driver (the CoreAudio HAL and ALSA "mmap" model) |
| Position record | A sealed page written only by the driver: hardware frame position, the system time it was read at (from the period interrupt's `Line` timestamp), a sequence word (the `K.60` read protocol) |
| Period signal | A `Signal` bit (later a `Doorbell`) raised once per period from the driver's interrupt handler thread |
| Control | Start, stop, prepare, set format, volume and mute where the hardware has them, jack events |

- **Coherence.** Both boards' DMA is not coherent. The cyclic buffer is mapped
  **write-combining** where the platform has `Svpbmt` (both boards do), so writes reach memory
  without cache maintenance; otherwise the media_server cleans each written range with
  user-mode `Zicbom` if the kernel enables it, or a call per period (Athanor `R.11`).
- **Position** comes from the hardware where it has a readable position (HDA's `LPIB`,
  virtio-sound's period notifications), and from period-end interrupts otherwise.
- **Write-ahead.** The mixer writes at most one period plus a safety margin (default ¼
  period) ahead of the hardware position, so total output latency is about 1.25 periods
  plus the converter's latency.

### 4.9 Codecs and files

`BMediaFile`, `BMediaTrack` and `BMediaFormats` keep their API. Readers (demuxers), decoders,
writers and encoders are add-ons that run in **codec host** domains holding only the file's
read capability and a buffer pool (R-08.8).

| Format | Library | Licence | Notes |
|---|---|---|---|
| Opus | libopus | BSD-3-Clause | Royalty-free |
| Vorbis, Ogg | libvorbis, libogg | BSD-3-Clause | |
| FLAC | libFLAC | BSD-3-Clause (the library) | The command-line tools are GPL; not used |
| MP3 (decode) | minimp3 or dr_mp3 | CC0 / public domain or MIT-0 | Patents expired (2017) |
| WAV, AIFF, CAF | KaOS | BSD-2-Clause | |
| AV1 (decode) | dav1d | BSD-2-Clause | |
| VP8, VP9 | libvpx | BSD-3-Clause | |
| Matroska, WebM | libwebm or KaOS | BSD-3-Clause | |
| MP4 (demux) | KaOS, or a CC0 single-file demuxer | — | Container only |
| AAC, H.264, H.265 | **Not in the base system** | — | Patent licensing; an optional, separately distributed add-on may provide them. FDK-AAC's licence is not one KD-17 lists |

### 4.10 Video playback

```
file ─► codec host (demux, decode) ─► frames in a sealed pool (YUV 4:2:0 or RGB)
     ─► video node (timed mode) ─► app_server sub-surface COMMIT with target presentation time
                                   ◄── PRESENTED(actual vblank time)
```

- The **audio clock is the master**: the video node computes each frame's presentation time
  from the graph's `BTimeSource` and commits ahead by its latency. The app_server's
  `PRESENTED` reports let it correct, drop or repeat frames ([HLD-07](07-graphics.md) §4.10).
- Frames go to a hardware plane where the display accepts YUV, else the compositor converts.
- **Hardware decode** comes later: the K1's Linlon VPU (spec K1 §23, delta against the
  `linlon-vpu` set) and the K3's VPU (spec K3 §18). Both need vendor firmware; each decoder
  would be a driver with **slices** and timelines (Athanor 05 §7), producing frames in pools
  the media path already uses, fenced by the decoder's timeline.

### 4.11 MIDI

- The **Midi Kit 2** model of BeOS R5 is kept: `BMidiProducer`, `BMidiConsumer`,
  `BMidiLocalProducer`, `BMidiLocalConsumer`, `BMidiRoster`, endpoints published system-wide
  by the **midi_server** (a small server, or a part of the media_server; LLD decides).
  The original `BMidi` (R3) classes are dropped.
- Events flow on rings with performance-time stamps, like buffers.
- Devices: USB MIDI class through the USB stack ([HLD-05](05-drivers.md)).
- The General MIDI synthesiser (`BSynth`, `BMidiSynth`) is a node built on a permissively
  licensed SoundFont player (TinySoundFont, MIT); FluidSynth is LGPL and cannot be linked into a KaOS node (C-6); it may ship as a separate program under `ports/`.
- MIDI 2.0 Universal MIDI Packets are a later extension of the event format.

### 4.12 Security

- **Output** is open: any program with a media session may play.
- **Capture** of a hardware input needs the **microphone capability**; capture of the mixer's
  output or another program's node needs the **audio-capture capability**. Both are granted by
  the registrar by manifest and user policy (R-08.5). The media_server shows an indicator
  while capture is open.
- The roster shows a program only the nodes it created, the system's device and mixer nodes,
  and nodes others have shared with it.
- Codec hosts hold nothing but their input and output.

## 5. Interfaces

| Interface | Between | Form | LLD |
|---|---|---|---|
| Media session | application ↔ media_server | Endpoint calls through a badge: roster, connect, format, latency | LLD-M1 |
| Connection | node ↔ node | Buffer-descriptor ring pair, sealed pools, doorbells | LLD-M1 |
| Cycle record | media_server ↔ remote live node | Sealed page, doorbells | LLD-M2 |
| Audio driver | media_server ↔ driver | Calls; cyclic buffer, position record, period signal | LLD-M3 |
| Codec host | libmedia ↔ codec host | Calls; pools for compressed and decoded data | LLD-M4 |
| Video presentation | video node ↔ app_server | Sub-surface commit with target time ([HLD-07](07-graphics.md) LLD-G1) | LLD-G1 |

**From the kernel** ([HLD-02](02-kernel.md)): sealed `Memory`, `Doorbell`s with last-ringer
notice, timeline `Signal`s, `Deadline` contexts with miss signals, `Line` timestamps,
`WriteCombine` mappings. **From HLD-03:** the real-time, microphone and audio-capture rights.

## 6. Targets

| | QEMU `virt` | Orange Pi RV2 (K1) | BPI-SM10 (K3) |
|---|---|---|---|
| First audio device | **virtio-sound** (OASIS virtio 1.2 sound device; QEMU's `virtio-sound` device), written from the public specification | **I2S0 (SSPA0)** + **ES8323** codec on I2C2; data by PDMA requests 21/22; period interrupts from PDMA descriptor end (`ENDIRQEN`, SoC interrupt 72) | **None independent of firmware**: the only wired path is DP audio (RI2S3 + ADMA3), and its reliance on boot firmware is inferred |
| Second | Intel HDA (`intel-hda` + `hda-duplex`), with FreeBSD's `sys/dev/sound/pci/hda` (BSD) as the reference | HDMI audio: **depends on the RCPU firmware** (spec K1 §22.4.6: period progress arrives as RCPU messages); deferred until the RCPU is specified | DP audio via RI2S3/ADMA3, after the firmware question is settled (spec K3 §12.6) |
| Universal fallback | — | **USB Audio Class 1 and 2** through the USB stack | **USB Audio Class 1 and 2**: the practical first audio on the K3 |
| Clock | Host-paced, jittery | Codec MCLK from the SoC | DP sink clock or USB device clock |

The ES8323 is configured over I2C (spec K1 §22); the analog headphone output and microphone
input on the RV2 also give the board loopback test (§7).

## 7. Testing

| Level | What |
|---|---|
| **Host** | The media_server and libmedia on libsys-host (KD-16) with a **null device** whose clock is simulated (rate offset, jitter, stalls); graph tests: format negotiation, latency sums, topological order, the BeOS-node adapter's extra period; deterministic offline rendering compared bit-exact with reference files; DLL convergence and resampler ratio steering against simulated drift; crash tests: kill a node, an add-on host, a codec host mid-cycle, and check the mixer output stays continuous (R-08.3); fuzzing of every demuxer in its codec host |
| **QEMU** | virtio-sound playback and capture; xrun counters zero at idle; a stress run (all vCPUs compiling) reporting misses; QEMU timing is not trusted for R-08.2 |
| **Board** | **The 5 ms glitch test (R-08.2)**: the RV2's headphone output cabled to its microphone input; a 1 kHz sine played at a 5 ms period while the board builds LLVM on every core for an hour; the captured signal is checked for discontinuities and the xrun and miss counters for zero. A second run with an application `BSoundPlayer` without the real-time right checks the four-period fallback. On the K3, the same over a USB audio interface |
| **Spike SM-1** | Cycle mode across domains: one media_server and five client nodes in five domains, 5 ms period, on the RV2. Passes if the cycle's critical path (wake, process trivial nodes, complete) is under 25 % of the period at the 99.99th percentile under load. If it fails, live nodes from applications run on the media_server's side of a deeper ring and only the mixer runs in the cycle |

## 8. Decisions

| # | Decision | Alternatives | Why |
|---|---|---|---|
| **HLD-08-D1** | Keep the Media Kit API; split execution into **cycle mode** (live audio) and **timed mode** (BeOS's model) | Keep only timed mode; replace the API with a PipeWire-like one | Answers Q-6; §3.3 |
| **HLD-08-D2** | Buffers are sealed pools shared per connection by capability; descriptors on rings | Areas by id over ports | Rule 1; Athanor 02 |
| **HLD-08-D3** | One domain per add-on, one per codec instance | One shared add-on server | R-08.3, R-08.8 |
| **HLD-08-D4** | float32 interleaved inside the graph | Per-node native formats | One conversion at each edge; simpler mixer |
| **HLD-08-D5** | A DLL per device clock; adaptive resampling for devices not on the graph clock | Per-node drift handling; hard sync | Adriaensen 2005; JACK and PipeWire practice |
| **HLD-08-D6** | SpeexDSP's resampler | libsamplerate (BSD-2-Clause, better quality, slower); own | Fast enough for live paths, permissive; libsamplerate stays an option for offline |
| **HLD-08-D7** | `Deadline` contexts only by right; others get a four-period ring | Real-time for all | R-08.6 |
| **HLD-08-D8** | The media_server writes the driver's DMA buffer directly | Copy through the driver | Removes a hop and a period of latency; CoreAudio HAL model |
| **HLD-08-D9** | USB Audio Class as the portable board audio path; on-chip audio as each board's spec allows | On-chip only | The K3 has no firmware-independent on-chip path; the K1's HDMI audio depends on RCPU firmware |
| **HLD-08-D10** | No patent-encumbered codecs in the base system | Ship them | KD-17; licensing |
| **HLD-08-D11** | Midi Kit 2 kept, `BMidi` (R3) dropped | Keep both | Midi Kit 2 superseded it in BeOS R5 |

## 9. LLDs needed

| LLD | Must settle |
|---|---|
| LLD-M1 Media protocol | Session calls, roster records, connection setup, descriptor ring layout, pool sharing, notifications (`B_NODE_FAILED`, `B_MEDIA_SERVER_STARTED`) |
| LLD-M2 Cycle runtime | Cycle record layout, activation and completion counting, parallel branches, miss handling, the BeOS-node adapter |
| LLD-M3 Audio driver interface | Discovery records, position record, period signalling, buffer geometry, control calls, jack events; virtio-sound, ES8323 + I2S0 + PDMA, USB Audio Class drivers |
| LLD-M4 Codec hosting | Add-on interface for readers, decoders, writers, encoders; sniffing; the confinement of a codec host |
| LLD-M5 Clocks | The DLL's parameters, resampler steering, `BTimeSource` mapping, A/V sync rules |
| LLD-M6 MIDI | Endpoint protocol, event format, midi_server placement, USB MIDI |

## 10. Open questions

| # | Question | Settle by |
|---|---|---|
| Q-08.1 | Can a cross-domain cycle meet a 5 ms period on the RV2 under load, or must application nodes stay outside the cycle? | SM-1 |
| Q-08.2 | Can the K1's HDMI audio run without the RCPU firmware (spec K1 §22.4.6 open question)? | Specification of the RCPU (Tier C) |
| Q-08.3 | Does the K3's DP audio path need boot firmware to configure RI2S3 (spec K3 §12.6)? | Board read |
| Q-08.4 | How does the media_server measure a node's cost to set its `Deadline` budget: declared, measured over the first cycles, or both? | LLD-M2 |
| Q-08.5 | Is a separate midi_server worth a domain, or does MIDI live in the media_server? | LLD-M6 |
| Q-08.6 | Can the kernel enable user-mode `Zicbom` cache clean (through `senvcfg`) on both boards, so non-WC buffers need no call per period? | [HLD-01](01-boot-and-platform.md), [HLD-02](02-kernel.md) |
| Q-08.7 | Which optional add-on route, if any, will offer H.264 and AAC playback? | Owner |

## 11. References

- Be Inc., *The Be Book*: Media Kit (`BMediaNode`, `BBufferProducer`, `BBufferConsumer`,
  `BTimeSource`, `BMediaEventLooper`, `BMediaRoster`, `BMediaAddOn`, `BParameterWeb`,
  `BMediaFile`, `BMediaTrack`, `BSoundPlayer`) and Midi Kit (R5's Midi Kit 2).
- Haiku project: media_server, media_addon_server and Media Kit sources (MIT).
- P. Davis et al., JACK Audio Connection Kit (design documentation).
- W. Taymans, PipeWire (design documentation: graph, drivers and followers, activation records).
- Apple, Core Audio: the Audio Hardware Abstraction Layer and IO procedures.
- F. Adriaensen, "Using a DLL to filter time", Linux Audio Conference, 2005.
- OASIS, *Virtual I/O Device (VIRTIO) Version 1.2*: the sound device.
- Intel, *High Definition Audio Specification*; FreeBSD `sys/dev/sound/pci/hda` (BSD).
- libopus, libvorbis, libogg, libFLAC, dav1d, libvpx, libwebm, SpeexDSP, minimp3,
  TinySoundFont: their licences as listed in §4.9.
- Athanor draft 4: 02 (rings), 03 §3 (timelines), 05 §7 (slices), 06 §5 (deadlines),
  08 §3–4.
- SpacemiT specs: K1 §15 (PDMA), §22 (audio), §23 (VPU); K3 §12 (I2S and ADMA), §18 (VPU).
