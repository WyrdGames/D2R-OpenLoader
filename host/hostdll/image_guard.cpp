// PRIVATE. DC-4 import guard: WS2_32 loopback/LAN socket policy and refusal of every process-launch import.

#include "host_internal.hpp"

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

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <iterator>

namespace olp::guard {
namespace {

constexpr uint16_t kLanBroadcastPort = 8086;

std::atomic<uint32_t> g_netPolicy{OLP_NET_LOOPBACK};

bool isIpv4Mapped(const uint8_t b[16]) noexcept {
    static constexpr uint8_t kPrefix[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF};
    return std::memcmp(b, kPrefix, 12) == 0;
}

uint32_t v4FromMapped(const uint8_t b[16]) noexcept {
    return (static_cast<uint32_t>(b[12]) << 24) | (static_cast<uint32_t>(b[13]) << 16) |
           (static_cast<uint32_t>(b[14]) << 8) | static_cast<uint32_t>(b[15]);
}

bool isLoopbackV4(uint32_t ip) noexcept {
    return (ip >> 24) == 127u;
}

bool isPrivateLanV4(uint32_t ip) noexcept {
    if (ip == 0xFFFFFFFFu || (ip & 0xF0000000u) == 0xE0000000u) return false;
    return (ip & 0xFF000000u) == 0x0A000000u || (ip & 0xFFF00000u) == 0xAC100000u ||
           (ip & 0xFFFF0000u) == 0xC0A80000u || (ip & 0xFFFF0000u) == 0xA9FE0000u;
}

bool isWildcard(const sockaddr* addr, int len) noexcept {
    if (!addr) return false;
    if (addr->sa_family == AF_INET && len >= static_cast<int>(sizeof(sockaddr_in))) {
        return reinterpret_cast<const sockaddr_in*>(addr)->sin_addr.s_addr == INADDR_ANY;
    }
    if (addr->sa_family == AF_INET6 && len >= static_cast<int>(sizeof(sockaddr_in6))) {
        static constexpr uint8_t kAny[16] = {};
        return std::memcmp(reinterpret_cast<const sockaddr_in6*>(addr)->sin6_addr.u.Byte, kAny, 16) == 0;
    }
    return false;
}

bool isBroadcastV4(const sockaddr* addr, int len) noexcept {
    if (!addr) return false;
    if (addr->sa_family == AF_INET && len >= static_cast<int>(sizeof(sockaddr_in))) {
        return reinterpret_cast<const sockaddr_in*>(addr)->sin_addr.s_addr == INADDR_BROADCAST;
    }
    if (addr->sa_family == AF_INET6 && len >= static_cast<int>(sizeof(sockaddr_in6))) {
        const uint8_t* b = reinterpret_cast<const sockaddr_in6*>(addr)->sin6_addr.u.Byte;
        return isIpv4Mapped(b) && v4FromMapped(b) == 0xFFFFFFFFu;
    }
    return false;
}

uint16_t extractPort(const sockaddr* addr, int len) noexcept {
    if (!addr) return 0;
    if (addr->sa_family == AF_INET && len >= static_cast<int>(sizeof(sockaddr_in))) {
        return _byteswap_ushort(reinterpret_cast<const sockaddr_in*>(addr)->sin_port);
    }
    if (addr->sa_family == AF_INET6 && len >= static_cast<int>(sizeof(sockaddr_in6))) {
        return _byteswap_ushort(reinterpret_cast<const sockaddr_in6*>(addr)->sin6_port);
    }
    return 0;
}

bool isIpFamily(const sockaddr* addr) noexcept {
    return addr && (addr->sa_family == AF_INET || addr->sa_family == AF_INET6);
}

bool hasMinIpLen(const sockaddr* addr, int len) noexcept {
    if (!addr) return false;
    if (addr->sa_family == AF_INET) return len >= static_cast<int>(sizeof(sockaddr_in));
    if (addr->sa_family == AF_INET6) return len >= static_cast<int>(sizeof(sockaddr_in6));
    return true;
}

}  // namespace

bool isLoopback(const sockaddr* addr, int len) noexcept {
    if (!addr) return false;
    if (addr->sa_family == AF_INET && len >= static_cast<int>(sizeof(sockaddr_in))) {
        const auto* in = reinterpret_cast<const sockaddr_in*>(addr);
        return isLoopbackV4(_byteswap_ulong(in->sin_addr.s_addr));
    }
    if (addr->sa_family == AF_INET6 && len >= static_cast<int>(sizeof(sockaddr_in6))) {
        const uint8_t* b = reinterpret_cast<const sockaddr_in6*>(addr)->sin6_addr.u.Byte;
        static constexpr uint8_t kLoop[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
        if (std::memcmp(b, kLoop, 16) == 0) return true;
        return isIpv4Mapped(b) && isLoopbackV4(v4FromMapped(b));
    }
    return false;
}

bool isPrivateLan(const sockaddr* addr, int len) noexcept {
    if (!addr) return false;
    if (addr->sa_family == AF_INET && len >= static_cast<int>(sizeof(sockaddr_in))) {
        const auto* in = reinterpret_cast<const sockaddr_in*>(addr);
        return isPrivateLanV4(_byteswap_ulong(in->sin_addr.s_addr));
    }
    if (addr->sa_family == AF_INET6 && len >= static_cast<int>(sizeof(sockaddr_in6))) {
        const uint8_t* b = reinterpret_cast<const sockaddr_in6*>(addr)->sin6_addr.u.Byte;
        if (isIpv4Mapped(b)) return isPrivateLanV4(v4FromMapped(b));
        if (b[0] == 0xFFu) return false;
        if (b[0] == 0xFEu && (b[1] & 0xC0u) == 0x80u) return true;
        if ((b[0] & 0xFEu) == 0xFCu) return true;
    }
    return false;
}

bool isAllowedPeer(const sockaddr* addr, int len, olp_net_policy policy) noexcept {
    if (policy == OLP_NET_LOOPBACK) return isLoopback(addr, len);
    if (policy == OLP_NET_LAN) return isLoopback(addr, len) || isPrivateLan(addr, len);
    return false;
}

BindDecision evaluateBind(const sockaddr* addr, int len, olp_net_policy policy) noexcept {
    if (!addr || !isIpFamily(addr)) return {BindAction::Allow, 0};
    if (!hasMinIpLen(addr, len)) return {BindAction::Refuse, WSAEACCES};

    if (policy == OLP_NET_LOOPBACK) {
        if (isWildcard(addr, len)) return {BindAction::RewriteToLoopback, 0};
        if (isLoopback(addr, len)) return {BindAction::Allow, 0};
        return {BindAction::Refuse, WSAEACCES};
    }
    if (policy == OLP_NET_LAN) {
        if (extractPort(addr, len) == kLanBroadcastPort) {
            if (isWildcard(addr, len)) return {BindAction::RewriteToLoopback, 0};
            if (isLoopback(addr, len)) return {BindAction::Allow, 0};
            return {BindAction::Refuse, WSAEACCES};
        }
        if (isWildcard(addr, len) || isAllowedPeer(addr, len, policy)) return {BindAction::Allow, 0};
        return {BindAction::Refuse, WSAEACCES};
    }
    return {BindAction::Refuse, WSAEACCES};
}

PeerDecision evaluateConnect(const sockaddr* addr, int len, olp_net_policy policy) noexcept {
    if (!addr) return {false, WSAEACCES};
    if (!isIpFamily(addr)) return {true, 0};
    if (!hasMinIpLen(addr, len)) return {false, WSAEACCES};
    if (extractPort(addr, len) == kLanBroadcastPort && !isLoopback(addr, len)) return {false, WSAEACCES};
    if (isAllowedPeer(addr, len, policy)) return {true, 0};
    return {false, WSAEACCES};
}

PeerDecision evaluateSendTo(const sockaddr* addr, int len, olp_net_policy policy) noexcept {
    if (!addr || !isIpFamily(addr)) return {true, 0};
    if (!hasMinIpLen(addr, len)) return {false, WSAEACCES};
    if (extractPort(addr, len) == kLanBroadcastPort && !isLoopback(addr, len)) return {false, WSAEACCES};
    if (isBroadcastV4(addr, len)) return {false, WSAEACCES};
    if (!isAllowedPeer(addr, len, policy)) return {false, WSAEACCES};
    return {true, 0};
}

PeerDecision evaluateAcceptPeer(const sockaddr* addr, int len, olp_net_policy policy) noexcept {
    if (!addr) return {false, WSAEACCES};
    if (!isIpFamily(addr)) return {true, 0};
    if (!hasMinIpLen(addr, len)) return {false, WSAEACCES};
    if (isAllowedPeer(addr, len, policy)) return {true, 0};
    return {false, WSAEACCES};
}

PeerDecision evaluateHostLookupA(const char* nodeName, bool allowNullPassive, olp_net_policy policy) noexcept {
    if (!nodeName) return allowNullPassive ? PeerDecision{true, 0} : PeerDecision{false, WSAHOST_NOT_FOUND};
    if (nodeName[0] == '\0') return {false, WSAHOST_NOT_FOUND};
    if (_stricmp(nodeName, "localhost") == 0) return {true, 0};

    sockaddr_in in{};
    in.sin_family = AF_INET;
    if (inet_pton(AF_INET, nodeName, &in.sin_addr) == 1) {
        const bool ok = isAllowedPeer(reinterpret_cast<const sockaddr*>(&in), static_cast<int>(sizeof(in)), policy);
        return ok ? PeerDecision{true, 0} : PeerDecision{false, WSAHOST_NOT_FOUND};
    }

    char v6Buf[128];
    const char* pct = std::strchr(nodeName, '%');
    const size_t v6Len = pct ? static_cast<size_t>(pct - nodeName) : std::strlen(nodeName);
    if (v6Len > 0 && v6Len < sizeof(v6Buf)) {
        std::memcpy(v6Buf, nodeName, v6Len);
        v6Buf[v6Len] = '\0';
        sockaddr_in6 in6{};
        in6.sin6_family = AF_INET6;
        if (inet_pton(AF_INET6, v6Buf, &in6.sin6_addr) == 1) {
            const bool ok =
                isAllowedPeer(reinterpret_cast<const sockaddr*>(&in6), static_cast<int>(sizeof(in6)), policy);
            return ok ? PeerDecision{true, 0} : PeerDecision{false, WSAHOST_NOT_FOUND};
        }
    }
    return {false, WSAHOST_NOT_FOUND};
}

PeerDecision evaluateHostLookupW(const wchar_t* nodeName, bool allowNullPassive, olp_net_policy policy) noexcept {
    if (!nodeName) return allowNullPassive ? PeerDecision{true, 0} : PeerDecision{false, WSAHOST_NOT_FOUND};
    char ascii[128];
    size_t i = 0;
    for (; nodeName[i] != L'\0'; ++i) {
        if (i + 1 >= sizeof(ascii) || nodeName[i] > 0x7F) return {false, WSAHOST_NOT_FOUND};
        ascii[i] = static_cast<char>(nodeName[i]);
    }
    ascii[i] = '\0';
    return evaluateHostLookupA(ascii, allowNullPassive, policy);
}

void setNetPolicy(olp_net_policy policy) noexcept {
    g_netPolicy.store(static_cast<uint32_t>(policy), std::memory_order_release);
}

olp_net_policy netPolicy() noexcept {
    return static_cast<olp_net_policy>(g_netPolicy.load(std::memory_order_acquire));
}

}  // namespace olp::guard

namespace olp::host {
namespace {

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

AcceptFn g_accept = nullptr;
BindFn g_bind = nullptr;
ConnectFn g_connect = nullptr;
WsaConnectFn g_wsaConnect = nullptr;
SendToFn g_sendTo = nullptr;
WsaSendToFn g_wsaSendTo = nullptr;
GetAddrInfoAFn g_getAddrInfoA = nullptr;
GetAddrInfoWFn g_getAddrInfoW = nullptr;
GetHostByNameFn g_getHostByName = nullptr;

struct PatchedSlot {
    uint64_t* slot;
    uint64_t original;
    uint64_t guard;
};
std::vector<PatchedSlot> g_patched;

const char* policyLabel(olp_net_policy policy) noexcept {
    return policy == OLP_NET_LAN ? "lan" : "loopback";
}

int refuseSocketOp(const char* what, int errCode) {
    logf(OL_LOG_WARN, "DC-4: refused %s (policy=%s, err=%d)", what, policyLabel(olp::guard::netPolicy()), errCode);
    WSASetLastError(errCode);
    return SOCKET_ERROR;
}

int WSAAPI guardBind(SOCKET s, const sockaddr* name, int len) {
    const olp::guard::BindDecision d = olp::guard::evaluateBind(name, len, olp::guard::netPolicy());
    if (d.action == olp::guard::BindAction::Refuse) return refuseSocketOp("bind", d.errorCode);
    if (d.action == olp::guard::BindAction::RewriteToLoopback) {
        if (name->sa_family == AF_INET) {
            sockaddr_in in = *reinterpret_cast<const sockaddr_in*>(name);
            in.sin_addr.s_addr = _byteswap_ulong(INADDR_LOOPBACK);
            return g_bind(s, reinterpret_cast<const sockaddr*>(&in), static_cast<int>(sizeof(in)));
        }
        if (name->sa_family == AF_INET6) {
            sockaddr_in6 in6 = *reinterpret_cast<const sockaddr_in6*>(name);
            std::memset(in6.sin6_addr.u.Byte, 0, 16);
            in6.sin6_addr.u.Byte[15] = 1;
            return g_bind(s, reinterpret_cast<const sockaddr*>(&in6), static_cast<int>(sizeof(in6)));
        }
    }
    return g_bind(s, name, len);
}

int WSAAPI guardConnect(SOCKET s, const sockaddr* name, int len) {
    const olp::guard::PeerDecision d = olp::guard::evaluateConnect(name, len, olp::guard::netPolicy());
    if (!d.allow) return refuseSocketOp("connect", d.errorCode);
    return g_connect(s, name, len);
}

int WSAAPI guardWsaConnect(SOCKET s, const sockaddr* name, int len, LPWSABUF callerData, LPWSABUF calleeData,
                           LPQOS sqos, LPQOS gqos) {
    const olp::guard::PeerDecision d = olp::guard::evaluateConnect(name, len, olp::guard::netPolicy());
    if (!d.allow) return refuseSocketOp("WSAConnect", d.errorCode);
    return g_wsaConnect(s, name, len, callerData, calleeData, sqos, gqos);
}

int WSAAPI guardSendTo(SOCKET s, const char* buf, int len, int flags, const sockaddr* to, int tolen) {
    const olp::guard::PeerDecision d = olp::guard::evaluateSendTo(to, tolen, olp::guard::netPolicy());
    if (!d.allow) return refuseSocketOp("sendto", d.errorCode);
    return g_sendTo(s, buf, len, flags, to, tolen);
}

int WSAAPI guardWsaSendTo(SOCKET s, LPWSABUF bufs, DWORD count, LPDWORD sent, DWORD flags, const sockaddr* to,
                          int tolen, LPWSAOVERLAPPED ov, LPWSAOVERLAPPED_COMPLETION_ROUTINE cr) {
    const olp::guard::PeerDecision d = olp::guard::evaluateSendTo(to, tolen, olp::guard::netPolicy());
    if (!d.allow) return refuseSocketOp("WSASendTo", d.errorCode);
    return g_wsaSendTo(s, bufs, count, sent, flags, to, tolen, ov, cr);
}

INT WSAAPI guardGetAddrInfoA(PCSTR pNodeName, PCSTR pServiceName, const ADDRINFOA* pHints, PADDRINFOA* ppResult) {
    const olp::guard::PeerDecision d = olp::guard::evaluateHostLookupA(pNodeName, true, olp::guard::netPolicy());
    if (!d.allow) {
        if (ppResult) *ppResult = nullptr;
        logf(OL_LOG_WARN, "DC-4: refused getaddrinfo for '%s' (policy=%s, err=%d)", pNodeName ? pNodeName : "(null)",
             policyLabel(olp::guard::netPolicy()), d.errorCode);
        WSASetLastError(d.errorCode);
        return d.errorCode;
    }
    return g_getAddrInfoA(pNodeName, pServiceName, pHints, ppResult);
}

INT WSAAPI guardGetAddrInfoW(PCWSTR pNodeName, PCWSTR pServiceName, const ADDRINFOW* pHints, PADDRINFOW* ppResult) {
    const olp::guard::PeerDecision d = olp::guard::evaluateHostLookupW(pNodeName, true, olp::guard::netPolicy());
    if (!d.allow) {
        if (ppResult) *ppResult = nullptr;
        logf(OL_LOG_WARN, "DC-4: refused GetAddrInfoW (policy=%s, err=%d)", policyLabel(olp::guard::netPolicy()),
             d.errorCode);
        WSASetLastError(d.errorCode);
        return d.errorCode;
    }
    return g_getAddrInfoW(pNodeName, pServiceName, pHints, ppResult);
}

hostent* WSAAPI guardGetHostByName(const char* name) {
    const olp::guard::PeerDecision d = olp::guard::evaluateHostLookupA(name, false, olp::guard::netPolicy());
    if (!d.allow) {
        logf(OL_LOG_WARN, "DC-4: refused gethostbyname for '%s' (policy=%s, err=%d)", name ? name : "(null)",
             policyLabel(olp::guard::netPolicy()), d.errorCode);
        WSASetLastError(d.errorCode);
        return nullptr;
    }
    return g_getHostByName(name);
}

SOCKET WSAAPI guardAccept(SOCKET s, sockaddr* addr, int* addrlen) {
    const SOCKET client = g_accept(s, addr, addrlen);
    if (client == INVALID_SOCKET) return INVALID_SOCKET;

    sockaddr_storage peerStorage{};
    const sockaddr* peer = nullptr;
    int peerLen = 0;
    if (addr && addrlen && *addrlen > 0) {
        peer = addr;
        peerLen = *addrlen;
    } else {
        int storageLen = static_cast<int>(sizeof(peerStorage));
        if (getpeername(client, reinterpret_cast<sockaddr*>(&peerStorage), &storageLen) == 0 && storageLen > 0) {
            peer = reinterpret_cast<const sockaddr*>(&peerStorage);
            peerLen = storageLen;
        }
    }

    const olp::guard::PeerDecision d = olp::guard::evaluateAcceptPeer(peer, peerLen, olp::guard::netPolicy());
    if (!d.allow) {
        logf(OL_LOG_WARN, "DC-4: refused accept from disallowed peer (policy=%s, err=%d)",
             policyLabel(olp::guard::netPolicy()), d.errorCode);
        closesocket(client);
        WSASetLastError(d.errorCode);
        return INVALID_SOCKET;
    }
    return client;
}

bool writeSlot(uint64_t* slot, uint64_t value) {
    DWORD old = 0;
    if (!VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &old)) return false;
    *slot = value;
    DWORD ignored = 0;
    VirtualProtect(slot, sizeof *slot, old, &ignored);
    return true;
}

// WS2_32 ordinals: accept 1, bind 2, connect 4, sendto 20, gethostbyname 52.
uint64_t guardFor(const char* name, uint16_t ordinal, uint64_t current) {
    if ((name && std::strcmp(name, "accept") == 0) || (!name && ordinal == 1)) {
        if (current != reinterpret_cast<uint64_t>(&guardAccept)) g_accept = reinterpret_cast<AcceptFn>(current);
        return reinterpret_cast<uint64_t>(&guardAccept);
    }
    if ((name && std::strcmp(name, "bind") == 0) || (!name && ordinal == 2)) {
        if (current != reinterpret_cast<uint64_t>(&guardBind)) g_bind = reinterpret_cast<BindFn>(current);
        return reinterpret_cast<uint64_t>(&guardBind);
    }
    if ((name && std::strcmp(name, "connect") == 0) || (!name && ordinal == 4)) {
        if (current != reinterpret_cast<uint64_t>(&guardConnect)) g_connect = reinterpret_cast<ConnectFn>(current);
        return reinterpret_cast<uint64_t>(&guardConnect);
    }
    if (name && std::strcmp(name, "WSAConnect") == 0) {
        if (current != reinterpret_cast<uint64_t>(&guardWsaConnect))
            g_wsaConnect = reinterpret_cast<WsaConnectFn>(current);
        return reinterpret_cast<uint64_t>(&guardWsaConnect);
    }
    if ((name && std::strcmp(name, "sendto") == 0) || (!name && ordinal == 20)) {
        if (current != reinterpret_cast<uint64_t>(&guardSendTo)) g_sendTo = reinterpret_cast<SendToFn>(current);
        return reinterpret_cast<uint64_t>(&guardSendTo);
    }
    if (name && std::strcmp(name, "WSASendTo") == 0) {
        if (current != reinterpret_cast<uint64_t>(&guardWsaSendTo))
            g_wsaSendTo = reinterpret_cast<WsaSendToFn>(current);
        return reinterpret_cast<uint64_t>(&guardWsaSendTo);
    }
    if (name && std::strcmp(name, "getaddrinfo") == 0) {
        if (current != reinterpret_cast<uint64_t>(&guardGetAddrInfoA))
            g_getAddrInfoA = reinterpret_cast<GetAddrInfoAFn>(current);
        return reinterpret_cast<uint64_t>(&guardGetAddrInfoA);
    }
    if (name && std::strcmp(name, "GetAddrInfoW") == 0) {
        if (current != reinterpret_cast<uint64_t>(&guardGetAddrInfoW))
            g_getAddrInfoW = reinterpret_cast<GetAddrInfoWFn>(current);
        return reinterpret_cast<uint64_t>(&guardGetAddrInfoW);
    }
    if ((name && std::strcmp(name, "gethostbyname") == 0) || (!name && ordinal == 52)) {
        if (current != reinterpret_cast<uint64_t>(&guardGetHostByName))
            g_getHostByName = reinterpret_cast<GetHostByNameFn>(current);
        return reinterpret_cast<uint64_t>(&guardGetHostByName);
    }
    return 0;
}

// ---- process launch (crash reporter, external URLs, helper executables) ----------------------

constexpr uint32_t kLaunchLogLimit = 16;
std::atomic<uint64_t> g_launchRefusals{0};

template <typename Char>
std::string printable(const Char* text) {
    if (!text) return "(null)";
    std::string out;
    for (size_t i = 0; text[i] && out.size() < 200; ++i) {
        const auto c = static_cast<uint32_t>(text[i]);
        out.push_back(c >= 0x20 && c < 0x7F && c != '"' ? static_cast<char>(c) : '?');
    }
    if (out.size() >= 200) out += "...";
    return out;
}

template <typename Char>
void refuseLaunch(const char* api, const Char* target, const Char* args) {
    const uint64_t n = g_launchRefusals.fetch_add(1, std::memory_order_acq_rel) + 1;
    if (n <= kLaunchLogLimit) {
        logf(OL_LOG_WARN, "[OLP-GUARD] dc4 refused %s target=\"%s\" args=\"%s\" (refusal %llu)", api,
             printable(target).c_str(), printable(args).c_str(), static_cast<unsigned long long>(n));
        if (n == kLaunchLogLimit) logf(OL_LOG_WARN, "[OLP-GUARD] dc4 further process-launch refusals are not logged");
    }
    SetLastError(ERROR_ACCESS_DENIED);
}

BOOL WINAPI refuseCreateProcessA(LPCSTR app, LPSTR cmd, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES, BOOL, DWORD,
                                 LPVOID, LPCSTR, LPSTARTUPINFOA, LPPROCESS_INFORMATION) {
    refuseLaunch("CreateProcessA", app, cmd);
    return FALSE;
}

BOOL WINAPI refuseCreateProcessW(LPCWSTR app, LPWSTR cmd, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES, BOOL, DWORD,
                                 LPVOID, LPCWSTR, LPSTARTUPINFOW, LPPROCESS_INFORMATION) {
    refuseLaunch("CreateProcessW", app, cmd);
    return FALSE;
}

UINT WINAPI refuseWinExec(LPCSTR cmd, UINT) {
    refuseLaunch("WinExec", cmd, static_cast<LPCSTR>(nullptr));
    return 0;
}

HINSTANCE WINAPI refuseShellExecuteA(HWND, LPCSTR, LPCSTR file, LPCSTR params, LPCSTR, INT) {
    refuseLaunch("ShellExecuteA", file, params);
    return reinterpret_cast<HINSTANCE>(static_cast<INT_PTR>(SE_ERR_ACCESSDENIED));
}

HINSTANCE WINAPI refuseShellExecuteW(HWND, LPCWSTR, LPCWSTR file, LPCWSTR params, LPCWSTR, INT) {
    refuseLaunch("ShellExecuteW", file, params);
    return reinterpret_cast<HINSTANCE>(static_cast<INT_PTR>(SE_ERR_ACCESSDENIED));
}

template <typename Info>
BOOL refuseShellExecuteEx(const char* api, Info* info) {
    const bool sized = info && info->cbSize >= sizeof(Info);
    refuseLaunch(api, sized ? info->lpFile : nullptr, sized ? info->lpParameters : nullptr);
    if (sized) {
        info->hInstApp = reinterpret_cast<HINSTANCE>(static_cast<INT_PTR>(SE_ERR_ACCESSDENIED));
        info->hProcess = nullptr;
    }
    SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
}

BOOL WINAPI refuseShellExecuteExA(SHELLEXECUTEINFOA* info) {
    return refuseShellExecuteEx("ShellExecuteExA", info);
}

BOOL WINAPI refuseShellExecuteExW(SHELLEXECUTEINFOW* info) {
    return refuseShellExecuteEx("ShellExecuteExW", info);
}

struct LaunchApi {
    const char* name;
    const wchar_t* const* modules;  // where the real export lives, to match a slot bound by ordinal or alias
    uint64_t refusal;
};

constexpr const wchar_t* kKernelModules[] = {L"kernel32.dll", L"kernelbase.dll", nullptr};
constexpr const wchar_t* kShellModules[] = {L"shell32.dll", nullptr};

const LaunchApi kLaunchApis[] = {
    {"CreateProcessA", kKernelModules, reinterpret_cast<uint64_t>(&refuseCreateProcessA)},
    {"CreateProcessW", kKernelModules, reinterpret_cast<uint64_t>(&refuseCreateProcessW)},
    {"WinExec", kKernelModules, reinterpret_cast<uint64_t>(&refuseWinExec)},
    {"ShellExecuteA", kShellModules, reinterpret_cast<uint64_t>(&refuseShellExecuteA)},
    {"ShellExecuteW", kShellModules, reinterpret_cast<uint64_t>(&refuseShellExecuteW)},
    {"ShellExecuteExA", kShellModules, reinterpret_cast<uint64_t>(&refuseShellExecuteExA)},
    {"ShellExecuteExW", kShellModules, reinterpret_cast<uint64_t>(&refuseShellExecuteExW)},
};

constexpr size_t kLaunchApiCount = sizeof kLaunchApis / sizeof kLaunchApis[0];
constexpr size_t kMaxLaunchModules = 2;

// Real export addresses, so a slot bound by ordinal or through a forwarder alias is still recognised.
struct LaunchExports {
    uint64_t address[kLaunchApiCount][kMaxLaunchModules] = {};
};

// Never loads a module: an API whose DLL is not in the process cannot already be bound in a slot.
LaunchExports resolveLaunchExports() {
    LaunchExports out;
    for (size_t i = 0; i < kLaunchApiCount; ++i) {
        for (size_t m = 0; m < kMaxLaunchModules && kLaunchApis[i].modules[m]; ++m) {
            const HMODULE mod = GetModuleHandleW(kLaunchApis[i].modules[m]);
            out.address[i][m] = mod ? reinterpret_cast<uint64_t>(GetProcAddress(mod, kLaunchApis[i].name)) : 0;
        }
    }
    return out;
}

// Any descriptor: the image takes KERNEL32 process APIs through D2RCore.dll forwarders, by name or by ordinal.
uint64_t launchRefusalFor(const char* name, uint64_t current, const LaunchExports& exports) {
    for (size_t i = 0; i < kLaunchApiCount; ++i) {
        const LaunchApi& api = kLaunchApis[i];
        if (current == api.refusal || (name && std::strcmp(name, api.name) == 0)) return api.refusal;
        for (uint64_t address : exports.address[i])
            if (address && address == current) return api.refusal;
    }
    return 0;
}

constexpr const char* kSocketApis[] = {"accept",      "bind",         "connect",      "WSAConnect",   "sendto",
                                       "WSASendTo",   "getaddrinfo",  "GetAddrInfoW", "gethostbyname"};

struct SocketExports {
    uint64_t address[sizeof kSocketApis / sizeof kSocketApis[0]] = {};
};

// Never loads WS2_32: a process without it cannot have a slot bound to one of its exports.
SocketExports resolveSocketExports() {
    SocketExports out;
    if (const HMODULE ws2 = GetModuleHandleW(L"ws2_32.dll"))
        for (size_t i = 0; i < std::size(kSocketApis); ++i)
            out.address[i] = reinterpret_cast<uint64_t>(GetProcAddress(ws2, kSocketApis[i]));
    return out;
}

const char* socketApiAt(uint64_t current, const SocketExports& exports) {
    for (size_t i = 0; i < std::size(kSocketApis); ++i)
        if (exports.address[i] && exports.address[i] == current) return kSocketApis[i];
    return nullptr;
}

}  // namespace

bool installImageGuard(uint8_t* base, size_t size, olp_net_policy policy, ImageGuardSlots& slots, std::string& err) {
    slots = {};
    olp::guard::setNetPolicy(policy);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (size < sizeof *dos || dos->e_magic != IMAGE_DOS_SIGNATURE ||
        static_cast<size_t>(dos->e_lfanew) + sizeof(IMAGE_NT_HEADERS64) > size) {
        err = "DC-4: image headers unreadable";
        return false;
    }
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (dir.VirtualAddress == 0) return true;
    const LaunchExports launchExports = resolveLaunchExports();
    const SocketExports socketExports = resolveSocketExports();
    for (auto* d = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); d->Name; ++d) {
        const bool ws2 = _stricmp(reinterpret_cast<const char*>(base + d->Name), "ws2_32.dll") == 0;
        // Without an import lookup table the mapper has already bound the IAT: its entries are addresses, never names.
        const bool boundOnly = d->OriginalFirstThunk == 0;
        const auto* ilt = reinterpret_cast<const uint64_t*>(base + (boundOnly ? d->FirstThunk : d->OriginalFirstThunk));
        auto* iat = reinterpret_cast<uint64_t*>(base + d->FirstThunk);
        for (; *ilt; ++ilt, ++iat) {
            const char* name = nullptr;
            uint64_t guard = 0;
            if (boundOnly) {
                if (const char* api = socketApiAt(*iat, socketExports)) guard = guardFor(api, 0, *iat);
            } else {
                const bool byOrdinal = (*ilt & IMAGE_ORDINAL_FLAG64) != 0;
                if (!byOrdinal) name = reinterpret_cast<const char*>(base + static_cast<uint32_t>(*ilt) + 2);
                if (ws2) guard = guardFor(name, static_cast<uint16_t>(*ilt & 0xFFFF), *iat);
            }
            const bool launch = !guard && (guard = launchRefusalFor(name, *iat, launchExports)) != 0;
            if (!guard) continue;
            const uint64_t original = *iat;
            if (!writeSlot(iat, guard)) {
                err = "DC-4: cannot write an import slot";
                removeImageGuard();
                slots = {};
                return false;
            }
            g_patched.push_back({iat, original, guard});
            ++(launch ? slots.processLaunch : slots.socket);
        }
    }
    return true;
}

uint64_t processLaunchRefusals() noexcept {
    return g_launchRefusals.load(std::memory_order_acquire);
}

void removeImageGuard() noexcept {
    for (auto it = g_patched.rbegin(); it != g_patched.rend(); ++it)
        if (*it->slot == it->guard && !writeSlot(it->slot, it->original))
            logf(OL_LOG_ERROR, "DC-4: import slot not restored");
    g_patched.clear();
    g_accept = nullptr;
    g_bind = nullptr;
    g_connect = nullptr;
    g_wsaConnect = nullptr;
    g_sendTo = nullptr;
    g_wsaSendTo = nullptr;
    g_getAddrInfoA = nullptr;
    g_getAddrInfoW = nullptr;
    g_getHostByName = nullptr;
}

}  // namespace olp::host
