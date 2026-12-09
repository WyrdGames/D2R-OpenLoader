/* SPDX-License-Identifier: LGPL-3.0-or-later
 * server_ref: the Open API copy-out conventions (api.h, conventions 1, 4, 5). */
#pragma once

#include <openloader/api.h>

#include <cstring>
#include <string>
#include <vector>

namespace openloader::server_ref {

/* Records the detail line of a failing out-copy for the plugin whose call
 * this is (gameplay.cpp). */
void recordOutFailure(ol_result code, const char* what);

/* Output struct: the caller sets structSize to its buffer size; the callee
 * zero-fills, writes the fields that fit and stores the bytes written. */
template <typename T>
ol_result writeOut(T* out, const T& value) {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    uint32_t capacity = 0;
    std::memcpy(&capacity, out, sizeof(capacity));
    if (capacity < sizeof(uint32_t)) {
        recordOutFailure(OL_ERR_BAD_STRUCT_SIZE, "structSize is smaller than the structSize field");
        return OL_ERR_BAD_STRUCT_SIZE;
    }
    size_t n = capacity < sizeof(T) ? capacity : sizeof(T);
    std::memset(static_cast<void*>(out), 0, n);
    std::memcpy(static_cast<void*>(out), &value, n);
    uint32_t written = (uint32_t)n;
    std::memcpy(out, &written, sizeof(written));
    return OL_OK;
}

/* Plain array copy-out (no structSize in the element). */
template <typename T>
ol_result writeArray(T* out, uint32_t capacity, const std::vector<T>& values, uint32_t* outCount) {
    if (outCount == nullptr || (out == nullptr && capacity != 0)) return OL_ERR_INVALID_ARG;
    uint32_t total = (uint32_t)values.size();
    uint32_t n = total < capacity ? total : capacity;
    for (uint32_t i = 0; i < n; ++i) out[i] = values[i];
    *outCount = total;
    if (total > capacity) {
        recordOutFailure(OL_ERR_BUFFER_TOO_SMALL, "the array holds more entries than capacity");
        return OL_ERR_BUFFER_TOO_SMALL;
    }
    return OL_OK;
}

/* Array of size-first structs: out[0].structSize is the stride. */
template <typename T>
ol_result writeStructArray(T* out, uint32_t capacity, const std::vector<T>& values, uint32_t* outCount) {
    if (outCount == nullptr || (out == nullptr && capacity != 0)) return OL_ERR_INVALID_ARG;
    uint32_t stride = 0;
    if (capacity > 0) {
        std::memcpy(&stride, out, sizeof(stride));
        if (stride < sizeof(uint32_t)) {
            recordOutFailure(OL_ERR_BAD_STRUCT_SIZE, "element 0 structSize is smaller than the structSize field");
            return OL_ERR_BAD_STRUCT_SIZE;
        }
    }
    uint32_t total = (uint32_t)values.size();
    uint32_t n = total < capacity ? total : capacity;
    size_t each = stride < sizeof(T) ? stride : sizeof(T);
    auto* base = reinterpret_cast<uint8_t*>(out);
    for (uint32_t i = 0; i < n; ++i) {
        uint8_t* e = base + (size_t)i * stride;
        std::memset(e, 0, each);
        std::memcpy(e, &values[i], each);
        uint32_t written = (uint32_t)each;
        std::memcpy(e, &written, sizeof(written));
    }
    *outCount = total;
    if (total > capacity) {
        recordOutFailure(OL_ERR_BUFFER_TOO_SMALL, "the array holds more entries than capacity");
        return OL_ERR_BUFFER_TOO_SMALL;
    }
    return OL_OK;
}

/* Text copy-out. */
inline ol_result writeText(const std::string& text, char* buffer, size_t capacity, size_t* outLength) {
    if (outLength == nullptr || (buffer == nullptr && capacity != 0)) return OL_ERR_INVALID_ARG;
    *outLength = text.size();
    if (capacity < text.size() + 1) {
        recordOutFailure(OL_ERR_BUFFER_TOO_SMALL, "the buffer is too small for the text and its NUL");
        return OL_ERR_BUFFER_TOO_SMALL;
    }
    std::memcpy(buffer, text.c_str(), text.size() + 1);
    return OL_OK;
}

}
