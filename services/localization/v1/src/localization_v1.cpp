#include <openloader/localization/v1/localization_v1.h>

#include <algorithm>
#include <cstring>

namespace openloader::localization::v1 {

namespace {

LocalizationService* g_instance = nullptr;

ol_result OL_CALL LookupKeyEntry(ol_plugin self, const char* key,
                                  uint32_t* outId) OL_NOEXCEPT_TYPE {
    return g_instance ? g_instance->LookupKey(self, key, outId)
                      : OL_ERR_UNSUPPORTED;
}

ol_result OL_CALL GetStringEntry(ol_plugin self, uint32_t id,
                                  const char* locale, char* buffer,
                                  size_t capacity,
                                  size_t* outLength) OL_NOEXCEPT_TYPE {
    return g_instance ? g_instance->GetString(self, id, locale, buffer,
                                              capacity, outLength)
                      : OL_ERR_UNSUPPORTED;
}

ol_result OL_CALL GetStringByKeyEntry(ol_plugin self, const char* key,
                                       const char* locale, char* buffer,
                                       size_t capacity,
                                       size_t* outLength) OL_NOEXCEPT_TYPE {
    return g_instance ? g_instance->GetStringByKey(self, key, locale, buffer,
                                                   capacity, outLength)
                      : OL_ERR_UNSUPPORTED;
}

ol_result OL_CALL GetLocaleEntry(ol_plugin self, char* buffer,
                                  size_t capacity,
                                  size_t* outLength) OL_NOEXCEPT_TYPE {
    return g_instance ? g_instance->GetLocale(self, buffer, capacity, outLength)
                      : OL_ERR_UNSUPPORTED;
}

ol_result OL_CALL RegisterStringsEntry(ol_plugin self,
                                        const ol_string_entry* entries,
                                        uint32_t count, uint32_t* outIds,
                                        ol_string_batch* outBatch) OL_NOEXCEPT_TYPE {
    return g_instance
               ? g_instance->RegisterStrings(self, entries, count, outIds,
                                             outBatch)
               : OL_ERR_UNSUPPORTED;
}

ol_result OL_CALL LoadStringFileEntry(ol_plugin self, const char* virtualPath,
                                       ol_string_batch* outBatch) OL_NOEXCEPT_TYPE {
    return g_instance ? g_instance->LoadStringFile(self, virtualPath, outBatch)
                      : OL_ERR_UNSUPPORTED;
}

ol_result OL_CALL UnregisterStringsEntry(ol_plugin self,
                                          ol_string_batch batch) OL_NOEXCEPT_TYPE {
    return g_instance ? g_instance->UnregisterStrings(self, batch)
                      : OL_ERR_UNSUPPORTED;
}

} // namespace

LocalizationService::LocalizationService() {
    table_.structSize = OL_LOCALIZATION_API_V1_SIZE;
    table_.version = OL_LOCALIZATION_VERSION;
    table_.lookupKey = LookupKeyEntry;
    table_.getString = GetStringEntry;
    table_.getStringByKey = GetStringByKeyEntry;
    table_.getLocale = GetLocaleEntry;
    table_.registerStrings = RegisterStringsEntry;
    table_.loadStringFile = LoadStringFileEntry;
    table_.unregisterStrings = UnregisterStringsEntry;
    g_instance = this;
}

LocalizationService::~LocalizationService() {
    if (g_instance == this) {
        g_instance = nullptr;
    }
}

void LocalizationService::SetLocale(const char* locale) {
    std::lock_guard lock(mutex_);
    locale_ = locale ? locale : "";
}

void LocalizationService::SetBaseStrings(BaseStringTable table) {
    std::lock_guard lock(mutex_);
    keys_.clear();
    idToKey_.clear();
    nextId_ = 1;
    for (auto& entry : table) {
        if (entry.id >= nextId_) {
            nextId_ = entry.id + 1;
        }
        auto& record = keys_[entry.key];
        record.id = entry.id;
        record.layers.clear();
        record.layers.push_back({0, std::string(), std::move(entry.text)});
        idToKey_[entry.id] = entry.key;
    }
}

void LocalizationService::SetVfsRead(VfsReadFn fn) {
    std::lock_guard lock(mutex_);
    vfsRead_ = std::move(fn);
}

void LocalizationService::OnPluginUnload(ol_plugin plugin) {
    std::lock_guard lock(mutex_);
    auto it = batches_.begin();
    while (it != batches_.end()) {
        if (it->plugin == plugin.value) {
            RemoveBatchLayers(*it);
            it = batches_.erase(it);
        } else {
            ++it;
        }
    }
}

uint32_t LocalizationService::AllocateId() {
    return nextId_++;
}

uint32_t LocalizationService::GetOrAllocateId(const std::string& key) {
    auto it = keys_.find(key);
    if (it != keys_.end()) {
        return it->second.id;
    }
    uint32_t id = AllocateId();
    auto& record = keys_[key];
    record.id = id;
    idToKey_[id] = key;
    return id;
}

ol_result LocalizationService::CopyOut(const std::string& text, char* buffer,
                                        size_t capacity, size_t* outLength) {
    size_t len = text.size();
    if (outLength) {
        *outLength = len;
    }
    if (buffer == nullptr && capacity == 0) {
        return OL_OK;
    }
    if (buffer == nullptr || len + 1 > capacity) {
        return OL_ERR_BUFFER_TOO_SMALL;
    }
    std::memcpy(buffer, text.c_str(), len + 1);
    return OL_OK;
}

bool LocalizationService::LocalesOverlap(const std::string& a,
                                         const std::string& b) {
    return a.empty() || b.empty() || a == b;
}

std::string LocalizationService::EffectiveLocale(const char* locale) const {
    if (locale != nullptr && *locale != '\0') {
        return std::string(locale);
    }
    return locale_;
}

const std::string* LocalizationService::ResolveKey(
    const std::string& key, const std::string& locale) const {
    auto it = keys_.find(key);
    if (it == keys_.end()) {
        return nullptr;
    }
    const auto& layers = it->second.layers;
    for (auto layer = layers.rbegin(); layer != layers.rend(); ++layer) {
        if (locale.empty() || layer->locale.empty() || layer->locale == locale) {
            return &layer->text;
        }
    }
    return nullptr;
}

const std::string* LocalizationService::ResolveId(
    uint32_t id, const std::string& locale) const {
    auto it = idToKey_.find(id);
    if (it == idToKey_.end()) {
        return nullptr;
    }
    return ResolveKey(it->second, locale);
}

void LocalizationService::RemoveBatchLayers(const Batch& batch) {
    for (const auto& entry : batch.entries) {
        auto it = keys_.find(entry.key);
        if (it == keys_.end()) {
            continue;
        }
        std::erase_if(it->second.layers, [&](const Layer& l) {
            return l.batch == batch.handle;
        });
    }
}

ol_result LocalizationService::LookupKey(ol_plugin self, const char* key,
                                          uint32_t* outId) {
    (void)self;
    if (key == nullptr || outId == nullptr) {
        return OL_ERR_INVALID_ARG;
    }
    size_t len = std::strlen(key);
    if (len == 0 || len >= kMaxKeyBytes) {
        return OL_ERR_INVALID_ARG;
    }
    std::lock_guard lock(mutex_);
    auto it = keys_.find(std::string(key));
    if (it == keys_.end()) {
        return OL_ERR_NOT_FOUND;
    }
    *outId = it->second.id;
    return OL_OK;
}

ol_result LocalizationService::GetString(ol_plugin self, uint32_t id,
                                          const char* locale, char* buffer,
                                          size_t capacity, size_t* outLength) {
    (void)self;
    std::lock_guard lock(mutex_);
    const std::string* text = ResolveId(id, EffectiveLocale(locale));
    if (text == nullptr) {
        auto idIt = idToKey_.find(id);
        if (idIt != idToKey_.end()) {
            return CopyOut(idIt->second, buffer, capacity, outLength);
        }
        return OL_ERR_NOT_FOUND;
    }
    return CopyOut(*text, buffer, capacity, outLength);
}

ol_result LocalizationService::GetStringByKey(ol_plugin self, const char* key,
                                               const char* locale, char* buffer,
                                               size_t capacity,
                                               size_t* outLength) {
    (void)self;
    if (key == nullptr) {
        return OL_ERR_INVALID_ARG;
    }
    size_t len = std::strlen(key);
    if (len == 0 || len >= kMaxKeyBytes) {
        return OL_ERR_INVALID_ARG;
    }
    std::lock_guard lock(mutex_);
    const std::string* text = ResolveKey(std::string(key), EffectiveLocale(locale));
    if (text == nullptr) {
        return CopyOut(std::string(key), buffer, capacity, outLength);
    }
    return CopyOut(*text, buffer, capacity, outLength);
}

ol_result LocalizationService::GetLocale(ol_plugin self, char* buffer,
                                          size_t capacity, size_t* outLength) {
    (void)self;
    std::lock_guard lock(mutex_);
    return CopyOut(locale_, buffer, capacity, outLength);
}

ol_result LocalizationService::RegisterStrings(ol_plugin self,
                                                const ol_string_entry* entries,
                                                uint32_t count,
                                                uint32_t* outIds,
                                                ol_string_batch* outBatch) {
    if (entries == nullptr || count == 0 || outBatch == nullptr) {
        return OL_ERR_INVALID_ARG;
    }
    if (count > kMaxBatchEntries) {
        return OL_ERR_LIMIT;
    }
    if (entries[0].structSize < OL_STRING_ENTRY_V1_SIZE) {
        return OL_ERR_BAD_STRUCT_SIZE;
    }

    uint32_t stride = entries[0].structSize;

    struct PendingEntry {
        std::string key;
        std::string locale;
        std::string text;
        uint32_t    flags;
    };

    std::vector<PendingEntry> pending;
    pending.reserve(count);

    for (uint32_t i = 0; i < count; ++i) {
        const auto* e = reinterpret_cast<const ol_string_entry*>(
            reinterpret_cast<const char*>(entries) + static_cast<size_t>(i) * stride);
        if (e->key == nullptr || e->text == nullptr) {
            return OL_ERR_INVALID_ARG;
        }
        size_t keyLen = std::strlen(e->key);
        if (keyLen == 0 || keyLen >= kMaxKeyBytes) {
            return OL_ERR_INVALID_ARG;
        }
        size_t textLen = std::strlen(e->text);
        if (textLen >= kMaxTextBytes) {
            return OL_ERR_LIMIT;
        }
        if (e->locale != nullptr && std::strlen(e->locale) >= kMaxKeyBytes) {
            return OL_ERR_INVALID_ARG;
        }
        pending.push_back({std::string(e->key),
                           e->locale ? std::string(e->locale) : std::string(),
                           std::string(e->text), e->flags});
    }

    std::lock_guard lock(mutex_);

    // All or nothing: check every entry before changing anything. An entry
    // clashes with an existing layer, or an earlier entry of this batch, for
    // the same key when the locales overlap.
    for (size_t i = 0; i < pending.size(); ++i) {
        const auto& p = pending[i];
        if (p.flags & OL_STRING_FLAG_OVERRIDE) {
            continue;
        }
        auto it = keys_.find(p.key);
        if (it != keys_.end()) {
            for (const auto& layer : it->second.layers) {
                if (LocalesOverlap(layer.locale, p.locale)) {
                    return OL_ERR_CONFLICT;
                }
            }
        }
        for (size_t j = 0; j < i; ++j) {
            if (pending[j].key == p.key && LocalesOverlap(pending[j].locale, p.locale)) {
                return OL_ERR_CONFLICT;
            }
        }
    }

    uint64_t batchHandle = nextBatch_++;
    Batch batch;
    batch.handle = batchHandle;
    batch.plugin = self.value;

    std::vector<uint32_t> ids;
    ids.reserve(count);

    for (const auto& p : pending) {
        uint32_t id = GetOrAllocateId(p.key);
        ids.push_back(id);

        auto& record = keys_[p.key];
        record.layers.push_back({batchHandle, p.locale, p.text});

        batch.entries.push_back({p.key, id});
    }

    batches_.push_back(std::move(batch));

    if (outIds != nullptr) {
        for (uint32_t i = 0; i < count; ++i) {
            outIds[i] = ids[i];
        }
    }
    outBatch->value = batchHandle;
    return OL_OK;
}

ol_result LocalizationService::LoadStringFile(ol_plugin self,
                                               const char* virtualPath,
                                               ol_string_batch* outBatch) {
    (void)self;
    (void)virtualPath;
    (void)outBatch;
    return OL_ERR_UNSUPPORTED;
}

ol_result LocalizationService::UnregisterStrings(ol_plugin self,
                                                  ol_string_batch batch) {
    if (OL_HANDLE_IS_NULL(batch)) {
        return OL_ERR_INVALID_ARG;
    }
    std::lock_guard lock(mutex_);
    auto it = std::find_if(batches_.begin(), batches_.end(),
                           [&](const Batch& b) { return b.handle == batch.value; });
    if (it == batches_.end()) {
        return OL_ERR_STALE_HANDLE;
    }
    if (it->plugin != self.value) {
        return OL_ERR_DENIED;
    }
    RemoveBatchLayers(*it);
    batches_.erase(it);
    return OL_OK;
}

} // namespace openloader::localization::v1
