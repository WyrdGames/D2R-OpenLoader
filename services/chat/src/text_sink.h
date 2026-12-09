/* SPDX-License-Identifier: LGPL-3.0-or-later
 * A core-owned ol_uix_text_sink [TT-05] and helpers for sinks other code hands in.
 */
#pragma once

#include <openloader/client/ui_ext.h>

#include <cstring>
#include <string>
#include <string_view>

namespace openloader::chat::detail {

/* Largest prefix of s, at most max bytes, that does not split a UTF-8 sequence. */
inline size_t Utf8Prefix(std::string_view s, size_t max) noexcept {
    if (s.size() <= max) return s.size();
    size_t n = max;
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
    return n;
}

inline bool IsValidUtf8(std::string_view text) noexcept {
    const auto* s = reinterpret_cast<const unsigned char*>(text.data());
    const size_t size = text.size();
    size_t i = 0;
    while (i < size) {
        const unsigned char c = s[i];
        if (c < 0x80) { ++i; continue; }
        size_t n = 0;
        uint32_t cp = 0, min = 0;
        if ((c & 0xE0) == 0xC0) { n = 1; cp = c & 0x1Fu; min = 0x80; }
        else if ((c & 0xF0) == 0xE0) { n = 2; cp = c & 0x0Fu; min = 0x800; }
        else if ((c & 0xF8) == 0xF0) { n = 3; cp = c & 0x07u; min = 0x10000; }
        else return false;
        if (size - i <= n) return false;
        for (size_t k = 1; k <= n; ++k) {
            if ((s[i + k] & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (s[i + k] & 0x3Fu);
        }
        if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
        i += n + 1;
    }
    return true;
}

class TextSink {
public:
    explicit TextSink(uint32_t maxBytes) noexcept : max_(maxBytes) {
        view_.structSize = OL_UIX_TEXT_SINK_V1_SIZE;
        view_.maxBytes = maxBytes;
        view_.context = this;
        view_.append = Append;
        view_.clear = Clear;
        view_.length = Length;
        view_.read = Read;
    }
    TextSink(const TextSink&) = delete;
    TextSink& operator=(const TextSink&) = delete;

    const ol_uix_text_sink* view() const noexcept { return &view_; }
    const std::string& text() const noexcept { return text_; }
    void reset() { text_.clear(); }

private:
    static ol_result OL_CALL Append(void* ctx, const char* text, size_t length) OL_NOEXCEPT_TYPE {
        auto* self = static_cast<TextSink*>(ctx);
        if (self == nullptr || (text == nullptr && length != 0)) return OL_ERR_INVALID_ARG;
        if (text == nullptr) return OL_OK;
        if (length == OL_TEXT_NUL_TERMINATED) length = std::strlen(text);
        try {
            const size_t room = self->max_ - self->text_.size();
            if (length <= room) {
                self->text_.append(text, length);
                return OL_OK;
            }
            self->text_.append(text, Utf8Prefix(std::string_view(text, length), room));
            return OL_ERR_LIMIT;
        } catch (...) {
            return OL_ERR_INTERNAL;
        }
    }
    static ol_result OL_CALL Clear(void* ctx) OL_NOEXCEPT_TYPE {
        auto* self = static_cast<TextSink*>(ctx);
        if (self == nullptr) return OL_ERR_INVALID_ARG;
        self->text_.clear();
        return OL_OK;
    }
    static size_t OL_CALL Length(void* ctx) OL_NOEXCEPT_TYPE {
        auto* self = static_cast<TextSink*>(ctx);
        return self ? self->text_.size() : 0;
    }
    static ol_result OL_CALL Read(void* ctx, char* buffer, size_t capacity, size_t* outLength) OL_NOEXCEPT_TYPE {
        auto* self = static_cast<TextSink*>(ctx);
        if (self == nullptr || outLength == nullptr || (buffer == nullptr && capacity != 0)) return OL_ERR_INVALID_ARG;
        *outLength = self->text_.size();
        if (capacity < self->text_.size() + 1) return OL_ERR_BUFFER_TOO_SMALL;
        std::memcpy(buffer, self->text_.data(), self->text_.size());
        buffer[self->text_.size()] = '\0';
        return OL_OK;
    }

    size_t max_;
    std::string text_;
    ol_uix_text_sink view_{};
};

/* A sink handed in by the host or a plugin: usable when its v1 fields are. */
inline bool SinkUsable(const ol_uix_text_sink* sink) noexcept {
    return sink != nullptr && sink->structSize >= OL_UIX_TEXT_SINK_V1_SIZE && sink->append != nullptr;
}

/* Replace what sink holds with text. */
inline ol_result WriteSink(const ol_uix_text_sink* sink, std::string_view text) noexcept {
    if (!SinkUsable(sink)) return OL_ERR_INVALID_ARG;
    if (sink->clear) {
        const ol_result r = sink->clear(sink->context);
        if (OL_FAILED(r)) return r;
    }
    return sink->append(sink->context, text.data(), text.size());
}

} // namespace openloader::chat::detail
