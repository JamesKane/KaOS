// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// An application that the registrar starts (LLD-03.4 §8). It registers, and does what the test asks
// it by message: the words are app.hpp's.
#include "app.hpp"

#include "../../../system/kits/app/message/caps.hpp"
#include "../../../system/kits/app/transport/kernel.hpp"
#include "../../../system/kits/storage/private/storage.hpp"
#include "../../../system/servers/registrar/requests.hpp"
#include "kernel_kit.hpp"

#include <AppDefs.h>
#include <Application.h>
#include <Clipboard.h>
#include <Entry.h>
#include <MimeType.h>
#include <cstdlib>
#include <cstring>
#include <kaos/abi/ipc.h>
#include <kaos/abi/kinds.h>
#include <kaos/fs/namespace.hpp>
#include <kaos/logclient/logclient.hpp>
#include <kaos/messenger.h>
#include <kaos/service/service.hpp>
#include <string>

namespace {

using namespace kaos;
using service::self;

fs::Namespace* g_names;

Caller me()
{
	return {.words = BPrivate::message_words(), .support = self().support};
}
BMessenger registrar_desk()
{
	kaos_handle_t copy = 0;
	(void)BPrivate::copy_handle(self().startup.slot(KAOS_SLOT_REGISTRAR), copy);
	return BPrivate::messenger_over(copy);
}

class App : public BApplication
{
  public:
	explicit App(const char* signature) : BApplication(signature) {}

