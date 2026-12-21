<!-- SPDX-License-Identifier: BSD-2-Clause -->
# High-level designs

One HLD per subsystem. Each implements the charter's goals and the architecture's
decisions ([01](../01-architecture.md) §10) and says which LLDs it needs.

| HLD | Subject | Status |
|---|---|---|
| [01](01-boot-and-platform.md) | Boot and platform: firmware, boot protocol, Crucible-RV64, QEMU, K1, K3 | Accepted |
| [02](02-kernel.md) | Kernel: Athanor in C++, departures, the RV64 ABI | Accepted |
| [03](03-system-services.md) | Processes, security and system services: init, registrar, launch, authority | Accepted |
| [04](04-messaging.md) | Messaging and the Application Kit: `BMessage`, loopers, connections, scripting | Accepted (version 2) |
| [05](05-drivers.md) | Drivers and devices: device manager, driver library, buses, power, device plan | Accepted |
| [06](06-storage.md) | Storage: VFS, KFS, attributes, indexes, queries, Storage Kit | Accepted (version 2) |
| [07](07-graphics.md) | Graphics, windows and input: app_server, Interface Kit, fonts, input_server | Accepted (version 3) |
| [08](08-media.md) | Media: media_server, Media Kit, audio | Accepted |
| [09](09-networking.md) | Networking: net_server, sockets, Network Kit | Accepted |
| [10](10-posix-and-toolchain.md) | POSIX subset and the toolchain port | Accepted |
| [11](11-api-and-kits.md) | API, ABI and the kits: the BeBook map, C++ policy | Accepted (version 2) |
| [12](12-build-and-test.md) | Build and test: CMake, host tests, QEMU, boards, checks | Accepted |

## Template

Every HLD has these sections, in this order. A section that does not apply says so in
one line.

1. **Scope.** What is in, what is out, and which HLD owns the rest.
2. **Requirements.** Numbered `R-NN.n`, each traced to a goal (`G-n`), constraint
   (`C-n`) or decision (`KD-n`).
3. **BeOS, and what changes.** What the BeBook describes, what is kept, what is
   replaced and why (Charter §5.3), with the research cited.
4. **Design.** Components, their responsibilities, data flow, threads, state.
5. **Interfaces.** What other subsystems call, and what this one calls.
6. **Targets.** What differs on QEMU, the K1 and the K3.
7. **Testing.** What is tested on the host, in QEMU and on a board.
8. **Decisions.** `HLD-NN-Dn`, each with alternatives and the reason.
9. **LLDs needed.** Each with what it must settle.
10. **Open questions.** `Q-NN.n`.
11. **References.**
