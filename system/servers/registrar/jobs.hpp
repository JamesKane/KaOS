// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Requests that wait for a thread of their own, because their answers need files.
#pragma once

#include "server.hpp"

#include <deque>
#include <memory>

namespace kaos::registrar {

struct Job {
	std::unique_ptr<BMessage> request;
	Asking who;

	void reply(BMessage& with, status_t error) const
	{
		(void)with.AddInt32("error", error);
		(void)request->SendReply(&with, static_cast<BHandler*>(nullptr), bigtime_t{0});
	}
};

class Jobs
{
  public:
	void put(Job&& job); // or answers that there are too many
	Job take();          // waits

  private:
	service::Lock lock_;
	std::deque<Job> jobs_;
	uint32_t turn_ = 0;
};

} // namespace kaos::registrar
