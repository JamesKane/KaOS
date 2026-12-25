// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "terminal.hpp"

#include "../signal/signal.hpp"
#include "../spawn/children.hpp"
#include "../thread/thread.hpp"

#include <new>
#include <signal.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

namespace kaos::root {

static_assert(sizeof(struct termios) == sizeof(pty::Attributes) - 4 &&
              offsetof(struct termios, c_cc) == offsetof(pty::Attributes, chars) &&
              NCCS == pty::kChars);
static_assert(sizeof(struct winsize) == sizeof(pty::Size));
static_assert(ICRNL == pty::kIcrnl && INLCR == pty::kInlcr && IGNCR == pty::kIgncr &&
              IXON == pty::kIxon && IUTF8 == pty::kIutf8 && OPOST == pty::kOpost &&
              ONLCR == pty::kOnlcr && ECHOKE == pty::kEchoke && ECHOE == pty::kEchoe &&
              ECHOK == pty::kEchok && ECHO == pty::kEcho && ECHONL == pty::kEchonl &&
              ECHOCTL == pty::kEchoctl && ISIG == pty::kIsig && ICANON == pty::kIcanon &&
              IEXTEN == pty::kIexten && TOSTOP == pty::kTostop && NOFLSH == pty::kNoflsh);
static_assert(VEOF == pty::kEof && VEOL == pty::kEol && VEOL2 == pty::kEol2 &&
              VERASE == pty::kErase && VWERASE == pty::kWerase && VKILL == pty::kKill &&
              VREPRINT == pty::kReprint && VINTR == pty::kIntr && VQUIT == pty::kQuit &&
              VSUSP == pty::kSusp && VSTART == pty::kStart && VSTOP == pty::kStop &&
              VLNEXT == pty::kLnext && VMIN == pty::kMin && VTIME == pty::kTime &&
              _POSIX_VDISABLE == pty::kNoChar);

namespace {

constexpr uint64_t kFromKeyboard =
    bit_of(SIGHUP) | bit_of(SIGINT) | bit_of(SIGQUIT) | bit_of(SIGTSTP) | bit_of(SIGWINCH);

// The controller's.
constinit OpenFile* g_terminal = nullptr;
constinit kaos_handle_t g_keyboard = 0, g_foreground = 0;

} // namespace

// ---- A terminal ---------------------------------------------------------------------------------

uint32_t terminal_rights(uint32_t which)
{
	return which < pty::kOutputAt  ? pty::pipe_rights(false, which - pty::kInputAt)
	       : which < pty::kPageAt  ? pty::pipe_rights(true, which - pty::kOutputAt)
	       : which == pty::kPageAt ? uint32_t{KAOS_RIGHT_MAP_READ} | KAOS_RIGHT_GRANT
	                               : uint32_t{KAOS_RIGHT_CALL} | KAOS_RIGHT_GRANT;
}

Terminal* Terminal::open(const kaos_handle_t (&handles)[pty::kHandles])
{
	PipeHandles in, out;
	memcpy(in.at, &handles[pty::kInputAt], sizeof in.at);
	memcpy(out.at, &handles[pty::kOutputAt], sizeof out.at);
	void* const room = malloc(sizeof(Terminal));
	auto* const t = room != nullptr ? new (room) Terminal : nullptr;
	if (t != nullptr) {
		t->input_ = PipeEnd::open(in, false);
		t->output_ = PipeEnd::open(out, true);
		t->page_ = reinterpret_cast<const pty::Page*>(
		    call(KAOS_SYS_VM_MAP, g_team.domain, handles[pty::kPageAt], 0, 1, 0, KAOS_PROT_READ)
		        .r1);
		t->page_handle_ = handles[pty::kPageAt];
		t->badge_ = handles[pty::kControlAt];
		if (t->input_ != nullptr && t->output_ != nullptr && t->page_ != nullptr) {
			return t;
		}
	}
	if (t == nullptr || t->input_ == nullptr) {
		in.close();
	}
	if (t == nullptr || t->output_ == nullptr) {
		out.close();
	}
	if (t != nullptr) {
		close(t);
	} else {
		(void)call(KAOS_SYS_CAP_CLOSE, handles[pty::kPageAt]);
		(void)call(KAOS_SYS_CAP_CLOSE, handles[pty::kControlAt]);
	}
	return nullptr;
}

void Terminal::close(Terminal* t)
{
	for (PipeEnd* const end : {t->input_, t->output_}) {
		if (end != nullptr) {
			PipeEnd::close(end);
		}
	}
	if (t->page_ != nullptr) {
		(void)call(KAOS_SYS_VM_UNMAP, g_team.domain, to_word(t->page_), 1);
	}
	(void)call(KAOS_SYS_CAP_CLOSE, t->page_handle_);
	(void)call(KAOS_SYS_CAP_CLOSE, t->badge_);
	free(t);
}

uint64_t Terminal::copy_handles(kaos_handle_t (&out)[pty::kHandles]) const
{
	PipeHandles in, to;
	uint64_t status = input_->copy_handles(in);
	status = status == KAOS_OK ? output_->copy_handles(to) : status;
	memcpy(&out[pty::kInputAt], in.at, sizeof in.at);
	memcpy(&out[pty::kOutputAt], to.at, sizeof to.at);
	out[pty::kPageAt] = out[pty::kControlAt] = 0;
	for (const uint32_t which : {pty::kPageAt, pty::kControlAt}) {
		if (status == KAOS_OK) {
			const kaos_sysret r =
			    call(KAOS_SYS_CAP_COPY, which == pty::kPageAt ? page_handle_ : badge_,
				     terminal_rights(which));
			status = r.status;
			out[which] = status == KAOS_OK ? r.r1 : 0;
		}
	}
	return status;
}

pty::State Terminal::state() const
{
	pty::State s;
	(void)pty::read_page(*page_, s);
	return s;
}

namespace {

int answer_of(const kaos_sysret& r)
{
	const auto answer = static_cast<int64_t>(r.r1);
	return r.status != KAOS_OK                  ? EIO
	       : answer <= 0 && answer >= INT32_MIN ? static_cast<int>(answer)
	                                            : EIO;
}

} // namespace

int Terminal::ask(uint64_t tag, const void* data, uint32_t words)
{
	const Critical whole;
	const kaos::Caller c = me();
	memcpy(c.words, data, words * sizeof(uint64_t));
	return answer_of(kaos_syscall_short(KAOS_SYS_IPC_CALL, badge_, tag, kaos_meta(words, 0), 0, 0));
}

int Terminal::set(const pty::Attributes& a, uint64_t flush)
{
	uint64_t words[sizeof a / 8 + 1];
	memcpy(words, &a, sizeof a);
	words[sizeof a / 8] = flush;
	return ask(pty::kSetAttributes, words, sizeof words / 8);
}
int Terminal::set(const pty::Size& size)
{
	return ask(pty::kSetSize, &size, 1);
}

int Terminal::control(kaos_handle_t signal, kaos_handle_t& badge)
{
	const Critical whole;
	const kaos_sysret copy = call(KAOS_SYS_CAP_COPY, signal, KAOS_RIGHT_RAISE | KAOS_RIGHT_GRANT);
	if (copy.status != KAOS_OK) {
		return ENOMEM;
	}
	const kaos::Caller c = me();
	c.words[0] = copy.r1;
	const kaos_sysret r =
	    kaos_syscall_short(KAOS_SYS_IPC_CALL, badge_, pty::kSetController, kaos_meta(1, 1), 0, 0);
	(void)call(KAOS_SYS_CAP_CLOSE, copy.r1); // the sent one may have moved
	const int e = answer_of(r);
	if (e == 0 && kaos_meta_recv_caps(r.r2) == 1) {
		badge = c.words[kaos_meta_words(r.r2) - 1];
	}
	return e == 0 && badge == 0 ? EIO : e;
}

// ---- Reading and writing ------------------------------------------------------------------------

int64_t read_terminal(OpenFile& file, void* data, size_t size)
{
	Terminal& t = *file.terminal;
	const pty::Attributes a = t.state().attributes;
	ReadPipe how{.no_wait = file.no_wait(),
	             .one_entry = true,
	             .by = Interrupt::By::FirmHandler,
	             .deadline = kNoDeadline};
	const bool may_be_none = (a.lflag & pty::kIcanon) == 0 && a.chars[pty::kMin] == 0;
	if (may_be_none && !how.no_wait) {
		how.no_wait = a.chars[pty::kTime] == 0;
		how.deadline = monotonic_ns() + uint64_t{a.chars[pty::kTime]} * 100'000'000;
	}
	const int64_t n = read_pipe(file, t.input(), data, size, how);
	return n == EAGAIN && !file.no_wait() ? 0 : n;
}

int64_t write_terminal(OpenFile& file, const void* data, size_t size)
{
	const int64_t n = write_pipe(file, file.terminal->output(), data, size, file.no_wait());
	return n == EPIPE ? EIO : n;
}

// ---- The controller (LLD-10.4 §4.8) -------------------------------------------------------------

void terminal_start()
{
	if (g_team.startup.find(pty::kControllerSlot) == nullptr) {
		return;
	}
	Ref file;
	uint32_t flags = 0;
	int fd = next_fd(0, file, flags);
	while (fd >= 0 && file->terminal == nullptr) {
		fd = next_fd(fd + 1, file, flags);
	}
	if (fd < 0 || !signal_thread_ensure()) {
		return;
	}
	const kaos_handle_t signal = call(KAOS_SYS_SIGNAL_CREATE).r1;
	kaos_handle_t badge = 0;
	if (signal == 0 || file->terminal->control(signal, badge) != 0) {
		(void)call(KAOS_SYS_CAP_CLOSE, signal);
		return;
	}
	g_terminal = file.take(); // for as long as the team lives
	__atomic_store_n(&g_foreground, badge, __ATOMIC_RELEASE);
	(void)tcsetpgrp(fd, static_cast<pid_t>(my_group()));
	__atomic_store_n(&g_keyboard, signal, __ATOMIC_RELEASE);
	(void)call(KAOS_SYS_WAITSET_WATCH, signal_set(), signal, kFromKeyboard, kKeyboardCookie);
}

void keyboard_signals()
{
	const kaos_handle_t keyboard = __atomic_load_n(&g_keyboard, __ATOMIC_ACQUIRE);
	const kaos_sysret r = call(KAOS_SYS_SIGNAL_WAIT, keyboard, ~uint64_t{0}, 1 /* no wait */);
	if (keyboard == 0 || r.status != KAOS_OK) {
		return;
	}
	const int64_t group = g_terminal->terminal->state().foreground;
	for (uint64_t b = r.r1 & kFromKeyboard; b != 0; b &= b - 1) {
		const int n = __builtin_ctzll(b);
		if (group > 0) {
			(void)signal_group(group, n);
		}
#ifdef KAOS_ROOT_FLAW_SHELL_TOO
		const bool mine = true;
#else
		const bool mine = group == my_group() || n == SIGHUP; // the window has closed
#endif
		if (mine) {
			(void)::kill(getpid(), n);
		}
	}
}

} // namespace kaos::root

