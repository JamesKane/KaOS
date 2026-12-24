// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// hey (LLD-04.5 §4.5): scripts a program from a shell. The grammar is there.
#pragma once

#include <Message.h>
#include <Messenger.h>
#include <functional>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace hey {

enum class Exit : int { ok = 0, error = 1, mistake = 2, nobody = 3, not_allowed = 4 };
enum class Print : unsigned char { all, result, nothing };

struct Mistake : std::runtime_error { // in the line
	using std::runtime_error::runtime_error;
};

struct Line {
	Print print = Print::all;
	std::string target; // a signature or a name
	std::optional<team_id> team;
	BMessage message;
	// Not one of hey's own verbs: the program may have it among its commands. If it does not, and
	// `message.what` is not 0, that is what was meant.
	std::string command;
};

using OpenRef = std::function<status_t(const std::string& path, entry_ref& ref)>;
// With the storage kit. A file that is not there is an error.
status_t open_ref(const std::string& path, entry_ref& ref);

// The words are those of the shell, without the program's name. Throws Mistake.
Line parse(std::span<const std::string> words, const OpenRef& open);

// What a command of the program with this name is, or 0.
uint32 find_command(const BMessage& suites, const std::string& name);

std::string text_of(const BMessage& answer, Print print);
// What the answer says of itself.
Exit judge(const BMessage& answer, std::string& why);

// To each in turn, until one does not answer with an error.
Exit run(const Line& line, std::span<const BMessenger> programs, std::string& out,
         std::string& err);

} // namespace hey
