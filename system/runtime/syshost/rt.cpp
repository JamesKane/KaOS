// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// See rt.hpp.
#include "rt.hpp"

#include <asm/unistd.h>
#include <cerrno>
#include <csignal>
#include <initializer_list>
#include <kaos/abi/calls.h>
#include <kaos/abi/ipc.h>
#include <kaos/abi/status.h>
#include <kaos/abi/structs.h>
#include <kaos/abi/syscall.h>
#include <linux/futex.h>
#include <pthread.h>
#include <sys/mman.h>
#include <ucontext.h>

#if !defined(__x86_64__)
#error "libsys-host's machine parts are written for x86-64 (LLD-12.2 §1)"
#endif

#define KAOS_RT                                                                                    \
	__attribute__((section("kaos_host_rt"), disable_sanitizer_instrumentation, noinline))

// NOLINTBEGIN(bugprone-reserved-identifier): the linker's and the sanitizers' names
extern "C" {
extern const char __executable_start, etext;
extern const char __start_kaos_host_rt, __stop_kaos_host_rt;
void kaos_rt_call(void (*fn)(std::uint64_t, std::uint64_t), std::uint64_t a0, std::uint64_t a1,
                  std::uint64_t* save);
[[noreturn]] void kaos_rt_leave(const std::uint64_t* save);
[[noreturn]] void kaos_rt_jump(std::uint64_t pc, std::uint64_t sp, const std::uint64_t* regs);
void kaos_rt_restorer();

// The sanitizers', where there are any.
void __tsan_acquire(void*) __attribute__((weak));
void __tsan_release(void*) __attribute__((weak));
void* __asan_region_is_poisoned(void*, std::size_t) __attribute__((weak));
void __asan_report_load_n(std::uint64_t, std::size_t) __attribute__((weak));
void __asan_handle_no_return() __attribute__((weak));
int __lsan_do_recoverable_leak_check() __attribute__((weak));
int __llvm_profile_write_file() __attribute__((weak));
}
// NOLINTEND(bugprone-reserved-identifier)

// Per host: call and leave, a jump to a KaOS address with its registers, and the way out of a
// handler that was not installed by the C library.
__asm__(R"(
	.pushsection kaos_host_rt,"ax",@progbits
	.globl kaos_rt_call
kaos_rt_call:
	push %rbp
	push %rbx
	push %r12
	push %r13
	push %r14
	push %r15
	sub $8, %rsp
	mov %rsp, (%rcx)
	mov %rdi, %rax
	mov %rsi, %rdi
	mov %rdx, %rsi
	call *%rax
	ud2
	.globl kaos_rt_leave
kaos_rt_leave:
	mov (%rdi), %rsp
	add $8, %rsp
	pop %r15
	pop %r14
	pop %r13
	pop %r12
	pop %rbx
	pop %rbp
	ret
	.globl kaos_rt_jump
kaos_rt_jump:
	mov %rdi, %rax
	mov %rsi, %rsp
	and $-16, %rsp
	push $0
	mov %rdx, %r10
	mov 0(%r10), %rdi
	mov 8(%r10), %rsi
	mov 16(%r10), %rdx
	mov 24(%r10), %rcx
	mov 32(%r10), %r8
	mov 40(%r10), %r9
	xor %ebp, %ebp
	jmp *%rax
	.globl kaos_rt_restorer
kaos_rt_restorer:
	mov $15, %eax
	syscall
	.popsection
)");

