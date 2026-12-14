/* SPDX-License-Identifier: MIT
 * Contract test: the public D2EM v3 TCP/IP environment handshake (manifest, host verification, reply). */
#include <openloader/net.h>
#include "olw_crypto.h"
#include "olw_net.h"
#include "olw_tcpenv.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

static int g_failures = 0;

#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::fprintf(stderr, "%s(%d): FAIL: %s\n", __FILE__, __LINE__, #cond);  \
            ++g_failures;                                                           \
        }                                                                           \
    } while (0)

#define CHECK_EQ(a, b) CHECK((a) == (b))

namespace {

using namespace openloader::olnet;

using Bytes = std::vector<uint8_t>;
using Verdict = TcpEnvHostVerifier::Verdict;

constexpr uint64_t kStart = 1'000'000'000ull;

TcpEnvIdentity vanilla() { return {"1.2.3000", "", "", ""}; }
TcpEnvIdentity alpha() { return {"1.2.3000", "alpha-mod", "alpha-mod", "00ffab"}; }
TcpEnvIdentity beta() { return {"1.2.3000", "beta-mod", "beta-mod", "11eecd"}; }

Bytes fragmentPacket(uint32_t total, uint32_t offset, const uint8_t* data, size_t length) {
    Bytes body(OLW_FRAGMENT_HDR + length);
    olw_write_u32(body.data(), total);
    olw_write_u32(body.data() + 4, offset);
    if (length > 0) std::memcpy(body.data() + OLW_FRAGMENT_HDR, data, length);
    return encodeTcpEnvInner(OL_NET_TYPE_MANIFEST, body.data(), static_cast<uint16_t>(body.size()));
}

Bytes slice(const Bytes& manifest, size_t offset, size_t length) {
    return fragmentPacket(static_cast<uint32_t>(manifest.size()), static_cast<uint32_t>(offset),
                          manifest.data() + offset, length);
}

TcpEnvHostVerifier::FragmentResult feed(TcpEnvHostVerifier& host, uint32_t client, const Bytes& packet,
                                        uint64_t now = kStart) {
    return host.onFragment(client, packet.data(), packet.size(), now);
}

TcpEnvHostVerifier::FragmentResult join(TcpEnvHostVerifier& host, uint32_t client, const TcpEnvIdentity& identity,
                                        uint64_t now = kStart) {
    TcpEnvHostVerifier::FragmentResult last;
    for (const Bytes& packet : TcpEnvClientManifest(identity).fragments()) last = feed(host, client, packet, now);
    return last;
}

TcpEnvClientReply parsed(const Bytes& packet) {
    TcpEnvClientReply reply;
    CHECK(TcpEnvClientReply::parse(packet.data(), packet.size(), &reply));
    return reply;
}

std::string shortHex(const TcpEnvDigest& digest) { return toHex(digest.data(), kTcpEnvRefuseHexMax / 2); }

void checkMalformed(const TcpEnvHostVerifier::FragmentResult& result) {
    CHECK(result.verdict == Verdict::Refuse);
    CHECK(!result.detail.empty());
    const TcpEnvClientReply reply = parsed(result.replyPacket);
    CHECK(reply.kind == TcpEnvClientReply::Kind::Refuse);
    CHECK_EQ(reply.refuseCode, OLW_REFUSE_MANIFEST_MISMATCH);
    CHECK_EQ(reply.group, "manifest");
}

void appendField(Bytes& out, const std::string& text) {
    uint8_t length[4];
    olw_write_u32(length, static_cast<uint32_t>(text.size()));
    out.insert(out.end(), length, length + 4);
    out.insert(out.end(), text.begin(), text.end());
}

TcpEnvDigest hashOf(const Bytes& bytes) {
    TcpEnvDigest digest {};
    sha256(bytes.data(), bytes.size(), digest.data());
    return digest;
}

/* ---- Canonical digests --------------------------------------------------- */

void test_canonical_digests() {
    Bytes contract;
    appendField(contract, std::string("\x01\0\0\0", 4));
    appendField(contract, "1.2.3000");
    CHECK(tcpEnvContractDigest(alpha()) == hashOf(contract));

    const TcpEnvIdentity mixed {"1.2.3000", "Alpha-Mod", "ALPHA-mod", "00FFab"};
    Bytes mod;
    appendField(mod, "alpha-mod");
    appendField(mod, "alpha-mod");
    appendField(mod, "00ffab");
    CHECK(tcpEnvModDigest(mixed) == hashOf(mod));
    CHECK(tcpEnvModDigest(alpha()) == hashOf(mod));

    Bytes environment;
    const TcpEnvDigest c = tcpEnvContractDigest(alpha());
    const TcpEnvDigest m = tcpEnvModDigest(alpha());
    environment.insert(environment.end(), c.begin(), c.end());
    environment.insert(environment.end(), m.begin(), m.end());
    CHECK(tcpEnvEnvironmentDigest(alpha()) == hashOf(environment));
}

void test_digest_field_boundaries() {
    const TcpEnvIdentity left {"1", "ab", "c", ""};
    const TcpEnvIdentity right {"1", "a", "bc", ""};
    CHECK(tcpEnvModDigest(left) != tcpEnvModDigest(right));
}

/* ---- Inner packet ------------------------------------------------------- */

void test_inner_roundtrip() {
    const uint8_t body[3] = {1, 2, 3};
    const Bytes packet = encodeTcpEnvInner(7, body, 3);
    CHECK_EQ(packet.size(), kTcpEnvInnerHeader + 3);

    uint8_t envelope[OLW_ENVELOPE_HDR + 3];
    CHECK_EQ(olw_envelope_encode(7, body, 3, envelope, sizeof(envelope)), sizeof(envelope));
    CHECK(std::memcmp(packet.data(), envelope + 3, packet.size()) == 0);

    TcpEnvInner inner;
    CHECK(parseTcpEnvInner(packet.data(), packet.size(), &inner));
    CHECK_EQ(inner.type, 7);
    CHECK_EQ(inner.bodyLen, 3);
    CHECK(std::memcmp(inner.body, body, 3) == 0);
}

void test_inner_rejects() {
    const uint8_t body[3] = {1, 2, 3};
    const Bytes good = encodeTcpEnvInner(7, body, 3);
    TcpEnvInner inner;
    CHECK(!parseTcpEnvInner(nullptr, good.size(), &inner));
    CHECK(!parseTcpEnvInner(good.data(), good.size(), nullptr));
    CHECK(!parseTcpEnvInner(good.data(), kTcpEnvInnerHeader - 1, &inner));
    CHECK(!parseTcpEnvInner(good.data(), good.size() - 1, &inner));
    Bytes trailing = good;
    trailing.push_back(0);
    CHECK(!parseTcpEnvInner(trailing.data(), trailing.size(), &inner));
    for (const size_t at : {size_t {0}, size_t {4}, size_t {6}, size_t {15}, size_t {16}}) {
        Bytes bad = good;
        bad[at] ^= 0x40;
        CHECK(!parseTcpEnvInner(bad.data(), bad.size(), &inner));
    }
}

/* ---- Manifest ------------------------------------------------------------ */

void checkManifest(const TcpEnvIdentity& identity, bool hasMod) {
    const TcpEnvClientManifest client(identity);
    const Bytes& manifest = client.manifest();
    d2em_tlv records[8];
    const int count = d2em_iter_tlvs(manifest.data(), manifest.size(), records, 8);
    CHECK_EQ(count, hasMod ? 4 : 3);
    bool sawVersion = false, sawMod = false, sawGroups = false, sawEnvironment = false;
    for (int i = 0; i < count && i < 8; ++i) {
        const d2em_tlv& record = records[i];
        if (record.tag == D2EM_TAG_VERSION) {
            sawVersion = true;
            CHECK_EQ(record.length, 12u);
            CHECK_EQ(olw_read_u32(record.value + 8), 3000u);
        } else if (record.tag == D2EM_TAG_MOD) {
            sawMod = true;
        } else if (record.tag == D2EM_TAG_ENV) {
            sawEnvironment = true;
            const TcpEnvDigest expected = tcpEnvEnvironmentDigest(identity);
            CHECK_EQ(record.length, 32u);
            CHECK(std::memcmp(record.value, expected.data(), 32) == 0);
        } else if (record.tag == D2EM_TAG_GROUPS) {
            sawGroups = true;
            d2em_group groups[4];
            CHECK_EQ(d2em_iter_groups(record.value, record.length, groups, 4), 2);
            CHECK_EQ(groups[0].groupId, D2EM_GROUP_CONTRACT);
            CHECK_EQ(groups[1].groupId, D2EM_GROUP_MOD);
            CHECK(std::memcmp(groups[0].digest, tcpEnvContractDigest(identity).data(), 32) == 0);
            CHECK(std::memcmp(groups[1].digest, tcpEnvModDigest(identity).data(), 32) == 0);
        }
    }
    CHECK(sawVersion && sawGroups && sawEnvironment);
    CHECK_EQ(sawMod, hasMod);
}

void test_manifest_layout() {
    checkManifest(vanilla(), false);
    checkManifest(alpha(), true);
}

void test_fragments_cover_manifest() {
    TcpEnvIdentity identity = alpha();
    identity.modName = "test-mod-" + std::string(1000, 'x');
    const TcpEnvClientManifest client(identity);
    const std::vector<Bytes> packets = client.fragments();
    CHECK(packets.size() > 4);
    Bytes assembled;
    for (const Bytes& packet : packets) {
        CHECK(packet.size() <= kTcpEnvInnerMax);
        TcpEnvInner inner;
        CHECK(parseTcpEnvInner(packet.data(), packet.size(), &inner));
        CHECK_EQ(inner.type, OL_NET_TYPE_MANIFEST);
        olw_fragment fragment {};
        CHECK_EQ(olw_fragment_parse(inner.body, inner.bodyLen, &fragment), 0);
        CHECK_EQ(fragment.total, client.manifest().size());
        CHECK_EQ(fragment.offset, assembled.size());
        assembled.insert(assembled.end(), fragment.data, fragment.data + fragment.dataLen);
    }
    CHECK(assembled == client.manifest());
}

/* ---- Verdicts ------------------------------------------------------------ */

void checkAccepted(const TcpEnvIdentity& hostIdentity, const TcpEnvIdentity& clientIdentity) {
    TcpEnvHostVerifier host(hostIdentity);
    const auto result = join(host, 1, clientIdentity);
    CHECK(result.verdict == Verdict::Match);
    CHECK(host.verdict(1) == Verdict::Match);
    const TcpEnvClientReply reply = parsed(result.replyPacket);
    CHECK(reply.kind == TcpEnvClientReply::Kind::Accept);
    CHECK_EQ(reply.logLine(), "accepted");
}

void test_same_mod_accepted() {
    checkAccepted(alpha(), alpha());
    checkAccepted(vanilla(), vanilla());
    TcpEnvIdentity upper = alpha();
    upper.modName = "ALPHA-MOD";
    checkAccepted(alpha(), upper);
}

void checkRefused(const TcpEnvIdentity& hostIdentity, const TcpEnvIdentity& clientIdentity, const std::string& group,
                  const std::string& expected, const std::string& actual) {
    TcpEnvHostVerifier host(hostIdentity);
    const auto result = join(host, 1, clientIdentity);
    CHECK(result.verdict == Verdict::Refuse);
    CHECK(host.verdict(1) == Verdict::Refuse);
    CHECK_EQ(host.detail(1), result.detail);
    CHECK(result.detail.find("group=" + group) != std::string::npos);
    CHECK(result.detail.find(expected) != std::string::npos);
    CHECK(result.detail.find(actual) != std::string::npos);

    const TcpEnvClientReply reply = parsed(result.replyPacket);
    CHECK(reply.kind == TcpEnvClientReply::Kind::Refuse);
    CHECK_EQ(reply.refuseCode, OLW_REFUSE_MANIFEST_MISMATCH);
    CHECK_EQ(reply.group, group);
    CHECK_EQ(reply.expected, expected);
    CHECK_EQ(reply.actual, actual);
    CHECK_EQ(reply.logLine(), "refused code=0x12 group=" + group + " expected=" + expected + " actual=" + actual);
}

void checkModRefused(const TcpEnvIdentity& host, const TcpEnvIdentity& client) {
    checkRefused(host, client, "mod", shortHex(tcpEnvModDigest(host)), shortHex(tcpEnvModDigest(client)));
}

void test_vanilla_versus_modded_refused() {
    checkModRefused(alpha(), vanilla());
    checkModRefused(vanilla(), alpha());
}

void test_mod_versus_mod_refused() {
    checkModRefused(alpha(), beta());
    TcpEnvIdentity changed = alpha();
    changed.modInfoDigest = "00ffac";
    checkModRefused(alpha(), changed);
    changed = alpha();
    changed.modSaveDir = "test-mod";
    checkModRefused(alpha(), changed);
}

void test_game_build_refused() {
    TcpEnvIdentity other = beta();
    other.gameBuild = "1.2.3001";
    checkRefused(alpha(), other, "contract", shortHex(tcpEnvContractDigest(alpha())),
                 shortHex(tcpEnvContractDigest(other)));
}

/* ---- Reassembly ---------------------------------------------------------- */

TcpEnvIdentity large() {
    TcpEnvIdentity identity = alpha();
    identity.modName = "test-mod-" + std::string(700, 'y');
    return identity;
}

void test_out_of_order_and_duplicates() {
    TcpEnvHostVerifier host(large());
    std::vector<Bytes> packets = TcpEnvClientManifest(large()).fragments();
    CHECK(packets.size() >= 3);
    std::reverse(packets.begin(), packets.end());
    for (size_t i = 0; i < packets.size(); ++i) {
        const auto result = feed(host, 1, packets[i]);
        if (i + 1 < packets.size()) {
            CHECK(result.verdict == Verdict::None);
            CHECK(result.replyPacket.empty());
            CHECK(feed(host, 1, packets[i]).verdict == Verdict::None);
        } else {
            CHECK(result.verdict == Verdict::Match);
        }
    }
    const auto after = feed(host, 1, packets.front());
    CHECK(after.verdict == Verdict::Match);
    CHECK(after.replyPacket.empty());
}

void test_overlap_keeps_first_copy() {
    TcpEnvHostVerifier host(large());
    const Bytes manifest = TcpEnvClientManifest(large()).manifest();
    CHECK(feed(host, 1, slice(manifest, 0, 100)).verdict == Verdict::None);
    const Bytes garbage(100, 0xaa);
    CHECK(feed(host, 1, fragmentPacket(static_cast<uint32_t>(manifest.size()), 50, garbage.data(), 100)).verdict ==
          Verdict::None);
    TcpEnvHostVerifier::FragmentResult last;
    for (size_t offset = 100; offset < manifest.size(); offset += 100) {
        last = feed(host, 1, slice(manifest, offset, std::min<size_t>(100, manifest.size() - offset)));
    }
    CHECK(last.verdict == Verdict::Match);
}

void test_verdict_is_sticky() {
    TcpEnvHostVerifier host(alpha());
    CHECK(join(host, 1, beta()).verdict == Verdict::Refuse);
    const auto retry = join(host, 1, alpha());
    CHECK(retry.verdict == Verdict::Refuse);
    CHECK(retry.replyPacket.empty());
}

/* ---- Hostile input ------------------------------------------------------- */

void checkRejected(const Bytes& packet) {
    TcpEnvHostVerifier host(alpha());
    checkMalformed(feed(host, 1, packet));
    CHECK(host.verdict(1) == Verdict::Refuse);
    CHECK(!host.detail(1).empty());
}

void test_malformed_fragments_refused() {
    const Bytes data(OLW_FRAGMENT_DATA_MAX + 1, 0);
    checkRejected({});
    checkRejected({1, 2, 3});
    checkRejected(encodeTcpEnvInner(OL_NET_TYPE_ACCEPT, nullptr, 0));
    checkRejected(encodeTcpEnvInner(OL_NET_TYPE_MANIFEST, data.data(), OLW_FRAGMENT_HDR - 1));
    checkRejected(fragmentPacket(100, 0, data.data(), 0));
    checkRejected(fragmentPacket(D2EM_HDR - 1, 0, data.data(), 4));
    checkRejected(fragmentPacket(100, 101, data.data(), 1));
    checkRejected(fragmentPacket(100, 96, data.data(), 8));
    checkRejected(fragmentPacket(100, 0xFFFFFFFFu, data.data(), 8));
    checkRejected(fragmentPacket(1000, 0, data.data(), OLW_FRAGMENT_DATA_MAX + 1));

    TcpEnvHostVerifier host(alpha());
    checkMalformed(host.onFragment(1, nullptr, 0, kStart));
}

void test_oversize_manifest_refused() {
    const Bytes data(16, 0);
    checkRejected(fragmentPacket(D2EM_MAX + 1, 0, data.data(), data.size()));
    checkRejected(fragmentPacket(0xFFFFFFFFu, 0, data.data(), data.size()));

    TcpEnvIdentity huge = alpha();
    huge.modName = "test-mod-" + std::string(D2EM_MAX, 'z');
    TcpEnvHostVerifier host(huge);
    checkMalformed(feed(host, 1, TcpEnvClientManifest(huge).fragments().front()));
}

void test_total_change_refused() {
    TcpEnvHostVerifier host(large());
    const Bytes manifest = TcpEnvClientManifest(large()).manifest();
    CHECK(feed(host, 1, slice(manifest, 0, 100)).verdict == Verdict::None);
    const Bytes data(8, 0);
    checkMalformed(feed(host, 1, fragmentPacket(static_cast<uint32_t>(manifest.size() + 1), 100, data.data(), 8)));
}

void checkCorrupt(const Bytes& manifest) {
    TcpEnvHostVerifier host(alpha());
    checkMalformed(feed(host, 1, slice(manifest, 0, manifest.size())));
}

Bytes manifestWith(bool contract, bool mod) {
    ManifestBuilder builder;
    if (contract) builder.setGroupDigest(D2EM_GROUP_CONTRACT, "contract", tcpEnvContractDigest(alpha()).data());
    if (mod) builder.setGroupDigest(D2EM_GROUP_MOD, "mod", tcpEnvModDigest(alpha()).data());
    return builder.build();
}

void test_corrupt_manifest_refused() {
    Bytes manifest = manifestWith(true, true);
    CHECK(manifest.size() <= OLW_FRAGMENT_DATA_MAX);
    Bytes badMagic = manifest;
    badMagic[0] = 'X';
    checkCorrupt(badMagic);
    Bytes badRecords = manifest;
    badRecords[6] ^= 1;
    checkCorrupt(badRecords);
    checkCorrupt(manifestWith(false, false));
    checkCorrupt(manifestWith(true, false));
    checkCorrupt(manifestWith(false, true));
}

/* ---- Client table -------------------------------------------------------- */

void test_full_table_refuses_without_recording() {
    TcpEnvHostVerifier host(large());
    const Bytes first = TcpEnvClientManifest(large()).fragments().front();
    for (uint32_t id = 1; id <= kTcpEnvMaxClients; ++id) CHECK(feed(host, id, first).verdict == Verdict::None);
    const auto extra = feed(host, 100, first);
    checkMalformed(extra);
    CHECK(host.verdict(100) == Verdict::None);

    host.forgetClient(1);
    CHECK(feed(host, 100, first).verdict == Verdict::None);
}

void test_timeout_eviction() {
    TcpEnvHostVerifier host(large());
    const Bytes first = TcpEnvClientManifest(large()).fragments().front();
    CHECK(join(host, 1, large()).verdict == Verdict::Match);
    CHECK(join(host, 2, beta()).verdict == Verdict::Refuse);
    for (uint32_t id = 3; id <= kTcpEnvMaxClients; ++id) feed(host, id, first);

    CHECK(feed(host, 100, first, kStart + kTcpEnvReassemblyTimeoutNs).verdict == Verdict::Refuse);
    CHECK(feed(host, 100, first, kStart + kTcpEnvReassemblyTimeoutNs + 1).verdict == Verdict::None);
    CHECK(host.verdict(1) == Verdict::Match);
    CHECK(host.verdict(2) == Verdict::None);
}

void test_stale_reassembly_restarts() {
    TcpEnvHostVerifier host(large());
    const std::vector<Bytes> packets = TcpEnvClientManifest(large()).fragments();
    for (size_t i = 0; i + 1 < packets.size(); ++i) feed(host, 1, packets[i]);
    const uint64_t late = kStart + kTcpEnvReassemblyTimeoutNs + 1;
    CHECK(feed(host, 1, packets.back(), late).verdict == Verdict::None);
    TcpEnvHostVerifier::FragmentResult last;
    for (size_t i = 0; i + 1 < packets.size(); ++i) last = feed(host, 1, packets[i], late);
    CHECK(last.verdict == Verdict::Match);
}

void test_missing_manifest_has_no_verdict() {
    TcpEnvHostVerifier host(alpha());
    CHECK(host.verdict(1) == Verdict::None);
    CHECK(host.detail(1).empty());
    feed(host, 1, TcpEnvClientManifest(large()).fragments().front());
    CHECK(host.verdict(1) == Verdict::None);
}

void test_forget_and_reset() {
    TcpEnvHostVerifier host(alpha());
    CHECK(join(host, 1, beta()).verdict == Verdict::Refuse);
    CHECK(join(host, 2, alpha()).verdict == Verdict::Match);
    host.forgetClient(1);
    CHECK(host.verdict(1) == Verdict::None);
    CHECK(host.verdict(2) == Verdict::Match);
    CHECK(join(host, 1, alpha()).verdict == Verdict::Match);
    host.reset();
    CHECK(host.verdict(1) == Verdict::None);
    CHECK(host.verdict(2) == Verdict::None);
}

void test_concurrent_clients() {
    TcpEnvHostVerifier host(large());
    std::vector<std::thread> threads;
    for (uint32_t id = 1; id <= 8; ++id) {
        threads.emplace_back([&host, id] {
            for (const Bytes& packet : TcpEnvClientManifest(large()).fragments()) feed(host, id, packet);
        });
    }
    for (std::thread& thread : threads) thread.join();
    for (uint32_t id = 1; id <= 8; ++id) CHECK(host.verdict(id) == Verdict::Match);
}

/* ---- Client reply -------------------------------------------------------- */

void test_refuse_encode() {
    const uint8_t text[] = {'m', 'o', 'd', 'a', 'b', 'c', 'd'};
    olw_refuse refuse {};
    refuse.code = OLW_REFUSE_MANIFEST_MISMATCH;
    refuse.groupLen = 3;
    refuse.expectedLen = 2;
    refuse.actualLen = 2;
    refuse.group = text;
    refuse.expected = text + 3;
    refuse.actual = text + 5;
    uint8_t out[32];
    CHECK_EQ(olw_refuse_encode(&refuse, out, sizeof(out)), 11u);
    const uint8_t wire[] = {0x12, 3, 2, 2, 'm', 'o', 'd', 'a', 'b', 'c', 'd'};
    CHECK(std::memcmp(out, wire, sizeof(wire)) == 0);
    CHECK_EQ(olw_refuse_encode(&refuse, out, 10), 0u);
    refuse.actual = nullptr;
    CHECK_EQ(olw_refuse_encode(&refuse, out, sizeof(out)), 0u);
}

void test_reply_rejects() {
    TcpEnvClientReply reply;
    const auto rejects = [&reply](uint8_t type, const Bytes& body) {
        const Bytes packet = encodeTcpEnvInner(type, body.data(), static_cast<uint16_t>(body.size()));
        return !TcpEnvClientReply::parse(packet.data(), packet.size(), &reply);
    };
    CHECK(rejects(OL_NET_TYPE_MANIFEST, {}));
    CHECK(rejects(OL_NET_TYPE_ACCEPT, {0}));
    CHECK(rejects(OL_NET_TYPE_REFUSE, {0x12, 0, 0}));
    CHECK(rejects(OL_NET_TYPE_REFUSE, {0x12, 3, 0, 0, 'm'}));
    CHECK(rejects(OL_NET_TYPE_REFUSE, {0x12, 0, 0, 0, 0}));
    CHECK(!TcpEnvClientReply::parse(nullptr, 0, &reply));
}

void test_reply_log_line_is_one_line() {
    const Bytes body = {0x12, 3, 0, 0, 'a', '\n', 'b'};
    const TcpEnvClientReply reply =
        parsed(encodeTcpEnvInner(OL_NET_TYPE_REFUSE, body.data(), static_cast<uint16_t>(body.size())));
    CHECK_EQ(reply.logLine(), "refused code=0x12 group=a?b expected= actual=");
}

struct Case {
    const char* name;
    void (*fn)();
};

}

