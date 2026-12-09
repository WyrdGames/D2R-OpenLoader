#pragma once

#include <openloader/patching/patching.h>

#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace test {

extern int g_failures;

#define CHECK(condition)                                                                         \
	do {                                                                                         \
		if (!(condition)) {                                                                      \
			std::fprintf(stderr, "%s(%d): check failed: %s\n", __FILE__, __LINE__, #condition); \
			++::test::g_failures;                                                                \
		}                                                                                        \
	} while (0)

#define CHECK_EQ(left, right)                                                                                         \
	do {                                                                                                              \
		const auto checkLeft_  = (left);                                                                              \
		const auto checkRight_ = (right);                                                                             \
		if (!(checkLeft_ == checkRight_)) {                                                                           \
			std::fprintf(stderr, "%s(%d): check failed: %s == %s (%lld vs %lld)\n", __FILE__, __LINE__, #left, #right, \
			             static_cast<long long>(checkLeft_), static_cast<long long>(checkRight_));                      \
			++::test::g_failures;                                                                                     \
		}                                                                                                             \
	} while (0)

using Bytes = std::vector<uint8_t>;

// A synthetic PE image in this process: headers at 0, executable code pages
// from CodeStart to DataStart, a writable data page at DataStart.
class FakeImage {
public:
	static constexpr uint32_t Size      = 0x10000;
	static constexpr uint32_t CodeStart = 0x1000;
	static constexpr uint32_t DataStart = 0xF000;

	FakeImage();
	~FakeImage();
	FakeImage(const FakeImage&)            = delete;
	FakeImage& operator=(const FakeImage&) = delete;

	uint8_t*  Base() const { return base_; }
	uint8_t*  At(uint64_t rva) const { return base_ + rva; }
	Bytes     Read(uint64_t rva, size_t size) const;
	// Writes code bytes while the code pages are temporarily writable.
	void      Poke(uint64_t rva, const Bytes& bytes);
	template <typename Fn>
	Fn Function(uint64_t rva) const {
		return reinterpret_cast<Fn>(At(rva));
	}

private:
	uint8_t* base_ = nullptr;
};

struct FakeOwner {
	openloader::patching::OwnerId id = 0;
	std::string             pluginId;
	bool                    nativeHooks = true;
	bool                    active      = true;
	bool                    known       = true;  // FindOwner succeeds
};

class FakeHost final : public openloader::patching::HostBridge {
public:
	explicit FakeHost(const FakeImage& image) : image_(image) {}

	// Returns a context bound to a new owner.
	const D2RL::PluginContext* AddOwner(openloader::patching::OwnerId id, const std::string& pluginId, bool nativeHooks = true);
	FakeOwner&                 Owner(const D2RL::PluginContext* context);

	bool      FindOwner(const D2RL::PluginContext* context, openloader::patching::OwnerInfo& owner) noexcept override;
	bool      AcquireOwnerUse(const D2RL::PluginContext* context, openloader::patching::OwnerInfo& owner, uintptr_t& use) noexcept override;
	void      ReleaseOwnerUse(uintptr_t use) noexcept override;
	void      Log(const D2RL::PluginContext* context, openloader::patching::LogLevel level, const char* message) noexcept override;
	uintptr_t GameImageBase() noexcept override { return reinterpret_cast<uintptr_t>(image_.Base()); }

	bool                     LoggedContaining(const std::string& text) const;
	std::vector<std::string> logs;
	int                      outstandingUses = 0;

private:
	struct Entry {
		std::unique_ptr<D2RL::PluginContext> context;
		std::unique_ptr<std::string>         pluginId;
		FakeOwner                            owner;
	};
	const FakeImage&                     image_;
	std::vector<std::unique_ptr<Entry>>  entries_;
	Entry*                               Find(const D2RL::PluginContext* context);
};

// Installs the bridge for one test and tears the engine down afterwards.
class EngineScope {
public:
	explicit EngineScope(FakeHost& host, const openloader::patching::EngineOptions& options = {});
	~EngineScope();
	const D2RL::PluginApi& Api() const { return api_; }

private:
	D2RL::PluginApi api_{};
};

}
