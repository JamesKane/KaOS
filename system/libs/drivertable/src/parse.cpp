// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "order.hpp"

#include <kaos/devices/device.h>
#include <kaos/devices/provider.h>
#include <kaos/drivertable/drivertable.hpp>
#include <kaos/servicetable/words.hpp>

namespace kaos::drivertable {

using kstd::StrView;

namespace {

struct Word {
	StrView name;
	uint32_t value = 0;
};
constexpr Word kClasses[] = {{"block", KAOS_DEVICE_BLOCK},     {"network", KAOS_DEVICE_NETWORK},
                             {"serial", KAOS_DEVICE_SERIAL},   {"random", KAOS_DEVICE_RANDOM},
                             {"input", KAOS_DEVICE_INPUT},     {"audio", KAOS_DEVICE_AUDIO},
                             {"display", KAOS_DEVICE_DISPLAY}, {"gpio", KAOS_DEVICE_GPIO},
                             {"sensor", KAOS_DEVICE_SENSOR},   {"power", KAOS_DEVICE_POWER}};
constexpr Word kProvides[] = {
    {"clocks", 1U << KAOS_INPUT_CLOCK},   {"resets", 1U << KAOS_INPUT_RESET},
    {"domains", 1U << KAOS_INPUT_DOMAIN}, {"regulators", 1U << KAOS_INPUT_REGULATOR},
    {"pins", 1U << KAOS_INPUT_PINS},      {"gpio", 1U << KAOS_INPUT_GPIO},
    {"fields", 1U << KAOS_INPUT_FIELD},   {"i2c", 1U << KAOS_INPUT_I2C},
    {"time", KAOS_PROVIDES_TIME},         {"power-off", KAOS_PROVIDES_POWER_OFF},
    {"reset", KAOS_PROVIDES_RESET}};
constexpr Word kStops[] = {{"none", KAOS_DRIVER_STOP_NONE}, {"self", KAOS_DRIVER_STOP_SELF}};

enum Key : uint32_t {
	kImage,
	kMatch,
	kClass,
	kProvidesAt,
	kFamily,
	kDma,
	kRealtime,
	kStop,
	kSyscon,
	kIgnore,
	kAttach,
};
constexpr uint32_t kRepeats = 1U << kMatch | 1U << kClass | 1U << kSyscon | 1U << kIgnore;
constexpr Word kKeys[] = {{"image", kImage},         {"match", kMatch},   {"class", kClass},
                          {"provides", kProvidesAt}, {"family", kFamily}, {"dma", kDma},
                          {"realtime", kRealtime},   {"stop", kStop},     {"syscon", kSyscon},
                          {"ignore", kIgnore},       {"attach", kAttach}};
constexpr uint32_t kAttachDefault = 10, kAttachMax = 60;

template <uint32_t N> const Word* look(const Word (&words)[N], StrView name)
{
	for (const Word& w : words) {
		if (w.name == name) {
			return &w;
		}
	}
	return nullptr;
}

} // namespace

class Parser
{
  public:
	Parser(StrView text, StrView file, Builder& b, Error& error)
	    : text_(text), file_(file), b_(b), error_(error)
	{
	}
	bool run()
	{
		for (size_t at = 0; at < text_.size();) {
			const size_t found = text_.find('\n', at);
			const size_t end = found == StrView::npos ? text_.size() : found;
			line_++;
			if (!line(words::trimmed(text_.substr(at, end - at)))) {
				return false;
			}
			at = end + 1;
		}
		return close_driver();
	}

  private:
	bool bad(const char* text) { return bad_at(line_, text); }
	bool bad_at(uint32_t line, const char* text)
	{
		error_ = {.file = file_, .line = line, .text = text};
		return false;
	}

	bool line(StrView s)
	{
		for (const char c : s) {
			if (c != '\t' && (c < 0x20 || c > 0x7E)) {
				return bad("a character that is not printable ASCII");
			}
		}
		StrView rest = s;
		const StrView word = words::next_word(rest);
		if (word.empty()) {
			return true;
		}
		const StrView value = words::next_word(rest);
		if (word == "driver") {
			return close_driver() && open_driver(value, rest);
		}
		if (now_ == nullptr) {
			return bad("a key before the first `driver`");
		}
		const Word* const key = look(kKeys, word);
		if (key == nullptr) {
			return bad("an unknown key");
		}
		if ((seen_ & ~kRepeats) >> key->value & 1) {
			return bad("the key is there twice");
		}
		seen_ |= 1U << key->value;
		if (value.empty()) {
			return bad("a key without a value");
		}
		return set(Key(key->value), value, rest);
	}

