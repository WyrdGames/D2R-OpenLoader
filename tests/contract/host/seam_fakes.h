#pragma once

// Test doubles for the other lanes' seam interfaces (registry.h, plugin_host.h,
// thread_queue.h, hook_service.h, compat_adapter.h).
#include <openloader_internal/compat_adapter.h>
#include <openloader_internal/hook_service.h>
#include <openloader_internal/plugin_host.h>
#include <openloader_internal/registry.h>
#include <openloader_internal/thread_queue.h>

#include <algorithm>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace openloader::fake {

using namespace openloader::internal;

class Registry final : public internal::Registry {
public:
	bool publish(ComponentId id, uint32_t version, void* iface) noexcept override {
		if (iface == nullptr || entries_.contains(id)) return false;
		entries_[id] = {version, iface};
		return true;
	}
	void* find(ComponentId id, uint32_t minVersion) const noexcept override {
		const auto it = entries_.find(id);
		return it != entries_.end() && it->second.first >= minVersion ? it->second.second : nullptr;
	}
	void withdraw(ComponentId id) noexcept override { entries_.erase(id); }
	void setCapability(Capability, Availability, const char*) noexcept override {}
	Availability capability(Capability) const noexcept override { return Availability::Available; }
	const char* capabilityDetail(Capability) const noexcept override { return ""; }

private:
	std::map<ComponentId, std::pair<uint32_t, void*>> entries_;
};

class HostServices final : public internal::HostServices {
public:
	AttachSnapshot snapshot;
	bool           vfsSupplied = false;
	std::function<int32_t(const std::string&, void*, size_t, size_t*)> vfs;
	std::vector<std::string> lines;
	mutable std::mutex       mutex;

	const AttachSnapshot& attach() const noexcept override { return snapshot; }
	bool hasLogSink() const noexcept override { return true; }
	bool hasPostToGameThread() const noexcept override { return false; }
	bool hasVfsRead() const noexcept override { return vfsSupplied; }
	bool hasGameSymbols() const noexcept override { return false; }
	int32_t resolveGameSymbol(const char*, ol_symbol_kind_t, uint64_t*) noexcept override { return OL_SYM_NOT_FOUND; }
	void log(ol_log_level_t level, const char* subsystem, const char* message) noexcept override {
		std::lock_guard lock(mutex);
		lines.push_back(std::to_string(level) + " " + subsystem + " " + message);
	}
	int32_t postToGameThread(ol_task_fn, void*) noexcept override { return OL_ERR_UNAVAILABLE; }
	int32_t vfsRead(const char* path, void* buffer, size_t capacity, size_t* out) noexcept override {
		if (!vfsSupplied || !vfs) return OL_ERR_UNAVAILABLE;
		return vfs(path, buffer, capacity, out);
	}
	bool Logged(const std::string& text) const {
		std::lock_guard lock(mutex);
		return std::any_of(lines.begin(), lines.end(), [&](const std::string& l) { return l.find(text) != std::string::npos; });
	}
};

class ThreadQueues final : public internal::ThreadQueues {
public:
	ThreadRoleLatch gameLatch, uiLatch;
	std::deque<Task> game, ui;
	std::set<OwnerToken> refused;
	bool down = false;
	std::vector<OwnerToken> cancelled;
	std::function<void(const std::string&)> trace;

	bool isGameThread() const noexcept override { return gameLatch.is(); }
	bool isUiThread() const noexcept override { return uiLatch.is(); }
	QueueStatus postToGame(const Task& t) noexcept override { return post(game, t); }
	QueueStatus postToUi(const Task& t) noexcept override { return post(ui, t); }
	ThreadRoleLatch::Result enterCallback(ThreadRole role) noexcept override {
		return (role == ThreadRole::Game ? gameLatch : uiLatch).enter();
	}
	size_t drain(ThreadRole role) noexcept override {
		auto& q = role == ThreadRole::Game ? game : ui;
		std::deque<Task> batch;
		batch.swap(q);
		for (const Task& t : batch) t.fn(t.context, TaskDisposition::Run);
		return batch.size();
	}
	void cancelOwner(OwnerToken owner) noexcept override {
		cancelled.push_back(owner);
		refused.insert(owner);
		if (trace) trace("cancel:" + std::to_string(owner));
		for (auto* q : {&game, &ui}) {
			std::deque<Task> keep;
			for (const Task& t : *q) {
				if (t.owner == owner) t.fn(t.context, TaskDisposition::Cancelled);
				else keep.push_back(t);
			}
			*q = std::move(keep);
		}
	}
	void shutdown() noexcept override {
		down = true;
		for (auto* q : {&game, &ui}) {
			for (const Task& t : *q) t.fn(t.context, TaskDisposition::Cancelled);
			q->clear();
		}
	}

private:
	QueueStatus post(std::deque<Task>& q, const Task& t) {
		if (t.fn == nullptr) return QueueStatus::InvalidArgument;
		if (down) return QueueStatus::ShuttingDown;
		if (refused.contains(t.owner)) return QueueStatus::OwnerInactive;
		q.push_back(t);
		return QueueStatus::Accepted;
	}
};

