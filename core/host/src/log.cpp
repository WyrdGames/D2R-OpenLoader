#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <openloader/core/log.h>

#include <cstdio>
#include <mutex>

namespace openloader::core {

namespace {

class DebugLogSink final : public LogSink {
public:
	void Write(LogLevel level, std::string_view message) noexcept override {
		const char* prefix = level == LogLevel::Error ? "[error] " : level == LogLevel::Warn ? "[warn] " : "[info] ";
		try {
			std::string line = std::string(prefix) + std::string(message) + "\n";
			std::lock_guard lock(mutex_);
			OutputDebugStringA(line.c_str());
			std::fputs(line.c_str(), stderr);
		} catch (...) {
		}
	}

private:
	std::mutex mutex_;
};

bool EndsWithFileName(std::wstring_view path, std::wstring_view fileName) noexcept {
	if (path.size() < fileName.size()) {
		return false;
	}
	const auto tail = path.substr(path.size() - fileName.size());
	if (CompareStringOrdinal(tail.data(), static_cast<int>(tail.size()), fileName.data(), static_cast<int>(fileName.size()), TRUE)
	    != CSTR_EQUAL) {
		return false;
	}
	if (path.size() == fileName.size()) {
		return true;
	}
	const wchar_t separator = path[path.size() - fileName.size() - 1];
	return separator == L'\\' || separator == L'/';
}

}

LogSink& DefaultLogSink() noexcept {
	static DebugLogSink sink;
	return sink;
}

size_t LoadReport::Count(LoadEventKind kind) const noexcept {
	size_t count = 0;
	for (const auto& event : events) {
		count += event.kind == kind ? 1 : 0;
	}
	return count;
}

const LoadEvent* LoadReport::FindByFile(LoadEventKind kind, std::wstring_view fileName) const noexcept {
	for (const auto& event : events) {
		if (event.kind == kind && EndsWithFileName(event.path, fileName)) {
			return &event;
		}
	}
	return nullptr;
}

const LoadEvent* LoadReport::FindById(LoadEventKind kind, std::string_view id) const noexcept {
	for (const auto& event : events) {
		if (event.kind == kind && event.id == id) {
			return &event;
		}
	}
	return nullptr;
}

std::string Narrow(std::wstring_view text) {
	if (text.empty()) {
		return {};
	}
	const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
	std::string result(static_cast<size_t>(size > 0 ? size : 0), '\0');
	if (size > 0) {
		WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), size, nullptr, nullptr);
	}
	return result;
}

std::wstring Widen(std::string_view text) {
	if (text.empty()) {
		return {};
	}
	const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
	std::wstring result(static_cast<size_t>(size > 0 ? size : 0), L'\0');
	if (size > 0) {
		MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), size);
	}
	return result;
}

}
