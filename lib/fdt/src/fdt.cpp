// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The devicetree reader (LLD-01.6 §4.1, §4.2). Every offset is checked before it is read; the
// arithmetic is done in u64 so no sum can wrap.
#include <kaos/fdt/fdt.hpp>

namespace kaos::fdt {

const char* error_name(Error e)
{
    switch (e) {
        case Error::Ok: return "Ok";
        case Error::BadMagic: return "BadMagic";
        case Error::BadVersion: return "BadVersion";
        case Error::Truncated: return "Truncated";
        case Error::BadOffset: return "BadOffset";
        case Error::BadToken: return "BadToken";
        case Error::TooDeep: return "TooDeep";
        case Error::BadName: return "BadName";
        case Error::BadString: return "BadString";
        case Error::BadPropLen: return "BadPropLen";
        case Error::NotFound: return "NotFound";
    }
    return "?";
}

namespace {

constexpr u32 align4(u32 v) { return (v + 3u) & ~3u; }

bool lies_within(u64 off, u64 size, u64 lo, u64 hi) { return off >= lo && off + size <= hi; }

}  // namespace

Error Blob::open(std::span<const u8> bytes, Blob& out)
{
    // 1.
    if (bytes.size() < FDT_HEADER_SIZE)
        return Error::Truncated;
    const u8* p = bytes.data();
    if (be32(p) != FDT_MAGIC)
        return Error::BadMagic;
    const u32 totalsize = be32(p + 4), off_struct = be32(p + 8), off_strings = be32(p + 12);
    const u32 off_rsv = be32(p + 16), version = be32(p + 20), last_comp = be32(p + 24);
    const u32 size_strings = be32(p + 32);
    u32 size_struct = be32(p + 36);
    // 2.
    if (totalsize > bytes.size() || totalsize > FDT_MAX_SIZE || totalsize < FDT_HEADER_SIZE)
        return Error::Truncated;
    // 3.
    if (version < 16 || last_comp > 17)
        return Error::BadVersion;
    // 4.
    if ((off_rsv & 7u) != 0 || (off_struct & 3u) != 0)
        return Error::BadOffset;
    // 5.
    if (version == 16) {
        if (off_struct >= totalsize)
            return Error::BadOffset;
        size_struct = totalsize - off_struct;
    }
    if (!lies_within(off_struct, size_struct, FDT_HEADER_SIZE, totalsize) ||
        !lies_within(off_strings, size_strings, FDT_HEADER_SIZE, totalsize) ||
        off_rsv < FDT_HEADER_SIZE || off_rsv >= totalsize || size_struct < 8)
        return Error::BadOffset;
    if (version > 16 && u64(off_struct) < u64(off_strings) + size_strings &&
        u64(off_strings) < u64(off_struct) + size_struct)
        return Error::BadOffset;
    Blob b;
    b.base_ = p;
    b.size_ = totalsize;
    b.version_ = version;
    b.struct_off_ = off_struct;
    b.struct_size_ = size_struct & ~3u;
    b.strings_off_ = off_strings;
    b.strings_size_ = size_strings;
    b.rsv_off_ = off_rsv;
    // 6.
    if (be32(p + off_struct) != FDT_BEGIN_NODE || p[off_struct + 4] != 0)
        return Error::BadToken;
    // 7.
    for (u64 off = off_rsv;; off += 16) {
        if (off + 16 > totalsize)
            return Error::Truncated;
        if (be64(p + off) == 0 && be64(p + off + 8) == 0) {
            b.rsv_size_ = u32(off - off_rsv);
            break;
        }
    }
    out = b;
    return Error::Ok;
}

Error Blob::validate() const
{
    u32 depth = 0;
    u32 off = 0;
    const u32 limit = struct_size_ / 4 + 1;
    for (u32 n = 0; n < limit; ++n) {
        Token t;
        if (Error e = token(off, t); e != Error::Ok)
            return e;
        switch (t.kind) {
            case FDT_BEGIN_NODE:
                if (++depth > FDT_MAX_DEPTH)
                    return Error::TooDeep;
                break;
            case FDT_END_NODE:
                if (depth == 0)
                    return Error::BadToken;
                --depth;
                break;
            case FDT_PROP: {
                if (depth == 0)
                    return Error::BadToken;
                kstd::StrView nm;
                if (Error e = prop_name(t.name_off, nm); e != Error::Ok)
                    return e;
                break;
            }
            case FDT_NOP:
                break;
            case FDT_END:
                return depth == 0 && n > 0 ? Error::Ok : Error::BadToken;
            default:
                return Error::BadToken;
        }
        if (depth == 0 && t.kind == FDT_END_NODE) {
            // The root closed: only NOPs, then FDT_END, may follow.
            off = t.next;
            for (; n < limit; ++n) {
                Token u;
                if (Error e = token(off, u); e != Error::Ok)
                    return e;
                if (u.kind == FDT_END)
                    return Error::Ok;
                if (u.kind != FDT_NOP)
                    return Error::BadToken;
                off = u.next;
            }
            return Error::Truncated;
        }
        off = t.next;
    }
    return Error::Truncated;
}

bool Blob::memreserve_entry(u32 i, u64& addr, u64& size) const
{
    if (i >= memreserve_count())
        return false;
    addr = be64(base_ + rsv_off_ + u64(i) * 16);
    size = be64(base_ + rsv_off_ + u64(i) * 16 + 8);
    return true;
}

Error Blob::token(u32 off, Token& t) const
{
    // The bound the fuzz control (LLD-01.6 §8, fdt_fuzz) removes: every token must lie in the
    // struct block.
#ifndef KAOS_FDT_FLAW_NO_STRUCT_BOUND
    if ((off & 3u) != 0 || u64(off) + 4 > struct_size_)
        return Error::Truncated;
#endif
    const u8* s = base_ + struct_off_;
    t.off = off;
    t.kind = be32(s + off);
    t.name_off = t.value_off = t.len = 0;
    switch (t.kind) {
        case FDT_BEGIN_NODE: {
            const u32 start = off + 4;
            u32 n = 0;
            for (;; ++n) {
                if (n > FDT_MAX_NAME)
                    return Error::BadName;
#ifndef KAOS_FDT_FLAW_NO_STRUCT_BOUND
                if (u64(start) + n >= struct_size_)
                    return Error::Truncated;
#endif
                if (s[start + n] == 0)
                    break;
            }
            t.name_off = start;
            t.len = n;
            t.next = align4(start + n + 1);
            return Error::Ok;
        }
        case FDT_PROP: {
            if (u64(off) + 12 > struct_size_)
                return Error::Truncated;
            t.len = be32(s + off + 4);
            t.name_off = be32(s + off + 8);
            t.value_off = off + 12;
            if (u64(t.value_off) + t.len > struct_size_)
                return Error::BadPropLen;
            t.next = align4(t.value_off + t.len);
            return Error::Ok;
        }
        case FDT_END_NODE:
        case FDT_NOP:
        case FDT_END:
            t.next = off + 4;
            return Error::Ok;
        default:
            return Error::BadToken;
    }
}

Error Blob::prop_name(u32 nameoff, kstd::StrView& out) const
{
    if (nameoff >= strings_size_)
        return Error::BadString;
    const char* s = reinterpret_cast<const char*>(base_ + strings_off_ + nameoff);
    const u32 room = strings_size_ - nameoff;
    for (u32 n = 0; n < room && n <= FDT_MAX_NAME; ++n)
        if (s[n] == 0) {
            out = kstd::StrView(s, n);
            return Error::Ok;
        }
    return Error::BadString;
}

Error Blob::skip_subtree(u32 node, u32& after) const
{
    u32 depth = 0;
    u32 off = node;
    const u32 limit = struct_size_ / 4 + 1;
    for (u32 n = 0; n < limit; ++n) {
        Token t;
        if (Error e = token(off, t); e != Error::Ok)
            return e;
        switch (t.kind) {
            case FDT_BEGIN_NODE:
                if (++depth > FDT_MAX_DEPTH)
                    return Error::TooDeep;
                break;
            case FDT_END_NODE:
                if (depth == 0)
                    return Error::BadToken;
                if (--depth == 0) {
                    after = t.next;
                    return Error::Ok;
                }
                break;
            case FDT_PROP:
            case FDT_NOP:
                break;
            default:
                return Error::BadToken;
        }
        off = t.next;
    }
    return Error::Truncated;
}

// The first BEGIN_NODE after `node`'s own properties, if any, before its END_NODE.
Error Blob::first_child(u32 node, u32& child) const
{
    Token t;
    if (Error e = token(node, t); e != Error::Ok)
        return e;
    if (t.kind != FDT_BEGIN_NODE)
        return Error::BadToken;
    u32 off = t.next;
    const u32 limit = struct_size_ / 4 + 1;
    for (u32 n = 0; n < limit; ++n) {
        if (Error e = token(off, t); e != Error::Ok)
            return e;
        if (t.kind == FDT_BEGIN_NODE) {
            child = off;
            return Error::Ok;
        }
        if (t.kind == FDT_END_NODE)
            return Error::NotFound;
        if (t.kind != FDT_PROP && t.kind != FDT_NOP)
            return Error::BadToken;
        off = t.next;
    }
    return Error::Truncated;
}

Error Blob::next_sibling(u32 node, u32& sibling) const
{
    u32 off;
    if (Error e = skip_subtree(node, off); e != Error::Ok)
        return e;
    const u32 limit = struct_size_ / 4 + 1;
    for (u32 n = 0; n < limit; ++n) {
        Token t;
        if (Error e = token(off, t); e != Error::Ok)
            return e;
        if (t.kind == FDT_BEGIN_NODE) {
            sibling = off;
            return Error::Ok;
        }
        if (t.kind == FDT_END_NODE || t.kind == FDT_END)
            return Error::NotFound;
        if (t.kind != FDT_NOP)
            return Error::BadToken;   // a property after a child node
        off = t.next;
    }
    return Error::Truncated;
}

Error Blob::name(u32 node, kstd::StrView& out) const
{
    Token t;
    if (Error e = token(node, t); e != Error::Ok)
        return e;
    if (t.kind != FDT_BEGIN_NODE)
        return Error::BadToken;
    out = kstd::StrView(reinterpret_cast<const char*>(base_ + struct_off_ + t.name_off), t.len);
    return Error::Ok;
}

Error Blob::prop(u32 node, kstd::StrView want, Prop& out) const
{
    Token t;
    if (Error e = token(node, t); e != Error::Ok)
        return e;
    if (t.kind != FDT_BEGIN_NODE)
        return Error::BadToken;
    u32 off = t.next;
    const u32 limit = struct_size_ / 4 + 1;
    for (u32 n = 0; n < limit; ++n) {
        if (Error e = token(off, t); e != Error::Ok)
            return e;
        if (t.kind == FDT_PROP) {
            kstd::StrView pn;
            if (Error e = prop_name(t.name_off, pn); e != Error::Ok)
                return e;
            if (pn == want) {
                out.data = base_ + struct_off_ + t.value_off;
                out.len = t.len;
                return Error::Ok;
            }
        } else if (t.kind != FDT_NOP) {
            return Error::NotFound;   // properties come before children
        }
        off = t.next;
    }
    return Error::Truncated;
}

Error Blob::parent(u32 node, u32& out) const
{
    if (node == ROOT)
        return Error::NotFound;
    u32 stack[FDT_MAX_DEPTH];
    bool found = false;
    Error e = walk([&](u32 n, u32 depth) {
        if (found)
            return false;
        stack[depth] = n;
        if (n == node) {
            found = true;
            if (depth > 0)
                out = stack[depth - 1];
        }
        return true;
    });
    if (e != Error::Ok && !found)
        return e;
    return found ? Error::Ok : Error::NotFound;
}

void Blob::own_cells(u32 node, u32& addr_cells, u32& size_cells) const
{
    addr_cells = 2;
    size_cells = 1;
    Prop p;
    u32 v;
    if (prop(node, "#address-cells", p) == Error::Ok && read_u32(p, v) && v <= 4)
        addr_cells = v;
    if (prop(node, "#size-cells", p) == Error::Ok && read_u32(p, v) && v <= 4)
        size_cells = v;
}

Error Blob::parent_cells(u32 node, u32& addr_cells, u32& size_cells) const
{
    u32 par;
    if (Error e = parent(node, par); e != Error::Ok) {
        addr_cells = 2;
        size_cells = 1;
        return e == Error::NotFound ? Error::Ok : e;
    }
    own_cells(par, addr_cells, size_cells);
    return Error::Ok;
}

Error Blob::by_path(kstd::StrView path, u32& node) const
{
    if (path.empty() || path[0] != '/')
        return Error::NotFound;
    u32 cur = ROOT;
    std::size_t i = 1;
    for (u32 depth = 0; i < path.size(); ++depth) {
        if (depth >= FDT_MAX_DEPTH)
            return Error::TooDeep;
        std::size_t j = path.find('/', i);
        if (j == kstd::StrView::npos)
            j = path.size();
        const kstd::StrView comp = path.substr(i, j - i);
        i = j + 1;
        if (comp.empty())
            continue;
        const bool has_unit = comp.find('@') != kstd::StrView::npos;
        u32 child;
        Error e = first_child(cur, child);
        bool found = false;
        while (e == Error::Ok) {
            kstd::StrView nm;
            if (Error ne = name(child, nm); ne != Error::Ok)
                return ne;
            const kstd::StrView base = nm.substr(0, nm.find('@'));
            if (nm == comp || (!has_unit && base == comp)) {
                found = true;
                break;
            }
            e = next_sibling(child, child);
        }
        if (!found)
            return e == Error::NotFound || e == Error::Ok ? Error::NotFound : e;
        cur = child;
    }
    node = cur;
    return Error::Ok;
}

u32 Blob::phandle(u32 node) const
{
    Prop p;
    u32 v;
    if (prop(node, "phandle", p) == Error::Ok && read_u32(p, v))
        return v;
    if (prop(node, "linux,phandle", p) == Error::Ok && read_u32(p, v))
        return v;
    return 0;
}

Error Blob::by_phandle(u32 ph, u32& node) const
{
    if (ph == 0 || ph == 0xFFFFFFFFu)
        return Error::NotFound;
    bool found = false;
    Error e = walk([&](u32 n, u32) {
        if (!found && phandle(n) == ph) {
            node = n;
            found = true;
        }
        return !found;
    });
    if (found)
        return Error::Ok;
    return e == Error::Ok ? Error::NotFound : e;
}

bool Blob::compatible(u32 node, std::span<const kstd::StrView> any_of) const
{
    Prop p;
    if (prop(node, "compatible", p) != Error::Ok)
        return false;
    for (kstd::StrView s : any_of)
        if (string_list_contains(p, s))
            return true;
    return false;
}

bool Blob::compatible(u32 node, kstd::StrView one) const
{
    return compatible(node, std::span<const kstd::StrView>(&one, 1));
}

bool Blob::okay(u32 node) const
{
    Prop p;
    if (prop(node, "status", p) != Error::Ok)
        return true;
    kstd::StrView s;
    return as_string(p, s) && (s == "okay" || s == "ok");
}

bool Blob::prop_is(u32 node, kstd::StrView nm, kstd::StrView value) const
{
    Prop p;
    kstd::StrView s;
    return prop(node, nm, p) == Error::Ok && as_string(p, s) && s == value;
}

bool cells(Prop p, u32 index, u32 count, u64& out)
{
    if (count == 0 || count > 2 || u64(index + count) * 4 > p.len)
        return false;
    out = count == 1 ? be32(p.data + u64(index) * 4) : be64(p.data + u64(index) * 4);
    return true;
}

bool read_u32(Prop p, u32& out)
{
    if (p.len != 4)
        return false;
    out = be32(p.data);
    return true;
}

bool read_u32_or_u64(Prop p, u64& out)
{
    if (p.len == 4)
        out = be32(p.data);
    else if (p.len == 8)
        out = be64(p.data);
    else
        return false;
    return true;
}

bool string_at(Prop p, u32 i, kstd::StrView& out)
{
    u32 start = 0;
    for (u32 k = 0;; ++k) {
        u32 end = start;
        while (end < p.len && p.data[end] != 0)
            ++end;
        if (end >= p.len)
            return false;   // no terminator
        if (k == i) {
            out = kstd::StrView(reinterpret_cast<const char*>(p.data + start), end - start);
            return true;
        }
        start = end + 1;
        if (start >= p.len)
            return false;
    }
}

bool next_string(Prop p, u32& off, kstd::StrView& out)
{
    if (off >= p.len)
        return false;
    u32 end = off;
    while (end < p.len && p.data[end] != 0)
        ++end;
    if (end >= p.len)
        return false;   // no terminator
    out = kstd::StrView(reinterpret_cast<const char*>(p.data + off), end - off);
    off = end + 1;
    return true;
}

bool string_list_contains(Prop p, kstd::StrView s)
{
    kstd::StrView item;
    for (u32 off = 0; next_string(p, off, item);)
        if (item == s)
            return true;
    return false;
}

bool as_string(Prop p, kstd::StrView& out) { return string_at(p, 0, out); }

}  // namespace kaos::fdt
