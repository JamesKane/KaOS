// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// kstd::StrView: a non-owning view of chars, for kernel code and the libraries it shares
// (HLD-02 §4.5's `kstd/`). std::string_view cannot be used freestanding: libc++'s char_traits
// needs mbstate_t, EOF and <iosfwd> (the header probe of LLD-12.6 §4.3 refuses it). No
// allocation; every operation is bounded by the view's size.
#pragma once

#include <cstddef>

namespace kstd {

class StrView {
public:
    static constexpr std::size_t npos = ~std::size_t(0);

    constexpr StrView() = default;
    constexpr StrView(const char* p, std::size_t n) : p_(p), n_(n) {}
    // From a NUL-terminated string (a literal, usually).
    constexpr StrView(const char* s) : p_(s), n_(s ? length(s) : 0) {}

    constexpr const char* data() const { return p_; }
    constexpr std::size_t size() const { return n_; }
    constexpr bool empty() const { return n_ == 0; }
    constexpr char operator[](std::size_t i) const { return p_[i]; }
    constexpr const char* begin() const { return p_; }
    constexpr const char* end() const { return p_ + n_; }

    constexpr StrView substr(std::size_t pos, std::size_t count = npos) const
    {
        if (pos > n_)
            pos = n_;
        const std::size_t room = n_ - pos;
        return {p_ + pos, count < room ? count : room};
    }
    constexpr std::size_t find(char c, std::size_t from = 0) const
    {
        for (std::size_t i = from; i < n_; ++i)
            if (p_[i] == c)
                return i;
        return npos;
    }
    constexpr bool starts_with(StrView o) const { return o.n_ <= n_ && substr(0, o.n_) == o; }

    friend constexpr bool operator==(StrView a, StrView b)
    {
        if (a.n_ != b.n_)
            return false;
        for (std::size_t i = 0; i < a.n_; ++i)
            if (a.p_[i] != b.p_[i])
                return false;
        return true;
    }

private:
    static constexpr std::size_t length(const char* s)
    {
        std::size_t n = 0;
        while (s[n] != 0)
            ++n;
        return n;
    }

    const char* p_ = nullptr;
    std::size_t n_ = 0;
};

// ASCII lower case, for the case-insensitive matches of LLD-01.6 §2.3.
constexpr char ascii_lower(char c) { return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c; }
constexpr bool equal_nocase(StrView a, StrView b)
{
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (ascii_lower(a[i]) != ascii_lower(b[i]))
            return false;
    return true;
}

}  // namespace kstd
