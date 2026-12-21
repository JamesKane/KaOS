// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A minimal flattened-devicetree writer for host tests: builds the small, odd trees the
// committed blobs do not cover (a direct-mode APLIC, RAM past the span, malformed properties).
#pragma once

#include <cstdint>
#include <initializer_list>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace kaos::test {

class FdtBuilder {
public:
    FdtBuilder& begin(const std::string& name)
    {
        word(1);
        bytes(name.data(), name.size());
        byte(0);
        pad();
        return *this;
    }
    FdtBuilder& end()
    {
        word(2);
        return *this;
    }
    FdtBuilder& prop(const std::string& name, const std::vector<std::uint8_t>& v)
    {
        word(3);
        word(static_cast<std::uint32_t>(v.size()));
        word(nameoff(name));
        bytes(v.data(), v.size());
        pad();
        return *this;
    }
    FdtBuilder& u32s(const std::string& name, std::initializer_list<std::uint32_t> cells)
    {
        std::vector<std::uint8_t> v;
        for (std::uint32_t c : cells)
            for (int s = 24; s >= 0; s -= 8)
                v.push_back(static_cast<std::uint8_t>(c >> s));
        return prop(name, v);
    }
    FdtBuilder& str(const std::string& name, std::initializer_list<std::string> strs)
    {
        std::vector<std::uint8_t> v;
        for (const std::string& s : strs) {
            v.insert(v.end(), s.begin(), s.end());
            v.push_back(0);
        }
        return prop(name, v);
    }
    FdtBuilder& empty(const std::string& name) { return prop(name, {}); }
    FdtBuilder& memreserve(std::uint64_t addr, std::uint64_t size)
    {
        rsv_.push_back({addr, size});
        return *this;
    }

    std::vector<std::uint8_t> finish() const
    {
        std::vector<std::uint8_t> out(40);
        while (out.size() % 8)
            out.push_back(0);
        const std::uint32_t off_rsv = static_cast<std::uint32_t>(out.size());
        for (auto [a, s] : rsv_) {
            put64(out, a);
            put64(out, s);
        }
        put64(out, 0);
        put64(out, 0);
        const std::uint32_t off_struct = static_cast<std::uint32_t>(out.size());
        out.insert(out.end(), struct_.begin(), struct_.end());
        for (int s = 24; s >= 0; s -= 8)
            out.push_back(static_cast<std::uint8_t>(9u >> s));   // FDT_END
        const std::uint32_t size_struct = static_cast<std::uint32_t>(out.size()) - off_struct;
        const std::uint32_t off_strings = static_cast<std::uint32_t>(out.size());
        out.insert(out.end(), strings_.begin(), strings_.end());
        const std::uint32_t total = static_cast<std::uint32_t>(out.size());
        const std::uint32_t hdr[10] = {0xd00dfeedu, total, off_struct, off_strings, off_rsv, 17, 16, 0,
                                       static_cast<std::uint32_t>(strings_.size()), size_struct};
        for (int i = 0; i < 10; ++i)
            for (int s = 24, k = 0; s >= 0; s -= 8, ++k)
                out[static_cast<std::size_t>(i * 4 + k)] = static_cast<std::uint8_t>(hdr[i] >> s);
        return out;
    }

private:
    void byte(std::uint8_t b) { struct_.push_back(b); }
    void bytes(const void* p, std::size_t n)
    {
        const auto* c = static_cast<const std::uint8_t*>(p);
        struct_.insert(struct_.end(), c, c + n);
    }
    void word(std::uint32_t w)
    {
        for (int s = 24; s >= 0; s -= 8)
            byte(static_cast<std::uint8_t>(w >> s));
    }
    void pad()
    {
        while (struct_.size() % 4)
            byte(0);
    }
    std::uint32_t nameoff(const std::string& n)
    {
        auto it = names_.find(n);
        if (it != names_.end())
            return it->second;
        const auto off = static_cast<std::uint32_t>(strings_.size());
        strings_.insert(strings_.end(), n.begin(), n.end());
        strings_.push_back(0);
        names_[n] = off;
        return off;
    }
    static void put64(std::vector<std::uint8_t>& v, std::uint64_t x)
    {
        for (int s = 56; s >= 0; s -= 8)
            v.push_back(static_cast<std::uint8_t>(x >> s));
    }

    std::vector<std::uint8_t> struct_, strings_;
    std::map<std::string, std::uint32_t> names_;
    std::vector<std::pair<std::uint64_t, std::uint64_t>> rsv_;
};

}  // namespace kaos::test
