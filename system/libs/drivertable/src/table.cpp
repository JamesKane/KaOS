// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "order.hpp"

#include <kaos/drivertable/drivertable.hpp>

namespace kaos::drivertable {

using kstd::StrView;

const char* DriverTable::open(std::span<const std::byte> bytes, DriverTable& out)
{
	kaos_drivers_header h{};
	if (bytes.size() < sizeof h) {
		return "it is too short";
	}
	__builtin_memcpy(&h, bytes.data(), sizeof h);
	if (h.magic != KAOS_DRIVERS_MAGIC) {
		return "it is no driver table";
	}
	if (h.version != KAOS_DRIVERS_VERSION || h.header_size != sizeof h) {
		return "it has another version";
	}
	const uint64_t strings = sizeof h + uint64_t{h.drivers} * sizeof(kaos_driver_record) +
	                         uint64_t{h.matches} * sizeof(kaos_driver_match) +
	                         uint64_t{h.names} * sizeof(uint32_t);
	if (h.total > bytes.size() || h.total > KAOS_DRIVERS_SIZE_MAX || h.strings_at != strings ||
	    strings + h.strings_size != h.total || h.drivers > KAOS_DRIVERS_MAX ||
	    h.matches > KAOS_DRIVER_MATCHES_MAX) {
		return "its sizes do not agree";
	}
	DriverTable t;
	const std::byte* const at = bytes.data();
	t.header_ = reinterpret_cast<const kaos_drivers_header*>(at);
	t.records_ = reinterpret_cast<const kaos_driver_record*>(at + sizeof h);
	t.matches_ = reinterpret_cast<const kaos_driver_match*>(t.records_ + h.drivers);
	t.names_ = reinterpret_cast<const uint32_t*>(t.matches_ + h.matches);
	t.strings_ = reinterpret_cast<const char*>(at + strings);
#ifndef KAOS_DRIVERTABLE_FLAW_NO_END
	if (h.strings_size != 0 && t.strings_[h.strings_size - 1] != 0) {
		return "its strings do not end";
	}
#endif
	const auto text = [&](uint32_t offset) { return offset < h.strings_size; };
	for (uint32_t i = 0; i < h.names; i++) {
		if (!text(t.names_[i])) {
			return "a name is outside it";
		}
	}
	for (uint32_t i = 0; i < h.drivers; i++) {
		const kaos_driver_record& r = t.records_[i];
		if (!text(r.name) || !text(r.image) || r.first_syscon + r.syscons > h.names ||
		    r.first_ignore + r.ignores > h.names || t.string(r.name).empty() ||
		    t.string(r.name).size() > KAOS_DRIVER_NAME_MAX || r.stop > KAOS_DRIVER_STOP_SELF ||
		    r.attach_seconds == 0) {
			return "a driver's record is wrong";
		}
	}
	for (uint32_t i = 0; i < h.matches; i++) {
		const kaos_driver_match& m = t.matches_[i];
		const bool string = m.kind == KAOS_MATCH_COMPATIBLE;
		if (m.driver >= h.drivers || (!string && m.kind != KAOS_MATCH_VIRTIO) ||
		    (string && !text(m.value))) {
			return "a match is wrong";
		}
		if (i != 0 && t.order(t.matches_[i - 1], m.kind, m.value,
		                      string ? t.string(m.value) : StrView()) >= 0) {
			return "its matches are not in order";
		}
	}
	out = t;
	return nullptr;
}

bool DriverTable::has(uint32_t first, uint32_t n, StrView what) const
{
	for (uint32_t i = first; i < first + n; i++) {
		if (string(names_[i]) == what) {
			return true;
		}
	}
	return false;
}

int DriverTable::order(const kaos_driver_match& m, uint8_t kind, uint32_t value, StrView s) const
{
	if (m.kind != kind) {
		return m.kind < kind ? -1 : 1;
	}
	if (kind == KAOS_MATCH_COMPATIBLE) {
		return compare(string(m.value), s);
	}
	return m.value == value ? 0 : m.value < value ? -1 : 1;
}

DriverTable::Hit DriverTable::look(uint8_t kind, uint32_t value, StrView s) const
{
	uint32_t from = 0, to = header_ != nullptr ? header_->matches : 0;
	while (from < to) {
		const uint32_t mid = (from + to) / 2;
		const int o = order(matches_[mid], kind, value, s);
		if (o == 0) {
			return {.driver = matches_[mid].driver, .line = matches_[mid].line};
		}
		(o < 0 ? from : to) = o < 0 ? mid + 1 : mid;
	}
	return {};
}

DriverTable::Hit DriverTable::find(StrView compatible) const
{
	return look(KAOS_MATCH_COMPATIBLE, 0, compatible);
}
DriverTable::Hit DriverTable::find_virtio(uint32_t id) const
{
	return look(KAOS_MATCH_VIRTIO, id, {});
}

} // namespace kaos::drivertable
