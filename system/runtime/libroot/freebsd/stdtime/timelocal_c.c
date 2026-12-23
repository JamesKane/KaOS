/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* The names strptime() reads. LLVM libc's strftime() has the same ones. */
#include "timelocal.h"

struct lc_time_T* __get_current_time_locale(locale_t locale)
{
	static struct lc_time_T c = {
	    .mon = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"},
	    .month = {"January", "February", "March", "April", "May", "June", "July", "August",
		          "September", "October", "November", "December"},
	    .wday = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"},
	    .weekday = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"},
	    .X_fmt = "%H:%M:%S",
	    .x_fmt = "%m/%d/%y",
	    .c_fmt = "%a %b %e %H:%M:%S %Y",
	    .am = "AM",
	    .pm = "PM",
	    .date_fmt = "%a %b %e %H:%M:%S %Z %Y",
	    .alt_month = {"January", "February", "March", "April", "May", "June", "July", "August",
		              "September", "October", "November", "December"},
	    .md_order = "md",
	    .ampm_fmt = "%I:%M:%S %p",
	};
	(void)locale;
	return &c;
}
