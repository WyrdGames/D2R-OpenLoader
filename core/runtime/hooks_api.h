#pragma once

#include <openloader/hooks.h>
#include <openloader/research.h>
#include <openloader_internal/hook_service.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace openloader::runtime {

struct SiteRecord {
    std::string name;
    std::string section;
    std::string module;
    internal::SiteKind kind = internal::SiteKind::Function;
    uint32_t rva = 0;
    uint32_t length = 0;
    uintptr_t address = 0;
};

struct ModuleRecord {
    std::string name;
    uint32_t flags = 0;
    uint64_t size = 0;
    uint32_t siteCount = 0;
};

struct ReplacedSiteRecord {
    std::string site;
    std::string module;
    std::string owner;
    std::string reason;
    uint32_t flags = 0;
};

struct DnwRecord {
    std::string name;
    std::string module;
    std::string owner;
    uint32_t reason = 0;
};

class MemoryBackend {
public:
    virtual ~MemoryBackend() = default;
    virtual ol_result readMemory(uintptr_t address, void* buffer, size_t length) noexcept = 0;
    virtual ol_result writeMemory(uint64_t owner, uintptr_t address, const void* data,
                                  size_t length, uint64_t* outPatch) noexcept = 0;
    virtual ol_result revertWrite(uint64_t owner, uint64_t patch) noexcept = 0;
    virtual ol_result installRawHook(uint64_t owner, const ol_raw_hook_desc* desc,
                                     uint64_t* outLink) noexcept = 0;
};

class HooksApiProvider {
public:
    HooksApiProvider(internal::HookService& hooks, internal::ManifestStore& manifest,
                     const std::atomic<bool>& attachPhase, uintptr_t moduleBase,
                     size_t moduleSize) noexcept;
    ~HooksApiProvider();

    HooksApiProvider(const HooksApiProvider&) = delete;
    HooksApiProvider& operator=(const HooksApiProvider&) = delete;

    const ol_hooks_api& hooksTable() const noexcept { return hooksTable_; }
    const ol_research_api& researchTable() const noexcept { return researchTable_; }

    void addSite(const SiteRecord& site);
    void addModule(ModuleRecord module);
    void addReplacedSite(ReplacedSiteRecord record);
    void addDnwEntry(DnwRecord record);
    void setMemoryBackend(MemoryBackend* backend) noexcept { memBackend_ = backend; }

    internal::HookService& hooks() noexcept { return hooks_; }
    internal::ManifestStore& manifest() noexcept { return manifest_; }
    const std::atomic<bool>& attachPhase() const noexcept { return attachPhase_; }
    uintptr_t moduleBase() const noexcept { return moduleBase_; }
    size_t moduleSize() const noexcept { return moduleSize_; }
    MemoryBackend* memBackend() noexcept { return memBackend_; }

    bool isDnw(const char* module, const char* site) const noexcept;
    bool isDnwAddress(uintptr_t address, size_t length) const noexcept;
    bool isDnwUnlocked(const char* module, const char* site) const noexcept;

    const std::vector<SiteRecord>& sites() const noexcept { return sites_; }
    const std::vector<ModuleRecord>& modules() const noexcept { return modules_; }
    const std::vector<ReplacedSiteRecord>& replaced() const noexcept { return replaced_; }
    const std::vector<DnwRecord>& dnwEntries() const noexcept { return dnw_; }

    std::mutex& mutex() const noexcept { return mutex_; }

private:
    internal::HookService& hooks_;
    internal::ManifestStore& manifest_;
    const std::atomic<bool>& attachPhase_;
    uintptr_t moduleBase_;
    size_t moduleSize_;
    MemoryBackend* memBackend_ = nullptr;

    mutable std::mutex mutex_;
    std::vector<SiteRecord> sites_;
    std::vector<ModuleRecord> modules_;
    std::vector<ReplacedSiteRecord> replaced_;
    std::vector<DnwRecord> dnw_;

    ol_hooks_api hooksTable_{};
    ol_research_api researchTable_{};

    void buildTables() noexcept;
};

} // namespace openloader::runtime
