/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include <openloader/world_view/text_sink.h>

#include <cstring>
#include <new>
#include <vector>

namespace openloader::world_view {

size_t Utf8Clip(std::string_view text, size_t limit) noexcept {
    if (text.size() <= limit) return text.size();
    size_t end = limit;
    // Step back over continuation bytes to the start of the cut sequence.
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0u) == 0x80u) --end;
    return end;
}

ScratchSink::ScratchSink(uint32_t maxBytes) noexcept
    : maxBytes_(maxBytes < kSinkBytes ? kSinkBytes : maxBytes) {
    sink_.structSize = static_cast<uint32_t>(sizeof(ol_uix_text_sink));
    sink_.maxBytes = maxBytes_;
    sink_.context = this;
    sink_.append = &ScratchSink::AppendThunk;
    sink_.clear = &ScratchSink::ClearThunk;
    sink_.length = &ScratchSink::LengthThunk;
    sink_.read = &ScratchSink::ReadThunk;
}

void ScratchSink::Assign(std::string_view text) noexcept {
    text_.clear();
    (void)Append(text.data(), text.size());
}

ol_result ScratchSink::Append(const char* text, size_t length) noexcept {
    if (text == nullptr) return length == 0 ? static_cast<ol_result>(OL_OK) : static_cast<ol_result>(OL_ERR_INVALID_ARG);
    if (length == OL_TEXT_NUL_TERMINATED) length = std::strlen(text);
    const size_t room = maxBytes_ - text_.size();
    const std::string_view piece(text, length);
    const size_t take = Utf8Clip(piece, room);
    try {
        text_.append(piece.data(), take);
    } catch (const std::bad_alloc&) {
        return OL_ERR_INTERNAL;
    }
    return take == length ? static_cast<ol_result>(OL_OK) : static_cast<ol_result>(OL_ERR_LIMIT);
}

ol_result OL_CALL ScratchSink::AppendThunk(void* context, const char* text, size_t length) OL_NOEXCEPT {
    if (context == nullptr) return OL_ERR_INVALID_ARG;
    return static_cast<ScratchSink*>(context)->Append(text, length);
}

ol_result OL_CALL ScratchSink::ClearThunk(void* context) OL_NOEXCEPT {
    if (context == nullptr) return OL_ERR_INVALID_ARG;
    static_cast<ScratchSink*>(context)->text_.clear();
    return OL_OK;
}

size_t OL_CALL ScratchSink::LengthThunk(void* context) OL_NOEXCEPT {
    if (context == nullptr) return 0;
    return static_cast<ScratchSink*>(context)->text_.size();
}

ol_result OL_CALL ScratchSink::ReadThunk(void* context, char* buffer, size_t capacity, size_t* outLength) OL_NOEXCEPT {
    if (context == nullptr || outLength == nullptr) return OL_ERR_INVALID_ARG;
    const std::string& text = static_cast<ScratchSink*>(context)->text_;
    *outLength = text.size();
    if (buffer == nullptr) return OL_OK;
    if (capacity <= text.size()) return OL_ERR_BUFFER_TOO_SMALL;
    std::memcpy(buffer, text.c_str(), text.size() + 1);
    return OL_OK;
}

bool HostSinkUsable(const ol_uix_text_sink* sink) noexcept {
    return sink != nullptr && sink->structSize >= OL_UIX_TEXT_SINK_V1_SIZE && sink->append != nullptr &&
           sink->clear != nullptr && sink->read != nullptr;
}

bool ReadHostSink(const ol_uix_text_sink* sink, std::string& out) noexcept {
    out.clear();
    if (!HostSinkUsable(sink)) return false;
    size_t length = 0;
    if (sink->read(sink->context, nullptr, 0, &length) != OL_OK) return false;
    if (length == 0) return true;
    if (length > kSinkBytes * 16u) return false; // a host sink never holds this much
    try {
        std::vector<char> buffer(length + 1, '\0');
        size_t written = 0;
        if (sink->read(sink->context, buffer.data(), buffer.size(), &written) != OL_OK) return false;
        if (written > length) written = length;
        out.assign(buffer.data(), written);
    } catch (const std::bad_alloc&) {
        out.clear();
        return false;
    }
    return true;
}

ol_result WriteHostSink(const ol_uix_text_sink* sink, std::string_view text, bool replace) noexcept {
    if (!HostSinkUsable(sink)) return OL_ERR_INVALID_ARG;
    if (replace) {
        const ol_result rc = sink->clear(sink->context);
        if (rc != OL_OK) return rc;
    }
    if (text.empty()) return OL_OK;
    return sink->append(sink->context, text.data(), text.size());
}

} // namespace openloader::world_view
