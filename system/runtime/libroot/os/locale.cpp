// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// One locale under two names (LLD-10.1 §4.9): "C", which is also "POSIX", and "C.UTF-8". Text is
// UTF-8 in both; the user's own language is the Locale Kit's.
#include "thread/thread.hpp"

#include <langinfo.h>
#include <locale.h>
#include <string.h>

using namespace kaos::root;

namespace {

constinit __locale_t g_locale{}; // what every locale_t names

char g_c[] = "C", g_utf8[] = "C.UTF-8";
constinit char* g_names[LC_ALL] = {g_c, g_c, g_c, g_c, g_c, g_c};

// Null: no such locale. "": what the environment asks for, which is always this.
char* canonical(const char* name)
{
	if (strcmp(name, g_c) == 0 || strcmp(name, "POSIX") == 0) {
		return g_c;
	}
	return *name == 0 || strcasecmp(name, g_utf8) == 0 || strcasecmp(name, "C.UTF8") == 0 ? g_utf8
	                                                                                      : nullptr;
}

const char* const kItems[] = {
    "UTF-8",
    "%a %b %e %H:%M:%S %Y",
    "%m/%d/%y",
    "%H:%M:%S",
    "%I:%M:%S %p",
    "AM",
    "PM",
    "Sunday",
    "Monday",
    "Tuesday",
    "Wednesday",
    "Thursday",
    "Friday",
    "Saturday",
    "Sun",
    "Mon",
    "Tue",
    "Wed",
    "Thu",
    "Fri",
    "Sat",
    "January",
    "February",
    "March",
    "April",
    "May",
    "June",
    "July",
    "August",
    "September",
    "October",
    "November",
    "December",
    "Jan",
    "Feb",
    "Mar",
    "Apr",
    "May",
    "Jun",
    "Jul",
    "Aug",
    "Sep",
    "Oct",
    "Nov",
    "Dec",
    "", // the eras, and the other digits
    "",
    "",
    "",
    "",
    ".",
    "",
    "^[yY]",
    "^[nN]",
    "", // YESSTR, NOSTR
    "",
    "-", // CRNCYSTR
};
static_assert(sizeof kItems / sizeof *kItems == CRNCYSTR + 1);

} // namespace

extern "C" {

char* setlocale(int category, const char* name) noexcept
{
	if (category < 0 || category > LC_ALL) {
		return nullptr;
	}
	if (name != nullptr) {
		char* const to = canonical(name);
		if (to == nullptr) {
			return nullptr;
		}
		for (int i = 0; i < LC_ALL; i++) {
			if (category == LC_ALL || category == i) {
				__atomic_store_n(&g_names[i], to, __ATOMIC_RELAXED);
			}
		}
		return to;
	}
	if (category != LC_ALL) {
		return __atomic_load_n(&g_names[category], __ATOMIC_RELAXED);
	}
	// The categories may differ in name, and in nothing else.
	for (char*& n : g_names) {
		if (__atomic_load_n(&n, __ATOMIC_RELAXED) != g_c) {
			return g_utf8;
		}
	}
	return g_c;
}

locale_t newlocale(int mask, const char* name, locale_t) noexcept
{
	if ((mask & ~LC_ALL_MASK) != 0 || name == nullptr) {
		errno = EINVAL;
		return nullptr;
	}
	if (canonical(name) == nullptr) {
		errno = ENOENT;
		return nullptr;
	}
	return &g_locale;
}

locale_t duplocale(locale_t) noexcept
{
	return &g_locale;
}

void freelocale(locale_t) noexcept
{
}

locale_t uselocale(locale_t next) noexcept
{
	Thread* const t = self();
	const auto old = static_cast<locale_t>(t->locale);
	if (next != nullptr) {
		t->locale = next == LC_GLOBAL_LOCALE ? nullptr : next;
	}
	return old != nullptr ? old : LC_GLOBAL_LOCALE;
}

char* nl_langinfo(nl_item item)
{
	const bool known = item >= 0 && item <= CRNCYSTR;
	return const_cast<char*>(known ? kItems[item] : "");
}

char* nl_langinfo_l(nl_item item, locale_t)
{
	return nl_langinfo(item);
}

} // extern "C"
