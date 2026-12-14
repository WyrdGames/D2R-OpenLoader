// Contract tests of the core lane: schema-v2 manifest store, thread queues, chained hooks, service tables.
#include <compose.h>
#include <openloader/patching/hook_service.h>
#include <openloader/patching/patching.h>
#include <sha256.hpp>

#include "../../../core/runtime/manifest_store.h"
#include "../../../core/runtime/thread_queues.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace openloader;
using namespace openloader::internal;
using std::chrono::milliseconds;

namespace {

int g_failures = 0;

#define CHECK(cond)                                                                    \
	do {                                                                               \
		if (!(cond)) {                                                                 \
			std::fprintf(stderr, "%s(%d): check failed: %s\n", __FILE__, __LINE__, #cond); \
			++g_failures;                                                              \
		}                                                                              \
	} while (0)

struct FakeRegistry final : Registry {
	std::map<ComponentId, void*>                         comps;
	std::map<Capability, std::pair<Availability, const char*>> caps;
	bool publish(ComponentId id, uint32_t, void* iface) noexcept override { return iface != nullptr && comps.emplace(id, iface).second; }
	void* find(ComponentId id, uint32_t) const noexcept override {
		const auto it = comps.find(id);
		return it == comps.end() ? nullptr : it->second;
	}
	void withdraw(ComponentId id) noexcept override { comps.erase(id); }
	void setCapability(Capability c, Availability a, const char* detail) noexcept override { caps[c] = {a, detail}; }
	Availability capability(Capability c) const noexcept override {
		const auto it = caps.find(c);
		return it == caps.end() ? Availability::NotSupplied : it->second.first;
	}
	const char* capabilityDetail(Capability c) const noexcept override {
		const auto it = caps.find(c);
		return it == caps.end() ? "" : it->second.second;
	}
};

struct FakeHost final : HostServices {
	AttachSnapshot            snapshot;
	std::vector<std::string>  lines;
	std::vector<std::pair<ol_task_fn, void*>> posted;
	bool                      canPost = true;
	const AttachSnapshot& attach() const noexcept override { return snapshot; }
	bool hasLogSink() const noexcept override { return true; }
	bool hasPostToGameThread() const noexcept override { return canPost; }
	bool hasVfsRead() const noexcept override { return false; }
	bool hasGameSymbols() const noexcept override { return false; }
	int32_t resolveGameSymbol(const char*, ol_symbol_kind_t, uint64_t*) noexcept override { return OL_SYM_NOT_FOUND; }
	void log(ol_log_level_t level, const char*, const char* message) noexcept override {
		lines.push_back(std::string(level == OL_LOG_ERROR ? "E " : "I ") + message);
	}
	int32_t postToGameThread(ol_task_fn task, void* context) noexcept override {
		posted.emplace_back(task, context);
		return OL_OK;
	}
	int32_t vfsRead(const char*, void*, size_t, size_t*) noexcept override { return OL_ERR_UNAVAILABLE; }
	bool logged(const std::string& text) const {
		for (const auto& line : lines) {
			if (line.find(text) != std::string::npos) return true;
		}
		return false;
	}
};

// An image with no PE headers: executable pages at rva 0, data at 0x8000.
struct Image {
	uint8_t* base = nullptr;
	size_t   size = 0x10000;
	Image() {
		base = static_cast<uint8_t*>(VirtualAlloc(nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
		std::memset(base, 0xCC, size);
	}
	~Image() { VirtualFree(base, 0, MEM_RELEASE); }
	void put(size_t rva, std::initializer_list<uint8_t> bytes) { std::memcpy(base + rva, bytes.begin(), bytes.size()); }
	std::vector<uint8_t> read(size_t rva, size_t length) const { return {base + rva, base + rva + length}; }
};

constexpr size_t kAdd  = 0x1000;  // mov rax,rcx; add rax,rdx; nop; nop; ret
constexpr size_t kCall = 0x1100;  // sub rsp,28; call kAdd; add rsp,28; ret
constexpr size_t kSlot = 0x8000;  // pointer slot holding kAdd's address
const std::initializer_list<uint8_t> kAddCode = {0x48, 0x89, 0xC8, 0x48, 0x01, 0xD0, 0x90, 0x90, 0xC3};

void buildImage(Image& image) {
	image.put(kAdd, kAddCode);
	image.put(kCall, {0x48, 0x83, 0xEC, 0x28, 0xE8, 0, 0, 0, 0, 0x48, 0x83, 0xC4, 0x28, 0xC3});
	const int32_t rel = static_cast<int32_t>(kAdd - (kCall + 9));
	std::memcpy(image.base + kCall + 5, &rel, 4);
	const uint64_t pointer = reinterpret_cast<uint64_t>(image.base + kAdd);
	std::memcpy(image.base + kSlot, &pointer, 8);
}

std::string maskedHash(const Image& image, size_t rva, size_t length, const std::string& mask) {
	std::vector<uint8_t> bytes = image.read(rva, length);
	for (size_t i = 0; i < length; ++i) {
		if (2 * i + 1 < mask.size() && mask.compare(2 * i, 2, "00") == 0) bytes[i] = 0;
	}
	return runtime::sha256Hex(bytes.data(), bytes.size());
}

std::string entryToml(const Image& image, const char* name, size_t rva, size_t length, const char* kind = "function", const std::string& mask = {},
                      const std::string& extra = {}) {
	char head[256];
	std::snprintf(head, sizeof(head), "\n[[entry]]\nname = \"%s\"\nside = \"fakegame\"\nkind = \"%s\"\nrva = 0x%zX\nlength = %zu\n", name, kind, rva, length);
	std::string text = head;
	if (!mask.empty()) text += "mask = \"" + mask + "\"\n";
	text += "sha256 = \"" + maskedHash(image, rva, length, mask) + "\"\n" + extra;
	return text;
}

std::string header(const char* key = "fakegame-test", const std::string& hash = {}) {
	return std::string("schema_version = 2\n\n[image]\nkey = \"") + key + "\"\n" + (hash.empty() ? "" : "sha256 = \"" + hash + "\"\n");
}

const std::string kCallMask = "ffffffffff00000000ffffffffff";

std::string pathString(const fs::path& path) {
	const auto text = path.u8string();
	return std::string(text.begin(), text.end());
}

struct TempDir {
	fs::path path;
	TempDir() {
		static std::atomic<int> counter{0};
		path = fs::temp_directory_path() / ("ol_core_contract_" + std::to_string(GetCurrentProcessId()) + "_" + std::to_string(counter++));
		fs::create_directories(path);
	}
	~TempDir() {
		std::error_code ec;
		fs::remove_all(path, ec);
	}
	fs::path write(const std::string& name, const std::string& text) const {
		std::ofstream(path / name, std::ios::binary) << text;
		return path / name;
	}
};

struct Env {
	FakeRegistry        registry;
	FakeHost            host;
	runtime::AttachPhase phase;
	std::string         key, hash, manifest;
	runtime::ManifestStoreImpl store;
	Env() : store(registry, host, phase) {}
	ManifestState load(const Image& image, const std::string& path, const std::string& imageKey = "fakegame-test", const std::string& imageHash = {}) {
		manifest = path;
		key      = imageKey;
		hash     = imageHash;
		host.snapshot.moduleBase   = reinterpret_cast<uintptr_t>(image.base);
		host.snapshot.moduleSize   = image.size;
		host.snapshot.imageKey     = key;
		host.snapshot.imageHash    = hash;
		host.snapshot.manifestPath = manifest;
		return store.load(host.snapshot);
	}
};

std::string standardManifest(const Image& image) {
	return header() + entryToml(image, "add", kAdd, 9) + entryToml(image, "call", kCall, 14, "function", kCallMask) +
	       entryToml(image, "slot", kSlot, 8, "pointer_slot", "0000000000000000");
}

// ---- manifest ---------------------------------------------------------------

void manifestMasked() {
	Image image;
	buildImage(image);
	TempDir dir;
	Env     env;
	CHECK(env.load(image, pathString(dir.write("core.toml", standardManifest(image)))) == ManifestState::Verified);
	CHECK(env.registry.capability(Capability::Manifest) == Availability::Available);
	CHECK(env.registry.capability(Capability::Hooks) == Availability::Available);
	CHECK(env.store.siteCount() == 3);
	SiteInfo info;
	CHECK(env.store.findSite("call", info) && info.address == reinterpret_cast<uintptr_t>(image.base) + kCall && info.side == ImageSide::Fakegame);
	CHECK(!env.store.findSite("missing", info));
	// Volatile bytes (rel32 displacement, relocated pointer) may change without breaking the hash.
	const int32_t other = 0x1234;
	std::memcpy(image.base + kCall + 5, &other, 4);
	const uint64_t moved = 0x7000123456789ull;
	std::memcpy(image.base + kSlot, &moved, 8);
	Env again;
	CHECK(again.load(image, env.manifest) == ManifestState::Verified);
	image.base[kCall + 1] ^= 1;  // an unmasked byte
	Env tampered;
	CHECK(tampered.load(image, env.manifest) == ManifestState::Refused);
	CHECK(tampered.host.logged("OL-MANIFEST-ENTRY name=call section=core reason=hash-mismatch"));
	CHECK(tampered.store.siteCount() == 0 && !tampered.store.findSite("add", info));
	CHECK(tampered.registry.capability(Capability::Hooks) == Availability::Refused);
}

void manifestFailClosed() {
	Image image;
	buildImage(image);
	TempDir dir;
	const std::string good = header() + entryToml(image, "add", kAdd, 9);
	struct Case { const char* name; std::string text; const char* expect; };
	const Case cases[] = {
	    {"unknown entry key", header() + entryToml(image, "add", kAdd, 9, "function", {}, "bytes = \"90909090\"\n"), "unknown key 'bytes'"},
	    {"unknown top key", "extra = 1\n" + good, "unknown top-level key"},
	    {"bad schema", "schema_version = 1\n[image]\nkey = \"fakegame-test\"\n", "schema_version must be 2"},
	    {"out of bounds", header() + entryToml(image, "add", kAdd, 9) + "\n[[entry]]\nname = \"oob\"\nside = \"fakegame\"\nrva = 0xFFF8\nlength = 16\nsha256 = \"" + std::string(64, '0') + "\"\n", "outside moduleSize"},
	    {"short function", header() + "\n[[entry]]\nname = \"s\"\nside = \"fakegame\"\nrva = 0x1000\nlength = 4\nsha256 = \"" + std::string(64, '0') + "\"\n", "entry shape"},
	    {"bad mask", header() + entryToml(image, "add", kAdd, 9, "function", "ff"), "mask"},
	    {"duplicate", header() + entryToml(image, "add", kAdd, 9) + entryToml(image, "add", kAdd, 9), "duplicate entry name"},
	    {"not toml", "this is = = not toml", "not valid TOML"},
	};
	for (const Case& c : cases) {
		Env env;
		CHECK(env.load(image, pathString(dir.write("core.toml", c.text))) == ManifestState::Refused);
		if (!env.host.logged(c.expect)) std::fprintf(stderr, "case '%s' missing log '%s'\n", c.name, c.expect);
		CHECK(env.host.logged(c.expect));
		CHECK(env.host.logged("OL-MANIFEST-REFUSED"));
		CHECK(env.store.siteCount() == 0);
	}
	Env missing;
	CHECK(missing.load(image, pathString(dir.path / "nope.toml")) == ManifestState::Refused);
	Env wrongKey;
	CHECK(wrongKey.load(image, pathString(dir.write("core.toml", good)), "other-key") == ManifestState::Refused);
	CHECK(wrongKey.host.logged("UNKNOWN IMAGE KEY"));
	// Entries are verified even when the image has no PE headers (the synthetic image has none).
	Env ok;
	CHECK(ok.load(image, pathString(dir.write("core.toml", good))) == ManifestState::Verified);
}

void manifestDirectory() {
	Image image;
	buildImage(image);
	TempDir dir;
	dir.write("core.toml", header() + entryToml(image, "add", kAdd, 9));
	dir.write("boot.toml", header() + entryToml(image, "call", kCall, 14, "function", kCallMask));
	dir.write("notes.txt", "ignored");
	Env env;
	CHECK(env.load(image, pathString(dir.path)) == ManifestState::Verified);
	SiteInfo info;
	CHECK(env.store.siteCount() == 2 && env.store.findSite("add", info) && info.section == "core");
	CHECK(env.store.findSite("call", info) && info.section == "boot");
	dir.write("misc.toml", header("different-key") + entryToml(image, "x", kAdd, 9));
	Env mismatch;
	CHECK(mismatch.load(image, pathString(dir.path)) == ManifestState::Refused);
	CHECK(mismatch.host.logged("reason=sections-disagree detail=\"[image] key\""));
	fs::remove(dir.path / "misc.toml");
	TempDir pinned;
	const std::string hash(64, 'a');
	pinned.write("boot.toml", header("fakegame-test", std::string(63, 'a') + 'b') + entryToml(image, "call", kCall, 14, "function", kCallMask));
	pinned.write("core.toml", header("fakegame-test", hash) + entryToml(image, "add", kAdd, 9));
	Env tampered;
	CHECK(tampered.load(image, pathString(pinned.path), "fakegame-test", hash) == ManifestState::Refused);
	CHECK(tampered.host.logged("reason=sections-disagree detail=\"[image] sha256\""));
	dir.write("Bad-Name.toml", header());
	Env badStem;
	CHECK(badStem.load(image, pathString(dir.path)) == ManifestState::Refused);
	CHECK(badStem.host.logged("section file stem"));
}

void imageIdentity() {
	Image image;
	buildImage(image);
	TempDir dir;
	const std::string hash(64, 'a');
	const std::string pinned = header("fakegame-test", hash) + entryToml(image, "add", kAdd, 9);
	const std::string path   = pathString(dir.write("core.toml", pinned));
	Env match;
	CHECK(match.load(image, path, "fakegame-test", hash) == ManifestState::Verified);
	const ImageIdentity id = match.store.identity();
	CHECK(id.key == "fakegame-test" && id.hash == hash && id.hashPinned && id.manifest == ManifestState::Verified);
	CHECK(match.registry.capability(Capability::ImageHash) == Availability::Available);
	Env wrong;
	CHECK(wrong.load(image, path, "fakegame-test", std::string(64, 'b')) == ManifestState::Refused);
	CHECK(wrong.host.logged("imageHash differs"));
	Env none;
	CHECK(none.load(image, path) == ManifestState::Refused);
	CHECK(none.host.logged("supplied no imageHash"));
	CHECK(none.registry.capability(Capability::ImageHash) == Availability::NotSupplied);
	CHECK(!none.store.identity().hashPinned && none.store.identity().manifest == ManifestState::Refused);
	Env unpinned;
	CHECK(unpinned.load(image, pathString(dir.write("core.toml", header() + entryToml(image, "add", kAdd, 9))), "fakegame-test", hash) == ManifestState::Verified);
	CHECK(!unpinned.store.identity().hashPinned && unpinned.store.identity().hash == hash);
}

void manifestBuffers() {
	Image image;
	buildImage(image);
	TempDir dir;
	const std::string core = header() + entryToml(image, "add", kAdd, 9);
	const std::string boot = header() + entryToml(image, "call", kCall, 14, "function", kCallMask);
	const std::string tampered = pathString(dir.write("core.toml", "not toml = = ="));
	const auto load = [&](Env& env, std::vector<ManifestBuffer> buffers, const std::string& path) {
		env.host.snapshot.manifestBuffers = buffers;
		return env.load(image, path);
	};

	SiteInfo info;
	for (const std::string& path : {std::string{}, tampered, pathString(dir.path / "deleted.toml")}) {
		Env env;
		CHECK(load(env, {{"core.toml", core}, {"boot.toml", boot}}, path) == ManifestState::Verified);
		CHECK(env.store.siteCount() == 2 && env.store.findSite("add", info) && info.section == "core");
		CHECK(env.store.siteAt(0, info) && info.name == "call" && info.section == "boot");  // byte order of name, as a directory
	}

	const std::string pinned = header("fakegame-test", std::string(64, 'a'));
	const std::string repinned = header("fakegame-test", std::string(64, 'b'));
	const std::string built = header() + "\n[build]\ntime_date_stamp = 1\nsize_of_image = 2\n";
	const std::string rebuilt = header() + "\n[build]\ntime_date_stamp = 1\nsize_of_image = 3\n";
	const std::string otherKey = header("other-key");
	const std::string huge = header() + "#" + std::string(4u * 1024u * 1024u, 'x');
	const std::string nul = core + std::string(1, '\0');
	struct Case { std::vector<ManifestBuffer> buffers; const char* expect; };
	const Case cases[] = {
	    {{{"core.toml", core}, {"misc.toml", otherKey}}, "reason=sections-disagree detail=\"[image] key\""},
	    {{{"core.toml", pinned}, {"misc.toml", repinned}}, "reason=sections-disagree detail=\"[image] sha256\""},
	    {{{"core.toml", built}, {"misc.toml", rebuilt}}, "reason=sections-disagree detail=\"[build]\""},
	    {{{"core.toml", core}, {"misc.toml", core}}, "duplicate entry name"},
	    {{{"core.toml", core}, {"misc.toml", {}}}, "schema_version must be 2"},
	    {{{"core.toml", nul}}, "not valid TOML"},
	    {{{"core.toml", huge}}, "larger than 4 MiB"},
	    {{{"core", core}}, "buffer name must be <section>.toml"},
	    {{{"core.txt", core}}, "buffer name must be <section>.toml"},
	    {{{"sub/core.toml", core}}, "buffer name must be <section>.toml"},
	    {{{"Bad-Name.toml", core}}, "section file stem"},
	};
	for (const Case& c : cases) {
		Env env;
		CHECK(load(env, c.buffers, {}) == ManifestState::Refused);
		if (!env.host.logged(c.expect)) std::fprintf(stderr, "case missing log '%s'\n", c.expect);
		CHECK(env.host.logged(c.expect));
		CHECK(env.host.logged("OL-MANIFEST-REFUSED"));
		CHECK(env.store.siteCount() == 0);
		CHECK(env.registry.capability(Capability::Hooks) == Availability::Refused);
	}
}

// ---- thread queues [LH-21] --------------------------------------------------

struct Ran {
	std::vector<int>             order;
	std::vector<TaskDisposition> how;
	std::thread::id              thread;
};

void recordTask(void* context, TaskDisposition how) noexcept {
	auto* pair = static_cast<std::pair<Ran*, int>*>(context);
	pair->first->order.push_back(pair->second);
	pair->first->how.push_back(how);
	pair->first->thread = std::this_thread::get_id();
}

void threadQueues() {
	FakeRegistry         registry;
	FakeHost             host;
	runtime::AttachPhase phase;
	phase.open = true;
	runtime::ThreadQueuesImpl queues(registry, host, phase);
	CHECK(!queues.isGameThread() && !queues.isUiThread());
	CHECK(registry.capability(Capability::GameThread) == Availability::NotSupplied);

	Ran ran;
	std::pair<Ran*, int> a{&ran, 1}, b{&ran, 2}, c{&ran, 3};
	CHECK(queues.postToGame({&recordTask, &a, 7}) == QueueStatus::Accepted);
	CHECK(queues.postToGame({&recordTask, &b, 8}) == QueueStatus::Accepted);
	CHECK(queues.postToGame({nullptr, nullptr, 7}) == QueueStatus::InvalidArgument);
	CHECK(ran.order.empty() && host.posted.size() == 1);  // never inline; one host drain on empty -> non-empty

	std::thread game([&] {
		CHECK(queues.enterCallback(ThreadRole::Game) == ThreadRoleLatch::Result::Latched);
		CHECK(queues.isGameThread() && !queues.isUiThread());
		CHECK(queues.enterCallback(ThreadRole::Game) == ThreadRoleLatch::Result::Matched);
		CHECK(queues.drain(ThreadRole::Game) == 2);
		CHECK(ran.thread == std::this_thread::get_id());
		CHECK(queues.enterCallback(ThreadRole::Ui) == ThreadRoleLatch::Result::Latched);
		CHECK(queues.isUiThread());
	});
	game.join();
	CHECK(!phase.open);
	CHECK(ran.order == std::vector<int>({1, 2}) && ran.how[0] == TaskDisposition::Run);
	CHECK(!queues.isGameThread() && !queues.isUiThread());  // this thread is neither
	CHECK(registry.capability(Capability::GameThread) == Availability::Available && registry.capability(Capability::UiThread) == Availability::Available);
	std::thread other([&] { CHECK(queues.enterCallback(ThreadRole::Game) == ThreadRoleLatch::Result::Mismatch); });
	other.join();

	ran = {};
	CHECK(queues.postToUi({&recordTask, &c, 9}) == QueueStatus::Accepted);
	CHECK(queues.postToGame({&recordTask, &a, 7}) == QueueStatus::Accepted);
	queues.cancelOwner(7);
	CHECK(ran.order == std::vector<int>({1}) && ran.how[0] == TaskDisposition::Cancelled);
	CHECK(queues.postToGame({&recordTask, &a, 7}) == QueueStatus::OwnerInactive);
	queues.shutdown();
	CHECK(ran.order.size() == 2 && ran.how[1] == TaskDisposition::Cancelled);  // the UI task was cancelled at shutdown
	CHECK(queues.postToGame({&recordTask, &a, 1}) == QueueStatus::ShuttingDown);
	CHECK(!queues.isUiThread());
}

// ---- hooks ------------------------------------------------------------------

using Fn = uint64_t(__cdecl*)(uint64_t, uint64_t);

struct HookEnv {
	Image                   image;
	TempDir                 dir;
	Env                     env;
	std::unique_ptr<HookService> hooks;
	HookEnv() {
		buildImage(image);
		CHECK(env.load(image, pathString(dir.write("core.toml", standardManifest(image)))) == ManifestState::Verified);
		hooks = patching::CreateHookService(env.store, env.host, env.phase.open);
	}
	Fn fn(size_t rva = kAdd) const { return reinterpret_cast<Fn>(image.base + rva); }
};

std::vector<int> g_trace;
void*            g_next[8];

template <int N, int Add>
uint64_t __cdecl passThrough(uint64_t a, uint64_t b) {
	g_trace.push_back(N);
	return reinterpret_cast<Fn>(g_next[N])(a, b) + Add;
}
uint64_t __cdecl replaceDetour(uint64_t a, uint64_t b) {
	g_trace.push_back(9);
	return a * 100 + b;
}

HookStatus install(HookEnv& e, int slot, void* detour, HookPlacement placement, int32_t priority, OwnerToken owner = kCoreOwner, const char* name = "",
                   HookLinkId* id = nullptr, bool exclusive = false, const char* site = "add") {
	HookRequest request;
	request.site      = site;
	request.placement = placement;
	request.priority  = priority;
	request.exclusive = exclusive;
	request.detour    = detour;
	request.next      = &g_next[slot];
	request.owner     = owner;
	request.ownerName = name;
	HookLinkId local = 0;
	const HookStatus status = e.hooks->install(request, id != nullptr ? *id : local);
	return status;
}

void chainOrder() {
	HookEnv e;
	CHECK(e.fn()(2, 3) == 5);
	const auto original = e.image.read(kAdd, 8);
	HookLinkId b1 = 0, b2 = 0, a1 = 0, r = 0;
	CHECK(install(e, 1, reinterpret_cast<void*>(&passThrough<1, 0>), HookPlacement::Before, 0, 11, "pluginA", &b1) == HookStatus::Ok);
	CHECK(install(e, 2, reinterpret_cast<void*>(&passThrough<2, 0>), HookPlacement::Before, -5, 12, "pluginB", &b2) == HookStatus::Ok);
	CHECK(install(e, 3, reinterpret_cast<void*>(&passThrough<3, 1000>), HookPlacement::After, 0, 11, "pluginA", &a1) == HookStatus::Ok);
	CHECK(b1 != 0 && b2 != 0 && a1 != 0 && b1 != b2 && b2 != a1);
	g_trace.clear();
	CHECK(e.fn()(2, 3) == 1005);
	CHECK(g_trace == std::vector<int>({2, 1, 3}));
	CHECK(install(e, 4, reinterpret_cast<void*>(&replaceDetour), HookPlacement::Replace, 0, 12, "pluginB", &r) == HookStatus::Ok);
	CHECK(install(e, 5, reinterpret_cast<void*>(&replaceDetour), HookPlacement::Replace, 1, 12, "pluginB") == HookStatus::ReplaceHeld);
	g_trace.clear();
	CHECK(e.fn()(2, 3) == 1203);
	CHECK(g_trace == std::vector<int>({2, 1, 3, 9}));

	HookLinkInfo chain[8];
	CHECK(e.hooks->queryChain("add", chain, 8) == 4);
	CHECK(chain[0].id == b2 && chain[1].id == b1 && chain[2].id == a1 && chain[3].id == r);
	CHECK(chain[0].owner == 12 && std::string(chain[0].ownerName.data()) == "pluginB" && chain[1].owner == 11 && chain[3].placement == HookPlacement::Replace);
	CHECK(e.hooks->queryChain("add", nullptr, 0) == 4 && e.hooks->queryChain("nothing", chain, 8) == 0);

	CHECK(e.hooks->remove(r, milliseconds(500)) == HookStatus::Ok);
	CHECK(e.hooks->remove(r, milliseconds(500)) == HookStatus::NotFound);
	CHECK(e.fn()(2, 3) == 1005);
	CHECK(e.hooks->removeOwner(12, milliseconds(500)) == HookStatus::Ok);
	g_trace.clear();
	CHECK(e.fn()(2, 3) == 1005 && g_trace == std::vector<int>({1, 3}));
	CHECK(install(e, 6, reinterpret_cast<void*>(&passThrough<6, 0>), HookPlacement::Before, 0, 12, "pluginB") == HookStatus::OwnerInactive);
	CHECK(e.hooks->removeOwner(11, milliseconds(500)) == HookStatus::Ok);
	CHECK(e.hooks->queryChain("add", chain, 8) == 0);
	CHECK(e.image.read(kAdd, 8) == original && e.fn()(2, 3) == 5);

	CHECK(install(e, 1, reinterpret_cast<void*>(&passThrough<1, 0>), HookPlacement::Before, 0, kCoreOwner, "", nullptr, false, "unknown") == HookStatus::UnknownSite);
	HookRequest bad;
	bad.site = "add";
	CHECK(e.hooks->install(bad, b1) == HookStatus::InvalidArgument);
	CHECK(install(e, 1, reinterpret_cast<void*>(&passThrough<1, 0>), HookPlacement::Before, 0, kCoreOwner, "", nullptr, false, "call") == HookStatus::Ok);
	g_trace.clear();
	CHECK(e.fn(kCall)(2, 3) == 5 && g_trace == std::vector<int>({1}));  // a rel32 call inside the hooked prologue survives
	CHECK(e.hooks->attachPhaseOpen());
}

void chainExclusive() {
	HookEnv e;
	HookLinkId x = 0;
	void*      pass = reinterpret_cast<void*>(&passThrough<1, 0>);
	CHECK(install(e, 1, pass, HookPlacement::Before, 0, 21, "legacy", &x, true) == HookStatus::Ok);
	CHECK(install(e, 2, pass, HookPlacement::Before, 0, 22, "other") == HookStatus::ExclusiveHeld);
	HookLinkInfo info[2];
	CHECK(e.hooks->queryChain("add", info, 2) == 1 && info[0].exclusive);
	CHECK(e.hooks->remove(x, milliseconds(500)) == HookStatus::Ok);
	CHECK(install(e, 2, pass, HookPlacement::Before, 0, 22, "other") == HookStatus::Ok);
	CHECK(install(e, 3, pass, HookPlacement::Before, 0, 21, "legacy", nullptr, true) == HookStatus::SiteNotEmpty);
	CHECK(e.hooks->removeOwner(22, milliseconds(500)) == HookStatus::Ok);

	// An unverified manifest installs nothing.
	Env refused;
	CHECK(refused.load(e.image, pathString(e.dir.path / "nope.toml")) == ManifestState::Refused);
	auto unverified = patching::CreateHookService(refused.store, refused.host, refused.phase.open);
	HookRequest request;
	request.site   = "add";
	request.detour = pass;
	request.next   = &g_next[0];
	HookLinkId id  = 0;
	CHECK(unverified->install(request, id) == HookStatus::ManifestRefused && id == 0);
	CHECK(e.fn()(1, 1) == 2);
}

void chainSlots() {
	HookEnv e;
	auto slotCall = [&] { return (*reinterpret_cast<Fn*>(e.image.base + kSlot))(2, 3); };
	CHECK(slotCall() == 5);
	HookLinkId first = 0;
	CHECK(install(e, 1, reinterpret_cast<void*>(&passThrough<1, 7>), HookPlacement::Before, 0, 31, "slotA", &first, false, "slot") == HookStatus::Ok);
	CHECK(install(e, 2, reinterpret_cast<void*>(&passThrough<2, 70>), HookPlacement::After, 0, 32, "slotB", nullptr, false, "slot") == HookStatus::Ok);
	g_trace.clear();
	CHECK(slotCall() == 82 && g_trace == std::vector<int>({1, 2}));
	CHECK(e.hooks->removeOwner(31, milliseconds(500)) == HookStatus::Ok);
	CHECK(slotCall() == 75);
	CHECK(e.hooks->removeOwner(32, milliseconds(500)) == HookStatus::Ok);
	uint64_t restored = 0;
	std::memcpy(&restored, e.image.base + kSlot, 8);
	CHECK(restored == reinterpret_cast<uint64_t>(e.image.base + kAdd) && slotCall() == 5);
}

// ---- concurrency and unload [LH-01..03] [LH-13] ------------------------------

std::atomic<uint64_t> g_calls[4];
template <int N>
uint64_t __cdecl counting(uint64_t a, uint64_t b) {
	g_calls[N].fetch_add(1, std::memory_order_relaxed);
	return reinterpret_cast<Fn>(g_next[N])(a, b);
}

void chainConcurrency() {
	HookEnv e;
	CHECK(install(e, 0, reinterpret_cast<void*>(&counting<0>), HookPlacement::Before, 0, 41, "c0") == HookStatus::Ok);
	CHECK(install(e, 1, reinterpret_cast<void*>(&counting<1>), HookPlacement::Before, 1, 42, "c1") == HookStatus::Ok);
	CHECK(install(e, 2, reinterpret_cast<void*>(&counting<2>), HookPlacement::After, 0, 43, "c2") == HookStatus::Ok);
	std::atomic<bool>     stop{false};
	std::atomic<uint64_t> wrong{0};
	std::thread           churn([&] {
        while (!stop.load()) {
            HookLinkId id = 0;
            if (install(e, 3, reinterpret_cast<void*>(&counting<3>), HookPlacement::Before, 2, 44, "churn", &id) == HookStatus::Ok) {
                HookStatus status = e.hooks->remove(id, milliseconds(5000));
                if (status != HookStatus::Ok) wrong.fetch_add(1);
            }
        }
    });
	std::vector<std::thread> workers;
	for (int t = 0; t < 4; ++t) {
		workers.emplace_back([&, t] {
			for (uint64_t i = 0; i < 20000; ++i) {
				if (e.fn()(i, t) != i + static_cast<uint64_t>(t)) wrong.fetch_add(1);
			}
		});
	}
	for (auto& w : workers) w.join();
	stop = true;
	churn.join();
	CHECK(wrong.load() == 0);
	CHECK(g_calls[0].load() == 80000 && g_calls[1].load() == 80000 && g_calls[2].load() == 80000);
	CHECK(e.hooks->removeOwner(41, milliseconds(500)) == HookStatus::Ok && e.hooks->removeOwner(42, milliseconds(500)) == HookStatus::Ok);
	CHECK(e.hooks->removeOwner(43, milliseconds(500)) == HookStatus::Ok);
}

HANDLE g_entered = nullptr;
HANDLE g_release = nullptr;
uint64_t __cdecl blocking(uint64_t a, uint64_t b) {
	SetEvent(g_entered);
	WaitForSingleObject(g_release, 10000);
	return reinterpret_cast<Fn>(g_next[0])(a, b) + 1;
}

void unloadInCall() {
	HookEnv e;
	g_entered = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	g_release = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	HookLinkId id = 0;
	CHECK(install(e, 0, reinterpret_cast<void*>(&blocking), HookPlacement::Before, 0, 51, "blocker", &id) == HookStatus::Ok);
	uint64_t result = 0;
	std::thread caller([&] { result = e.fn()(20, 22); });
	WaitForSingleObject(g_entered, 10000);
	HookLinkInfo info[2];
	CHECK(e.hooks->queryChain("add", info, 2) == 1 && info[0].inFlight == 1 && !info[0].bypassed);
	CHECK(e.hooks->remove(id, milliseconds(50)) == HookStatus::Busy);
	CHECK(e.hooks->queryChain("add", info, 2) == 1 && info[0].bypassed && info[0].inFlight == 1);
	CHECK(e.fn()(1, 2) == 3);  // new calls skip the bypassed link
	std::thread releaser([&] {
		Sleep(100);
		SetEvent(g_release);
	});
	CHECK(e.hooks->remove(id, milliseconds(5000)) == HookStatus::Ok);  // waits for the in-flight call
	releaser.join();
	caller.join();
	CHECK(result == 43);
	CHECK(e.hooks->queryChain("add", info, 2) == 0);
	CloseHandle(g_entered);
	CloseHandle(g_release);
}

// ---- compose, link and tables -----------------------------------------------

struct FakeOwners final : OwnerResolver {
	int uses = 0;
	bool find(const void*, OwnerRef& out) const noexcept override { out.token = 5; out.pluginId = "fake"; return true; }
	bool acquireUse(const void*, OwnerRef& out, uintptr_t& use) noexcept override { ++uses; use = 1; return find(nullptr, out); }
	void releaseUse(uintptr_t) noexcept override { --uses; }
};

struct FakeRegistrar final : compat::ServiceTableRegistrar {
	std::map<uint32_t, std::pair<uint32_t, const void*>> tables;
	bool registerTable(uint32_t id, uint32_t version, const void* table) noexcept override { return table != nullptr && tables.emplace(id, std::make_pair(version, table)).second; }
	void unregisterTable(uint32_t id) noexcept override { tables.erase(id); }
};

void composeAndTables() {
	Image image;
	buildImage(image);
	TempDir      dir;
	FakeRegistry registry;
	FakeHost     host;
	FakeOwners   owners;
	FakeRegistrar registrar;
	const std::string path = pathString(dir.write("core.toml", standardManifest(image)));
	host.snapshot.moduleBase   = reinterpret_cast<uintptr_t>(image.base);
	host.snapshot.moduleSize   = image.size;
	host.snapshot.imageKey     = "fakegame-test";
	host.snapshot.manifestPath = path;
	registry.publishAs(host);
	registry.publishAs(owners);
	registry.publishAs(registrar);
	compose::ComposeContext context{registry, host.snapshot};
	CHECK(compose::composeRuntime(context) == OL_OK);
	CHECK(compose::composeRuntime(context) == OL_ERR_INTERNAL);
	auto* manifest = registry.findAs<ManifestStore>();
	auto* hooks    = registry.findAs<HookService>();
	auto* queues   = registry.findAs<ThreadQueues>();
	CHECK(manifest != nullptr && hooks != nullptr && queues != nullptr);
	CHECK(compose::publisherOf(ComponentId::HookService) == compose::Lane::Runtime);
	CHECK(compose::linkRuntime(context) == OL_OK);
	CHECK(registrar.tables.size() == 2);
	CHECK(registrar.tables.count(10) == 1 && registrar.tables[10].first == 1 && registrar.tables[10].second == &patching::DiagnosticsServiceTable());
	CHECK(registrar.tables.count(19) == 1 && registrar.tables[19].first == 1 && registrar.tables[19].second == &patching::MutationServiceTable());
	CHECK(manifest->load(host.snapshot) == ManifestState::Verified);
	CHECK(hooks->attachPhaseOpen());
	HookLinkId id = 0;
	HookRequest request;
	request.site   = "add";
	request.detour = reinterpret_cast<void*>(&passThrough<1, 0>);
	request.next   = &g_next[1];
	CHECK(hooks->install(request, id) == HookStatus::Ok && id != 0);
	CHECK(reinterpret_cast<Fn>(image.base + kAdd)(4, 5) == 9);
	CHECK(queues->enterCallback(ThreadRole::Game) == ThreadRoleLatch::Result::Latched);
	CHECK(!hooks->attachPhaseOpen());
	compose::unlinkRuntime(context);
	CHECK(registrar.tables.empty());
	compose::decomposeRuntime(context);  // restores the hook with the session
	CHECK(registry.findAs<HookService>() == nullptr && image.read(kAdd, 9) == std::vector<uint8_t>(kAddCode));
}

// ---- the core-sites image ---------------------------------------------------

void sitesImage(const char* dll, const char* manifestPath) {
	const HMODULE module = LoadLibraryA(dll);
	CHECK(module != nullptr);
	if (module == nullptr) return;
	const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(module);
	const auto* nt  = reinterpret_cast<const IMAGE_NT_HEADERS64*>(reinterpret_cast<const uint8_t*>(module) + dos->e_lfanew);
	FakeRegistry registry;
	FakeHost     host;
	runtime::AttachPhase phase;
	runtime::ManifestStoreImpl store(registry, host, phase);
	host.snapshot.moduleBase   = reinterpret_cast<uintptr_t>(module);
	host.snapshot.moduleSize   = nt->OptionalHeader.SizeOfImage;
	host.snapshot.imageKey     = "fakegame-x64";
	host.snapshot.manifestPath = manifestPath;
	CHECK(store.load(host.snapshot) == ManifestState::Verified);
	for (const std::string& line : host.lines) std::fprintf(stderr, "%s\n", line.c_str());
	auto hooks = patching::CreateHookService(store, host, phase.open);
	auto add   = reinterpret_cast<Fn>(GetProcAddress(module, "site_core_call"));
	CHECK(add != nullptr && add(40, 2) == 42);
	HookLinkId id = 0;
	HookRequest request;
	request.site   = "core_call";
	request.detour = reinterpret_cast<void*>(&passThrough<1, 1>);
	request.next   = &g_next[1];
	CHECK(hooks->install(request, id) == HookStatus::Ok);
	CHECK(add != nullptr && add(40, 2) == 43);
	CHECK(hooks->remove(id, milliseconds(500)) == HookStatus::Ok && add(40, 2) == 42);
	FreeLibrary(module);
}

}  // namespace

int main(int argc, char** argv) {
	if (argc < 2) return 2;
	const std::string name = argv[1];
	const std::map<std::string, void (*)()> tests = {
	    {"manifest_masked", manifestMasked}, {"manifest_fail_closed", manifestFailClosed}, {"manifest_directory", manifestDirectory},
	    {"manifest_buffers", manifestBuffers},
	    {"image_identity", imageIdentity}, {"thread_queues", threadQueues}, {"chain_order", chainOrder}, {"chain_exclusive", chainExclusive},
	    {"chain_slots", chainSlots}, {"chain_concurrency", chainConcurrency}, {"unload_in_call", unloadInCall},
	    {"compose_and_tables", composeAndTables}};
	if (name == "sites_image" && argc >= 4) sitesImage(argv[2], argv[3]);
	else if (tests.count(name) != 0) tests.at(name)();
	else return 2;
	std::printf("%s: %s\n", name.c_str(), g_failures == 0 ? "ok" : "FAILED");
	return g_failures == 0 ? 0 : 1;
}
