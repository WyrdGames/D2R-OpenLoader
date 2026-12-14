#include <openloader/core/toml_patch.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

using namespace openloader::core;

namespace {

[[noreturn]] void Fail(const char* file, int line, const std::string& message) {
	std::fprintf(stderr, "%s:%d: %s\n", file, line, message.c_str());
	std::exit(1);
}

#define CHECK(condition)                                                        \
	do {                                                                        \
		if (!(condition)) {                                                     \
			Fail(__FILE__, __LINE__, "check failed: " #condition);              \
		}                                                                       \
	} while (false)

#define CHECK_EQ(actual, expected)                                                               \
	do {                                                                                         \
		const auto check_actual_   = (actual);                                                   \
		const auto check_expected_ = (expected);                                                 \
		if (!(check_actual_ == check_expected_)) {                                               \
			Fail(__FILE__, __LINE__, "check failed: " #actual " == " #expected);                 \
		}                                                                                        \
	} while (false)

std::string ReadAll(const std::filesystem::path& path) {
	std::ifstream in(path, std::ios::binary);
	CHECK(static_cast<bool>(in));
	std::ostringstream ss;
	ss << in.rdbuf();
	return ss.str();
}

void WriteAll(const std::filesystem::path& path, std::string_view content) {
	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	CHECK(static_cast<bool>(out));
	out.write(content.data(), static_cast<std::streamsize>(content.size()));
	CHECK(static_cast<bool>(out));
}

struct ScopedTempDir {
	std::filesystem::path path;

	ScopedTempDir() {
		const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
		path            = std::filesystem::temp_directory_path() / ("ol_toml_patch_test_" + std::to_string(tick));
		std::error_code ec;
		std::filesystem::remove_all(path, ec);
		CHECK(std::filesystem::create_directories(path, ec));
	}

	~ScopedTempDir() {
		std::error_code ec;
		std::filesystem::remove_all(path, ec);
	}
};

void TestCommentPreservation() {
	const std::string original =
		"# Top-of-file banner comment\n"
		"# Second banner line\n"
		"\n"
		"[core] # core section comment\n"
		"  # full-line comment before enabled\n"
		"  enabled = false   # toggle core\n"
		"  title = \"hello # not a comment \\\"#still\\\" \\\\\" # real inline comment\n"
		"  literal = 'C:\\path\\#notcomment' # literal inline comment\n"
		"  count = 10 # keep count comment\n";

	const std::vector<TomlPatchEntry> edits = {
		{"core", "enabled", true},
		{"core", "title", std::string("new # value")},
		{"core", "literal", std::string("D:\\dir\\file")},
		{"core", "count", int64_t {42}},
	};

	std::string out;
	std::string error;
	CHECK(PatchTomlText(original, edits, out, error));
	CHECK(error.empty());

	const std::string expected =
		"# Top-of-file banner comment\n"
		"# Second banner line\n"
		"\n"
		"[core] # core section comment\n"
		"  # full-line comment before enabled\n"
		"  enabled = true   # toggle core\n"
		"  title = \"new # value\" # real inline comment\n"
		"  literal = \"D:\\\\dir\\\\file\" # literal inline comment\n"
		"  count = 42 # keep count comment\n";
	CHECK_EQ(out, expected);
}

void TestUnknownKeysAndSectionsPreserved() {
	const std::string original =
		"root_unknown = \"stay\"\n"
		"\n"
		"[plugins]\n"
		"custom_flag = true\n"
		"load_timeout = 5000\n"
		"notes = \"\"\"\n"
		"[d2rcore.items]\n"
		"fake_key = 1\n"
		"\"\"\"\n"
		"\n"
		"[unknown_section]\n"
		"foo = [1, 2, 3]\n"
		"\n"
		"[[array_of_tables]]\n"
		"load_timeout = 999\n";

	const std::vector<TomlPatchEntry> edits = {
		{"plugins", "load_timeout", int64_t {8000}},
		{"", "root_toggle", true},
	};

	std::string out;
	std::string error;
	CHECK(PatchTomlText(original, edits, out, error));

	const std::string expected =
		"root_unknown = \"stay\"\n"
		"root_toggle = true\n"
		"\n"
		"[plugins]\n"
		"custom_flag = true\n"
		"load_timeout = 8000\n"
		"notes = \"\"\"\n"
		"[d2rcore.items]\n"
		"fake_key = 1\n"
		"\"\"\"\n"
		"\n"
		"[unknown_section]\n"
		"foo = [1, 2, 3]\n"
		"\n"
		"[[array_of_tables]]\n"
		"load_timeout = 999\n";
	CHECK_EQ(out, expected);
}

void TestDottedSectionsAndInsertion() {
	const std::string original =
		"[ d2rcore . items ] # items header\n"
		"stack_size = 20\n"
		"\n"
		"[d2rcore.stash]\n"
		"pages = 3\n"
		"\n"
		"[d2rcore.save_format]\n"
		"version = 99\n";

	const std::vector<TomlPatchEntry> edits = {
		{"d2rcore.items", "stack_size", int64_t {100}},
		{"d2rcore.items", "auto_sort", true},
		{"d2rcore.stash", "shared_gold", true},
		{"d2rcore.save_format", "mode", std::string("expanded")},
		{"d2rcore.game_rules", "drop_rate", int64_t {2}},
		{"d2rcore.game_rules", "hardcore_safe", false},
	};

	std::string out;
	std::string error;
	CHECK(PatchTomlText(original, edits, out, error));

	const std::string expected =
		"[ d2rcore . items ] # items header\n"
		"stack_size = 100\n"
		"auto_sort = true\n"
		"\n"
		"[d2rcore.stash]\n"
		"pages = 3\n"
		"shared_gold = true\n"
		"\n"
		"[d2rcore.save_format]\n"
		"version = 99\n"
		"mode = \"expanded\"\n"
		"\n"
		"[d2rcore.game_rules]\n"
		"drop_rate = 2\n"
		"hardcore_safe = false\n";
	CHECK_EQ(out, expected);
}

void TestEmptyInputAndEscaping() {
	const std::string tricky = "line1\nline2\r\n\t\"quoted\"\\slash\x01";
	const std::vector<TomlPatchEntry> edits = {
		{"core", "path", tricky},
		{"core", "neg", int64_t {-1234567890123LL}},
		{"core", "flag", false},
	};

	std::string out;
	std::string error;
	CHECK(PatchTomlText("", edits, out, error));

	const std::string expected =
		"[core]\n"
		"path = \"line1\\nline2\\r\\n\\t\\\"quoted\\\"\\\\slash\\u0001\"\n"
		"neg = -1234567890123\n"
		"flag = false\n";
	CHECK_EQ(out, expected);
}

void TestCrlfAndBomPreservation() {
	const std::string original = "\xEF\xBB\xBF[core]\r\nvalue = 1 # comment\r\n";
	const std::vector<TomlPatchEntry> edits = {
		{"core", "value", int64_t {2}},
		{"core", "added", true},
	};

	std::string out;
	std::string error;
	CHECK(PatchTomlText(original, edits, out, error));
	CHECK_EQ(out, std::string("\xEF\xBB\xBF[core]\r\nvalue = 2 # comment\r\nadded = true\r\n"));
}

void TestDuplicateEditsLastWins() {
	const std::vector<TomlPatchEntry> edits = {
		{"core", "level", int64_t {1}},
		{"core", "level", int64_t {5}},
	};

	std::string out;
	std::string error;
	CHECK(PatchTomlText("[core]\nlevel = 0\n", edits, out, error));
	CHECK_EQ(out, std::string("[core]\nlevel = 5\n"));
}

void TestInvalidInputsRejected() {
	std::string out;
	std::string error;

	const std::vector<TomlPatchEntry> emptyKey = {{"core", "", true}};
	CHECK(!PatchTomlText("", emptyKey, out, error));
	CHECK(!error.empty());

	const std::vector<TomlPatchEntry> badSection = {{"d2rcore..items", "a", true}};
	CHECK(!PatchTomlText("", badSection, out, error));
	CHECK(!error.empty());

	const std::vector<TomlPatchEntry> validEdit = {{"core", "ok", true}};
	CHECK(!PatchTomlText("[core\nbroken = [1, 2\n", validEdit, out, error));
	CHECK(!error.empty());
}

void TestFloatValues() {
	const std::vector<TomlPatchEntry> edits = {
		{"core", "scale", 0.75},
		{"core", "whole", 1.0},
		{"core", "tenth", 0.3},
		{"core", "sum", 0.1 + 0.2},
		{"core", "negative_zero", -0.0},
		{"core", "round", 100000.0},
		{"core", "huge", 1e300},
		{"core", "tiny", 1e-7},
	};

	std::string out;
	std::string error;
	CHECK(PatchTomlText("", edits, out, error));
	CHECK(error.empty());
	CHECK_EQ(out, std::string("[core]\nscale = 0.75\nwhole = 1.0\ntenth = 0.3\nsum = 0.30000000000000004\n"
	                          "negative_zero = -0.0\nround = 100000.0\nhuge = 1e+300\ntiny = 1e-07\n"));

	const std::vector<TomlPatchEntry> update = {
		{"core", "scale", 2.0},
		{"core", "added", 1.5},
	};
	CHECK(PatchTomlText("[core]\nscale = 0.5 # keep\ncount = 3\n", update, out, error));
	CHECK_EQ(out, std::string("[core]\nscale = 2.0 # keep\ncount = 3\nadded = 1.5\n"));
}

void TestNonFiniteFloatsRejected() {
	ScopedTempDir temp;
	const auto    file = temp.path / "new" / "settings.toml";

	for (const double value : {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(),
	                           -std::numeric_limits<double>::infinity()}) {
		const std::vector<TomlPatchEntry> edits = {{"core", "scale", value}};
		std::string                       out   = "untouched";
		std::string                       error;
		CHECK(!PatchTomlText("", edits, out, error));
		CHECK(!error.empty());
		CHECK_EQ(out, std::string("untouched"));
		CHECK(!WritePatchedTomlAtomic(file, edits, error));
		CHECK(!error.empty());
		CHECK(!std::filesystem::exists(file.parent_path()));
	}
}

void TestWritePatchedTomlAtomic() {
	ScopedTempDir temp;
	const auto    nestedFile = temp.path / "a" / "b" / "settings.toml";
	const auto    tmpFile    = std::filesystem::path(nestedFile.string() + ".ol.tmp");

	const std::vector<TomlPatchEntry> initialEdits = {
		{"core", "enabled", true},
		{"d2rcore.items", "max_stack", int64_t {50}},
	};

	std::string error;
	CHECK(WritePatchedTomlAtomic(nestedFile, initialEdits, error));
	CHECK(error.empty());
	CHECK(std::filesystem::exists(nestedFile));
	CHECK(!std::filesystem::exists(tmpFile));
	CHECK_EQ(ReadAll(nestedFile), std::string("[core]\nenabled = true\n\n[d2rcore.items]\nmax_stack = 50\n"));

	WriteAll(nestedFile, "# user comment\n[core]\nenabled = true # keep\nunknown = \"abc\"\n");
	const std::vector<TomlPatchEntry> updateEdits = {
		{"core", "enabled", false},
		{"d2rcore.stash", "tabs", int64_t {6}},
	};
	CHECK(WritePatchedTomlAtomic(nestedFile, updateEdits, error));
	CHECK(!std::filesystem::exists(tmpFile));
	CHECK_EQ(
		ReadAll(nestedFile),
		std::string("# user comment\n[core]\nenabled = false # keep\nunknown = \"abc\"\n\n[d2rcore.stash]\ntabs = 6\n"));

	const std::string brokenToml = "[core]\nbroken = 01\n";
	WriteAll(nestedFile, brokenToml);
	CHECK(!WritePatchedTomlAtomic(nestedFile, updateEdits, error));
	CHECK(!error.empty());
	CHECK(!std::filesystem::exists(tmpFile));
	CHECK_EQ(ReadAll(nestedFile), brokenToml);
}

}

int main() {
	TestCommentPreservation();
	TestUnknownKeysAndSectionsPreserved();
	TestDottedSectionsAndInsertion();
	TestEmptyInputAndEscaping();
	TestCrlfAndBomPreservation();
	TestDuplicateEditsLastWins();
	TestInvalidInputsRejected();
	TestFloatValues();
	TestNonFiniteFloatsRejected();
	TestWritePatchedTomlAtomic();
	std::printf("toml_patch_tests: all tests passed\n");
	return 0;
}
