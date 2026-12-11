// SPDX-License-Identifier: LGPL-3.0-or-later
#include "protos.hpp"

#include "json.hpp"

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>

namespace oracle {

namespace {

// Taken from the compat core sources and docs/specs/d2rcore-compat.
constexpr struct {
    uint32_t ord;
    const char *args;
    char ret;
} kBuiltin[] = {
    {1003, "", 'b'},
    {1005, "p", 'b'},
    {1085, "pf", 'q'},
    {1169, "qqqq", 'v'},
    {1229, "piqq", 'i'},
    {1259, "pif", 'v'},
    {1344, "pp", 'i'},
    {1355, "bppp", 'b'},
    {2073, "", 'p'},
    {2074, "", 'p'},
};

bool valid_class(char c, bool ret) {
    switch (c) {
    case 'p': case 'q': case 'i': case 'h': case 'b': case 'f': case 'd': return true;
    case 'r': return !ret;
    case 'v': return ret;
    default: return false;
    }
}

bool int_class(const json::Value &v, char *out) {
    const json::Value *size = v.get("size");
    if (!size || !size->is_int()) return false;
    switch (size->i) {
    case 1: *out = 'b'; return true;
    case 2: *out = 'h'; return true;
    case 4: *out = 'i'; return true;
    case 8: *out = 'q'; return true;
    default: return false;
    }
}

// A pointer the table calls a string although its elements are bytes: a packet or other binary buffer.
bool is_byte_string(const json::Value &arg) {
    const json::Value *kind = arg.get("kind");
    const json::Value *type = arg.get("type");
    if (!kind || !kind->is_string() || kind->str != "cstr" || !type || !type->is_string()) return false;
    return type->str.find("uint8_t") != std::string::npos || type->str.find("unsigned char") != std::string::npos;
}

bool sig_class(const json::Value &v, bool ret, char *out, std::string *why) {
    const json::Value *kind = v.get("kind");
    if (!kind || !kind->is_string()) return *why = "type without kind", false;
    const std::string &k = kind->str;
    if (k == "int") {
        if (!int_class(v, out)) return *why = "int without size 1, 2, 4 or 8", false;
    } else if (k == "float") {
        const json::Value *type = v.get("type");
        *out = type && type->is_string() && type->str == "double" ? 'd' : 'f';
    } else if (k == "ptr" || k == "fixed" || k == "cstr" || k == "wstr" || k == "fnptr") {
        *out = 'p';
    } else if (k == "byref" && !ret) {
        *out = 'r';
    } else if (k == "void" && ret) {
        *out = 'v';
    } else {
        return *why = "unknown kind " + k, false;
    }
    return true;
}

} // namespace

bool proto_valid(const Proto &p, std::string *why) {
    if (p.args.size() > kArgSlots) return *why = "more than " + std::to_string(kArgSlots) + " args", false;
    if (!valid_class(p.ret, true)) return *why = "bad return class", false;
    size_t floats = 0;
    for (char c : p.args) {
        if (!valid_class(c, false)) return *why = "bad arg class", false;
        floats += c == 'f' || c == 'd';
    }
    if (floats > 8) return *why = "more than eight float args", false;
    return true;
}

Protos Protos::builtin() {
    Protos t;
    t.source_ = "builtin";
    for (const auto &e : kBuiltin) t.map_[e.ord] = Proto{e.args, e.ret};
    return t;
}

const Proto *Protos::find(uint32_t ord) const {
    auto it = map_.find(ord);
    return it == map_.end() ? nullptr : &it->second;
}

bool Protos::load_sigtable_text(std::string_view text, std::string *error) {
    std::string why;
    auto doc = json::parse(text, &why);
    if (!doc || !doc->is_object()) return *error = "not a JSON object" + (why.empty() ? "" : ": " + why), false;
    const json::Value *v = doc->get("v");
    const json::Value *abi = doc->get("abi");
    const json::Value *ords = doc->get("ordinals");
    if (!v || !v->is_int() || v->i != 1) return *error = "unsupported version (want v 1)", false;
    if (!abi || !abi->is_string() || abi->str != "win64") return *error = "abi is not win64", false;
    if (!ords || !ords->is_object()) return *error = "no ordinals object", false;
    std::unordered_map<uint32_t, Proto> map;
    for (const auto &[key, e] : ords->obj) {
        char *end = nullptr;
        unsigned long ord = std::strtoul(key.c_str(), &end, 10);
        const std::string where = "ordinal " + key + ": ";
        if (key.empty() || *end || ord > 0xffffffffUL) return *error = "bad ordinal key " + key, false;
        const json::Value *args = e.get("args");
        const json::Value *ret = e.get("ret");
        const json::Value *sret = e.get("sret");
        if (!args || !args->is_array() || !ret || !ret->is_object())
            return *error = where + "needs args and ret", false;
        Proto p;
        bool is_sret = sret && sret->kind == json::Value::Kind::Bool && sret->b;
        if (is_sret) {
            p.args += 'p';
            p.ret = 'p';
        } else if (!sig_class(*ret, true, &p.ret, &why)) {
            return *error = where + why, false;
        }
        for (const auto &a : args->arr) {
            char c = 0;
            if (!sig_class(a, false, &c, &why)) return *error = where + why, false;
            if (is_byte_string(a)) p.byte_string_args |= 1u << p.args.size();
            p.args += c;
        }
        if (!proto_valid(p, &why)) return *error = where + why, false;
        map[static_cast<uint32_t>(ord)] = std::move(p);
    }
    map_ = std::move(map);
    return true;
}

bool Protos::load_sigtable(const std::string &path, std::string *error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return *error = path + ": cannot open", false;
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (!load_sigtable_text(text, error)) return *error = path + ": " + *error, false;
    source_ = path;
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
using Fn = R (*)(U, U, U, U, U, U, U, U, U, U, U, U, U, U, U, U, U, U, U, U,
                 double, double, double, double, double, double, double, double);

double as_double(uint64_t bits) {
    double d;
    std::memcpy(&d, &bits, sizeof d);
    return d;
}

template <class R>
R call(void *fn, const Packed &p) {
    static_assert(kArgSlots == 20, "update Fn<> and call<> when kArgSlots changes");
    const auto &i = p.ints;
    const auto &f = p.floats;
    return reinterpret_cast<Fn<R>>(fn)(i[0], i[1], i[2], i[3], i[4], i[5], i[6], i[7], i[8], i[9],
                                       i[10], i[11], i[12], i[13], i[14], i[15], i[16], i[17], i[18], i[19],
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
