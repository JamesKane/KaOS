// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Where `init` begins: on KaOS from start.S, on a host from libsys-host (LLD-12.2 §4.2).
#include <kaos/abi/start.h>
#include <kaos/abi/support.h>

namespace kaos::init {
[[noreturn]] void init_main(const kaos_start_info* start, const kaos_support_page* support);
void set_stack_guard(uint64_t value);
} // namespace kaos::init

#if defined(__riscv)
extern "C" {
extern uint64_t __stack_chk_guard;
uint64_t __stack_chk_guard = 0x5AFE57AC00;
[[noreturn]] void __stack_chk_fail(void);
void __stack_chk_fail(void)
{
	__builtin_trap();
}
[[noreturn]] void init_entry(const kaos_start_info* start, const kaos_support_page* support);
void init_entry(const kaos_start_info* start, const kaos_support_page* support)
{
	kaos::init::init_main(start, support);
}
}
// Only a function that never returns may call it.
void kaos::init::set_stack_guard(uint64_t value)
{
	__stack_chk_guard = value & ~uint64_t{0xFF};
}
#else
extern "C" void kaos_host_main(uint64_t a0, uint64_t a1)
{
	kaos::init::init_main(reinterpret_cast<const kaos_start_info*>(a0),
	                      reinterpret_cast<const kaos_support_page*>(a1));
}
void kaos::init::set_stack_guard(uint64_t /*value*/)
{
}
#endif