// ---- <termios.h> --------------------------------------------------------------------------------

using namespace kaos::root;
namespace pty = kaos::pty;

namespace {

// The file, if it is a terminal; if not, errno says so.
Ref terminal_of(int fd)
{
	Ref file = fd_get(fd);
	if (!file || file->terminal == nullptr) {
		errno = file ? ENOTTY : EBADF;
		return Ref();
	}
	return file;
}
int answer(int r)
{
	return r < 0 ? fail(r) : 0;
}

// What was typed and not read, or written and not shown, is thrown away.
void throw_away(PipeEnd& end, PipeSide who_waits)
{
	const Critical whole;
	std::byte some[512];
	for (int i = 0; i < 10'000; i++) { // the other side may be writing
		const auto m = end.queue().read(some, false);
		if (m.outcome != kaos::pipe::Outcome::Done && m.outcome != kaos::pipe::Outcome::Mark) {
			break;
		}
	}
	if (end.queue().must_ring(who_waits)) {
		end.ring(who_waits);
	}
}

// Until the provider has taken all of it.
int drain(PipeEnd& output)
{
	const Seen before = event_now();
	while (output.queue().readable()) {
		if (output.peer_gone_now()) {
			return EIO;
		}
		if (handler_ran(before)) {
			return EINTR;
		}
		sleep_until(monotonic_ns() + 5'000'000);
	}
	return 0;
}

int set_attributes(int fd, int when, const struct termios* t)
{
	const Ref file = terminal_of(fd);
	if (!file) {
		return -1;
	}
	if (t == nullptr || (when != TCSANOW && when != TCSADRAIN && when != TCSAFLUSH)) {
		return fail(t == nullptr ? EFAULT : EINVAL);
	}
	if (when != TCSANOW) {
		if (const int r = drain(file->terminal->output()); r != 0) {
			return fail(r);
		}
	}
	pty::Attributes a;
	memcpy(&a, t, offsetof(struct termios, c_ispeed));
	a.input_speed = t->c_ispeed;
	a.output_speed = t->c_ospeed;
	const int r = file->terminal->set(a, when == TCSAFLUSH ? pty::kFlushInput : 0);
	if (r == 0 && when == TCSAFLUSH) {
		throw_away(file->terminal->input(), PipeSide::Writers);
	}
	return answer(r);
}

} // namespace

