// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What a pipe is made of in the kernel (LLD-10.4 §3.3): each end has four handles, in the order of
// the table there. For libroot's pipes and for a terminal's.
#pragma once

#include <kaos/abi/rights.h>
#include <kaos/abi/structs.h>
#include <kaos/pipe/user_world.hpp>
#include <kaos/service/call.hpp>

namespace kaos::pty {

enum PipeHandle : std::uint32_t { kMemory, kSignal, kManager, kRinger, kPipeHandles };
inline constexpr std::uint64_t kPipeBit = 1; // of its signals
inline constexpr std::size_t kPipeBytes = pipe::Layout<pipe::Standard>::kSize;

struct PipeHandles {
	kaos_handle_t at[kPipeHandles]{};
	void close()
	{
		for (kaos_handle_t& h : at) {
			service::close(h);
		}
	}
};

constexpr std::uint32_t pipe_rights(bool writer, std::uint32_t which)
{
	switch (which) {
	case kMemory:
		return std::uint32_t{KAOS_RIGHT_MAP_READ} | KAOS_RIGHT_MAP_WRITE | KAOS_RIGHT_GRANT;
	case kSignal: // a writer that gives chunks back rings for the other writers
		return std::uint32_t{KAOS_RIGHT_WAIT} | KAOS_RIGHT_GRANT |
		       (writer ? std::uint32_t{KAOS_RIGHT_RAISE} : 0);
	case kManager:
		return std::uint32_t{KAOS_RIGHT_MANAGE} | KAOS_RIGHT_GRANT | KAOS_RIGHT_INSPECT;
	default:
		return std::uint32_t{KAOS_RIGHT_SIGNAL} | KAOS_RIGHT_GRANT;
	}
}

// Nobody holds the other end any more. It stays so.
inline bool peer_gone(const PipeHandles& end)
{
	kaos_cap_info info{};
	return service::kcall(KAOS_SYS_CAP_INFO, end.at[kManager],
	                      reinterpret_cast<std::uint64_t>(&info))
	               .status == KAOS_OK &&
	       (info.aux0 & KAOS_WS_PEER_GONE) != 0;
}
inline void ring(const PipeHandles& end, bool writer, pipe::Side side)
{
	if ((side == pipe::Side::Writers) == writer) {
		(void)service::kcall(KAOS_SYS_SIGNAL_RAISE, end.at[kSignal], kPipeBit);
	} else {
		(void)service::kcall(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_RING, end.at[kRinger]);
	}
}

inline std::byte* map_pipe(kaos_handle_t domain, kaos_handle_t memory)
{
	return reinterpret_cast<std::byte*>(
	    service::kcall(KAOS_SYS_VM_MAP, domain, memory, 0, kPipeBytes / 4096, 0,
		               std::uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE)
	        .r1);
}
inline void unmap_pipe(kaos_handle_t domain, std::byte* at)
{
	(void)service::kcall(KAOS_SYS_VM_UNMAP, domain, reinterpret_cast<std::uint64_t>(at),
	                     kPipeBytes / 4096);
}

// Both ends of a new pipe, or none and the kernel's status.
inline std::uint64_t make_pipe(kaos_handle_t domain, PipeHandles& reader, PipeHandles& writer)
{
	std::uint64_t status = KAOS_OK;
	const auto made = [&](const kaos_sysret& r) {
		status = status == KAOS_OK ? r.status : status;
		return status == KAOS_OK ? r : kaos_sysret{};
	};
	reader.at[kMemory] = made(service::kcall(KAOS_SYS_MEM_CREATE, kPipeBytes / 4096)).r1;
	reader.at[kSignal] = made(service::kcall(KAOS_SYS_SIGNAL_CREATE)).r1;
	writer.at[kSignal] = made(service::kcall(KAOS_SYS_SIGNAL_CREATE)).r1;
	if (status == KAOS_OK) {
		writer.at[kMemory] =
		    made(service::kcall(KAOS_SYS_CAP_COPY, reader.at[kMemory], pipe_rights(true, kMemory)))
		        .r1;
		const kaos_sysret data = made(service::kcall(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_CREATE,
		                                             reader.at[kSignal], kPipeBit));
		reader.at[kManager] = data.r1;
		writer.at[kRinger] = data.r2;
		const kaos_sysret space = made(service::kcall(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_CREATE,
		                                              writer.at[kSignal], kPipeBit));
		writer.at[kManager] = space.r1;
		reader.at[kRinger] = space.r2;
	}
	// Whoever has the pipe later may not end it for others.
	for (const std::uint32_t which : {kMemory, kSignal}) {
		if (status == KAOS_OK) {
			(void)made(service::kcall(KAOS_SYS_CAP_ATTENUATE, reader.at[which],
			                          pipe_rights(false, which)));
		}
	}
	if (status == KAOS_OK) {
		(void)made(
		    service::kcall(KAOS_SYS_CAP_ATTENUATE, writer.at[kSignal], pipe_rights(true, kSignal)));
	}
	std::byte* const at = status == KAOS_OK ? map_pipe(domain, reader.at[kMemory]) : nullptr;
	if (at != nullptr) {
		(void)pipe::UserQueue::format({at, kPipeBytes});
		unmap_pipe(domain, at);
		return KAOS_OK;
	}
	reader.close();
	writer.close();
	return status == KAOS_OK ? std::uint64_t{KAOS_NO_MEMORY} : status;
}

} // namespace kaos::pty
