// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What app.cpp does when it is asked. Every reply has `status`.
#pragma once

#include <SupportDefs.h>

enum : uint32 {
	kAppGot = 'aGot',  // -> `got`, repeated: what came, in its order; `argv`: its startup block's;
	                   // `ready`: how many of them before ReadyToRun()
	kAppOpen = 'aOpn', // `path`, `rights`
	kAppMake = 'aMak', // `path`: a new file
	kAppLaunch = 'aLau', // `type`, or `path` of a file; `argv` -> `answer`, the registrar's; `team`
	kAppSlot = 'aSlt',   // `name`: whether it has this startup capability
	// `later`: its `answer` comes with kAppGot, as `later 0`.
	kAppAsk = 'aAsk',   // `ask`: a message for the registrar; `path` of its `ref` -> `answer`,
	                    // `whole`; for each `ref`: `name`, `opens`
	kAppClip = 'aClp',  // -> `text`: what the clipboard has for it; `text`: what it then puts there
	kAppType = 'aTyp',  // `type` -> `app`, the preferred one; `path` of a file -> `is`, its type
	kAppQuits = 'aQui', // `how`: what it does when it is asked to end (kQuits...)
	kAppNote = 'aNot',  // `n`: no reply
	kAppEnd = 'aEnd',   // `code`
};

enum : int32 { kQuitsSoon = 0, kQuitsNever = 1, kQuitsNotAtAll = 2 }; // 1: it says no; 2: it hangs
