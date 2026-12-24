// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// hey <target> [let <specifiers> do] <verb> …
#include "hey.hpp"

#include <cstdio>

namespace {

constexpr const char* kUsage =
    "usage: hey [-s | -o] <program> [let <specifiers> do] <verb> [<specifiers>] [to <value>]\n"
    "           [with [<field>=]<value> {and [<field>=]<value>}]\n"
    "  program     its signature, its name or its team\n"
    "  verb        do get set create delete count quit save load getsuites, or a command\n"
    "  specifiers  Property [<index> | -<index> | [<from> to <to>] | <name> | #<id>] {of ...}\n"
    "  value       12  1.5  true  \"text\"  BRect(0,0,9,9)  file(path)  int8 ... uint64(1)\n"
    "  -o prints the result alone, -s nothing\n";

// The registrar knows who runs, and which files a name means the storage kit. Until they are there
// (P2.registrar, P2.storage) nobody is found.
std::vector<BMessenger> programs_of(const hey::Line&)
{
	return {};
}
status_t open_ref(const std::string&, entry_ref&)
{
	return B_UNSUPPORTED;
}

} // namespace

int main(int argc, char** argv)
{
	try {
		const std::vector<std::string> words(argv + (argc > 0 ? 1 : 0), argv + argc);
		if (words.empty()) {
			(void)std::fputs(kUsage, stderr);
			return int(hey::Exit::mistake);
		}
		const hey::Line line = hey::parse(words, open_ref);
		std::string out;
		std::string err;
		const hey::Exit exit = hey::run(line, programs_of(line), out, err);
		(void)std::fputs(out.c_str(), stdout);
		if (!err.empty()) {
			(void)std::fprintf(stderr, "hey: %s: %s\n", line.target.c_str(), err.c_str());
		}
		return int(exit);
	} catch (const hey::Mistake& mistake) {
		(void)std::fprintf(stderr, "hey: %s\n", mistake.what());
		return int(hey::Exit::mistake);
	} catch (const std::exception& e) {
		(void)std::fprintf(stderr, "hey: %s\n", e.what());
		return int(hey::Exit::error);
	}
}
