// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <kaos/abi/structs.h>
#include <kaos/driver/sys_platform.hpp>

namespace kaos::driver {

using service::kcall;

namespace {

constexpr uint32_t kReadWrite = uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE;

uint64_t map(kaos_handle_t memory, uint64_t pages)
{
	return kcall(KAOS_SYS_VM_MAP, service::self().startup.slot(KAOS_SLOT_DOMAIN), memory, 0, pages,
	             0, kReadWrite)
	    .r1;
}
void unmap(uint64_t at, uint64_t pages)
{
	if (at != 0) {
		(void)kcall(KAOS_SYS_VM_UNMAP, service::self().startup.slot(KAOS_SLOT_DOMAIN), at, pages);
	}
}
uint32_t log2_up(uint64_t v)
{
	return v <= 1 ? 0 : 64 - static_cast<uint32_t>(__builtin_clzll(v - 1));
}

} // namespace

Status SysPlatform::open(kaos_handle_t lease, std::span<const kaos_device_range> ranges,
                         std::span<const kaos_device_line> lines,
                         std::span<const kaos_device_stream> streams)
{
	lease_ = lease;
	ranges_ = ranges;
	lines_ = lines;
	ids_ = streams;
	if (streams.size() > kStreams) {
		return Status::BadRequest;
	}
	for (size_t i = 0; i < streams.size(); i++) {
		const kaos_sysret r = kcall(KAOS_SYS_LEASE, KAOS_LEASE_OP_STREAM, lease, streams[i].id);
		if (r.status != KAOS_OK) {
			return status_of(r.status);
		}
		streams_[i] = r.r1;
		kaos_cap_info info{};
		(void)kcall(KAOS_SYS_CAP_INFO, r.r1, reinterpret_cast<uint64_t>(&info));
		coherent_[i] = (info.aux1 & KAOS_STREAM_AUX1_COHERENT) != 0;
	}
	return Status::Ok;
}

Expected<uintptr_t> SysPlatform::window(uint32_t range, uint32_t bytes) const
{
	if (range >= ranges_.size()) {
		return {Status::NotFound, 0};
	}
	// The size is that of the pages: a tree may say less than a block has.
	const kaos_device_range& r = ranges_[range];
	const uint64_t in = r.base % kPageBytes,
	               pages = (in + (r.size == 0 ? 1 : r.size) + kPageBytes - 1) / kPageBytes;
	if (pages * kPageBytes - in < bytes) {
		return {Status::TooSmall, 0};
	}
	kaos_sysret w = kcall(KAOS_SYS_LEASE, KAOS_LEASE_OP_WINDOW, lease_, r.base - in, pages);
	if (w.status != KAOS_OK) {
		return {status_of(w.status), 0};
	}
	const uint64_t at = map(w.r1, pages);
	service::close(w.r1); // its mapping keeps it
	return {at != 0 ? Status::Ok : Status::NoMemory, at + in};
}

Expected<SysLine> SysPlatform::line(uint32_t i) const
{
	if (i >= lines_.size()) {
		return {Status::NotFound, {}};
	}
	const kaos_sysret r = kcall(KAOS_SYS_LEASE, KAOS_LEASE_OP_LINE, lease_, lines_[i].source);
	return {status_of(r.status), SysLine(r.r1)};
}

Expected<DmaRegion> SysPlatform::dma(uint32_t stream, DmaKind kind, size_t bytes,
                                     DmaLimits limits) const
{
	const kaos_support_page& s = *service::self().support;
	if (stream >= ids_.size() || bytes == 0) {
		return {Status::NotFound, {}};
	}
	const bool shared = kind == DmaKind::Shared, coherent = coherent_[stream];
	if (shared && bytes > KAOS_STREAM_SYNC_MAX) {
		return {Status::Limit, {}};
	}
	uint64_t flags = uint64_t{KAOS_MEM_EAGER} | KAOS_MEM_WITHIN_REACH;
	if (limits.run > kPageBytes || limits.align > kPageBytes) {
		flags |= KAOS_MEM_CONTIGUOUS;
	}
#ifndef KAOS_DRIVER_FLAW_CACHED_RING
	if (shared && !coherent) {
		if ((s.platform_flags & KAOS_PLAT_SVPBMT) == 0) {
			return {Status::Unsupported, {}}; // two owners in one block of the cache
		}
		flags |= KAOS_MEM_ATTR_UNCACHED;
	}
#endif
	const uint64_t pages = (bytes + kPageBytes - 1) / kPageBytes,
	               chunks = (pages + kAttachPages - 1) / kAttachPages,
	               table_pages = ((pages + chunks) * 8 + kPageBytes - 1) / kPageBytes;
	DmaRegion m;
	const uint64_t align = limits.align / kPageBytes;
	const kaos_sysret made =
	    kcall(KAOS_SYS_MEM_CREATE, pages, flags, log2_up(align), streams_[stream]);
	m.memory = made.r1;
	kaos_handle_t table = kcall(KAOS_SYS_MEM_CREATE, table_pages, KAOS_MEM_EAGER).r1;
	const uint64_t at = m.memory != 0 ? map(m.memory, pages) : 0;
	auto* const words = reinterpret_cast<uint64_t*>(table != 0 ? map(table, table_pages) : 0);
	service::close(table);
	m.data = reinterpret_cast<std::byte*>(at);
	m.size = pages * kPageBytes;
	m.kind = kind;
	m.stream = streams_[stream];
	m.addresses = words;
	m.attachments = words != nullptr ? words + pages : nullptr;
	m.block = s.cbom_block_size > 64 ? s.cbom_block_size : 64;
	const uint32_t mine = uint32_t{KAOS_USER_CBO_CLEAN} | KAOS_USER_CBO_FLUSH;
	m.upkeep = coherent || (shared && (flags & KAOS_MEM_ATTR_UNCACHED) != 0) ? Upkeep::None
	           : (s.user_cbo & mine) == mine                                 ? Upkeep::User
	                                                                         : Upkeep::Kernel;
	uint64_t done = 0;
	uint64_t status = made.status != KAOS_OK        ? made.status
	                  : at == 0 || words == nullptr ? uint64_t{KAOS_NO_MEMORY}
	                                                : uint64_t{KAOS_OK};
	for (; status == KAOS_OK && done < chunks; done++) {
		const uint64_t first = done * kAttachPages;
		const kaos_attach_req q{
		    .memory = m.memory,
		    .first_page = first,
		    .page_count = pages - first < kAttachPages ? pages - first : kAttachPages,
		    .direction = uint32_t{KAOS_ATTACH_DEVICE_READS} | KAOS_ATTACH_DEVICE_WRITES,
		    .reserved = 0};
		const kaos_sysret r =
		    kcall(KAOS_SYS_LEASE, KAOS_LEASE_OP_ATTACH, m.stream, reinterpret_cast<uint64_t>(&q),
			      reinterpret_cast<uint64_t>(words + first));
		status = r.status;
		words[pages + done] = r.r1;
	}
	const Status s1 = status == KAOS_OK ? usable(m, limits) : status_of(status);
	if (s1 == Status::Ok) {
		return {s1, m};
	}
	for (uint64_t i = 0; i < done; i++) {
		(void)kcall(KAOS_SYS_LEASE, KAOS_LEASE_OP_DETACH, m.stream, words[pages + i]);
	}
	unmap(at, pages);
	unmap(reinterpret_cast<uint64_t>(words), table_pages);
	service::close(m.memory);
	return {s1, {}};
}

void SysPlatform::drop(DmaRegion& m)
{
	const uint64_t pages = m.size / kPageBytes, chunks = (pages + kAttachPages - 1) / kAttachPages;
	for (uint64_t i = 0; i < chunks; i++) {
		(void)kcall(KAOS_SYS_LEASE, KAOS_LEASE_OP_DETACH, m.stream, m.attachments[i]);
	}
	unmap(reinterpret_cast<uint64_t>(m.data), pages);
	unmap(reinterpret_cast<uint64_t>(m.addresses),
	      ((pages + chunks) * 8 + kPageBytes - 1) / kPageBytes);
	service::close(m.memory);
	m = {};
}

Status SysPlatform::kernel_sync(const DmaRegion& m, Range r, Way way)
{
	const uint64_t how = way == Way::BeforeRead    ? uint64_t{KAOS_SYNC_TO_DEVICE}
	                     : way == Way::BeforeWrite ? uint64_t{KAOS_SYNC_BEFORE_DEVICE_WRITE}
	                                               : uint64_t{KAOS_SYNC_AFTER_DEVICE_WRITE};
	constexpr size_t kChunk = kAttachPages * kPageBytes;
	while (r.length != 0) {
		const size_t in = r.offset % kChunk, n = kChunk - in < r.length ? kChunk - in : r.length;
		const kaos_sysret s = kcall(KAOS_SYS_LEASE, KAOS_LEASE_OP_STREAM_SYNC, m.stream,
		                            m.attachments[r.offset / kChunk], in, n, how);
		if (s.status != KAOS_OK) {
			return status_of(s.status);
		}
		r.offset += n;
		r.length -= n;
	}
	return Status::Ok;
}

} // namespace kaos::driver
