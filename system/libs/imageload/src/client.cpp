// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <kaos/abi/calls.h>
#include <kaos/abi/ipc.h>
#include <kaos/abi/status.h>
#include <kaos/abi/syscall.h>
#include <kaos/loader/client.hpp>

namespace kaos::loader {

namespace {

constexpr uint32_t kBusyRetries = 5; // LLD-03.3 §4.5
constexpr uint64_t kBusyWaitNs = 10'000'000;

// A reply is another team's bytes until it has been looked at.
bool read_reply(const uint64_t* words, uint64_t meta, uint32_t flags, Image& out)
{
	const uint32_t count = kaos_meta_words(meta), caps = kaos_meta_recv_caps(meta);
	const auto segments = static_cast<uint8_t>(words[0]);
	if (count < KAOS_LOAD_REPLY_SEGMENTS || segments == 0 || segments > KAOS_STARTUP_SEGMENTS_MAX ||
	    caps < 2 || count != KAOS_LOAD_REPLY_SEGMENTS + segments * KAOS_LOAD_SEGMENT_WORDS + caps) {
		return false;
	}
	out.segment_count = segments;
	out.kind = static_cast<uint8_t>(words[0] >> 8);
	out.note_flags = static_cast<uint16_t>(words[0] >> 16);
	out.abi_version = static_cast<uint32_t>(words[0] >> 32);
	out.entry = words[1];
	out.id = words[2];
	__builtin_memcpy(out.digest, &words[3], sizeof out.digest);
	out.rsrc_size = words[7];
	for (uint32_t i = 0; i < segments; i++) {
		const uint64_t* const w = &words[KAOS_LOAD_REPLY_SEGMENTS + i * KAOS_LOAD_SEGMENT_WORDS];
		out.segments[i] = {.vaddr = w[0],
		                   .filesz = static_cast<uint32_t>(w[1]),
		                   .memsz = static_cast<uint32_t>(w[1] >> 32),
		                   .page = static_cast<uint32_t>(w[2]),
		                   .prot = static_cast<uint8_t>(w[2] >> 32 & 7),
		                   .memory = static_cast<uint8_t>(w[2] >> 40 & 1),
		                   .reserved = 0};
	}
	out.text = words[count - caps];
	out.image = words[count - caps + 1];
	out.rsrc = caps == 3 && (flags & KAOS_LOAD_RESOURCES) != 0 ? words[count - 1] : 0;
	out.rsrc_size = out.rsrc != 0 ? out.rsrc_size : 0;
	return true;
}

void wait_a_little(const kaos_support_page& support)
{
	const uint32_t word = 0;
	const uint64_t until = kaos_ticks_to_ns(&support, kaos_rdtime()) + kBusyWaitNs;
	(void)kaos_syscall(KAOS_SYS_ADDR_WAIT, reinterpret_cast<uint64_t>(&word), 0, until, 0, 0, 0);
}

// The request's words are written again for each try: a reply replaces them.
template <class Write>
uint32_t load_request(kaos_handle_t loader, const Caller& me, uint64_t tag, uint32_t flags,
                      Write write, Image& out, ErrorDetail& detail)
{
	const uint64_t* const words = me.words;
	for (uint32_t tries = 0;; tries++) {
		const uint64_t meta = write();
		const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_CALL, loader, tag, meta, 0, 0);
		if (r.status != KAOS_OK) {
			detail.word[0] = r.status;
			return KAOS_LOADER_IO;
		}
		if (r.r1 == KAOS_LOADER_BUSY && tries < kBusyRetries) {
			wait_a_little(*me.support);
			continue;
		}
		if (r.r1 != 0) {
			detail.word[0] = words[0];
			detail.word[1] = words[1];
			return static_cast<uint32_t>(r.r1);
		}
		return read_reply(words, r.r2, flags, out) ? 0 : uint32_t{KAOS_LOADER_BAD_REQUEST};
	}
}

} // namespace

uint32_t load(kaos_handle_t loader, const Caller& me, uint64_t volume, kaos_handle_t file,
              uint32_t flags, Image& out, ErrorDetail& detail)
{
	uint64_t* const words = me.words;
	return load_request(
	    loader, me, KAOS_LOADER_LOAD, flags,
	    [&] {
		    words[0] = flags;
		    words[1] = volume;
		    words[2] = file;
		    return kaos_meta(3, 1);
	    },
	    out, detail);
}

uint32_t load_boot(kaos_handle_t loader, const Caller& me, const char* name, uint32_t flags,
                   Image& out, ErrorDetail& detail)
{
	uint64_t length = 0;
	while (name[length] != 0) {
		if (++length > KAOS_LOAD_NAME_MAX) {
			return KAOS_LOADER_NO_FILE;
		}
	}
	uint64_t* const words = me.words;
	return load_request(
	    loader, me, KAOS_LOADER_LOAD_BOOT, flags,
	    [&] {
		    const auto count = static_cast<uint32_t>(2 + (length + 7) / 8);
		    words[0] = flags;
		    words[count - 1] = 0;
		    words[1] = length;
		    __builtin_memcpy(&words[2], name, length);
		    return kaos_meta(count, 0);
	    },
	    out, detail);
}

uint32_t release(kaos_handle_t loader, const Caller& me, uint64_t id)
{
	me.words[0] = id;
	const kaos_sysret r =
	    kaos_syscall_short(KAOS_SYS_IPC_CALL, loader, KAOS_LOADER_RELEASE, kaos_meta(1, 0), 0, 0);
	return r.status != KAOS_OK ? uint32_t{KAOS_LOADER_IO} : static_cast<uint32_t>(r.r1);
}

uint32_t open_session(kaos_handle_t loader, const Caller& me, uint32_t flags, kaos_koid_t team,
                      uint64_t exe, kaos_handle_t& badge)
{
	badge = 0;
	me.words[0] = flags;
	me.words[1] = team;
	me.words[2] = exe;
	const kaos_sysret r =
	    kaos_syscall_short(KAOS_SYS_IPC_CALL, loader, KAOS_LOADER_SESSION, kaos_meta(3, 0), 0, 0);
	if (r.status != KAOS_OK) {
		return KAOS_LOADER_IO;
	}
	if (r.r1 == 0) {
		if (kaos_meta_recv_caps(r.r2) != 1) {
			return KAOS_LOADER_BAD_REQUEST;
		}
		badge = me.words[kaos_meta_words(r.r2) - 1];
	}
	return static_cast<uint32_t>(r.r1);
}

} // namespace kaos::loader
