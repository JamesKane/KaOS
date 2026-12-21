// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The devicetree writer (LLD-01.8 §4.7): a flattened devicetree, version 17, for a Crucible-Host
// machine description, which the real reader (LLD-01.6) parses at the host's boot.
#pragma once

#include <cstdint>
#include <vector>

#include <crucible/host/config.hpp>

namespace kaos::test {

// /memory per bank, /reserved-memory (no-map children), /cpus with riscv,isa-extensions,
// mmu-type, the CMO block sizes and the timebase, the interrupt controller (PLIC, or IMSIC and
// an MSI-mode APLIC), the UART and /chosen/stdout-path. Hart ids are Config::hartid(core).
std::vector<std::uint8_t> write_fdt(const kaos::crucible::host::Config& c);

}  // namespace kaos::test
