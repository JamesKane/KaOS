// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A terminal, as a program on it has it (LLD-10.4 §3.5, §4.7): the read end of one pipe, the write
// end of another, the page that says how it is, and the badge that asks its provider for changes.
#pragma once

#include "pipe.hpp"

#include <kaos/pty/protocol.hpp>

namespace kaos::root {

class Terminal
{
  public:
	// Takes the handles, also if it fails: null.
	static Terminal* open(const kaos_handle_t (&handles)[pty::kHandles]);
	static void close(Terminal* t);
	uint64_t copy_handles(kaos_handle_t (&out)[pty::kHandles]) const;

	PipeEnd& input() { return *input_; }
	PipeEnd& output() { return *output_; }
	pty::State state() const;
	// 0, or an errno value.
	int set(const pty::Attributes& a, uint64_t flush);
	int set(const pty::Size& size);
	// Its keyboard's signals are to come to this team, which gets `badge` to say for what group.
	int control(kaos_handle_t signal, kaos_handle_t& badge);

  private:
	Terminal() = default;
	~Terminal() = default;
	int ask(uint64_t tag, const void* data, uint32_t words);

	PipeEnd* input_ = nullptr;
	PipeEnd* output_ = nullptr;
	const pty::Page* page_ = nullptr;
	kaos_handle_t page_handle_ = 0, badge_ = 0;
};

uint32_t terminal_rights(uint32_t which);

int64_t read_terminal(OpenFile& file, void* data, size_t size);
int64_t write_terminal(OpenFile& file, const void* data, size_t size);

} // namespace kaos::root
