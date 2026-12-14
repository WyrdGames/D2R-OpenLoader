#include <openloader/core/toml_patch.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#endif

#include <charconv>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <limits>
#include <sstream>
#include <utility>
#include <vector>

#include <toml++/toml.hpp>

namespace openloader::core {

namespace {

constexpr std::string_view Utf8Bom = "\xEF\xBB\xBF";

struct TextLine {
	std::string text;
	std::string eol;
};

struct MultilineState {
	char quote = '\0';
};

bool IsHorizSpace(char c) noexcept {
	return c == ' ' || c == '\t';
}

bool IsBareKeyChar(char c) noexcept {
	return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
}

bool IsBareKey(std::string_view text) noexcept {
	if (text.empty()) {
		return false;
	}
	for (const char c : text) {
		if (!IsBareKeyChar(c)) {
			return false;
		}
	}
	return true;
}

bool IsBlankLine(std::string_view line) noexcept {
	for (const char c : line) {
		if (!IsHorizSpace(c)) {
			return false;
		}
	}
	return true;
}

std::string FormatTomlString(std::string_view value) {
	std::string out;
	out.reserve(value.size() + 2);
	out.push_back('"');
	for (const unsigned char c : value) {
		switch (c) {
		case '\\':
			out += "\\\\";
			break;
		case '"':
			out += "\\\"";
			break;
		case '\b':
			out += "\\b";
			break;
		case '\t':
			out += "\\t";
			break;
		case '\n':
			out += "\\n";
			break;
		case '\f':
			out += "\\f";
			break;
		case '\r':
			out += "\\r";
			break;
		default:
			if (c < 0x20 || c == 0x7F) {
				char buf[8];
				std::snprintf(buf, sizeof(buf), "\\u%04X", static_cast<unsigned int>(c));
				out += buf;
			} else {
				out.push_back(static_cast<char>(c));
			}
			break;
		}
	}
	out.push_back('"');
	return out;
}

std::string FormatTomlKeySegment(std::string_view segment) {
	if (IsBareKey(segment)) {
		return std::string(segment);
	}
	return FormatTomlString(segment);
}

std::string FormatTomlFloat(double value) {
	// Fixed notation for everyday magnitudes, so 100000 is not written as 1e+05.
	const double magnitude = std::fabs(value);
	const bool   fixed     = magnitude == 0.0 || (magnitude >= 1e-5 && magnitude < 1e16);
	char         buf[64];
	const auto   result = std::to_chars(buf, buf + sizeof(buf), value, fixed ? std::chars_format::fixed : std::chars_format::scientific);
	std::string  out(buf, result.ptr);
	if (out.find_first_of(".e") == std::string::npos) {
		out += ".0";
	}
	return out;
}

std::string FormatTomlValue(const TomlPatchValue& value) {
	return std::visit(
		[](const auto& v) -> std::string {
			using T = std::decay_t<decltype(v)>;
			if constexpr (std::is_same_v<T, bool>) {
				return v ? "true" : "false";
			} else if constexpr (std::is_same_v<T, int64_t>) {
				return std::to_string(v);
			} else if constexpr (std::is_same_v<T, double>) {
				return FormatTomlFloat(v);
			} else {
				return FormatTomlString(v);
			}
		},
		value);
}

bool SplitSectionPath(std::string_view section, std::vector<std::string_view>& segments) {
	segments.clear();
	if (section.empty()) {
		return true;
	}
	size_t start = 0;
	while (start <= section.size()) {
		size_t end = section.find('.', start);
		if (end == std::string_view::npos) {
			end = section.size();
		}
		const std::string_view part = section.substr(start, end - start);
		if (part.empty()) {
			return false;
		}
		segments.push_back(part);
		if (end == section.size()) {
			break;
		}
		start = end + 1;
	}
	return true;
}

std::string FormatSectionHeader(std::string_view section) {
	std::vector<std::string_view> segments;
	SplitSectionPath(section, segments);
	std::string out = "[";
	for (size_t i = 0; i < segments.size(); ++i) {
		if (i > 0) {
			out.push_back('.');
		}
		out += FormatTomlKeySegment(segments[i]);
	}
	out.push_back(']');
	return out;
}

bool ParseKeySegment(std::string_view line, size_t& pos, std::string& segmentOut) {
	segmentOut.clear();
	if (pos >= line.size()) {
		return false;
	}
	if (line[pos] == '"') {
		++pos;
		while (pos < line.size()) {
			const char c = line[pos++];
			if (c == '\\') {
				if (pos >= line.size()) {
					return false;
				}
				const char esc = line[pos++];
				switch (esc) {
				case '\\':
					segmentOut.push_back('\\');
					break;
				case '"':
					segmentOut.push_back('"');
					break;
				case 'b':
					segmentOut.push_back('\b');
					break;
				case 't':
					segmentOut.push_back('\t');
					break;
				case 'n':
					segmentOut.push_back('\n');
					break;
				case 'f':
					segmentOut.push_back('\f');
					break;
				case 'r':
					segmentOut.push_back('\r');
					break;
				default:
					return false;
				}
			} else if (c == '"') {
				return true;
			} else {
				segmentOut.push_back(c);
			}
		}
		return false;
	}
	if (line[pos] == '\'') {
		++pos;
		const size_t start = pos;
		while (pos < line.size() && line[pos] != '\'') {
			++pos;
		}
		if (pos >= line.size()) {
			return false;
		}
		segmentOut.assign(line.substr(start, pos - start));
		++pos;
		return true;
	}
	const size_t start = pos;
	while (pos < line.size() && IsBareKeyChar(line[pos])) {
		++pos;
	}
	if (pos == start) {
		return false;
	}
	segmentOut.assign(line.substr(start, pos - start));
	return true;
}

bool ParseSectionHeader(std::string_view line, std::string& sectionOut, bool& isArrayTable) {
	sectionOut.clear();
	isArrayTable = false;
	size_t pos   = 0;
	while (pos < line.size() && IsHorizSpace(line[pos])) {
		++pos;
	}
	if (pos >= line.size() || line[pos] != '[') {
		return false;
	}
	if (pos + 1 < line.size() && line[pos + 1] == '[') {
		isArrayTable = true;
		return true;
	}
	++pos;
	std::string joined;
	bool        first = true;
	while (true) {
		while (pos < line.size() && IsHorizSpace(line[pos])) {
			++pos;
		}
		std::string segment;
		if (!ParseKeySegment(line, pos, segment)) {
			return false;
		}
		if (!first) {
			joined.push_back('.');
		}
		joined += segment;
		first = false;
		while (pos < line.size() && IsHorizSpace(line[pos])) {
			++pos;
		}
		if (pos >= line.size()) {
			return false;
		}
		if (line[pos] == '.') {
			++pos;
			continue;
		}
		if (line[pos] == ']') {
			++pos;
			break;
		}
		return false;
	}
	while (pos < line.size() && IsHorizSpace(line[pos])) {
		++pos;
	}
	if (pos < line.size() && line[pos] != '#') {
		return false;
	}
	sectionOut = std::move(joined);
	return true;
}

struct ParsedKeyValueLine {
	std::string key;
	size_t      valueStart = 0;
};

bool ParseSimpleKeyValueLine(std::string_view line, ParsedKeyValueLine& parsed) {
	size_t pos = 0;
	while (pos < line.size() && IsHorizSpace(line[pos])) {
		++pos;
	}
	if (pos >= line.size() || line[pos] == '#' || line[pos] == '[') {
		return false;
	}
	std::string key;
	if (!ParseKeySegment(line, pos, key)) {
		return false;
	}
	while (pos < line.size() && IsHorizSpace(line[pos])) {
		++pos;
	}
	if (pos >= line.size() || line[pos] != '=') {
		return false;
	}
	++pos;
	while (pos < line.size() && IsHorizSpace(line[pos])) {
		++pos;
	}
	parsed.key        = std::move(key);
	parsed.valueStart = pos;
	return true;
}

// Finds the trailing inline comment (including preceding spaces) while respecting TOML string quotes.
std::string_view ExtractInlineComment(std::string_view valuePart) noexcept {
	bool inDouble = false;
	bool inSingle = false;
	bool escaped  = false;
	for (size_t i = 0; i < valuePart.size(); ++i) {
		const char c = valuePart[i];
		if (inDouble) {
			if (escaped) {
				escaped = false;
			} else if (c == '\\') {
				escaped = true;
			} else if (c == '"') {
				inDouble = false;
			}
			continue;
		}
		if (inSingle) {
			if (c == '\'') {
				inSingle = false;
			}
			continue;
		}
		if (c == '"') {
			inDouble = true;
		} else if (c == '\'') {
			inSingle = true;
		} else if (c == '#') {
			size_t commentStart = i;
			while (commentStart > 0 && IsHorizSpace(valuePart[commentStart - 1])) {
				--commentStart;
			}
			return valuePart.substr(commentStart);
		}
	}
	return {};
}

// Tracks triple-quoted multiline strings so lines inside them are never mistaken for headers or keys.
void AdvanceMultilineState(std::string_view line, MultilineState& state) noexcept {
	size_t i = 0;
	while (i < line.size()) {
		if (state.quote != '\0') {
			if (state.quote == '"' && line[i] == '\\') {
				i += (i + 1 < line.size()) ? 2 : 1;
				continue;
			}
			if (i + 2 < line.size() && line[i] == state.quote && line[i + 1] == state.quote && line[i + 2] == state.quote) {
				state.quote = '\0';
				i += 3;
				continue;
			}
			++i;
			continue;
		}
		const char c = line[i];
		if (c == '#') {
			return;
		}
		if (c == '"' || c == '\'') {
			if (i + 2 < line.size() && line[i + 1] == c && line[i + 2] == c) {
				state.quote = c;
				i += 3;
				continue;
			}
			const char delim = c;
			++i;
			while (i < line.size()) {
				if (delim == '"' && line[i] == '\\') {
					i += (i + 1 < line.size()) ? 2 : 1;
					continue;
				}
				if (line[i] == delim) {
					++i;
					break;
				}
				++i;
			}
			continue;
		}
		++i;
	}
}

void SplitLines(std::string_view input, std::vector<TextLine>& lines, std::string& defaultEol) {
	lines.clear();
	defaultEol = "\n";
	bool sawCrlf = false;
	size_t pos   = 0;
	while (pos < input.size()) {
		size_t nl = input.find('\n', pos);
		if (nl == std::string_view::npos) {
			lines.push_back({std::string(input.substr(pos)), ""});
			break;
		}
		if (nl > pos && input[nl - 1] == '\r') {
			sawCrlf = true;
			lines.push_back({std::string(input.substr(pos, nl - pos - 1)), "\r\n"});
		} else {
			lines.push_back({std::string(input.substr(pos, nl - pos)), "\n"});
		}
		pos = nl + 1;
	}
	if (sawCrlf) {
		defaultEol = "\r\n";
	}
}

void ApplySingleEdit(std::vector<TextLine>& lines, const std::string& defaultEol, const TomlPatchEntry& edit) {
	const std::string formattedValue = FormatTomlValue(edit.value);
	const std::string formattedKey   = FormatTomlKeySegment(edit.key);

	std::string    currentSection;
	bool           inArrayTable       = false;
	bool           foundSection       = edit.section.empty();
	size_t         sectionBodyStart   = 0;
	size_t         sectionEnd         = lines.size();
	bool           sectionClosed      = false;
	MultilineState multiline;

	for (size_t i = 0; i < lines.size(); ++i) {
		const bool wasMultiline = multiline.quote != '\0';
		const std::string_view lineView = lines[i].text;
		if (!wasMultiline) {
			std::string headerSection;
			bool        headerIsArray = false;
			if (ParseSectionHeader(lineView, headerSection, headerIsArray)) {
				if (foundSection && !sectionClosed) {
					sectionEnd    = i;
					sectionClosed = true;
				}
				inArrayTable = headerIsArray;
				if (!headerIsArray) {
					currentSection = std::move(headerSection);
					if (!foundSection && currentSection == edit.section) {
						foundSection     = true;
						sectionBodyStart = i + 1;
					}
				} else {
					currentSection.clear();
				}
				AdvanceMultilineState(lineView, multiline);
				continue;
			}

			if (!inArrayTable && currentSection == edit.section) {
				ParsedKeyValueLine kv;
				if (ParseSimpleKeyValueLine(lineView, kv) && kv.key == edit.key) {
					const std::string_view prefix  = lineView.substr(0, kv.valueStart);
					const std::string_view comment = ExtractInlineComment(lineView.substr(kv.valueStart));
					std::string            updated;
					updated.reserve(prefix.size() + formattedValue.size() + comment.size());
					updated.append(prefix);
					updated.append(formattedValue);
					updated.append(comment);
					lines[i].text = std::move(updated);
					return;
				}
			}
		}
		AdvanceMultilineState(lineView, multiline);
	}

	const std::string newLineText = formattedKey + " = " + formattedValue;

	if (foundSection) {
		size_t insertPos = sectionEnd;
		while (insertPos > sectionBodyStart && IsBlankLine(lines[insertPos - 1].text)) {
			--insertPos;
		}
		if (insertPos > 0 && lines[insertPos - 1].eol.empty()) {
			lines[insertPos - 1].eol = defaultEol;
		}
		lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(insertPos), TextLine {newLineText, defaultEol});
		return;
	}

