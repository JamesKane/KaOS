// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "requests.hpp"

#include <TypeConstants.h>

namespace kaos::registrar {

namespace {

using enum Rule;
constexpr type_code kText = B_STRING_TYPE, kTo = B_MESSENGER_TYPE;

constexpr Field kRegisterFields[] = {{"signature", kText, One},
                                     {"flags", B_UINT32_TYPE, One},
                                     {"messenger", kTo, One},
                                     {"leash", kTo, Maybe},
                                     {"thread", B_HANDLE_TYPE, One}};
constexpr Field kInfoFields[] = {{"team", B_INT64_TYPE, Either},
                                 {"signature", kText, Either},
                                 {"ref", B_REF_TYPE, Either},
                                 {"active", B_BOOL_TYPE, Either}};
constexpr Field kListFields[] = {{"signature", kText, Maybe}};
constexpr Field kMessengerFields[] = {{"team", B_INT64_TYPE, Either}, {"signature", kText, Either}};
constexpr Field kTeamFields[] = {{"team", B_INT64_TYPE, One}};
constexpr Field kBroadcastFields[] = {{"message", B_MESSAGE_TYPE, One}, {"reply_to", kTo, Maybe}};
constexpr Field kWatchFields[] = {{"target", kTo, One}, {"events", B_UINT32_TYPE, One}};
constexpr Field kTargetFields[] = {{"target", kTo, One}};
constexpr Field kActiveFields[] = {{"team", B_INT64_TYPE, One}, {"serial", B_INT64_TYPE, One}};
constexpr Field kLaunchFields[] = {
    {"type", kText, Either}, {"ref", B_REF_TYPE, Either},       {"argv", kText, Many},
    {"cwd", kText, Maybe},   {"message", B_MESSAGE_TYPE, Many}, {"background", B_BOOL_TYPE, Maybe}};
constexpr Field kSetFields[] = {
    {"type", kText, One}, {"which", kText, One}, {"data", B_ANY_TYPE, One}};
constexpr Field kUnsetFields[] = {{"type", kText, One}, {"which", kText, One}};
constexpr Field kTypeFields[] = {{"type", kText, One}};
constexpr Field kUpdateFields[] = {
    {"ref", B_REF_TYPE, One}, {"recursive", B_BOOL_TYPE, Maybe}, {"force", B_INT32_TYPE, Maybe}};
constexpr Field kFindFields[] = {{"type", kText, Either}, {"ref", B_REF_TYPE, Either}};
constexpr Field kNameFields[] = {{"name", kText, One}};
constexpr Field kWriteFields[] = {
    {"name", kText, One}, {"data", B_MESSAGE_TYPE, One}, {"source", kTo, Maybe}};
constexpr Field kClipWatchFields[] = {{"name", kText, One}, {"target", kTo, One}};
constexpr Field kAddFields[] = {
    {"kind", B_INT32_TYPE, One}, {"ref", B_REF_TYPE, One}, {"signature", kText, Maybe}};
constexpr Field kRecentFields[] = {{"kind", B_INT32_TYPE, One},
                                   {"max", B_INT32_TYPE, One},
                                   {"type", kText, Many},
                                   {"signature", kText, Maybe}};
constexpr Field kShutFields[] = {{"reboot", B_BOOL_TYPE, One}, {"confirm", B_BOOL_TYPE, One}};
constexpr Field kForceFields[] = {
    {"team", B_INT64_TYPE, One}, {"window", kText, One}, {"request", B_INT64_TYPE, One}};
constexpr Field kWithdrawFields[] = {{"request", B_INT64_TYPE, One}};
constexpr Field kPolicyFields[] = {{"op", B_INT32_TYPE, One},
                                   {"signature", kText, Maybe},
                                   {"path", kText, Maybe},
                                   {"need", kText, Maybe},
                                   {"answer", B_INT32_TYPE, Maybe}};

constexpr Request kRequests[] = {
    {kRegister, Desk::Roster, kRegisterFields},
    {kUnregister, Desk::Roster, {}},
    {kGetInfo, Desk::Roster, kInfoFields},
    {kGetList, Desk::Roster, kListFields},
    {kGetMessenger, Desk::Roster, kMessengerFields},
    {kActivate, Desk::Roster, kTeamFields},
    {kBroadcast, Desk::Roster, kBroadcastFields},
    {kStartWatching, Desk::Roster, kWatchFields},
    {kStopWatching, Desk::Roster, kTargetFields},
    {kActiveApp, Desk::Roster, kActiveFields},
    {kLaunch, Desk::Launch, kLaunchFields},
    {kMimeSet, Desk::Mime, kSetFields},
    {kMimeUnset, Desk::Mime, kUnsetFields},
    {kMimeInstall, Desk::Mime, kTypeFields},
    {kMimeDelete, Desk::Mime, kTypeFields},
    {kMimeUpdate, Desk::Mime, kUpdateFields},
    {kMimeFindApp, Desk::Mime, kFindFields},
    {kMimeStartWatching, Desk::Mime, kTargetFields},
    {kMimeStopWatching, Desk::Mime, kTargetFields},
    {kClipRead, Desk::Roster, kNameFields},
    {kClipWrite, Desk::Roster, kWriteFields},
    {kClipCount, Desk::Roster, kNameFields},
    {kClipStartWatching, Desk::Roster, kClipWatchFields},
    {kClipStopWatching, Desk::Roster, kClipWatchFields},
    {kAddRecent, Desk::Roster, kAddFields},
    {kGetRecent, Desk::Roster, kRecentFields},
    {kShutDown, Desk::Shutdown, kShutFields},
    {kForceQuit, Desk::Shutdown, kForceFields},
    {kWithdraw, Desk::Shutdown, kWithdrawFields},
    {kPolicy, Desk::Roster, kPolicyFields},
};

} // namespace

std::span<const Request> requests()
{
	return kRequests;
}

const Request* find_request(uint32 what)
{
	for (const Request& r : kRequests) {
		if (r.what == what) {
			return &r;
		}
	}
	return nullptr;
}

status_t check(const BMessage& message, const Request& request)
{
	int32 either = 0;
	bool choice = false;
	for (const Field& f : request.fields) {
		type_code type = 0;
		int32 count = 0;
		if (message.GetInfo(f.name, &type, &count) != B_OK) {
			count = 0;
		}
		bool right = count == 0 || type == f.type || f.type == B_ANY_TYPE;
#ifdef KAOS_REGISTRAR_FLAW_ANY_THREAD
		right = right || f.type == B_HANDLE_TYPE;
#endif
		if (!right) {
			return B_BAD_VALUE;
		}
		if ((count != 1 && (f.rule == One)) || (count == 0 && f.rule == Some) ||
		    (count > 1 && (f.rule == Maybe || f.rule == Either))) {
			return B_BAD_VALUE;
		}
		choice = choice || f.rule == Either;
		either += f.rule == Either ? count : 0;
	}
	return choice && either != 1 ? B_BAD_VALUE : B_OK;
}

} // namespace kaos::registrar
