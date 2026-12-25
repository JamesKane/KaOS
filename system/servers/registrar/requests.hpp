// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What a message to the registrar must have (LLD-03.4 §3.2), in one table: a request that breaks it
// is answered with B_BAD_VALUE before anything looks at it, so nothing behind it checks a field.
#pragma once

#include <Message.h>
#include <span>

namespace kaos::registrar {

enum : uint32 {
	kRegister = 'rgaa',
	kUnregister = 'rgra',
	kGetInfo = 'rgai',
	kGetList = 'rgal',
	kGetMessenger = 'rgmg',
	kActivate = 'rgac',
	kBroadcast = 'rgbc',
	kStartWatching = 'rgwa',
	kStopWatching = 'rgsw',
	kActiveApp = 'rgua',
	kLaunch = 'rgLA',
	kMimeSet = 'rgsp',
	kMimeUnset = 'rgdp',
	kMimeInstall = 'rgin',
	kMimeDelete = 'rgdl',
	kMimeUpdate = 'rgup',
	kMimeFindApp = 'rgfa',
	kMimeStartWatching = 'rgwb',
	kMimeStopWatching = 'rgwe',
	kClipRead = 'rgCd',
	kClipWrite = 'rgCu',
	kClipCount = 'rgCc',
	kClipStartWatching = 'rgCw',
	kClipStopWatching = 'rgCx',
	kAddRecent = 'rg2r',
	kGetRecent = 'rggr',
	kShutDown = 'rgsh',
	kForceQuit = 'rghq',
	kWithdraw = 'rghw',
	kPolicy = 'rgps',
};

// What watchers are told, and which of it they ask for. The BeBook's values.
enum : uint32 {
	kSomeAppLaunched = 'BRAS',
	kSomeAppQuit = 'BRAQ',
	kSomeAppActivated = 'BRAW',
	kClipboardChanged = 'CLCH',
	kWatchLaunched = 1 << 0,
	kWatchQuit = 1 << 1,
	kWatchActivated = 1 << 2,
};

// Which looper serves it (§4.1).
enum class Desk : uint8 { Roster, Launch, Mime, Shutdown };

enum class Rule : uint8 {
	One,    // exactly one item
	Maybe,  // one or none
	Many,   // any number
	Some,   // one at least
	Either, // of all fields with this rule, one is there, once
};

struct Field {
	const char* name;
	type_code type; // B_ANY_TYPE: whoever serves it knows by another field
	Rule rule;
};

struct Request {
	uint32 what;
	Desk desk;
	std::span<const Field> fields;
};

std::span<const Request> requests();
// Null: nobody serves it.
const Request* find_request(uint32 what);
// Fields that the table does not have are left alone: a newer kit may send some.
status_t check(const BMessage& message, const Request& request);

} // namespace kaos::registrar
