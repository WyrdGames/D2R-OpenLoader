#include <openloader/core/workers.h>

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <vector>

namespace openloader::core {

StopToken::StopToken() : event_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}

StopToken::~StopToken() {
	if (event_ != nullptr) {
		CloseHandle(event_);
	}
}

bool StopToken::WaitFor(std::chrono::milliseconds timeout) const {
	if (stop_.load(std::memory_order_acquire)) {
		return true;
	}
	if (event_ == nullptr) {
		std::this_thread::sleep_for(timeout);
		return stop_.load(std::memory_order_acquire);
	}
	WaitForSingleObject(event_, static_cast<DWORD>(timeout.count()));
	return stop_.load(std::memory_order_acquire);
}

void StopToken::Request() noexcept {
	stop_.store(true, std::memory_order_release);
	if (event_ != nullptr) {
		SetEvent(event_);
	}
}

WorkerRegistry::~WorkerRegistry() {
	StopAll();
}

bool WorkerRegistry::Start(uint64_t owner, std::string name, Body body) {
	if (!body) {
		return false;
	}
	std::lock_guard lock(mutex_);
	if (closed_.load()) {
		return false;
	}
	auto worker   = std::make_shared<Worker>();
	worker->owner = owner;
	worker->name  = std::move(name);
	try {
		worker->thread = std::thread([worker, body = std::move(body)] {
			try {
				body(worker->token);
			} catch (...) {
			}
		});
	} catch (...) {
		return false;
	}
	workers_.push_back(std::move(worker));
	return true;
}

size_t WorkerRegistry::StopMatching(const std::function<bool(const Worker&)>& match, std::chrono::milliseconds timeout) {
	std::vector<std::shared_ptr<Worker>> selected;
	{
		std::lock_guard lock(mutex_);
		for (auto it = workers_.rbegin(); it != workers_.rend(); ++it) {
			if (match(**it)) {
				selected.push_back(*it);
			}
		}
		workers_.remove_if([&](const std::shared_ptr<Worker>& w) { return match(*w); });
	}
	size_t stuck = 0;
	for (const auto& worker : selected) {
		worker->token.Request();
	}
	for (const auto& worker : selected) {
		const HANDLE handle = static_cast<HANDLE>(worker->thread.native_handle());
		if (WaitForSingleObject(handle, static_cast<DWORD>(timeout.count())) == WAIT_OBJECT_0) {
			worker->thread.join();
		} else {
			++stuck;
			if (onStuck) {
				onStuck(worker->name);
			}
			worker->thread.detach();
		}
	}
	return stuck;
}

size_t WorkerRegistry::StopOwner(uint64_t owner, std::chrono::milliseconds timeout) {
	return StopMatching([owner](const Worker& w) { return w.owner == owner; }, timeout);
}

size_t WorkerRegistry::StopAll(std::chrono::milliseconds timeout) {
	closed_.store(true);
	return StopMatching([](const Worker&) { return true; }, timeout);
}

size_t WorkerRegistry::Count() const {
	std::lock_guard lock(mutex_);
	return workers_.size();
}

}
