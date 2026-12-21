// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Extension names and the `riscv,isa` parser (LLD-01.6 §2.3, §4.4.1).
#include "facts.hpp"

namespace kaos::boot {

namespace {

constexpr const char* EXT_NAMES[EXT_COUNT] = {
    "i", "m", "a", "f", "d", "c", "v", "h", "zicsr", "zifencei",
    "zba", "zbb", "zbc", "zbs", "zicbom", "zicboz", "zicbop", "zicntr", "zihpm", "zicond",
    "zihintpause", "zawrs", "zacas", "zalasr", "zfh", "zfhmin", "zfa", "zkr", "zkt", "zvkt",
    "sstc", "svpbmt", "svinval", "svnapot", "svadu", "svade", "sscofpmf", "ssaia", "smaia", "zic64b",
    "zaamo", "zalrsc",
};

constexpr bool is_digit(char c) { return c >= '0' && c <= '9'; }
constexpr bool is_lower(char c) { return c >= 'a' && c <= 'z'; }

// Length of a version `[0-9]+(p[0-9]+)?` at s[i], 0 if none.
std::size_t version_len(kstd::StrView s, std::size_t i)
{
    std::size_t j = i;
    while (j < s.size() && is_digit(s[j]))
        ++j;
    if (j == i)
        return 0;
    if (j + 1 < s.size() && s[j] == 'p' && is_digit(s[j + 1])) {
        ++j;
        while (j < s.size() && is_digit(s[j]))
            ++j;
    }
    return j - i;
}

}  // namespace

const char* ext_name(Ext e) { return u32(e) < EXT_COUNT ? EXT_NAMES[u32(e)] : "?"; }

bool ext_from_name(kstd::StrView name, Ext& out)
{
    for (u32 i = 0; i < EXT_COUNT; ++i)
        if (kstd::equal_nocase(name, EXT_NAMES[i])) {
            out = Ext(i);
            return true;
        }
    return false;
}

bool ext_add_name(kstd::StrView name, ExtSet& set)
{
    if (kstd::equal_nocase(name, "g")) {
        set = set | ext_set(Ext::i, Ext::m, Ext::a, Ext::f, Ext::d, Ext::zicsr, Ext::zifencei);
        return true;
    }
    if (kstd::equal_nocase(name, "b")) {
        set = set | ext_set(Ext::zba, Ext::zbb, Ext::zbs);
        return true;
    }
    Ext e;
    if (!ext_from_name(name, e))
        return false;
    set.add(e);
    return true;
}

bool parse_isa(kstd::StrView isa, ExtSet& out, u32& unknown_names)
{
    // Lower-case into a bounded buffer; a longer string is unparsable.
    char buf[512];
    if (isa.size() >= sizeof buf)
        return false;
    for (std::size_t i = 0; i < isa.size(); ++i)
        buf[i] = kstd::ascii_lower(isa[i]);
    const kstd::StrView s(buf, isa.size());
    if (!s.starts_with("rv64"))
        return false;
    for (char c : s)
        if (!is_lower(c) && !is_digit(c) && c != '_')
            return false;

    ExtSet set;
    std::size_t i = 4;
    // Single letters up to the first '_' or the end, each with an optional version.
    while (i < s.size() && s[i] != '_') {
        const char c = s[i];
        if (!is_lower(c))
            return false;
        // A multi-letter name without a leading '_' (`rv64imac_zicsr` is the norm, but
        // `rv64gczicsr` is not): z, s and x begin multi-letter names (ISA manual, "ISA Extension
        // Naming Conventions").
        if (c == 'z' || c == 's' || c == 'x')
            break;
        if (!ext_add_name(kstd::StrView(s.data() + i, 1), set))
            ++unknown_names;
        ++i;
        i += version_len(s, i);
    }
    // `_`-separated multi-letter names, each with an optional trailing version.
    while (i < s.size()) {
        if (s[i] == '_')
            ++i;
        std::size_t j = s.find('_', i);
        if (j == kstd::StrView::npos)
            j = s.size();
        kstd::StrView comp = s.substr(i, j - i);
        if (comp.empty())
            return false;
        // Strip a trailing version (`2`, `1p0`), keeping at least one character: names with
        // digits inside (`zic64b`, `za64rs`) end in a letter, so only a version ends in one.
        std::size_t end = comp.size();
        std::size_t k = end;
        while (k > 0 && is_digit(comp[k - 1]))
            --k;
        if (k < end && k > 1 && comp[k - 1] == 'p' && is_digit(comp[k - 2])) {
            std::size_t m = k - 1;
            while (m > 0 && is_digit(comp[m - 1]))
                --m;
            if (m > 0)
                end = m;
        } else if (k < end && k > 0) {
            end = k;
        }
        comp = comp.substr(0, end);
        if (!ext_add_name(comp, set))
            ++unknown_names;
        i = j;
    }
    if (set.has(Ext::zaamo) && set.has(Ext::zalrsc))
        set.add(Ext::a);
    out = set;
    return true;
}

const char* hart_reject_name(HartReject r)
{
    switch (r) {
        case HartReject::None: return "None";
        case HartReject::Disabled: return "Disabled";
        case HartReject::IsaUnparsable: return "IsaUnparsable";
        case HartReject::BelowFloor: return "BelowFloor";
        case HartReject::NoSv39: return "NoSv39";
        case HartReject::ClassMismatch: return "ClassMismatch";
        case HartReject::OverLimit: return "OverLimit";
    }
    return "?";
}

const char* error_name(Error e)
{
    switch (e) {
        case Error::Ok: return "Ok";
        case Error::DtbInvalid: return "DTB_INVALID";
        case Error::BootHartNotInDt: return "BOOT_HART_NOT_IN_DT";
        case Error::BootHartUnusable: return "BOOT_HART_UNUSABLE";
        case Error::NoTimebase: return "NO_TIMEBASE";
        case Error::NoRam: return "NO_RAM";
        case Error::NoIntc: return "NO_INTC";
        case Error::ReservedOverLimit: return "RESERVED_OVER_LIMIT";
    }
    return "?";
}

}  // namespace kaos::boot
