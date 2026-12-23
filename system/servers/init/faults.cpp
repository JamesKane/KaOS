// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A fault that `init` answers itself (LLD-03.7 §4.8): the crash, the registers, 32 frames and the
// images go to the kernel's log, and the team ends. The other threads are not stopped.
#include "init.hpp"

#include <kaos/crash/crash.hpp>

namespace kaos::init {

namespace {

constexpr uint32_t kFrames = 32;

bool read_team(void* domain, uint64_t at, uint64_t* out, uint32_t words)
{
	return kcall(KAOS_SYS_DEBUG, KAOS_DEBUG_OP_MEM_READ, *static_cast<kaos_handle_t*>(domain), at,
	             reinterpret_cast<uint64_t>(out), words)
	           .status == KAOS_OK;
}

} // namespace

// The lock is held: the text and the images are here once.
uint64_t Init::report(kaos_handle_t domain, kstd::StrView name, kaos_koid_t koid,
                      const uint64_t* words)
{
	static constinit char memory[12 * 1024]{};
	static constinit crash::Images images{};
	service::Text text(memory, sizeof memory);
	crash::Crash c;
	c.program = name;
	c.team = koid;
	c.uptime = now();
	__builtin_memcpy(c.fault, words, sizeof c.fault);
	const crash::Reader read{.read = read_team, .context = &domain};

	kaos_regs regs{};
	kaos_handle_t thread =
	    domain != 0 ? kcall(KAOS_SYS_DEBUG, KAOS_DEBUG_OP_OPEN, domain, words[KAOS_FAULT_W_KOID]).r1
		            : 0;
	const bool known = thread != 0 && kcall(KAOS_SYS_DEBUG, KAOS_DEBUG_OP_REGS_GET, thread,
	                                        reinterpret_cast<uint64_t>(&regs))
	                                          .status == KAOS_OK;
	service::close(thread);
	c.regs = known ? &regs : nullptr;
	crash::write_crash(text, read, c);
	if (known) {
		images.find(read, crash::reg(regs, 4));
		crash::write_registers(text, regs, c.fault[KAOS_FAULT_W_KOID], "");
		text << "== backtrace thread " << c.fault[KAOS_FAULT_W_KOID] << "\n";
		crash::write_frames(text, read, images, regs, kFrames, "");
		crash::write_images(text, read, images);
	}
	text << "== end\n";
	for (size_t at = 0; at < text.size();) { // a call for each line
		size_t end = at;
		while (end < text.size() && text.data()[end] != '\n') {
			end++;
		}
		end = end < text.size() ? end + 1 : end;
		(void)kcall(KAOS_SYS_LOG_WRITE, reinterpret_cast<uint64_t>(text.data() + at), end - at);
		at = end;
	}
	return crash::exit_code(crash::signal_of(c.fault, known ? crash::reg(regs, 17) : 0));
}

// `service` below kServicesMax names one; else `record`, if the team is known at all.
void Init::answer_fault(uint64_t token, uint64_t* words, uint32_t service, Record* record,
                        kaos_koid_t koid)
{
	uint64_t fault[KAOS_KMSG_FAULT_WORDS];
	__builtin_memcpy(fault, words, sizeof fault);
	uint64_t code = 0;
	if (service < count_) {
		const launch::Team& team = services_[service].team;
		code = report(team.domain, table_[service].name, team.koid, fault);
	} else {
		code = report(record != nullptr ? record->domain : 0, "", koid, fault);
	}
	words[0] = code;
	(void)kcall(KAOS_SYS_IPC_REPLY, token, KAOS_VERDICT_KILL_DOMAIN, kaos_meta(1, 0));
}

} // namespace kaos::init
