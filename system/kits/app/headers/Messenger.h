/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * BMessenger (LLD-04.3 §3.1): where a message can go. One in another team is a capability, so
 * nobody can make one up. Copying costs nothing.
 */
#ifndef _MESSENGER_H
#define _MESSENGER_H

#include <OS.h>

class BHandler;
class BLooper;
class BMessage;

namespace BPrivate {
class Target;
struct MessengerAccess;
} // namespace BPrivate

class B_PUBLIC B_ABI_PLAIN BMessenger
{
  public:
	constexpr BMessenger() noexcept =
	    default; /* not valid; as a return address: no answer wanted */
	/* Without a looper the handler's own; without a handler the looper's preferred one. */
	BMessenger(const BHandler* handler, const BLooper* looper = nullptr,
	           status_t* result = nullptr);
	/* A program that runs, by its signature, its team, or both. B_PERMISSION_DENIED: it is one that
	   this program may not script. */
	explicit BMessenger(const char* signature, team_id team = -1, status_t* result = nullptr);
	BMessenger(const BMessenger& other) noexcept;
	BMessenger(BMessenger&& other) noexcept;
	~BMessenger();
	BMessenger& operator=(const BMessenger& other) noexcept;
	BMessenger& operator=(BMessenger&& other) noexcept;
	status_t SetTo(const BHandler* handler, const BLooper* looper = nullptr);

	bool IsValid() const;
	bool IsTargetLocal() const;
	/* Null: it is in another team, is gone, or the messenger is for the preferred handler. */
	BHandler* Target(BLooper** looper) const;
	bool LockTarget() const;
	status_t LockTargetWithTimeout(bigtime_t timeout) const;
	team_id Team() const; /* of another team: what that one says */

	/*
	 * The message is copied. Where the answer should go is be_app_messenger if nothing is said;
	 * BMessenger() wants none. To a looper of this team nothing ever waits; to another team until
	 * there is room, at most `timeout`: B_WOULD_BLOCK, B_TIMED_OUT.
	 */
	status_t SendMessage(uint32 command, BHandler* reply_to = nullptr) const;
	status_t SendMessage(BMessage* message, BHandler* reply_to = nullptr,
	                     bigtime_t timeout = B_INFINITE_TIMEOUT) const;
	status_t SendMessage(BMessage* message, const BMessenger& reply_to,
	                     bigtime_t timeout = B_INFINITE_TIMEOUT) const;
	/*
	 * These wait for the answer. B_WOULD_DEADLOCK: it cannot come, since its loopers wait for each
	 * other and for this thread.
	 */
	status_t SendMessage(uint32 command, BMessage* reply) const;
	status_t SendMessage(BMessage* message, BMessage* reply,
	                     bigtime_t delivery_timeout = B_INFINITE_TIMEOUT,
	                     bigtime_t reply_timeout = B_INFINITE_TIMEOUT) const;

	/*
	 * A copy that lets another team script the handler too: get and set its properties, and send it
	 * what the user would. Any other messenger that leaves the team is for messages alone.
	 */
	BMessenger ForScripting() const;
	/* To another team: a ring of its own from the first message on. It is opened anyway if it pays.
	 */
	void SetConnection(bool keep) const;

	bool operator==(const BMessenger& other) const; /* the same handler */
	uint32 HashValue() const;

  private:
	friend struct BPrivate::MessengerAccess;

	BPrivate::Target* fTarget = nullptr;
};

B_PUBLIC extern BMessenger be_app_messenger;

#endif /* _MESSENGER_H */
