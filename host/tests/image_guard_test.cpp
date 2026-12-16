// PRIVATE. Unit tests for the DC-4 socket policy matrix (loopback vs lan), WS2_32 IAT hooks and process-launch refusal.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <ws2ipdef.h>
#include <windows.h>
#include <shellapi.h>

#include "host_internal.hpp"

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

namespace olp::host {

std::string g_lastLog;
int g_logLines = 0;

void logf(int32_t, const char* fmt, ...) noexcept {
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    g_lastLog = line;
    ++g_logLines;
}

}  // namespace olp::host

namespace {

int g_failures = 0;

void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

sockaddr_in makeV4(const char* ip, uint16_t port) {
    sockaddr_in in{};
    in.sin_family = AF_INET;
    in.sin_port = htons(port);
    inet_pton(AF_INET, ip, &in.sin_addr);
    return in;
}

sockaddr_in6 makeV6(const char* ip, uint16_t port) {
    sockaddr_in6 in6{};
    in6.sin6_family = AF_INET6;
    in6.sin6_port = htons(port);
    inet_pton(AF_INET6, ip, &in6.sin6_addr);
    return in6;
}

const sockaddr* asSa(const sockaddr_in& a) { return reinterpret_cast<const sockaddr*>(&a); }
const sockaddr* asSa(const sockaddr_in6& a) { return reinterpret_cast<const sockaddr*>(&a); }
constexpr int kV4Len = static_cast<int>(sizeof(sockaddr_in));
constexpr int kV6Len = static_cast<int>(sizeof(sockaddr_in6));

// ---- mock WS2_32 targets for IAT hook test --------------------------------

int g_mockBindCalls = 0;
sockaddr_storage g_mockBindSeen{};
int g_mockBindSeenLen = 0;

int WSAAPI mockBind(SOCKET, const sockaddr* name, int namelen) {
    ++g_mockBindCalls;
    g_mockBindSeen = {};
    g_mockBindSeenLen = namelen;
    if (name && namelen > 0 && namelen <= static_cast<int>(sizeof(g_mockBindSeen)))
        std::memcpy(&g_mockBindSeen, name, static_cast<size_t>(namelen));
    return 0;
}

int g_mockConnectCalls = 0;
int WSAAPI mockConnect(SOCKET, const sockaddr*, int) {
    ++g_mockConnectCalls;
    return 0;
}

int g_mockWsaConnectCalls = 0;
int WSAAPI mockWsaConnect(SOCKET, const sockaddr*, int, LPWSABUF, LPWSABUF, LPQOS, LPQOS) {
    ++g_mockWsaConnectCalls;
    return 0;
}

int g_mockSendToCalls = 0;
int WSAAPI mockSendTo(SOCKET, const char*, int len, int, const sockaddr*, int) {
    ++g_mockSendToCalls;
    return len;
}

int g_mockWsaSendToCalls = 0;
int WSAAPI mockWsaSendTo(SOCKET, LPWSABUF, DWORD, LPDWORD, DWORD, const sockaddr*, int, LPWSAOVERLAPPED,
                         LPWSAOVERLAPPED_COMPLETION_ROUTINE) {
    ++g_mockWsaSendToCalls;
    return 0;
}

int g_mockGetAddrInfoACalls = 0;
INT WSAAPI mockGetAddrInfoA(PCSTR, PCSTR, const ADDRINFOA*, PADDRINFOA* ppResult) {
    ++g_mockGetAddrInfoACalls;
    if (ppResult) *ppResult = nullptr;
    return 0;
}

int g_mockGetAddrInfoWCalls = 0;
INT WSAAPI mockGetAddrInfoW(PCWSTR, PCWSTR, const ADDRINFOW*, PADDRINFOW* ppResult) {
    ++g_mockGetAddrInfoWCalls;
    if (ppResult) *ppResult = nullptr;
    return 0;
}

int g_mockGetHostByNameCalls = 0;
hostent g_fakeHostent{};
hostent* WSAAPI mockGetHostByName(const char*) {
    ++g_mockGetHostByNameCalls;
    return &g_fakeHostent;
}

int g_mockAcceptCalls = 0;
sockaddr_in g_mockAcceptPeer{};
bool g_mockAcceptUseReal = false;
SOCKET WSAAPI mockAccept(SOCKET s, sockaddr* addr, int* addrlen) {
    ++g_mockAcceptCalls;
    if (g_mockAcceptUseReal) return ::accept(s, addr, addrlen);
    if (addr && addrlen && *addrlen >= kV4Len) {
        std::memcpy(addr, &g_mockAcceptPeer, sizeof(g_mockAcceptPeer));
        *addrlen = kV4Len;
    }
    return static_cast<SOCKET>(0x1234);
}

int WSAAPI mockUntouched(SOCKET) { return 0; }

void testClassification() {
    using namespace olp::guard;

    const auto lo4 = makeV4("127.0.0.1", 4000);
    const auto lo4Alt = makeV4("127.42.1.9", 4000);
    const auto lo6 = makeV6("::1", 4000);
    const auto loMapped = makeV6("::ffff:127.0.0.1", 4000);
    const auto loMappedAlt = makeV6("::ffff:127.99.0.1", 4000);

    check(isLoopback(asSa(lo4), kV4Len), "127.0.0.1 is loopback");
    check(isLoopback(asSa(lo4Alt), kV4Len), "127.42.1.9 is loopback");
    check(isLoopback(asSa(lo6), kV6Len), "::1 is loopback");
    check(isLoopback(asSa(loMapped), kV6Len), "::ffff:127.0.0.1 is loopback");
    check(isLoopback(asSa(loMappedAlt), kV6Len), "::ffff:127.99.0.1 is loopback");
    check(!isLoopback(nullptr, 0), "nullptr is not loopback");

    const auto any4 = makeV4("0.0.0.0", 4000);
    const auto any6 = makeV6("::", 4000);
    check(!isLoopback(asSa(any4), kV4Len) && !isPrivateLan(asSa(any4), kV4Len), "0.0.0.0 is neither loopback nor LAN");
    check(!isLoopback(asSa(any6), kV6Len) && !isPrivateLan(asSa(any6), kV6Len), ":: is neither loopback nor LAN");

    const auto rfc10 = makeV4("10.1.2.3", 4000);
    const auto rfc172Lo = makeV4("172.16.0.1", 4000);
    const auto rfc172Hi = makeV4("172.31.255.254", 4000);
    const auto rfc172OutLo = makeV4("172.15.255.255", 4000);
    const auto rfc172OutHi = makeV4("172.32.0.1", 4000);
    const auto rfc192 = makeV4("192.168.1.42", 4000);
    const auto ll4 = makeV4("169.254.10.20", 4000);
    const auto ll6 = makeV6("fe80::1", 4000);
    const auto ula6 = makeV6("fd12:3456:789a::1", 4000);
    const auto mapped10 = makeV6("::ffff:10.0.0.5", 4000);
    const auto mapped192 = makeV6("::ffff:192.168.1.5", 4000);

    check(isPrivateLan(asSa(rfc10), kV4Len), "10.1.2.3 is private LAN");
    check(isPrivateLan(asSa(rfc172Lo), kV4Len), "172.16.0.1 is private LAN");
    check(isPrivateLan(asSa(rfc172Hi), kV4Len), "172.31.255.254 is private LAN");
    check(!isPrivateLan(asSa(rfc172OutLo), kV4Len), "172.15.255.255 is NOT private LAN");
    check(!isPrivateLan(asSa(rfc172OutHi), kV4Len), "172.32.0.1 is NOT private LAN");
    check(isPrivateLan(asSa(rfc192), kV4Len), "192.168.1.42 is private LAN");
    check(isPrivateLan(asSa(ll4), kV4Len), "169.254.10.20 is private LAN");
    check(isPrivateLan(asSa(ll6), kV6Len), "fe80::1 is private LAN");
    check(isPrivateLan(asSa(ula6), kV6Len), "fd12:3456:789a::1 is private LAN");
    check(isPrivateLan(asSa(mapped10), kV6Len), "::ffff:10.0.0.5 is private LAN");
    check(isPrivateLan(asSa(mapped192), kV6Len), "::ffff:192.168.1.5 is private LAN");

    const auto pub1 = makeV4("1.1.1.1", 443);
    const auto pub8 = makeV4("8.8.8.8", 53);
    const auto bcast = makeV4("255.255.255.255", 8086);
    const auto mcast4 = makeV4("224.0.0.1", 4000);
    const auto mcast6 = makeV6("ff02::1", 4000);
    const auto mappedBcast = makeV6("::ffff:255.255.255.255", 8086);
    const auto mappedMcast = makeV6("::ffff:224.0.0.1", 4000);

    check(!isAllowedPeer(asSa(pub1), kV4Len, OLP_NET_LAN), "1.1.1.1 disallowed in lan");
    check(!isAllowedPeer(asSa(pub8), kV4Len, OLP_NET_LAN), "8.8.8.8 disallowed in lan");
    check(!isAllowedPeer(asSa(bcast), kV4Len, OLP_NET_LAN), "255.255.255.255 disallowed in lan");
    check(!isAllowedPeer(asSa(mcast4), kV4Len, OLP_NET_LAN), "224.0.0.1 disallowed in lan");
    check(!isAllowedPeer(asSa(mcast6), kV6Len, OLP_NET_LAN), "ff02::1 disallowed in lan");
    check(!isAllowedPeer(asSa(mappedBcast), kV6Len, OLP_NET_LAN), "::ffff:255.255.255.255 disallowed in lan");
    check(!isAllowedPeer(asSa(mappedMcast), kV6Len, OLP_NET_LAN), "::ffff:224.0.0.1 disallowed in lan");
    check(!isAllowedPeer(asSa(rfc192), kV4Len, OLP_NET_LOOPBACK), "192.168.1.42 disallowed in loopback");
    check(isAllowedPeer(asSa(rfc192), kV4Len, OLP_NET_LAN), "192.168.1.42 allowed in lan");
    check(isAllowedPeer(asSa(lo4), kV4Len, OLP_NET_LOOPBACK), "127.0.0.1 allowed in loopback");
}

void testPolicyMatrix() {
    using namespace olp::guard;

    const auto any4 = makeV4("0.0.0.0", 4000);
    const auto any6 = makeV6("::", 4000);
    const auto any4Tracy = makeV4("0.0.0.0", 8086);
    const auto any6Tracy = makeV6("::", 8086);
    const auto lo4 = makeV4("127.0.0.1", 4000);
    const auto lo4Tracy = makeV4("127.0.0.1", 8086);
    const auto lan4 = makeV4("192.168.1.42", 4000);
    const auto lan4Tracy = makeV4("192.168.1.42", 8086);
    const auto pub1 = makeV4("1.1.1.1", 443);
    const auto pub8 = makeV4("8.8.8.8", 53);
    const auto bcast8086 = makeV4("255.255.255.255", 8086);
    const auto bcast4000 = makeV4("255.255.255.255", 4000);
    const auto mcast4 = makeV4("224.0.0.1", 4000);

    // bind matrix
    check(evaluateBind(asSa(any4), kV4Len, OLP_NET_LOOPBACK).action == BindAction::RewriteToLoopback,
          "bind(0.0.0.0:4000) rewrites in loopback");
    check(evaluateBind(asSa(any6), kV6Len, OLP_NET_LOOPBACK).action == BindAction::RewriteToLoopback,
          "bind([::]:4000) rewrites in loopback");
    check(evaluateBind(asSa(lo4), kV4Len, OLP_NET_LOOPBACK).action == BindAction::Allow,
          "bind(127.0.0.1:4000) allowed in loopback");
    {
        const auto d = evaluateBind(asSa(lan4), kV4Len, OLP_NET_LOOPBACK);
        check(d.action == BindAction::Refuse && d.errorCode == WSAEACCES, "bind(192.168.1.42:4000) refused in loopback");
    }
    check(evaluateBind(asSa(any4), kV4Len, OLP_NET_LAN).action == BindAction::Allow,
          "bind(0.0.0.0:4000) allowed in lan");
    check(evaluateBind(asSa(any6), kV6Len, OLP_NET_LAN).action == BindAction::Allow,
          "bind([::]:4000) allowed in lan");
    check(evaluateBind(asSa(lan4), kV4Len, OLP_NET_LAN).action == BindAction::Allow,
          "bind(192.168.1.42:4000) allowed in lan");
    check(evaluateBind(asSa(any4Tracy), kV4Len, OLP_NET_LAN).action == BindAction::RewriteToLoopback,
          "bind(0.0.0.0:8086) forced to loopback in lan");
    check(evaluateBind(asSa(any6Tracy), kV6Len, OLP_NET_LAN).action == BindAction::RewriteToLoopback,
          "bind([::]:8086) forced to loopback in lan");
    check(evaluateBind(asSa(lo4Tracy), kV4Len, OLP_NET_LAN).action == BindAction::Allow,
          "bind(127.0.0.1:8086) allowed in lan");
    {
        const auto d = evaluateBind(asSa(lan4Tracy), kV4Len, OLP_NET_LAN);
        check(d.action == BindAction::Refuse && d.errorCode == WSAEACCES, "bind(192.168.1.42:8086) refused in lan");
    }
    {
        const auto d = evaluateBind(asSa(pub1), kV4Len, OLP_NET_LAN);
        check(d.action == BindAction::Refuse && d.errorCode == WSAEACCES, "bind(1.1.1.1:443) refused in lan");
    }

    // connect matrix
    check(evaluateConnect(asSa(lo4), kV4Len, OLP_NET_LOOPBACK).allow, "connect(127.0.0.1:4000) allowed in loopback");
    check(evaluateConnect(asSa(lo4Tracy), kV4Len, OLP_NET_LAN).allow, "connect(127.0.0.1:8086) allowed in lan");
    check(!evaluateConnect(asSa(lan4), kV4Len, OLP_NET_LOOPBACK).allow, "connect(192.168.1.42:4000) refused in loopback");
    check(evaluateConnect(asSa(lan4), kV4Len, OLP_NET_LAN).allow, "connect(192.168.1.42:4000) allowed in lan");
    {
        auto cTracy = evaluateConnect(asSa(lan4Tracy), kV4Len, OLP_NET_LAN);
        check(!cTracy.allow && cTracy.errorCode == WSAEACCES, "connect(192.168.1.42:8086) refused with WSAEACCES in lan");
    }
    for (olp_net_policy pol : {OLP_NET_LOOPBACK, OLP_NET_LAN}) {
        auto c1 = evaluateConnect(asSa(pub1), kV4Len, pol);
        auto c2 = evaluateConnect(asSa(pub8), kV4Len, pol);
        auto c3 = evaluateConnect(asSa(bcast8086), kV4Len, pol);
        auto c4 = evaluateConnect(asSa(mcast4), kV4Len, pol);
        check(!c1.allow && c1.errorCode == WSAEACCES, "connect(1.1.1.1:443) refused with WSAEACCES");
        check(!c2.allow && c2.errorCode == WSAEACCES, "connect(8.8.8.8:53) refused with WSAEACCES");
        check(!c3.allow && c3.errorCode == WSAEACCES, "connect(255.255.255.255:8086) refused with WSAEACCES");
        check(!c4.allow && c4.errorCode == WSAEACCES, "connect(224.0.0.1:4000) refused with WSAEACCES");
    }

    // sendto matrix
    check(evaluateSendTo(nullptr, 0, OLP_NET_LOOPBACK).allow, "sendto(nullptr) allowed for connected sockets");
    check(evaluateSendTo(asSa(lo4Tracy), kV4Len, OLP_NET_LOOPBACK).allow, "sendto(127.0.0.1:8086) allowed in loopback");
    check(evaluateSendTo(asSa(lan4), kV4Len, OLP_NET_LAN).allow, "sendto(192.168.1.42:4000) allowed in lan");
    check(!evaluateSendTo(asSa(lan4), kV4Len, OLP_NET_LOOPBACK).allow, "sendto(192.168.1.42:4000) refused in loopback");
    {
        const auto d = evaluateSendTo(asSa(lan4Tracy), kV4Len, OLP_NET_LAN);
        check(!d.allow && d.errorCode == WSAEACCES, "sendto(192.168.1.42:8086) refused in lan");
    }
    for (olp_net_policy pol : {OLP_NET_LOOPBACK, OLP_NET_LAN}) {
        check(!evaluateSendTo(asSa(bcast8086), kV4Len, pol).allow, "sendto(255.255.255.255:8086) refused");
        check(!evaluateSendTo(asSa(bcast4000), kV4Len, pol).allow, "sendto(255.255.255.255:4000) refused");
        check(!evaluateSendTo(asSa(mcast4), kV4Len, pol).allow, "sendto(224.0.0.1:4000) refused");
        check(!evaluateSendTo(asSa(pub1), kV4Len, pol).allow, "sendto(1.1.1.1:443) refused");
        check(!evaluateSendTo(asSa(pub8), kV4Len, pol).allow, "sendto(8.8.8.8:53) refused");
    }

    // getaddrinfo / GetAddrInfoW / gethostbyname matrix
    check(evaluateHostLookupA(nullptr, true, OLP_NET_LOOPBACK).allow, "getaddrinfo(nullptr) allowed (passive)");
    check(evaluateHostLookupW(nullptr, true, OLP_NET_LOOPBACK).allow, "GetAddrInfoW(nullptr) allowed (passive)");
    check(!evaluateHostLookupA(nullptr, false, OLP_NET_LOOPBACK).allow, "gethostbyname(nullptr) refused");
    check(evaluateHostLookupA("LocalHost", false, OLP_NET_LOOPBACK).allow, "localhost case-insensitive allowed in loopback");
    check(evaluateHostLookupW(L"LOCALHOST", true, OLP_NET_LAN).allow, "LOCALHOST wide allowed in lan");
    check(evaluateHostLookupA("127.0.0.1", false, OLP_NET_LOOPBACK).allow, "127.0.0.1 literal allowed in loopback");
    check(evaluateHostLookupA("::1", true, OLP_NET_LOOPBACK).allow, "::1 literal allowed in loopback");
    check(evaluateHostLookupA("::ffff:127.0.0.1", true, OLP_NET_LOOPBACK).allow, "::ffff:127.0.0.1 literal allowed in loopback");
    check(!evaluateHostLookupA("192.168.1.42", true, OLP_NET_LOOPBACK).allow, "192.168.1.42 literal refused in loopback");
    check(evaluateHostLookupA("192.168.1.42", true, OLP_NET_LAN).allow, "192.168.1.42 literal allowed in lan");
    check(evaluateHostLookupA("fe80::1%12", true, OLP_NET_LAN).allow, "fe80::1%12 link-local literal allowed in lan");
    for (olp_net_policy pol : {OLP_NET_LOOPBACK, OLP_NET_LAN}) {
        auto h1 = evaluateHostLookupA("us.actual.battle.net", true, pol);
        auto h2 = evaluateHostLookupW(L"us.actual.battle.net", true, pol);
        auto h3 = evaluateHostLookupA("1.1.1.1", true, pol);
        auto h4 = evaluateHostLookupA("8.8.8.8", true, pol);
        auto h5 = evaluateHostLookupA("255.255.255.255", true, pol);
        auto h6 = evaluateHostLookupA("224.0.0.1", true, pol);
        check(!h1.allow && h1.errorCode == WSAHOST_NOT_FOUND, "us.actual.battle.net refused with WSAHOST_NOT_FOUND");
        check(!h2.allow && h2.errorCode == WSAHOST_NOT_FOUND, "L\"us.actual.battle.net\" refused with WSAHOST_NOT_FOUND");
        check(!h3.allow && h3.errorCode == WSAHOST_NOT_FOUND, "1.1.1.1 lookup refused with WSAHOST_NOT_FOUND");
        check(!h4.allow && h4.errorCode == WSAHOST_NOT_FOUND, "8.8.8.8 lookup refused with WSAHOST_NOT_FOUND");
        check(!h5.allow && h5.errorCode == WSAHOST_NOT_FOUND, "255.255.255.255 lookup refused with WSAHOST_NOT_FOUND");
        check(!h6.allow && h6.errorCode == WSAHOST_NOT_FOUND, "224.0.0.1 lookup refused with WSAHOST_NOT_FOUND");
    }

    // accept matrix
    check(evaluateAcceptPeer(asSa(lo4), kV4Len, OLP_NET_LOOPBACK).allow, "accept(127.0.0.1) allowed in loopback");
    check(!evaluateAcceptPeer(asSa(lan4), kV4Len, OLP_NET_LOOPBACK).allow, "accept(192.168.1.42) refused in loopback");
    check(evaluateAcceptPeer(asSa(lan4), kV4Len, OLP_NET_LAN).allow, "accept(192.168.1.42) allowed in lan");
    check(!evaluateAcceptPeer(asSa(pub1), kV4Len, OLP_NET_LAN).allow, "accept(1.1.1.1) refused in lan");
    check(!evaluateAcceptPeer(nullptr, 0, OLP_NET_LAN).allow, "accept(nullptr) fails closed");
}

struct ImportSpec {
    const char* name;  // nullptr: by ordinal
    uint16_t ordinal;
    uint64_t bound;
};

// A headers-only PE64 whose import descriptors are added one DLL at a time; IATs come back pre-bound.
class SyntheticPe {
public:
    SyntheticPe() : image(16384, 0) {
        auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(image.data());
        dos->e_magic = IMAGE_DOS_SIGNATURE;
        dos->e_lfanew = 0x80;
        auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(image.data() + dos->e_lfanew);
        nt->Signature = IMAGE_NT_SIGNATURE;
        nt->OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR64_MAGIC;
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress = kDescRva;
    }

