#pragma once

// Test registry and plugin-host helpers shared by the frontend service tests.
// Each service builds one executable from its own test sources plus this
// support code. Without arguments the executable runs every test in
// registration order; with one argument it runs that test only.

#include <openloader/core/core.h>

#include "test_support.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::frontend::test {

using TestFn = void (*)();

struct TestRegistrar {
	TestRegistrar(const char* name, TestFn fn);
};

#define FRONTEND_TEST(name)                                                         \
	static void name();                                                             \
	static const ::openloader::frontend::test::TestRegistrar name##_registrar(#name, name); \
	static void name()

// Collects loader log lines.
struct LogCapture final : core::LogSink {
	void Write(core::LogLevel level, std::string_view message) noexcept override;
	[[nodiscard]] std::vector<std::string> Lines() const;
	[[nodiscard]] bool Contains(std::string_view fragment) const;
	void Clear();

private:
	mutable std::mutex       mutex_;
	std::vector<std::string> lines_;
};

// A core with a captured log and an in-memory console. Providers are attached
// by the test. Unloads every plugin on destruction.
struct Host {
	LogCapture                       log;
	core::InMemoryConsoleBackend     console;
	std::unique_ptr<core::Core>      core;

	Host();
	~Host();
	Host(const Host&)            = delete;
	Host& operator=(const Host&) = delete;
};

// A fresh game directory under the fixture work directory.
struct Game {
	std::filesystem::path root;
	core::LoaderSettings  settings;

	Game(const std::wstring& workDirectory, const std::string& name);
	std::filesystem::path Put(const wchar_t* fixture, D2RL::LoadScope scope, const std::wstring& fileName) const;
};

using ::openloader::test::FindLoaded;

// A registered owner for unit tests that do not load DLLs. The context has a
// plugin id, and the owner is published unless told otherwise.
struct FakeOwner {
	D2RL::PluginContext context {};
	std::string         id;
	core::OwnerKey      key;

	FakeOwner(core::Core& core, std::string pluginId, bool publish = true);
};

}
