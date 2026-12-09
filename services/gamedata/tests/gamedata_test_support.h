#pragma once

// Shared harness for the game-data service tests: a core with the services
// registered, a fake runtime, owners without DLLs and a tiny test registry.

#include <openloader/core/core.h>
#include <openloader/gamedata/gamedata.h>

#include <D2RLPlugin/context.h>
#include <D2RLPlugin/services.h>

#include <functional>
#include <memory>
#include <string>

#include "test_support.h" // core/tests: CHECK, CHECK_EQ

namespace openloader::gamedata::test {

// Records every log line written through the core.
class RecordingLog final : public core::LogSink {
public:
	void Write(core::LogLevel level, std::string_view message) noexcept override;
	[[nodiscard]] bool Contains(std::string_view text) const;
	void Clear();
	[[nodiscard]] std::vector<std::string> Lines() const;

private:
	mutable std::mutex       mutex_;
	std::vector<std::string> lines_;
};

class FakeRuntime final : public GameRuntime {
public:
	bool     uiThread      = true;
	bool     gameThread    = true;
	void*    scheduledGame = this; // any non-null pointer stands for the server game
	uint64_t sessionToken  = 1;

	[[nodiscard]] bool     OnUiThread() const noexcept override { return uiThread; }
	[[nodiscard]] bool     OnGameThread() const noexcept override { return gameThread; }
	[[nodiscard]] void*    ScheduledGame() const noexcept override { return gameThread ? scheduledGame : nullptr; }
	[[nodiscard]] uint64_t SessionToken() const noexcept override { return sessionToken; }
};

// A plugin context registered as an owner without a DLL.
struct TestOwner {
	D2RL::PluginContext context {};
	core::OwnerKey      key;
	std::string         id;
};

class TestHost {
public:
	TestHost();
	~TestHost();

	core::Core&       Core() { return *core_; }
	GameDataServices& Services() { return *services_; }
	FakeRuntime       runtime;
	RecordingLog      log;

	// Binds game with runtime filled in when it is null.
	void Bind(GameData game);

	// Registers and (optionally) publishes an owner. The pointer stays valid
	// for the host's lifetime.
	TestOwner& AddOwner(const std::string& id, bool publish = true);
	bool       Publish(TestOwner& owner);
	// Drain then finalize, as the unload path does.
	void Unload(TestOwner& owner);
	// Runtime-fault quiesce of a published owner.
	void Quiesce(TestOwner& owner);

	// QueryService through the API table.
	D2RL::ServiceQueryResult Query(const TestOwner& owner, D2RL::ServiceId id, uint32_t version, const void** table);
	template <typename Service>
	const Service* Get(const TestOwner& owner) {
		const void* table = nullptr;
		if (Query(owner, Service::Id, Service::AbiVersion, &table) != D2RL::ServiceQueryResult::Success) {
			return nullptr;
		}
		return static_cast<const Service*>(table);
	}

private:
	std::unique_ptr<core::Core>             core_;
	GameDataServices*                       services_ = nullptr;
	std::vector<std::unique_ptr<TestOwner>> owners_;
};

// Test registry. TEST(name) { ... } defines and registers a test.
void AddTest(const char* name, std::function<void()> body);
// Runs every test, or only the one named by argv[1]. Returns 0 on success.
int RunAll(int argc, char** argv);

struct TestRegistrar {
	TestRegistrar(const char* name, void (*body)()) { AddTest(name, body); }
};

}

#define GAMEDATA_TEST(name)                                                       \
	static void name();                                                           \
	static ::openloader::gamedata::test::TestRegistrar name##_registrar(#name, &name); \
	static void name()