    // boundOnly: no import lookup table (OriginalFirstThunk 0), like a linker that emits only the bound IAT.
    uint64_t* add(const char* dll, std::initializer_list<ImportSpec> imports, bool boundOnly = false) {
        auto* desc = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(image.data() + kDescRva) + descriptors_;
        auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(image.data() + 0x80);
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].Size =
            static_cast<DWORD>(sizeof(IMAGE_IMPORT_DESCRIPTOR) * (++descriptors_ + 1));
        desc->Name = place(dll);
        const uint32_t thunkBytes = static_cast<uint32_t>((imports.size() + 1) * sizeof(uint64_t));
        desc->OriginalFirstThunk = boundOnly ? 0 : reserve(thunkBytes);
        desc->FirstThunk = reserve(thunkBytes);
        auto* iat = reinterpret_cast<uint64_t*>(image.data() + desc->FirstThunk);
        for (const ImportSpec& imp : imports) *iat++ = imp.bound;
        auto* ilt = boundOnly ? nullptr : reinterpret_cast<uint64_t*>(image.data() + desc->OriginalFirstThunk);
        for (const ImportSpec& imp : imports)
            if (ilt) *ilt++ = imp.name ? place(imp.name, 2) : (IMAGE_ORDINAL_FLAG64 | imp.ordinal);
        return reinterpret_cast<uint64_t*>(image.data() + desc->FirstThunk);
    }

