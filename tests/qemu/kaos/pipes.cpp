// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Pipes, poll and popen (LLD-10.4 §8) on the target: among threads and among teams, some of which
// are killed. The program is also every child, by its first argument, and as /system/bin/sh a
// shell that knows what popen's part needs.
#include <OS.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <poll.h>
#include <spawn.h>
#include <string>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <time.h>
#include <unistd.h>
#include <vector>

namespace {

using std::string;
using Words = std::vector<string>;

int g_bad;
constexpr char kSelf[] = "/system/test/pipes";
constexpr size_t kRoom = 65536;

void check_at(bool ok, const char* what, int line)
{
	if (!ok) {
		std::printf("pipes: wrong: %s (line %d, %s)\n", what, line, std::strerror(errno));
		std::fflush(stdout);
		g_bad++;
	}
}
#define CHECK(x) check_at((x), #x, __LINE__)
#define FAILS(call, error) check_at((errno = 0, (call) == -1) && errno == (error), #call, __LINE__)

uint64_t now_ns()
{
	timespec t{};
	(void)clock_gettime(CLOCK_MONOTONIC, &t);
	return uint64_t(t.tv_sec) * 1'000'000'000 + uint64_t(t.tv_nsec);
}
struct Pipe {
	int in = -1, out = -1; // to read from, to write to
	explicit Pipe(int flags = 0)
	{
		int fds[2]{};
		CHECK(pipe2(fds, flags) == 0);
		in = fds[0];
		out = fds[1];
	}
	~Pipe()
	{
		no_reader();
		no_writer();
	}
	Pipe(const Pipe&) = delete;
	Pipe& operator=(const Pipe&) = delete;
	void no_reader() { stop(in); }
	void no_writer() { stop(out); }

