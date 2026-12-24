/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * BApplication (LLD-04.3 §4.12): the program's first looper, whose thread is the one that calls
 * Run(). What needs the app_server, the registrar and files comes with them.
 */
#ifndef _APPLICATION_H
#define _APPLICATION_H

#include <Looper.h>

namespace BPrivate {
struct AppData;
}

class B_PUBLIC BApplication : public BLooper
{
  public:
	explicit BApplication(const char* signature);
	BApplication(const char* signature, status_t* error);
	explicit BApplication(BMessage* archive);
	~BApplication() override;
	static BArchivable* Instantiate(BMessage* archive);
	status_t Archive(BMessage* into, bool deep = true) const override;
	status_t Perform(perform_code code, void* argument) override;
	status_t InitCheck() const;

	thread_id Run() override; /* until the program is to quit */
	void Quit() override;     /* does not delete it */
	bool QuitRequested() override;
	virtual void Pulse();
	virtual void ReadyToRun();
	virtual void ArgvReceived(int32 argc, char** argv);
	virtual void AppActivated(bool active);
	virtual void RefsReceived(BMessage* message);
	virtual void AboutRequested();
	void MessageReceived(BMessage* message) override;
	BHandler* ResolveSpecifier(BMessage* message, int32 index, BMessage* specifier, int32 form,
	                           const char* property) override;
	status_t GetSupportedSuites(BMessage* data) override;
	void DispatchMessage(BMessage* message, BHandler* handler) override;

	int32 CountLoopers() const;
	BLooper* LooperAt(int32 index) const;
	bool IsLaunching() const; /* before ReadyToRun() */
	const char* Signature() const;
	void SetPulseRate(bigtime_t rate); /* 0: none */

	/* It is asked to quit before the application is. */
	status_t RegisterLooper(BLooper* looper);
	status_t UnregisterLooper(BLooper* looper);

  private:
	BPrivate::AppData* fApp;
};

B_PUBLIC extern BApplication* be_app;

#endif /* _APPLICATION_H */
