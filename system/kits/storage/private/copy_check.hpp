// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The question before a copy to a volume without attributes (LLD-06.9 §4.1): what would be lost?
// For cp, mv, pax and Tracker. The copy itself counts too, since things may change meanwhile.
#pragma once

#include <Entry.h>
#include <StorageDefs.h>
#include <SupportDefs.h>
#include <string>
#include <vector>

class BDirectory;
class BNode;

namespace BPrivate {

inline constexpr size_t kReportMax = 1000; // files that are named; the rest are only counted

struct LostAttribute {
	std::string name;
	type_code type = 0;
	off_t size = 0;
};
struct LossyFile {
	entry_ref ref; // of a source, or of what is in one: its name and what opens it
	std::vector<LostAttribute> lost;
};
struct CopyReport {
	int64 files = 0, lossy = 0; // looked at; of them, those that would lose something
	int64 unread = 0;           // that could not be looked at: what they would lose is not known
	off_t bytes = 0;            // of the attributes that would be lost
	std::vector<LossyFile> first;
	bool target_has_attributes = false; // then the rest is 0 and nothing was read
};

// What the caller has a say in.
class CopyProgress
{
  public:
	virtual ~CopyProgress() = default;
	// After each file. False: stop, and check_copy() answers B_CANCELED with what it has so far.
	virtual bool go_on(const CopyReport& /*so_far*/) { return true; }
	// Would the registrar give the file this type by itself, from its name and contents? Then
	// the attribute BEOS:TYPE is no loss.
	virtual bool guessed(const char* /*name*/, BNode& /*node*/, const char* /*type*/)
	{
		return false;
	}
};

status_t check_copy(const std::vector<entry_ref>& sources, const BDirectory& target,
                    CopyReport* report, CopyProgress* progress = nullptr);

} // namespace BPrivate
