#include "frontend_test.h"

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstdio>
#include <exception>
#include <mutex>
#include <utility>

namespace openloader::frontend::test {

namespace {

std::vector<std::pair<std::string, TestFn>>& Tests() {
	static std::vector<std::pair<std::string, TestFn>> tests;
	return tests;
}

}

TestRegistrar::TestRegistrar(const char* name, TestFn fn) {
	Tests().emplace_back(name, fn);
}

void LogCapture::Write(core::LogLevel level, std::string_view message) noexcept {
	try {
		const char* prefix = level == core::LogLevel::Error ? "E " : level == core::LogLevel::Warn ? "W " : "I ";
		std::lock_guard lock(mutex_);
		lines_.emplace_back(std::string(prefix) + std::string(message));
		std::printf("  log: %s%.*s\n", prefix, static_cast<int>(message.size()), message.data());
	} catch (...) {
	}
}

std::vector<std::string> LogCapture::Lines() const {
	std::lock_guard lock(mutex_);
	return lines_;
}

bool LogCapture::Contains(std::string_view fragment) const {
	std::lock_guard lock(mutex_);
	for (const auto& line : lines_) {
		if (line.find(fragment) != std::string::npos) {
			return true;
		}
	}
	return false;
}

void LogCapture::Clear() {
	std::lock_guard lock(mutex_);
	lines_.clear();
}

Host::Host() {
	core::CoreOptions options;
	options.log     = &log;
	options.console = &console;
	core            = std::make_unique<core::Core>(options);
}

Host::~Host() {
	if (core) {
		core->UnloadLoadedPlugins();
	}
}

Game::Game(const std::wstring& workDirectory, const std::string& name) {
	root = std::filesystem::path(workDirectory) / name;
	std::error_code error;
	std::filesystem::remove_all(root, error);
	std::filesystem::create_directories(root);
	settings.gameDirectory = root;
	settings.activeMod     = "testmod";
	settings.exeBase       = 0x140000000;
	settings.buildVersion  = "3.3";
	settings.buildName     = "test";
}

std::filesystem::path Game::Put(const wchar_t* fixture, D2RL::LoadScope scope, const std::wstring& fileName) const {
	const auto directory = core::ResolveScope(settings, scope).pluginDirectory;
	std::filesystem::create_directories(directory);
	const auto target = directory / fileName;
	// Wine 9 lacks CopyFile2 (used by MSVC std::filesystem::copy_file); use CopyFileW directly.
	if (!CopyFileW(fixture, target.c_str(), FALSE)) {
		openloader::test::Fail(__FILE__, __LINE__, "CopyFileW failed: " + target.string());
	}
	return target;
}

FakeOwner::FakeOwner(core::Core& core, std::string pluginId, bool publish) : id(std::move(pluginId)) {
	context.contextSize = sizeof(D2RL::PluginContext);
	context.pluginId    = id.c_str();
	const auto owner    = core.Owners().Register(&context);
	CHECK(owner.has_value());
	key = *owner;
	if (publish) {
		CHECK(core.Owners().Publish(key));
	}
}

}

int main(int argc, char** argv) {
	using namespace openloader::frontend::test;
	openloader::test::DisableErrorDialogs();
	if (argc > 2) {
		std::fprintf(stderr, "usage: %s [test]\n", argv[0]);
		return 2;
	}
	size_t ran = 0;
	try {
		for (const auto& [name, fn] : Tests()) {
			if (argc == 2 && name != argv[1]) {
				continue;
			}
			std::printf("[ RUN ] %s\n", name.c_str());
			openloader::test::ClearRecords();
			fn();
			std::printf("[  OK ] %s\n", name.c_str());
			++ran;
		}
	} catch (const std::exception& error) {
		std::fprintf(stderr, "uncaught exception: %s\n", error.what());
		return 1;
	}
	if (ran == 0) {
		std::fprintf(stderr, "no test named '%s'\n", argc == 2 ? argv[1] : "");
		return 2;
	}
	std::printf("%zu test(s) passed\n", ran);
	return 0;
}
