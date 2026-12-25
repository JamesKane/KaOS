// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The MIME database on the volume (LLD-03.4 §3.4, §4.8). One thread writes it, and answers whoever
// asked for that; another one looks at files for UPDATE. Everybody reads the files themselves.
#pragma once

#include "mime.hpp"
#include "server.hpp"

#include <deque>
#include <memory>

namespace kaos::registrar {

class FileStore final : public mime::Store
{
  public:
	explicit FileStore(Files& files) : files_(files) {}
	status_t read(mime::Layer layer, const std::string& type, const char* which,
	              mime::Value& out) const override;
	status_t write(mime::Layer layer, const std::string& type, const char* which,
	               const mime::Value& value) override;
	status_t remove(mime::Layer layer, const std::string& type, const char* which) override;
	status_t make(mime::Layer layer, const std::string& type) override;
	status_t unmake(mime::Layer layer, const std::string& type) override;
	bool has(mime::Layer layer, const std::string& type) const override;
	std::vector<std::string> types() const; // of all layers, sorted, each once

  private:
	Files& files_;
};

class MimeDesk
{
  public:
	explicit MimeDesk(Server& server) : s_(server), store_(server.files), database_(store_) {}

	void open(); // before any thread; the files are open
	void run();  // the threads
	// One of §3.2's, which it answers.
	void serve(std::unique_ptr<BMessage> request, const Asking& who);

	// ---- For any thread ----
	std::string preferred(const std::string& type) const { return database_.preferred(type); }
	std::string guess(const OpenFile& file, std::string_view name);

  private:
	struct Job {
		std::unique_ptr<BMessage> request;
		Asking who;
	};
	struct Queue {
		service::Lock lock;
		std::deque<Job> jobs;
		uint32_t turn = 0;
		bool put(Job&& job);
		Job take(); // waits
	};
	struct Watcher {
		kaos_koid_t team;
		BMessenger target;
	};
	using Kinds = std::vector<mime::Kind>;

	static void write(uint64_t desk);
	static void look(uint64_t desk);
	void change(const BMessage& message, const Asking& who, BMessage& reply);
	status_t set(const BMessage& message, const Asking& who, const std::string& type);
	status_t watch(const BMessage& message, const Asking& who);
	status_t update(const BMessage& message, const Asking& who);
	status_t update(OpenFile& file, const std::string& name, bool recursive, bool force,
	                uint32_t depth);
	bool claimant(const Asking& who, mime::Claimant& out);
	std::shared_ptr<const Kinds> kinds();
	void changed(const std::string& type, uint32 which);
	void write_claims();

	Server& s_;
	FileStore store_;
	mime::Database database_; // its writes: the writer's thread
	Queue writes_, looks_;
	std::vector<Watcher> watchers_; // the writer's
	service::Lock kinds_lock_;
	std::shared_ptr<const Kinds> kinds_; // null: to be read
	uint32_t kinds_age_ = 0;
};

} // namespace kaos::registrar
