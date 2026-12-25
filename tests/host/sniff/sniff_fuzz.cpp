// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A rule by anybody, on a file by anybody: a line, and what is behind it.
#include <algorithm>
#include <cstdlib>
#include <kaos/sniff/sniff.hpp>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
	const uint8_t* const end = std::find(data, data + size, uint8_t{'\n'});
	const std::string_view text(reinterpret_cast<const char*>(data), size_t(end - data));
	const size_t rest = end == data + size ? 0 : size - text.size() - 1;
	const std::vector<std::byte> file(reinterpret_cast<const std::byte*>(data + size - rest),
	                                  reinterpret_cast<const std::byte*>(data + size));
	kaos::sniff::Rule rule;
	kaos::sniff::Error error;
	if (kaos::sniff::parse(text, rule, error)) {
		(void)kaos::sniff::matches(rule, file);
	} else if (error.place > text.size() || error.text == nullptr) {
		std::abort();
	}
	(void)kaos::sniff::is_text(file);
	return 0;
}
