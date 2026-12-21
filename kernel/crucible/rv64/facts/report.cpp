// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The platform report (LLD-01.6 §3.4, §4.10, §4.14).
#include "report.hpp"

namespace kaos::boot {

namespace {

struct Out {
    char* p;
    u32 cap, n;
    void put(char c)
    {
        if (n + 1 < cap)
            p[n] = c;
        ++n;
    }
};

void put_unsigned(Out& o, u64 v, u32 base)
{
    char buf[24];
    u32 k = 0;
    do {
        const u32 d = u32(v % base);
        buf[k++] = char(d < 10 ? '0' + d : 'a' + d - 10);
        v /= base;
    } while (v != 0);
    while (k > 0)
        o.put(buf[--k]);
}

}  // namespace

u32 vformat(char* out, u32 cap, const char* fmt, __builtin_va_list ap)
{
    Out o{out, cap, 0};
    for (const char* f = fmt; *f != 0; ++f) {
        if (*f != '%') {
            o.put(*f);
            continue;
        }
        ++f;
        u32 width = 0;   // %0Nx / %0Nu: zero-padded to N digits
        if (*f == '0')
            while (*f >= '0' && *f <= '9')
                width = width * 10 + u32(*f++ - '0');
        u32 longs = 0;
        while (*f == 'l') {
            ++longs;
            ++f;
        }
        switch (*f) {
            case 's': {
                const char* s = __builtin_va_arg(ap, const char*);
                for (s = s ? s : "(null)"; *s != 0; ++s)
                    o.put(*s);
                break;
            }
            case 'c': o.put(char(__builtin_va_arg(ap, int))); break;
            case 'd': {
                const long long v = longs == 0 ? __builtin_va_arg(ap, int)
                                    : longs == 1 ? __builtin_va_arg(ap, long)
                                                 : __builtin_va_arg(ap, long long);
                if (v < 0) {
                    o.put('-');
                    put_unsigned(o, u64(0) - u64(v), 10);
                } else {
                    put_unsigned(o, u64(v), 10);
                }
                break;
            }
            case 'u':
            case 'x': {
                const u64 v = longs == 0 ? __builtin_va_arg(ap, unsigned)
                              : longs == 1 ? __builtin_va_arg(ap, unsigned long)
                                           : __builtin_va_arg(ap, unsigned long long);
                const u32 base = *f == 'x' ? 16 : 10;
                u32 digits = 1;
                for (u64 t = v / base; t != 0; t /= base)
                    ++digits;
                for (; digits < width; ++digits)
                    o.put('0');
                put_unsigned(o, v, base);
                break;
            }
            case '%': o.put('%'); break;
            case 0: --f; break;   // a lone '%' at the end
            default: o.put('%'); o.put(*f); break;
        }
    }
    if (cap > 0)
        out[o.n < cap ? o.n : cap - 1] = 0;
    return o.n < cap ? o.n : (cap > 0 ? cap - 1 : 0);
}

u32 format(char* out, u32 cap, const char* fmt, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, fmt);
    const u32 n = vformat(out, cap, fmt, ap);
    __builtin_va_end(ap);
    return n;
}

void Report::add(ReportKind kind, Severity sev, u32 subject, u64 a, u64 b, const char* fmt, ...)
{
    if (frozen_)
        return;
    if (count_ >= KAOS_REPORT_MAX_ENTRIES)
        return;   // already truncated
    kaos_report_entry& e = pages_.entries[count_++];
    if (count_ == KAOS_REPORT_MAX_ENTRIES) {
        // §4.14: the last slot becomes "report truncated" (it says so even if this entry was
        // the last one that would have fitted).
        e = {};
        e.kind = KAOS_REPORT_TRUNCATED;
        e.severity = u8(Severity::Degraded);
        format(e.text, sizeof e.text, "report truncated");
        return;
    }
    e = {};
    e.kind = u16(kind);
    e.severity = u8(sev);
    e.subject = subject;
    e.a = a;
    e.b = b;
    __builtin_va_list ap;
    __builtin_va_start(ap, fmt);
    vformat(e.text, sizeof e.text, fmt, ap);
    __builtin_va_end(ap);
}

void Report::freeze(const Freeze& f)
{
    kaos_report_header& h = pages_.header;
    h = {};
    h.magic = KAOS_REPORT_MAGIC;
    h.version = KAOS_REPORT_VERSION;
    h.header_size = sizeof(kaos_report_header);
    h.entry_size = sizeof(kaos_report_entry);
    h.entry_count = count_;
    h.boot_ns = f.boot_ns;
    h.vm_mode = f.vm_mode;
    h.intc = f.intc;
    h.credited_entropy = f.credited_entropy;
    h.cores_started = f.cores_started;
    h.harts_seen = f.harts_seen;
    frozen_ = true;
}

