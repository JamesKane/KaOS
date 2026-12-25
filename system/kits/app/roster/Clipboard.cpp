// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BClipboard: a copy here of what the registrar has (LLD-03.4 §4.8).
#include "../../../servers/registrar/requests.hpp"
#include "link.hpp"

#include <Clipboard.h>
#include <Message.h>

using BPrivate::registrar_link;
using namespace kaos::registrar;

namespace BPrivate {

struct ClipboardData {
	std::string name;
	BLocker lock{"clipboard"};
	BMessage data;
	BMessenger source;
	uint32 count = 0;
	uint64 age = 0; // the registrar's that counted; another one begins again. 0: never fetched

	BMessage ask(uint32 what) const
	{
		BMessage m(what);
		(void)m.AddString("name", name.c_str());
		return m;
	}
	status_t system_count(uint32& out) const
	{
		BMessage reply;
		const status_t status = registrar_link().ask(ask(kClipCount), reply);
		out = reply.GetUInt32("count", 0);
		return status;
	}
	status_t fetch(bool anyway)
	{
		uint32 now = 0;
		status_t status = system_count(now);
		if (status == B_NO_INIT) {
			return B_OK; // it is this program's alone
		}
		if (status == B_OK && !anyway && now == count && age == registrar_link().age()) {
			return B_OK;
		}
		BMessage reply;
		if (status == B_OK) {
			status = registrar_link().ask(ask(kClipRead), reply);
		}
		if (status != B_OK && status != B_NOT_ALLOWED) {
			return status;
		}
		data.MakeEmpty();
		source = BMessenger();
		(void)reply.FindMessage("data", &data);
		(void)reply.FindMessenger("source", &source);
		count = reply.GetUInt32("count", now);
		// What may not be read now may be the next time, with the same count.
		age = status == B_OK ? registrar_link().age() : 0;
		return B_OK;
	}
};

} // namespace BPrivate

// The first of a program's clipboards is made before main(), and asks nobody until it is locked.
BClipboard* be_clipboard =
    new BClipboard("system"); // NOLINT(bugprone-throwing-static-initialization)

BClipboard::BClipboard(const char* name, bool) : fData(new BPrivate::ClipboardData)
{
	fData->name = name == nullptr || *name == '\0' ? "system" : name;
}
BClipboard::~BClipboard()
{
	delete fData;
}

const char* BClipboard::Name() const
{
	return fData->name.c_str();
}
uint32 BClipboard::LocalCount() const
{
	return fData->count;
}
uint32 BClipboard::SystemCount() const
{
	uint32 count = 0;
	return fData->system_count(count) == B_OK ? count : fData->count;
}
status_t BClipboard::StartWatching(const BMessenger& target)
{
	BMessage m = fData->ask(kClipStartWatching);
	const status_t s = m.AddMessenger("target", target);
	return s == B_OK ? registrar_link().watch(m) : s;
}
status_t BClipboard::StopWatching(const BMessenger& target)
{
	BMessage m = fData->ask(kClipStopWatching);
	const status_t s = m.AddMessenger("target", target);
	return s == B_OK ? registrar_link().unwatch(m, kClipStartWatching) : s;
}

bool BClipboard::Lock()
{
	if (!fData->lock.Lock()) {
		return false;
	}
	// Who has it already may have changed it.
	if (fData->lock.CountLocks() == 1 && fData->fetch(false) != B_OK) {
		fData->lock.Unlock();
		return false;
	}
	return true;
}
void BClipboard::Unlock()
{
	if (IsLocked()) {
		fData->lock.Unlock();
	}
}
bool BClipboard::IsLocked() const
{
	return fData->lock.IsLocked();
}

status_t BClipboard::Clear()
{
	return IsLocked() ? fData->data.MakeEmpty() : status_t{B_NOT_ALLOWED};
}
status_t BClipboard::Commit(bool fail_if_changed)
{
	if (!IsLocked()) {
		return B_NOT_ALLOWED;
	}
	if (fail_if_changed) {
		uint32 now = 0;
		if (const status_t s = fData->system_count(now); s == B_OK && now != fData->count) {
			return B_ERROR;
		}
	}
	BMessage m = fData->ask(kClipWrite), reply;
	status_t s = m.AddMessage("data", &fData->data);
	if (s == B_OK && be_app_messenger.IsValid()) {
		s = m.AddMessenger("source", be_app_messenger);
	}
	if (s != B_OK) {
		return s;
	}
	s = registrar_link().ask(m, reply);
	if (s == B_NO_INIT) {
		fData->count++;
		fData->source = be_app_messenger;
		return B_OK;
	}
	if (s == B_OK) {
		fData->count = reply.GetUInt32("count", 0);
		fData->age = registrar_link().age();
		fData->source = be_app_messenger;
	}
	return s;
}
status_t BClipboard::Revert()
{
	return IsLocked() ? fData->fetch(true) : status_t{B_NOT_ALLOWED};
}
BMessenger BClipboard::DataSource() const
{
	return IsLocked() ? fData->source : BMessenger();
}
BMessage* BClipboard::Data() const
{
	return IsLocked() ? &fData->data : nullptr;
}
