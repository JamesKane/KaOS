// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Capabilities as messages, messengers and refs hold them (LLD-04.1 §4.4): counted, not copied. The
// last to let go closes the handle.
#pragma once

#include <SupportDefs.h>
#include <atomic>
#include <kaos/abi/types.h>
#include <new>
#include <utility>
#include <vector>

namespace BPrivate {

class Counted
{
  public:
	Counted() = default;
	Counted(const Counted&) = delete;
	Counted& operator=(const Counted&) = delete;

	void hold() const { count_.fetch_add(1, std::memory_order_relaxed); }
	void let_go() const
	{
		if (count_.fetch_sub(1, std::memory_order_acq_rel) == 1) {
			delete this;
		}
	}
	// For tables that do not count: false if the last one has let go already.
	bool hold_if_alive() const
	{
		uint32 n = count_.load(std::memory_order_relaxed);
		while (n != 0) {
			if (count_.compare_exchange_weak(n, n + 1, std::memory_order_relaxed)) {
				return true;
			}
		}
		return false;
	}
	bool alone() const { return count_.load(std::memory_order_acquire) == 1; }

  protected:
	virtual ~Counted();

  private:
	mutable std::atomic<uint32> count_{1};
};

template <class T> class Ref
{
  public:
	constexpr Ref() = default;
	static Ref adopt(T* object) // whose first count is this one's
	{
		Ref r;
		r.object_ = object;
		return r;
	}
	static Ref share(T* object)
	{
		if (object != nullptr) {
			object->hold();
		}
		return adopt(object);
	}
	Ref(const Ref& other) : Ref(share(other.object_)) {}
	Ref(Ref&& other) noexcept : object_(std::exchange(other.object_, nullptr)) {}
	template <class U> Ref(Ref<U> other) : object_(other.leave()) {}
	~Ref()
	{
		if (object_ != nullptr) {
			object_->let_go();
		}
	}
	Ref& operator=(Ref other) noexcept
	{
		std::swap(object_, other.object_);
		return *this;
	}

	T* get() const { return object_; }
	T* leave() { return std::exchange(object_, nullptr); }
	T* operator->() const { return object_; }
	T& operator*() const { return *object_; }
	explicit operator bool() const { return object_ != nullptr; }

  private:
	T* object_ = nullptr;
};

// What stands for an item with a capability: a handle, or a target in this team.
class Cap : public Counted
{
  public:
	~Cap() override;
	// The handle to send, or none; `made` says that it is the caller's to close.
	virtual status_t handle_to_send(kaos_handle_t& handle, bool& made) const = 0;
	// The handle that it is, or 0.
	virtual kaos_handle_t handle() const { return 0; }
};

// The kernel's calls, which the host's tests have their own of.
status_t copy_handle(kaos_handle_t handle, kaos_handle_t& copy);
void close_handle(kaos_handle_t handle);

class SharedHandle final : public Cap
{
  public:
	// The handle is now this one's. `among`: a count that goes down when it is closed or taken.
	explicit SharedHandle(kaos_handle_t handle, std::atomic<uint32>* among = nullptr)
	    : handle_(handle), among_(among)
	{
	}
	~SharedHandle() override;
	status_t handle_to_send(kaos_handle_t& handle, bool& made) const override
	{
		handle = handle_;
		made = false;
		return handle_ == 0 ? B_BAD_VALUE : B_OK;
	}
	kaos_handle_t handle() const override { return handle_; }
	kaos_handle_t take();

  private:
	kaos_handle_t handle_;
	std::atomic<uint32>* among_;
};

// What came with a message, in its order.
class CapSet final : public Counted
{
  public:
	~CapSet() override;
	std::vector<Ref<Cap>> caps;
};

} // namespace BPrivate