const char* report_kind_name(u16 kind)
{
    switch (kind) {
        case KAOS_REPORT_VM_MODE: return "VM_MODE";
        case KAOS_REPORT_RAM: return "RAM";
        case KAOS_REPORT_RAM_DROPPED: return "RAM_DROPPED";
        case KAOS_REPORT_RESERVED_IGNORED: return "RESERVED_IGNORED";
        case KAOS_REPORT_HART: return "HART";
        case KAOS_REPORT_HART_EXCLUDED: return "HART_EXCLUDED";
        case KAOS_REPORT_HART_OVER_LIMIT: return "HART_OVER_LIMIT";
        case KAOS_REPORT_EXT_ABSENT: return "EXT_ABSENT";
        case KAOS_REPORT_EXT_PROBED: return "EXT_PROBED";
        case KAOS_REPORT_EXT_ASSUMED: return "EXT_ASSUMED";
        case KAOS_REPORT_CBO_BLOCK: return "CBO_BLOCK";
        case KAOS_REPORT_VLENB: return "VLENB";
        case KAOS_REPORT_ASID_BITS: return "ASID_BITS";
        case KAOS_REPORT_INTC: return "INTC";
        case KAOS_REPORT_INTC_REJECTED: return "INTC_REJECTED";
        case KAOS_REPORT_TIMER: return "TIMER";
        case KAOS_REPORT_SBI: return "SBI";
        case KAOS_REPORT_SBI_EXT_ABSENT: return "SBI_EXT_ABSENT";
        case KAOS_REPORT_IOMMU: return "IOMMU";
        case KAOS_REPORT_ENTROPY: return "ENTROPY";
        case KAOS_REPORT_CONSOLE: return "CONSOLE";
        case KAOS_REPORT_CMDLINE_TRUNCATED: return "CMDLINE_TRUNCATED";
        case KAOS_REPORT_INITRD: return "INITRD";
        case KAOS_REPORT_LOTTERY: return "LOTTERY";
        case KAOS_REPORT_HART_START_FAILED: return "HART_START_FAILED";
        case KAOS_REPORT_PANIC_RECORD: return "PANIC_RECORD";
        case KAOS_REPORT_IRQ_TYPE_CONFLICT: return "IRQ_TYPE_CONFLICT";
        case KAOS_REPORT_IRQ_SPECS_DROPPED: return "IRQ_SPECS_DROPPED";
        case KAOS_REPORT_PROP_IGNORED: return "PROP_IGNORED";
        case KAOS_REPORT_TRUNCATED: return "TRUNCATED";
        default: return "?";
    }
}

void Report::summary(LineSink sink, void* ctx) const
{
    static constexpr const char* sev[] = {"info", "degraded", "unsupported", "error"};
    char line[128];
    for (u32 i = 0; i < count_; ++i) {
        const kaos_report_entry& e = pages_.entries[i];
        if (e.severity < u8(Severity::Degraded))
            continue;
        const u32 n = format(line, sizeof line, "platform %s: %s %s", sev[e.severity & 3],
                             report_kind_name(e.kind), e.text);
        sink(line, n, ctx);
    }
}

// ---- report_facts ------------------------------------------------------------------------

namespace {

struct Optional {
    Ext ext;
    Severity sev;
    const char* text;
};
// §4.10, in its order.
constexpr Optional OPTIONAL_EXTS[] = {
    {Ext::zicbom, Severity::Unsupported, "no Zicbom: non-coherent DMA refused"},
    {Ext::svpbmt, Severity::Degraded, "no Svpbmt: no WriteCombine/Uncached RAM"},
    {Ext::sstc, Severity::Degraded, "no Sstc: timer via SBI"},
    {Ext::v, Severity::Info, "no V"},
    {Ext::svinval, Severity::Info, "no Svinval"},
    {Ext::svadu, Severity::Info, "no Svadu: A/D set by the kernel"},
    {Ext::zkr, Severity::Degraded, "no Zkr"},
};

}  // namespace

