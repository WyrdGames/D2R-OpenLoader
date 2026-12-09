// Plugin archive contract tests [SP-05]: approval gating, ZIP hardening and mount hygiene.
// Host-neutral; on Linux it links file_hash_stub.cpp in place of the BCrypt hash.

#include <openloader/core/file_hash.h>
#include <openloader/core/log.h>
#include <openloader/runtime/archives.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using openloader::runtime::DiscoverArchives;
using openloader::runtime::ExtractArchive;

namespace {

int g_pass = 0;
int g_fail = 0;

void Check(bool condition, const char* test, int line) {
	if (condition) {
		++g_pass;
	} else {
		std::fprintf(stderr, "FAIL line %d: %s\n", line, test);
		++g_fail;
	}
}

#define CHECK(cond) Check((cond), #cond, __LINE__)

struct ZipEntrySpec {
	std::string name;
	std::string data;
	uint16_t flags = 0;
	uint16_t compression = 0;
	int64_t compressedSize = -1;   // -1: data.size()
	int64_t uncompressedSize = -1; // -1: data.size()
	uint32_t externalAttributes = 0;
	uint16_t versionMadeBy = 20;
};

void Put16(std::string& out, uint16_t v) {
	out.push_back(static_cast<char>(v & 0xFF));
	out.push_back(static_cast<char>(v >> 8));
}

void Put32(std::string& out, uint32_t v) {
	for (int i = 0; i < 4; ++i) out.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
}

std::string BuildZip(const std::vector<ZipEntrySpec>& entries) {
	std::string out;
	std::string central;
	for (const auto& e : entries) {
		const uint32_t offset = static_cast<uint32_t>(out.size());
		const uint32_t csize = e.compressedSize < 0 ? static_cast<uint32_t>(e.data.size()) : static_cast<uint32_t>(e.compressedSize);
		const uint32_t usize = e.uncompressedSize < 0 ? static_cast<uint32_t>(e.data.size()) : static_cast<uint32_t>(e.uncompressedSize);
		Put32(out, 0x04034b50);
		Put16(out, 20);
		Put16(out, e.flags);
		Put16(out, e.compression);
		Put16(out, 0);
		Put16(out, 0);
		Put32(out, 0);
		Put32(out, csize);
		Put32(out, usize);
		Put16(out, static_cast<uint16_t>(e.name.size()));
		Put16(out, 0);
		out += e.name;
		out += e.data;

		Put32(central, 0x02014b50);
		Put16(central, e.versionMadeBy);
		Put16(central, 20);
		Put16(central, e.flags);
		Put16(central, e.compression);
		Put16(central, 0);
		Put16(central, 0);
		Put32(central, 0);
		Put32(central, csize);
		Put32(central, usize);
		Put16(central, static_cast<uint16_t>(e.name.size()));
		Put16(central, 0);
		Put16(central, 0);
		Put16(central, 0);
		Put16(central, 0);
		Put32(central, e.externalAttributes);
		Put32(central, offset);
		central += e.name;
	}
	const uint32_t cdOffset = static_cast<uint32_t>(out.size());
	out += central;
	Put32(out, 0x06054b50);
	Put16(out, 0);
	Put16(out, 0);
	Put16(out, static_cast<uint16_t>(entries.size()));
	Put16(out, static_cast<uint16_t>(entries.size()));
	Put32(out, static_cast<uint32_t>(central.size()));
	Put32(out, cdOffset);
	Put16(out, 0);
	return out;
}

void WriteFile(const fs::path& path, const std::string& bytes) {
	fs::create_directories(path.parent_path());
	std::ofstream f(path, std::ios::binary | std::ios::trunc);
	f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

class CaptureLog final : public openloader::core::LogSink {
public:
	void Write(openloader::core::LogLevel level, std::string_view message) noexcept override {
		try {
			std::lock_guard lock(mutex_);
			lines.emplace_back(level, std::string(message));
		} catch (...) {}
	}
	bool Has(openloader::core::LogLevel level, const std::string& needle) const {
		for (const auto& [l, text] : lines) {
			if (l == level && text.find(needle) != std::string::npos) return true;
		}
		return false;
	}
	std::vector<std::pair<openloader::core::LogLevel, std::string>> lines;

private:
	std::mutex mutex_;
};

fs::path WorkRoot() {
	static const fs::path root = fs::temp_directory_path() / ("ol-archive-tests-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	return root;
}

fs::path FreshDir(const std::string& name) {
	const auto dir = WorkRoot() / name;
	std::error_code ec;
	fs::remove_all(dir, ec);
	fs::create_directories(dir);
	return dir;
}

std::vector<ZipEntrySpec> GoodPlugin() {
	return {ZipEntrySpec {"plugin.dll", "MZ-fake-dll"}, ZipEntrySpec {"data/", ""},
	        ZipEntrySpec {"data/readme.txt", "hello"}};
}

bool Extracts(const std::vector<ZipEntrySpec>& entries, const std::string& tag, std::string* errorOut = nullptr) {
	const auto dir = FreshDir("extract-" + tag);
	WriteFile(dir / "a.zip", BuildZip(entries));
	std::string error;
	const bool ok = ExtractArchive(dir / "a.zip", dir / "mount", error);
	if (errorOut != nullptr) *errorOut = error;
	if (!ok) {
		// Validation runs before anything is written: a rejected archive leaves no mount.
		std::error_code ec;
		CHECK(!fs::exists(dir / "mount" / "plugin.dll", ec));
	}
	return ok;
}

void TestExtractGood() {
	const auto dir = FreshDir("good");
	WriteFile(dir / "a.zip", BuildZip(GoodPlugin()));
	// Stale content from an earlier session must not survive.
	WriteFile(dir / "mount" / "stale.dll", "old");
	WriteFile(dir / "mount" / "data" / "stale.txt", "old");
	std::string error;
	CHECK(ExtractArchive(dir / "a.zip", dir / "mount", error));
	CHECK(error.empty());
	CHECK(fs::exists(dir / "mount" / "plugin.dll"));
	CHECK(fs::exists(dir / "mount" / "data" / "readme.txt"));
	CHECK(!fs::exists(dir / "mount" / "stale.dll"));
	CHECK(!fs::exists(dir / "mount" / "data" / "stale.txt"));
}

void TestExtractRejects() {
	std::string err;
	auto base = GoodPlugin();

	auto sizes = base;
	sizes[0].compressedSize = 4; // store entry whose declared sizes disagree
	CHECK(!Extracts(sizes, "sizes", &err));
	CHECK(err.find("sizes disagree") != std::string::npos);

	auto oversized = base;
	oversized[0].compressedSize = 65 * 1024 * 1024;
	oversized[0].uncompressedSize = 65 * 1024 * 1024;
	CHECK(!Extracts(oversized, "oversized", &err));

	auto lyingSmall = base;
	lyingSmall[0].uncompressedSize = 1; // small uncompressed claim, bigger stored payload
	CHECK(!Extracts(lyingSmall, "lying", &err));

	std::vector<ZipEntrySpec> cumulative;
	for (int i = 0; i < 5; ++i) {
		ZipEntrySpec e {"big" + std::to_string(i) + ".bin", ""};
		e.compressedSize = 60 * 1024 * 1024;
		e.uncompressedSize = 60 * 1024 * 1024;
		cumulative.push_back(e);
	}
	CHECK(!Extracts(cumulative, "cumulative", &err));
	CHECK(err.find("256 MiB") != std::string::npos);

	auto encrypted = base;
	encrypted[0].flags = 0x0001;
	CHECK(!Extracts(encrypted, "encrypted", &err));
	CHECK(err.find("encrypted") != std::string::npos);

	auto descriptor = base;
	descriptor[0].flags = 0x0008;
	CHECK(!Extracts(descriptor, "descriptor", &err));
	CHECK(err.find("data descriptor") != std::string::npos);

	auto nul = base;
	nul[2].name = std::string("data/a\0b.txt", 12);
	CHECK(!Extracts(nul, "nul", &err));
	CHECK(err.find("NUL") != std::string::npos);

	auto unixLink = base;
	unixLink[2].externalAttributes = 0120777u << 16;
	unixLink[2].versionMadeBy = (3 << 8) | 20;
	CHECK(!Extracts(unixLink, "symlink", &err));
	CHECK(err.find("symbolic link") != std::string::npos);

	auto reparse = base;
	reparse[2].externalAttributes = 0x0400;
	CHECK(!Extracts(reparse, "reparse", &err));
	CHECK(err.find("symbolic link") != std::string::npos);

	auto traversal = base;
	traversal[2].name = "../escape.txt";
	CHECK(!Extracts(traversal, "traversal", &err));

	auto deflate = base;
	deflate[0].compression = 8;
	CHECK(!Extracts(deflate, "deflate", &err));

	// Truncated file: the central directory cannot be found.
	const auto dir = FreshDir("truncated");
	auto bytes = BuildZip(base);
	bytes.resize(bytes.size() - 10);
	WriteFile(dir / "a.zip", bytes);
	CHECK(!ExtractArchive(dir / "a.zip", dir / "mount", err));
}

std::string HashOf(const fs::path& path) {
	const auto h = openloader::core::Sha256OfFile(path);
	return h ? *h : std::string();
}

void TestDiscoveryApproval() {
	using openloader::core::LogLevel;
	const auto root = FreshDir("discovery");
	const auto plugins = root / "plugins";
	WriteFile(plugins / "fx.alpha.zip", BuildZip(GoodPlugin()));
	auto other = GoodPlugin();
	other[2].data = "different bytes";
	WriteFile(plugins / "fx.beta.zip", BuildZip(other));
	WriteFile(plugins / "..zip", BuildZip(GoodPlugin())); // stem "." must never name a mount
	const auto alphaHash = HashOf(plugins / "fx.alpha.zip");
	CHECK(alphaHash.size() == 64);

	// No approval file: open by default.
	{
		CaptureLog log;
		const auto r = DiscoverArchives(plugins, root / "session0", root / "absent.toml", &log);
		CHECK(r.archives.size() == 2);
		CHECK(r.skipped.empty());
		CHECK(log.Has(LogLevel::Info, "[PLUGIN-HASH] plugin=fx.alpha sha256=" + alphaHash));
		CHECK(fs::exists(root / "session0" / "fx.alpha" / "plugin.dll"));
		CHECK(!fs::exists(root / "session0" / ".staging"));
	}

	// Approval file lists only alpha: beta is skipped with the WARN line and never extracted.
	{
		WriteFile(root / "approved.toml", "[approved]\n\"" + alphaHash + "\" = \"alpha\"\n");
		CaptureLog log;
		const auto r = DiscoverArchives(plugins, root / "session1", root / "approved.toml", &log);
		CHECK(r.archives.size() == 1);
		CHECK(r.archives.size() == 1 && r.archives[0].pluginId == "fx.alpha");
		CHECK(r.archives.size() == 1 && r.archives[0].sha256 == alphaHash);
		CHECK(r.skipped.size() == 1 && r.skipped[0] == "fx.beta.zip");
		CHECK(log.Has(LogLevel::Warn, "OL-HOST [ARCHIVE-NOT-APPROVED] plugin=fx.beta"));
		CHECK(!fs::exists(root / "session1" / "fx.beta"));
	}

	// A parse error approves nothing.
	{
		WriteFile(root / "broken.toml", "[approved\n");
		CaptureLog log;
		const auto r = DiscoverArchives(plugins, root / "session2", root / "broken.toml", &log);
		CHECK(r.archives.empty());
		CHECK(r.skipped.size() == 2);
		CHECK(log.Has(LogLevel::Error, "[APPROVAL-PARSE-ERROR]"));
	}

	// Empty path: no approval file.
	{
		const auto r = DiscoverArchives(plugins, root / "session3", fs::path());
		CHECK(r.archives.size() == 2);
	}
}

} // namespace

int main(int argc, char** argv) {
	const char* filter = argc > 1 ? argv[1] : nullptr;
	auto run = [&](const char* name, void (*fn)()) {
		if (filter == nullptr || std::strcmp(filter, name) == 0) {
			std::fprintf(stderr, "--- %s ---\n", name);
			fn();
		}
	};
	run("extract_good", TestExtractGood);
	run("extract_rejects", TestExtractRejects);
	run("discovery_approval", TestDiscoveryApproval);

	std::error_code ec;
	fs::remove_all(WorkRoot(), ec);
	std::fprintf(stderr, "\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail > 0 ? 1 : 0;
}
