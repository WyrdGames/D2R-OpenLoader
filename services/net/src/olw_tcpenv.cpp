/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "olw_tcpenv.h"

#include "olw_crypto.h"
#include "olw_net.h"

#include <algorithm>
#include <charconv>
#include <cstring>
#include <string_view>

namespace openloader::olnet {

namespace {

// Refusals that are about the transfer itself, not about a digest group.
constexpr std::string_view kRefuseManifest = "manifest";

enum class Case : uint8_t { Keep, Lower };

void hashField(Sha256& hash, const uint8_t* data, size_t size) noexcept {
    uint8_t length[4];
    olw_write_u32(length, static_cast<uint32_t>(size));
    hash.update(length, sizeof(length));
    hash.update(data, size);
}

void hashField(Sha256& hash, std::string_view text, Case letters) noexcept {
    uint8_t length[4];
    olw_write_u32(length, static_cast<uint32_t>(text.size()));
    hash.update(length, sizeof(length));
    for (char c : text) {
        if (letters == Case::Lower && c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        hash.update(&c, 1);
    }
}

// The VERSION record is informational: the last three dot-separated numbers of gameBuild, the build last.
std::array<uint32_t, 3> versionFields(std::string_view build) noexcept {
    std::array<uint32_t, 3> fields {};
    while (!build.empty()) {
        const size_t dot = build.find('.');
        const std::string_view part = build.substr(0, dot);
        uint32_t value = 0;
        const auto parsed = std::from_chars(part.data(), part.data() + part.size(), value);
        if (parsed.ec != std::errc {} || parsed.ptr != part.data() + part.size()) return {};
        fields = {fields[1], fields[2], value};
        build = dot == std::string_view::npos ? std::string_view {} : build.substr(dot + 1);
    }
    return fields;
}

std::vector<uint8_t> refusePacket(std::string_view group, std::string_view expected, std::string_view actual) {
    olw_refuse refuse {};
    refuse.code = OLW_REFUSE_MANIFEST_MISMATCH;
    refuse.groupLen = static_cast<uint8_t>(group.size());
    refuse.expectedLen = static_cast<uint8_t>(expected.size());
    refuse.actualLen = static_cast<uint8_t>(actual.size());
    refuse.group = reinterpret_cast<const uint8_t*>(group.data());
    refuse.expected = reinterpret_cast<const uint8_t*>(expected.data());
    refuse.actual = reinterpret_cast<const uint8_t*>(actual.data());
    std::vector<uint8_t> body(4u + group.size() + expected.size() + actual.size());
    body.resize(olw_refuse_encode(&refuse, body.data(), body.size()));
    return encodeTcpEnvInner(OL_NET_TYPE_REFUSE, body.data(), static_cast<uint16_t>(body.size()));
}

const char* fragmentError(int code) noexcept {
    switch (code) {
    case -2: return "manifest larger than the 64 KiB limit";
    case -3: return "fragment range outside the manifest";
    case -4: return "fragment data too long";
    default: return "fragment header truncated";
    }
}

struct ClientGroups {
    const uint8_t* contract = nullptr;
    const uint8_t* mod = nullptr;
};

// Null on success, otherwise why the manifest is unusable. The pointers refer into manifest.
const char* readGroups(const std::vector<uint8_t>& manifest, ClientGroups* out) {
    const int recordCount = d2em_iter_tlvs(manifest.data(), manifest.size(), nullptr, 0);
    if (recordCount < 0) return "malformed D2EM manifest";
    std::vector<d2em_tlv> records(static_cast<size_t>(recordCount));
    d2em_iter_tlvs(manifest.data(), manifest.size(), records.data(), recordCount);

    const auto record = std::find_if(records.begin(), records.end(),
                                     [](const d2em_tlv& tlv) { return tlv.tag == D2EM_TAG_GROUPS; });
    if (record == records.end()) return "manifest has no digest groups";
    const int groupCount = d2em_iter_groups(record->value, record->length, nullptr, 0);
    if (groupCount < 0) return "malformed digest groups";
    std::vector<d2em_group> groups(static_cast<size_t>(groupCount));
    d2em_iter_groups(record->value, record->length, groups.data(), groupCount);

    for (const d2em_group& group : groups) {
        const std::string_view name(reinterpret_cast<const char*>(group.name), group.nameLen);
        const uint8_t** slot = nullptr;
        if (group.groupId == D2EM_GROUP_CONTRACT && name == kTcpEnvGroupContract) slot = &out->contract;
        if (group.groupId == D2EM_GROUP_MOD && name == kTcpEnvGroupMod) slot = &out->mod;
        if (slot == nullptr) continue;
        if (*slot != nullptr) return "duplicate digest group";
        *slot = group.digest;
    }
    if (out->contract == nullptr || out->mod == nullptr) return "manifest lacks the contract or mod group";
    return nullptr;
}

std::string printable(const std::string& text) {
    std::string out = text;
    for (char& c : out) {
        if (c < 0x21 || c > 0x7e) c = '?';
    }
    return out;
}

}

TcpEnvDigest tcpEnvContractDigest(const TcpEnvIdentity& identity) noexcept {
    Sha256 hash;
    uint8_t version[4];
    olw_write_u32(version, kTcpEnvProtocolVersion);
    hashField(hash, version, sizeof(version));
    hashField(hash, identity.gameBuild, Case::Keep);
    TcpEnvDigest digest {};
    hash.finish(digest.data());
    return digest;
}

TcpEnvDigest tcpEnvModDigest(const TcpEnvIdentity& identity) noexcept {
    Sha256 hash;
    hashField(hash, identity.modName, Case::Lower);
    hashField(hash, identity.modSaveDir, Case::Lower);
    hashField(hash, identity.modInfoDigest, Case::Lower);
    TcpEnvDigest digest {};
    hash.finish(digest.data());
    return digest;
}

TcpEnvDigest tcpEnvEnvironmentDigest(const TcpEnvIdentity& identity) noexcept {
    const TcpEnvDigest contract = tcpEnvContractDigest(identity);
    const TcpEnvDigest mod = tcpEnvModDigest(identity);
    Sha256 hash;
    hash.update(contract.data(), contract.size());
    hash.update(mod.data(), mod.size());
    TcpEnvDigest digest {};
    hash.finish(digest.data());
    return digest;
}

bool parseTcpEnvInner(const uint8_t* inner, size_t size, TcpEnvInner* out) noexcept {
    if (inner == nullptr || out == nullptr || size < kTcpEnvInnerHeader) return false;
    if (std::memcmp(inner, OLW_ENVELOPE_MAGIC, 4) != 0 || inner[4] != OLW_ENVELOPE_VERSION) return false;
    if (!allZero(inner + 6, 10)) return false;
    const uint16_t bodyLen = olw_read_u16(inner + 16);
    if (bodyLen > OLW_ENVELOPE_BODY_MAX || bodyLen != size - kTcpEnvInnerHeader) return false;
    out->type = inner[5];
    out->body = inner + kTcpEnvInnerHeader;
    out->bodyLen = bodyLen;
    return true;
}

std::vector<uint8_t> encodeTcpEnvInner(uint8_t type, const uint8_t* body, uint16_t bodyLen) {
    std::vector<uint8_t> packet(OLW_ENVELOPE_HDR + static_cast<size_t>(bodyLen));
    const size_t size = olw_envelope_encode(type, body, bodyLen, packet.data(), packet.size());
    if (size == 0) return {};
    packet.erase(packet.begin(), packet.begin() + (OLW_ENVELOPE_HDR - kTcpEnvInnerHeader));
    return packet;
}

TcpEnvClientManifest::TcpEnvClientManifest(const TcpEnvIdentity& identity) {
    ManifestBuilder builder;
    const std::array<uint32_t, 3> version = versionFields(identity.gameBuild);
    builder.setVersion(version[0], version[1], version[2]);
    if (!identity.modName.empty()) builder.setMod(identity.modName.c_str(), 0);
    builder.setGroupDigest(D2EM_GROUP_CONTRACT, kTcpEnvGroupContract, tcpEnvContractDigest(identity).data());
    builder.setGroupDigest(D2EM_GROUP_MOD, kTcpEnvGroupMod, tcpEnvModDigest(identity).data());
    builder.setEnvironmentHash(tcpEnvEnvironmentDigest(identity).data());
    manifest_ = builder.build();
}

std::vector<std::vector<uint8_t>> TcpEnvClientManifest::fragments() const {
    std::vector<std::vector<uint8_t>> packets;
    const auto total = static_cast<uint32_t>(manifest_.size());
    for (uint32_t offset = 0; offset < total;) {
        const auto length = static_cast<uint16_t>(std::min<uint32_t>(OLW_FRAGMENT_DATA_MAX, total - offset));
        uint8_t body[OLW_FRAGMENT_HDR + OLW_FRAGMENT_DATA_MAX];
        const size_t size = olw_fragment_encode(total, offset, manifest_.data() + offset, length, body, sizeof(body));
        packets.push_back(encodeTcpEnvInner(OL_NET_TYPE_MANIFEST, body, static_cast<uint16_t>(size)));
        offset += length;
    }
    return packets;
}

TcpEnvHostVerifier::TcpEnvHostVerifier(const TcpEnvIdentity& host)
    : contract_(tcpEnvContractDigest(host)), mod_(tcpEnvModDigest(host)) {}

TcpEnvHostVerifier::FragmentResult TcpEnvHostVerifier::onFragment(uint32_t clientId, const uint8_t* inner,
                                                                  size_t size, uint64_t nowNs) {
    const std::lock_guard lock(mutex_);
    const auto expired = [nowNs](const Client& client) {
        return nowNs > client.startedNs && nowNs - client.startedNs > kTcpEnvReassemblyTimeoutNs;
    };

    auto entry = clients_.find(clientId);
    if (entry != clients_.end()) {
        if (entry->second.verdict != Verdict::None) return {entry->second.verdict, {}, entry->second.detail};
        if (expired(entry->second)) {
            clients_.erase(entry);
            entry = clients_.end();
        }
    }
    if (entry == clients_.end()) {
        // A match stays until forgetClient: the client is admitted long after its handshake.
        if (clients_.size() >= kTcpEnvMaxClients) {
            std::erase_if(clients_, [&expired](const auto& item) {
                return item.second.verdict != Verdict::Match && expired(item.second);
            });
        }
        if (clients_.size() >= kTcpEnvMaxClients) {
            return {Verdict::Refuse, refusePacket(kRefuseManifest, {}, {}),
                    "environment check refused: client limit reached"};
        }
        entry = clients_.try_emplace(clientId).first;
        entry->second.startedNs = nowNs;
    }
    Client& client = entry->second;

    const auto decide = [&client](Verdict verdict, std::vector<uint8_t> reply, std::string detail) {
        client.buffer = {};
        client.have = {};
        client.verdict = verdict;
        client.detail = std::move(detail);
        return FragmentResult {verdict, std::move(reply), client.detail};
    };
    const auto reject = [&decide](const char* why) {
        return decide(Verdict::Refuse, refusePacket(kRefuseManifest, {}, {}),
                      std::string("environment check refused: ") + why);
    };

    TcpEnvInner packet;
    if (!parseTcpEnvInner(inner, size, &packet) || packet.type != OL_NET_TYPE_MANIFEST) {
        return reject("malformed manifest packet");
    }
    olw_fragment fragment {};
    const int parsed = olw_fragment_parse(packet.body, packet.bodyLen, &fragment);
    if (parsed != 0) return reject(fragmentError(parsed));
    if (fragment.total < D2EM_HDR || fragment.dataLen == 0) return reject("empty fragment or manifest");

    if (client.total == 0) {
        client.total = fragment.total;
        client.buffer.assign(fragment.total, 0);
        client.have.assign(fragment.total, 0);
    } else if (fragment.total != client.total) {
        return reject("manifest size changed between fragments");
    }

    // Duplicate and overlapping fragments are dropped: the first copy of a byte wins.
    const auto begin = client.have.begin() + static_cast<std::ptrdiff_t>(fragment.offset);
    if (std::any_of(begin, begin + fragment.dataLen, [](uint8_t seen) { return seen != 0; })) return {};
    std::fill(begin, begin + fragment.dataLen, uint8_t {1});
    std::memcpy(client.buffer.data() + fragment.offset, fragment.data, fragment.dataLen);
    client.received += fragment.dataLen;
    if (client.received < client.total) return {};

    ClientGroups groups;
    if (const char* error = readGroups(client.buffer, &groups)) return reject(error);

    const auto mismatch = [&decide](const char* group, const TcpEnvDigest& host, const uint8_t* theirs) {
        const std::string expected = toHex(host.data(), kTcpEnvRefuseHexMax / 2);
        const std::string actual = toHex(theirs, kTcpEnvRefuseHexMax / 2);
        std::string detail = std::string("environment mismatch: group=") + group + " host=" + expected +
                             " client=" + actual;
        return decide(Verdict::Refuse, refusePacket(group, expected, actual), std::move(detail));
    };
    if (!bytesEqual(contract_.data(), groups.contract, contract_.size())) {
        return mismatch(kTcpEnvGroupContract, contract_, groups.contract);
    }
    if (!bytesEqual(mod_.data(), groups.mod, mod_.size())) return mismatch(kTcpEnvGroupMod, mod_, groups.mod);
    return decide(Verdict::Match, encodeTcpEnvInner(OL_NET_TYPE_ACCEPT, nullptr, 0), "environment matched");
}

TcpEnvHostVerifier::Verdict TcpEnvHostVerifier::verdict(uint32_t clientId) const {
    const std::lock_guard lock(mutex_);
    const auto entry = clients_.find(clientId);
    return entry == clients_.end() ? Verdict::None : entry->second.verdict;
}

std::string TcpEnvHostVerifier::detail(uint32_t clientId) const {
    const std::lock_guard lock(mutex_);
    const auto entry = clients_.find(clientId);
    return entry == clients_.end() ? std::string {} : entry->second.detail;
}

void TcpEnvHostVerifier::forgetClient(uint32_t clientId) {
    const std::lock_guard lock(mutex_);
    clients_.erase(clientId);
}

void TcpEnvHostVerifier::reset() {
    const std::lock_guard lock(mutex_);
    clients_.clear();
}

bool TcpEnvClientReply::parse(const uint8_t* inner, size_t size, TcpEnvClientReply* out) {
    TcpEnvInner packet;
    if (out == nullptr || !parseTcpEnvInner(inner, size, &packet)) return false;
    TcpEnvClientReply reply;
    if (packet.type == OL_NET_TYPE_ACCEPT) {
        if (packet.bodyLen != 0) return false;
    } else if (packet.type == OL_NET_TYPE_REFUSE) {
        olw_refuse refuse {};
        if (olw_refuse_parse(packet.body, packet.bodyLen, &refuse) != 0) return false;
        if (packet.bodyLen != 4u + refuse.groupLen + refuse.expectedLen + refuse.actualLen) return false;
        reply.kind = Kind::Refuse;
        reply.refuseCode = refuse.code;
        reply.group.assign(reinterpret_cast<const char*>(refuse.group), refuse.groupLen);
        reply.expected.assign(reinterpret_cast<const char*>(refuse.expected), refuse.expectedLen);
        reply.actual.assign(reinterpret_cast<const char*>(refuse.actual), refuse.actualLen);
    } else {
        return false;
    }
    *out = std::move(reply);
    return true;
}

std::string TcpEnvClientReply::logLine() const {
    if (kind == Kind::Accept) return "accepted";
    const std::string code = toHex(&refuseCode, 1);
    return "refused code=0x" + code + " group=" + printable(group) + " expected=" + printable(expected) +
           " actual=" + printable(actual);
}

}
