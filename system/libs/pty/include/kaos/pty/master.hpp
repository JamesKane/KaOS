// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A terminal, for the program that provides it (LLD-10.4 §4.8): the Terminal, or whoever puts a
// shell on a serial line.
//
//   typed bytes      → input()  → a program's read
//   a program's write → output() → bytes for the screen, the echo among them
//
// It has no thread. One thread of the provider calls it: whenever something was typed, and when
// wait_source() has something. Nothing here waits.
#pragma once

#include "kaos/pty/line.hpp"
#include "kaos/pty/pipe_objects.hpp"

#include <expected>
#include <optional>

namespace kaos::pty {

struct Handles { // of a program's descriptor
	kaos_handle_t slot[kHandles]{};
	void close()
	{
		for (kaos_handle_t& h : slot) {
			service::close(h);
		}
	}
};

class Master final : LineSink
{
  public:
	Master() = default;
	~Master();
	Master(const Master&) = delete;
	Master& operator=(const Master&) = delete;

	// 0, or the kernel's status. `domain`: this team's.
	std::uint64_t open(kaos_handle_t domain, const Size& size = {}, const Attributes& a = {});
	// For the first program, once. When the last copy of them is closed, gone() is true.
	Handles take_handles();

	// How much was taken. The rest is to come again when wait_source() says that there is room: a
	// program does not read. What the keyboard's signals are is always taken.
	std::size_t input(std::span<const std::byte> bytes);
	// How many bytes there are for the screen, 0: none now. `room` has 2 at least.
	std::size_t output(std::span<std::byte> room);
	void resize(const Size& size);
	void hang_up();
	bool gone() const { return peer_gone(output_); }

	const State& state() const { return state_; }

	// A Wait_Set, to be watched or waited for, if prepare_wait() says that there is nothing now.
	kaos_handle_t wait_source() const { return set_; }
	bool prepare_wait();

  private:
	void entry(std::span<const std::byte> bytes) override;
	void echo(std::string_view text) override;
	void signal(int n) override;
	void flush(bool output_too) override;

	bool serve();
	std::uint64_t answer(std::uint64_t tag, std::uint64_t badge, const std::uint64_t* words,
	                     std::uint32_t count, kaos_handle_t& cap, kaos_handle_t& back);
	void show_state();
	std::size_t take_echo(std::span<std::byte> room);
	void throw_away(pipe::UserQueue& queue);
	bool map(const PipeHandles& end, std::byte*& at, std::optional<pipe::UserQueue>& queue) const;

	kaos_handle_t domain_ = 0, endpoint_ = 0, set_ = 0, controller_ = 0;
	std::uint64_t controller_badge_ = 1; // the value of the controller's own; new for each
	PipeHandles input_, output_;         // this side's: writer, reader
	Handles theirs_;
	std::byte *input_at_ = nullptr, *output_at_ = nullptr;
	std::optional<pipe::UserQueue> to_program_, from_program_;
	// There from open()'s success on, and nothing else is called without it.
	// NOLINTBEGIN(bugprone-unchecked-optional-access)
	pipe::UserQueue& to_program() { return *to_program_; }
	pipe::UserQueue& from_program() { return *from_program_; }
	// NOLINTEND(bugprone-unchecked-optional-access)
	Page* page_ = nullptr;
	State state_;
	LineDiscipline line_{*this};
	bool waits_for_room_ = false;

	char echo_[4096] = {}; // a ring
	std::uint32_t echo_from_ = 0, echo_size_ = 0;
};

} // namespace kaos::pty
