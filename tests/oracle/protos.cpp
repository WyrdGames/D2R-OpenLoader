// SPDX-License-Identifier: LGPL-3.0-or-later
#include "protos.hpp"

#include <algorithm>
#include <cstring>
#include <iterator>

namespace oracle {

namespace {

// Taken from the compat core sources and docs/specs/d2rcore-compat; ordered by ordinal.
constexpr Proto kProtos[] = {
    {1003, "", 'b'},
    {1005, "p", 'b'},
    {1085, "pf", 'q'},
    {1169, "qqqq", 'v'},
    {1229, "piqq", 'i'},
    {1259, "pif", 'v'},
    {1355, "bppp", 'b'},
    {2073, "", 'p'},
    {2074, "", 'p'},
};

constexpr bool valid_class(char c, bool ret) {
    return c == 'p' || c == 'q' || c == 'i' || c == 'b' || c == 'f' || c == 'd' || (ret && c == 'v');
}

} // namespace

const Proto *find_proto(uint32_t ord) {
    auto it = std::lower_bound(std::begin(kProtos), std::end(kProtos), ord,
                               [](const Proto &p, uint32_t o) { return p.ord < o; });
    return it != std::end(kProtos) && it->ord == ord ? it : nullptr;
}

bool proto_table_valid(std::string_view *why) {
    for (size_t k = 0; k < std::size(kProtos); ++k) {
        const Proto &p = kProtos[k];
        if (k && kProtos[k - 1].ord >= p.ord) return *why = "table not sorted by ordinal", false;
        if (p.args.size() > kArgSlots) return *why = "too many args", false;
        if (!valid_class(p.ret, true)) return *why = "bad return class", false;
        size_t floats = 0;
        for (char c : p.args) {
            if (!valid_class(c, false)) return *why = "bad arg class", false;
            floats += c == 'f' || c == 'd';
        }
        if (floats > 8) return *why = "more than eight float args", false;
    }
    return true;
}

Packed pack_args(const Proto *proto, const std::array<uint64_t, kArgSlots> &a, const std::array<uint64_t, 4> &x) {
    Packed out;
    if (!proto) {
        out.ints = a;
        return out;
    }
    size_t ni = 0, nf = 0;
    for (size_t k = 0; k < proto->args.size(); ++k) {
        char c = proto->args[k];
        if (c == 'f' || c == 'd') out.floats[nf++] = k < 4 ? x[k] : a[k];
        else out.ints[ni++] = a[k];
    }
    return out;
}

namespace {

using U = uint64_t;

template <class R>
using Fn = R (*)(U, U, U, U, U, U, U, U, U, U, U, U, double, double, double, double, double, double, double, double);

double as_double(uint64_t bits) {
    double d;
    std::memcpy(&d, &bits, sizeof d);
    return d;
}

template <class R>
R call(void *fn, const Packed &p) {
    const auto &i = p.ints;
    const auto &f = p.floats;
    return reinterpret_cast<Fn<R>>(fn)(i[0], i[1], i[2], i[3], i[4], i[5], i[6], i[7], i[8], i[9], i[10], i[11],
                                       as_double(f[0]), as_double(f[1]), as_double(f[2]), as_double(f[3]),
                                       as_double(f[4]), as_double(f[5]), as_double(f[6]), as_double(f[7]));
}

} // namespace

InvokeResult invoke(void *fn, const Packed &args, char ret) {
    InvokeResult r;
    if (ret == 'f') {
        float v = call<float>(fn, args);
        uint32_t bits;
        std::memcpy(&bits, &v, sizeof bits);
        r.x0 = bits;
    } else if (ret == 'd') {
        double v = call<double>(fn, args);
        std::memcpy(&r.x0, &v, sizeof v);
    } else {
        r.rax = call<uint64_t>(fn, args);
    }
    return r;
}

} // namespace oracle