namespace kaos::syshost::rt {
namespace {

#define KAOS_TLS thread_local constinit __attribute__((tls_model("initial-exec")))
KAOS_TLS Slot* t_slot = nullptr;
KAOS_TLS u64 t_save = 0; // run's stack pointer; 0: not in run
KAOS_TLS u64 t_tp = 0;

constinit Area* g_area = nullptr;
constinit int g_ram = -1;
constinit bool g_edges = false;

KAOS_RT long raw(long n, u64 a = 0, u64 b = 0, u64 c = 0, u64 d = 0, u64 e = 0, u64 f = 0)
{
	long r = n;
	register u64 r10 __asm__("r10") = d;
	register u64 r8 __asm__("r8") = e;
	register u64 r9 __asm__("r9") = f;
	__asm__ volatile("syscall"
	                 : "+a"(r)
	                 : "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9)
	                 : "rcx", "r11", "memory");
	return r;
}
template <class T> u64 at(const T* p)
{
	return reinterpret_cast<u64>(p);
}
template <class T> KAOS_RT void futex_wait(const T* word, T seen)
{
	(void)raw(__NR_futex, at(word), FUTEX_WAIT, u64(seen), 0);
}
template <class T> KAOS_RT void futex_wake(const T* word)
{
	(void)raw(__NR_futex, at(word), FUTEX_WAKE, 0x7FFFFFFF);
}
KAOS_RT u64 length(const char* s)
{
	u64 n = 0;
	while (*const_cast<const volatile char*>(s + n) != 0) {
		n++;
	}
	return n;
}
KAOS_RT void say(const char* s)
{
	(void)raw(__NR_write, 2, at(s), length(s));
}
KAOS_RT void say_hex(u64 v)
{
	char d[19] = "0x";
	for (u32 i = 0; i < 16; i++) {
		*const_cast<volatile char*>(d + 2 + i) = "0123456789abcdef"[v >> (60 - 4 * i) & 15];
	}
	*const_cast<volatile char*>(d + 18) = 0;
	say(d);
}

KAOS_RT bool runtime(u64 pc)
{
	return pc >= at(&__start_kaos_host_rt) && pc < at(&__stop_kaos_host_rt);
}
KAOS_RT bool kaos_code(u64 pc)
{
	return pc >= at(&__executable_start) && pc < at(&etext) && !runtime(pc);
}
KAOS_RT bool in_window(u64 va)
{
	return va >= kWindowBase && va - kWindowBase < kWindowBytes;
}

// ---- The slot (§7) ------------------------------------------------------------------------

KAOS_RT SlotState state_of(const Slot* s, int order)
{
	return SlotState(__atomic_load_n(reinterpret_cast<const u32*>(&s->state), order));
}
KAOS_RT void set_state(Slot* s, SlotState to, int order)
{
	__atomic_store_n(reinterpret_cast<u32*>(&s->state), u32(to), order);
}
KAOS_RT void wait_user(Slot* s)
{
	for (;;) {
		const SlotState now = state_of(s, __ATOMIC_ACQUIRE);
		if (now == SlotState::User) {
			return;
		}
		futex_wait(&s->state, now); // Dead: for good
	}
}
// The slot's fields are written: the kernel has the thread until it runs it again.
KAOS_RT void hand_over(Slot* s)
{
	const bool shared = g_area->header.parent == 0; // SysHost::enter's
	if (shared && __tsan_release != nullptr) {
		__tsan_release(s);
	}
	set_state(s, SlotState::Kernel, __ATOMIC_RELEASE);
	futex_wake(&s->state);
	for (u32 n = g_area->header.spin; n != 0; n--) {
		if (state_of(s, __ATOMIC_ACQUIRE) == SlotState::User) {
			break;
		}
		__builtin_ia32_pause();
	}
	wait_user(s);
	if (shared && __tsan_acquire != nullptr) {
		__tsan_acquire(s);
	}
}

// ---- What TSan cannot see (§4.10) -------------------------------------------------------------

// A key for each koid: addresses of the program's own that nothing else uses.
constexpr u64 kKeyBytes = u64{64} << 20;
constinit u64 g_keys = 0;
constexpr u64 kPageKeyBytes = u64{64} << 20; // behind them, for the pages of the window
constexpr u32 kKnown = 1 << 17;              // a handle that is closed keeps its place
struct Known {
	u64 handle, key;
};
Known* g_known;                       // by handle, which is never used again in a domain
constexpr u32 kWatches = 1 << 13;     // as many as a program under test makes
constinit Known* g_watches = nullptr; // handle: the set's; key: of a source
constinit u32 g_watch_count = 0;

enum Row : u32 { // of §4.10's table: Header::edges_off
	kRaise = 1 << 0,
	kWaited = 1 << 1,
	kGathered = 1 << 2,
	kCalling = 1 << 3,
	kAnswered = 1 << 4,
	kReplying = 1 << 5,
	kReceived = 1 << 6,
	kStarting = 1 << 7,
	kStarted = 1 << 8,
	kExiting = 1 << 9,
	kSeenExited = 1 << 10,
	kUnmapping = 1 << 11,
	kMapped = 1 << 12,
};
KAOS_RT void release(u32 row, u64 key)
{
	if (key != 0 && (g_area->header.edges_off & row) == 0) {
		__tsan_release(reinterpret_cast<void*>(g_keys + key * 8 % kKeyBytes));
	}
}
KAOS_RT void acquire(u32 row, u64 key)
{
	if (key != 0 && (g_area->header.edges_off & row) == 0) {
		__tsan_acquire(reinterpret_cast<void*>(g_keys + key * 8 % kKeyBytes));
	}
}
// Pages of this domain's own that one thread unmaps, and another then has with other memory.
KAOS_RT void each_page(u32 row, u64 va, u64 pages, void (*edge)(void*))
{
	if ((g_area->header.edges_off & row) != 0 || !in_window(va) ||
	    pages > kWindowBytes / kPageBytes) {
		return;
	}
	for (u64 i = 0; i < pages; i++) {
		const u64 page = (va - kWindowBase) / kPageBytes + i;
		edge(reinterpret_cast<void*>(g_keys + kKeyBytes + page * 8 % kPageKeyBytes));
	}
}
KAOS_RT Known* known(u64 handle)
{
	for (u32 i = u32(handle * 0x9E37'79B9'7F4A'7C15 >> 47), n = 0; n < kKnown; i++, n++) {
		Known* k = &g_known[i % kKnown];
		u64 seen = __atomic_load_n(&k->handle, __ATOMIC_ACQUIRE);
		if (seen == 0 && __atomic_compare_exchange_n(&k->handle, &seen, handle, false,
		                                             __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
			return k;
		}
		if (seen == handle) {
			return k;
		}
	}
	die("too many handles for TSan's edges");
}

KAOS_RT kaos_sysret enter_kernel(Slot* s, u64 num, const u64* a, u64 pc, u64 sp)
{
	set_state(s, SlotState::Claimed, __ATOMIC_RELAXED); // a tick now does nothing
	__atomic_signal_fence(__ATOMIC_SEQ_CST);
	s->entry = Entry::Syscall;
	s->a[0] = num;
	for (u32 i = 0; i < 6; i++) {
		s->a[1 + i] = a[i];
	}
	s->pc = pc;
	s->sp = sp;
	hand_over(s);
	const Resume how = s->resume;
	if (how == Resume::Return) {
		return {s->r[0], s->r[1], s->r[2], s->r[3], s->r[4]};
	}
	if (__asan_handle_no_return != nullptr) {
		__asan_handle_no_return();
	}
	if (how == Resume::Leave) {
		if (t_save == 0) { // in a constructor: there is no frame to go back to
			park_forever();
		}
		kaos_rt_leave(&t_save);
	}
	u64 regs[6];
	for (u32 i = 0; i < 6; i++) {
		*const_cast<volatile u64*>(&regs[i]) = s->regs[i];
	}
	regs[0] = s->resume_a0;
	kaos_rt_jump(s->resume_pc, s->resume_sp, regs);
}

KAOS_RT u64 key_of(Slot* s, u64 handle)
{
	if (handle == 0) {
		return 0;
	}
	Known* k = known(handle);
	u64 key = __atomic_load_n(&k->key, __ATOMIC_ACQUIRE);
	if (key == 0) {
		const u64 a[6] = {handle, 0, 0, 0, 0, 0};
		key = enter_kernel(s, kCallSyncKey, a, 0, 0).r1;
		__atomic_store_n(&k->key, key, __ATOMIC_RELEASE); // 0: no such handle, yet
	}
	return key;
}
KAOS_RT bool own_domain(Slot* s, u64 handle)
{
	return key_of(s, handle) == __atomic_load_n(&g_area->header.domain, __ATOMIC_RELAXED);
}
KAOS_RT void edges_before(Slot* s, u64 num, const u64* a)
{
	switch (num) {
	case KAOS_SYS_SIGNAL_RAISE:
		release(kRaise, key_of(s, a[0]));
		break;
	case KAOS_SYS_DOORBELL:
		if (a[0] == KAOS_DOORBELL_OP_RING) {
			release(kRaise, key_of(s, a[1]));
		}
		break;
	case KAOS_SYS_IPC_CALL:
		release(kCalling, key_of(s, a[0]));
		break;
	case KAOS_SYS_IPC_REPLY:
	case KAOS_SYS_IPC_REPLY_RECV:
		if (a[0] != 0) {
			release(kReplying, __atomic_load_n(&known(a[0])->key, __ATOMIC_ACQUIRE));
		}
		break;
	case KAOS_SYS_THREAD_START:
		release(kStarting, key_of(s, a[0]));
		break;
	case KAOS_SYS_VM_UNMAP:
		if (own_domain(s, a[0])) {
			each_page(kUnmapping, a[1], a[2], __tsan_release);
		}
		break;
	case KAOS_SYS_THREAD_EXIT:
		release(kExiting, s->koid);
		if (s->exit_word != 0 && (g_area->header.edges_off & kExiting) == 0) {
			__tsan_release(reinterpret_cast<void*>(s->exit_word)); // the kernel writes it
		}
		break;
	default:
		break;
	}
}
KAOS_RT void edges_after(Slot* s, u64 num, const u64* a, const kaos_sysret& r)
{
	if (r.status != KAOS_OK) {
		return;
	}
	switch (num) {
	case KAOS_SYS_SIGNAL_WAIT:
		acquire(kWaited, key_of(s, a[0]));
		break;
	case KAOS_SYS_WAITSET_WATCH: {
		const u64 key = key_of(s, a[1]);
		// A source that is watched again each round (a one-shot watch) is one entry.
		bool known = false;
		for (u32 i = 0; i < __atomic_load_n(&g_watch_count, __ATOMIC_RELAXED) && !known; i++) {
			known = __atomic_load_n(&g_watches[i].handle, __ATOMIC_ACQUIRE) == a[0] &&
			        g_watches[i].key == key;
		}
		if (known) {
			break;
		}
		const u32 n = __atomic_fetch_add(&g_watch_count, 1, __ATOMIC_RELAXED);
		if (n >= kWatches) {
			die("too many watches for TSan's edges");
		}
		g_watches[n].key = key;
		__atomic_store_n(&g_watches[n].handle, a[0], __ATOMIC_RELEASE);
		break;
	}
	case KAOS_SYS_WAITSET_WAIT:
		for (u32 i = 0; i < __atomic_load_n(&g_watch_count, __ATOMIC_RELAXED); i++) {
			if (__atomic_load_n(&g_watches[i].handle, __ATOMIC_ACQUIRE) == a[0]) {
				acquire(kGathered, g_watches[i].key);
			}
		}
		break;
	case KAOS_SYS_IPC_CALL:
		acquire(kAnswered, key_of(s, a[0]));
		break;
	case KAOS_SYS_IPC_RECV:
	case KAOS_SYS_IPC_REPLY_RECV: {
		const u64 key = key_of(s, a[num == KAOS_SYS_IPC_RECV ? 0 : 3]);
		acquire(kReceived, key);
		if (r.r4 != 0) { // whoever replies
			__atomic_store_n(&known(r.r4)->key, key, __ATOMIC_RELEASE);
		}
		break;
	}
	case KAOS_SYS_VM_MAP:
		if (own_domain(s, a[0])) {
			each_page(kMapped, r.r1, a[3], __tsan_acquire);
		}
		break;
	case KAOS_SYS_THREAD_INFO:
		if (reinterpret_cast<const kaos_thread_info*>(a[1])->state == KAOS_THREAD_EXITED) {
			acquire(kSeenExited, key_of(s, a[0]));
		}
		break;
	default:
		break;
	}
}

// ---- What ASan cannot see: the kernel's process read or wrote a buffer (§4.5) -------------------

struct Buffer {
	u64 at, bytes;
};
KAOS_RT Buffer buffer_of(u64 num, const u64* a, const kaos_sysret& r)
{
	switch (num) {
	case KAOS_SYS_LOG_WRITE:
		return {a[0], a[1]};
	case KAOS_SYS_CAP_INFO:
		return {a[1], a[1] != 0 ? sizeof(kaos_cap_info) : 0};
	case KAOS_SYS_THREAD_CREATE:
		return {a[1], sizeof(kaos_thread_args)};
	case KAOS_SYS_THREAD_INFO:
		return {a[1], sizeof(kaos_thread_info)};
	case KAOS_SYS_DOMAIN_INFO:
		return {a[1], sizeof(kaos_domain_info)};
	case KAOS_SYS_WAITSET_WAIT:
		return {a[1], r.r1 * sizeof(kaos_wait_event)};
	case KAOS_SYS_ADDR_WAIT:
	case KAOS_SYS_ADDR_WAKE:
		return {a[0], sizeof(u32)};
	case KAOS_SYS_SCHED:
		return {a[2], a[0] <= KAOS_SCHED_OP_INFO ? sizeof(kaos_sched_config) : 0};
	case KAOS_SYS_THREAD_CTL:
		return {a[2], a[0] == KAOS_THREAD_OP_SET_NAME ? a[3] : 0};
	default:
		return {0, 0};
	}
}
KAOS_RT void check_buffer(u64 num, const u64* a, const kaos_sysret& r)
{
	const Buffer b = buffer_of(num, a, r);
	if (r.status != KAOS_OK || b.bytes == 0 || in_window(b.at)) {
		return;
	}
	if (__asan_region_is_poisoned(reinterpret_cast<void*>(b.at), b.bytes) != nullptr) {
		say("libsys-host: a system call's buffer is not the program's to give\n");
		__asan_report_load_n(b.at, b.bytes);
	}
}

// ---- The signals (§4.4, §4.6) -------------------------------------------------------------------

struct KernelAction { // what rt_sigaction takes
	void (*handler)(int, siginfo_t*, void*);
	unsigned long flags;
	void (*restorer)();
	u64 mask;
};
KernelAction g_old_segv, g_old_usr2, g_old_trap;

constexpr int kRegs[6] = {REG_RDI, REG_RSI, REG_RDX, REG_RCX, REG_R8, REG_R9};
KAOS_RT void stop(Slot* s, Entry why, ucontext_t* uc)
{
	greg_t* g = uc->uc_mcontext.gregs;
	s->entry = why;
	s->pc = u64(g[REG_RIP]);
	s->sp = u64(g[REG_RSP]);
	for (u32 i = 0; i < 6; i++) {
		s->regs[i] = u64(g[kRegs[i]]);
	}
	hand_over(s);
	for (u32 i = 0; i < 6; i++) {
		g[kRegs[i]] = greg_t(s->regs[i]);
	}
	if (s->resume == Resume::At) {
		const u64 sp = (s->resume_sp & ~u64{15}) - 8;
		*reinterpret_cast<volatile u64*>(sp) = 0; // no way back
		g[REG_RIP] = greg_t(s->resume_pc);
		g[REG_RSP] = greg_t(sp);
		g[REG_RDI] = greg_t(s->resume_a0);
	}
}
KAOS_RT void on_segv(int sig, siginfo_t* si, void* context)
{
	auto* uc = static_cast<ucontext_t*>(context);
	Slot* s = t_slot;
	const u64 va = at(static_cast<const char*>(si->si_addr));
	const bool ours = in_window(va) || (g_area != nullptr && g_area->header.foreign_deliver != 0);
	if (s != nullptr && ours && si->si_code > 0 &&
	    state_of(s, __ATOMIC_RELAXED) == SlotState::User) {
		set_state(s, SlotState::Claimed, __ATOMIC_RELAXED);
		const auto error = u64(uc->uc_mcontext.gregs[REG_ERR]);
		s->a[0] = va;
		s->a[1] = u64((error & 16) != 0  ? Access::Execute
		              : (error & 2) != 0 ? Access::Write
		                                 : Access::Read);
		if (__tsan_release != nullptr && kaos_code(u64(uc->uc_mcontext.gregs[REG_RIP]))) {
			release(kExiting, s->koid); // it may be the last thing that the thread does
		}
		stop(s, Entry::Fault, uc);
		return;
	}
	if (reinterpret_cast<u64>(g_old_segv.handler) > 1) { // neither SIG_DFL nor SIG_IGN
		g_old_segv.handler(sig, si, context);            // the sanitizer's
		return;
	}
	say("libsys-host: a fault at ");
	say_hex(va);
	say(", pc ");
	say_hex(u64(uc->uc_mcontext.gregs[REG_RIP]));
	say(", which is no KaOS mapping: the program is wrong\n");
	KernelAction normal{};
	(void)raw(__NR_rt_sigaction, SIGSEGV, at(&normal), 0, 8);
}
// A thread that every tick finds in host code (one that lives in malloc, say) is stepped out of it,
// an instruction a trap, and parked at its first of KaOS code: never with a host lock.
constexpr u64 kTrapFlag = 0x100;
KAOS_RT Force force_of(const Slot* s)
{
	return Force(__atomic_load_n(reinterpret_cast<const u32*>(&s->force), __ATOMIC_RELAXED));
}
KAOS_RT void on_tick(int sig, siginfo_t*, void* context)
{
	auto* uc = static_cast<ucontext_t*>(context);
	auto& flags = reinterpret_cast<u64&>(uc->uc_mcontext.gregs[REG_EFL]);
	Slot* s = t_slot;
	const Force force = s != nullptr ? force_of(s) : Force::No;
	if (s == nullptr || state_of(s, __ATOMIC_RELAXED) != SlotState::User ||
	    (sig == SIGTRAP && force == Force::No)) {
		flags &= ~kTrapFlag;
		return; // already on its way in, or no longer wanted
	}
	const u64 pc = u64(uc->uc_mcontext.gregs[REG_RIP]);
	if (runtime(pc) ||
	    (!kaos_code(pc) && force != Force::Park && (g_area->header.flaws & kFlawNoPcTest) == 0)) {
		if (!runtime(pc) && sig != SIGTRAP) {
			__atomic_fetch_add(&s->declined, 1, __ATOMIC_RELAXED);
		}
		if (force != Force::No) {
			flags |= kTrapFlag;
		}
		return; // in malloc, a sanitizer, the C library; or at the slot
	}
	flags &= ~kTrapFlag;
	set_state(s, SlotState::Claimed, __ATOMIC_RELAXED);
	stop(s, Entry::Tick, uc);
}
KAOS_RT void take_signal(int sig, void (*handler)(int, siginfo_t*, void*), u64 flags,
                         KernelAction* old)
{
	KernelAction a{};
	a.handler = handler;
	a.flags = flags | SA_SIGINFO | SA_RESTART | 0x04000000; // SA_RESTORER
	a.restorer = kaos_rt_restorer;
	a.mask = u64{1} << u32{SIGUSR2 - 1};
	(void)raw(__NR_rt_sigaction, u64(sig), at(&a), at(old), 8);
}

// ---- The agent (§4.4, §7) ----------------------------------------------------------------------

constexpr u64 kUsable = kWindowEnd - kWindowBase; // what the kernel maps
constinit u32 g_maps = 0;                         // since the last flush of everything

KAOS_RT long close_off(u64 va, u64 bytes)
{
	return raw(__NR_mmap, va, bytes, PROT_NONE,
	           MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, u64(-1), 0);
}
KAOS_RT long map_once(const Request& q)
{
	const u32 most = g_area->header.max_maps;
	if (most != 0 && g_maps >= most) {
		return -ENOMEM;
	}
	g_maps++;
	return raw(__NR_mmap, q.va, q.bytes, q.prot, MAP_SHARED | MAP_FIXED, u64(g_ram), q.ram_offset);
}
KAOS_RT std::int32_t map(const Request& q)
{
	long r = map_once(q);
	bool flushed = false;
	if (r == -ENOMEM && (g_area->header.flaws & kFlawNoFlushOnFull) == 0) {
		(void)close_off(kWindowBase, kUsable); // a cache: nothing is lost
		g_maps = 0;
		flushed = true;
		r = map_once(q);
	}
	return r < 0 ? std::int32_t(r) : (flushed ? 1 : 0);
}
KAOS_RT void* thread_main(void* arg)
{
	auto* s = static_cast<Slot*>(arg);
	take(s);
	run(reinterpret_cast<void (*)(u64, u64)>(s->start_pc), s->start_a0, s->start_a1);
	// The slot is the next thread's from here on.
	s->entry = Entry::Gone;
	set_state(s, SlotState::Kernel, __ATOMIC_RELEASE);
	return nullptr;
}
KAOS_RT std::int32_t make_thread(u32 slot)
{
	pthread_attr_t a;
	pthread_t t;
	pthread_attr_init(&a);
	pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
	pthread_attr_setstacksize(&a, std::size_t{2} << 20);
	const int r = pthread_create(&t, &a, thread_main, &g_area->slots[slot]);
	pthread_attr_destroy(&a);
	return -r;
}
KAOS_RT std::int32_t finish()
{
	if (__llvm_profile_write_file != nullptr) {
		(void)__llvm_profile_write_file();
	}
	return __lsan_do_recoverable_leak_check != nullptr && __lsan_do_recoverable_leak_check() != 0
	           ? 1
			   : 0;
}
KAOS_RT void* agent(void*)
{
	Request& q = g_area->request;
	for (u32 done = 0;;) {
		const u32 seq = __atomic_load_n(&q.seq, __ATOMIC_ACQUIRE);
		if (seq == done) {
			futex_wait(&q.seq, seq);
			continue;
		}
		const Op op = q.op;
		switch (op) {
		case Op::Map:
			q.result = map(q);
			break;
		case Op::Unmap:
			q.result = std::int32_t(close_off(q.va, q.bytes) < 0 ? -1 : 0);
			break;
		case Op::Thread:
			q.result = make_thread(q.slot);
			break;
		case Op::Finish:
			q.result = finish();
			break;
		case Op::Detach: // SysHost::enter's, whose process goes on
			(void)raw(__NR_munmap, kWindowBase, kWindowBytes);
			(void)raw(__NR_rt_sigaction, SIGSEGV, at(&g_old_segv), 0, 8);
			(void)raw(__NR_rt_sigaction, SIGUSR2, at(&g_old_usr2), 0, 8);
			(void)raw(__NR_rt_sigaction, SIGTRAP, at(&g_old_trap), 0, 8);
			q.result = 0;
			break;
		}
		done = seq;
		__atomic_store_n(&q.ack, seq, __ATOMIC_RELEASE);
		futex_wake(&q.ack);
		if (op == Op::Detach) {
			return nullptr;
		}
	}
}

} // namespace

KAOS_RT void die(const char* what)
{
	say("libsys-host: ");
	say(what);
	say("\n");
	(void)raw(__NR_exit_group, 127);
	__builtin_trap();
}

KAOS_RT void park_forever()
{
	for (;;) {
		(void)raw(__NR_pause);
	}
}

KAOS_RT const char* attach(Area* area, int ram_fd)
{
	const Header& h = area->header;
	if (h.magic != kMagic || h.version != kVersion || h.build != kBuild ||
	    h.window_base != kWindowBase || h.window_bytes != kWindowBytes) {
		return "the program and the test are of different builds";
	}
	g_area = area;
	g_ram = ram_fd;
	g_maps = 0;
	if (raw(__NR_mmap, kWindowBase, kWindowBytes, PROT_NONE,
	        MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE | MAP_NORESERVE, u64(-1), 0) < 0) {
		return "the window's addresses are taken";
	}
	for (const auto& [va, from] :
	     {Buffer{kSupportVa, h.support_at}, Buffer{kClockVa, h.clock_at}}) {
		if (raw(__NR_mmap, va, kPageBytes, PROT_READ, MAP_SHARED | MAP_FIXED, u64(ram_fd), from) <
		    0) {
			return "the support page cannot be mapped";
		}
	}
	g_edges = __tsan_acquire != nullptr;
	if (g_edges) {
		constexpr u64 kTables = (kKnown + kWatches) * sizeof(Known);
		// The C library's: it is where TSan expects a program's memory to be.
		if (g_keys == 0) {
			void* p = ::mmap(nullptr, kKeyBytes + kPageKeyBytes + kTables, PROT_READ | PROT_WRITE,
			                 MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
			if (p == MAP_FAILED) {
				return "no memory for TSan's edges";
			}
			g_keys = at(static_cast<char*>(p));
			g_known = reinterpret_cast<Known*>(g_keys + kKeyBytes + kPageKeyBytes);
			g_watches = g_known + kKnown;
		} else { // another domain: its handles are other handles
			(void)raw(__NR_madvise, at(g_known), kTables, MADV_DONTNEED);
			g_watch_count = 0;
		}
	}
	take_signal(SIGSEGV, on_segv, SA_ONSTACK, &g_old_segv);
	take_signal(SIGUSR2, on_tick, 0, &g_old_usr2);
	take_signal(SIGTRAP, on_tick, 0, &g_old_trap);
	u64 all = ~u64{0}, before = 0;
	(void)raw(__NR_rt_sigprocmask, SIG_SETMASK, at(&all), at(&before), 8);
	pthread_attr_t a;
	pthread_t t;
	pthread_attr_init(&a);
	pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
	const int r = pthread_create(&t, &a, agent, nullptr);
	pthread_attr_destroy(&a);
	(void)raw(__NR_rt_sigprocmask, SIG_SETMASK, at(&before), 0, 8);
	return r != 0 ? "no agent" : nullptr;
}

KAOS_RT void take(Slot* s)
{
	const u64 none = 0;
	__atomic_store_n(&s->tid, u32(raw(__NR_gettid)), __ATOMIC_RELEASE);
	futex_wake(&s->tid);
	wait_user(s);
	t_slot = s;
	t_tp = s->start_tp;
	(void)raw(__NR_rt_sigprocmask, SIG_SETMASK, at(&none), 0, 8);
	if (g_edges) {
		if (g_area->header.parent == 0) {
			__tsan_acquire(s);
		}
		acquire(kStarted, s->koid);
	}
}

KAOS_RT void run(void (*fn)(u64, u64), u64 a0, u64 a1)
{
	kaos_rt_call(fn, a0, a1, &t_save);
	t_slot = nullptr;
	t_save = 0;
}

} // namespace kaos::syshost::rt

using namespace kaos::syshost;

extern "C" KAOS_RT kaos_sysret kaos_host_call(uint64_t num, uint64_t a0, uint64_t a1, uint64_t a2,
                                              uint64_t a3, uint64_t a4, uint64_t a5)
{
	Slot* s = rt::t_slot;
	if (s == nullptr) {
		rt::die("a KaOS system call on a thread that is the host's");
	}
	const u64 a[6] = {a0, a1, a2, a3, a4, a5};
	if (rt::g_edges) {
		rt::edges_before(s, num, a);
	}
	const kaos_sysret r =
	    rt::enter_kernel(s, num, a, reinterpret_cast<u64>(__builtin_return_address(0)),
		                 reinterpret_cast<u64>(__builtin_frame_address(0)) + 16);
	if (__asan_region_is_poisoned != nullptr) {
		rt::check_buffer(num, a, r);
	}
	if (rt::g_edges) {
		rt::edges_after(s, num, a, r);
	}
	return r;
}

namespace kaos::syshost::rt {
namespace {
KAOS_RT u64 mmio(u64 at, u32 size, u64 value, u64 write)
{
	Slot* const s = t_slot;
	if (s == nullptr) {
		die("a register access on a thread that is the host's");
	}
	for (;;) {
		const u64 a[6] = {at, size, value, write, 0, 0};
		const kaos_sysret r =
		    enter_kernel(s, kCallMmio, a, reinterpret_cast<u64>(__builtin_return_address(0)),
			             reinterpret_cast<u64>(__builtin_frame_address(0)) + 16);
		if (r.status == 0) {
			return r.r1;
		}
		// What RV64 does there: the kernel sees the fault.
		if (write != 0) {
			*reinterpret_cast<volatile u8*>(at) = u8(value);
		} else {
			(void)*reinterpret_cast<volatile u8*>(at);
		}
	}
}
} // namespace

KAOS_RT u64 host_io(HostIo op, u64 file, u64 at, u64 memory, u64 bytes)
{
	Slot* const s = t_slot;
	if (s == nullptr) {
		die("host I/O on a thread that is the host's");
	}
	const u64 a[6] = {u64(op), file, at, memory, bytes, 0};
	return enter_kernel(s, kCallHostIo, a, reinterpret_cast<u64>(__builtin_return_address(0)),
	                    reinterpret_cast<u64>(__builtin_frame_address(0)) + 16)
	    .r1;
}

} // namespace kaos::syshost::rt

extern "C" KAOS_RT uint64_t kaos_host_mmio_read(uint64_t at, uint32_t size)
{
	return rt::mmio(at, size, 0, 0);
}
extern "C" KAOS_RT void kaos_host_mmio_write(uint64_t at, uint32_t size, uint64_t value)
{
	(void)rt::mmio(at, size, value, 1);
}

extern "C" KAOS_RT uint64_t kaos_host_ticks()
{
	const auto* c = reinterpret_cast<const ClockPage*>(kClockVa);
	const u64 warp = __atomic_load_n(&c->warp_ns, __ATOMIC_ACQUIRE);
	// NOLINTNEXTLINE(clang-analyzer-optin.core.FixedAddressDereference): the clock's page
	if (c->manual != 0) {
		return warp / kTickNs;
	}
	timespec now{};
	(void)clock_gettime(CLOCK_MONOTONIC, &now); // the vDSO's: no lock
	return (u64(now.tv_sec) * 1'000'000'000 + u64(now.tv_nsec) - c->start_ns + warp) / kTickNs;
}

extern "C" KAOS_RT uint64_t kaos_host_thread_pointer()
{
	return rt::t_tp;
}
