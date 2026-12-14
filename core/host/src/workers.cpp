#include <openloader/core/fault.h>
#include <openloader/core/workers.h>

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <excpt.h>

#include <vector>

namespace openloader::core {

namespace {

constexpr uint8_t kFaultIdle      = 0;
constexpr uint8_t kFaultReporting = 1;
constexpr uint8_t kFaultAbandoned = 2;

void RunBody(const WorkerRegistry::Body& body, const StopToken& token) {
	try {
		body(token);
	} catch (...) {
	}
}

// C++ exceptions end inside RunBody, so only structured exceptions reach this filter.
bool GuardedBody(const WorkerRegistry::Body& body, const StopToken& token, api::FaultCapture* fault) noexcept {
	__try {
		RunBody(body, token);
		return true;
	} __except (CaptureFault(GetExceptionInformation(), fault)) {
		return false;
	}
}

}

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
	// Defensive: if destroyed on a retiring worker's own thread, detach to avoid std::terminate.
	std::lock_guard lock(mutex_);
	for (const auto& worker : retiring_) {
		if (worker->thread.joinable()) {
			worker->thread.detach();
		}
	}
	retiring_.clear();
}

void WorkerRegistry::ReapFinishedRetiring() {
	const auto                           selfId = std::this_thread::get_id();
	std::vector<std::shared_ptr<Worker>> finished;
	{
		std::lock_guard lock(mutex_);
		for (auto it = retiring_.begin(); it != retiring_.end();) {
			if ((*it)->thread.get_id() != selfId && (*it)->thread.joinable()) {
				const HANDLE handle = static_cast<HANDLE>((*it)->thread.native_handle());
				if (WaitForSingleObject(handle, 0) == WAIT_OBJECT_0) {
					finished.push_back(std::move(*it));
					it = retiring_.erase(it);
					continue;
				}
			}
			++it;
		}
	}
	for (const auto& worker : finished) {
		worker->thread.join();
	}
}

bool WorkerRegistry::Start(uint64_t owner, std::string name, Body body) {
	if (!body) {
		return false;
	}
	ReapFinishedRetiring();
	std::lock_guard lock(mutex_);
	if (closed_.load()) {
		return false;
	}
	auto worker   = std::make_shared<Worker>();
	worker->owner = owner;
	worker->name  = std::move(name);
	try {
		worker->thread = std::thread([worker, body = std::move(body), report = onFault] {
			api::FaultCapture fault;
			if (!GuardedBody(body, worker->token, &fault) && report) {
				uint8_t expected = kFaultIdle;
				if (worker->faultState.compare_exchange_strong(expected, kFaultReporting, std::memory_order_acq_rel)) {
					report(worker->owner, worker->name, fault);
				}
			}
		});
	} catch (...) {
		return false;
	}
	workers_.push_back(std::move(worker));
	return true;
}

size_t WorkerRegistry::StopMatching(const std::function<bool(const Worker&)>& match, std::chrono::milliseconds timeout) {
	ReapFinishedRetiring();
	const auto                           selfId = std::this_thread::get_id();
	std::vector<std::shared_ptr<Worker>> selected;
	{
		std::lock_guard lock(mutex_);
		for (auto it = workers_.rbegin(); it != workers_.rend(); ++it) {
			if (match(**it)) {
				if ((*it)->thread.get_id() == selfId) {
					// A fault report can stop the faulting worker's own owner; keep it tracked in
					// retiring_ so StopAll still joins it before the session tears down.
					(*it)->token.Request();
					retiring_.push_back(*it);
				} else {
					selected.push_back(*it);
				}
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
			uint8_t expected = kFaultIdle;
			if (worker->faultState.compare_exchange_strong(expected, kFaultAbandoned, std::memory_order_acq_rel)) {
				++stuck;
				if (onStuck) {
					onStuck(worker->name);
				}
				worker->thread.detach();
			} else {
				// The worker already unwound out of plugin code into host fault reporting;
				// keep StopOwner bounded by timeout while StopAll still joins it before teardown.
				std::lock_guard lock(mutex_);
				retiring_.push_back(worker);
			}
		}
	}
	return stuck;
}

size_t WorkerRegistry::StopOwner(uint64_t owner, std::chrono::milliseconds timeout) {
	return StopMatching([owner](const Worker& w) { return w.owner == owner; }, timeout);
}

size_t WorkerRegistry::StopAll(std::chrono::milliseconds timeout) {
	closed_.store(true);
	const size_t                         stuck  = StopMatching([](const Worker&) { return true; }, timeout);
	const auto                           selfId = std::this_thread::get_id();
	std::vector<std::shared_ptr<Worker>> retiring;
	{
		std::lock_guard lock(mutex_);
		for (auto it = retiring_.begin(); it != retiring_.end();) {
			if ((*it)->thread.get_id() != selfId) {
				retiring.push_back(std::move(*it));
				it = retiring_.erase(it);
			} else {
				++it;
			}
		}
	}
	for (const auto& worker : retiring) {
		if (worker->thread.joinable()) {
			worker->thread.join();
		}
	}
	return stuck;
}

size_t WorkerRegistry::Count() const {
	std::lock_guard lock(mutex_);
	return workers_.size();
}

}
