#pragma once

#include <openloader/runtime/lifecycle_service.h>
#include <openloader/runtime/thread_service.h>

#include <openloader_internal/plugin_host.h>

namespace openloader::runtime {

// Lifecycle (1): the host's game callbacks become Gameplay events; shutdown ends dispatch.
class LifecycleServiceSink final : public internal::LifecycleSink {
public:
	explicit LifecycleServiceSink(LifecycleServiceProvider& provider) noexcept : provider_(provider) {}
	void onGameCreate(uint32_t sessionId) noexcept override { provider_.OnGameCreate(sessionId); }
	void onGameDestroy(uint32_t sessionId) noexcept override { provider_.OnGameDestroy(sessionId); }
	void onShutdown() noexcept override { provider_.Shutdown(); }

private:
	LifecycleServiceProvider& provider_;
};

// Thread (13): game sessions scope queued game work; shutdown stops posting.
class ThreadServiceSink final : public internal::LifecycleSink {
public:
	explicit ThreadServiceSink(ThreadServiceProvider& provider) noexcept : provider_(provider) {}
	void onGameCreate(uint32_t sessionId) noexcept override { provider_.BeginSession(sessionId); }
	void onGameDestroy(uint32_t sessionId) noexcept override { provider_.EndSession(sessionId); }
	void onShutdown() noexcept override { provider_.Shutdown(); }

private:
	ThreadServiceProvider& provider_;
};

}
