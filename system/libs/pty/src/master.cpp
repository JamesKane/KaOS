// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "kaos/pty/master.hpp"

#include <cstring>
#include <errno.h>
#include <kaos/abi/kinds.h>
#include <kaos/service/ask.hpp>
#include <kaos/tcb.h>

namespace kaos::pty {

using service::kcall;

namespace {

constexpr std::uint64_t kAnybody = 1; // the badge that goes with the descriptor
constexpr std::uint64_t kRefused = std::uint64_t(std::int64_t{EINVAL});
constexpr int kHangup = 1, kWindowSize = 28; // <signal.h>'s

std::uint64_t errno_word(int e)
{
	return std::uint64_t(std::int64_t{e});
}

} // namespace

// ---- Making and ending --------------------------------------------------------------------------

bool Master::map(const PipeHandles& end, std::byte*& at,
                 std::optional<pipe::UserQueue>& queue) const
{
	at = map_pipe(domain_, end.at[kMemory]);
	if (at != nullptr) {
		queue = pipe::UserQueue::attach({at, kPipeBytes});
	}
	return queue.has_value();
}

std::uint64_t Master::open(kaos_handle_t domain, const Size& size, const Attributes& a)
{
	domain_ = domain;
	PipeHandles reader, writer;
	std::uint64_t status = make_pipe(domain, reader, input_);
	if (status == KAOS_OK) {
		status = make_pipe(domain, output_, writer);
	}
	std::memcpy(&theirs_.slot[kInputAt], reader.at, sizeof reader.at);
	std::memcpy(&theirs_.slot[kOutputAt], writer.at, sizeof writer.at);
	const auto made = [&](const kaos_sysret& r) {
		status = status == KAOS_OK ? r.status : status;
		return status == KAOS_OK ? r.r1 : 0;
	};
	if (status != KAOS_OK) {
		return status;
	}
	const kaos_handle_t page = made(kcall(KAOS_SYS_MEM_CREATE, 1));
	page_ = reinterpret_cast<Page*>(made(kcall(KAOS_SYS_VM_MAP, domain, page, 0, 1, 0,
	                                           std::uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE)));
	(void)made(
	    kcall(KAOS_SYS_CAP_ATTENUATE, page, std::uint32_t{KAOS_RIGHT_MAP_READ} | KAOS_RIGHT_GRANT));
	theirs_.slot[kPageAt] = page;
	endpoint_ = made(kcall(KAOS_SYS_ENDPOINT_CREATE));
	theirs_.slot[kControlAt] = made(kcall(KAOS_SYS_BADGE_MINT, endpoint_, kAnybody));
	set_ = made(kcall(KAOS_SYS_WAITSET_CREATE));
	// All of them for good. A signal's old bits end one sleep at most.
	const auto watch = [&](kaos_handle_t source, std::uint64_t bits) {
		(void)made(kcall(KAOS_SYS_WAITSET_WATCH, set_, source, bits, 1));
	};
	watch(endpoint_, KAOS_WS_READABLE);
	watch(output_.at[kSignal], kPipeBit);
	watch(output_.at[kManager], KAOS_WS_PEER_GONE);
	watch(input_.at[kSignal], kPipeBit);
	if (status != KAOS_OK) {
		return status;
	}
	if (!map(input_, input_at_, to_program_) || !map(output_, output_at_, from_program_)) {
		return KAOS_NO_MEMORY;
	}
	state_.size = size;
	state_.attributes = a;
	line_.set(a);
	show_state();
	return KAOS_OK;
}

Handles Master::take_handles()
{
	const Handles h = theirs_;
	theirs_ = {};
	return h;
}

void Master::hang_up()
{
	signal(kHangup);
	input_.close(); // end-of-file there, and errors for what it writes
	output_.close();
	service::close(endpoint_);
}

Master::~Master()
{
	theirs_.close();
	input_.close();
	output_.close();
	for (std::byte* const at : {input_at_, output_at_}) {
		if (at != nullptr) {
			unmap_pipe(domain_, at);
		}
	}
	if (page_ != nullptr) {
		(void)kcall(KAOS_SYS_VM_UNMAP, domain_, reinterpret_cast<std::uint64_t>(page_), 1);
	}
	for (kaos_handle_t* const h : {&endpoint_, &set_, &controller_}) {
		service::close(*h);
	}
}

void Master::show_state()
{
	write_page(*page_, state_);
}

// ---- The line discipline's ----------------------------------------------------------------------

void Master::entry(std::span<const std::byte> bytes)
{
	if (bytes.empty()) {
		(void)to_program().write_mark();
	} else {
		(void)to_program().write(bytes, true); // input() has looked for room
	}
	if (to_program().must_ring(pipe::Side::Readers)) {
		ring(input_, true, pipe::Side::Readers);
	}
}

void Master::echo(std::string_view text)
{
	for (const char c : text) {
		if (echo_size_ == sizeof echo_) {
			return; // nobody shows it
		}
		echo_[(echo_from_ + echo_size_++) % sizeof echo_] = c;
	}
}

void Master::signal(int n)
{
	if (controller_ != 0) {
		(void)kcall(KAOS_SYS_SIGNAL_RAISE, controller_, std::uint64_t{1} << unsigned(n));
	}
}

void Master::throw_away(pipe::UserQueue& queue)
{
	std::byte some[512];
	for (int i = 0; i < 10'000; i++) { // a program may be writing
		const pipe::Moved m = queue.read(some, false);
		if (m.outcome != pipe::Outcome::Done && m.outcome != pipe::Outcome::Mark) {
			break;
		}
	}
}

void Master::flush(bool output_too)
{
	throw_away(to_program());
	if (output_too) {
		throw_away(from_program());
		if (from_program().must_ring(pipe::Side::Writers)) {
			ring(output_, false, pipe::Side::Writers);
		}
	}
}

// ---- Bytes --------------------------------------------------------------------------------------

std::size_t Master::input(std::span<const std::byte> bytes)
{
	const Attributes& a = state_.attributes;
	const auto is_signal = [&](std::byte b) {
		const auto c = std::to_integer<std::uint8_t>(b);
		return (a.lflag & kIsig) != 0 && c != kNoChar &&
		       (c == a.chars[kIntr] || c == a.chars[kQuit] || c == a.chars[kSusp]);
	};
	waits_for_room_ = false;
	std::size_t at = 0;
	while (at < bytes.size()) {
		// A line's end makes an entry, so one byte at a time; in raw mode a piece is one entry.
		std::size_t n = (a.lflag & kIcanon) != 0 ? 1 : bytes.size() - at;
		n = n < kLineMax / 2 ? n : kLineMax / 2;
		if (!to_program().writable()) {
			if (!is_signal(bytes[at])) {
				waits_for_room_ = true;
				return at;
			}
			n = 1;
		}
		line_.input(bytes.subspan(at, n));
		at += n;
	}
	return at;
}

std::size_t Master::take_echo(std::span<std::byte> room)
{
	std::size_t n = 0;
	for (; n < room.size() && echo_size_ != 0; echo_size_--) {
		room[n++] = std::byte(echo_[echo_from_]);
		echo_from_ = (echo_from_ + 1) % sizeof echo_;
	}
	return n;
}

std::size_t Master::output(std::span<std::byte> room)
{
	(void)serve();
	if (const std::size_t n = take_echo(room); n != 0) {
		return n;
	}
	if (line_.stopped() || room.size() < 2) {
		return 0;
	}
	// Each byte may become two. The text is read into the end of the room, and grows towards it.
	const std::span<std::byte> raw = room.subspan(room.size() - room.size() / 2);
	const pipe::Moved m = from_program().read(raw, false);
	if (m.outcome != pipe::Outcome::Done) {
		return 0;
	}
	if (from_program().must_ring(pipe::Side::Writers)) {
		ring(output_, false, pipe::Side::Writers);
	}
	std::size_t n = 0;
	for (std::size_t i = 0; i < m.bytes; i++) {
		const std::byte b = raw[i];
		const std::string_view other = line_.output(char(b));
		if (other.empty()) {
			room[n++] = b;
		}
		for (const char c : other) {
			room[n++] = std::byte(c);
		}
	}
	return n;
}

bool Master::prepare_wait()
{
	if (serve() || echo_size_ != 0) {
		return false;
	}
	// While ^S holds it back, only what is typed or asked for matters.
	const bool output = !line_.stopped() && !from_program().prepare_wait(pipe::Side::Readers);
	const bool room = waits_for_room_ && !to_program().prepare_wait(pipe::Side::Writers);
	return !output && !room;
}

// ---- Requests -----------------------------------------------------------------------------------

void Master::resize(const Size& size)
{
	if (size == state_.size) {
		return;
	}
	state_.size = size;
	show_state();
	signal(kWindowSize);
}

// `cap` is what came along, which is closed if it is not taken; `back` goes with the answer.
std::uint64_t Master::answer(std::uint64_t tag, std::uint64_t badge, const std::uint64_t* words,
                             std::uint32_t count, kaos_handle_t& cap, kaos_handle_t& back)
{
	switch (tag) {
	case kSetAttributes: {
		if (count != sizeof(Attributes) / 8 + 1) {
			return kRefused;
		}
		if (words[sizeof(Attributes) / 8] == kFlushInput) {
			line_.drop_line();
		}
		std::memcpy(&state_.attributes, words, sizeof(Attributes));
		line_.set(state_.attributes);
		show_state();
		return 0;
	}
	case kSetSize: {
		if (count != 1) {
			return kRefused;
		}
		Size size;
		std::memcpy(&size, words, sizeof size);
		resize(size);
		return 0;
	}
	case kSetController: {
		if (controller_ != 0) {
			return errno_word(EPERM);
		}
		kaos_cap_info i{};
		if (cap == 0 ||
		    kcall(KAOS_SYS_CAP_INFO, cap, reinterpret_cast<std::uint64_t>(&i)).status != KAOS_OK ||
		    i.kind != KAOS_KIND_SIGNAL) {
			return kRefused;
		}
		const kaos_sysret r = kcall(KAOS_SYS_BADGE_MINT, endpoint_, controller_badge_ + 1);
		if (r.status != KAOS_OK) {
			return errno_word(ENOMEM);
		}
		controller_badge_++;
		back = r.r1;
		controller_ = cap;
		cap = 0;
		return 0;
	}
	case kSetForeground:
		if (count != 1 || badge != controller_badge_ || controller_ == 0) {
			return count != 1 ? kRefused : errno_word(EPERM);
		}
		state_.foreground = std::int64_t(words[0]);
		show_state();
		return 0;
	default:
		return kRefused;
	}
}

// Everything that waits. True: there was something.
bool Master::serve()
{
	auto* const words = static_cast<std::uint64_t*>(kaos_this_tcb()->msg_page);
	bool some = false;
	for (int i = 0; i < 64 && endpoint_ != 0; i++) {
		const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_RECV, endpoint_, 1, 0, 0, 0);
		if (r.status != KAOS_OK) {
			break;
		}
		some = true;
		service::Ask ask(words, r, kRefused);
		if (ask.kernel) {
			(void)ask.take_token();
			if (ask.tag == KAOS_KMSG_BADGE_GONE && ask.badge == controller_badge_ &&
			    controller_ != 0) { // it has ended: there may be another
				service::close(controller_);
				state_.foreground = 0;
				show_state();
			}
			continue;
		}
		kaos_handle_t none = 0, back = 0;
		const std::uint64_t e = answer(ask.tag, ask.badge, words, ask.count - ask.caps,
		                               ask.caps != 0 ? ask.got[0] : none, back);
		if (back != 0) {
			ask.give(e, back, 0);
		} else {
			ask.answer(e);
		}
	}
	return some;
}

} // namespace kaos::pty
