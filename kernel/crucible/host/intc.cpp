// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "intc.hpp"

#include <cstdio>

namespace kaos::crucible::host {

void IntcModel::configure(Intc kind, std::uint32_t sources, std::uint32_t cores)
{
    kind_ = kind;
    lines_.assign(sources + 1, Line{});   // line 0 is never a source
    msis_.assign(cores, {});
    started_.assign(cores, false);
    errors_.clear();
}

void IntcModel::error(const char* fmt, std::uint32_t a, std::uint32_t b)
{
    char s[160];
    std::snprintf(s, sizeof s, fmt, a, b);
    errors_.push_back(s);
}

void IntcModel::raise_wired(std::uint32_t line, bool level)
{
    if (line == 0 || line >= lines_.size()) return;
    Line& l = lines_[line];
    const bool rising = !l.input;
    l.level = level;
    l.input = level;      // an edge line's input drops at once; its pending bit latches
    if (level ? (kind_ == Intc::plic || rising) : true) l.pending = true;
}

void IntcModel::lower_wired(std::uint32_t line)
{
    if (line == 0 || line >= lines_.size()) return;
    Line& l = lines_[line];
    l.input = false;
    if (l.level && kind_ == Intc::plic && !l.claimed) l.pending = false;
}

void IntcModel::raise_msi(std::uint32_t identity, std::uint32_t core)
{
    if (kind_ == Intc::aia && core < msis_.size()) msis_[core].push_back(identity);
}

void IntcModel::mask(std::uint32_t line)
{
    if (line && line < lines_.size()) lines_[line].masked = true;
}

void IntcModel::unmask(std::uint32_t line)
{
    if (line == 0 || line >= lines_.size()) return;
    Line& l = lines_[line];
    if (!l.masked) error("line %u unmasked twice", line);
    l.masked = false;
    if (!started_[l.core]) error("line %u routed to core %u, which has not started", line, l.core);
    // AIA: unmask of a level line whose input is still raised models SETIPNUM_LE.
    if (kind_ == Intc::aia && l.level && l.input) l.pending = true;
}

void IntcModel::route(std::uint32_t line, std::uint32_t core)
{
    if (line && line < lines_.size() && core < started_.size()) lines_[line].core = core;
}

bool IntcModel::offer(const Line& l, std::uint32_t core) const
{
    return l.pending && !l.masked && !l.claimed && l.core == core;
}

bool IntcModel::deliverable(std::uint32_t core) const
{
    if (core < msis_.size() && !msis_[core].empty()) return true;
    for (const Line& l : lines_)
        if (offer(l, core)) return true;
    return false;
}

std::optional<std::uint32_t> IntcModel::claim(std::uint32_t core)
{
    for (std::uint32_t i = 1; i < lines_.size(); i++) {
        Line& l = lines_[i];
        if (!offer(l, core)) continue;
        l.claimed = true;
        l.claimed_by = core;
        // PLIC: the gateway clears the pending bit at claim and samples a level input again at
        // completion. AIA: forwarding the MSI clears it; only a new assertion sets it. Edge
        // lines: the latched bit is consumed.
        l.pending = false;
        return i;
    }
    if (core < msis_.size() && !msis_[core].empty()) {
        std::uint32_t id = msis_[core].front();
        msis_[core].erase(msis_[core].begin());
        return id | 0x8000'0000u;   // an MSI identity, not a wired line
    }
    return std::nullopt;
}

void IntcModel::complete(std::uint32_t core, std::uint32_t line)
{
    if (line == 0 || line >= lines_.size() || !lines_[line].claimed || lines_[line].claimed_by != core) {
        error("line %u completed on core %u without a claim", line, core);
        return;
    }
    Line& l = lines_[line];
    l.claimed = false;
    if (kind_ == Intc::plic && l.level && l.input) l.pending = true;
}

void IntcModel::core_started(std::uint32_t core)
{
    if (core < started_.size()) started_[core] = true;
}

std::vector<std::string> IntcModel::check() const
{
    std::vector<std::string> out = errors_;
    for (std::uint32_t i = 1; i < lines_.size(); i++)
        if (lines_[i].claimed) {
            char s[96];
            std::snprintf(s, sizeof s, "line %u claimed on core %u, never completed", i, lines_[i].claimed_by);
            out.push_back(s);
        }
    return out;
}

}  // namespace kaos::crucible::host
