#pragma once

#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace openloader::api {

// Admits calls into (or registrations by) a plugin until it is closed, and waits out the admitted ones.
class PluginCallGate {
public:
	// One admitted call for as long as the object lives; false when the plugin is closed.
	class Call {
	public:
		Call(PluginCallGate& gate, uint64_t plugin) : gate_(gate), plugin_(plugin), admitted_(gate.Enter(plugin)) {}
		~Call() {
			if (admitted_) gate_.Leave(plugin_);
		}
		Call(const Call&) = delete;
		Call& operator=(const Call&) = delete;
		explicit operator bool() const noexcept { return admitted_; }

	private:
		PluginCallGate& gate_;
		uint64_t plugin_;
		bool admitted_;
	};

	// Runs on the leaving thread, outside the gate's lock, when the last call of a closed plugin returns. Set before
	// the first call.
	void OnClosedIdle(std::function<void()> hook) { closedIdle_ = std::move(hook); }

	void Close(uint64_t plugin) {
		std::lock_guard lock(mutex_);
		closed_.insert(plugin);
	}

	[[nodiscard]] bool Closed(uint64_t plugin) const {
		std::lock_guard lock(mutex_);
		return closed_.count(plugin) != 0;
	}

	// Whether the calling thread is inside a call of the plugin.
	[[nodiscard]] bool Inside(uint64_t plugin) const {
		std::lock_guard lock(mutex_);
		const auto it = inside_.find(plugin);
		return it != inside_.end()
		       && std::find(it->second.begin(), it->second.end(), std::this_thread::get_id()) != it->second.end();
	}

	// Whether no thread, the caller's included, is inside a call of the plugin.
	[[nodiscard]] bool Idle(uint64_t plugin) const {
		std::lock_guard lock(mutex_);
		return inside_.count(plugin) == 0;
	}

	// Returns once no other thread is inside a call of the plugin; the caller's own calls are not waited for.
	void Drain(uint64_t plugin) {
		const auto self = std::this_thread::get_id();
		std::unique_lock lock(mutex_);
		left_.wait(lock, [&] {
			const auto it = inside_.find(plugin);
			return it == inside_.end()
			       || std::all_of(it->second.begin(), it->second.end(), [&](std::thread::id id) { return id == self; });
		});
	}

private:
	bool Enter(uint64_t plugin) {
		std::lock_guard lock(mutex_);
		if (closed_.count(plugin) != 0) return false;
		inside_[plugin].push_back(std::this_thread::get_id());
		return true;
	}

	void Leave(uint64_t plugin) noexcept {
		bool drained = false;
		{
			std::lock_guard lock(mutex_);
			const auto it = inside_.find(plugin);
			it->second.erase(std::find(it->second.begin(), it->second.end(), std::this_thread::get_id()));
			if (it->second.empty()) {
				inside_.erase(it);
				drained = closed_.count(plugin) != 0;
			}
		}
		left_.notify_all();
		if (drained && closedIdle_) {
			try {
				closedIdle_();
			} catch (...) {}
		}
	}

	mutable std::mutex mutex_;
	std::condition_variable left_;
	std::function<void()> closedIdle_;
	std::unordered_set<uint64_t> closed_;
	// The threads inside each plugin, once per nested call.
	std::unordered_map<uint64_t, std::vector<std::thread::id>> inside_;
};

} // namespace openloader::api
