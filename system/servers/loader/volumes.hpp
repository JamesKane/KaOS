// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Images from volumes (LLD-03.3 §4.2, §4.4, §4.5): a thread for each volume, which alone waits for
// that volume's server. It never calls what a client sent: it asks the vfs for a session with the
// server, and that server says whether the client's badge is an export of its own.
#pragma once

#include "cache.hpp"

#include <deque>
#include <kaos/fs/session.hpp>
#include <kaos/loader/boot.hpp>
#include <kaos/service/ask.hpp>

namespace kaos::loader {

inline constexpr uint32_t kVolumes = 16; // at a time
inline constexpr uint32_t kQueue = 64, kOfSession = 4;
inline constexpr uint64_t kIoDeadline = 10'000'000'000;

class Volumes
{
  public:
	Volumes(service::Lock& lock, Cache& cache, BootImages& boot)
	    : lock_(lock), cache_(cache), boot_(boot)
	{
	}
	// LOAD, from a receiver: a thread answers it, or it is refused at once.
	void load(service::Ask& ask);

  private:
	struct Request {
		uint64_t session = 0, token = 0;
		kaos_handle_t file = 0;
		uint32_t flags = 0;
	};
	struct Worker {
		Volumes* all = nullptr;
		kaos_handle_t wake = 0;
		// Under the lock.
		uint32_t volume = 0;
		bool busy = false;
		std::deque<Request> queue;
		// The thread's own.
		uint32_t connected = 0; // the volume that `server` is a session with
		kaos_handle_t vfs = 0;
		fs::Session server;
	};
	Worker* worker_for(uint32_t volume);
	static void work(uint64_t worker);
	void serve(Worker& w, uint32_t volume, const Request& r);
	uint32_t connect(Worker& w, uint32_t volume, const Caller& me, ErrorDetail& detail);
	uint32_t redeem(Worker& w, uint32_t volume, const Request& r, const Caller& me,
	                kaos_node_info& node, ErrorDetail& detail);
	uint32_t from_boot(const Request& r, const kaos_node_info& node, Image& out,
	                   ErrorDetail& detail);
	uint32_t from_file(Worker& w, uint32_t volume, const Request& r, const Caller& me,
	                   const kaos_node_info& node, Entry*& out, Hash& digest, Resources& rsrc,
	                   ErrorDetail& detail);
	void bury_dead();

	service::Lock& lock_;
	Cache& cache_;
	BootImages& boot_;
	Worker workers_[kVolumes];
};

} // namespace kaos::loader
