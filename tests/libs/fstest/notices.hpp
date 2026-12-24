// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A session's ring of notices for tests of a server's core (LLD-06.6): the two regions as plain
// memory, the server's side opened in the core, and the client's own reader.
#pragma once

#include <cstdlib>
#include <kaos/fs/notices.hpp>
#include <kaos/fsserver/core.hpp>
#include <kaos/fsserver/notices.hpp>
#include <string>
#include <vector>

namespace kaos::test {

struct Told { // a notice, as a test compares it
	uint8_t opcode = 0, kind = 0;
	uint32_t fields = 0;
	uint64_t cookie = 0, ino = 0, directory = 0, to = 0;
	std::string name;
	bool operator==(const Told&) const = default;
};

class NoticeEnd
{
  public:
	explicit NoticeEnd(size_t slots = KAOS_FS_NOTICE_SLOTS)
	    : slots_(slots), server_bytes_(fsserver::NoticeRing::bytes(slots)),
	      // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
	      server_(static_cast<std::byte*>(std::aligned_alloc(4096, round(server_bytes_)))),
	      // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
	      client_(static_cast<std::byte*>(std::aligned_alloc(4096, fs::kNoticeClientBytes)))
	{
		__builtin_memset(server_, 0, round(server_bytes_));
		__builtin_memset(client_, 0, fs::kNoticeClientBytes);
	}
	~NoticeEnd()
	{
		std::free(server_); // NOLINT(cppcoreguidelines-no-malloc)
		std::free(client_); // NOLINT(cppcoreguidelines-no-malloc)
	}
	NoticeEnd(const NoticeEnd&) = delete;
	NoticeEnd& operator=(const NoticeEnd&) = delete;

	// What NOTICES does: the client's page is made, the server opens its side, the client reads.
	bool open(fsserver::Core& core, uint64_t badge)
	{
		return fs::NoticeReader::format(client_, fs::kNoticeClientBytes) &&
		       core.notices_open(badge, server_, server_bytes_, client_, fs::kNoticeClientBytes,
		                         slots_) &&
		       reader.attach(client_, fs::kNoticeClientBytes, server_, server_bytes_);
	}
	// All that is there. False: the ring is broken.
	bool drain(std::vector<Told>& out)
	{
		for (;;) {
			fs::Notice n;
			const fs::NoticeReader::Got got = reader.next(n);
			if (got != fs::NoticeReader::One) {
				return got == fs::NoticeReader::None;
			}
			out.push_back({.opcode = n.head.opcode,
			               .kind = n.head.kind,
			               .fields = n.head.fields,
			               .cookie = n.head.cookie,
			               .ino = n.head.ino,
			               .directory = n.head.directory,
			               .to = n.head.to,
			               .name = std::string(n.text())});
		}
	}
	std::byte* server() { return server_; }
	std::byte* client() { return client_; }
	size_t server_bytes() const { return server_bytes_; }
	fs::NoticeReader reader;

  private:
	static size_t round(size_t bytes) { return (bytes + 4095) & ~size_t{4095}; }
	size_t slots_, server_bytes_;
	std::byte *server_, *client_;
};

} // namespace kaos::test
