/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
#ifndef _MIME_H
#define _MIME_H

#include <SupportDefs.h>
#ifdef __cplusplus
#include <MimeType.h>
#endif

/* `force` */
enum {
	B_UPDATE_MIME_INFO_NO_FORCE = 0,
	B_UPDATE_MIME_INFO_FORCE_KEEP_TYPE = 1,
	B_UPDATE_MIME_INFO_FORCE_UPDATE_ALL = 2,
};

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Gives a file, or a whole tree, its type where it has none, or everywhere. A status. Not
 * `synchronous`: B_OK when it has begun.
 */
B_PUBLIC int update_mime_info(const char* path, int recursive, int synchronous, int force);

#ifdef __cplusplus
}
#endif

#endif /* _MIME_H */