int main(int argc, char** argv) {
    const char* filter = argc > 1 ? argv[1] : nullptr;
    const Case tests[] = {
        {"canonical_digests", test_canonical_digests},
        {"digest_field_boundaries", test_digest_field_boundaries},
        {"inner_roundtrip", test_inner_roundtrip},
        {"inner_rejects", test_inner_rejects},
        {"manifest_layout", test_manifest_layout},
        {"fragments_cover_manifest", test_fragments_cover_manifest},
        {"same_mod_accepted", test_same_mod_accepted},
        {"vanilla_versus_modded_refused", test_vanilla_versus_modded_refused},
        {"mod_versus_mod_refused", test_mod_versus_mod_refused},
        {"game_build_refused", test_game_build_refused},
        {"out_of_order_and_duplicates", test_out_of_order_and_duplicates},
        {"overlap_keeps_first_copy", test_overlap_keeps_first_copy},
        {"verdict_is_sticky", test_verdict_is_sticky},
        {"malformed_fragments_refused", test_malformed_fragments_refused},
        {"oversize_manifest_refused", test_oversize_manifest_refused},
        {"total_change_refused", test_total_change_refused},
        {"corrupt_manifest_refused", test_corrupt_manifest_refused},
        {"full_table_refuses_without_recording", test_full_table_refuses_without_recording},
        {"timeout_eviction", test_timeout_eviction},
        {"stale_reassembly_restarts", test_stale_reassembly_restarts},
        {"missing_manifest_has_no_verdict", test_missing_manifest_has_no_verdict},
        {"forget_and_reset", test_forget_and_reset},
        {"concurrent_clients", test_concurrent_clients},
        {"refuse_encode", test_refuse_encode},
        {"reply_rejects", test_reply_rejects},
        {"reply_log_line_is_one_line", test_reply_log_line_is_one_line},
    };

    int ran = 0;
    for (const Case& t : tests) {
        if (filter && std::strcmp(filter, t.name) != 0) continue;
        t.fn();
        ++ran;
    }
    if (ran == 0) {
        std::fprintf(stderr, "no test case named %s\n", filter);
        return 1;
    }
    if (g_failures > 0) {
        std::fprintf(stderr, "%d check(s) failed.\n", g_failures);
        return 1;
    }
    std::printf("%d tcpenv contract test(s) passed.\n", ran);
    return 0;
}
