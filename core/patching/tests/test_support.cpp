#include "test_support.h"

#include "memory.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <cstring>
#include <stdexcept>

namespace test {

int g_failures = 0;

FakeImage::FakeImage() {
	base_ = static_cast<uint8_t*>(VirtualAlloc(nullptr, Size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
	if (base_ == nullptr) throw std::runtime_error("VirtualAlloc failed");
	std::memset(base_ + CodeStart, 0xCC, DataStart - CodeStart);
	// Minimal headers: MZ, e_lfanew, PE signature and SizeOfImage.
	base_[0]               = 'M';
	base_[1]               = 'Z';
	const int32_t lfanew   = 0x80;
	std::memcpy(base_ + 0x3C, &lfanew, 4);
	const uint32_t signature = 0x00004550;
	std::memcpy(base_ + lfanew, &signature, 4);
	const uint32_t size = Size;
	std::memcpy(base_ + lfanew + 0x18 + 0x38, &size, 4);
	DWORD previous = 0;
	VirtualProtect(base_, CodeStart, PAGE_READONLY, &previous);
	VirtualProtect(base_ + CodeStart, DataStart - CodeStart, PAGE_EXECUTE_READ, &previous);
}

FakeImage::~FakeImage() {
	VirtualFree(base_, 0, MEM_RELEASE);
}

Bytes FakeImage::Read(uint64_t rva, size_t size) const {
	return Bytes(At(rva), At(rva) + size);
}

void FakeImage::Poke(uint64_t rva, const Bytes& bytes) {
	DWORD previous = 0;
	VirtualProtect(At(rva), bytes.size(), PAGE_EXECUTE_READWRITE, &previous);
	std::memcpy(At(rva), bytes.data(), bytes.size());
	VirtualProtect(At(rva), bytes.size(), previous, &previous);
	FlushInstructionCache(GetCurrentProcess(), At(rva), bytes.size());
}

const D2RL::PluginContext* FakeHost::AddOwner(openloader::patching::OwnerId id, const std::string& pluginId, bool nativeHooks) {
	auto entry                  = std::make_unique<Entry>();
	entry->pluginId             = std::make_unique<std::string>(pluginId);
	entry->context              = std::make_unique<D2RL::PluginContext>();
	entry->context->contextSize = static_cast<uint32_t>(sizeof(D2RL::PluginContext));
	entry->context->abiVersion  = 4;
	entry->context->pluginId    = entry->pluginId->c_str();
	entry->context->exeBase     = reinterpret_cast<uintptr_t>(image_.Base());
	entry->owner.id             = id;
	entry->owner.pluginId       = pluginId;
	entry->owner.nativeHooks    = nativeHooks;
	entries_.push_back(std::move(entry));
	return entries_.back()->context.get();
}

FakeHost::Entry* FakeHost::Find(const D2RL::PluginContext* context) {
	for (auto& entry : entries_) {
		if (entry->context.get() == context) return entry.get();
	}
	return nullptr;
}

FakeOwner& FakeHost::Owner(const D2RL::PluginContext* context) {
	return Find(context)->owner;
}

bool FakeHost::FindOwner(const D2RL::PluginContext* context, openloader::patching::OwnerInfo& owner) noexcept {
	Entry* entry = Find(context);
	if (entry == nullptr || !entry->owner.known) return false;
	owner.id          = entry->owner.id;
	owner.generation  = 1;
	owner.pluginId    = entry->owner.pluginId.c_str();
	owner.nativeHooks = entry->owner.nativeHooks;
	return true;
}

bool FakeHost::AcquireOwnerUse(const D2RL::PluginContext* context, openloader::patching::OwnerInfo& owner, uintptr_t& use) noexcept {
	Entry* entry = Find(context);
	if (entry == nullptr || !entry->owner.active) return false;
	FindOwner(context, owner);
	use = reinterpret_cast<uintptr_t>(entry);
	++outstandingUses;
	return true;
}

void FakeHost::ReleaseOwnerUse(uintptr_t) noexcept {
	--outstandingUses;
}

void FakeHost::Log(const D2RL::PluginContext*, openloader::patching::LogLevel, const char* message) noexcept {
	logs.emplace_back(message);
}

bool FakeHost::LoggedContaining(const std::string& text) const {
	for (const std::string& line : logs) {
		if (line.find(text) != std::string::npos) return true;
	}
	return false;
}

EngineScope::EngineScope(FakeHost& host, const openloader::patching::EngineOptions& options) {
	openloader::patching::Initialize(&host, options);
	api_.apiSize = static_cast<uint32_t>(sizeof(api_));
	openloader::patching::FillPluginApi(api_);
}

EngineScope::~EngineScope() {
	openloader::patching::memory::SetProtectOverrideForTesting(nullptr);
	openloader::patching::Shutdown();
	openloader::patching::Initialize(nullptr);
}

}
