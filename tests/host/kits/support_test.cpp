// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BLocker (LLD-04.4 §8, sync.locker) and archives (LLD-04.1 §8) on the host.
#include <Archivable.h>
#include <Autolock.h>
#include <atomic>
#include <cerrno>
#include <kaos/ktest/ktest.hpp>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace BPrivate {
status_t copy_handle(uint64, uint64&)
{
	return B_NOT_SUPPORTED;
}
void close_handle(uint64)
{
}
} // namespace BPrivate

KTEST_CASE(locker, rules)
{
	BLocker lock("a name");
	CHECK(lock.CountLocks() == 0 && lock.CountLockRequests() == 0 && !lock.IsLocked());
	CHECK(lock.Lock() && lock.Lock() && lock.LockWithTimeout(0) == B_OK && lock.CountLocks() == 3);
	CHECK(lock.IsLocked() && lock.LockingThread() == find_thread(nullptr));
	std::thread([&] {
		CHECK(lock.LockWithTimeout(0) == B_WOULD_BLOCK &&
		      lock.LockWithTimeout(2000) == B_TIMED_OUT);
		CHECK(!lock.IsLocked() && !lock.try_lock() && lock.CountLockRequests() == 1);
	}).join();
	lock.Unlock();
	lock.Unlock();
	CHECK(lock.IsLocked());
	lock.Unlock();
	CHECK(!lock.IsLocked() && lock.LockingThread() == 0 && lock.CountLockRequests() == 0);
	lock.Unlock(); // once too often changes nothing
	{
		BAutolock hold(lock);
		CHECK(hold.IsLocked() && lock.CountLocks() == 1);
		std::thread([&] { lock.Unlock(); }).join(); // as the BeBook allows
		CHECK(!lock.IsLocked());
	}
	CHECK(lock.Lock());
	lock.Unlock();
	const std::scoped_lock hold(lock);
	CHECK(lock.IsLocked() && std::string_view(lock.Name()) == "a name");
}

uint64_t host_system_calls();

KTEST_CASE(locker, alone)
{
	BLocker lock;
	const uint64_t before = host_system_calls();
	for (int i = 0; i < 1'000'000; i++) {
		(void)lock.Lock();
		lock.Unlock();
	}
	CHECK_MSG(host_system_calls() == before, "a locker that nobody wants makes system calls");
}

KTEST_CASE(locker, crowd)
{
	BLocker lock;
	uint64 shared = 0;
	std::vector<std::thread> threads;
	threads.reserve(4);
	for (int i = 0; i < 4; i++) {
		threads.emplace_back([&] {
			for (int n = 0; n < 20'000; n++) {
				while (lock.LockWithTimeout(n % 7 == 0 ? 5 : B_INFINITE_TIMEOUT) != B_OK) {
				}
				const BAutolock again(lock);
				shared++;
				lock.Unlock();
			}
		});
	}
	for (std::thread& t : threads) {
		t.join();
	}
	CHECK(shared == 80'000 && lock.CountLockRequests() == 0);
}

// Who waits for a lock that is deleted wakes up, and has not got it.
KTEST_CASE(locker, deleted)
{
	auto lock = std::make_unique<BLocker>("short");
	CHECK(lock->Lock());
	std::atomic<int> refused{};
	std::vector<std::thread> threads;
	threads.reserve(3);
	for (int i = 0; i < 3; i++) {
		threads.emplace_back([&, l = lock.get()] { refused += l->Lock() ? 0 : 1; });
	}
	while (lock->CountLockRequests() != 4) {
		std::this_thread::yield();
	}
	lock.reset();
	for (std::thread& t : threads) {
		t.join();
	}
	CHECK(refused == 3);
}

namespace shapes {

class B_PUBLIC Shape : public BArchivable
{
  public:
	explicit Shape(int32 sides) : sides_(sides) {}
	explicit Shape(BMessage* from) : BArchivable(from), sides_(from->GetInt32("sides", 0)) {}
	~Shape() override;
	status_t Archive(BMessage* into, bool deep = true) const override
	{
		const status_t status = BArchivable::Archive(into, deep);
		return status != B_OK ? status : into->AddInt32("sides", sides_);
	}
	static BArchivable* Instantiate(BMessage* from);
	int32 sides() const { return sides_; }

  private:
	int32 sides_;
};
Shape::~Shape() = default;
BArchivable* Shape::Instantiate(BMessage* from)
{
	return validate_instantiation(from, "shapes::Shape") ? new Shape(from) : nullptr;
}

template <class T> class Of : public BArchivable
{
};

} // namespace shapes

KTEST_CASE(archive, own_class)
{
	const shapes::Shape square(4);
	BMessage archive;
	CHECK(square.Archive(&archive) == B_OK &&
	      archive.GetString("class") == BString("shapes::Shape"));
	const std::unique_ptr<BArchivable> back(instantiate_object(&archive));
	const auto* const shape = dynamic_cast<const shapes::Shape*>(back.get());
	REQUIRE(shape != nullptr);
	CHECK(shape->sides() == 4);
	CHECK(find_instantiation_func(&archive) != nullptr);
	CHECK(shapes::Of<int>().Archive(&archive) == B_BAD_TYPE);
	archive.what = 0;
	CHECK(archive.ReplaceString("class", "shapes::Square") == B_OK);
	CHECK(!validate_instantiation(&archive, "shapes::Shape") && errno == B_MISMATCHED_VALUES);
}

// Nothing in a message makes the program do more than look a name up.
KTEST_CASE(archive, no_load)
{
	const auto answer = [](const char* name, bool add_on, image_id* id) {
		BMessage archive;
		(void)archive.AddString("class", name);
		if (add_on) {
			(void)archive.AddString("add_on", "application/x-vnd.evil");
		}
		errno = 0;
		return instantiate_object(&archive, id) != nullptr ? B_OK : errno;
	};
	image_id id = 0;
	CHECK(answer("BNothing", true, nullptr) == B_NAME_NOT_FOUND);
	CHECK(answer("BNothing", true, &id) == B_LAUNCH_FAILED_APP_NOT_FOUND &&
	      id == B_LAUNCH_FAILED_APP_NOT_FOUND);
	CHECK(answer("BNothing", false, &id) == B_NAME_NOT_FOUND);
	for (const char* const name :
	     {"", "::", "a::", "::a", "a b", "a-b", "1a", "Of<int>", "a:b", "/lib/x", "é"}) {
		CHECK(answer(name, false, nullptr) == B_BAD_VALUE);
	}
	BMessage empty;
	CHECK(instantiate_object(&empty) == nullptr && errno == B_BAD_VALUE);
	CHECK(instantiate_object(nullptr, &id) == nullptr && id == B_BAD_VALUE);
}
