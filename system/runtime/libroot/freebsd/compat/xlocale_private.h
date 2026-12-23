/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* What timelocal.h and strptime() take from FreeBSD's locales: there is one (LLD-10.1 §4.9). */
#ifndef KAOS_FREEBSD_XLOCALE_PRIVATE_H
#define KAOS_FREEBSD_XLOCALE_PRIVATE_H

#include <locale.h>

#define FIX_LOCALE(locale) ((void)(locale))
#define __get_locale() ((locale_t)0)

#endif
