// End-to-end through the real lanes: a synthetic header-less image, a real schema-v2 manifest, real hooks.

#include "support/helpers.hpp"

#include <runtime/sha256.hpp>

#include <chrono>
#include <cstring>
#include <future>

using namespace contract;
using SiteFn = uint64_t(__cdecl*)(uint64_t, uint64_t, uint64_t, uint64_t);

namespace {

constexpr size_t kImageSize = 0x1000;
constexpr size_t kAddOffset = 384;
constexpr size_t kDialogOffset = 704;
constexpr size_t kLength = 24;

// lea rax,[rcx+rdx]; add rax,1; ret; nop padding.
const uint8_t kAdd[kLength] = {0x48, 0x8D, 0x04, 0x11, 0x48, 0x83, 0xC0, 0x01, 0xC3, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90};
// sub rsp,28h; mov eax,1; nops; jmp $ : a call that never returns, like a modal dialog.
const uint8_t kDialog[kLength] = {0x48, 0x83, 0xEC, 0x28, 0xB8, 0x01, 0x00, 0x00, 0x00, 0x90, 0x90, 0x90, 0x90, 0x90, 0xEB, 0xFE, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90};

struct Image {
    uint8_t* base = nullptr;
    Image() {
        base = static_cast<uint8_t*>(VirtualAlloc(nullptr, kImageSize, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
        std::memset(base, 0, kImageSize); // no PE header: the core must not read one
        std::memcpy(base + kAddOffset, kAdd, kLength);
        std::memcpy(base + kDialogOffset, kDialog, kLength);
    }
    ~Image() { VirtualFree(base, 0, MEM_RELEASE); }
    uint64_t call(size_t rva, uint64_t a, uint64_t b) const { return reinterpret_cast<SiteFn>(base + rva)(a, b, 0, 0); }
};

std::string hexOf(const uint8_t* bytes) { return openloader::runtime::sha256Hex(bytes, kLength); }

std::string entry(const char* name, size_t rva, const std::string& sha) {
    return std::string("[[entry]]\nname = \"") + name + "\"\nside = \"fakegame\"\nkind = \"function\"\nrva = " + std::to_string(rva) +
           "\nlength = 24\nsha256 = \"" + sha + "\"\n\n";
}

std::string manifestText(const std::string& imageKey, const std::string& imagePin, bool corruptAddHash) {
    std::string addHash = hexOf(kAdd);
    if (corruptAddHash) addHash[0] = addHash[0] == '0' ? '1' : '0';
    std::string text = "schema_version = 2\n\n[image]\nkey = \"" + imageKey + "\"\n";
    if (!imagePin.empty()) text += "sha256 = \"" + imagePin + "\"\n";
    return text + "\n" + entry("fn_add", kAddOffset, addHash) + entry("fn_dialog", kDialogOffset, hexOf(kDialog));
}

// Writes a one-section manifest directory and returns its path.
std::string manifestDir(const std::string& tag, const std::string& imageKey, const std::string& imagePin, bool corruptAddHash) {
    char dir[MAX_PATH]{};
    GetTempPathA(MAX_PATH, dir);
    const std::string path = std::string(dir) + "ol-e2e-" + std::to_string(GetCurrentProcessId()) + "-" + tag;
    CreateDirectoryA(path.c_str(), nullptr);
    std::ofstream(path + "\\boot.toml", std::ios::binary) << manifestText(imageKey, imagePin, corruptAddHash);
    return path;
}

void prepare(FakeHost& host, Image& image, const std::string& manifest, const std::string& config) {
    host.manifestPath = manifest;
    host.configPath = tempFile("e2e.toml", config);
    host.imageKey = "e2e-image";
    if (host.moduleBase != nullptr) VirtualFree(host.moduleBase, 0, MEM_RELEASE);
    host.moduleBase = image.base;
    host.moduleSize = kImageSize;
}

struct Release { // FakeHost frees moduleBase: hand it back a reservation so the image keeps its own lifetime
    FakeHost& host;
    ~Release() {
        (void)ol_host_detach();
        host.moduleBase = nullptr;
    }
};

void hookFiresAfterAttachAndIsRestored() {
    Image image;
    FakeHost host;
    prepare(host, image, manifestDir("ok", "e2e-image", "", false), "[boot]\nattach_hooks = [\"fn_add\"]\n");
    Release release{host};
    uint8_t before[kLength];
    std::memcpy(before, image.base + kAddOffset, kLength);
    CHECK_EQ(host.attach(), OL_OK);
    CHECK(std::memcmp(before, image.base + kAddOffset, kLength) != 0); // patched before attach returned
    CHECK_EQ(image.call(kAddOffset, 1, 2), 4ull);                      // the original still computes
    CHECK_EQ(image.call(kAddOffset, 5, 5), 11ull);
    CHECK_EQ(readStats().hookHitCount, 2ull);
    CHECK_EQ(readStats().manifestVerified, 1u);
    CHECK_EQ(events().count("log:OL-MANIFEST state=verified sites=2"), 1);
    CHECK_EQ(ol_host_detach(), OL_OK);
    CHECK(std::memcmp(before, image.base + kAddOffset, kLength) == 0); // detach restored every byte
    CHECK_EQ(image.call(kAddOffset, 1, 2), 4ull);
}

void blockingDialogReturnsWithNoDialogs() {
    Image image;
    FakeHost host;
    prepare(host, image, manifestDir("dialog", "e2e-image", "", false),
            "[core]\nno_dialogs = true\n[boot]\ndialog_sites = [\"fn_dialog\"]\ndialog_result = 3\n");
    Release release{host};
    CHECK_EQ(host.attach(), OL_OK);
    auto future = std::async(std::launch::async, [&] { return image.call(kDialogOffset, 0, 0); });
    CHECK(future.wait_for(std::chrono::seconds(10)) == std::future_status::ready);
    CHECK_EQ(future.get(), 3ull);
    CHECK_EQ(events().count("log:OL-DIALOG-SUPPRESSED site=fn_dialog count=1"), 1);
}

void refusedManifestPatchesNothing(const std::string& manifest, const std::string& imageKey, const std::string& imageHash, const char* reason) {
    Image image;
    FakeHost host;
    prepare(host, image, manifest, "[boot]\nattach_hooks = [\"fn_add\"]\n");
    host.imageKey = imageKey;
    host.imageHash = imageHash;
    Release release{host};
    uint8_t before[kLength];
    std::memcpy(before, image.base + kAddOffset, kLength);
    CHECK_EQ(host.attach(), OL_OK); // a refused manifest never fails the attach
    CHECK(std::memcmp(before, image.base + kAddOffset, kLength) == 0);
    CHECK_EQ(readStats().manifestVerified, 0u);
    CHECK_EQ(readStats().hooksInstalled, 0u);
    CHECK_EQ(events().count("log:OL-MANIFEST state=refused"), 1);
    bool named = false;
    for (const std::string& e : events().all()) named = named || (e.rfind("log:OL-MANIFEST-ENTRY", 0) == 0 && e.find(reason) != std::string::npos);
    CHECK(named);
}

void badEntryHashRefused() { refusedManifestPatchesNothing(manifestDir("badhash", "e2e-image", "", true), "e2e-image", "", "reason=hash-mismatch"); }
void keyMismatchRefused() { refusedManifestPatchesNothing(manifestDir("badkey", "other-image", "", false), "e2e-image", "", "reason=image-key-mismatch"); }
void imagePinMismatchRefused() {
    refusedManifestPatchesNothing(manifestDir("badpin", "e2e-image", std::string(64, 'b'), false), "e2e-image", std::string(64, 'a'), "reason=image-hash-mismatch");
}

// Attach with in-memory sections while the path names `diskPath` (null = no path at all).
int32_t attachBuffers(FakeHost& host, const std::vector<std::pair<const char*, std::string>>& sections, const char* diskPath) {
    std::vector<ol_host_manifest_buffer> buffers;
    for (const auto& [name, text] : sections) buffers.push_back({name, text.data(), text.size()});
    host.refresh();
    host.info.manifestPath = diskPath;
    host.info.manifestBuffers = buffers.data();
    host.info.manifestBufferCount = static_cast<uint32_t>(buffers.size());
    return ol_host_attach(&host.info, &host.services, &host.callbacks);
}

void manifestBuffersNeverReadDisk() {
    const std::string good = manifestText("e2e-image", "", false);
    const std::string tampered = manifestDir("disk-tampered", "e2e-image", "", true);
    const std::string deleted = manifestDir("disk-deleted", "e2e-image", "", false);
    CHECK(DeleteFileA((deleted + "\\boot.toml").c_str()));
    CHECK(RemoveDirectoryA(deleted.c_str()));
    for (const char* diskPath : {static_cast<const char*>(nullptr), tampered.c_str(), deleted.c_str()}) {
        events().clear();
        Image image;
        FakeHost host;
        prepare(host, image, "unused", "[boot]\nattach_hooks = [\"fn_add\"]\n");
        Release release{host};
        CHECK_EQ(attachBuffers(host, {{"boot.toml", good}}, diskPath), OL_OK);
        CHECK_EQ(readStats().manifestVerified, 1u);
        CHECK_EQ(events().count("log:OL-MANIFEST state=verified sites=2"), 1);
        CHECK_EQ(image.call(kAddOffset, 1, 2), 4ull);
        CHECK_EQ(readStats().hookHitCount, 1ull);
    }
}

void disagreeingBuffersRefused() {
    Image image;
    FakeHost host;
    prepare(host, image, "unused", "[boot]\nattach_hooks = [\"fn_add\"]\n");
    Release release{host};
    uint8_t before[kLength];
    std::memcpy(before, image.base + kAddOffset, kLength);
    const std::string other = "schema_version = 2\n\n[image]\nkey = \"other-image\"\n";
    CHECK_EQ(attachBuffers(host, {{"boot.toml", manifestText("e2e-image", "", false)}, {"core.toml", other}}, nullptr), OL_OK);
    CHECK(std::memcmp(before, image.base + kAddOffset, kLength) == 0);
    CHECK_EQ(readStats().manifestVerified, 0u);
    CHECK_EQ(readStats().hooksInstalled, 0u);
    CHECK_EQ(events().count("log:OL-MANIFEST state=refused"), 1);
}

// A host built before the buffer fields: its path loads as before and bytes past structSize are ignored.
void olderStructSizeLoadsPath() {
    Image image;
    FakeHost host;
    prepare(host, image, manifestDir("older", "e2e-image", "", false), "[boot]\nattach_hooks = [\"fn_add\"]\n");
    Release release{host};
    host.refresh();
    host.info.structSize = static_cast<uint32_t>(offsetof(ol_host_attach_info, manifestBuffers));
    host.info.manifestBufferCount = 3;
    host.info.reserved1 = 1;
    CHECK_EQ(ol_host_attach(&host.info, &host.services, &host.callbacks), OL_OK);
    CHECK_EQ(readStats().manifestVerified, 1u);
    CHECK_EQ(image.call(kAddOffset, 1, 2), 4ull);
    CHECK_EQ(readStats().hookHitCount, 1ull);
}

} // namespace

int main(int argc, char** argv) {
    const std::vector<Case> cases = {
        {"hook_fires_after_attach_and_is_restored", hookFiresAfterAttachAndIsRestored},
        {"blocking_dialog_returns_with_no_dialogs", blockingDialogReturnsWithNoDialogs},
        {"bad_entry_hash_refused", badEntryHashRefused},
        {"key_mismatch_refused", keyMismatchRefused},
        {"image_pin_mismatch_refused", imagePinMismatchRefused},
        {"manifest_buffers_never_read_disk", manifestBuffersNeverReadDisk},
        {"disagreeing_buffers_refused", disagreeingBuffersRefused},
        {"older_struct_size_loads_path", olderStructSizeLoadsPath},
    };
    return runAll(cases, argc, argv, [] { events().clear(); });
}
