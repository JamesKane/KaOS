// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "kaos/pty/line.hpp"

namespace kaos::pty {

namespace {

constexpr int kSigInt = 2, kSigQuit = 3, kSigTstp = 18; // <signal.h>'s

bool continues(std::uint8_t c) // a character of UTF-8
{
	return (c & 0xC0) == 0x80;
}
bool is_control(std::uint8_t c)
{
	return (c < 0x20 && c != '\t' && c != '\n') || c == 0x7F;
}
bool is_blank(std::uint8_t c)
{
	return c == ' ' || c == '\t';
}

} // namespace

// ---- Output -------------------------------------------------------------------------------------

std::string_view LineDiscipline::output(char c)
{
	const auto b = static_cast<std::uint8_t>(c);
	if (b == '\n') {
		if ((a_.oflag & kOpost) != 0 && (a_.oflag & kOnlcr) != 0) {
			column_ = 0;
			return "\r\n";
		}
	} else if (b == '\r') {
		column_ = 0;
	} else if (b == '\b') {
		column_ -= column_ != 0;
	} else if (b == '\t') {
		column_ = (column_ / kColumnsOfTab + 1) * kColumnsOfTab;
	} else if (b >= 0x20 && b != 0x7F && ((a_.iflag & kIutf8) == 0 || !continues(b))) {
		column_++;
	}
	return {};
}

void LineDiscipline::show(std::string_view text)
{
	std::size_t from = 0;
	for (std::size_t i = 0; i < text.size(); i++) {
		if (const std::string_view other = output(text[i]); !other.empty()) {
			sink_.echo(text.substr(from, i - from));
			sink_.echo(other);
			from = i + 1;
		}
	}
	if (from < text.size()) {
		sink_.echo(text.substr(from));
	}
}

void LineDiscipline::echo(std::uint8_t c)
{
	if (!local(kEcho) && !(c == '\n' && local(kEchonl) && local(kIcanon))) {
		return;
	}
	const char as_it_is = static_cast<char>(c);
	const char caret[] = {'^', static_cast<char>(c ^ 0x40)};
	if (local(kEchoctl) && is_control(c)) {
		show({caret, 2});
	} else {
		show({&as_it_is, 1});
	}
}

// How many columns a part of the line has on the screen, if it begins at `column`.
std::uint32_t LineDiscipline::width(std::size_t from, std::size_t to, std::uint32_t column) const
{
	const std::uint32_t begin = column;
	for (std::size_t i = from; i < to; i++) {
		const std::uint8_t c = line_[i];
		if (c == '\t') {
			column = (column / kColumnsOfTab + 1) * kColumnsOfTab;
		} else if (is_control(c)) {
			column += local(kEchoctl) ? 2 : 0;
		} else if ((a_.iflag & kIutf8) == 0 || !continues(c)) {
			column++;
		}
	}
	return column - begin;
}

// ---- The line -----------------------------------------------------------------------------------

void LineDiscipline::set(const Attributes& a)
{
	const bool was_lines = local(kIcanon);
	a_ = a;
	if ((a_.iflag & kIxon) == 0) {
		stopped_ = false;
	}
	if (was_lines && !local(kIcanon)) { // what is typed already can be read now
		literal_ = false;
		if (size_ != 0) {
			enter();
		}
	}
}

void LineDiscipline::drop_line()
{
	size_ = 0;
	literal_ = false;
}

void LineDiscipline::enter()
{
	sink_.entry(std::as_bytes(std::span(line_, size_)));
	size_ = 0;
}

void LineDiscipline::put(std::uint8_t c)
{
	const bool ends =
	    local(kIcanon) && (c == '\n' || is(c, kEol) || (local(kIexten) && is(c, kEol2)));
	// The last place is for the line's end.
	if (size_ == kLineMax || (size_ == kLineMax - 1 && !ends)) {
		show("\a");
		return;
	}
	if (size_ == 0) {
		line_column_ = column_;
	}
	line_[size_++] = c;
	echo(c);
	if (ends && !literal_) {
		enter();
	}
}

void LineDiscipline::erase_one()
{
	std::size_t from = size_ - 1;
	while ((a_.iflag & kIutf8) != 0 && from != 0 && continues(line_[from])) {
		from--;
	}
	const std::uint32_t before = width(0, from, line_column_);
	std::uint32_t columns = width(from, size_, line_column_ + before);
	size_ = from;
	if (local(kEcho) && local(kEchoe)) {
		for (; columns != 0; columns--) {
			show("\b \b");
		}
	}
}

void LineDiscipline::erase_word()
{
	while (size_ != 0 && is_blank(line_[size_ - 1])) {
		erase_one();
	}
	while (size_ != 0 && !is_blank(line_[size_ - 1])) {
		erase_one();
	}
}

void LineDiscipline::erase_all()
{
	if (local(kEchoe) && local(kEchoke)) {
		while (size_ != 0) {
			erase_one();
		}
		return;
	}
	size_ = 0;
	echo(a_.chars[kKill]);
	if (local(kEcho) && local(kEchok)) {
		show("\n");
	}
}

// ---- Input --------------------------------------------------------------------------------------

bool LineDiscipline::take_signal(std::uint8_t c)
{
	const int n = is(c, kIntr) ? kSigInt : is(c, kQuit) ? kSigQuit : is(c, kSusp) ? kSigTstp : 0;
	if (!local(kIsig) || n == 0) {
		return false;
	}
	if (!local(kNoflsh)) {
		drop_line();
		sink_.flush(n != kSigTstp);
	}
	echo(c);
	stopped_ = false;
	sink_.signal(n);
	return true;
}

// Those that are special in canonical mode only.
bool LineDiscipline::take_edit(std::uint8_t c)
{
	if (is(c, kErase)) {
		if (size_ != 0) {
			erase_one();
		}
	} else if (is(c, kKill)) {
		erase_all();
	} else if (is(c, kEof)) {
#ifdef KAOS_PTY_FLAW_EOF_ALWAYS
		size_ = 0;
#endif
		enter(); // with nothing typed it is end-of-file, and else the line without an end
	} else if (local(kIexten) && is(c, kWerase)) {
		erase_word();
	} else if (local(kIexten) && is(c, kReprint)) {
		echo(c);
		if (local(kEcho)) {
			show("\n");
			line_column_ = column_;
			for (std::size_t i = 0; i < size_; i++) {
				echo(line_[i]);
			}
		}
	} else {
		return false;
	}
	return true;
}

void LineDiscipline::take(std::uint8_t c)
{
	const bool lines = local(kIcanon);
	if (literal_) {
		put(c);
		literal_ = false;
		return;
	}
	if (c == '\r') {
		if ((a_.iflag & kIgncr) != 0) {
			return;
		}
		c = (a_.iflag & kIcrnl) != 0 ? '\n' : c;
	} else if (c == '\n' && (a_.iflag & kInlcr) != 0) {
		c = '\r';
	}
	if (take_signal(c)) {
		return;
	}
	if ((a_.iflag & kIxon) != 0) {
		if (is(c, kStop)) {
			stopped_ = true;
			return;
		}
		if (is(c, kStart)) {
			stopped_ = false;
			return;
		}
	}
	if (lines && local(kIexten) && is(c, kLnext)) {
		literal_ = true;
		return;
	}
	if (!lines || !take_edit(c)) {
		put(c);
	}
}

void LineDiscipline::input(std::span<const std::byte> bytes)
{
	for (const std::byte b : bytes) {
		take(std::to_integer<std::uint8_t>(b));
		if (!local(kIcanon) && size_ == kLineMax - 1) {
			enter();
		}
	}
	if (!local(kIcanon) && size_ != 0) {
		enter();
	}
}

} // namespace kaos::pty
