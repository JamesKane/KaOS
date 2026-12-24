// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Queues, sources, the looper's lock and core, and the tables that lead to them (LLD-04.3 §3.1,
// §4.3, §4.4, §4.6).
#include "core.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <unordered_map>

namespace BPrivate {

// ---- The queue ----------------------------------------------------------------------------------

namespace {

BMessage*& next_of(const BMessage& message)
{
	// A queued message has data: append() sees to it.
	return const_cast<MessageData*>(MessageAccess::data(message))->next;
}

} // namespace

namespace {

constexpr uint64 kQueuedBytes = uint64{16} << 20; // LLD-04.2 §4.6
#ifdef KAOS_BE_FLAW_ANY_BYTES
constexpr bool kCountsBytes = false;
#else
constexpr bool kCountsBytes = true;
#endif

} // namespace

bool Queue::room() const
{
	return __atomic_load_n(&remote, __ATOMIC_RELAXED) < capacity &&
	       (!kCountsBytes || __atomic_load_n(&remote_bytes, __ATOMIC_RELAXED) < kQueuedBytes);
}
status_t Queue::append(BMessage* message, bool taken)
{
	MessageData*& data = MessageAccess::data(*message);
	if (data == nullptr) {
		data = new (std::nothrow) MessageData;
		if (data == nullptr) {
			return B_NO_MEMORY;
		}
	}
	const Delivered* const d = delivery_of(*message);
	const bool counts = d != nullptr && (d->counted || kLooperFlaws.local_bound);
	uint32 passed = 0;
	bool wake = false;
	{
		const std::scoped_lock hold(lock);
		if (closed_) {
			return B_BAD_PORT_ID;
		}
		if (counts && !taken && !room()) {
			return B_WOULD_BLOCK;
		}
		if (d != nullptr && d->tag) {
			d->tag->queued.store(!kLooperFlaws.untagged, std::memory_order_relaxed);
		}
		data->next = nullptr;
		(tail_ == nullptr ? head_ : next_of(*tail_)) = message;
		tail_ = message;
		count++;
		if (counts) { // room() looks without the lock
			__atomic_store_n(&remote, remote + 1, __ATOMIC_RELAXED);
			__atomic_store_n(&remote_bytes, remote_bytes + d->bytes, __ATOMIC_RELAXED);
		}
		if (kDebug && capacity != 0 && count > capacity && count >= 2 * told_) {
			passed = told_ = count;
		}
		wake = wakes<KitWorld>(asleep);
	}
	if (wake) {
		signal_raise(signal, kLocalBit);
	}
	if (passed != 0) {
		char text[160];
		(void)std::snprintf(text, sizeof text, "looper '%s': %u messages wait in its queue", name,
		                    unsigned(passed));
		report(text);
	}
	return B_OK;
}

void Queue::unlink(BMessage* before, BMessage* message)
{
	BMessage* const next = std::exchange(next_of(*message), nullptr);
	(before == nullptr ? head_ : next_of(*before)) = next;
	if (tail_ == message) {
		tail_ = before;
	}
	count--;
	if (const Delivered* const d = delivery_of(*message)) {
		if (d->counted || kLooperFlaws.local_bound) {
			__atomic_store_n(&remote, remote - 1, __ATOMIC_RELAXED);
			__atomic_store_n(&remote_bytes, remote_bytes - d->bytes, __ATOMIC_RELAXED);
		}
		if (d->tag) {
			d->tag->queued.store(false, std::memory_order_relaxed);
		}
	}
	if (count == 0) {
		told_ = 0;
	}
}
BMessage* Queue::take()
{
	const std::scoped_lock hold(lock);
	BMessage* const first = head_;
	if (first != nullptr) {
		unlink(nullptr, first);
	}
	return first;
}
bool Queue::remove(BMessage* message)
{
	const std::scoped_lock hold(lock);
	BMessage* before = nullptr;
	for (BMessage* m = head_; m != nullptr; before = m, m = next_of(*m)) {
		if (m == message) {
			unlink(before, m);
			if (const Delivered* const d = delivery_of(*m); d != nullptr && d->debt != nullptr) {
				d->debt->let_out();
			}
			return true;
		}
	}
	return false;
}
BMessage* Queue::at(int32 index) const
{
	const std::scoped_lock hold(lock);
	BMessage* m = index < 0 ? nullptr : head_;
	while (m != nullptr && index-- > 0) {
		m = next_of(*m);
	}
	return m;
}
BMessage* Queue::find(uint32 what, int32 index) const
{
	const std::scoped_lock hold(lock);
	BMessage* m = index < 0 ? nullptr : head_;
	while (m != nullptr && (m->what != what || index-- > 0)) {
		m = next_of(*m);
	}
	return m;
}
void Queue::close()
{
	const std::scoped_lock hold(lock);
	closed_ = true;
}
void Queue::clear()
{
	while (BMessage* const m = take()) {
		delete m;
	}
}

// ---- Sources ------------------------------------------------------------------------------------

Source::~Source() = default;

#ifdef KAOS_BE_COUNTS
std::atomic<uint64> g_sources_looked;
#define KAOS_BE_LOOKED() (void)g_sources_looked.fetch_add(1, std::memory_order_relaxed)
#else
#define KAOS_BE_LOOKED() (void)0
#endif

void Sources::add(std::unique_ptr<Source> source)
{
	if (source->bit == Source::kNoBit) {
		source->bit = uint8(given_++ % kSourceBits);
	}
	source->active = true;
	active_.push_back(source.get());
	by_bit_[source->bit].push_back(source.get());
	all_.push_back(std::move(source));
}
void Sources::deactivate(size_t at)
{
	active_[at]->active = false;
	active_.erase(active_.begin() + ptrdiff_t(at));
	if (next_ > at) {
		next_--;
	}
}
void Sources::remove(Source* source)
{
	if (source->active) {
		deactivate(size_t(std::ranges::find(active_, source) - active_.begin()));
	}
	std::erase(by_bit_[source->bit], source);
	source->close();
	std::erase_if(all_, [&](const auto& s) { return s.get() == source; });
}
bool Sources::take_one_back(bigtime_t before)
{
	const auto quiet = [](const auto& s) { return s->quiet_since(); };
	const auto first = std::ranges::min_element(all_, {}, quiet);
	if (first == all_.end() || (*first)->quiet_since() >= before || !(*first)->take_back()) {
		return false;
	}
	remove(first->get());
	return true;
}
void Sources::gone(Source* source)
{
	const bool known = std::ranges::any_of(all_, [&](const auto& s) { return s.get() == source; });
	if (known && !source->active) { // take() finds the end behind the last message
		source->active = true;
		active_.push_back(source);
	}
}
void Sources::rang(uint64 bits)
{
	for (uint32 b = 0; b < kSourceBits; b++) {
		if ((bits >> b & 1) == 0) {
			continue;
		}
		for (Source* const s : by_bit_[b]) {
			if (!s->active) {
				s->disarm();
				s->active = true;
				active_.push_back(s);
			}
		}
	}
}
void Sources::take_one(BMessage*& message)
{
	message = nullptr;
	next_ = next_ < active_.size() ? next_ : 0;
	Source* const s = active_[next_];
	KAOS_BE_LOOKED();
	switch (s->take(message)) {
	case Source::Got::message:
		next_++;
		break;
	case Source::Got::empty:
		if (s->arm()) {
			deactivate(next_);
		} else {
			next_++;
		}
		break;
	case Source::Got::closed:
		remove(s);
		break;
	}
}
void Sources::arm_again()
{
	for (const auto& s : all_) {
		KAOS_BE_LOOKED();
		(void)s->arm();
	}
}
void Sources::close_all()
{
	while (!all_.empty()) {
		remove(all_.back().get());
	}
}

status_t looper_add_source(LooperCore& core, std::unique_ptr<Source> source)
{
	const std::scoped_lock hold(core.queue.lock);
	if (core.looper.load(std::memory_order_acquire) == nullptr) {
		return B_BAD_PORT_ID;
	}
	core.new_sources.push_back(std::move(source));
	signal_raise(core.signal, kControlBit);
	return B_OK;
}
void looper_source_gone(LooperCore& core, Source* source)
{
	const std::scoped_lock hold(core.queue.lock);
	core.gone_sources.push_back(source);
	signal_raise(core.signal, kControlBit);
}

// ---- The lock -----------------------------------------------------------------------------------

bool FairLock::try_lock()
{
	return benaphore_lock_etc(&state, B_RELATIVE_TIMEOUT, 0) == B_OK;
}
bool FairLock::lock(Deadline deadline, bigtime_t timeout)
{
	__atomic_fetch_add(&waiters, 1, __ATOMIC_SEQ_CST);
	const bool got = deadline == kForEver
	                     ? benaphore_lock_etc(&state, 0, 0) == B_OK
	                     : benaphore_lock_etc(&state, B_RELATIVE_TIMEOUT, timeout) == B_OK;
	__atomic_fetch_sub(&waiters, 1, __ATOMIC_SEQ_CST);
	if (got) {
		__atomic_fetch_add(&passed, 1, __ATOMIC_SEQ_CST);
		if (__atomic_load_n(&looper_waits, __ATOMIC_SEQ_CST) != 0) {
			word_wake_all(&passed);
		}
	}
	return got;
}

namespace {

std::atomic<uint64> g_serial = 1;

} // namespace

LooperCore::LooperCore(BLooper* of, const char* name_, int32 capacity)
    : serial(g_serial.fetch_add(1, std::memory_order_relaxed)), looper(of), signal(signal_create())
{
	(void)strlcpy(name, name_ == nullptr ? "" : name_, sizeof name);
	queue.capacity = uint32(std::max(capacity, 1));
	queue.signal = signal;
	queue.name = name;
}
LooperCore::~LooperCore()
{
	if (signal != 0) {
		close_handle(signal);
	}
}

bool LooperCore::locked_by_me() const
{
	return __atomic_load_n(&wait.owner, __ATOMIC_RELAXED) == uint64(find_thread(nullptr));
}
status_t LooperCore::lock(bigtime_t timeout, const void* caller)
{
	if (locked_by_me()) {
		nesting++;
		return B_OK;
	}
	atomic_add(&requests, 1);
	if (!fair.try_lock()) {
		const Deadline deadline = deadline_in(timeout);
		bool got = false;
		if (deadline != kNotAtAll) {
			const Waiting record(WaitKind::lock, *this, deadline == kForEver);
			got = fair.lock(deadline, timeout);
		}
		if (!got) {
			atomic_add(&requests, -1);
			return deadline == kNotAtAll ? B_WOULD_BLOCK : B_TIMED_OUT;
		}
	}
	if (looper.load(std::memory_order_acquire) == nullptr) {
		fair.unlock(); // the next one that waits finds the same
		atomic_add(&requests, -1);
		return B_BAD_VALUE;
	}
	nesting = 1;
	__atomic_store_n(&wait.owner, uint64(find_thread(nullptr)), __ATOMIC_RELEASE);
	if (kDebug) {
		order_locked(*this, timeout == B_INFINITE_TIMEOUT, caller);
	}
	return B_OK;
}
void LooperCore::unlock()
{
	if (!locked_by_me()) {
		stop("BLooper::Unlock() by a thread that has not locked it");
		return;
	}
	if (--nesting == 0) {
		(void)unlock_fully();
	}
}
int32 LooperCore::unlock_fully()
{
	const int32 times = std::exchange(nesting, 0);
	if (kDebug) {
		order_unlocked(*this);
	}
	__atomic_store_n(&wait.owner, 0, __ATOMIC_RELEASE);
	atomic_add(&requests, -1);
	fair.unlock();
	return times;
}
status_t LooperCore::post(std::unique_ptr<BMessage> message)
{
	const status_t status = queue.append(message.get());
	if (status == B_OK) {
		[[maybe_unused]] const BMessage* const queued = message.release();
	}
	return status;
}

// ---- The tables ---------------------------------------------------------------------------------

namespace {

constexpr size_t kParts = 64;

struct Token {
	BHandler* handler = nullptr;
	Ref<LooperCore> core;
};
template <class Key, class Value> struct Table {
	struct Part {
		benaphore lock = BENAPHORE_INITIALIZER;
		std::unordered_map<Key, Value> of;
	};
	std::array<Part, kParts> parts;
};
// Never destroyed: threads may run to the end of the team.
Table<const BLooper*, Ref<LooperCore>>& loopers()
{
	static auto* const table = new Table<const BLooper*, Ref<LooperCore>>;
	return *table;
}
Table<uint32, Token>& tokens()
{
	static auto* const table = new Table<uint32, Token>;
	return *table;
}
auto& part(const BLooper* looper)
{
	return loopers()
	    .parts[(reinterpret_cast<uintptr_t>(looper) >> 4) * 0x9E37'79B9'7F4A'7C15 >> 58];
}
auto& part(uint32 token)
{
	return tokens().parts[token % kParts];
}
std::atomic<uint32> g_token = 1;

template <class F> void each_looper(F&& f)
{
	for (auto& p : loopers().parts) {
		const BenaphoreGuard hold(p.lock);
		for (auto& [looper, core] : p.of) {
			f(const_cast<BLooper*>(looper), *core);
		}
	}
}

} // namespace

Ref<LooperCore> core_of(const BLooper* looper)
{
	auto& p = part(looper);
	const BenaphoreGuard hold(p.lock);
	const auto found = p.of.find(looper);
	return found == p.of.end() ? Ref<LooperCore>() : found->second;
}
void enlist(LooperCore& core)
{
	const BLooper* const looper = core.looper.load(std::memory_order_relaxed);
	auto& p = part(looper);
	const BenaphoreGuard hold(p.lock);
	p.of[looper] = Ref<LooperCore>::share(&core);
}
void delist(BLooper* looper)
{
	auto& p = part(looper);
	Ref<LooperCore> last;
	const BenaphoreGuard hold(p.lock);
	if (const auto found = p.of.find(looper); found != p.of.end()) {
		last = std::move(found->second);
		p.of.erase(found);
	}
}
int32 count_loopers()
{
	int32 n = 0;
	each_looper([&](BLooper*, LooperCore&) { n++; });
	return n;
}
std::vector<Ref<LooperCore>> all_loopers()
{
	std::vector<Ref<LooperCore>> all;
	each_looper([&](BLooper*, LooperCore& core) { all.push_back(Ref<LooperCore>::share(&core)); });
	std::ranges::sort(all, {}, [](const Ref<LooperCore>& core) { return core->serial; });
	return all;
}
BLooper* looper_at(int32 index)
{
	std::vector<std::pair<uint64, BLooper*>> all;
	each_looper([&](BLooper* looper, LooperCore& core) { all.emplace_back(core.serial, looper); });
	std::ranges::sort(all);
	return index < 0 || size_t(index) >= all.size() ? nullptr : all[size_t(index)].second;
}
BLooper* looper_of(thread_id thread)
{
	BLooper* found = nullptr;
	each_looper([&](BLooper* looper, LooperCore& core) {
		if (__atomic_load_n(&core.wait.thread, __ATOMIC_ACQUIRE) == uint64(thread)) {
			found = looper;
		}
	});
	return found;
}

uint32 new_token(BHandler* handler)
{
	for (;;) {
		const uint32 token = g_token.fetch_add(1, std::memory_order_relaxed);
		if (token == 0 || token >= kPreferredToken) {
			continue;
		}
		auto& p = part(token);
		const BenaphoreGuard hold(p.lock);
		if (p.of.try_emplace(token, Token{.handler = handler, .core = {}}).second) {
			return token;
		}
	}
}
void set_token_looper(uint32 token, LooperCore* core)
{
	auto& p = part(token);
	Ref<LooperCore> old; // let go of outside
	const BenaphoreGuard hold(p.lock);
	if (const auto found = p.of.find(token); found != p.of.end()) {
		old = std::exchange(found->second.core, Ref<LooperCore>::share(core));
	}
}
void drop_token(uint32 token)
{
	auto& p = part(token);
	Ref<LooperCore> old;
	const BenaphoreGuard hold(p.lock);
	if (const auto found = p.of.find(token); found != p.of.end()) {
		old = std::move(found->second.core);
		p.of.erase(found);
	}
}
BHandler* handler_of(uint32 token, const LooperCore& core)
{
	auto& p = part(token);
	const BenaphoreGuard hold(p.lock);
	const auto found = p.of.find(token);
	return found == p.of.end() || found->second.core.get() != &core ? nullptr
	                                                                : found->second.handler;
}

} // namespace BPrivate