	if (!lines.empty()) {
		if (lines.back().eol.empty()) {
			lines.back().eol = defaultEol;
		}
		if (!IsBlankLine(lines.back().text)) {
			lines.push_back(TextLine {"", defaultEol});
		}
	}
	lines.push_back(TextLine {FormatSectionHeader(edit.section), defaultEol});
	lines.push_back(TextLine {newLineText, defaultEol});
}

bool VerifyRoundTrip(std::string_view text, std::span<const TomlPatchEntry> edits, std::string& error) {
	toml::table root;
	try {
		root = toml::parse(text, std::string_view {});
	} catch (const toml::parse_error& err) {
		std::ostringstream msg;
		msg << "TOML round-trip parse failed: " << err;
		error = msg.str();
		return false;
	} catch (const std::exception& err) {
		error = std::string("TOML round-trip parse failed: ") + err.what();
		return false;
	} catch (...) {
		error = "TOML round-trip parse failed with unknown exception";
		return false;
	}

	// Deduplicate by (section, key) with last-write-wins so repeated edits verify against the final value.
	std::vector<const TomlPatchEntry*> effective;
	effective.reserve(edits.size());
	for (const TomlPatchEntry& entry : edits) {
		bool replaced = false;
		for (const TomlPatchEntry*& existing : effective) {
			if (existing->section == entry.section && existing->key == entry.key) {
				existing = &entry;
				replaced = true;
				break;
			}
		}
		if (!replaced) {
			effective.push_back(&entry);
		}
	}

	std::vector<std::string_view> segments;
	for (const TomlPatchEntry* entry : effective) {
		const toml::table* table = &root;
		if (!entry->section.empty()) {
			if (!SplitSectionPath(entry->section, segments)) {
				error = "TOML round-trip verification failed: invalid section path '" + entry->section + "'";
				return false;
			}
			for (const std::string_view seg : segments) {
				const toml::node* child = table->get(seg);
				table                   = child != nullptr ? child->as_table() : nullptr;
				if (table == nullptr) {
					error = "TOML round-trip verification failed: missing table '" + entry->section + "'";
					return false;
				}
			}
		}

		const toml::node* node = table->get(entry->key);
		if (node == nullptr) {
			error = "TOML round-trip verification failed: missing key '" + entry->key + "' in section '" + entry->section + "'";
			return false;
		}

		const bool matched = std::visit(
			[node](const auto& expected) -> bool {
				using T = std::decay_t<decltype(expected)>;
				if constexpr (std::is_same_v<T, bool>) {
					const auto* actual = node->as_boolean();
					return actual != nullptr && actual->get() == expected;
				} else if constexpr (std::is_same_v<T, int64_t>) {
					const auto* actual = node->as_integer();
					return actual != nullptr && actual->get() == expected;
				} else if constexpr (std::is_same_v<T, double>) {
					const auto* actual = node->as_floating_point();
					return actual != nullptr && actual->get() == expected;
				} else {
					const auto* actual = node->as_string();
					return actual != nullptr && actual->get() == expected;
				}
			},
			entry->value);

		if (!matched) {
			error = "TOML round-trip verification failed: value mismatch for key '" + entry->key + "' in section '" + entry->section + "'";
			return false;
		}
	}

	return true;
}

}