extern "C" {

// For whoever provides a terminal: a descriptor of its handles, which are taken. Not in a header of
// the SDK (LLD-10.4 §5).
int __kaos_terminal_fd(const uint64_t* handles)
{
	kaos_handle_t all[pty::kHandles];
	memcpy(all, handles, sizeof all);
	Terminal* const t = Terminal::open(all);
	if (t == nullptr) {
		return fail(ENOMEM);
	}
	Ref file(new_file(Kind::Terminal));
	if (!file) {
		Terminal::close(t);
		return fail(ENOMEM);
	}
	file->terminal = t;
	file->readable = file->writable = true;
	const int fd = fd_install(file, FD_CLOEXEC, 0);
	return fd < 0 ? fail(fd) : fd;
}

int isatty(int fd) noexcept
{
	return terminal_of(fd) ? 1 : 0;
}

int ttyname_r(int fd, char* name, size_t size) noexcept
{
	constexpr char kName[] = "/dev/tty";
	const int before = errno;
	const bool is = static_cast<bool>(terminal_of(fd));
	const int e = errno;
	errno = before;
	if (!is || size < sizeof kName) {
		return is ? ERANGE : e;
	}
	memcpy(name, kName, sizeof kName);
	return 0;
}
char* ttyname(int fd) noexcept
{
	static char name[16];
	const int r = ttyname_r(fd, name, sizeof name);
	if (r != 0) {
		errno = r;
		return nullptr;
	}
	return name;
}

int tcgetattr(int fd, struct termios* t) noexcept
{
	const Ref file = terminal_of(fd);
	if (!file || t == nullptr) {
		return file ? fail(EFAULT) : -1;
	}
	const pty::Attributes a = file->terminal->state().attributes;
	memcpy(t, &a, offsetof(struct termios, c_ispeed));
	t->c_ispeed = a.input_speed;
	t->c_ospeed = a.output_speed;
	return 0;
}
int tcsetattr(int fd, int when, const struct termios* t) noexcept
{
	return set_attributes(fd, when, t);
}
int tcdrain(int fd) noexcept
{
	const Ref file = terminal_of(fd);
	return file ? answer(drain(file->terminal->output())) : -1;
}
int tcflush(int fd, int which) noexcept
{
	const Ref file = terminal_of(fd);
	if (!file) {
		return -1;
	}
	if (which != TCIFLUSH && which != TCOFLUSH && which != TCIOFLUSH) {
		return fail(EINVAL);
	}
	Terminal& t = *file->terminal;
	int r = 0;
	if (which != TCOFLUSH) {
		r = t.set(t.state().attributes, pty::kFlushInput); // the provider has a line, too
		throw_away(t.input(), PipeSide::Writers);
	}
	if (which != TCIFLUSH) {
		throw_away(t.output(), PipeSide::Writers);
	}
	return answer(r);
}
int tcflow(int fd, int action) noexcept
{
	return !terminal_of(fd) ? -1 : action < TCOOFF || action > TCION ? fail(EINVAL) : 0;
}
int tcsendbreak(int fd, int) noexcept
{
	return terminal_of(fd) ? 0 : -1;
}

pid_t tcgetpgrp(int fd) noexcept
{
	const Ref file = terminal_of(fd);
	return file ? static_cast<pid_t>(file->terminal->state().foreground) : -1;
}
pid_t tcgetsid(int fd) noexcept
{
	return terminal_of(fd) ? getsid(0) : -1;
}
int tcsetpgrp(int fd, pid_t group) noexcept
{
	const Ref file = terminal_of(fd);
	if (!file) {
		return -1;
	}
	if (group <= 0) {
		return fail(EINVAL);
	}
	if (!group_exists(group)) {
		return fail(EPERM);
	}
	const kaos_handle_t badge = __atomic_load_n(&g_foreground, __ATOMIC_ACQUIRE);
	if (badge == 0) {
		return fail(ENOTTY); // it is no controller's
	}
	const Critical whole;
	const kaos::Caller c = me();
	c.words[0] = static_cast<uint64_t>(group);
	return answer(answer_of(
	    kaos_syscall_short(KAOS_SYS_IPC_CALL, badge, pty::kSetForeground, kaos_meta(1, 0), 0, 0)));
}

int ioctl(int fd, unsigned long request, ...) noexcept
{
	va_list list;
	va_start(list, request);
	void* const argument = va_arg(list, void*);
	va_end(list);
	if (request == FIONBIO) {
		const int flags = kaos_root_get_flags(fd);
		if (flags < 0 || argument == nullptr) {
			return fail(flags < 0 ? flags : EFAULT);
		}
		return answer(kaos_root_set_flags(fd, *static_cast<const int*>(argument) != 0
		                                          ? flags | O_NONBLOCK
												  : flags & ~O_NONBLOCK));
	}
	const Ref file = terminal_of(fd);
	if (!file) {
		return -1;
	}
	if (request != TIOCGWINSZ && request != TIOCSWINSZ) {
		return fail(ENOTTY);
	}
	if (argument == nullptr) {
		return fail(EFAULT);
	}
	pty::Size size = file->terminal->state().size;
	if (request == TIOCGWINSZ) {
		memcpy(argument, &size, sizeof size);
		return 0;
	}
	memcpy(&size, argument, sizeof size);
	return answer(file->terminal->set(size));
}

speed_t cfgetispeed(const struct termios* t) noexcept
{
	return t->c_ispeed;
}
speed_t cfgetospeed(const struct termios* t) noexcept
{
	return t->c_ospeed;
}
int cfsetispeed(struct termios* t, speed_t speed) noexcept
{
	t->c_ispeed = speed;
	return 0;
}
int cfsetospeed(struct termios* t, speed_t speed) noexcept
{
	t->c_ospeed = speed;
	return 0;
}
int cfsetspeed(struct termios* t, speed_t speed) noexcept
{
	t->c_ispeed = t->c_ospeed = speed;
	return 0;
}
void cfmakeraw(struct termios* t) noexcept
{
	t->c_iflag &= ~tcflag_t{IGNBRK | BRKINT | PARMRK | ISTRIP | INLCR | IGNCR | ICRNL | IXON};
	t->c_oflag &= ~tcflag_t{OPOST};
	t->c_lflag &= ~tcflag_t{ECHO | ECHONL | ICANON | ISIG | IEXTEN};
	t->c_cflag = (t->c_cflag & ~tcflag_t{CSIZE | PARENB}) | CS8;
	t->c_cc[VMIN] = 1;
	t->c_cc[VTIME] = 0;
}

} // extern "C"
