// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <kaos/abi/version.h>
#include <kaos/bootfs/blake3.hpp>
#include <kaos/startup.hpp>

namespace kaos {

namespace {

bool same(const char* a, const char* b)
{
	while (*a != 0 && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}

uint64_t length(const char* s)
{
	uint64_t n = 0;
	while (s[n] != 0) {
		n++;
	}
	return n;
}

struct Checker {
	const kaos_startup_header& h;
	const char* base;

	bool table(uint32_t offset, uint64_t count, uint64_t size, uint32_t align = 8) const
	{
		return count == 0 || (offset >= h.header_size && offset % align == 0 &&
		                      uint64_t{offset} + count * size <= h.total_size);
	}
	bool string(uint32_t offset) const
	{
#ifndef KAOS_STARTUP_FLAW_NO_STRING_BOUND
		return offset == 0 || (offset >= h.strings_off && offset - h.strings_off < h.strings_size);
#else
		return offset != 1;
#endif
	}
	bool strings(uint32_t offset, uint32_t count) const
	{
		const auto* const at = reinterpret_cast<const uint32_t*>(base + offset);
		for (uint32_t i = 0; i < count; i++) {
			if (at[i] == 0 || !string(at[i])) {
				return false;
			}
		}
		return true;
	}
};

StartupError check_strings(const Checker& c)
{
	const kaos_startup_header& h = c.h;
	if (!c.table(h.strings_off, h.strings_size, 1, 1) || h.strings_size == 0 ||
	    c.base[h.strings_off + h.strings_size - 1] != 0 || !c.string(h.exe_path) ||
	    !c.string(h.cwd_path) || !c.string(h.signature) || !c.strings(h.argv_off, h.argc) ||
	    !c.strings(h.envv_off, h.envc)) {
		return StartupError::BadString;
	}
	const auto* const slots = reinterpret_cast<const kaos_startup_slot*>(c.base + h.slots_off);
	for (uint32_t i = 0; i < h.slot_count; i++) {
		if (!c.string(slots[i].name)) {
			return StartupError::BadString;
		}
	}
	return StartupError::Ok;
}

StartupError check_entries(const Checker& c)
{
	const kaos_startup_header& h = c.h;
	const auto* const mounts = reinterpret_cast<const kaos_startup_mount*>(c.base + h.mounts_off);
	for (uint32_t i = 0; i < h.mount_count; i++) {
		if (mounts[i].path == 0 || !c.string(mounts[i].path)) {
			return StartupError::BadString;
		}
		if (mounts[i].slot >= h.slot_count) {
			return StartupError::BadSlot;
		}
	}
	const auto* const fds = reinterpret_cast<const kaos_startup_fd*>(c.base + h.fds_off);
	for (uint32_t i = 0; i < h.fd_count; i++) {
		if (uint32_t{fds[i].slot} + fds[i].slots > h.slot_count) {
			return StartupError::BadSlot;
		}
	}
	return StartupError::Ok;
}

} // namespace

const char* error_name(StartupError e)
{
	switch (e) {
	case StartupError::Ok:
		return "Ok";
	case StartupError::BadMagic:
		return "BadMagic";
	case StartupError::BadVersion:
		return "BadVersion";
	case StartupError::BadSize:
		return "BadSize";
	case StartupError::BadTable:
		return "BadTable";
	case StartupError::BadString:
		return "BadString";
	case StartupError::BadSlot:
		return "BadSlot";
	}
	return "?";
}

StartupError startup_open(const void* block, Startup& out)
{
	const auto& h = *static_cast<const kaos_startup_header*>(block);
	if (h.magic != KAOS_STARTUP_MAGIC) {
		return StartupError::BadMagic;
	}
	if (h.version != KAOS_STARTUP_VERSION || h.abi_version >> 16 != KAOS_ABI_MAJOR) {
		return StartupError::BadVersion;
	}
	if (h.header_size < sizeof h || h.header_size > h.total_size ||
	    h.total_size > KAOS_STARTUP_SIZE_MAX) {
		return StartupError::BadSize;
	}
	const Checker c{h, static_cast<const char*>(block)};
	if (h.slot_count < KAOS_STARTUP_SLOTS_FIXED || h.slot_count > KAOS_STARTUP_SLOTS_MAX ||
	    h.segment_count > KAOS_STARTUP_SEGMENTS_MAX ||
	    !c.table(h.slots_off, h.slot_count, sizeof(kaos_startup_slot)) ||
	    !c.table(h.mounts_off, h.mount_count, sizeof(kaos_startup_mount)) ||
	    !c.table(h.fds_off, h.fd_count, sizeof(kaos_startup_fd)) ||
	    !c.table(h.segments_off, h.segment_count, sizeof(kaos_image_segment)) ||
	    !c.table(h.argv_off, h.argc, 4) || !c.table(h.envv_off, h.envc, 4)) {
		return StartupError::BadTable;
	}
	if (const StartupError e = check_strings(c); e != StartupError::Ok) {
		return e;
	}
	if (const StartupError e = check_entries(c); e != StartupError::Ok) {
		return e;
	}
	out.header_ = &h;
	return StartupError::Ok;
}

const kaos_startup_slot* Startup::find(const char* name) const
{
	for (uint32_t i = 0; i < header_->slot_count; i++) {
		const kaos_startup_slot& s = slots()[i];
		if (s.name != 0 && same(string(s.name), name)) {
			return &s;
		}
	}
	return nullptr;
}

const char* Startup::environment(const char* name) const
{
	const uint64_t n = length(name);
	for (uint32_t i = 0; i < header_->envc; i++) {
		const char* const v = variable(i);
		uint64_t k = 0;
		while (k < n && v[k] == name[k]) {
			k++;
		}
		if (k == n && v[k] == '=') {
			return v + n + 1;
		}
	}
	return nullptr;
}

void startup_key(const uint8_t (&random)[32], RandomUse use, uint8_t (&key)[32])
{
	constexpr const char* kLabels[] = {"KaOS startup: stack guard", "KaOS startup: addresses",
	                                   "KaOS startup: getentropy", "KaOS startup: launches"};
	const char* const label = kLabels[static_cast<uint32_t>(use)];
	bootfs::Blake3 h(random);
	h.update({reinterpret_cast<const uint8_t*>(label), length(label)});
	h.finish(key);
}

namespace {

// Lays the parts out; writes them if there is somewhere to write.
class Builder
{
  public:
	Builder(const StartupContents& c, char* out) : c_(c), out_(out) {}