bool PatchTomlText(std::string_view original, std::span<const TomlPatchEntry> edits, std::string& out, std::string& error) {
	error.clear();

	std::vector<std::string_view> segments;
	for (const TomlPatchEntry& edit : edits) {
		if (edit.key.empty()) {
			error = "TOML patch entry key must not be empty";
			return false;
		}
		if (!SplitSectionPath(edit.section, segments)) {
			error = "TOML patch entry has invalid section path '" + edit.section + "'";
			return false;
		}
		if (const double* number = std::get_if<double>(&edit.value); number != nullptr && !std::isfinite(*number)) {
			error = "TOML patch entry '" + edit.key + "' has a non-finite float value";
			return false;
		}
	}

	bool             hasBom = false;
	std::string_view body   = original;
	if (body.size() >= Utf8Bom.size() && body.substr(0, Utf8Bom.size()) == Utf8Bom) {
		hasBom = true;
		body.remove_prefix(Utf8Bom.size());
	}

	std::vector<TextLine> lines;
	std::string           defaultEol;
	SplitLines(body, lines, defaultEol);

	for (const TomlPatchEntry& edit : edits) {
		ApplySingleEdit(lines, defaultEol, edit);
	}

	std::string candidate;
	candidate.reserve(original.size() + edits.size() * 32);
	if (hasBom) {
		candidate.append(Utf8Bom);
	}
	for (const TextLine& line : lines) {
		candidate.append(line.text);
		candidate.append(line.eol);
	}

	if (!VerifyRoundTrip(candidate, edits, error)) {
		return false;
	}

	out = std::move(candidate);
	return true;
}

