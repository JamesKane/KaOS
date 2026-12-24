// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Memory that two programs share, each of which may be hostile (LLD-05.5 §4.2): it is mapped only
// if it is sealed and there, for else the other could take it away under the reader.
#pragma once

#include <cstddef>
#include <kaos/abi/kinds.h>
#include <kaos/abi/rights.h>
#include <kaos/abi/structs.h>
#include <kaos/service/service.hpp>

namespace kaos::service {

struct Mapped {
	kaos_handle_t memory = 0; // this program's own; 0 for another's
	std::byte* at = nullptr;
	size_t size = 0;

	bool map(kaos_handle_t of, size_t bytes, uint32_t prot)
	{
		at = reinterpret_cast<std::byte*>(kcall(KAOS_SYS_VM_MAP,
		                                        self().startup.slot(KAOS_SLOT_DOMAIN), of, 0,
		                                        bytes / 4096, 0, prot)
		                                      .r1);
		size = at != nullptr ? bytes : 0;
		return at != nullptr;
	}
	// New and zero. It is to be sealed once it is filled.
	bool make(size_t bytes)
	{
		memory = kcall(KAOS_SYS_MEM_CREATE, bytes / 4096, KAOS_MEM_EAGER).r1;
		if (memory != 0 && map(memory, bytes, uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE)) {
			return true;
		}
		close(memory);
		return false;
	}
	bool seal() const { return kcall(KAOS_SYS_MEM, KAOS_MEM_OP_SEAL, memory).status == KAOS_OK; }
	// Another's, which must have that size. The handle stays the caller's.
	bool take(kaos_handle_t of, size_t bytes, uint32_t prot)
	{
		kaos_cap_info i{};
		constexpr uint64_t kWant = uint64_t{KAOS_MEM_SEALED} | KAOS_MEM_EAGER;
		return kcall(KAOS_SYS_CAP_INFO, of, reinterpret_cast<uint64_t>(&i)).status == KAOS_OK &&
		       i.kind == KAOS_KIND_MEMORY && i.aux0 == bytes / 4096 && (i.aux1 & kWant) == kWant &&
		       map(of, bytes, prot);
	}
	void drop()
	{
		if (at != nullptr) {
			(void)kcall(KAOS_SYS_VM_UNMAP, self().startup.slot(KAOS_SLOT_DOMAIN),
			            reinterpret_cast<uint64_t>(at), size / 4096);
		}
		close(memory);
		at = nullptr;
		size = 0;
	}
};
// A handle for another program. INSPECT: it looks whether the memory is sealed.
inline kaos_handle_t copy_for(kaos_handle_t memory, bool writes)
{
	return kcall(KAOS_SYS_CAP_COPY, memory,
	             uint32_t{KAOS_RIGHT_MAP_READ} | KAOS_RIGHT_INSPECT | KAOS_RIGHT_GRANT |
	                 (writes ? uint32_t{KAOS_RIGHT_MAP_WRITE} : 0U))
	    .r1;
}

} // namespace kaos::service