    std::vector<uint8_t> image;

private:
    static constexpr uint32_t kDescRva = 0x200;
    uint32_t cursor_ = 0x400;
    uint32_t descriptors_ = 0;

    uint32_t reserve(uint32_t bytes) {
        cursor_ = (cursor_ + 7u) & ~7u;
        const uint32_t at = cursor_;
        cursor_ += bytes;
        return at;
    }
    uint32_t place(const char* text, uint32_t hintBytes = 0) {
        const uint32_t at = reserve(static_cast<uint32_t>(hintBytes + std::strlen(text) + 1));
        std::strcpy(reinterpret_cast<char*>(image.data() + at + hintBytes), text);
        return at;
    }
};

uint64_t fnBits(const void* fn) { return reinterpret_cast<uint64_t>(fn); }

void testSyntheticPeIatHooks() {
    SyntheticPe pe;
    uint64_t* iat = pe.add("WS2_32.dll", {
        {nullptr, 1, fnBits(&mockAccept)},
        {nullptr, 2, fnBits(&mockBind)},
        {nullptr, 4, fnBits(&mockConnect)},
        {"WSAConnect", 0, fnBits(&mockWsaConnect)},
        {nullptr, 20, fnBits(&mockSendTo)},
        {"WSASendTo", 0, fnBits(&mockWsaSendTo)},
        {"getaddrinfo", 0, fnBits(&mockGetAddrInfoA)},
        {"GetAddrInfoW", 0, fnBits(&mockGetAddrInfoW)},
        {nullptr, 52, fnBits(&mockGetHostByName)},
        {"closesocket", 0, fnBits(&mockUntouched)},
    });

    uint64_t originals[10];
    std::memcpy(originals, iat, sizeof(originals));

    std::string err;
    olp::host::ImageGuardSlots slots;
    const bool installed = olp::host::installImageGuard(pe.image.data(), pe.image.size(), OLP_NET_LOOPBACK, slots, err);
    check(installed && err.empty() && slots.socket == 9 && slots.processLaunch == 0,
          "installImageGuard patches all 9 WS2_32 IAT slots and no process-launch slot");
    check(iat[9] == originals[9], "unhooked WS2_32 import slot stays untouched");

    using AcceptFn = SOCKET(WSAAPI*)(SOCKET, sockaddr*, int*);
    using BindFn = int(WSAAPI*)(SOCKET, const sockaddr*, int);
    using ConnectFn = int(WSAAPI*)(SOCKET, const sockaddr*, int);
    using WsaConnectFn = int(WSAAPI*)(SOCKET, const sockaddr*, int, LPWSABUF, LPWSABUF, LPQOS, LPQOS);
    using SendToFn = int(WSAAPI*)(SOCKET, const char*, int, int, const sockaddr*, int);
    using WsaSendToFn = int(WSAAPI*)(SOCKET, LPWSABUF, DWORD, LPDWORD, DWORD, const sockaddr*, int, LPWSAOVERLAPPED,
                                     LPWSAOVERLAPPED_COMPLETION_ROUTINE);
    using GetAddrInfoAFn = INT(WSAAPI*)(PCSTR, PCSTR, const ADDRINFOA*, PADDRINFOA*);
    using GetAddrInfoWFn = INT(WSAAPI*)(PCWSTR, PCWSTR, const ADDRINFOW*, PADDRINFOW*);
    using GetHostByNameFn = hostent*(WSAAPI*)(const char*);

    auto fnAccept = reinterpret_cast<AcceptFn>(iat[0]);
    auto fnBind = reinterpret_cast<BindFn>(iat[1]);
    auto fnConnect = reinterpret_cast<ConnectFn>(iat[2]);
    auto fnWsaConnect = reinterpret_cast<WsaConnectFn>(iat[3]);
    auto fnSendTo = reinterpret_cast<SendToFn>(iat[4]);
    auto fnWsaSendTo = reinterpret_cast<WsaSendToFn>(iat[5]);
    auto fnGetAddrInfoA = reinterpret_cast<GetAddrInfoAFn>(iat[6]);
    auto fnGetAddrInfoW = reinterpret_cast<GetAddrInfoWFn>(iat[7]);
    auto fnGetHostByName = reinterpret_cast<GetHostByNameFn>(iat[8]);

    // bind(0.0.0.0:4000) rewritten to 127.0.0.1:4000 in loopback mode
    const auto any4 = makeV4("0.0.0.0", 4000);
    g_mockBindCalls = 0;
    check(fnBind(INVALID_SOCKET, asSa(any4), kV4Len) == 0 && g_mockBindCalls == 1, "IAT bind(0.0.0.0) forwards");
    const auto* bound4 = reinterpret_cast<const sockaddr_in*>(&g_mockBindSeen);
    check(bound4->sin_family == AF_INET && ntohl(bound4->sin_addr.s_addr) == INADDR_LOOPBACK &&
              ntohs(bound4->sin_port) == 4000,
          "IAT bind(0.0.0.0:4000) rewrote address to 127.0.0.1:4000");

    // bind(::, 4000) rewritten to ::1 in loopback mode
    const auto any6 = makeV6("::", 4000);
    check(fnBind(INVALID_SOCKET, asSa(any6), kV6Len) == 0 && g_mockBindCalls == 2, "IAT bind([::]) forwards");
    const auto* bound6 = reinterpret_cast<const sockaddr_in6*>(&g_mockBindSeen);
    check(olp::guard::isLoopback(reinterpret_cast<const sockaddr*>(bound6), kV6Len),
          "IAT bind([::]:4000) rewrote address to ::1");

    // External connect / WSAConnect / sendto / WSASendTo refused
    const auto pub1 = makeV4("1.1.1.1", 443);
    const auto pub8 = makeV4("8.8.8.8", 53);
    const auto bcast8086 = makeV4("255.255.255.255", 8086);
    const auto mcast4 = makeV4("224.0.0.1", 4000);

    check(fnConnect(INVALID_SOCKET, asSa(pub1), kV4Len) == SOCKET_ERROR && WSAGetLastError() == WSAEACCES &&
              g_mockConnectCalls == 0,
          "IAT connect(1.1.1.1:443) refused with WSAEACCES");
    check(fnWsaConnect(INVALID_SOCKET, asSa(pub8), kV4Len, nullptr, nullptr, nullptr, nullptr) == SOCKET_ERROR &&
              WSAGetLastError() == WSAEACCES && g_mockWsaConnectCalls == 0,
          "IAT WSAConnect(8.8.8.8:53) refused with WSAEACCES");
    check(fnSendTo(INVALID_SOCKET, "x", 1, 0, asSa(bcast8086), kV4Len) == SOCKET_ERROR &&
              WSAGetLastError() == WSAEACCES && g_mockSendToCalls == 0,
          "IAT sendto(255.255.255.255:8086) refused with WSAEACCES");
    check(fnWsaSendTo(INVALID_SOCKET, nullptr, 0, nullptr, 0, asSa(mcast4), kV4Len, nullptr, nullptr) == SOCKET_ERROR &&
              WSAGetLastError() == WSAEACCES && g_mockWsaSendToCalls == 0,
          "IAT WSASendTo(224.0.0.1:4000) refused with WSAEACCES");

    // DNS hooks refuse external hostnames and allow passive nullptr / localhost
    PADDRINFOA resA = reinterpret_cast<PADDRINFOA>(0x1);
    check(fnGetAddrInfoA("us.actual.battle.net", "443", nullptr, &resA) == WSAHOST_NOT_FOUND && resA == nullptr &&
              g_mockGetAddrInfoACalls == 0,
          "IAT getaddrinfo(us.actual.battle.net) refused with WSAHOST_NOT_FOUND");
    check(fnGetAddrInfoA(nullptr, "4000", nullptr, &resA) == 0 && g_mockGetAddrInfoACalls == 1,
          "IAT getaddrinfo(nullptr) passive bind allowed");

    PADDRINFOW resW = reinterpret_cast<PADDRINFOW>(0x1);
    check(fnGetAddrInfoW(L"us.actual.battle.net", L"443", nullptr, &resW) == WSAHOST_NOT_FOUND && resW == nullptr &&
              g_mockGetAddrInfoWCalls == 0,
          "IAT GetAddrInfoW(us.actual.battle.net) refused with WSAHOST_NOT_FOUND");
    check(fnGetHostByName("us.actual.battle.net") == nullptr && WSAGetLastError() == WSAHOST_NOT_FOUND &&
              g_mockGetHostByNameCalls == 0,
          "IAT gethostbyname(us.actual.battle.net) refused with WSAHOST_NOT_FOUND");
    check(fnGetHostByName("localhost") == &g_fakeHostent && g_mockGetHostByNameCalls == 1,
          "IAT gethostbyname(localhost) allowed");

    // accept hook refuses non-loopback peer
    g_mockAcceptUseReal = false;
    g_mockAcceptPeer = pub1;
    sockaddr_in peerOut{};
    int peerOutLen = kV4Len;
    check(fnAccept(INVALID_SOCKET, reinterpret_cast<sockaddr*>(&peerOut), &peerOutLen) == INVALID_SOCKET &&
              WSAGetLastError() == WSAEACCES,
          "IAT accept(1.1.1.1) refused with WSAEACCES");

    // accept hook with addr == nullptr queries getpeername on a real loopback socket
    SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in bindAddr = makeV4("127.0.0.1", 0);
    int bindAddrLen = kV4Len;
    if (listener != INVALID_SOCKET && ::bind(listener, asSa(bindAddr), kV4Len) == 0 && ::listen(listener, 1) == 0 &&
        ::getsockname(listener, reinterpret_cast<sockaddr*>(&bindAddr), &bindAddrLen) == 0) {
        SOCKET client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        const bool connected = client != INVALID_SOCKET && ::connect(client, asSa(bindAddr), kV4Len) == 0;
        g_mockAcceptUseReal = true;
        SOCKET accepted = connected ? fnAccept(listener, nullptr, nullptr) : INVALID_SOCKET;
        check(accepted != INVALID_SOCKET, "IAT accept(nullptr, nullptr) allows loopback peer via getpeername");
        if (accepted != INVALID_SOCKET) closesocket(accepted);
        if (client != INVALID_SOCKET) closesocket(client);
    } else {
        check(false, "failed to create loopback listener for accept(nullptr) test");
    }
    if (listener != INVALID_SOCKET) closesocket(listener);

    // Switch to lan policy and verify RFC1918 connect passes while public IP still fails
    olp::guard::setNetPolicy(OLP_NET_LAN);
    const auto lan4 = makeV4("192.168.1.42", 4000);
    check(fnConnect(INVALID_SOCKET, asSa(lan4), kV4Len) == 0 && g_mockConnectCalls == 1,
          "IAT connect(192.168.1.42:4000) allowed in lan mode");
    check(fnConnect(INVALID_SOCKET, asSa(pub1), kV4Len) == SOCKET_ERROR && WSAGetLastError() == WSAEACCES &&
              g_mockConnectCalls == 1,
          "IAT connect(1.1.1.1:443) still refused in lan mode");

    olp::host::removeImageGuard();
    bool allRestored = true;
    for (int i = 0; i < 10; ++i) {
        if (iat[i] != originals[i]) allRestored = false;
    }
    check(allRestored, "removeImageGuard restores all IAT slots");
}