	void MessageReceived(BMessage* m) override
	{
		BMessage reply(B_REPLY);
		status_t status = B_OK;
		switch (m->what) {
		case kAppGot:
			for (const std::string& s : got_) {
				(void)reply.AddString("got", s.c_str());
			}
			(void)reply.AddInt32("ready", ready_);
			for (uint32_t i = 0; i < self().startup.header().argc; i++) {
				(void)reply.AddString("argv", self().startup.argument(i));
			}
			break;
		case kAppOpen:
			status = open(m->GetString("path", ""), m->GetUInt32("rights", 0));
			break;
		case kAppMake: {
			fs::Fid f;
			status = g_names->open(me(), m->GetString("path", ""),
			                       uint32_t{KAOS_FS_WALK_CREATE} | KAOS_FS_WALK_EXCL, KAOS_FS_WRITE,
			                       0755, f);
			if (status == B_OK) {
				(void)g_names->close(me(), f);
			}
			break;
		}
		case kAppLaunch: { // it asks for a launch itself, and gives the registrar's answer on
			BMessage ask(registrar::kLaunch), answer;
			if (const char* const path = m->GetString("path", nullptr); path != nullptr) {
				entry_ref ref;
				status = ref_of(path, ref);
				(void)ask.AddRef("ref", &ref);
			} else {
				(void)ask.AddString("type", m->GetString("type", ""));
			}
			if (m->HasString("argv")) {
				(void)ask.AddString("argv", m->GetString("argv", ""));
			}
			if (status == B_OK) {
				status = registrar_desk().SendMessage(&ask, &answer);
				(void)reply.AddInt32("answer", answer.GetInt32("error", B_ERROR));
				(void)reply.AddInt64("team", answer.GetInt64("team", -2));
			}
			break;
		}
		case kAppAsk: {
			BMessage ask, answer;
			status = m->FindMessage("ask", &ask);
			if (const char* const path = m->GetString("path", nullptr); path != nullptr) {
				entry_ref ref;
				status = ref_of(path, ref, m->GetUInt32("rights", 0));
				(void)ask.AddRef("ref", &ref);
			}
			if (status == B_OK && m->GetBool("later", false)) {
				status = registrar_desk().SendMessage(&ask, this);
				break;
			}
			if (status == B_OK) {
				status = registrar_desk().SendMessage(&ask, &answer);
				(void)reply.AddInt32("answer", answer.GetInt32("error", B_ERROR));
				// What the refs open: their names, and what may be done with them.
				entry_ref ref;
				for (int32 i = 0; answer.FindRef("ref", i, &ref) == B_OK; i++) {
					(void)reply.AddString("name", ref.name);
					(void)reply.AddUInt32("opens", opens(ref));
				}
				(void)reply.AddMessage("whole", &answer);
			}
			break;
		}
		case kAppClip: {
			if (!be_clipboard->Lock()) {
				status = B_ERROR;
				break;
			}
			(void)reply.AddString("text", be_clipboard->Data()->GetString("text", ""));
			if (const char* const text = m->GetString("text", nullptr); text != nullptr) {
				(void)be_clipboard->Clear();
				(void)be_clipboard->Data()->AddString("text", text);
				status = be_clipboard->Commit();
			}
			be_clipboard->Unlock();
			break;
		}
		case kAppType: {
			char preferred[B_MIME_TYPE_LENGTH] = "";
			(void)BMimeType(m->GetString("type", "")).GetPreferredApp(preferred);
			(void)reply.AddString("app", preferred);
			entry_ref ref;
			BMimeType is;
			status = BEntry(m->GetString("path", "")).GetRef(&ref);
			status = status == B_OK ? BMimeType::GuessMimeType(&ref, &is) : status;
			(void)reply.AddString("is", is.IsValid() ? is.Type() : "");
			break;
		}
		case kAppSlot: {
			bool there = false;
			for (uint32_t i = KAOS_STARTUP_SLOTS_FIXED; i < self().startup.header().slot_count;
			     i++) {
				const kaos_startup_slot& s = self().startup.slots()[i];
				there = there || (s.name != 0 && std::strcmp(self().startup.string(s.name),
				                                             m->GetString("name", "")) == 0);
			}
			status = there ? B_OK : B_NAME_NOT_FOUND;
			break;
		}
		case kAppEnd:
			(void)m->SendReply(&reply);
			(void)snooze(20'000); // the reply goes out
			end_team(m->GetInt32("code", 0));
		case B_REPLY:
			got_.push_back("later " + std::to_string(m->GetInt32("error", 1)));
			return;
		case kAppQuits:
			how_ = m->GetInt32("how", 0);
			break;
		case kAppNote:
			got_.push_back("note " + std::to_string(m->GetInt32("n", -1)));
			return;
		default:
			BApplication::MessageReceived(m);
			return;
		}
		(void)reply.AddInt32("status", status);
		(void)m->SendReply(&reply);
	}
	bool QuitRequested() override
	{
		BMessage* const m = CurrentMessage();
		if (!m->GetBool("_shutdown_", false) || how_ == kQuitsNever) {
			return false;
		}
		if (how_ == kQuitsSoon) {
			BMessage reply(B_REPLY);
			(void)reply.AddBool("result", true);
			(void)m->SendReply(&reply);
			(void)snooze(100'000); // it writes its files
			end_team(0);
		}
		return true; // the looper goes, and the team stays
	}
	void ArgvReceived(int32 argc, char** argv) override
	{
		std::string all = "argv";
		for (int32 i = 1; i < argc; i++) {
			all += std::string(" ") + argv[i];
		}
		got_.push_back(all);
	}
	void RefsReceived(BMessage* m) override
	{
		entry_ref ref;
		const status_t status = m->FindRef("refs", &ref);
		got_.push_back(std::string("refs ") + (ref.name == nullptr ? "" : ref.name) +
		               (status == B_OK && read(ref) == B_OK ? " open" : " shut"));
	}
	void ReadyToRun() override { ready_ = int32(got_.size()); }

  private:
	static status_t open(const char* path, uint32 rights)
	{
		fs::Fid f;
		const status_t s = g_names->open(me(), path, 0, rights, 0, f);
		if (s == B_OK) {
			(void)g_names->close(me(), f);
		}
		return s;
	}
	static status_t ref_of(const char* path, entry_ref& ref,
	                       uint32 rights = uint32_t{KAOS_FS_READ} | KAOS_FS_READ_ATTR)
	{
		fs::Fid f;
		kaos_node_info info{};
		const status_t s = g_names->open(me(), path, 0, rights | KAOS_FS_EXPORT, 0, f, &info);
		if (s != B_OK) {
			return s;
		}
		kaos_handle_t badge = 0;
		const status_t given =
		    g_names->session(me(), f.volume)->export_node(me(), f.number, info.rights, badge);
		(void)g_names->close(me(), f);
		ref = entry_ref(dev_t(f.volume), 1, std::strrchr(path, '/') + 1);
		ref.cap = given == B_OK ? new BPrivate::SharedHandle(badge) : nullptr;
		return given;
	}
	// The rights that it has; 0: none.
	static uint32 opens(const entry_ref& ref)
	{
		uint32_t number = 0;
		kaos_node_info info{};
		if (ref.cap == nullptr ||
		    g_names->take_number(me(), uint32_t(ref.device), number) != B_OK) {
			return 0;
		}
		return g_names->session(me(), uint32_t(ref.device))
		                   ->redeem(me(), ref.cap->handle(), number, 0, false, &info) == B_OK
		           ? info.rights
				   : 0;
	}
	static status_t read(const entry_ref& ref)
	{
		uint32_t number = 0;
		status_t s = ref.cap == nullptr ? status_t{B_NOT_ALLOWED}
		                                : g_names->take_number(me(), uint32_t(ref.device), number);
		if (s == B_OK) {
			s = g_names->session(me(), uint32_t(ref.device))
			        ->redeem(me(), ref.cap->handle(), number, KAOS_FS_READ, false, nullptr);
		}
		return s;
	}
	std::vector<std::string> got_;
	int32 how_ = kQuitsSoon;
	int32 ready_ = -1; // how much had come before ReadyToRun()
};

} // namespace

// It is no service, so it has not their main().
namespace kaos::service {
namespace {
Self g_self;
}
const Self& self()
{
	return g_self;
}
Caller me() // the first thread's; the others are the kit's
{
	return {.words = reinterpret_cast<uint64_t*>(g_self.startup.header().msg_page),
	        .support = g_self.support};
}
kaos_handle_t own_domain()
{
	return g_self.startup.slot(KAOS_SLOT_DOMAIN);
}
} // namespace kaos::service

extern "C" void kaos_host_main(uint64_t block, uint64_t support)
{
	using kaos::service::g_self;
	if (startup_open(reinterpret_cast<const void*>(block), g_self.startup) != StartupError::Ok) {
		std::abort();
	}
	g_self.support = reinterpret_cast<const kaos_support_page*>(support);
	auto* const status = reinterpret_cast<kaos_status_page*>(g_self.startup.header().status_page);
	if (status != nullptr) { // or the registrar says that it did not start
		__atomic_store_n(&status->state, uint32_t{KAOS_STATE_ENTERED}, __ATOMIC_RELEASE);
	}
	kernel_kit_begin(reinterpret_cast<uint64>(service::me().words),
	                 self().startup.slot(KAOS_SLOT_DOMAIN), self().support);
	g_names = BPrivate::storage_names();
	auto* const app = new App(self().startup.string(self().startup.header().signature));
	if (const status_t s = app->InitCheck(); s != B_OK) {
		const std::string text = "app: REGISTER answers " + std::to_string(s);
		log::Writer(self().startup.slot(KAOS_SLOT_SYSLOG))
		    .write(::me(), 5, {text.data(), text.size()});
		end_team(s == B_ALREADY_RUNNING ? 4 : 5);
	}
	(void)app->Run();
	for (;;) { // it has quit, and the team stays
		(void)snooze(1'000'000'000);
	}
}
