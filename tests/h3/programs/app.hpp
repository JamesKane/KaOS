// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What app.cpp does when it is asked. Every reply has `status`.
#pragma once

#include <SupportDefs.h>

enum : uint32 {
	kAppGot = 'aGot',    // -> `got`, repeated: what came, in its order; `argv`: its startup block's
	kAppOpen = 'aOpn',   // `path`, `rights`
	kAppMake = 'aMak',   // `path`: a new file
	kAppLaunch = 'aLau', // `type`, or `path` of a file; `argv` -> `answer`, the registrar's; `team`
	kAppSlot = 'aSlt',   // `name`: whether it has this startup capability
	kAppAsk = 'aAsk',    // `ask`: a message for the registrar; `path` of its `ref` -> `answer`,
	                     // `whole`; for each `ref`: `name`, `opens`
	kAppNote = 'aNot',   // `n`: no reply
	kAppEnd = 'aEnd',    // `code`
};