int g_dummyCalls = 0;
int dummyA() { return ++g_dummyCalls; }
int dummyB() { return ++g_dummyCalls; }
int dummyC() { return ++g_dummyCalls; }
int dummyD() { return ++g_dummyCalls; }
int dummyE() { return ++g_dummyCalls; }
int dummyF() { return ++g_dummyCalls; }
int dummyG() { return ++g_dummyCalls; }
int dummyH() { return ++g_dummyCalls; }
int dummyI() { return ++g_dummyCalls; }

uint64_t exportBits(const wchar_t* module, const char* name) {
    const HMODULE mod = GetModuleHandleW(module);
    return mod ? fnBits(reinterpret_cast<const void*>(GetProcAddress(mod, name))) : 0;
}

void testProcessLaunchRefusal() {
    using CreateProcessAFn = BOOL(WINAPI*)(LPCSTR, LPSTR, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES, BOOL, DWORD,
                                           LPVOID, LPCSTR, LPSTARTUPINFOA, LPPROCESS_INFORMATION);
    using CreateProcessWFn = BOOL(WINAPI*)(LPCWSTR, LPWSTR, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES, BOOL, DWORD,
                                           LPVOID, LPCWSTR, LPSTARTUPINFOW, LPPROCESS_INFORMATION);
    using WinExecFn = UINT(WINAPI*)(LPCSTR, UINT);
    using ShellExecuteAFn = HINSTANCE(WINAPI*)(HWND, LPCSTR, LPCSTR, LPCSTR, LPCSTR, INT);
    using ShellExecuteWFn = HINSTANCE(WINAPI*)(HWND, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, INT);
    using ShellExecuteExAFn = BOOL(WINAPI*)(SHELLEXECUTEINFOA*);
    using ShellExecuteExWFn = BOOL(WINAPI*)(SHELLEXECUTEINFOW*);

    LoadLibraryW(L"shell32.dll");
    const uint64_t realCreateProcessW = exportBits(L"kernel32.dll", "CreateProcessW");
    const uint64_t realShellExecuteW = exportBits(L"shell32.dll", "ShellExecuteW");
    check(realCreateProcessW && realShellExecuteW, "real CreateProcessW and ShellExecuteW resolve in the test process");

    // Same shape as the hosted D2R image: KERNEL32 process APIs by name through D2RCore.dll, a second D2RCore.dll by ordinal.
    SyntheticPe pe;
    uint64_t* core = pe.add("D2RCore.dll", {
        {"CreateProcessA", 0, fnBits(&dummyA)},
        {"CreateProcessW", 0, fnBits(&dummyB)},
        {"WinExec", 0, fnBits(&dummyC)},
        {"GetCurrentProcessId", 0, fnBits(&dummyD)},
    });
    uint64_t* shell = pe.add("SHELL32.dll", {
        {"ShellExecuteA", 0, fnBits(&dummyE)},
        {"ShellExecuteW", 0, fnBits(&dummyF)},
        {"ShellExecuteExA", 0, fnBits(&dummyG)},
        {"ShellExecuteExW", 0, fnBits(&dummyH)},
        {"SHGetFolderPathW", 0, fnBits(&dummyI)},
        {nullptr, 0x4A, realShellExecuteW},
    });
    uint64_t* kernel = pe.add("KERNEL32.dll", {{"CreateProcessW", 0, realCreateProcessW}});
    uint64_t* coreOrd = pe.add("D2RCore.dll", {
        {nullptr, 2030, realCreateProcessW},
        {nullptr, 1173, fnBits(&dummyD)},
    });
    const std::vector<uint64_t> before[] = {{core, core + 4}, {shell, shell + 6}, {kernel, kernel + 1},
                                            {coreOrd, coreOrd + 2}};

    std::string err;
    olp::host::ImageGuardSlots slots;
    const bool installed = olp::host::installImageGuard(pe.image.data(), pe.image.size(), OLP_NET_LOOPBACK, slots, err);
    check(installed && err.empty() && slots.processLaunch == 10 && slots.socket == 0,
          "installImageGuard patches 10 process-launch slots (by name in D2RCore/SHELL32/KERNEL32, by ordinal by address)");
    check(core[3] == before[0][3] && shell[4] == before[1][4] && coreOrd[1] == before[3][1],
          "non-launch imports in the same descriptors stay untouched");
    check(coreOrd[0] != realCreateProcessW && shell[5] != realShellExecuteW && kernel[0] != realCreateProcessW,
          "slots bound to the real CreateProcessW/ShellExecuteW (by ordinal too) no longer reach them");

    const uint64_t refusals0 = olp::host::processLaunchRefusals();
    SetLastError(0);
    wchar_t cmdW[] = L"BlizzardError.exe --crash\n\"x\"";
    check(!reinterpret_cast<CreateProcessWFn>(core[1])(L"C:\\Game\\BlizzardError.exe", cmdW, nullptr, nullptr, FALSE,
                                                       0, nullptr, nullptr, nullptr, nullptr) &&
              GetLastError() == ERROR_ACCESS_DENIED,
          "IAT CreateProcessW refused: FALSE + ERROR_ACCESS_DENIED");
    check(olp::host::processLaunchRefusals() == refusals0 + 1, "CreateProcessW refusal increments the blocked count");
    check(olp::host::g_lastLog.find("[OLP-GUARD] dc4 refused CreateProcessW") != std::string::npos &&
              olp::host::g_lastLog.find("BlizzardError.exe --crash??x?") != std::string::npos &&
              olp::host::g_lastLog.find('\n') == std::string::npos,
          "CreateProcessW refusal is logged with a sanitised target and command line");

    SetLastError(0);
    char cmdA[] = "werfault.exe";
    check(!reinterpret_cast<CreateProcessAFn>(core[0])(nullptr, cmdA, nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                                                       nullptr, nullptr) &&
              GetLastError() == ERROR_ACCESS_DENIED && olp::host::processLaunchRefusals() == refusals0 + 2,
          "IAT CreateProcessA refused: FALSE + ERROR_ACCESS_DENIED, count incremented");
    SetLastError(0);
    check(reinterpret_cast<WinExecFn>(core[2])("cmd.exe /c calc", SW_HIDE) == 0 &&
              GetLastError() == ERROR_ACCESS_DENIED && olp::host::processLaunchRefusals() == refusals0 + 3,
          "IAT WinExec refused: 0 + ERROR_ACCESS_DENIED, count incremented");

    SetLastError(0);
    const INT_PTR seA = reinterpret_cast<INT_PTR>(
        reinterpret_cast<ShellExecuteAFn>(shell[0])(nullptr, "open", "https://example.invalid/", nullptr, nullptr, 1));
    check(seA == SE_ERR_ACCESSDENIED && GetLastError() == ERROR_ACCESS_DENIED &&
              olp::host::processLaunchRefusals() == refusals0 + 4,
          "IAT ShellExecuteA refused: SE_ERR_ACCESSDENIED (<= 32) + ERROR_ACCESS_DENIED");
    SetLastError(0);
    const INT_PTR seW = reinterpret_cast<INT_PTR>(
        reinterpret_cast<ShellExecuteWFn>(shell[1])(nullptr, L"open", L"https://example.invalid/", nullptr, nullptr, 1));
    check(seW == SE_ERR_ACCESSDENIED && GetLastError() == ERROR_ACCESS_DENIED &&
              olp::host::processLaunchRefusals() == refusals0 + 5,
          "IAT ShellExecuteW refused: SE_ERR_ACCESSDENIED (<= 32) + ERROR_ACCESS_DENIED");

    SHELLEXECUTEINFOA infoA{};
    infoA.cbSize = sizeof infoA;
    infoA.lpFile = "BlizzardError.exe";
    infoA.hProcess = reinterpret_cast<HANDLE>(0x1);
    SetLastError(0);
    check(!reinterpret_cast<ShellExecuteExAFn>(shell[2])(&infoA) && GetLastError() == ERROR_ACCESS_DENIED &&
              reinterpret_cast<INT_PTR>(infoA.hInstApp) == SE_ERR_ACCESSDENIED && infoA.hProcess == nullptr &&
              olp::host::processLaunchRefusals() == refusals0 + 6,
          "IAT ShellExecuteExA refused: FALSE, ERROR_ACCESS_DENIED, hInstApp=SE_ERR_ACCESSDENIED, no hProcess");
    SHELLEXECUTEINFOW infoW{};
    infoW.cbSize = sizeof infoW;
    infoW.lpFile = L"https://example.invalid/report";
    infoW.hProcess = reinterpret_cast<HANDLE>(0x1);
    SetLastError(0);
    check(!reinterpret_cast<ShellExecuteExWFn>(shell[3])(&infoW) && GetLastError() == ERROR_ACCESS_DENIED &&
              reinterpret_cast<INT_PTR>(infoW.hInstApp) == SE_ERR_ACCESSDENIED && infoW.hProcess == nullptr &&
              olp::host::processLaunchRefusals() == refusals0 + 7,
          "IAT ShellExecuteExW refused: FALSE, ERROR_ACCESS_DENIED, hInstApp=SE_ERR_ACCESSDENIED, no hProcess");
    SetLastError(0);
    check(!reinterpret_cast<ShellExecuteExWFn>(shell[3])(nullptr) && GetLastError() == ERROR_ACCESS_DENIED,
          "IAT ShellExecuteExW(nullptr) refused without touching memory");

    SetLastError(0);
    wchar_t cmdOrd[] = L"BlizzardError.exe";
    check(!reinterpret_cast<CreateProcessWFn>(coreOrd[0])(nullptr, cmdOrd, nullptr, nullptr, FALSE, 0, nullptr,
                                                          nullptr, nullptr, nullptr) &&
              GetLastError() == ERROR_ACCESS_DENIED,
          "D2RCore ordinal slot bound to CreateProcessW refused");
    check(reinterpret_cast<INT_PTR>(reinterpret_cast<ShellExecuteWFn>(shell[5])(nullptr, nullptr, L"x.exe", nullptr,
                                                                                 nullptr, 1)) == SE_ERR_ACCESSDENIED,
          "SHELL32 ordinal slot bound to ShellExecuteW refused");
    check(g_dummyCalls == 0, "no refused launch reaches the original import");

    olp::host::g_logLines = 0;
    const uint64_t burst0 = olp::host::processLaunchRefusals();
    for (int i = 0; i < 40; ++i) reinterpret_cast<WinExecFn>(core[2])("loop.exe", SW_HIDE);
    const int expectedLines = burst0 >= 16 ? 0 : static_cast<int>(16 - burst0) + 1;
    check(olp::host::processLaunchRefusals() == burst0 + 40 && olp::host::g_logLines == expectedLines,
          "refusal logging stops after 16 lines plus one notice while every refusal is still counted");

    olp::host::removeImageGuard();
    bool restored = true;
    for (size_t i = 0; i < before[0].size(); ++i) restored = restored && core[i] == before[0][i];
    for (size_t i = 0; i < before[1].size(); ++i) restored = restored && shell[i] == before[1][i];
    restored = restored && kernel[0] == before[2][0];
    for (size_t i = 0; i < before[3].size(); ++i) restored = restored && coreOrd[i] == before[3][i];
    check(restored, "removeImageGuard restores every process-launch slot");

    SyntheticPe none;
    none.add("KERNEL32.dll", {{"GetCurrentProcessId", 0, fnBits(&dummyD)}});
    check(olp::host::installImageGuard(none.image.data(), none.image.size(), OLP_NET_LOOPBACK, slots, err) &&
              slots.processLaunch == 0 && slots.socket == 0,
          "an image without process-launch imports reports zero proc slots");
    olp::host::removeImageGuard();
}