class LifecycleHub final : public internal::LifecycleHub {
public:
	std::vector<LifecycleSink*> sinks;
	bool down = false;

	bool addSink(LifecycleSink& s) noexcept override {
		if (down || std::find(sinks.begin(), sinks.end(), &s) != sinks.end()) return false;
		sinks.push_back(&s);
		return true;
	}
	void removeSink(LifecycleSink& s) noexcept override { std::erase(sinks, &s); }
	bool shutdownRequested() const noexcept override { return down; }

	void frame(uint64_t i) { for (auto* s : sinks) s->onFrame(i); }
	void uiFrame(uint64_t i) { for (auto* s : sinks) s->onUiFrame(i); }
	void gameCreate(uint32_t id) { for (auto* s : sinks) s->onGameCreate(id); }
	void gameDestroy(uint32_t id) { for (auto* s : sinks) s->onGameDestroy(id); }
	void shutdown() {
		down = true;
		for (auto* s : sinks) s->onShutdown();
	}
};

class HookService final : public internal::HookService {
public:
	std::vector<OwnerToken> removed;
	HookStatus              removeStatus = HookStatus::Ok;
	std::function<void(const std::string&)> trace;

	HookStatus install(const HookRequest&, HookLinkId&) noexcept override { return HookStatus::UnknownSite; }
	HookStatus remove(HookLinkId, std::chrono::milliseconds) noexcept override { return HookStatus::NotFound; }
	HookStatus removeOwner(OwnerToken owner, std::chrono::milliseconds) noexcept override {
		removed.push_back(owner);
		if (trace) trace("removehooks:" + std::to_string(owner));
		return removeStatus;
	}
	size_t queryChain(std::string_view, HookLinkInfo*, size_t) const noexcept override { return 0; }
	bool attachPhaseOpen() const noexcept override { return false; }
};

class CompatAdapter final : public compat::CompatAdapter {
public:
	std::set<uint32_t> abis {4, 5};
	std::map<const void*, compat::PluginBinding> bound;
	std::vector<std::string> events; // "bind:<id>:<abi>" / "unbind:<id>"
	std::function<void(const std::string&)> trace;
	std::string ids(const void* ctx) const { const auto it = bound.find(ctx); return it == bound.end() ? "" : std::string(it->second.pluginId); }

	bool supportsAbi(uint32_t abi) const noexcept override { return abis.contains(abi); }
	bool bindPlugin(const compat::PluginBinding& b) noexcept override {
		if (!supportsAbi(b.abi) || b.pluginContext == nullptr || bound.contains(b.pluginContext)) return false;
		bound[b.pluginContext] = b;
		events.push_back("bind:" + std::string(b.pluginId) + ":" + std::to_string(b.abi));
		if (trace) trace(events.back());
		return true;
	}
	void unbindPlugin(const void* ctx) noexcept override {
		const auto it = bound.find(ctx);
		if (it == bound.end()) return;
		events.push_back("unbind:" + std::string(it->second.pluginId));
		if (trace) trace(events.back());
		bound.erase(it);
	}
	bool findBinding(const void* ctx, compat::PluginBinding& out) const noexcept override {
		const auto it = bound.find(ctx);
		if (it == bound.end()) return false;
		out = it->second;
		return true;
	}
	void resetSession() noexcept override { once.reset(); }
	// As M-L7's RoutedAdapter: the binding, then the seam's routing rule with the host's tables and log.
	compat::QueryResult query(const void* ctx, uint32_t id, uint32_t version, const void** service) noexcept override {
		if (service == nullptr) return compat::QueryResult::InvalidArgument;
		*service = nullptr;
		const auto it = bound.find(ctx);
		if (it == bound.end()) return compat::QueryResult::OwnerInactive;
		return compat::routeServiceQuery(source, once, &LogLine, log, ctx, it->second.pluginId, it->second.abi, id, version, service);
	}
	compat::ServiceTableSource* source = nullptr;
	internal::HostServices*     log    = nullptr;
	compat::UnsupportedLogOnce  once;

private:
	static void LogLine(void* user, const char* line) noexcept {
		static_cast<internal::HostServices*>(user)->log(OL_LOG_WARN, "compat", line);
	}
};

}
