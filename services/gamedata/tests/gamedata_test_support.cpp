#include "gamedata_test_support.h"

#include <cstdio>
#include <cstring>
#include <vector>

namespace openloader::gamedata::test {

void RecordingLog::Write(core::LogLevel, std::string_view message) noexcept {
	std::lock_guard lock(mutex_);
	lines_.emplace_back(message);
}

bool RecordingLog::Contains(std::string_view text) const {
	std::lock_guard lock(mutex_);
	for (const auto& line : lines_) {
		if (line.find(text) != std::string::npos) {
			return true;
		}
	}
	return false;
}

void RecordingLog::Clear() {
	std::lock_guard lock(mutex_);
	lines_.clear();
}

std::vector<std::string> RecordingLog::Lines() const {
	std::lock_guard lock(mutex_);
	return lines_;
}

TestHost::TestHost() {
	core::CoreOptions options;
	options.log = &log;
	core_       = std::make_unique<core::Core>(options);
	services_   = GameDataServices::For(*core_);
	CHECK(services_ != nullptr);
}

TestHost::~TestHost() {
	for (auto& owner : owners_) {
		if (core_->Owners().Find(&owner->context)) {
			core_->Owners().Drain(owner->key);
			core_->Owners().Finalize(owner->key);
		}
	}
	services_->Unbind();
}

void TestHost::Bind(GameData game) {
	if (game.runtime == nullptr) {
		game.runtime = &runtime;
	}
	services_->Bind(game);
}

TestOwner& TestHost::AddOwner(const std::string& id, bool publish) {
	auto owner                 = std::make_unique<TestOwner>();
	owner->id                  = id;
	owner->context.contextSize = sizeof(D2RL::PluginContext);
	owner->context.abiVersion  = 4;
	owner->context.api         = &core::Core::Api();
	owner->context.pluginId    = owner->id.c_str();
	const auto key             = core_->Owners().Register(&owner->context);
	CHECK(key.has_value());
	owner->key = *key;
	if (publish) {
		CHECK(core_->Owners().Publish(owner->key));
	}
	owners_.push_back(std::move(owner));
	return *owners_.back();
}

bool TestHost::Publish(TestOwner& owner) {
	return core_->Owners().Publish(owner.key);
}

void TestHost::Unload(TestOwner& owner) {
	CHECK(core_->Owners().Drain(owner.key));
	CHECK(core_->Owners().Finalize(owner.key));
}

void TestHost::Quiesce(TestOwner& owner) {
	CHECK(core_->Owners().QuiescePublished(owner.key));
}

D2RL::ServiceQueryResult TestHost::Query(const TestOwner& owner, D2RL::ServiceId id, uint32_t version,
                                         const void** table) {
	return core::Core::Api().queryService(&owner.context, id, version, table);
}

namespace {
std::vector<std::pair<const char*, std::function<void()>>>& Tests() {
	static std::vector<std::pair<const char*, std::function<void()>>> tests;
	return tests;
}
}

void AddTest(const char* name, std::function<void()> body) {
	Tests().emplace_back(name, std::move(body));
}

int RunAll(int argc, char** argv) {
	openloader::test::DisableErrorDialogs();
	int ran = 0;
	for (auto& [name, body] : Tests()) {
		if (argc > 1 && std::strcmp(argv[1], name) != 0) {
			continue;
		}
		std::printf("[ RUN ] %s\n", name);
		std::fflush(stdout);
		body();
		std::printf("[  OK ] %s\n", name);
		++ran;
	}
	if (ran == 0) {
		std::printf("no test matched\n");
		return 1;
	}
	std::printf("%d test(s) passed\n", ran);
	return 0;
}

}