// Bound-IAT-only descriptors: entries are addresses, matched only against the real guarded exports.
void testBoundOnlyDescriptors() {
    using CreateProcessWFn = BOOL(WINAPI*)(LPCWSTR, LPWSTR, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES, BOOL, DWORD,
                                           LPVOID, LPCWSTR, LPSTARTUPINFOW, LPPROCESS_INFORMATION);
    using ConnectFn = int(WSAAPI*)(SOCKET, const sockaddr*, int);
    const uint64_t realCreateProcessW = exportBits(L"kernel32.dll", "CreateProcessW");
    const uint64_t realConnect = exportBits(L"ws2_32.dll", "connect");
    const uint64_t realGetTickCount = exportBits(L"kernel32.dll", "GetTickCount");
    constexpr uint64_t kHighAddress = 0x00007FF812345678ull;  // as a name RVA this points far outside the image
    check(realCreateProcessW && realConnect && realGetTickCount, "real CreateProcessW, connect and GetTickCount resolve");

    SyntheticPe pe;
    uint64_t* kernel = pe.add("KERNEL32.dll", {
        {nullptr, 0, realGetTickCount},
        {nullptr, 0, realCreateProcessW},
        {nullptr, 0, kHighAddress},
    }, true);
    uint64_t* ws2 = pe.add("WS2_32.dll", {
        {nullptr, 0, realConnect},
        {nullptr, 0, kHighAddress},
    }, true);
    uint64_t* other = pe.add("D2RCore.dll", {{nullptr, 0, fnBits(&dummyD)}, {nullptr, 0, realConnect}}, true);

    std::string err;
    olp::host::ImageGuardSlots slots;
    const bool installed = olp::host::installImageGuard(pe.image.data(), pe.image.size(), OLP_NET_LOOPBACK, slots, err);
    check(installed && err.empty() && slots.processLaunch == 1 && slots.socket == 2,
          "bound-only descriptors: CreateProcessW and both connect slots are guarded by address");
    check(kernel[0] == realGetTickCount && kernel[2] == kHighAddress && ws2[1] == kHighAddress &&
              other[0] == fnBits(&dummyD),
          "bound-only GetTickCount, an arbitrary high address and an unrelated function stay untouched");
    check(kernel[1] != realCreateProcessW && ws2[0] != realConnect && other[1] != realConnect,
          "bound-only CreateProcessW and connect slots no longer reach the real exports");

    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    wchar_t cmd[] = L"BlizzardError.exe";
    SetLastError(0);
    check(!reinterpret_cast<CreateProcessWFn>(kernel[1])(nullptr, cmd, nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                                                         &si, &pi) &&
              GetLastError() == ERROR_ACCESS_DENIED,
          "bound-only CreateProcessW slot refuses with ERROR_ACCESS_DENIED");
    const sockaddr_in pub = makeV4("1.1.1.1", 443);
    check(reinterpret_cast<ConnectFn>(ws2[0])(INVALID_SOCKET, asSa(pub), kV4Len) == SOCKET_ERROR,
          "bound-only connect slot refuses a public address in loopback");

    olp::host::removeImageGuard();
    check(kernel[1] == realCreateProcessW && ws2[0] == realConnect && other[1] == realConnect,
          "removeImageGuard restores the bound-only slots");
}

}  // namespace

int main() {
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        std::printf("FAIL WSAStartup failed\n");
        return 1;
    }

    testClassification();
    testPolicyMatrix();
    testSyntheticPeIatHooks();
    testProcessLaunchRefusal();
    testBoundOnlyDescriptors();

    WSACleanup();
    std::printf("%s image_guard_test (%d failures)\n", g_failures ? "FAIL" : "PASS", g_failures);
    return g_failures ? 1 : 0;
}
