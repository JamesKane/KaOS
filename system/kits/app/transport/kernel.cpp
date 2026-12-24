// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "kernel.hpp"

#include <algorithm>
#include <cstring>
#include <kaos/abi/calls.h>
#include <kaos/abi/syscall.h>

namespace BPrivate {

namespace {

constexpr uint32 kReadWrite = uint32{KAOS_PROT_READ} | KAOS_PROT_WRITE;

kaos_sysret sys(uint64 number, uint64 a0 = 0, uint64 a1 = 0, uint64 a2 = 0, uint64 a3 = 0,
                uint64 a4 = 0, uint64 a5 = 0)
{
	return kaos_syscall(number, a0, a1, a2, a3, a4, a5);
}
status_t status_of_kernel(uint64 status)
{
	switch (status) {
	case KAOS_OK:
		return B_OK;
	case KAOS_NO_RIGHTS:
		return B_PERMISSION_DENIED;
	case KAOS_NO_MEMORY:
	case KAOS_LIMIT:
		return B_NO_MEMORY;
	case KAOS_TIMED_OUT:
		return B_TIMED_OUT;
	case KAOS_BUSY:
	case KAOS_WOULD_BLOCK:
		return B_WOULD_BLOCK;
	case KAOS_INVALID:
		return B_BAD_VALUE;
	default: // REVOKED, CANCELED, BAD_HANDLE: nobody is there
		return B_BAD_PORT_ID;
	}
}

} // namespace

Mapping::~Mapping()
{
	if (at_ != nullptr) {
		(void)sys(KAOS_SYS_VM_UNMAP, own_domain(), reinterpret_cast<uint64>(at_), pages_);
	}
}

void Letter::clear()
{
	for (uint32 i = 0; received && i < caps; i++) {
		(void)take(i);
	}
	count = caps = 0;
	received = false;
}
void Letter::receive(uint64 meta)
{
	clear();
	count = std::min(kaos_meta_words(meta), kCallWords);
	caps = std::min(kaos_meta_recv_caps(meta), count);
	received = true;
	std::memcpy(words, message_words(), count * sizeof(uint64));
}
uint64 Letter::send() const
{
	std::memcpy(message_words(), words, count * sizeof(uint64));
	return kaos_meta(count, caps);
}

Deadline call_deadline(Deadline program)
{
	const uint64 now = now_ns();
	const uint64 last = now + ns_of(kCallTime);
	const uint64 soon = now + ns_of(kPrompt);
	return program == kForEver ? last : std::clamp(program, soon, last);
}

Called call(kaos_handle_t badge, uint64 tag, Letter& letter, Deadline until, bool prompt)
{
	constexpr uint64 kAgain = 1'000'000;
	for (;;) {
		const uint64 meta = letter.send() | (kTransportFlaws.unbounded ? 0 : KAOS_META_BOUNDED);
		const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_CALL, badge, tag, meta, until, 0);
		if (r.status == KAOS_BUSY && !prompt && (until == kForEver || now_ns() + kAgain < until)) {
			(void)snooze(kAgain / 1000);
			continue;
		}
		if (r.status == KAOS_OK) {
			letter.receive(r.r2);
		} else {
			letter.clear();
		}
		return {.status = r.status, .tag = r.r1};
	}
}

status_t status_of(const Called& called)
{
	if (!called.ok()) {
		return status_of_kernel(called.status);
	}
	switch (called.tag) {
	case kDone:
		return B_OK;
	case kBadRequest:
		return B_BAD_VALUE;
	case kNotAllowed:
		return B_NOT_ALLOWED;
	case kNotFound:
		return B_BAD_PORT_ID;
	case kNoMemory:
	case kLimit:
		return B_NO_MEMORY;
	case kWouldBlock:
		return B_WOULD_BLOCK;
	case kUnsupported:
		return B_NOT_SUPPORTED;
	default: // it does not speak our language
		return B_BAD_PORT_ID;
	}
}

bool facts_of(kaos_handle_t handle, kaos_cap_info& info)
{
	info = {};
	return sys(KAOS_SYS_CAP_INFO, handle, reinterpret_cast<uint64>(&info)).status == KAOS_OK;
}
status_t copy_with(kaos_handle_t handle, uint32 rights, Handle& copy)
{
	const kaos_sysret r = sys(KAOS_SYS_CAP_COPY, handle, rights);
	if (r.status == KAOS_OK) {
		copy = Handle(r.r1);
	}
	return status_of_kernel(r.status);
}

namespace {

status_t map(kaos_handle_t memory, uint64 pages, uint32 access, Mapping& mapping)
{
	const kaos_sysret r = sys(KAOS_SYS_VM_MAP, own_domain(), memory, 0, pages, 0, access);
	if (r.status == KAOS_OK) {
		mapping = Mapping(reinterpret_cast<std::byte*>(r.r1), pages);
	}
	return r.status == KAOS_OK ? B_OK : B_NO_MEMORY;
}

} // namespace

status_t make_memory(size_t bytes, Handle& memory, Mapping& mapping)
{
	const uint64 pages = (bytes + kPageSize - 1) / kPageSize;
	const kaos_sysret made = sys(KAOS_SYS_MEM_CREATE, pages, KAOS_MEM_EAGER);
	if (made.status != KAOS_OK) {
		return B_NO_MEMORY;
	}
	memory = Handle(made.r1);
	if (const status_t status = map(memory.get(), pages, kReadWrite, mapping); status != B_OK) {
		return status;
	}
	return sys(KAOS_SYS_MEM, KAOS_MEM_OP_SEAL, memory.get()).status == KAOS_OK ? B_OK : B_NO_MEMORY;
}
status_t map_theirs(kaos_handle_t memory, size_t bytes, Mapping& mapping)
{
	const uint64 pages = (bytes + kPageSize - 1) / kPageSize;
	kaos_cap_info info{};
	if (!facts_of(memory, info) || info.kind != KAOS_KIND_MEMORY || info.aux0 != pages ||
	    (info.aux1 & KAOS_MEM_SEALED) == 0 || (info.rights & KAOS_RIGHT_MAP_READ) == 0) {
		return B_BAD_VALUE;
	}
	return map(memory, pages, KAOS_PROT_READ, mapping);
}
status_t make_bell(kaos_handle_t signal, uint64 bits, Handle& ringer)
{
	const kaos_sysret r = sys(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_CREATE, signal, bits);
	if (r.status != KAOS_OK) {
		return B_NO_MEMORY;
	}
	close_handle(r.r1); // nobody watches it
	ringer = Handle(r.r2);
	return B_OK;
}
void ring(const Handle& bell)
{
	(void)sys(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_RING, bell.get());
}

} // namespace BPrivate
