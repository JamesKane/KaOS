# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# LLDB commands for the kernel on QEMU's or a probe's GDB port (LLD-12.6 §4.11):
#   lldb kernel.elf -o "gdb-remote 1234" -o "command script import tools/lldb/kaos.py"
#   kaos-early [load_pa]   the boot code's symbols at the load address, before satp is written
#   kaos-late              and back at the link address
#   kaos-cores             each core's record, and what it runs
#   kaos-threads           every thread that exists
#   kaos-log [n]           the last n records of the system log (all that it has)
# Nothing is stopped by a lock here: the machine is. Every layout is the ELF's DWARF; the addresses
# are the kernel's own g_debug_view.
import lldb

QEMU_LOAD_PA = 0x80200000  # where QEMU's virt machine puts a kernel
EARLY = (".text.head", ".text.boot")


class Failed(Exception):
    pass


def member(value, name):
    m = value.GetChildMemberWithName(name)
    if not m.IsValid():
        raise Failed(f"no {name} in {value.GetTypeName()}")
    return m


def number(value):
    error = lldb.SBError()
    n = value.GetValueAsUnsigned(error)
    if error.Fail():
        raise Failed(f"{value.GetName()}: {error.GetCString()}; is satp written, and a core in the kernel?")
    return n


def field(value, *names):
    for n in names:
        value = member(value, n)
    return number(value)


def view(target):
    v = target.FindFirstGlobalVariable("g_debug_view")
    if not v.IsValid():
        raise Failed("this ELF has no g_debug_view: it is not the kernel, or has no DWARF")
    return v


def at(target, name, address, type_):
    v = target.CreateValueFromAddress(name, lldb.SBAddress(address, target), type_)
    if not v.IsValid():
        raise Failed(f"nothing at {address:#x}")
    return v


def pointee(value):
    return value.GetType().GetPointeeType()


def text(target, address, size):
    error = lldb.SBError()
    data = target.GetProcess().ReadMemory(address, size, error)
    if error.Fail():
        raise Failed(f"{address:#x}: {error.GetCString()}")
    return data


def printable(data):
    return "".join(chr(b) if 32 <= b < 127 else "?" for b in data.split(b"\0")[0])


def enum_name(value):
    return (value.GetValue() or str(value.GetValueAsUnsigned())).split("::")[-1]


def threads(target):
    v = view(target)
    objects = member(v, "objects").Dereference()
    arena = member(objects, "arenas").GetChildAtIndex(field(v, "thread_kind"), lldb.eNoDynamicValues, True)
    base, size = field(arena, "base"), field(arena, "slot_bytes")
    slot = pointee(member(v, "thread"))
    for i in range(1, field(arena, "hwm")):
        t = at(target, f"thread{i}", base + i * size, slot)
        if field(t, "header", "koid") != 0:
            yield i, t


def thread_line(target, index, t):
    name = member(t, "name")
    return (f"{field(t, 'header', 'koid'):>8} {index:>5} {field(t, 'domain'):>6} {field(t, 'core'):>4} "
            f"{enum_name(member(t, 'state')):<10} {field(t, 'eff_prio'):>4} {field(t, 'stop_count'):>4} "
            f"{printable(text(target, name.GetLoadAddress(), name.GetByteSize()))}")


def cores(target, out):
    v = view(target)
    record = pointee(member(v, "core0"))
    named = {t.GetLoadAddress(): i for i, t in threads(target)}
    print(f"{'core':>4} {'hart':>4} {'record':<18} {'current':<18} {'thread':>6} frame", file=out)
    for i in range(target.GetProcess().GetNumThreads()):  # a core each
        a = field(v, "core0") if i == 0 else field(v, "core1") + (i - 1) * field(v, "core_stride")
        try:
            c = at(target, f"core{i}", a, record)
            current = field(c, "current")
            print(f"{field(c, 'index'):>4} {field(c, 'hartid'):>4} {a:#018x} {current:#018x} "
                  f"{named.get(current, '-'):>6} {field(c, 'cur_frame'):#018x}", file=out)
        except Failed:
            print(f"{i:>4}    - {a:#018x} not mapped", file=out)


def log(target, out, most):
    v = view(target)
    head = member(v, "log").Dereference().Dereference()
    if number(member(v, "log").Dereference()) == 0:
        raise Failed("the log has no pages yet")
    slots, size, following = field(head, "nslots"), field(head, "slot_size"), field(head, "next_seq")
    first = max(1, following - min(slots, most or slots))
    slot = target.FindFirstType("kaos_log_slot")
    if not slot.IsValid():
        raise Failed("no kaos_log_slot in the DWARF")
    begun = True
    for seq in range(first, following):
        s = at(target, "slot", head.GetLoadAddress() + field(v, "log_slots") + seq % slots * size, slot)
        if field(s, "seq") != seq:
            continue
        line = text(target, member(s, "text").GetLoadAddress(), field(s, "len")) if field(s, "len") else b""
        if begun:
            out.write(f"[{field(s, 'time_ns') / 1e9:12.6f} {field(s, 'core'):>2}] ")
        begun = line.endswith(b"\n")
        out.write("".join(chr(b) if 32 <= b < 127 or b in (9, 10) else "?" for b in line))
    if not begun:
        out.write("\n")


def place(target, where):
    module = target.GetModuleAtIndex(0)
    base = module.FindSection(EARLY[0]).GetFileAddress()
    for name in EARLY:
        section = module.FindSection(name)
        if not section.IsValid():
            raise Failed(f"no {name} in the ELF")
        error = target.SetSectionLoadAddress(section, where + section.GetFileAddress() - base)
        if error.Fail():
            raise Failed(error.GetCString())
    return base


def command(does):
    def run(debugger, words, exe_ctx, result, _internal):
        try:
            does(exe_ctx.GetTarget(), words.split(), result)
        except (Failed, ValueError) as e:
            result.SetError(str(e))
    return run


@command
def kaos_early(target, words, out):
    pa = int(words[0], 0) if words else QEMU_LOAD_PA
    place(target, pa)
    print(f"{' and '.join(EARLY)} at {pa:#x}", file=out)


@command
def kaos_late(target, _words, out):
    base = target.GetModuleAtIndex(0).FindSection(EARLY[0]).GetFileAddress()
    place(target, base)
    print(f"{' and '.join(EARLY)} at {base:#x}", file=out)


@command
def kaos_cores(target, _words, out):
    cores(target, out)


@command
def kaos_threads(target, _words, out):
    print(f"{'koid':>8} {'index':>5} {'domain':>6} {'core':>4} {'state':<10} {'prio':>4} {'stop':>4} name", file=out)
    for i, t in threads(target):
        print(thread_line(target, i, t), file=out)


@command
def kaos_log(target, words, out):
    log(target, out, int(words[0], 0) if words else 0)


def __lldb_init_module(debugger, _internal):
    for name in ("early", "late", "cores", "threads", "log"):
        debugger.HandleCommand(f"command script add -o -f {__name__}.kaos_{name} kaos-{name}")
