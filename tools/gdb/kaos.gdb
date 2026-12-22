# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# GDB commands for the kernel (LLD-12.6 §4.11); tools/lldb/kaos.py has them all, and says more:
#   gdb kernel.elf -ex "target remote :1234" -x tools/gdb/kaos.gdb
set pagination off

define kaos-cores
  set $v = &g_debug_view
  set $i = 0
  while $i < $_inferior_thread_count
    if $i == 0
      set $c = $v->core0
    else
      set $c = (typeof($v->core0)) ($v->core1 + ($i - 1) * $v->core_stride)
    end
    printf "core %lu hart %lu current 0x%lx frame 0x%lx\n", $c->index, $c->hartid, $c->current, $c->cur_frame
    set $i = $i + 1
  end
end
document kaos-cores
Each core's record, and what it runs.
end

define kaos-threads
  set $v = &g_debug_view
  set $a = $v->objects->arenas[$v->thread_kind]
  set $i = 1
  while $i < $a->hwm
    set $t = (typeof($v->thread)) ($a->base + $i * $a->slot_bytes)
    if $t->header.koid != 0
      printf "thread %lu index %u domain %u core %u prio %u stop %u ", $t->header.koid, $i, $t->domain, $t->core, $t->eff_prio, $t->stop_count
      output $t->state
      printf " %s\n", $t->name
    end
    set $i = $i + 1
  end
end
document kaos-threads
Every thread that exists.
end

define kaos-log
  set $v = &g_debug_view
  set $h = *$v->log
  set $n = $h->next_seq
  set $q = $n > $h->nslots ? $n - $h->nslots : 1
  while $q < $n
    set $s = (struct kaos_log_slot *) ((unsigned long) $h + $v->log_slots + $q % $h->nslots * $h->slot_size)
    set $k = 0
    while $s->seq == $q && $k < $s->len
      printf "%c", $s->text[$k]
      set $k = $k + 1
    end
    set $q = $q + 1
  end
end
document kaos-log
The system log, as far back as it goes.
end
