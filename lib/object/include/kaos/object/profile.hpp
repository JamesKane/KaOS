// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The boot profile (LLD-02.3 §3.9, §4.15): each kind's slot size and capacity from the RAM the
// kernel manages (G GiB, at least 1) and the enabled device nodes (D), clamped, rounded up to
// whole frames, then the command line's overrides; and the boot checks, which the kernel turns
// into a panic. Capacities count slot 0, which is never used.
#pragma once

#include <cstdint>

#include <kstd/str_view.hpp>

#include "kaos/object/object.hpp"

namespace kaos::object {

// Every arena, in the order of their virtual windows in the arena region (each kArenaWindow).
inline constexpr Kind kArenaKinds[] = {
    Kind::domain, Kind::thread, Kind::sched_context, Kind::memory, Kind::endpoint, Kind::signal,
    Kind::wait_set, Kind::doorbell, Kind::window, Kind::line, Kind::stream, Kind::trap,
    Kind::lease, Kind::supply, Kind::part, Kind::reply_token, Kind::badge, Kind::stop,
    Kind::registration, Kind::supply_link,
};
inline constexpr u32 kArenaCount = sizeof(kArenaKinds) / sizeof(kArenaKinds[0]);
// The arena region is 32 GiB (LLD-01.1 §2.2: KVA_ARENAS up to KVA_PERCORE); a window per kind.
inline constexpr u64 kArenaWindow = u64{1} << 30;
static_assert(kArenaCount * kArenaWindow <= u64{32} << 30);

constexpr int arena_slot(Kind k)
{
    for (u32 i = 0; i < kArenaCount; i++)
        if (kArenaKinds[i] == k) return int(i);
    return -1;
}

struct KindRule {
    Kind kind;
    const char* name;      // in kaos.arena.<name>=N
    u32 slot_bytes;
    u64 base, per_gib;     // base + per_gib·G ...
    u64 max;               // ... at most this
};
// §3.9. Kinds sized from another's count are computed after it (see profile()).
inline constexpr KindRule kRules[] = {
    {Kind::domain, "domain", 512, 256, 128, 16'384},
    {Kind::thread, "thread", 1024, 1024, 1024, 65'536},
    {Kind::sched_context, "sched_context", 256, 0, 0, 0},     // = thread
    {Kind::memory, "memory", 256, 4096, 4096, 262'144},
    {Kind::endpoint, "endpoint", 256, 512, 256, 32'768},
    {Kind::signal, "signal", 128, 1024, 1024, 131'072},
    {Kind::wait_set, "wait_set", 256, 256, 256, 32'768},
    {Kind::doorbell, "doorbell", 128, 0, 0, 0},               // = signal
    {Kind::window, "window", 128, 0, 0, 65'536},              // max(256, 4·D)
    {Kind::line, "line", 128, 0, 0, 65'536},
    {Kind::stream, "stream", 256, 0, 0, 65'536},
    {Kind::trap, "trap", 128, 0, 0, 65'536},
    {Kind::lease, "lease", 1024, 0, 0, 65'536},
    {Kind::supply, "supply", 256, 0, 0, 65'536},
    {Kind::part, "part", 128, 0, 0, 65'536},
    {Kind::reply_token, "reply_token", 64, 0, 0, 0},         // = thread: indexed by thread
    {Kind::badge, "badge", 128, 4096, 8192, 1'048'576},
    {Kind::stop, "stop", 64, 0, 0, 0},                       // = thread
    {Kind::registration, "registration", 128, 0, 0, 0},     // 16 × wait_set
    {Kind::supply_link, "supply_link", 128, 0, 0, 0},       // 4 × supply
};
static_assert(sizeof(kRules) / sizeof(kRules[0]) == kArenaCount);

struct Override {
    Kind kind;
    u64 count;
};
inline constexpr u32 kMaxOverrides = kArenaCount;

struct ProfileInput {
    u64 ram_bytes;          // after holes and the span ceiling
    u32 devices;            // D
    u32 cores;
    u32 step_units = kStepUnits;
    Override overrides[kMaxOverrides]{};
    u32 n_overrides = 0;
};

struct Profile {
    u64 gib;
    u32 slot_bytes[kArenaCount];
    u64 capacity[kArenaCount];
    u64 committed;          // bytes of all arenas
    u64 pin_headroom;
};

constexpr u64 round_to_frames(u64 count, u32 slot_bytes)
{
    const u64 bytes = (count * slot_bytes + 4095) / 4096 * 4096;
    return bytes / slot_bytes;
}

constexpr Profile profile(const ProfileInput& in)
{
    Profile p{};
    p.gib = in.ram_bytes >> 30;
    if (p.gib == 0) p.gib = 1;
    p.pin_headroom = pin_headroom(in.cores);
    const u64 dev = in.devices * u64{4} > 256 ? in.devices * u64{4} : 256;
    auto count = [&](Kind k) -> u64& { return p.capacity[arena_slot(k)]; };
    for (u32 i = 0; i < kArenaCount; i++) {
        const KindRule& r = kRules[i];
        p.slot_bytes[i] = r.slot_bytes;
        u64 c = r.per_gib || r.base ? r.base + r.per_gib * p.gib : r.max ? dev : 0;
        if (r.max && c > r.max) c = r.max;
        p.capacity[i] = c;
    }
    count(Kind::sched_context) = count(Kind::thread);
    count(Kind::reply_token) = count(Kind::thread);
    count(Kind::stop) = count(Kind::thread);
    count(Kind::doorbell) = count(Kind::signal);
    count(Kind::registration) = 16 * count(Kind::wait_set);
    count(Kind::supply_link) = 4 * count(Kind::supply);
    for (u32 i = 0; i < kArenaCount; i++) p.capacity[i] = round_to_frames(p.capacity[i], p.slot_bytes[i]);
    for (u32 i = 0; i < in.n_overrides; i++)
        if (int s = arena_slot(in.overrides[i].kind); s >= 0) p.capacity[s] = in.overrides[i].count;
    p.committed = 0;
    for (u32 i = 0; i < kArenaCount; i++) p.committed += p.capacity[i] * p.slot_bytes[i];
    return p;
}

enum class ProfileCheck : u8 {
    ok,
    pin_headroom,     // cores × kP + 2 × cores + 1 must stay below 2^16 (Ath-D8)
    over_two_percent, // committed arenas over 2 % of RAM (K.40)
    capacity_range,   // a capacity of 2^32 or more, or past its arena window
    reply_tokens,     // reply_token's count differs from thread's (tokens are indexed by thread)
    no_step_units,    // K = 0
};

struct CheckResult {
    ProfileCheck check;
    Kind kind;        // for capacity_range
};

constexpr CheckResult check_profile(const ProfileInput& in, const Profile& p)
{
    if (u64{in.cores} * kP + pin_headroom(in.cores) >= (u64{1} << kPinBits)) return {ProfileCheck::pin_headroom, Kind::none};
    if (p.committed * 50 > in.ram_bytes) return {ProfileCheck::over_two_percent, Kind::none};
    for (u32 i = 0; i < kArenaCount; i++)
        if (p.capacity[i] >= (u64{1} << 32) || p.capacity[i] * p.slot_bytes[i] > kArenaWindow)
            return {ProfileCheck::capacity_range, kArenaKinds[i]};
    if (p.capacity[arena_slot(Kind::reply_token)] != p.capacity[arena_slot(Kind::thread)])
        return {ProfileCheck::reply_tokens, Kind::reply_token};
    if (in.step_units == 0) return {ProfileCheck::no_step_units, Kind::none};
    return {ProfileCheck::ok, Kind::none};
}

// Parses one `kaos.arena.<kind>=N` word of the command line into `in`. False if the word is
// not one (another key), or names no kind, or N is not a decimal number; the caller reports it.
constexpr bool parse_arena_override(kstd::StrView word, ProfileInput& in)
{
    constexpr kstd::StrView prefix = "kaos.arena.";
    if (!word.starts_with(prefix)) return false;
    const kstd::StrView rest = word.substr(prefix.size());
    const std::size_t eq = rest.find('=');
    if (eq == kstd::StrView::npos || eq + 1 >= rest.size()) return false;
    const kstd::StrView name = rest.substr(0, eq), num = rest.substr(eq + 1);
    u64 n = 0;
    for (char c : num) {
        if (c < '0' || c > '9' || n > (u64{1} << 40)) return false;
        n = n * 10 + u64(c - '0');
    }
    for (const KindRule& r : kRules)
        if (name == kstd::StrView(r.name)) {
            for (u32 i = 0; i < in.n_overrides; i++)
                if (in.overrides[i].kind == r.kind) {
                    in.overrides[i].count = n;
                    return true;
                }
            if (in.n_overrides == kMaxOverrides) return false;
            in.overrides[in.n_overrides++] = {r.kind, n};
            return true;
        }
    return false;
}

constexpr const char* profile_check_name(ProfileCheck c)
{
    switch (c) {
        case ProfileCheck::ok: return "ok";
        case ProfileCheck::pin_headroom: return "PIN_HEADROOM";
        case ProfileCheck::over_two_percent: return "ARENAS_OVER_2_PERCENT";
        case ProfileCheck::capacity_range: return "ARENA_CAPACITY_RANGE";
        case ProfileCheck::reply_tokens: return "REPLY_TOKENS_NOT_THREADS";
        case ProfileCheck::no_step_units: return "STEP_UNITS_ZERO";
    }
    return "?";
}

}  // namespace kaos::object
