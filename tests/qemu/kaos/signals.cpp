// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// libroot's signals (LLD-10.2 §8) as a program sees them: masks and waits, handlers on the signal
// thread and on the raising one, faults with their frame, and the way back. With an argument it
// ends by a signal, and which code that is, the test's file says.
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <csetjmp>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <kernel/OS.h>
#include <pthread.h>
#include <semaphore.h>
#include <sys/mman.h>
#include <sys/time.h>
#include <ucontext.h>
#include <unistd.h>

namespace {

int g_bad;

void check_at(bool ok, const char* what, int line)
{
	if (!ok) {
		const int e = errno;
		__atomic_fetch_add(&g_bad, 1, __ATOMIC_RELAXED);
		char text[300];
		const int n = std::snprintf(text, sizeof text, "signals: wrong: %s (line %d, %s)\n", what,
		                            line, std::strerror(e));
		(void)write(2, text, size_t(n));
	}
}
#define CHECK(x) check_at((x), #x, __LINE__)
#define FAILS(call, error) check_at((errno = 0, (call) == -1) && errno == (error), #call, __LINE__)

template <class... N> sigset_t set_of(N... n)
{
	sigset_t s;
	sigemptyset(&s);
	(sigaddset(&s, n), ...);
	return s;
}

void handle(int n, void (*handler)(int), int flags = 0, sigset_t mask = set_of())
{
	struct sigaction a{};
	a.sa_handler = handler;
	a.sa_flags = flags;
	a.sa_mask = mask;
	CHECK(sigaction(n, &a, nullptr) == 0);
}
void handle(int n, void (*handler)(int, siginfo_t*, void*), int flags = 0)
{
	struct sigaction a{};
	a.sa_sigaction = handler;
	a.sa_flags = flags | SA_SIGINFO;
	CHECK(sigaction(n, &a, nullptr) == 0);
}

void block(int how, sigset_t s)
{
	CHECK(pthread_sigmask(how, &s, nullptr) == 0);
}
bool waits(int n)
{
	sigset_t s;
	return sigpending(&s) == 0 && sigismember(&s, n) == 1;
}
uint64_t now()
{
	timespec t{};
	clock_gettime(CLOCK_MONOTONIC, &t);
	return uint64_t(t.tv_sec) * 1'000'000'000 + uint64_t(t.tv_nsec);
}
template <class Is> bool soon(Is is)
{
	for (int i = 0; i < 2000 && !is(); i++) {
		usleep(1000);
	}
	return is();
}

// ---- Masks, raise and dispositions --------------------------------------------------------------

std::atomic<int> g_count[32];
pthread_t g_where;
char g_order[16];
std::atomic<int> g_place;

void count(int n)
{
	g_where = pthread_self();
	g_order[g_place++ % 16] = char(n);
	g_count[n]++;
}

void masks()
{
	sigset_t s = set_of(SIGINT, SIGUSR1);
	CHECK(sigismember(&s, SIGINT) == 1 && sigismember(&s, SIGTERM) == 0);
	CHECK(sigdelset(&s, SIGINT) == 0 && sigismember(&s, SIGINT) == 0);
	FAILS(sigaddset(&s, 0), EINVAL);
	FAILS(sigaddset(&s, 32), EINVAL);
	FAILS(sigismember(&s, -1), EINVAL);

	struct sigaction a{}, old{};
	FAILS(sigaction(SIGKILL, &a, nullptr), EINVAL);
	FAILS(sigaction(0, nullptr, &old), EINVAL);
	CHECK(sigaction(SIGKILL, nullptr, &old) == 0 && old.sa_handler == SIG_DFL);
	handle(SIGUSR1, count, SA_RESTART, set_of(SIGUSR2));
	CHECK(sigaction(SIGUSR1, nullptr, &old) == 0 && old.sa_handler == count &&
	      old.sa_flags == SA_RESTART && sigismember(&old.sa_mask, SIGUSR2) == 1);
	CHECK(signal(SIGUSR2, count) == SIG_DFL && signal(SIGUSR2, count) == count);

	// At once, on this thread.
	CHECK(raise(SIGUSR1) == 0 && g_count[SIGUSR1] == 1 && pthread_equal(g_where, pthread_self()));
	CHECK(kill(getpid(), SIGUSR1) == 0 && g_count[SIGUSR1] == 2);
	CHECK(kill(getpid(), 0) == 0);
	FAILS(kill(1, SIGTERM), ESRCH);
	FAILS(kill(getpid(), 77), EINVAL);
	FAILS(raise(0), EINVAL);

	// Later, when it is taken again; two are one.
	block(SIG_BLOCK, set_of(SIGUSR1));
	CHECK(raise(SIGUSR1) == 0 && raise(SIGUSR1) == 0 && g_count[SIGUSR1] == 2 && waits(SIGUSR1));
	block(SIG_UNBLOCK, set_of(SIGUSR1));
	CHECK(g_count[SIGUSR1] == 3 && !waits(SIGUSR1));
	block(SIG_BLOCK, set_of(SIGKILL, SIGSTOP));
	sigset_t have;
	CHECK(pthread_sigmask(SIG_BLOCK, nullptr, &have) == 0 && sigismember(&have, SIGKILL) == 0);

	// Of the team: this thread blocks it, and there is no other.
	block(SIG_BLOCK, set_of(SIGUSR1, SIGUSR2));
	CHECK(kill(getpid(), SIGUSR2) == 0 && kill(getpid(), SIGUSR1) == 0 && waits(SIGUSR1) &&
	      waits(SIGUSR2));
	usleep(20'000);
	CHECK(g_count[SIGUSR1] == 3 && g_count[SIGUSR2] == 0);
	g_place = 0;
	block(SIG_SETMASK, set_of());
	CHECK(soon([] { return g_count[SIGUSR1] == 4 && g_count[SIGUSR2] == 1; }));
	CHECK(g_order[0] == SIGUSR1 && g_order[1] == SIGUSR2); // the lowest first
	CHECK(!pthread_equal(g_where, pthread_self()));

	// Ignored, and gone with that.
	block(SIG_BLOCK, set_of(SIGUSR1));
	CHECK(kill(getpid(), SIGUSR1) == 0 && waits(SIGUSR1));
	CHECK(signal(SIGUSR1, SIG_IGN) == count && !waits(SIGUSR1));
	block(SIG_SETMASK, set_of());
	CHECK(raise(SIGUSR1) == 0 && raise(SIGWINCH) == 0 && raise(SIGCHLD) == 0);

	// Its own mask, while it runs; SA_NODEFER; SA_RESETHAND.
	static int depth, deepest;
	depth = deepest = 0;
	handle(
	    SIGUSR1,
	    [](int n) {
		    deepest = std::max(deepest, ++depth);
		    if (++g_count[n] < 10) {
			    raise(n);
		    }
		    depth--;
	    },
	    0);
	g_count[SIGUSR1] = 8;
	raise(SIGUSR1);
	CHECK(g_count[SIGUSR1] == 10 && deepest == 1);
	struct sigaction same{};
	CHECK(sigaction(SIGUSR1, nullptr, &same) == 0);
	handle(SIGUSR1, same.sa_handler, SA_NODEFER);
	g_count[SIGUSR1] = 7;
	raise(SIGUSR1);
	CHECK(g_count[SIGUSR1] == 10 && deepest == 3);
	handle(SIGUSR2, count, SA_RESETHAND);
	raise(SIGUSR2);
	CHECK(sigaction(SIGUSR2, nullptr, &old) == 0 && old.sa_handler == SIG_DFL);

	// What a handler gets.
	static siginfo_t got;
	handle(SIGUSR2, [](int, siginfo_t* i, void*) {
		got = *i;
		errno = 77;
	});
	errno = 5;
	raise(SIGUSR2);
	CHECK(errno == 5 && got.si_signo == SIGUSR2 && got.si_code == SI_USER && got.si_uid == 1000 &&
	      got.si_pid == getpid());
}

// ---- Threads, waits and time --------------------------------------------------------------------

std::atomic<bool> g_go;

void waiting()
{
	// Each thread has its mask; one that blocks is passed over.
	static std::atomic<int> ready;
	handle(SIGUSR1, count);
	g_count[SIGUSR1] = 0;
	pthread_t t;
	CHECK(pthread_create(
	          &t, nullptr,
	          [](void*) -> void* {
		          block(SIG_BLOCK, set_of(SIGUSR1));
		          ready = 1;
		          while (!g_go) {
			          usleep(500);
		          }
		          CHECK(g_count[SIGUSR1] == 0 && waits(SIGUSR1));
		          block(SIG_UNBLOCK, set_of(SIGUSR1));
		          CHECK(g_count[SIGUSR1] == 1 && pthread_equal(g_where, pthread_self()));
		          return nullptr;
	          },
	          nullptr) == 0);
	CHECK(soon([] { return ready == 1; }));
	CHECK(pthread_kill(t, 0) == 0 && pthread_kill(t, SIGUSR1) == 0 &&
	      pthread_kill(t, 99) == EINVAL);
	g_go = true;
	CHECK(pthread_join(t, nullptr) == 0);

	// sigwait takes what everybody blocks.
	block(SIG_BLOCK, set_of(SIGTERM, SIGUSR1, SIGALRM));
	const sigset_t both = set_of(SIGTERM, SIGUSR1);
	int n = 0;
	CHECK(kill(getpid(), SIGTERM) == 0 && sigwait(&both, &n) == 0 && n == SIGTERM);
	CHECK(raise(SIGUSR1) == 0 && sigwait(&both, &n) == 0 && n == SIGUSR1 && !waits(SIGUSR1));
	const timespec little{.tv_sec = 0, .tv_nsec = 20'000'000};
	siginfo_t info;
	FAILS(sigtimedwait(&both, &info, &little), EAGAIN);
	CHECK(pthread_create(
	          &t, nullptr,
	          [](void*) -> void* {
		          usleep(20'000);
		          kill(getpid(), SIGTERM);
		          return nullptr;
	          },
	          nullptr) == 0);
	CHECK(sigwaitinfo(&both, &info) == SIGTERM && info.si_signo == SIGTERM);
	CHECK(pthread_join(t, nullptr) == 0);

	// sigsuspend opens the mask, and ends when a handler has run.
	g_count[SIGUSR1] = 0;
	CHECK(kill(getpid(), SIGUSR1) == 0);
	const sigset_t none = set_of();
	FAILS(sigsuspend(&none), EINTR);
	CHECK(g_count[SIGUSR1] == 1);
	sigset_t have;
	CHECK(pthread_sigmask(SIG_BLOCK, nullptr, &have) == 0 && sigismember(&have, SIGUSR1) == 1);

	// An alarm ends a sleep, and says what is left.
	block(SIG_SETMASK, set_of());
	handle(SIGALRM, count, SA_RESTART);
	CHECK(alarm(100) == 0 && alarm(0) >= 99 && alarm(0) == 0);
	itimerval v{}, was{};
	v.it_value.tv_usec = 30'000;
	const uint64_t from = now();
	CHECK(setitimer(ITIMER_REAL, &v, nullptr) == 0);
	timespec left{};
	const timespec long_time{.tv_sec = 5, .tv_nsec = 0};
	FAILS(nanosleep(&long_time, &left), EINTR);
	const uint64_t took = now() - from;
	CHECK(took >= 30'000'000 && took < 3'000'000'000 && left.tv_sec >= 2 && g_count[SIGALRM] == 1);
	v.it_interval.tv_usec = 5000;
	CHECK(setitimer(ITIMER_REAL, &v, nullptr) == 0);
	CHECK(soon([] { return g_count[SIGALRM] >= 5; }));
	CHECK(getitimer(ITIMER_REAL, &was) == 0 && was.it_interval.tv_usec == 5000);
	v = {};
	CHECK(setitimer(ITIMER_REAL, &v, &was) == 0 && was.it_interval.tv_usec == 5000);
	usleep(10'000);
	const int after = g_count[SIGALRM];
	usleep(30'000);
	CHECK(g_count[SIGALRM] == after);
	FAILS(setitimer(ITIMER_PROF, &v, nullptr), ENOSYS);
	CHECK(pthread_create(
	          &t, nullptr,
	          [](void*) -> void* {
		          usleep(20'000);
		          pthread_kill(static_cast<pthread_t>(g_where), 0);
		          block(SIG_BLOCK, set_of(SIGUSR1));
		          kill(getpid(), SIGUSR1); // the other thread takes it
		          return nullptr;
	          },
	          nullptr) == 0);
	FAILS(pause(), EINTR);
	CHECK(pthread_join(t, nullptr) == 0);
}

// ---- What a handler ends -----------------------------------------------------------------------

// `sync.interrupt` (LLD-04.4 §8), and `sig.eintr` (LLD-10.2 §8) as far as there are such calls.
struct Waiting {
	int (*wait)(); // 0 for an end by a handler
	bool restarts; // SA_RESTART keeps it
};
sem_id g_sem;
port_id g_port, g_full;
sem_t g_posix;
int (*volatile g_wait)();

void interrupts()
{
	g_sem = create_sem(0, "interrupted");
	g_port = create_port(1, "empty");
	g_full = create_port(1, "full");
	CHECK(sem_init(&g_posix, 0, 0) == 0 && write_port(g_full, 1, nullptr, 0) == B_OK);
	handle(SIGUSR1, count);
	constexpr bigtime_t kLong = 20'000'000;
	const Waiting all[] = {
	    {[] { return int(acquire_sem_etc(g_sem, 2, B_CAN_INTERRUPT, 0) != B_INTERRUPTED); }, false},
	    {[] {
		     return int(acquire_sem_etc(g_sem, 1, uint32{B_CAN_INTERRUPT} | B_RELATIVE_TIMEOUT,
			                            kLong) != B_INTERRUPTED);
	     },
		 false},
	    {[] {
		     int32 code = 0;
		     return int(read_port_etc(g_port, &code, nullptr, 0, B_CAN_INTERRUPT, 0) !=
			            B_INTERRUPTED);
	     },
		 false},
	    {[] {
		     return int(write_port_etc(g_full, 1, nullptr, 0, B_CAN_INTERRUPT, 0) != B_INTERRUPTED);
	     },
		 false},
	    {[] { return sem_wait(&g_posix) == -1 && errno == EINTR ? 0 : 1; }, true},
	    {[] { return usleep(kLong) == -1 && errno == EINTR ? 0 : 1; }, false},
	};
	static std::atomic<int> state;
	for (const Waiting& w : all) {
		for (const int flags : {0, SA_RESTART}) {
			handle(SIGUSR1, count, flags);
			state = 0;
			g_wait = w.wait;
			pthread_t t;
			CHECK(pthread_create(
			          &t, nullptr,
			          [](void*) -> void* {
				          state = 1;
				          state = g_wait() == 0 ? 2 : 3;
				          return nullptr;
			          },
			          nullptr) == 0);
			CHECK(soon([] { return state == 1; }));
			usleep(5000);
			raise(SIGUSR1);
			if (flags != 0 && w.restarts) {
				usleep(20'000);
				CHECK(state == 1);
				handle(SIGUSR1, count);
				raise(SIGUSR1);
			}
			if (!soon([] { return state != 1; })) {
				CHECK(!"the wait goes on");
				return;
			}
			CHECK(state == 2);
			CHECK(pthread_join(t, nullptr) == 0);
		}
	}
	int32 left = 1;
	CHECK(get_sem_count(g_sem, &left) == B_OK && left == 0);

	// Without the flag a handler ends nothing, and what comes next is not lost.
	static std::atomic<int> got;
	pthread_t t;
	CHECK(pthread_create(
	          &t, nullptr,
	          [](void*) -> void* {
		          got = acquire_sem(g_sem) == B_OK ? 1 : 2;
		          return nullptr;
	          },
	          nullptr) == 0);
	CHECK(soon([] {
		int32 c = 0;
		return get_sem_count(g_sem, &c) == B_OK && c == -1;
	}));
	raise(SIGUSR1);
	usleep(10'000);
	CHECK(got == 0 && release_sem(g_sem) == B_OK && pthread_join(t, nullptr) == 0 && got == 1);

	// Handlers against releases: each unit is taken once, and no wait stays.
	static std::atomic<int> taken, ended;
	const auto takes = [](void*) -> void* {
		for (;;) {
			const status_t r = acquire_sem_etc(g_sem, 1, B_CAN_INTERRUPT, 0);
			if (r == B_BAD_SEM_ID) {
				return nullptr;
			}
			(r == B_OK ? taken : ended)++;
		}
	};
	pthread_t two[2];
	for (pthread_t& i : two) {
		CHECK(pthread_create(&i, nullptr, takes, nullptr) == 0);
	}
	for (int i = 0; i < 1000; i++) {
		CHECK(release_sem(g_sem) == B_OK);
		if (i % 8 == 0) {
			usleep(200); // one hart: the others' turn
		}
		raise(SIGUSR1);
		if (i % 8 == 4) {
			usleep(200); // until both wait again, and no release serves them
			raise(SIGUSR1);
			usleep(200);
		}
	}
	CHECK(soon([] { return taken == 1000; }) && ended > 0);
	CHECK(delete_sem(g_sem) == B_OK && pthread_join(two[0], nullptr) == 0 &&
	      pthread_join(two[1], nullptr) == 0);
	delete_port(g_port);
	delete_port(g_full);
	sem_destroy(&g_posix);
}

// ---- Faults -------------------------------------------------------------------------------------

// Every register gets a number of its own, then the thread loads from an address without a page.
// The handler steps over the instruction, so what comes out must be what went in.
struct Registers {
	uint64_t x[32], f[32], v[32], fcsr;
};

[[gnu::naked, gnu::noinline]] void fault_with(const Registers*, Registers*)
{
	__asm__(R"(
	addi sp, sp, -128
	sd ra, 0(sp)
	sd s0, 8(sp)
	sd s1, 16(sp)
	sd s2, 24(sp)
	sd s3, 32(sp)
	sd s4, 40(sp)
	sd s5, 48(sp)
	sd s6, 56(sp)
	sd s7, 64(sp)
	sd s8, 72(sp)
	sd s9, 80(sp)
	sd s10, 88(sp)
	sd s11, 96(sp)
	sd a1, 104(sp)
	sd gp, 112(sp)
	ld t0, 768(a0)
	fscsr t0
	.irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
	fld f\n, (256 + 8 * \n)(a0)
	.endr
	mv t6, a0
	.irp n, 1,3,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30
	ld x\n, (8 * \n)(t6)
	.endr
	ld t6, 248(t6)
	.option push
	.option norvc
	lw x0, 24(x0)
	.option pop
	sd t6, 120(sp)
	ld t6, 104(sp)
	.irp n, 1,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30
	sd x\n, (8 * \n)(t6)
	.endr
	ld t0, 120(sp)
	sd t0, 248(t6)
	.irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
	fsd f\n, (256 + 8 * \n)(t6)
	.endr
	frcsr t0
	sd t0, 768(t6)
	ld ra, 0(sp)
	ld s0, 8(sp)
	ld s1, 16(sp)
	ld s2, 24(sp)
	ld s3, 32(sp)
	ld s4, 40(sp)
	ld s5, 48(sp)
	ld s6, 56(sp)
	ld s7, 64(sp)
	ld s8, 72(sp)
	ld s9, 80(sp)
	ld s10, 88(sp)
	ld s11, 96(sp)
	ld gp, 112(sp)
	fscsr zero
	addi sp, sp, 128
	ret
)");
}

#if defined(__riscv)
// The same for the vector unit: v8 to v15 are filled, and a fault comes between.
[[gnu::noinline]] bool vectors_live()
{
	static uint8_t in[8 * 256], out[8 * 256];
	for (size_t i = 0; i < sizeof in; i++) {
		in[i] = uint8_t(i * 13 + 5);
	}
	uint64_t vlenb = 0, vl = 0, after = 0, type = 0;
	__asm__ volatile(R"(
	.option push
	.option arch, +v
	csrr %0, vlenb
	vl8re8.v v8, (%4)
	li t0, 3
	vsetvli %1, t0, e16, m2, ta, ma
	.option norvc
	lw x0, 24(x0)
	csrr %2, vl
	csrr %3, vtype
	vs8r.v v8, (%5)
	.option pop
)"
	                 : "=&r"(vlenb), "=&r"(vl), "=&r"(after), "=&r"(type)
	                 : "r"(in), "r"(out)
	                 : "t0", "memory");
	return vlenb >= 16 && after == vl && type == 0xC9 && std::memcmp(in, out, 8 * vlenb) == 0;
}
#endif

siginfo_t g_info;
uint64_t g_sp;
int g_faults;
bool g_vectors;

void step_over(int, siginfo_t* info, void* context)
{
	auto* const c = static_cast<ucontext_t*>(context);
	g_info = *info;
	g_sp = reinterpret_cast<uint64_t>(__builtin_frame_address(0));
	g_faults++;
	g_vectors = (c->uc_flags & 1) != 0;
	// Its own work with every kind of register.
	volatile double d = 1.5;
	for (int i = 0; i < 40; i++) {
		d = d * 1.01 + i;
	}
	char text[600], more[600];
	std::memset(text, g_faults, sizeof text);
	std::memcpy(more, text, sizeof more);
	CHECK(std::memcmp(more, text, sizeof more) == 0);
	c->uc_mcontext.__gregs[0] += 4;
}

sigjmp_buf g_back;
int* volatile g_null = nullptr;

[[gnu::noinline]] int deep(volatile int* before)
{
	volatile int here[200];
	here[0] = before[0] + 1;
	return here[0] == 0 ? 0 : deep(here) + here[0]; // never 0: it has no end
}

void faults()
{
	handle(SIGSEGV, step_over);
	Registers in{}, out{};
	for (int i = 0; i < 32; i++) {
		in.x[i] = 0x1111'0000'0000'0000 + uint64_t(i) * 0x0101'0101;
		in.f[i] = 0x3ff0'0000'0000'0000 + uint64_t(i) * 0x0001'2345'6789;
	}
	in.fcsr = 0x61; // round up; an inexact result so far
	fault_with(&in, &out);
	CHECK(g_faults == 1 && g_info.si_signo == SIGSEGV && g_info.si_code == SEGV_MAPERR &&
	      g_info.si_addr == reinterpret_cast<void*>(24) && g_info.si_syndrome == 13);
	for (int i = 0; i < 32; i++) {
		if (i != 0 && i != 2 && i != 4) {
			CHECK(in.x[i] == out.x[i]);
		}
		CHECK(in.f[i] == out.f[i]);
	}
	CHECK(out.x[4] == reinterpret_cast<uint64_t>(__builtin_thread_pointer()) && out.fcsr == 0x61);
#if defined(__riscv)
	CHECK(!g_vectors || vectors_live()); // a frame says whether there is such a unit
#endif

	// A page that may only be read; a breakpoint; an instruction that is none.
	auto* const page =
	    static_cast<char*>(mmap(nullptr, 4096, PROT_READ, MAP_PRIVATE | MAP_ANON, -1, 0));
	__asm__ volatile(".option push\n.option norvc\nsb zero, 5(%0)\n.option pop" : : "r"(page));
	CHECK(g_info.si_code == SEGV_ACCERR && g_info.si_addr == page + 5);
	CHECK(munmap(page, 4096) == 0);
	handle(SIGTRAP, step_over);
	__asm__ volatile(".option push\n.option norvc\nebreak\n.option pop" : : : "a7");
	CHECK(g_info.si_signo == SIGTRAP && g_info.si_code == TRAP_BRKPT);
	handle(SIGILL, step_over);
	__asm__ volatile(".4byte 0xffffffff");
	CHECK(g_info.si_signo == SIGILL && g_info.si_code == ILL_ILLOPC);

	// Out of the handler, 10,000 times, and out of abort().
	handle(SIGSEGV, [](int) { siglongjmp(g_back, 1); });
	volatile int times = 0;
	while (times < 10'000) {
		if (sigsetjmp(g_back, 1) == 0) {
			*g_null = 1;
			CHECK(!"the store did not fault");
		}
		times = times + 1;
	}
	sigset_t have;
	CHECK(times == 10'000 && pthread_sigmask(SIG_BLOCK, nullptr, &have) == 0 &&
	      sigismember(&have, SIGSEGV) == 0);
	handle(SIGABRT, [](int) { siglongjmp(g_back, 2); });
	const int came = sigsetjmp(g_back, 1);
	if (came == 0) {
		std::abort();
	}
	CHECK(came == 2);

	// A stack that is full: the handler has one of its own.
	static char other[SIGSTKSZ * 2];
	stack_t s{}, was{};
	s.ss_sp = other;
	s.ss_size = sizeof other;
	CHECK(sigaltstack(&s, &was) == 0 && was.ss_flags == SS_DISABLE);
	handle(
	    SIGSEGV,
	    [](int) {
		    stack_t on{};
		    g_sp = reinterpret_cast<uint64_t>(__builtin_frame_address(0));
		    CHECK(sigaltstack(nullptr, &on) == 0 && on.ss_flags == SS_ONSTACK);
		    siglongjmp(g_back, 3);
	    },
	    SA_ONSTACK);
	volatile int zero = 0;
	const int full = sigsetjmp(g_back, 1);
	if (full == 0) {
		(void)deep(&zero);
	}
	CHECK(full == 3 && g_sp - reinterpret_cast<uint64_t>(other) < sizeof other);
	s.ss_flags = SS_DISABLE;
	CHECK(sigaltstack(&s, nullptr) == 0);
	s.ss_flags = 0;
	s.ss_size = 100;
	FAILS(sigaltstack(&s, nullptr), ENOMEM);

	// A handler on the signal thread that faults itself.
	static std::atomic<int> repaired;
	handle(SIGSEGV, [](int, siginfo_t* i, void* c) {
		repaired++;
		step_over(0, i, c);
	});
	handle(SIGINT, [](int) {
		__asm__ volatile(".option push\n.option norvc\nlw x0, 24(x0)\n.option pop");
		repaired += 10;
	});
	pthread_t t;
	CHECK(pthread_create(
	          &t, nullptr,
	          [](void*) -> void* {
		          block(SIG_BLOCK, set_of(SIGINT));
		          kill(getpid(), SIGINT);
		          return nullptr;
	          },
	          nullptr) == 0);
	CHECK(soon([] { return repaired == 11; }) && pthread_join(t, nullptr) == 0);

	// Two threads that fault again and again, side by side.
	const auto both = [](void*) -> void* {
		for (int i = 0; i < 2000; i++) {
			__asm__ volatile(".option push\n.option norvc\nlw x0, 24(x0)\n.option pop");
		}
		return nullptr;
	};
	handle(SIGSEGV, [](int, siginfo_t*, void* c) {
		static_cast<ucontext_t*>(c)->uc_mcontext.__gregs[0] += 4;
	});
	CHECK(pthread_create(&t, nullptr, both, nullptr) == 0);
	both(nullptr);
	CHECK(pthread_join(t, nullptr) == 0);
}

int end_by(const char* how)
{
	const auto is = [&](const char* name) { return std::strcmp(how, name) == 0; };
	if (is("term")) {
		raise(SIGTERM);
	} else if (is("alarm")) {
		alarm(1);
		pause();
	} else if (is("abort")) {
		handle(SIGABRT, [](int) {});
		std::abort();
	} else if (is("fault")) { // no handler for this one
		handle(SIGILL, step_over);
		*g_null = 1;
	} else if (is("overflow")) { // the handler has no stack to run on
		handle(SIGSEGV, step_over);
		volatile int zero = 0;
		(void)deep(&zero);
	}
	return 1;
}

} // namespace

int main(int argc, char** argv)
{
	if (argc > 1) {
		return end_by(argv[1]);
	}
	struct Part {
		const char* name;
		void (*run)();
	};
	for (const Part& part : {Part{"masks", masks},
	                         {"waiting", waiting},
	                         {"interrupts", interrupts},
	                         {"faults", faults}}) {
		const int before = g_bad;
		part.run();
		std::printf("signals: %s=%s\n", part.name, g_bad == before ? "ok" : "FAIL");
		std::fflush(stdout);
	}
	std::printf("signals: selftest=%s\n", g_bad == 0 ? "ok" : "FAIL");
	return g_bad == 0 ? 0 : 1;
}
