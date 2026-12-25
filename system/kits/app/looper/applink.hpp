// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What BApplication wants of the registrar (LLD-04.3 §4.12). The loopers know no more of it, so
// that they can be tested without one.
#pragma once

#include <Message.h>
#include <Messenger.h>

namespace BPrivate {

class AppLink
{
  public:
	AppLink() = default;
	AppLink(const AppLink&) = delete;
	AppLink& operator=(const AppLink&) = delete;
	virtual ~AppLink();
	// The command line, as B_ARGV_RECEIVED. False: there are no arguments.
	virtual bool arguments(BMessage& message) = 0;
	// B_OK without a registrar too.
	virtual status_t enroll(const char* signature, BHandler* application) = 0;
	virtual void withdraw() = 0;
	// kGrantGone: perhaps of the messenger that the registrar alone had. Then so is the registrar.
	virtual void lost(const BMessage& notice) = 0;
};
AppLink* app_link(); // null: nobody started this program (tests)

} // namespace BPrivate
