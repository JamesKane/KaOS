// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors

#include "src/__support/StringUtil/error_to_string.h"

#include "../errors.h"
#include "src/__support/CPP/optional.h"
#include "src/__support/CPP/span.h"
#include "src/__support/CPP/string_view.h"
#include "src/__support/CPP/stringstream.h"
#include "src/__support/macros/attributes.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

namespace {

// strerror's answer for a number without a text; POSIX lets the next call overwrite it.
LIBC_THREAD_LOCAL char sBuffer[40];

cpp::string_view numbered(const char* what, int number, cpp::span<char> buffer)
{
	if (buffer.size() < sizeof(sBuffer)) {
		return what;
	}
	cpp::StringStream out(buffer);
	out << what << ' ' << number << '\0';
	return out.str();
}

} // namespace

cpp::string_view get_error_string(int error, cpp::span<char> buffer)
{
	const char* text = kaos_root_error_text(error);
	return text != nullptr ? cpp::string_view(text) : numbered("Unknown error", error, buffer);
}

cpp::string_view get_error_string(int error)
{
	return get_error_string(error, {sBuffer, sizeof(sBuffer)});
}

cpp::optional<cpp::string_view> try_get_errno_name(int error)
{
	const char* name = kaos_root_error_name(error);
	if (name == nullptr) {
		return cpp::nullopt;
	}
	return cpp::string_view(name);
}

} // namespace LIBC_NAMESPACE_DECL
