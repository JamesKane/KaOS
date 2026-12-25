// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What was opened lately (LLD-03.4 §4.8): documents, folders and applications, without a file or a
// thread.
#pragma once

#include <Message.h>
#include <string>
#include <vector>

namespace kaos::registrar {

inline constexpr size_t kRecentMax = 100; // of each kind
inline constexpr int32 kRecentKinds = 3;  // 0 document, 1 folder, 2 application

struct Recent {
	std::string path;         // volumes have other numbers after a restart
	int64 node = 0, made = 0; // the file there: its number, and when it was made
	std::string folder;    // of the program that added it (LLD-03.5 §4.2); empty: the registrar did
	std::string signature; // that it said
	std::string type;      // the file's
	uint32 rights = 0;     // that the ref had
};

class Recents
{
  public:
	void add(int32 kind, Recent&& entry); // it is the newest
	// Newest first. `folder` null: everybody's, and each file once. `types`: any of them, or of
	// their supertypes; none: all.
	struct Wanted {
		const std::string* folder = nullptr;
		std::string signature;
		std::vector<std::string> types;
	};
	std::vector<Recent> list(int32 kind, const Wanted& wanted) const;

	status_t to(BMessage& file) const;
	// False: it cannot be read, and there is nothing in the lists.
	bool from(const BMessage& file);

  private:
	std::vector<Recent> kinds_[kRecentKinds]; // newest first
};

} // namespace kaos::registrar
