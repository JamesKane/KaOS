// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors

#include "src/__support/StringUtil/signal_to_string.h"

#include "../errors.h"
#include "src/__support/CPP/span.h"
#include "src/__support/CPP/string_view.h"
#include "src/__support/CPP/stringstream.h"
#include "src/__support/macros/attributes.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

namespace {

// strsignal's answer for a number without a text; POSIX lets the next call overwrite it.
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

cpp::string_view get_signal_string(int signal, cpp::span<char> buffer)
{
	const char* text = kaos_root_signal_text(signal);
	return text != nullptr ? cpp::string_view(text) : numbered("Unknown signal", signal, buffer);
}

cpp::string_view get_signal_string(int signal)
{
	return get_signal_string(signal, {sBuffer, sizeof(sBuffer)});
}

} // namespace LIBC_NAMESPACE_DECL