bool WritePatchedTomlAtomic(const std::filesystem::path& path, std::span<const TomlPatchEntry> edits, std::string& error) {
	error.clear();
	if (path.empty()) {
		error = "target TOML path must not be empty";
		return false;
	}

	std::string     original;
	std::error_code ec;
	const bool      exists = std::filesystem::exists(path, ec);
	if (ec) {
		error = "failed to inspect target TOML path: " + ec.message();
		return false;
	}
	if (exists) {
		if (std::filesystem::is_directory(path, ec)) {
			error = "target TOML path is a directory";
			return false;
		}
		std::ifstream in(path, std::ios::binary);
		if (!in) {
			error = "failed to open existing TOML file for reading";
			return false;
		}
		std::ostringstream buffer;
		buffer << in.rdbuf();
		if (in.bad()) {
			error = "failed to read existing TOML file";
			return false;
		}
		original = buffer.str();
	}

	std::string patched;
	if (!PatchTomlText(original, edits, patched, error)) {
		return false;
	}

	if (path.has_parent_path()) {
		std::filesystem::create_directories(path.parent_path(), ec);
		if (ec) {
			error = "failed to create parent directory: " + ec.message();
			return false;
		}
	}

	std::filesystem::path tmpPath = path;
	tmpPath += ".ol.tmp";

#ifdef _WIN32
	const HANDLE handle = CreateFileW(tmpPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (handle == INVALID_HANDLE_VALUE) {
		error = "CreateFileW failed with error " + std::to_string(GetLastError());
		return false;
	}

	bool   writeOk     = true;
	DWORD  writeErr    = 0;
	size_t totalOffset = 0;
	while (totalOffset < patched.size()) {
		const size_t remaining = patched.size() - totalOffset;
		const DWORD  chunk     = remaining > static_cast<size_t>((std::numeric_limits<DWORD>::max)())
		                             ? (std::numeric_limits<DWORD>::max)()
		                             : static_cast<DWORD>(remaining);
		DWORD        written   = 0;
		if (!WriteFile(handle, patched.data() + totalOffset, chunk, &written, nullptr) || written == 0) {
			writeOk  = false;
			writeErr = GetLastError();
			break;
		}
		totalOffset += written;
	}

	if (writeOk && !FlushFileBuffers(handle)) {
		writeOk  = false;
		writeErr = GetLastError();
	}
	CloseHandle(handle);

	if (!writeOk) {
		std::filesystem::remove(tmpPath, ec);
		error = "failed to write temporary TOML file (Win32 error " + std::to_string(writeErr) + ")";
		return false;
	}

	if (!MoveFileExW(tmpPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
		const DWORD moveErr = GetLastError();
		std::filesystem::remove(tmpPath, ec);
		error = "MoveFileExW failed with error " + std::to_string(moveErr);
		return false;
	}
#else
	const int fd = ::open(tmpPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0) {
		error = std::string("open failed for temporary TOML file: ") + std::strerror(errno);
		return false;
	}

	bool   writeOk     = true;
	int    writeErr    = 0;
	size_t totalOffset = 0;
	while (totalOffset < patched.size()) {
		const ssize_t written = ::write(fd, patched.data() + totalOffset, patched.size() - totalOffset);
		if (written < 0) {
			if (errno == EINTR) {
				continue;
			}
			writeOk  = false;
			writeErr = errno;
			break;
		}
		totalOffset += static_cast<size_t>(written);
	}

	if (writeOk && ::fsync(fd) != 0) {
		writeOk  = false;
		writeErr = errno;
	}
	if (::close(fd) != 0 && writeOk) {
		writeOk  = false;
		writeErr = errno;
	}

	if (!writeOk) {
		std::filesystem::remove(tmpPath, ec);
		error = std::string("failed to write temporary TOML file: ") + std::strerror(writeErr);
		return false;
	}

	std::filesystem::rename(tmpPath, path, ec);
	if (ec) {
		std::error_code removeEc;
		std::filesystem::remove(tmpPath, removeEc);
		error = "failed to atomically rename temporary TOML file: " + ec.message();
		return false;
	}
#endif

	return true;
}

}