void report_facts(const BootFacts& f, Report& r)
{
    u64 ram = 0;
    for (u32 i = 0; i < f.ram_count; ++i)
        ram += f.ram[i].size;
    r.add(ReportKind::Ram, Severity::Info, 0, ram, f.ram_dropped_bytes, "RAM %llu MiB",
          static_cast<unsigned long long>(ram >> 20));
    if (f.panic_record_pa != 0)
        r.add(ReportKind::PanicRecord, Severity::Info, 0, f.panic_record_pa, 0, "panic record %llx",
              static_cast<unsigned long long>(f.panic_record_pa));

    for (u32 i = 0; i < f.hart_count; ++i) {
        const HartFacts& h = f.harts[i];
        if (h.usable)
            r.add(ReportKind::Hart, Severity::Info, u32(h.hartid), h.core, h.class_index,
                  "hart %llu core %u", static_cast<unsigned long long>(h.hartid), h.core);
        else
            r.add(ReportKind::HartExcluded, Severity::Degraded, u32(h.hartid), u64(h.reason), 0,
                  "hart %llu excluded: %s", static_cast<unsigned long long>(h.hartid),
                  hart_reject_name(h.reason));
    }
    if (f.harts_over_limit != 0)
        r.add(ReportKind::HartOverLimit, Severity::Degraded, 0, f.hart_count + f.harts_over_limit,
              MAX_HARTS, "%u harts past the limit of %u", f.harts_over_limit, MAX_HARTS);

    for (u32 e = 0; e < EXT_COUNT; ++e)
        if (f.opt.isa_add.has(Ext(e)))
            r.add(ReportKind::ExtAssumed, Severity::Degraded, e, 0, 0, "%s assumed (kaos.isa=)",
                  ext_name(Ext(e)));
    if (f.opt.cbom != 0)
        r.add(ReportKind::ExtAssumed, Severity::Degraded, u32(Ext::zicbom), f.opt.cbom, 0,
              "cbom %u assumed (kaos.cbom=)", unsigned(f.opt.cbom));

    const HartFacts& boot = f.harts[f.boot_index];
    for (const Optional& o : OPTIONAL_EXTS) {
        bool absent = !boot.ext.has(o.ext);
        if (o.ext == Ext::zicbom && boot.cbom == 0)
            absent = true;   // §4.9: no block size, no use
        if (!absent)
            continue;
        Severity sev = o.sev;
        if (o.ext == Ext::zkr && f.rng_seed_len != 0)
            sev = Severity::Info;
        r.add(ReportKind::ExtAbsent, sev, u32(o.ext), 0, 0, "%s", o.text);
    }
    if (f.has_pcie && f.intc.kind != IntcKind::AiaMsi)
        r.add(ReportKind::ExtAbsent, Severity::Info, u32(Ext::ssaia), 0, 0, "no AIA: MSIs via wired lines");
    if (boot.cbom != 0 || boot.cboz != 0)
        r.add(ReportKind::CboBlock, Severity::Info, 0, boot.cbom, boot.cboz, "cbom %u cboz %u",
              unsigned(boot.cbom), unsigned(boot.cboz));

    const char* intc = f.intc.kind == IntcKind::Plic ? "PLIC" : f.intc.kind == IntcKind::AiaMsi ? "AIA" : "none";
    const u32 sources = f.intc.kind == IntcKind::Plic ? f.intc.plic_ndev : f.intc.aplic_sources;
    r.add(ReportKind::Intc, Severity::Info, 0, u64(f.intc.kind), sources, "%s, %u sources", intc, sources);
    if (f.intc.rejected != 0)
        r.add(ReportKind::IntcRejected, Severity::Degraded, 0, f.intc.rejected, 0, "rejected %x",
              f.intc.rejected);
    if (f.irq_specs_dropped != 0)
        r.add(ReportKind::IrqSpecsDropped, Severity::Degraded, 0, f.irq_specs_dropped, MAX_IRQ_SPECS,
              "%u interrupt specifiers dropped", f.irq_specs_dropped);

    if (f.console.kind == ConsoleKind::Ns16550)
        r.add(ReportKind::Console, Severity::Info, 0, f.console.base, 0, "UART at %llx",
              static_cast<unsigned long long>(f.console.base));
    else
        r.add(ReportKind::Console, Severity::Info, 0, 0, 1, "SBI console");
    if (f.cmdline_truncated)
        r.add(ReportKind::CmdlineTruncated, Severity::Degraded, 0, f.cmdline_len, CMDLINE_MAX,
              "command line truncated");
    if (f.initrd.size != 0)
        r.add(ReportKind::Initrd, Severity::Info, 0, f.initrd.base, f.initrd.size, "initrd %llu KiB",
              static_cast<unsigned long long>(f.initrd.size >> 10));
    else if (f.initrd_rejected)
        r.add(ReportKind::Initrd, Severity::Error, 0, 0, 0, "initrd rejected");
    r.add(ReportKind::Iommu, Severity::Unsupported, 0, 0, 0, "none driven: DMA trusted");
}

}  // namespace kaos::boot
