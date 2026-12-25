// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BApplication (LLD-04.3 §4.12). applink.hpp is its way to the registrar.
#include "../private/kaos/messenger.h"
#include "applink.hpp"
#include "kit_data.hpp"

#include <AppDefs.h>
#include <Application.h>
#include <MessageRunner.h>
#include <algorithm>

namespace BPrivate {

AppLink::~AppLink() = default;
// Where the kit's own is left out (roster/link.cpp): tests of the loopers, and the servers.
[[gnu::weak]] AppLink* app_link()
{
	return nullptr;
}

struct AppData {
	BString signature;
	status_t status = B_OK;
	bool ready = false;
	std::vector<BMessenger> loopers; // asked to quit before the application
	std::unique_ptr<BMessageRunner> pulse;
};

} // namespace BPrivate

using namespace BPrivate;

constinit BApplication* be_app = nullptr;

namespace {

// "application/x-vnd.Someone-Program", or another MIME type of an application.
status_t check_signature(const char* signature)
{
	constexpr std::string_view kSuper = "application/";
	const std::string_view s = signature == nullptr ? "" : signature;
	return s.size() > kSuper.size() && s.size() < 240 && s.starts_with(kSuper) &&
	               s.find('/', kSuper.size()) == std::string_view::npos
	           ? B_OK
			   : B_BAD_VALUE;
}

void withdraw()
{
	if (AppLink* const link = app_link(); link != nullptr) {
		link->withdraw();
	}
}

} // namespace

BApplication::BApplication(const char* signature) : BLooper("application"), fApp(new AppData)
{
	fApp->signature = signature;
	if (be_app != nullptr) {
		stop("a program has one BApplication");
	}
	fApp->status = check_signature(signature);
	be_app = this;
	be_app_messenger = BMessenger(this);
	(void)rename_thread(find_thread(nullptr), "application");
	if (AppLink* const link = app_link(); link != nullptr && fApp->status == B_OK) {
		// Before what the registrar has kept for it, and that before B_READY_TO_RUN.
		if (BMessage argv; link->arguments(argv)) {
			(void)PostMessage(&argv);
		}
		fApp->status = link->enroll(signature, this);
	}
}
BApplication::BApplication(const char* signature, status_t* error) : BApplication(signature)
{
	if (error != nullptr) {
		*error = InitCheck();
	}
}
BApplication::BApplication(BMessage* archive)
    : BApplication(archive == nullptr ? nullptr : archive->GetString("mime_sig"))
{
}
BApplication::~BApplication()
{
	withdraw();
	be_app_messenger = BMessenger();
	be_app = nullptr;
	delete fApp;
}
BArchivable* BApplication::Instantiate(BMessage* archive)
{
	return validate_instantiation(archive, "BApplication") ? new BApplication(archive) : nullptr;
}
status_t BApplication::Archive(BMessage* into, bool deep) const
{
	const status_t status = BLooper::Archive(into, deep);
	return status == B_OK ? into->AddString("mime_sig", fApp->signature) : status;
}
status_t BApplication::Perform(perform_code code, void* argument)
{
	return BLooper::Perform(code, argument);
}
status_t BApplication::InitCheck() const
{
	return fApp->status;
}

thread_id BApplication::Run()
{
	if (fApp->status != B_OK) {
		return fApp->status;
	}
	LooperAccess::drain(LooperAccess::data(*this)); // what came on a ring so far is first too
	(void)PostMessage(B_READY_TO_RUN);
	Loop();
	withdraw();
	return find_thread(nullptr);
}
void BApplication::Quit()
{
	must_be_locked(this, "Quit()");
	LooperData& d = LooperAccess::data(*this);
	if (!d.run_called || Thread() != find_thread(nullptr)) {
		if (d.run_called) {
			const Ref<LooperCore> core = d.core;
			(void)PostMessage(_QUIT_);
			(void)core->unlock_fully();
			wait_for_end(*core);
		}
		return;
	}
	d.terminating = true;
}
bool BApplication::QuitRequested()
{
	// The loopers one by one, none of them locked while another is.
	for (const BMessenger& m : std::vector(fApp->loopers)) {
		BLooper* looper = nullptr;
		if (!m.LockTarget()) {
			continue; // it is gone
		}
		(void)m.Target(&looper);
		if (!looper->QuitRequested()) {
			looper->Unlock();
			return false;
		}
		looper->Quit();
	}
	fApp->loopers.clear();
	return true;
}
void BApplication::Pulse()
{
}
void BApplication::ReadyToRun()
{
}
void BApplication::ArgvReceived(int32, char**)
{
}
void BApplication::AppActivated(bool)
{
}
void BApplication::RefsReceived(BMessage*)
{
}
void BApplication::AboutRequested()
{
}

void BApplication::DispatchMessage(BMessage* message, BHandler* handler)
{
	if (handler != this) {
		BLooper::DispatchMessage(message, handler);
		return;
	}
	switch (message->what) {
	case B_ARGV_RECEIVED: {
		std::vector<char*> argv;
		const char* text = nullptr;
		for (int32 i = 0; message->FindString("argv", i, &text) == B_OK; i++) {
			argv.push_back(const_cast<char*>(text));
		}
		const auto argc = int32(argv.size());
		argv.push_back(nullptr);
		if (argc > 0) {
			ArgvReceived(argc, argv.data());
		}
		break;
	}
	case B_REFS_RECEIVED:
		RefsReceived(message);
		break;
	case B_READY_TO_RUN:
		if (!std::exchange(fApp->ready, true)) {
			ReadyToRun();
		}
		break;
	case B_ABOUT_REQUESTED:
		AboutRequested();
		break;
	case B_PULSE:
		Pulse();
		break;
	case B_APP_ACTIVATED: {
		bool active = false;
		if (message->FindBool("active", &active) == B_OK) {
			AppActivated(active);
		}
		break;
	}
	case kGrantGone:
		if (AppLink* const link = app_link(); link != nullptr) {
			link->lost(*message);
		}
		break;
	default:
		BLooper::DispatchMessage(message, handler);
	}
}

int32 BApplication::CountLoopers() const
{
	return count_loopers();
}
BLooper* BApplication::LooperAt(int32 index) const
{
	return looper_at(index);
}
bool BApplication::IsLaunching() const
{
	return !fApp->ready;
}
const char* BApplication::Signature() const
{
	return fApp->signature.String();
}
void BApplication::SetPulseRate(bigtime_t rate)
{
	const BMessage pulse(B_PULSE);
	fApp->pulse = rate <= 0 ? nullptr
	                        : std::make_unique<BMessageRunner>(BMessenger(this), pulse, rate, -1,
	                                                           BMessenger());
}

status_t BApplication::RegisterLooper(BLooper* looper)
{
	const BMessenger m(looper);
	if (!m.IsValid()) {
		return B_BAD_VALUE;
	}
	if (std::ranges::find(fApp->loopers, m) != fApp->loopers.end()) {
		return B_ERROR;
	}
	fApp->loopers.push_back(m);
	return B_OK;
}
status_t BApplication::UnregisterLooper(BLooper* looper)
{
	return std::erase(fApp->loopers, BMessenger(looper)) == 0 ? B_ERROR : B_OK;
}
