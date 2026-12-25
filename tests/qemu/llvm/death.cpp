// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// How LLVM's tests see a function end the process: there is no fork(), so its end comes back here
// with a jump. It is compiled with LLVM's headers, unlike layer.cpp.
#include "src/__support/macros/config.h"
#include "test/UnitTest/ExecuteFunction.h"
#include "test/UnitTest/LibcTest.h"

#include <fcntl.h>
#include <setjmp.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>

namespace {

constexpr int kSignals[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGTRAP, SIGABRT};
constexpr int kExited = 1000; // and the code

sigjmp_buf g_back;
bool g_inside;

void died(int signal)
{
	siglongjmp(g_back, signal);
}

} // namespace

extern "C" {

[[noreturn]] void kaos_root_exit(int status)
{
	if (g_inside) {
		siglongjmp(g_back, kExited + (status & 0xff));
	}
	_exit(status);
}

[[noreturn]] void kaos_root_abort(void)
{
	(void)raise(SIGABRT);
	_exit(134);
}

} // extern "C"

namespace LIBC_NAMESPACE_DECL {
namespace testutils {

bool ProcessStatus::exited_normally()
{
	return platform_defined >= kExited;
}

int ProcessStatus::get_exit_code()
{
	return platform_defined - kExited;
}

int ProcessStatus::get_fatal_signal()
{
	return exited_normally() ? 0 : platform_defined;
}

ProcessStatus invoke_in_subprocess(FunctionCaller* function, int)
{
	struct sigaction before[sizeof kSignals / sizeof *kSignals], ours{};
	ours.sa_handler = died;
	for (size_t i = 0; i < sizeof kSignals / sizeof *kSignals; i++) {
		(void)sigaction(kSignals[i], &ours, &before[i]);
	}
	const int how = sigsetjmp(g_back, 1);
	if (how == 0) {
		g_inside = true;
		(*function)();
	}
	g_inside = false;
	for (size_t i = 0; i < sizeof kSignals / sizeof *kSignals; i++) {
		(void)sigaction(kSignals[i], &before[i], nullptr);
	}
	if (fcntl(STDERR_FILENO, F_GETFD) < 0) { // assert()'s test closes it, in what is no child here
		(void)dup2(STDOUT_FILENO, STDERR_FILENO);
	}
	delete function;
	return {how == 0 ? kExited : how};
}

const char* signal_as_string(int signal)
{
	return strsignal(signal);
}

} // namespace testutils
} // namespace LIBC_NAMESPACE_DECL

void run_tests(int argc, char** argv, char** envp)
{
	LIBC_NAMESPACE::testing::argc = argc;
	LIBC_NAMESPACE::testing::argv = argv;
	LIBC_NAMESPACE::testing::envp = envp;
	LIBC_NAMESPACE::testing::TestOptions options;
	options.PrintColor = false;
	(void)LIBC_NAMESPACE::testing::Test::runTests(options);
}