	bool open_driver(StrView name, StrView rest)
	{
		bool good = !name.empty() && name.size() <= KAOS_DRIVER_NAME_MAX;
		for (const char c : name) {
			good = good && ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_');
		}
		if (!good || !words::next_word(rest).empty()) {
			return bad("`driver` takes one name of at most 31 of a-z, 0-9 and _");
		}
		for (uint32_t i = 0; i < b_.drivers_; i++) {
			if (b_.string(b_.records_[i].name) == name) {
				return bad("a driver of that name is there already");
			}
		}
		if (b_.drivers_ == KAOS_DRIVERS_MAX) {
			return bad("too many drivers");
		}
		now_ = &b_.records_[b_.drivers_++];
		*now_ = {};
		now_->attach_seconds = kAttachDefault;
		start_ = line_;
		seen_ = 0;
		syscon_count_ = ignore_count_ = lines_ = 0;
		return string(name, now_->name);
	}
	bool close_driver()
	{
		if (now_ == nullptr) {
			return true;
		}
		if ((seen_ >> kImage & 1) == 0) {
			return bad_at(start_, "a driver without an `image`");
		}
		if ((seen_ >> kMatch & 1) == 0) {
			return bad_at(start_, "a driver without a `match`");
		}
		const bool dma = (now_->flags & KAOS_DRIVER_DMA) != 0;
		if ((seen_ >> kStop & 1) == 0) {
			now_->stop = dma ? KAOS_DRIVER_STOP_SELF : KAOS_DRIVER_STOP_NONE;
		} else if (dma && now_->stop == KAOS_DRIVER_STOP_NONE) {
			return bad_at(start_, "`dma` with `stop none`: each crash would lose memory");
		}
		now_->syscons = uint16_t(syscon_count_);
		now_->ignores = uint16_t(ignore_count_);
		if (b_.name_count_ + syscon_count_ + ignore_count_ > KAOS_DRIVER_MATCHES_MAX) {
			return bad_at(start_, "too many properties in all");
		}
		now_->first_syscon = uint16_t(b_.name_count_);
		for (uint32_t i = 0; i < syscon_count_; i++) {
			b_.names_[b_.name_count_++] = syscons_[i];
		}
		now_->first_ignore = uint16_t(b_.name_count_);
		for (uint32_t i = 0; i < ignore_count_; i++) {
			b_.names_[b_.name_count_++] = ignores_[i];
		}
		now_ = nullptr;
		return true;
	}

	bool string(StrView s, uint32_t& at)
	{
		at = b_.add(s);
		return at != kNone || bad("the table is too large");
	}
	template <uint32_t N> bool choice(const Word (&words)[N], StrView value, uint32_t& out)
	{
		const Word* const w = look(words, value);
		out = w != nullptr ? w->value : 0;
		return w != nullptr || bad("the key has no such value");
	}
	bool yes_no(StrView value, uint32_t flag)
	{
		if (!(value == "yes") && !(value == "no")) {
			return bad("`yes` or `no`");
		}
		now_->flags |= value == "yes" ? flag : 0;
		return true;
	}
	bool list(StrView value, uint32_t (&to)[16], uint32_t& count)
	{
		if (count == 16) {
			return bad("too many properties");
		}
		return string(value, to[count++]);
	}

	bool match(StrView kind, StrView& rest)
	{
		const StrView value = words::next_word(rest);
		if (value.empty()) {
			return bad("`match` takes a kind and a value");
		}
		if (b_.match_count_ == KAOS_DRIVER_MATCHES_MAX || lines_ > 0xFF) {
			return bad("too many `match` lines");
		}
		Builder::Match& m = b_.matches_[b_.match_count_];
		m = {.m = {.kind = 0,
		           .line = uint8_t(lines_++),
		           .driver = uint16_t(b_.drivers_ - 1),
		           .value = 0,
		           .reserved1 = 0},
		     .at = {.file = file_, .line = line_}};
		uint64_t id = 0;
		if (kind == "compatible") {
			m.m.kind = KAOS_MATCH_COMPATIBLE;
			if (!string(value, m.m.value)) {
				return false;
			}
		} else if (kind == "virtio") {
			if (!words::number(value, ~uint32_t{0}, id) || id == 0) {
				return bad("not a virtio device id");
			}
			m.m.kind = KAOS_MATCH_VIRTIO;
			m.m.value = uint32_t(id);
		} else {
			return bad("the key has no such value");
		}
		b_.match_count_++;
		return true;
	}

