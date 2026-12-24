// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// libbe's messages on KaOS (LLD-04.1 §8): flat.golden on RV64, message.handles with the kernel's
// handles, archive.own_class with nothing but the compiler's own link line, archive.no_load.
#include "../../host/kits/golden.hpp"

#include <Archivable.h>
#include <Autolock.h>
#include <cerrno>
#include <cstdio>
#include <kaos/abi/calls.h>
#include <kaos/abi/rights.h>
#include <kaos/abi/status.h>
#include <kaos/abi/structs.h>
#include <kaos/abi/syscall.h>
#include <memory>

namespace {

int g_bad;

void check_at(bool ok, const char* what, int line)
{
	if (!ok) {
		__atomic_fetch_add(&g_bad, 1, __ATOMIC_RELAXED);
		std::printf("bemessage: wrong: %s (line %d)\n", what, line);
	}
}
#define CHECK(x) check_at((x), #x, __LINE__)

// The object behind a handle, or 0.
uint64 object(uint64 handle)
{
	kaos_cap_info info{};
	const kaos_sysret r =
	    kaos_syscall(KAOS_SYS_CAP_INFO, handle, reinterpret_cast<uint64_t>(&info), 0, 0, 0, 0);
	return r.status == KAOS_OK ? info.koid : 0;
}
void close(uint64 handle)
{
	(void)kaos_syscall(KAOS_SYS_CAP_CLOSE, handle, 0, 0, 0, 0, 0);
}

void handles()
{
	const uint64 mine = kaos_syscall(KAOS_SYS_MEM_CREATE, 1, 0, 0, 0, 0, 0).r1;
	const uint64 koid = object(mine);
	uint64 taken = 0;
	uint64 left = 0;
	{
		BMessage m('hand');
		CHECK(koid != 0 && m.AddHandle("h", mine) == B_OK && m.AddHandle("h", mine) == B_OK);
		CHECK(m.FindHandle("h", 1, &left) == B_OK && left != mine && object(left) == koid);
		CHECK(m.TakeHandle("h", &taken) == B_OK);
		const uint64 fixed =
		    kaos_syscall(KAOS_SYS_CAP_COPY, mine, KAOS_RIGHT_INSPECT, 0, 0, 0, 0).r1;
		CHECK(object(fixed) == koid && m.AddHandle("fixed", fixed) == B_PERMISSION_DENIED);
		CHECK(m.AddHandle("none", 12345) == B_BAD_VALUE);
		close(fixed);
	}
	check_at(object(taken) == koid, "a handle that was taken is closed", __LINE__);
	check_at(object(left) == 0, "a message left its handle open", __LINE__);
	CHECK(object(mine) == koid);
	close(taken);
	close(mine);
}

} // namespace

// The unnamed namespace would not do: no other image can see its names.
namespace own {

class Shape : public BArchivable
{
  public:
	explicit Shape(const char* label) : label_(label) {}
	explicit Shape(BMessage* from) : BArchivable(from), label_(from->GetString("label", "")) {}
	status_t Archive(BMessage* into, bool deep = true) const override;
	static BArchivable* Instantiate(BMessage* from);
	const BString& label() const { return label_; }

  private:
	BString label_;
};
status_t Shape::Archive(BMessage* into, bool deep) const
{
	const status_t status = BArchivable::Archive(into, deep);
	return status != B_OK ? status : into->AddString("label", label_);
}
BArchivable* Shape::Instantiate(BMessage* from)
{
	return validate_instantiation(from, "own::Shape") ? new Shape(from) : nullptr;
}

} // namespace own

namespace {

void archives()
{
	BMessage archive;
	CHECK(own::Shape("OK").Archive(&archive) == B_OK);
	const std::unique_ptr<BArchivable> back(instantiate_object(&archive));
	const auto* const shape = dynamic_cast<const own::Shape*>(back.get());
	check_at(shape != nullptr && shape->label() == "OK", "the program's own class is not found",
	         __LINE__);
	image_id id = 0;
	CHECK(archive.ReplaceString("class", "Missing") == B_OK &&
	      archive.AddString("add_on", "application/x-vnd.evil") == B_OK);
	CHECK(instantiate_object(&archive) == nullptr && errno == B_NAME_NOT_FOUND);
	CHECK(instantiate_object(&archive, &id) == nullptr && id == B_LAUNCH_FAILED_APP_NOT_FOUND);
	CHECK(archive.ReplaceString("class", "/system/lib/libbe.so.1") == B_OK &&
	      instantiate_object(&archive) == nullptr && errno == B_BAD_VALUE);
}

BLocker g_lock("both");
int32 g_sum;

void locker()
{
	const auto work = [](void*) -> status_t {
		for (int i = 0; i < 20'000; i++) {
			const BAutolock hold(g_lock);
			g_sum = g_sum + 1;
		}
		return B_OK;
	};
	thread_id t[2];
	for (thread_id& i : t) {
		i = spawn_thread(work, "locker", B_NORMAL_PRIORITY, nullptr);
		CHECK(resume_thread(i) == B_OK);
	}
	for (const thread_id i : t) {
		status_t s = B_ERROR;
		CHECK(wait_for_thread(i, &s) == B_OK && s == B_OK);
	}
	CHECK(g_sum == 40'000 && g_lock.CountLockRequests() == 0);
}

} // namespace

int main()
{
	g_bad += kaos::golden::check_golden();
	handles();
	archives();
	locker();
	std::printf("bemessage: selftest=%s\n", g_bad == 0 ? "ok" : "FAIL");
	return g_bad == 0 ? 0 : 1;
}
