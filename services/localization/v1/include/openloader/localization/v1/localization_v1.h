#pragma once

/*
 * Open API v1 localization service (OL_SERVICE_LOCALIZATION, id 203).
 *
 * Implements:
 *   lookupKey     [TT-09]  key -> numeric string id, fixed for the session
 *   getString              text by id, after plugin overlays
 *   getStringByKey         text by key, after plugin overlays
 *   getLocale              current locale tag
 *   registerStrings [TT-10] batch registration, all or nothing
 *   loadStringFile         JSON string table from the VFS as one batch
 *   unregisterStrings [TT-10] rollback: keys revert to what they showed before
 *
 * Threading: lookupKey, getString, getStringByKey, getLocale, registerStrings,
 * loadStringFile and unregisterStrings are all ANY (OL_THREAD_ANY).
 *
 * Rollback: batches stack. Removing a batch reveals what the key showed before
 * it (another plugin's batch or the base game), regardless of the order batches
 * are removed in. Ids stay reserved for the session.
 *
 * Plugin unload rolls back every batch of the plugin.
 *
 * Locales: every layer carries a locale tag ("" = every locale; base-game
 * strings are ""). A lookup for locale L (NULL or "" = the current locale)
 * takes the topmost layer tagged L or "". When the effective locale is ""
 * (no current locale set and none asked for), the topmost layer of any
 * locale is used. Two entries clash (OL_ERR_CONFLICT without
 * OL_STRING_FLAG_OVERRIDE) only when their locales overlap: equal, or one
 * of them is "".
 */

#include <openloader/presentation.h>

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace openloader::localization::v1 {

struct BaseStringEntry {
    uint32_t    id;
    std::string key;
    std::string text;
};

using BaseStringTable = std::vector<BaseStringEntry>;

using VfsReadFn = std::function<ol_result(const char* path, void* buffer,
                                          size_t capacity, size_t* outBytes)>;

class LocalizationService {
public:
    static constexpr uint32_t kMaxKeyBytes = 1024;
    static constexpr uint32_t kMaxTextBytes = 0x100000;
    static constexpr uint32_t kMaxBatchEntries = 4096;

    LocalizationService();
    ~LocalizationService();

    LocalizationService(const LocalizationService&) = delete;
    LocalizationService& operator=(const LocalizationService&) = delete;

    void SetLocale(const char* locale);
    void SetBaseStrings(BaseStringTable table);
    void SetVfsRead(VfsReadFn fn);

    const ol_localization_api* Table() const noexcept { return &table_; }

    void OnPluginUnload(ol_plugin plugin);

    ol_result LookupKey(ol_plugin self, const char* key,
                        uint32_t* outId);
    ol_result GetString(ol_plugin self, uint32_t id, const char* locale,
                        char* buffer, size_t capacity, size_t* outLength);
    ol_result GetStringByKey(ol_plugin self, const char* key, const char* locale,
                             char* buffer, size_t capacity, size_t* outLength);
    ol_result GetLocale(ol_plugin self, char* buffer, size_t capacity,
                        size_t* outLength);
    ol_result RegisterStrings(ol_plugin self, const ol_string_entry* entries,
                              uint32_t count, uint32_t* outIds,
                              ol_string_batch* outBatch);
    ol_result LoadStringFile(ol_plugin self, const char* virtualPath,
                             ol_string_batch* outBatch);
    ol_result UnregisterStrings(ol_plugin self, ol_string_batch batch);

private:
    struct Layer {
        uint64_t    batch;   /* 0 = base game */
        std::string locale;  /* "" = every locale */
        std::string text;
    };

    struct KeyRecord {
        uint32_t            id = 0;
        std::vector<Layer>  layers;
    };

    struct BatchEntry {
        std::string key;
        uint32_t    id = 0;
    };

    struct Batch {
        uint64_t                 handle = 0;
        uint64_t                 plugin = 0;
        std::vector<BatchEntry>  entries;
    };

    ol_result CopyOut(const std::string& text, char* buffer, size_t capacity,
                      size_t* outLength);
    static bool LocalesOverlap(const std::string& a, const std::string& b);
    std::string EffectiveLocale(const char* locale) const;
    const std::string* ResolveKey(const std::string& key,
                                  const std::string& locale) const;
    const std::string* ResolveId(uint32_t id, const std::string& locale) const;
    uint32_t AllocateId();
    uint32_t GetOrAllocateId(const std::string& key);
    void RemoveBatchLayers(const Batch& batch);

    mutable std::mutex                              mutex_;
    std::string                                     locale_;
    std::unordered_map<std::string, KeyRecord>      keys_;
    std::unordered_map<uint32_t, std::string>       idToKey_;
    std::vector<Batch>                              batches_;
    uint32_t                                        nextId_ = 1;
    uint64_t                                        nextBatch_ = 1;
    VfsReadFn                                       vfsRead_;
    ol_localization_api                             table_;
};

} // namespace openloader::localization::v1