	bool set(Key key, StrView value, StrView& rest)
	{
		if (key == kMatch && !match(value, rest)) {
			return false;
		}
		uint32_t v = 0;
		uint64_t n = 0;
		if (key == kProvidesAt) {
			for (StrView w = value; !w.empty(); w = words::next_word(rest)) {
				if (!choice(kProvides, w, v)) {
					return false;
				}
				now_->provides |= v;
			}
		}
		if (!words::next_word(rest).empty()) {
			return bad("one value too many");
		}
		switch (key) {
		case kImage:
			return value[0] != '/' ? string(value, now_->image)
			                       : bad("a boot file has no `/` first");
		case kClass:
			if (!choice(kClasses, value, v)) {
				return false;
			}
			now_->classes |= 1U << v;
			return true;
		case kFamily:
			return yes_no(value, KAOS_DRIVER_FAMILY);
		case kDma:
			return yes_no(value, KAOS_DRIVER_DMA);
		case kRealtime:
			return yes_no(value, KAOS_DRIVER_REALTIME);
		case kStop:
			if (!choice(kStops, value, v)) {
				return false;
			}
			now_->stop = uint8_t(v);
			return true;
		case kSyscon:
			return list(value, syscons_, syscon_count_);
		case kIgnore:
			return list(value, ignores_, ignore_count_);
		case kAttach:
			if (!words::number(value, kAttachMax, n) || n == 0) {
				return bad("not a number of seconds from 1 to 60");
			}
			now_->attach_seconds = uint8_t(n);
			return true;
		case kMatch:
		case kProvidesAt:
			return true;
		}
		return false;
	}

	StrView text_, file_;
	Builder& b_;
	Error& error_;
	kaos_driver_record* now_ = nullptr;
	uint32_t line_ = 0, start_ = 0, seen_ = 0;
	uint32_t syscons_[16]{}, ignores_[16]{}, syscon_count_ = 0, ignore_count_ = 0, lines_ = 0;
};

bool parse(StrView text, StrView file, Builder& b, Error& error)
{
	return Parser(text, file, b, error).run();
}

uint32_t Builder::add(StrView s)
{
	for (uint32_t at = 0; at < size_; at += uint32_t(string(at).size()) + 1) {
		if (string(at) == s) {
			return at;
		}
	}
	if (s.size() + 1 > sizeof strings_ - size_) {
		return kNone;
	}
	const uint32_t at = size_;
	for (const char c : s) {
		strings_[size_++] = c;
	}
	strings_[size_++] = 0;
	return at;
}

bool Builder::before(const kaos_driver_match& a, const kaos_driver_match& b) const
{
	if (a.kind != b.kind || a.kind != KAOS_MATCH_COMPATIBLE) {
		return a.kind != b.kind ? a.kind < b.kind : a.value < b.value;
	}
	return compare(string(a.value), string(b.value)) < 0;
}

uint32_t Builder::finish(std::span<std::byte> out, Error& error)
{
#ifndef KAOS_DRIVERTABLE_FLAW_ORDER
	for (uint32_t i = 1; i < match_count_; i++) { // there are a few dozen
		const Match m = matches_[i];
		uint32_t to = i;
		for (; to != 0 && before(m.m, matches_[to - 1].m); to--) {
			matches_[to] = matches_[to - 1];
		}
		matches_[to] = m;
	}
#endif
	for (uint32_t i = 1; i < match_count_; i++) {
		if (!before(matches_[i - 1].m, matches_[i].m) &&
		    !before(matches_[i].m, matches_[i - 1].m)) {
			const Where& w = matches_[i].at;
			error = {.file = w.file, .line = w.line, .text = "another `match` has that device"};
			return 0;
		}
	}
	kaos_drivers_header h{};
	const uint32_t records = sizeof h, matches = records + drivers_ * uint32_t(sizeof *records_),
	               names = matches + match_count_ * uint32_t(sizeof(kaos_driver_match)),
	               strings = names + name_count_ * uint32_t(sizeof *names_);
	h.magic = KAOS_DRIVERS_MAGIC;
	h.version = KAOS_DRIVERS_VERSION;
	h.header_size = sizeof h;
	h.total = strings + size_;
	h.drivers = uint16_t(drivers_);
	h.matches = uint16_t(match_count_);
	h.names = uint16_t(name_count_);
	h.strings_at = strings;
	h.strings_size = size_;
	if (h.total > KAOS_DRIVERS_SIZE_MAX || h.total > out.size()) {
		error = {.file = {}, .line = 0, .text = "the table is too large"};
		return 0;
	}
	std::byte* const to = out.data();
	__builtin_memcpy(to, &h, sizeof h);
	__builtin_memcpy(to + records, records_, drivers_ * sizeof *records_);
	for (uint32_t i = 0; i < match_count_; i++) {
		__builtin_memcpy(to + matches + i * sizeof(kaos_driver_match), &matches_[i].m,
		                 sizeof(kaos_driver_match));
	}
	__builtin_memcpy(to + names, names_, name_count_ * sizeof *names_);
	__builtin_memcpy(to + strings, strings_, size_);
	return h.total;
}

} // namespace kaos::drivertable