  private:
	static void stop(int& fd)
	{
		if (fd >= 0) {
			(void)close(fd);
		}
		fd = -1;
	}
};
bool put(int fd, const string& text)
{
	return write(fd, text.data(), text.size()) == ssize_t(text.size());
}
string get(int fd, size_t most = 4096)
{
	string text(most, 0);
	const ssize_t n = read(fd, text.data(), most);
	text.resize(n > 0 ? size_t(n) : 0);
	return n >= 0 ? text : string("(") + std::strerror(errno) + ")";
}
string rest(int fd)
{
	string all;
	for (string piece; !(piece = get(fd)).empty();) {
		all += piece;
	}
	return all;
}
void fill(int fd) // which does not wait
{
	const string piece(4096, 'f');
	while (write(fd, piece.data(), piece.size()) > 0) {
	}
	CHECK(errno == EAGAIN);
}
void no_wait(int fd, bool on)
{
	CHECK(fcntl(fd, F_SETFL, on ? O_NONBLOCK : 0) == 0);
}

// `in` and `out` are the child's 0 and 1; -1: ours. It gets no other of our descriptors.
pid_t child(Words words, int in, int out)
{
	words.insert(words.begin(), "pipes");
	std::vector<char*> argv;
	for (const string& w : words) {
		argv.push_back(const_cast<char*>(w.c_str()));
	}
	argv.push_back(nullptr);
	posix_spawn_file_actions_t actions{};
	CHECK(posix_spawn_file_actions_init(&actions) == 0);
	for (const auto& [from, to] : {std::pair(in, 0), std::pair(out, 1)}) {
		if (from >= 0) {
			CHECK(posix_spawn_file_actions_adddup2(&actions, from, to) == 0);
		}
	}
	pid_t pid = -1;
	const int r = posix_spawn(&pid, kSelf, &actions, nullptr, argv.data(), environ);
	check_at(r == 0, std::strerror(r), __LINE__);
	(void)posix_spawn_file_actions_destroy(&actions);
	return pid;
}
int status_of(pid_t pid)
{
	int status = -1;
	pid_t got = 0;
	while ((got = waitpid(pid, &status, 0)) < 0 && errno == EINTR) {
	}
	CHECK(got == pid);
	return status;
}

// Of a given length, with a sum at the end: a torn one shows.
constexpr size_t kLines[] = {8, 100, 600, 4096};
string line(uint32_t writer, uint32_t number, size_t size)
{
	string s(size, 0);
	const uint16_t head[] = {uint16_t(size), uint16_t(writer), uint16_t(number)};
	std::memcpy(s.data(), head, 6);
	for (size_t i = 6; i < size; i++) {
		s[i] = char(writer * 7 + number + i);
	}
	return s;
}
struct Checker { // of a stream of lines, by one reader
	string kept;
	uint32_t lines = 0;
	bool torn = false;
	std::array<int, 70> last{};
	Checker() { last.fill(-1); }
	void add(const string& piece)
	{
		kept += piece;
		size_t at = 0;
		while (kept.size() - at >= 6 && !torn) {
			uint16_t head[3];
			std::memcpy(head, kept.data() + at, 6);
			if (head[0] < 8 || head[0] > 4096 || head[1] >= last.size()) {
				torn = true;
				break;
			}
			if (kept.size() - at < head[0]) {
				break;
			}
			torn = kept.compare(at, head[0], line(head[1], head[2], head[0])) != 0 ||
			       head[2] <= last[head[1]];
			last[head[1]] = head[2];
			lines++;
			at += head[0];
		}
		kept.erase(0, at);
	}
};

// ---- Among threads ------------------------------------------------------------------------------

void basics()
{
	int fds[2]{};
	FAILS(pipe2(fds, O_APPEND), EINVAL);
	FAILS(pipe2(nullptr, 0), EFAULT);
	CHECK(pipe(fds) == 0 && fcntl(fds[0], F_GETFD) == 0 && fcntl(fds[1], F_GETFL) == O_WRONLY);
	CHECK(close(fds[0]) == 0 && close(fds[1]) == 0);
	Pipe p(O_CLOEXEC);
	CHECK(fcntl(p.in, F_GETFD) == FD_CLOEXEC && fcntl(p.in, F_GETFL) == O_RDONLY);
	struct stat st{};
	CHECK(fstat(p.in, &st) == 0 && S_ISFIFO(st.st_mode) && isatty(p.in) == 0);
	FAILS(lseek(p.in, 0, SEEK_SET), ESPIPE);
	char c = 0;
	FAILS(pread(p.in, &c, 1, 0), ESPIPE);
	FAILS(read(p.out, &c, 1), EBADF);
	FAILS(write(p.in, &c, 1), EBADF);

	CHECK(put(p.out, "abc") && put(p.out, "") && put(p.out, "defgh"));
	CHECK(get(p.in, 2) == "ab" && get(p.in) == "cdefgh");
	no_wait(p.in, true);
	no_wait(p.out, true);
	FAILS(read(p.in, &c, 1), EAGAIN);
	// Whole or not at all up to 4096, and above that what goes in.
	const string big(kRoom + 5000, 'b');
	CHECK(write(p.out, big.data(), big.size()) == ssize_t(kRoom));
	FAILS(write(p.out, big.data(), 4096), EAGAIN);
	CHECK(put(p.out, "x")); // that fits: it needs no chunk
	CHECK(get(p.in, 4096) == big.substr(0, 4096));
	CHECK(write(p.out, big.data(), 4096) == 4096);
	const int again = dup(p.out);
	p.no_writer();
	CHECK(put(again, "end"));
	size_t left = 0;
	string room(5000, 0);
	for (ssize_t n = 0; (n = read(p.in, room.data(), room.size())) > 0;) {
		left += size_t(n);
	}
	CHECK(errno == EAGAIN && left == kRoom + 1 + 3);
	no_wait(p.in, false);
	CHECK(close(again) == 0);
	CHECK(rest(p.in).size() == 0 && get(p.in).empty()); // end-of-file, each time
}

void broken()
{
	struct sigaction ignore{}, was{};
	ignore.sa_handler = SIG_IGN;
	Pipe p;
	p.no_reader();
	CHECK(sigaction(SIGPIPE, &ignore, &was) == 0);
	FAILS(write(p.out, "x", 1), EPIPE);
	CHECK(sigaction(SIGPIPE, &was, nullptr) == 0);
	const int s = status_of(child({"write", "1"}, -1, p.out));
	CHECK(WIFSIGNALED(s) && WTERMSIG(s) == SIGPIPE);
	// A writer that sleeps hears it.
	Pipe full(O_CLOEXEC);
	const pid_t pid = child({"write", "100000"}, -1, full.out);
	usleep(100'000);
	full.no_writer();
	full.no_reader();
	const uint64_t from = now_ns();
	const int f = status_of(pid);
	CHECK(WIFSIGNALED(f) && WTERMSIG(f) == SIGPIPE && now_ns() - from < 900'000'000);
}

void crowd()
{
	Pipe p;
	std::vector<std::thread> threads;
	constexpr int kWriters = 5, kEach = 300;
	size_t sent = 0;
	for (int i = 0; i < kEach; i++) {
		sent += kLines[i % 4];
	}
	std::atomic<size_t> got = 0;
	for (int w = 0; w < kWriters; w++) {
		threads.emplace_back([&, w] {
			for (int i = 0; i < kEach; i++) {
				CHECK(put(p.out, line(uint32_t(w), uint32_t(i), kLines[i % 4])));
			}
		});
	}
	Checker c;
	std::thread reader([&] {
		for (string piece; !(piece = get(p.in, 3000)).empty();) {
			c.add(piece);
			got += piece.size();
		}
	});
	for (std::thread& t : threads) {
		t.join();
	}
	p.no_writer();
	reader.join();
	CHECK(got == sent * kWriters && c.lines == kWriters * kEach && !c.torn && c.kept.empty());
}

volatile sig_atomic_t g_got;
void note(int)
{
	g_got = g_got + 1;
}
void catch_it(int n, int flags = 0)
{
	struct sigaction act{};
	act.sa_handler = note;
	act.sa_flags = flags;
	CHECK(sigaction(n, &act, nullptr) == 0);
}
template <class Do> std::thread later(int ms, Do act)
{
	return std::thread([=] {
		usleep(useconds_t(ms) * 1000);
		act();
	});
}

void signals()
{
	catch_it(SIGUSR1);
	Pipe p;
	g_got = 0;
	std::thread t = later(100, [&p] {
		CHECK(kill(getpid(), SIGUSR1) == 0);
		usleep(100'000);
		CHECK(put(p.out, "after"));
	});
	CHECK(get(p.in) == "after" && g_got == 1); // no EINTR for a pipe
	t.join();
}

int32 reads_for_ever(void* fd)
{
	char c = 0;
	(void)read(*static_cast<int*>(fd), &c, 1);
	return 0;
}
int32 polls_for_ever(void* fd)
{
	pollfd f = {*static_cast<int*>(fd), POLLIN, 0};
	(void)poll(&f, 1, -1);
	return 0;
}
// A thread that is killed in its sleep gives its pipe back, and its place among the watchers.
void killed_thread()
{
	for (const auto function : {reads_for_ever, polls_for_ever}) {
		Pipe p(O_CLOEXEC);
		for (int i = 0; i < 12; i++) {
			const thread_id t = spawn_thread(function, "reader", B_NORMAL_PRIORITY, &p.in);
			CHECK(t > 0 && resume_thread(t) == B_OK);
			usleep(20'000);
			CHECK(kill_thread(t) == B_OK);
			status_t s = 0;
			(void)wait_for_thread(t, &s);
		}
		p.no_reader();
		pollfd f = {p.out, 0, 0};
		CHECK(poll(&f, 1, 100) == 1 && f.revents == POLLERR); // nobody has the other end
	}
}

// ---- poll ---------------------------------------------------------------------------------------

int look(int fd, short events, int timeout = 0)
{
	pollfd f = {fd, events, 0x7000};
	const int n = poll(&f, 1, timeout);
	return n < 0 ? -errno : n == (f.revents != 0) ? f.revents : -9999;
}

void kinds()
{
	constexpr short kBoth = POLLIN | POLLOUT;
	const int null = open("/dev/null", O_RDWR), file = open(kSelf, O_RDONLY);
	CHECK(null >= 0 && file >= 0);
	CHECK(look(null, kBoth) == kBoth && look(file, POLLIN) == POLLIN &&
	      look(999, kBoth) == POLLNVAL);
	CHECK(look(-1, kBoth) == 0);
	(void)close(null);
	(void)close(file);
	Pipe p(O_NONBLOCK);
	CHECK(look(p.in, kBoth) == 0 && look(p.out, kBoth) == POLLOUT);
	CHECK(put(p.out, "a") && look(p.in, kBoth) == POLLIN && look(p.in, POLLRDNORM) == POLLRDNORM &&
	      look(p.in, 0) == 0);
	CHECK(get(p.in) == "a");
	fill(p.out);
	CHECK(look(p.out, kBoth) == 0);
	CHECK(get(p.in, 4000).size() == 4000 && look(p.out, kBoth) == 0); // no entry's chunks yet
	CHECK(get(p.in, 96).size() == 96 && look(p.out, kBoth) == POLLOUT);
	p.no_writer();
	CHECK((look(p.in, POLLIN) & POLLIN) != 0);
	(void)rest(p.in);
	CHECK(look(p.in, POLLIN) == POLLHUP && look(p.in, 0) == POLLHUP);
	Pipe q;
	q.no_reader();
	CHECK((look(q.out, POLLOUT) & POLLERR) != 0 && look(q.out, 0) == POLLERR);
	FAILS(poll(nullptr, 1, 0), EFAULT);
	FAILS(poll(nullptr, 100'000, 0), EINVAL);
}

void waits()
{
	Pipe p;
	uint64_t from = now_ns();
	CHECK(look(p.in, POLLIN, 150) == 0 && now_ns() - from >= 150'000'000);
	from = now_ns();
	CHECK(poll(nullptr, 0, 50) == 0 && now_ns() - from >= 50'000'000);
	std::thread t = later(100, [&p] { CHECK(put(p.out, "x")); });
	from = now_ns();
	CHECK(look(p.in, POLLIN, -1) == POLLIN && now_ns() - from < 900'000'000);
	t.join();
	(void)get(p.in);
	t = later(100, [&p] { p.no_writer(); });
	from = now_ns();
	CHECK(look(p.in, POLLIN, 5000) == POLLHUP && now_ns() - from < 900'000'000);
	t.join();

	// More pipes than a Wait_Set has room for; the last one speaks.
	std::vector<std::unique_ptr<Pipe>> pipes;
	std::vector<pollfd> fds;
	for (int i = 0; i < 40; i++) {
		pipes.push_back(std::make_unique<Pipe>());
		fds.push_back({pipes.back()->in, POLLIN, 0});
	}
	for (const size_t which : {size_t{3}, size_t{39}}) {
		t = later(100, [&] { CHECK(put(pipes[which]->out, "x")); });
		from = now_ns();
		CHECK(poll(fds.data(), nfds_t(fds.size()), 5000) == 1 && fds[which].revents == POLLIN &&
		      now_ns() - from < 900'000'000);
		t.join();
		(void)get(pipes[which]->in);
	}

	// A handler ends it; a mask holds the signal back until the wait.
	catch_it(SIGUSR1, SA_RESTART);
	g_got = 0;
	Pipe q;
	t = later(100, [] { CHECK(kill(getpid(), SIGUSR1) == 0); });
	from = now_ns();
	CHECK(look(q.in, POLLIN, 3000) == -EINTR && g_got == 1 && now_ns() - from < 1'000'000'000);
	t.join();
	sigset_t block{}, none{}, was{};
	(void)sigemptyset(&none);
	(void)sigemptyset(&block);
	(void)sigaddset(&block, SIGUSR1);
	CHECK(pthread_sigmask(SIG_BLOCK, &block, &was) == 0 && kill(getpid(), SIGUSR1) == 0);
	pollfd f = {q.in, POLLIN, 0};
	timespec limit = {.tv_sec = 0, .tv_nsec = 50'000'000};
	CHECK(ppoll(&f, 1, &limit, nullptr) == 0 && g_got == 1);
	limit = {.tv_sec = 3, .tv_nsec = 0};
	FAILS(ppoll(&f, 1, &limit, &none), EINTR);
	CHECK(g_got == 2 && pthread_sigmask(SIG_SETMASK, &was, &block) == 0 &&
	      sigismember(&block, SIGUSR1) == 1);
	limit.tv_nsec = -1;
	FAILS(ppoll(&f, 1, &limit, nullptr), EINVAL);
}

void selects()
{
	Pipe p, q;
	const int most = std::max({p.in, p.out, q.in, q.out}) + 1;
	fd_set in{}, out{}, except{};
	const auto ask = [&](int ms) {
		FD_ZERO(&in);
		FD_ZERO(&out);
		FD_ZERO(&except);
		FD_SET(p.in, &in);
		FD_SET(q.in, &in);
		FD_SET(p.out, &out);
		FD_SET(p.in, &except);
		timeval limit = {.tv_sec = 0, .tv_usec = suseconds_t{ms} * 1000};
		return select(most, &in, &out, &except, &limit);
	};
	CHECK(ask(10) == 1 && FD_ISSET(p.out, &out) && !FD_ISSET(p.in, &in) &&
	      !FD_ISSET(p.in, &except));
	CHECK(put(q.out, "x") && ask(10) == 2 && FD_ISSET(q.in, &in) && !FD_ISSET(p.in, &in));
	(void)get(q.in);
	q.no_writer();
	CHECK(ask(10) == 2 && FD_ISSET(q.in, &in)); // it reads the end
	FD_ZERO(&in);
	FD_SET(p.in, &in);
	const timespec limit = {.tv_sec = 0, .tv_nsec = 20'000'000};
	CHECK(pselect(most, &in, nullptr, nullptr, &limit, nullptr) == 0 && !FD_ISSET(p.in, &in));
	FD_SET(200, &in);
	FAILS(select(201, &in, nullptr, nullptr, nullptr), EBADF);
	FAILS(select(-1, nullptr, nullptr, nullptr, nullptr), EINVAL);
}

// ---- Among teams --------------------------------------------------------------------------------

void teams()
{
	Pipe there(O_CLOEXEC), back(O_CLOEXEC);
	const pid_t pid = child({"cat"}, there.in, back.out);
	there.no_reader();
	back.no_writer();
	string all;
	for (int i = 0; i < 400; i++) {
		all += line(1, uint32_t(i), kLines[i % 4]);
	}
	std::thread writer([&] {
		CHECK(put(there.out, all));
		there.no_writer();
	});
	CHECK(rest(back.in) == all);
	writer.join();
	CHECK(status_of(pid) == 0);
	// A writer that is killed is an end-of-file, and what it wrote is there.
	Pipe p(O_CLOEXEC);
	const pid_t sleeper = child({"write", "5", "stay"}, -1, p.out);
	p.no_writer();
	CHECK(get(p.in) == "wwwww");
	std::thread t = later(100, [&] { CHECK(kill(sleeper, SIGKILL) == 0); });
	const uint64_t from = now_ns();
	CHECK(get(p.in).empty() && now_ns() - from < 900'000'000);
	t.join();
	const int s = status_of(sleeper);
	CHECK(WIFSIGNALED(s) && WTERMSIG(s) == SIGKILL);
}

// More sleepers on one end than a signal has watchers, in many teams.
void many()
{
	Pipe p(O_CLOEXEC);
	no_wait(p.out, true);
	fill(p.out);
	no_wait(p.out, false);
	std::vector<pid_t> children;
	for (int i = 0; i < 4; i++) {
		children.push_back(child({"lines", std::to_string(i * 16), "16", "6"}, -1, p.out));
	}
	usleep(1'000'000);
	for (size_t left = kRoom; left != 0;) {
		left -= get(p.in, std::min(left, size_t{4096})).size();
	}
	p.no_writer();
	Checker c;
	for (string piece; !(piece = get(p.in)).empty();) {
		c.add(piece);
	}
	CHECK(!c.torn && c.lines == 64 * 6 && c.kept.empty());
	for (const pid_t pid : children) {
		CHECK(status_of(pid) == 0);
	}
}

// Teams that are killed while they write, at any moment.
void killed()
{
	Pipe p(O_CLOEXEC);
	std::atomic<bool> stop = false;
	Checker c;
	std::thread reader([&] {
		for (string piece; !(piece = get(p.in)).empty();) {
			c.add(piece);
		}
		stop = true;
	});
	std::srand(7); // NOLINT(bugprone-random-generator-seed): the same kills each time
	constexpr int kTimes = 100;
	for (int i = 0; i < kTimes; i++) {
		// Two at once; each has its own numbers, for the order that is checked.
		const pid_t a =
		    child({"lines", std::to_string(i % 32 * 2), "1", "0", std::to_string(i)}, -1, p.out);
		const pid_t b = child(
		    {"lines", std::to_string(i % 32 * 2 + 1), "1", "0", std::to_string(i)}, -1, p.out);
		usleep(useconds_t(std::rand() % 40000));
		CHECK(kill(a, SIGKILL) == 0 && kill(b, SIGKILL) == 0);
		(void)status_of(a);
		(void)status_of(b);
	}
	// Whoever comes after them can write.
	CHECK(put(p.out, line(69, 1, 4096)));
	p.no_writer();
	reader.join();
	CHECK(!c.torn && c.kept.empty() && c.last[69] == 1 && stop);
	std::printf("pipes: %d writers were killed, after %u lines\n", kTimes * 2, c.lines);
}

void shells()
{
	FILE* f = popen("say hello", "r");
	char text[100] = "";
	CHECK(f != nullptr && std::fgets(text, sizeof text, f) != nullptr &&
	      string(text) == "hello\n" && std::fgets(text, sizeof text, f) == nullptr);
	CHECK((fcntl(fileno(f), F_GETFD) & FD_CLOEXEC) == 0);
	const int s = pclose(f);
	CHECK(WIFEXITED(s) && WEXITSTATUS(s) == 0);
	f = popen("count", "we");
	CHECK(f != nullptr && (fcntl(fileno(f), F_GETFD) & FD_CLOEXEC) != 0 &&
	      std::fputs("1234567", f) >= 0);
	const int n = pclose(f);
	CHECK(WIFEXITED(n) && WEXITSTATUS(n) == 7);
	CHECK((errno = 0, popen("say x", "rw")) == nullptr && errno == EINVAL);
	FAILS(pclose(stdout), ECHILD);
}

void speed()
{
	Pipe there(O_CLOEXEC), back(O_CLOEXEC);
	const pid_t pid = child({"cat"}, there.in, back.out);
	CHECK(put(there.out, "x") && get(back.in, 1) == "x");
	constexpr int kTrips = 500;
	uint64_t from = now_ns();
	for (int i = 0; i < kTrips; i++) {
		CHECK(put(there.out, "x") && get(back.in, 1) == "x");
	}
	const uint64_t trip = (now_ns() - from) / kTrips;
	there.no_writer();
	CHECK(status_of(pid) == 0);
	Pipe p(O_CLOEXEC);
	const pid_t source = child({"write", "20000000"}, -1, p.out);
	p.no_writer();
	string room(kRoom, 0);
	CHECK(read(p.in, room.data(), 1) == 1);
	from = now_ns();
	uint64_t bytes = 0;
	for (ssize_t n = 0; (n = read(p.in, room.data(), room.size())) > 0;) {
		bytes += uint64_t(n);
	}
	const uint64_t took = now_ns() - from;
	CHECK(status_of(source) == 0 && bytes == 19'999'999);
	std::printf("pipes: a round trip between teams: %u us; one way: %u MB/s\n",
	            unsigned(trip / 1000), unsigned(bytes * 1000 / took));
}

// ---- As a child ---------------------------------------------------------------------------------

int as_child(int argc, char** argv)
{
	const string what = argv[1];
	if (what == "cat") {
		string room(kRoom, 0);
		for (ssize_t n = 0; (n = read(0, room.data(), room.size())) != 0;) {
			if (n < 0 || write(1, room.data(), size_t(n)) != n) {
				return 1;
			}
		}
		return 0;
	}
	if (what == "write") {
		const string text(size_t(std::atoi(argv[2])), 'w');
		if (!put(1, text)) {
			return 1;
		}
		for (int i = 0; argc > 3 && i < 600; i++) {
			usleep(100'000);
		}
		return 0;
	}
	if (what == "lines") { // from a number on: so many threads, so many lines each, 0 for ever
		const int first = std::atoi(argv[2]), threads = std::atoi(argv[3]),
		          each = std::atoi(argv[4]);
		const int from = argc > 5 ? std::atoi(argv[5]) * 500 : 0;
		std::atomic<int> bad = 0;
		std::vector<std::thread> all;
		for (int t = 0; t < threads; t++) {
			all.emplace_back([&, t] {
				for (int i = 0; each == 0 || i < each; i++) {
					bad += !put(1, line(uint32_t(first + t), uint32_t(from + std::min(i, 499)),
					                    kLines[i % 4]));
					if (each == 0 && i == 499) {
						sleep(100);
					}
				}
			});
		}
		for (std::thread& t : all) {
			t.join();
		}
		return bad;
	}
	return 98;
}

int as_shell(int argc, char** argv)
{
	const string line =
	    argc == 4 && string(argv[1]) == "-c" && string(argv[2]) == "--" ? argv[3] : "";
	if (line == "say hello") {
		std::puts("hello");
		return 0;
	}
	if (line == "count") {
		return int(rest(0).size());
	}
	return 97;
}

} // namespace

int main(int argc, char** argv)
{
	if (argc > 0 && string(argv[0]).ends_with("sh")) {
		return as_shell(argc, argv);
	}
	if (argc > 1) {
		return as_child(argc, argv);
	}
	string wrong; // the controls ask for all of it
	struct Part {
		const char* name;
		void (*run)();
	};
	for (const Part& part : {Part{"basics", basics},
	                         {"broken", broken},
	                         {"crowd", crowd},
	                         {"signals", signals},
	                         {"killed-thread", killed_thread},
	                         {"kinds", kinds},
	                         {"waits", waits},
	                         {"selects", selects},
	                         {"teams", teams},
	                         {"many", many},
	                         {"killed", killed},
	                         {"shells", shells},
	                         {"speed", speed}}) {
		const int before = g_bad;
		part.run();
		std::printf("pipes: %s=%s\n", part.name, g_bad == before ? "ok" : "wrong");
		wrong += g_bad == before ? "" : string(" ") + part.name;
		std::fflush(stdout);
	}
	if (!wrong.empty()) {
		std::printf("pipes: parts that went wrong:%s\n", wrong.c_str());
	}
	std::printf("pipes: selftest=%s\n", g_bad == 0 ? "ok" : "FAIL");
	return g_bad == 0 ? 0 : 1;
}