	uint64_t run()
	{
		if (c_.slot_count < KAOS_STARTUP_SLOTS_FIXED || c_.slot_count > KAOS_STARTUP_SLOTS_MAX ||
		    c_.segment_count > KAOS_STARTUP_SEGMENTS_MAX || c_.argc > KAOS_STARTUP_SIZE_MAX ||
		    c_.envc > KAOS_STARTUP_SIZE_MAX) {
			return 0;
		}
		kaos_startup_header h = c_.header;
		h.magic = KAOS_STARTUP_MAGIC;
		h.abi_version = KAOS_ABI_VERSION;
		h.version = KAOS_STARTUP_VERSION;
		h.header_size = sizeof h;
		h.slot_count = c_.slot_count;
		h.mount_count = c_.mount_count;
		h.fd_count = c_.fd_count;
		h.segment_count = c_.segment_count;
		h.argc = c_.argc;
		h.envc = c_.envc;
		at_ = sizeof h;
		h.slots_off = place(c_.slot_count, sizeof(kaos_startup_slot));
		h.mounts_off = place(c_.mount_count, sizeof(kaos_startup_mount));
		h.fds_off = place(c_.fd_count, sizeof(kaos_startup_fd));
		h.segments_off = place(c_.segment_count, sizeof(kaos_image_segment));
		h.argv_off = place(c_.argc, 4);
		h.envv_off = place(c_.envc, 4);
		h.strings_off = static_cast<uint32_t>(at_);
		at_++; // an empty string, so that the area has an end whatever else it holds
		h.exe_path = string(c_.exe_path);
		h.cwd_path = string(c_.cwd_path);
		h.signature = string(c_.signature);
		for (uint32_t i = 0; i < c_.slot_count; i++) {
			const StartupContents::Slot& s = c_.slots[i];
			put(h.slots_off, i,
			    kaos_startup_slot{.handle = s.handle,
			                      .name = string(s.name),
			                      .kind = s.kind,
			                      .flags = s.flags,
			                      .reserved = 0,
			                      .aux = s.aux});
		}
		for (uint32_t i = 0; i < c_.mount_count; i++) {
			const StartupContents::Mount& m = c_.mounts[i];
			put(h.mounts_off, i,
			    kaos_startup_mount{.path = string(m.path),
			                       .slot = m.slot,
			                       .flags = m.flags,
			                       .rights = m.rights,
			                       .reserved = 0,
			                       .volume = m.volume});
		}
		for (uint32_t i = 0; i < c_.fd_count; i++) {
			put(h.fds_off, i, c_.fds[i]);
		}
		for (uint32_t i = 0; i < c_.segment_count; i++) {
			put(h.segments_off, i, c_.segments[i]);
		}
		for (uint32_t i = 0; i < c_.argc; i++) {
			put(h.argv_off, i, string(c_.argv[i]));
		}
		for (uint32_t i = 0; i < c_.envc; i++) {
			put(h.envv_off, i, string(c_.envp[i]));
		}
		h.strings_size = static_cast<uint32_t>(at_ - h.strings_off);
		h.total_size = static_cast<uint32_t>(at_);
		put(0, 0, h);
		return at_ > KAOS_STARTUP_SIZE_MAX ? 0 : at_;
	}

  private:
	uint32_t place(uint64_t count, uint64_t size)
	{
		const uint64_t at = at_;
		at_ += (count * size + 7) & ~uint64_t{7};
		return count == 0 ? 0 : static_cast<uint32_t>(at);
	}
	uint32_t string(const char* s)
	{
		if (s == nullptr || at_ > KAOS_STARTUP_SIZE_MAX) {
			return 0;
		}
		const uint64_t at = at_, n = length(s) + 1;
		if (out_ != nullptr) {
			__builtin_memcpy(out_ + at, s, n);
		}
		at_ += n;
		return static_cast<uint32_t>(at);
	}
	template <class T> void put(uint32_t table, uint32_t index, const T& v)
	{
		if (out_ != nullptr) {
			__builtin_memcpy(out_ + table + uint64_t{index} * sizeof v, &v, sizeof v);
		}
	}

	const StartupContents& c_;
	char* out_;
	uint64_t at_ = 0;
};

} // namespace

uint64_t startup_size(const StartupContents& c)
{
	return Builder(c, nullptr).run();
}

void startup_build(const StartupContents& c, void* out)
{
	(void)Builder(c, static_cast<char*>(out)).run();
}

} // namespace kaos
