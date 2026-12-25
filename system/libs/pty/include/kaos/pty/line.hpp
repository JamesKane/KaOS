// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The line discipline (LLD-10.4 §4.7, §4.8; POSIX.1-2024 chapter 11): what is typed becomes what a
// read gets, an echo, or a signal; and what a program writes becomes what a screen wants. It knows
// nothing of the kernel, so the host tests it.
#pragma once

#include "kaos/pty/protocol.hpp"

#include <span>
#include <string_view>

namespace kaos::pty {

inline constexpr std::size_t kLineMax = 1024; // MAX_CANON, its end included
inline constexpr std::uint32_t kColumnsOfTab = 8;

// Where it all goes.
class LineSink
{
  public:
	// One read's bytes: a line, or in raw mode what came together. None at all: end-of-file.
	virtual void entry(std::span<const std::byte> bytes) = 0;
	virtual void echo(std::string_view text) = 0; // output processing is done
	virtual void signal(int n) = 0;
	virtual void flush(bool output_too) = 0; // what has not been read, or shown

  protected:
	~LineSink() = default;
};

class LineDiscipline
{
  public:
	explicit LineDiscipline(LineSink& sink, const Attributes& a = {}) : sink_(sink), a_(a) {}

	const Attributes& attributes() const { return a_; }
	void set(const Attributes& a);
	void drop_line(); // tcflush: what is typed and not entered yet

	void input(std::span<const std::byte> bytes);
	// ^S: nothing more is to be shown.
	bool stopped() const { return stopped_; }
	// How `c` is to be shown: "" for as it is. The column goes on.
	std::string_view output(char c);

  private:
	bool is(std::uint8_t c, Char which) const { return c != kNoChar && c == a_.chars[which]; }
	bool local(std::uint32_t flag) const { return (a_.lflag & flag) != 0; }
	void take(std::uint8_t c);
	bool take_signal(std::uint8_t c);
	bool take_edit(std::uint8_t c);
	void put(std::uint8_t c);
	void enter();
	void erase_word();
	void erase_all();
	void erase_one();
	void echo(std::uint8_t c);
	void show(std::string_view text);
	std::uint32_t width(std::size_t from, std::size_t to, std::uint32_t column) const;

	LineSink& sink_;
	Attributes a_;
	std::uint8_t line_[kLineMax] = {};
	std::size_t size_ = 0;
	std::uint32_t column_ = 0, line_column_ = 0; // now, and where the line that is typed began
	bool literal_ = false;                       // after ^V
	bool stopped_ = false;
};

} // namespace kaos::pty
