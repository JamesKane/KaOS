// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// `/var/log/syslog` (LLD-03.7 §4.9): the ring's lines go there, once each. A line that has been
// written may still be lost while no sync has seen it: the volume's server can end. So this knows
// at which offset which line ends, back to the last sync, and goes on from what is really there.
#pragma once

#include "lines.hpp"

#include <kaos/fs/folder.hpp>
#include <kaos/service/lock.hpp>

namespace kaos::log {

inline constexpr uint32_t kOlderFiles = 4;
inline constexpr uint64_t kFileMax = uint64_t{1024} * 1024, kSyncAfter = 5'000'000'000;

class LogFile
{
  public:
	// `lock` guards the ring. `boot`: this boot's id.
	LogFile(Ring& ring, service::Lock& lock, uint64_t most, const uint64_t (&boot)[2])
	    : ring_(ring), lock_(lock), most_(most), boot_{boot[0], boot[1]}
	{
	}

	enum class Way : uint8_t { Fine, NoVolume, Never, Full };
	// Writes what is new, and syncs if it is time or `sync` says so. NoVolume: not now, try
	// again. Never: there is no vfs. Full: also without the older files.
	Way step(const Caller& me, bool sync);
	// When step() has to run although no line has come; 0: never.
	uint64_t due() const { return sync_at_; }

  private:
	struct Mark {
		uint64_t end = 0, serial = 0, kernel = 0;
	};
	struct Stamp { // the attribute: which of the kernel's records of which boot are in the files
		uint64_t boot[2], kernel;
	};

	fs::status_t open(const Caller& me);
	fs::status_t resume(const Caller& me, uint64_t size);
	fs::status_t write_some(const Caller& me, bool& more);
	fs::status_t rotate(const Caller& me);
	fs::status_t sync(const Caller& me);
	fs::status_t stamp(const Caller& me, uint64_t kernel);
	bool drop_oldest(const Caller& me);

	Ring& ring_;
	service::Lock& lock_;
	uint64_t most_, boot_[2];
	fs::Folder folder_{"/var/log", 0755, 10'000'000'000};
	fs::Fid file_;
	// marks_[0] is what the last sync had; the last one is where the next line goes.
	static constexpr uint32_t kMarks = 64;
	Mark marks_[kMarks]{};
	uint32_t mark_count_ = 0; // 0: this program has not seen the file yet
	uint64_t sync_at_ = 0;    // 0: nothing is unsynced
	bool urgent_ = false;
	char piece_[KAOS_FS_AREA]{};
};

} // namespace kaos::log
