/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * BRoster (LLD-03.4 §3.2): the programs that run, and how one is started. The registrar has them;
 * a call waits up to 10 s while that starts again. B_NO_INIT: this program has no registrar.
 */
#ifndef _ROSTER_H
#define _ROSTER_H

#include <Entry.h>
#include <Messenger.h>
#include <StorageDefs.h>

class BList;
class BMessage;

struct B_PUBLIC B_ABI_PLAIN app_info {
	thread_id thread = -1;
	team_id team = -1;
	port_id port = -1; /* always: a BMessenger reaches a program */
	uint32 flags = 0;
	entry_ref ref; /* names the program and opens nothing */
	char signature[B_MIME_TYPE_LENGTH] = "";
};

/* app_info::flags */
#define B_SINGLE_LAUNCH 0x0
#define B_MULTIPLE_LAUNCH 0x1
#define B_EXCLUSIVE_LAUNCH 0x2
#define B_LAUNCH_MASK 0x3
#define B_BACKGROUND_APP 0x4
#define B_ARGV_ONLY 0x8

enum watching_request_flags {
	B_REQUEST_LAUNCHED = 0x1,
	B_REQUEST_QUIT = 0x2,
	B_REQUEST_ACTIVATED = 0x4,
};

/* What a watcher gets, with "mime_sig", "team" (int64), "thread" (int64), "flags" and "ref". */
enum {
	B_SOME_APP_LAUNCHED = 'BRAS',
	B_SOME_APP_QUIT = 'BRAQ',
	B_SOME_APP_ACTIVATED = 'BRAW',
};

class B_PUBLIC B_ABI_PLAIN BRoster
{
  public:
	bool IsRunning(const char* signature) const;
	bool IsRunning(const entry_ref* ref) const;
	team_id TeamFor(const char* signature) const; /* or an error */
	team_id TeamFor(const entry_ref* ref) const;
	/* The items are team ids: (team_id)(addr_t)item. */
	void GetAppList(BList* teams) const;
	void GetAppList(const char* signature, BList* teams) const;

	status_t GetAppInfo(const char* signature, app_info* info) const;
	status_t GetAppInfo(const entry_ref* ref, app_info* info) const;
	status_t GetRunningAppInfo(team_id team, app_info* info) const;
	status_t GetActiveAppInfo(app_info* info) const;

	/* The program for a type, a signature or a file. The ref opens nothing. */
	status_t FindApp(const char* type, entry_ref* app) const;
	status_t FindApp(const entry_ref* file, entry_ref* app) const;

	/* To every program, for those that may script any; to others to their own. */
	status_t Broadcast(BMessage* message) const;
	status_t Broadcast(BMessage* message, const BMessenger& reply_to) const;

	status_t StartWatching(const BMessenger& target,
	                       uint32 events = B_REQUEST_LAUNCHED | B_REQUEST_QUIT) const;
	status_t StopWatching(const BMessenger& target) const;

	/* The app_server decides. */
	status_t ActivateApp(team_id team) const;

	/*
	 * B_ALREADY_RUNNING: that one runs and got the messages; `team` is its. What the launched
	 * program is to open needs a ref with its capability. These wait for the user if the user is
	 * asked.
	 */
	status_t Launch(const char* type, BMessage* message = nullptr, team_id* team = nullptr) const;
	status_t Launch(const char* type, const BList* messages, team_id* team = nullptr) const;
	status_t Launch(const char* type, int argc, const char* const* args,
	                team_id* team = nullptr) const;
	status_t Launch(const entry_ref* ref, const BMessage* message = nullptr,
	                team_id* team = nullptr) const;
	status_t Launch(const entry_ref* ref, const BList* messages, team_id* team = nullptr) const;
	status_t Launch(const entry_ref* ref, int argc, const char* const* args,
	                team_id* team = nullptr) const;

	/* "refs", the latest first. A program sees what it added itself. */
	void GetRecentDocuments(BMessage* refs, int32 max, const char* type = nullptr,
	                        const char* signature = nullptr) const;
	void GetRecentDocuments(BMessage* refs, int32 max, const char* types[], int32 type_count,
	                        const char* signature = nullptr) const;
	void GetRecentFolders(BMessage* refs, int32 max, const char* signature = nullptr) const;
	void GetRecentApps(BMessage* refs, int32 max) const;
	void AddToRecentDocuments(const entry_ref* document, const char* signature = nullptr) const;
	void AddToRecentFolders(const entry_ref* folder, const char* signature = nullptr) const;
};

B_PUBLIC extern const BRoster* const be_roster;

#endif /* _ROSTER_H */
