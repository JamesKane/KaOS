// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// User threads on Crucible-Host (LLD-01.8 §4.5, §4.11): the host has no user mode, so a user
// thread is a script that says what the thread does each time the kernel returns to it. A script
// is bound to a kernel thread at the first resume at its entry pc.
#pragma once

#include "../rv64/trap.hpp"
#include "config.hpp"

#include <array>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

namespace kaos::crucible::host {

enum class UserAction : std::uint8_t {
	syscall,    // args: a7, a0-a5
	load,       // args: va, size (1, 2, 4 or 8); the value is a0 of the next next()'s frame
	store,      // args: va, value, size
	exec_fault, // args: va: an instruction fetch there
	compute,    // nothing but time: an interrupt may come before the next step
	exit_test,  // the script is over: the thread is left where the kernel last had it
};
struct UserStep {
	UserAction action = UserAction::exit_test;
	std::array<std::uint64_t, 8> args{};
	bool dirty_fp = false, dirty_vec = false; // the step also wrote FP or vector registers
};
constexpr UserStep user_call(std::uint64_t number, std::uint64_t a0 = 0, std::uint64_t a1 = 0,
                             std::uint64_t a2 = 0, std::uint64_t a3 = 0, std::uint64_t a4 = 0,
                             std::uint64_t a5 = 0)
{
	return {UserAction::syscall, {number, a0, a1, a2, a3, a4, a5}};
}

class UserThread
{
  public:
	UserThread() = default;
	UserThread(const UserThread&) = delete;
	UserThread& operator=(const UserThread&) = delete;
	virtual ~UserThread() = default;
	// The kernel resumed the thread with `frame`: what it does next.
	virtual UserStep next(const rv64::Frame& frame) = 0;
};

// A function as a script.
class LambdaThread final : public UserThread
{
  public:
	explicit LambdaThread(std::function<UserStep(const rv64::Frame&)> f) : f_(std::move(f)) {}
	UserStep next(const rv64::Frame& frame) override { return f_(frame); }

  private:
	std::function<UserStep(const rv64::Frame&)> f_;
};

// A fixed list of steps, each with the a0 the kernel must have answered by the step after it.
class ScriptedThread final : public UserThread
{
  public:
	struct Step {
		UserStep step;
		std::optional<std::uint64_t> want{}; // a0 afterwards; none: not checked
	};
	using Report = std::function<void(std::size_t step, std::uint64_t got, std::uint64_t want)>;
	explicit ScriptedThread(std::vector<Step> steps, Report mismatch = {})
	    : steps_(std::move(steps)), mismatch_(std::move(mismatch))
	{
	}
	UserStep next(const rv64::Frame& frame) override
	{
		if (at_ > 0 && at_ <= steps_.size()) {
			const std::optional<std::uint64_t> want = steps_[at_ - 1].want;
			const std::uint64_t got = frame.x[rv64::reg(10)];
			if (want && got != *want && mismatch_) {
				mismatch_(at_ - 1, got, *want);
			}
		}
		return at_ < steps_.size() ? steps_[at_++].step : (at_ = steps_.size() + 1, UserStep{});
	}
	bool finished() const { return at_ > steps_.size(); }

  private:
	std::vector<Step> steps_;
	Report mismatch_;
	std::size_t at_ = 0;
};

// §4.11: a host thread that acts as the user thread, for libsys-host. direct_syscall() hands the
// call to the thread's virtual core, whose driver enters the kernel with it, and waits until the
// kernel resumes the thread with the answer. Needs Mode::threaded, or another thread that drives.
class DirectThread final : public UserThread
{
  public:
	using Result = std::array<std::uint64_t, 5>; // a0-a4
	Result direct_syscall(const std::array<std::uint64_t, 7>& a7_a0_to_a5)
	{
		std::unique_lock l(mu_);
		idle_.wait(l, [&] { return !busy_; });
		busy_ = true;
		answered_ = false;
		request_ = a7_a0_to_a5;
		done_.wait(l, [&] { return answered_; });
		const Result r = result_;
		busy_ = false;
		idle_.notify_one();
		return r;
	}
	// No more calls: the script ends.
	void finish()
	{
		const std::scoped_lock l(mu_);
		over_ = true;
	}
	UserStep next(const rv64::Frame& frame) override
	{
		const std::scoped_lock l(mu_);
		if (in_kernel_) {
			in_kernel_ = false;
			for (unsigned i = 0; i < 5; i++) {
				result_[i] = frame.x[rv64::reg(10 + i)];
			}
			answered_ = true;
			done_.notify_one();
		}
		if (request_) {
			UserStep s{UserAction::syscall, {}};
			for (unsigned i = 0; i < 7; i++) {
				s.args[i] = (*request_)[i];
			}
			request_.reset();
			in_kernel_ = true;
			return s;
		}
		return {over_ ? UserAction::exit_test : UserAction::compute, {}};
	}

  private:
	std::mutex mu_;
	std::condition_variable idle_, done_;
	std::optional<std::array<std::uint64_t, 7>> request_;
	Result result_{};
	bool busy_ = false, answered_ = false, in_kernel_ = false, over_ = false;
};

} // namespace kaos::crucible::host
