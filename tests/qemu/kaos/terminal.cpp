// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Terminals (LLD-10.4 §8, `pty.int` among it) on the target: this program provides them, with
// system/libs/pty, types on them, and looks at the screen. By its first argument it is also every
// program on them: one that copies, one that sleeps, and a shell with a few words.
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <kaos/pty/master.hpp>
#include <kaos/startup.hpp>
#include <mutex>
#include <poll.h>
#include <spawn.h>
#include <string>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <thread>
#include <time.h>
#include <unistd.h>
#include <vector>

extern "C" int __kaos_terminal_fd(const uint64_t* handles); // NOLINT(bugprone-reserved-identifier)

namespace {

using std::string;
namespace pty = kaos::pty;

int g_bad;
constexpr char kSelf[] = "/system/test/terminal";

void check_at(bool ok, const char* what, int line)
{
	if (!ok) {
		std::printf("terminal: wrong: %s (line %d, %s)\n", what, line, std::strerror(errno));
		std::fflush(stdout);
		g_bad++;
	}
}
#define CHECK(x) check_at((x), #x, __LINE__)
#define FAILS(call, error) check_at((errno = 0, (call) == -1) && errno == (error), #call, __LINE__)

template <class Done> bool soon(Done done, int ms = 10'000)
{
	for (; ms > 0; ms -= 5) {
		if (done()) {
			return true;
		}
		usleep(5'000);
	}
	return false;
}
kaos_handle_t own_domain()
{
	kaos::Startup s;
	return kaos::startup_open(__kaos_startup(), s) == kaos::StartupError::Ok
	           ? s.slot(KAOS_SLOT_DOMAIN)
			   : 0;
}

// The provider: one thread that does nothing else.
class Window
{
  public:
	Window()
	{
		CHECK(master_.open(own_domain()) == KAOS_OK);
		pty::Handles h = master_.take_handles();
		fd = __kaos_terminal_fd(h.slot);
		CHECK(fd >= 0);
		thread_ = std::thread([this] { run(); });
	}
	~Window()
	{
		over_ = true;
		thread_.join();
		close_fd();
	}
	Window(const Window&) = delete;
	Window& operator=(const Window&) = delete;

	void close_fd()
	{
		if (fd >= 0) {
			(void)close(fd);
		}
		fd = -1;
	}
	void type(const string& text)
	{
		const std::lock_guard hold(lock_);
		typed_ += text;
	}
	template <class Do> void with(Do act)
	{
		const std::lock_guard hold(lock_);
		act(master_);
	}
	// Everything that was shown since the last clear.
	string shown()
	{
		const std::lock_guard hold(lock_);
		return shown_;
	}
	void clear()
	{
		const std::lock_guard hold(lock_);
		shown_.clear();
	}
	bool shows(const string& text)
	{
		const bool ok = soon([&] { return shown().find(text) != string::npos; });
		if (!ok) {
			std::printf("terminal: it shows <%s>, not <%s>\n", shown().c_str(), text.c_str());
		}
		return ok;
	}
	bool taken()
	{
		const std::lock_guard hold(lock_);
		return typed_.empty();
	}
	bool gone()
	{
		const std::lock_guard hold(lock_);
		return master_.gone();
	}

	int fd = -1;

  private:
	void run()
	{
		std::vector<std::byte> room(3000);
		while (!over_) {
			bool wait = false;
			{
				const std::lock_guard hold(lock_);
				typed_.erase(0, master_.input(std::as_bytes(std::span(typed_))));
				const size_t n = master_.output(room);
				shown_.append(reinterpret_cast<const char*>(room.data()), n);
				wait = n == 0 && master_.prepare_wait();
			}
			if (wait) { // what is typed next comes without a bell
				timespec t{};
				(void)clock_gettime(CLOCK_MONOTONIC, &t);
				kaos_wait_event e[8];
				(void)kaos::service::kcall(
				    KAOS_SYS_WAITSET_WAIT, master_.wait_source(), reinterpret_cast<uint64_t>(e), 8,
				    uint64_t(t.tv_sec) * 1'000'000'000 + uint64_t(t.tv_nsec) + 10'000'000);
			}
		}
	}

	pty::Master master_;
	std::mutex lock_;
	string typed_, shown_;
	std::atomic<bool> over_ = false;
	std::thread thread_;
};

pid_t start(const char* what, int fd, short flags = 0)
{
	posix_spawn_file_actions_t actions{};
	posix_spawnattr_t attributes{};
	CHECK(posix_spawn_file_actions_init(&actions) == 0 && posix_spawnattr_init(&attributes) == 0);
	for (int to = 0; to < 3 && fd >= 0; to++) {
		CHECK(posix_spawn_file_actions_adddup2(&actions, fd, to) == 0);
	}
	CHECK(posix_spawnattr_setflags(&attributes, flags) == 0);
	char name[] = "terminal";
	char* const argv[] = {name, const_cast<char*>(what), nullptr};
	pid_t pid = -1;
	const int r = posix_spawn(&pid, kSelf, &actions, &attributes, argv, environ);
	check_at(r == 0, std::strerror(r), __LINE__);
	(void)posix_spawnattr_destroy(&attributes);
	(void)posix_spawn_file_actions_destroy(&actions);
	return pid;
}
constexpr short kFirst = POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_CONTROLLER_NP;
int status_of(pid_t pid)
{
	int status = -1;
	pid_t got = 0;
	while ((got = waitpid(pid, &status, 0)) < 0 && errno == EINTR) {
	}
	CHECK(got == pid);
	return status;
}
bool exits(pid_t pid, int code)
{
	const int s = status_of(pid);
	return WIFEXITED(s) && WEXITSTATUS(s) == code;
}
bool killed(pid_t pid, int n)
{
	const int s = status_of(pid);
	return WIFSIGNALED(s) && WTERMSIG(s) == n;
}
string get(int fd, size_t most = 1000)
{
	string text(most, 0);
	const ssize_t n = read(fd, text.data(), most);
	text.resize(n > 0 ? size_t(n) : 0);
	return n >= 0 ? text : string("(") + std::to_string(errno) + ")";
}
bool put(int fd, const string& text)
{
	return write(fd, text.data(), text.size()) == ssize_t(text.size());
}

// ---- The parts ----------------------------------------------------------------------------------

void state()
{
	Window w;
	struct stat st{};
	char name[20];
	CHECK(isatty(w.fd) == 1 && ttyname_r(w.fd, name, sizeof name) == 0 &&
	      string(name) == "/dev/tty" && ttyname_r(w.fd, name, 3) == ERANGE);
	CHECK(fstat(w.fd, &st) == 0 && S_ISCHR(st.st_mode));
	FAILS(lseek(w.fd, 0, SEEK_CUR), ESPIPE);
	int pipes[2]{};
	CHECK(pipe(pipes) == 0);
	termios t{};
	FAILS(tcgetattr(pipes[0], &t), ENOTTY);
	FAILS(tcgetattr(999, &t), EBADF);
	CHECK(isatty(pipes[0]) == 0);
	(void)close(pipes[0]);
	(void)close(pipes[1]);

	CHECK(tcgetattr(w.fd, &t) == 0 &&
	      (t.c_lflag & (ICANON | ECHO | ISIG)) == (ICANON | ECHO | ISIG) && t.c_cc[VINTR] == 3 &&
	      t.c_cc[VEOF] == 4 && cfgetospeed(&t) == B38400);
	t.c_lflag &= ~tcflag_t{ECHO};
	t.c_cc[VKILL] = 'K';
	CHECK(cfsetspeed(&t, B9600) == 0 && tcsetattr(w.fd, TCSANOW, &t) == 0);
	termios now{};
	CHECK(tcgetattr(w.fd, &now) == 0 && std::memcmp(&t, &now, sizeof t) == 0);
	FAILS(tcsetattr(w.fd, 7, &t), EINVAL);

	winsize size{};
	CHECK(ioctl(w.fd, TIOCGWINSZ, &size) == 0 && size.ws_row == 24 && size.ws_col == 80);
	size.ws_col = 132;
	CHECK(ioctl(w.fd, TIOCSWINSZ, &size) == 0);
	w.with([](pty::Master& m) { CHECK(m.state().size.columns == 132); });
	FAILS(ioctl(w.fd, 1234, nullptr), ENOTTY);
	FAILS(tcsetpgrp(w.fd, getpgrp()), ENOTTY); // no controller
	CHECK(tcgetpgrp(w.fd) == 0 && tcsendbreak(w.fd, 0) == 0 && tcflow(w.fd, TCOON) == 0);
}

void lines()
{
	Window w;
	w.type("one\ntwo\nthree");
	CHECK(get(w.fd) == "one\n" && get(w.fd, 2) == "tw" && get(w.fd) == "o\n");
	const int flags = fcntl(w.fd, F_GETFL);
	CHECK(fcntl(w.fd, F_SETFL, flags | O_NONBLOCK) == 0);
	CHECK(w.shows("three"));
	FAILS(read(w.fd, &g_bad, 1), EAGAIN); // it is no line yet
	CHECK(fcntl(w.fd, F_SETFL, flags) == 0);
	w.type("\4\4");
	CHECK(get(w.fd) == "three" && get(w.fd).empty());
	w.type("more\n");
	CHECK(get(w.fd) == "more\n"); // the end was one read's
	CHECK(put(w.fd, "a\nb") && w.shows("a\r\nb") && w.shown().starts_with("one\r\ntwo\r\nthree"));
	// Another program there: its lines, and its end-of-file.
	const pid_t cat = start("cat", w.fd);
	w.clear();
	w.type("hel\177lo\n");
	CHECK(w.shows("lo\r\nhelo\r\n"));
	w.type("\4");
	CHECK(exits(cat, 0));
}

void raw()
{
	Window w;
	termios t{};
	CHECK(tcgetattr(w.fd, &t) == 0);
	cfmakeraw(&t);
	CHECK(tcsetattr(w.fd, TCSANOW, &t) == 0);
	w.type("a\3\4\r");
	CHECK(get(w.fd) == "a\3\4\r");
	t.c_cc[VMIN] = 0;
	CHECK(tcsetattr(w.fd, TCSANOW, &t) == 0);
	CHECK(get(w.fd).empty());
	t.c_cc[VTIME] = 2;
	CHECK(tcsetattr(w.fd, TCSANOW, &t) == 0);
	timespec from{}, to{};
	(void)clock_gettime(CLOCK_MONOTONIC, &from);
	CHECK(get(w.fd).empty());
	(void)clock_gettime(CLOCK_MONOTONIC, &to);
	const int64_t took = (to.tv_sec - from.tv_sec) * 1'000'000'000 + to.tv_nsec - from.tv_nsec;
	CHECK(took >= 200'000'000 && took < 1'500'000'000);
	CHECK(put(w.fd, "x\ny") && w.shows("x\ny"));
	// Far more than the pipe holds, and both ways at once.
	t.c_cc[VMIN] = 1;
	CHECK(tcsetattr(w.fd, TCSANOW, &t) == 0);
	const pid_t cat = start("cat", w.fd);
	string much;
	for (int i = 0; much.size() < 200'000; i++) {
		much += std::to_string(i) + ",";
	}
	w.clear();
	w.type(much);
	CHECK(soon([&] { return w.shown().size() >= much.size(); }, 20'000) && w.shown() == much);
	CHECK(kill(cat, SIGKILL) == 0 && killed(cat, SIGKILL));
}

void flushes()
{
	Window w;
	termios t{};
	CHECK(tcgetattr(w.fd, &t) == 0);
	w.type("old\nhalf");
	CHECK(w.shows("half"));
	CHECK(tcsetattr(w.fd, TCSAFLUSH, &t) == 0);
	w.type("new\n");
	CHECK(get(w.fd) == "new\n");
	w.type("old\nhalf2");
	CHECK(w.shows("half2") && tcflush(w.fd, TCIFLUSH) == 0);
	w.type("new\n");
	CHECK(get(w.fd) == "new\n");
	// ^S holds the output back, and tcdrain waits for it.
	w.clear();
	w.type("\23");
	CHECK(soon([&] { return w.taken(); }) && put(w.fd, "later"));
	std::atomic<bool> drained = false;
	std::thread waits([&] {
		CHECK(tcdrain(w.fd) == 0);
		drained = true;
	});
	usleep(100'000);
	CHECK(!drained && w.shown().empty());
	w.type("\21");
	waits.join();
	CHECK(w.shows("later"));
	w.type("\23");
	CHECK(soon([&] { return w.taken(); }) && put(w.fd, "never") && tcflush(w.fd, TCOFLUSH) == 0);
	w.type("\21");
	CHECK(put(w.fd, "then") && w.shows("laterthen"));
	FAILS(tcflush(w.fd, 9), EINVAL);
}

int look(int fd, short events, int timeout = 0)
{
	pollfd f = {fd, events, 0};
	return poll(&f, 1, timeout) < 0 ? -errno : f.revents;
}
void polls()
{
	Window w;
	CHECK(look(w.fd, POLLIN) == 0 && look(w.fd, POLLIN | POLLOUT) == POLLOUT);
	w.type("half");
	CHECK(w.shows("half") && look(w.fd, POLLIN, 50) == 0);
	std::thread t([&] {
		usleep(50'000);
		w.type("\n");
	});
	CHECK(look(w.fd, POLLIN, 5000) == POLLIN && get(w.fd) == "half\n");
	t.join();
	CHECK(!w.gone());
	t = std::thread([&] {
		usleep(50'000);
		w.with([](pty::Master& m) { m.hang_up(); });
	});
	CHECK((look(w.fd, POLLIN, 5000) & POLLHUP) != 0);
	t.join();
	CHECK(get(w.fd).empty());
	FAILS(write(w.fd, "x", 1), EIO);
	FAILS(ioctl(w.fd, TIOCSWINSZ, &g_bad), EIO);
	Window other;
	other.close_fd();
	CHECK(soon([&] { return other.gone(); }));
}

// ^C and its like end the group in the foreground, and leave the shell.
void job()
{
	Window w;
	const pid_t shell = start("shell", w.fd, kFirst);
	CHECK(w.shows("$ "));
	w.with([&](pty::Master& m) { CHECK(m.state().foreground == shell); });
	for (const auto& [key, n] : {std::pair("\3", SIGINT), std::pair("\34", SIGQUIT)}) {
		w.clear();
		w.type("run\n");
		CHECK(w.shows("asleep"));
		w.with([&](pty::Master& m) { CHECK(m.state().foreground != shell); });
		w.type(key);
		const bool lives = w.shows("ended by " + std::to_string(n) + "\r\n$ ");
		CHECK(lives);
		if (!lives) { // the shell went with it, and the rest needs one
			(void)kill(shell, SIGKILL);
			(void)status_of(shell);
			return;
		}
		w.with([&](pty::Master& m) { CHECK(m.state().foreground == shell); });
	}
	// The shell itself, which catches it; and its read ends.
	w.clear();
	w.type("trap\n");
	CHECK(w.shows("ready"));
	w.type("abc\3");
	CHECK(w.shows("got 2, EINTR\r\n$ "));
	w.clear();
	w.type("size\n");
	CHECK(w.shows("ready"));
	w.with([](pty::Master& m) { m.resize({.rows = 50, .columns = 100}); });
	CHECK(w.shows("got 28, 50x100\r\n$ "));
	// A second one that would be the controller is not.
	w.clear();
	const pid_t second = start("shell", w.fd, kFirst);
	CHECK(w.shows("no controller"));
	CHECK(exits(second, 3));
	w.type("exit\n");
	CHECK(exits(shell, 7));
	// But when the first has ended there may be another, and the end of the window ends it.
	CHECK(soon([&] {
		bool none = false;
		w.with([&](pty::Master& m) { none = m.state().foreground == 0; });
		return none;
	}));
	w.clear();
	const pid_t next = start("shell", w.fd, kFirst);
	CHECK(w.shows("$ "));
	w.type("run\n");
	CHECK(w.shows("asleep"));
	w.with([](pty::Master& m) { m.hang_up(); });
	CHECK(killed(next, SIGHUP));
}

// ---- On the terminal ----------------------------------------------------------------------------

volatile sig_atomic_t g_got;
void note(int n)
{
	g_got = n;
}
void say(const string& text)
{
	(void)put(1, text);
}
int shell()
{
	if (tcsetpgrp(0, getpgrp()) != 0) {
		say(errno == ENOTTY ? "no controller\n" : "?\n");
		return 3;
	}
	struct sigaction act{};
	act.sa_handler = note;
	for (;;) {
		say("$ ");
		const string line = get(0);
		if (line == "run\n") {
			const pid_t pid = start("sleep", -1, POSIX_SPAWN_SETPGROUP);
			CHECK(tcsetpgrp(0, pid) == 0);
			say("asleep\n");
			const int s = status_of(pid);
			CHECK(tcsetpgrp(0, getpgrp()) == 0);
			say("ended by " + std::to_string(WIFSIGNALED(s) ? WTERMSIG(s) : 0) + "\n");
		} else if (line == "trap\n") {
			(void)sigaction(SIGINT, &act, nullptr);
			say("ready");
			g_got = 0;
			const ssize_t n = read(0, &act, 1);
			say("got " + std::to_string(g_got) +
			    (n == -1 && errno == EINTR ? ", EINTR\n" : ", nothing\n"));
		} else if (line == "size\n") {
			g_got = 0;
			(void)sigaction(SIGWINCH, &act, nullptr);
			say("ready");
			(void)soon([] { return g_got != 0; });
			winsize size{};
			(void)ioctl(0, TIOCGWINSZ, &size);
			say("got " + std::to_string(g_got) + ", " + std::to_string(size.ws_row) + "x" +
			    std::to_string(size.ws_col) + "\n");
		} else {
			return line == "exit\n" ? 7 : 8;
		}
	}
}

int as_child(const string& what)
{
	if (what == "cat") {
		char room[5000];
		for (ssize_t n = 0; (n = read(0, room, sizeof room)) != 0;) {
			if (n < 0 || write(1, room, size_t(n)) != n) {
				return 1;
			}
		}
		return 0;
	}
	if (what == "sleep") {
		sleep(60);
		return 1;
	}
	return what == "shell" ? shell() : 98;
}

} // namespace

int main(int argc, char** argv)
{
	if (argc > 1) {
		return as_child(argv[1]);
	}
	string wrong; // the control asks for all of it
	struct Part {
		const char* name;
		void (*run)();
	};
	for (const Part& part : {Part{"state", state},
	                         {"lines", lines},
	                         {"raw", raw},
	                         {"flushes", flushes},
	                         {"polls", polls},
	                         {"job", job}}) {
		const int before = g_bad;
		part.run();
		std::printf("terminal: %s=%s\n", part.name, g_bad == before ? "ok" : "wrong");
		wrong += g_bad == before ? "" : string(" ") + part.name;
		std::fflush(stdout);
	}
	if (!wrong.empty()) {
		std::printf("terminal: parts that went wrong:%s\n", wrong.c_str());
	}
	std::printf("terminal: selftest=%s\n", g_bad == 0 ? "ok" : "FAIL");
	return g_bad == 0 ? 0 : 1;
}
