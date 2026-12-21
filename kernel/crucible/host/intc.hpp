// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The interrupt controller model (LLD-01.8 §4.6). Wired lines with PLIC semantics (a level line
// stays pending while raised; a claimed line is not offered again until completed; an edge line
// latches one pending bit; masked lines are held, not lost) or AIA MSI-mode semantics (a level
// line's forwarding clears its pending bit; it is pending again only on a new assertion, or when
// unmask finds its input still raised). Routing is to one core.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "config.hpp"

namespace kaos::crucible::host {

class IntcModel {
public:
    void configure(Intc kind, std::uint32_t sources, std::uint32_t cores);

    // The test's side.
    void raise_wired(std::uint32_t line, bool level);
    void lower_wired(std::uint32_t line);
    void raise_msi(std::uint32_t identity, std::uint32_t core);   // Aia only

    // Crucible's side.
    void mask(std::uint32_t line);
    void unmask(std::uint32_t line);
    void route(std::uint32_t line, std::uint32_t core);
    std::optional<std::uint32_t> claim(std::uint32_t core);
    void complete(std::uint32_t core, std::uint32_t line);

    bool deliverable(std::uint32_t core) const;   // something this core could claim
    void core_started(std::uint32_t core);
    // §4.6's checks: claimed and never completed, unmasked twice, completed unclaimed, routed to a
    // core not started.
    std::vector<std::string> check() const;
    const std::vector<std::string>& errors() const { return errors_; }

private:
    struct Line {
        bool level = false, input = false, pending = false, masked = true, claimed = false;
        std::uint32_t core = 0, claimed_by = 0;
    };
    bool offer(const Line& l, std::uint32_t core) const;
    void error(const char* fmt, std::uint32_t a, std::uint32_t b = 0);

    Intc kind_ = Intc::plic;
    std::vector<Line> lines_;
    std::vector<std::vector<std::uint32_t>> msis_;   // pending MSI identities per core (Aia)
    std::vector<bool> started_;
    std::vector<std::string> errors_;
};

}  // namespace kaos::crucible::host
