#pragma once

#include <openloader/api/fault_capture.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace openloader::core {

// [LH-14] Worker threads the host runs for its services. A worker polls its
// StopToken between units of work (or waits on it); StopAll and StopOwner raise
// the token and join the thread, so no worker outlives its owner or the session.
class StopToken {
public:
	StopToken();
	~StopToken();
	StopToken(const StopToken&)            = delete;
	StopToken& operator=(const StopToken&) = delete;

	[[nodiscard]] bool StopRequested() const noexcept { return stop_.load(std::memory_order_acquire); }
	// Sleeps up to `timeout`; true when stop was requested before or during the wait.
	bool WaitFor(std::chrono::milliseconds timeout) const;

private:
	friend class WorkerRegistry;
	void Request() noexcept;

	std::atomic<bool> stop_ {false};
	void*             event_ = nullptr; // manual-reset Win32 event, set by Request
};

class WorkerRegistry {
public:
	using Body = std::function<void(const StopToken&)>;

	WorkerRegistry() = default;
	~WorkerRegistry();
	WorkerRegistry(const WorkerRegistry&)            = delete;
	WorkerRegistry& operator=(const WorkerRegistry&) = delete;

	// Starts `body` on a new thread. False after StopAll (no new work during or
	// after shutdown). `owner` is an owner generation; 0 is the core itself.
	bool Start(uint64_t owner, std::string name, Body body);
	// Requests stop for the owner's workers and joins them.
	// Returns the number of workers that did not stop within `timeout`.
	size_t StopOwner(uint64_t owner, std::chrono::milliseconds timeout = std::chrono::milliseconds(5000));
	// Closes the registry, stops every worker (latest first) and joins them.
	size_t StopAll(std::chrono::milliseconds timeout = std::chrono::milliseconds(5000));

	[[nodiscard]] size_t Count() const;
	[[nodiscard]] bool   Closed() const noexcept { return closed_.load(); }

	// Called with the worker's name when one is abandoned after the timeout.
	std::function<void(const std::string&)> onStuck;
	// Called on the faulting worker's thread after its body raised a structured exception; set before Start.
	std::function<void(uint64_t owner, const std::string& name, const api::FaultCapture& fault)> onFault;

private:
	struct Worker {
		uint64_t             owner = 0;
		std::string          name;
		StopToken            token;
		std::thread          thread;
		std::atomic<uint8_t> faultState {0}; // 0 = idle, 1 = reporting, 2 = abandoned
	};

	size_t StopMatching(const std::function<bool(const Worker&)>& match, std::chrono::milliseconds timeout);
	void   ReapFinishedRetiring();

	mutable std::mutex                 mutex_;
	std::list<std::shared_ptr<Worker>> workers_;
	std::list<std::shared_ptr<Worker>> retiring_;
	std::atomic<bool>                  closed_ {false};
};

}
