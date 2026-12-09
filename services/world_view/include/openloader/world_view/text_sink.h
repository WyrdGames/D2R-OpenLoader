/* SPDX-License-Identifier: LGPL-3.0-or-later */
// Core-owned text sinks [TT-05] for the world view and automap decision
// points. A ScratchSink is handed to one plugin callback at a time; the
// service copies what it holds to the host's sink only when the decision
// keeps it, so a PASS leaves the host's text untouched.
#pragma once

#include <openloader/client/ui_ext.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace openloader::world_view {

// The smallest maxBytes a sink may report (ui_ext.h).
inline constexpr uint32_t kSinkBytes = 65536u;

class ScratchSink {
public:
    explicit ScratchSink(uint32_t maxBytes = kSinkBytes) noexcept;
    ScratchSink(const ScratchSink&) = delete;
    ScratchSink& operator=(const ScratchSink&) = delete;

    // The plugin-facing sink; valid while this object lives.
    const ol_uix_text_sink* Sink() const noexcept { return &sink_; }
    const std::string& Text() const noexcept { return text_; }
    // Replace the contents (clipped to maxBytes at a UTF-8 boundary).
    void Assign(std::string_view text) noexcept;
    void Clear() noexcept { text_.clear(); }

private:
    static ol_result OL_CALL AppendThunk(void* context, const char* text, size_t length) OL_NOEXCEPT;
    static ol_result OL_CALL ClearThunk(void* context) OL_NOEXCEPT;
    static size_t OL_CALL LengthThunk(void* context) OL_NOEXCEPT;
    static ol_result OL_CALL ReadThunk(void* context, char* buffer, size_t capacity, size_t* outLength) OL_NOEXCEPT;

    ol_result Append(const char* text, size_t length) noexcept;

    ol_uix_text_sink sink_{};
    std::string text_;
    uint32_t maxBytes_;
};

// A host sink is usable when it is non-null and its structSize covers the
// slots the core calls.
bool HostSinkUsable(const ol_uix_text_sink* sink) noexcept;
// Read a host sink's text; false when it is unusable or the read failed.
bool ReadHostSink(const ol_uix_text_sink* sink, std::string& out) noexcept;
// Write text to a host sink: replace = clear first, else append.
ol_result WriteHostSink(const ol_uix_text_sink* sink, std::string_view text, bool replace) noexcept;
// The longest prefix of `text` within `limit` bytes that does not split a
// UTF-8 sequence.
size_t Utf8Clip(std::string_view text, size_t limit) noexcept;

} // namespace openloader::world_view
