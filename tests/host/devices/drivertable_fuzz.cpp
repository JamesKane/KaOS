// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// `drivertable.fuzz` (LLD-05.3 §8): any bytes as a table, and any text as manifests, whose table is
// then a good one.
#include <cstdlib>
#include <cstring>
#include <kaos/drivertable/drivertable.hpp>
#include <memory>
#include <string>
#include <vector>

using namespace kaos::drivertable;

namespace {

// Everything a table has is read; the end of its bytes is ASan's to watch.
size_t read_all(const DriverTable& t)
{
	size_t n = 0;
	for (uint32_t i = 0; i < t.count(); i++) {
		n += t.name(i).size() + std::strlen(t.image(i));
		n += t.names_syscon(i, "x") + t.ignores(i, "y");
	}
	const auto a = t.find("spacemit,k1-emac"), b = t.find_virtio(2);
	if ((a.driver != kNone && a.driver >= t.count()) ||
	    (b.driver != kNone && b.driver >= t.count())) {
		std::abort();
	}
	return n;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
	const std::unique_ptr<std::byte[]> bytes(new std::byte[size]);
	std::memcpy(bytes.get(), data, size);
	DriverTable t;
	if (DriverTable::open({bytes.get(), size}, t) == nullptr) {
		(void)read_all(t);
	}
	const std::vector<char> text(data, data + size);
	static std::unique_ptr<Builder> b;
	b = std::make_unique<Builder>();
	Error e;
	if (!parse({text.data(), text.size()}, "f", *b, e)) {
		return e.text == nullptr ? (std::abort(), 0) : 0;
	}
	std::vector<uint64_t> out(KAOS_DRIVERS_SIZE_MAX / 8);
	const uint32_t n = b->finish(std::as_writable_bytes(std::span(out)), e);
	if (n == 0) {
		return 0;
	}
	if (DriverTable::open(std::as_bytes(std::span(out)).first(n), t) != nullptr ||
	    t.count() != b->drivers()) {
		std::abort();
	}
	(void)read_all(t);
	return 0;
}
