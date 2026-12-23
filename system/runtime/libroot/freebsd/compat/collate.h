/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* There is one collation, by code point (LLD-10.1 §4.9): FreeBSD's for a locale without a table. */
#ifndef KAOS_FREEBSD_COLLATE_H
#define KAOS_FREEBSD_COLLATE_H

#include <wchar.h>

#define COLLATE_STR_LEN 24
#define XLC_COLLATE 0

struct xlocale_collate {
	int __collate_load_error;
};
struct kaos_locale {
	const struct xlocale_collate* components[1];
};

static inline const struct kaos_locale* __get_locale(void)
{
	static const struct xlocale_collate none = {1};
	static const struct kaos_locale locale = {{&none}};
	return &locale;
}

/* What regcomp() asks of FreeBSD's character tables: the name of the encoding. */
struct kaos_runes {
	char __encoding[8];
};
__unused static const struct kaos_runes kaos_runes = {"UTF-8"};
#define _CurrentRuneLocale (&kaos_runes)

/* [.x.]: one character that is its own name. */
static inline size_t __collate_collating_symbol(wchar_t* to, size_t room, const char* name,
                                                size_t size, mbstate_t* state)
{
	(void)state;
	if (room < 1) {
		return (size_t)-1;
	}
	if (size != 1 || (unsigned char)*name > 127) {
		return 0;
	}
	*to = *name;
	return 1;
}

/* [=x=]: no two characters are equivalent. */
static inline int __collate_equiv_class(const char* name, size_t size, mbstate_t* state)
{
	(void)name, (void)size, (void)state;
	return 0;
}
static inline size_t __collate_equiv_match(int which, wchar_t* to, size_t room, wchar_t start,
                                           const char* text, size_t size, mbstate_t* state,
                                           size_t* used)
{
	(void)which, (void)to, (void)room, (void)start, (void)text, (void)size, (void)state;
	(void)used;
	return 0;
}
static inline int __wcollate_range_cmp(wchar_t a, wchar_t b)
{
	return a < b ? -1 : a > b;
}

#endif
