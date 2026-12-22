// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// SBI calls (EID in a7, FID in a6, error and value back in a0 and a1). The legacy console is
// sbi_early.hpp's.
#pragma once

#include "layout.hpp"

namespace kaos::crucible {

inline constexpr u64 EID_BASE = 0x10, EID_HSM = 0x48534D, EID_TIME = 0x54494D45, EID_IPI = 0x735049,
                     EID_RFENCE = 0x52464E43, EID_SRST = 0x53525354, EID_DBCN = 0x4442434E;

// HSM's functions and the hart states hart_get_status returns.
inline constexpr u64 HSM_HART_START = 0, HSM_HART_STOP = 1, HSM_HART_GET_STATUS = 2;
inline constexpr long HSM_STARTED = 0, HSM_STOPPED = 1;

struct SbiRet {
	long error, value;
};

inline SbiRet sbi_call(u64 eid, u64 fid, u64 a0 = 0, u64 a1 = 0, u64 a2 = 0)
{
	register u64 r0 asm("a0") = a0;
	register u64 r1 asm("a1") = a1;
	register u64 r2 asm("a2") = a2;
	register u64 r6 asm("a6") = fid;
	register u64 r7 asm("a7") = eid;
	asm volatile("ecall" : "+r"(r0), "+r"(r1) : "r"(r2), "r"(r6), "r"(r7) : "memory");
	return {long(r0), long(r1)};
}

} // namespace kaos::crucible
