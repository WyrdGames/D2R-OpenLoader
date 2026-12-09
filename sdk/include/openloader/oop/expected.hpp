/* SPDX-License-Identifier: MIT */
#ifndef OPENLOADER_OOP_EXPECTED_HPP
#define OPENLOADER_OOP_EXPECTED_HPP

#include <openloader/api.h>

#include <cassert>
#include <cstdint>
#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>

namespace openloader {

enum class ErrorCode : int32_t {
    InvalidArg         = OL_ERR_INVALID_ARG,
    BadStructSize      = OL_ERR_BAD_STRUCT_SIZE,
    UnsupportedVersion = OL_ERR_UNSUPPORTED_VERSION,
    AlreadyAttached    = OL_ERR_ALREADY_ATTACHED,
    NotAttached        = OL_ERR_NOT_ATTACHED,
    Internal           = OL_ERR_INTERNAL,
    NotFound           = OL_ERR_NOT_FOUND,
    BufferTooSmall     = OL_ERR_BUFFER_TOO_SMALL,
    Unavailable        = OL_ERR_UNAVAILABLE,
    WrongThread        = OL_ERR_WRONG_THREAD,
    Denied             = OL_ERR_DENIED,
    Conflict           = OL_ERR_CONFLICT,
    Busy               = OL_ERR_BUSY,
    StaleHandle        = OL_ERR_STALE_HANDLE,
    Limit              = OL_ERR_LIMIT,
    Unsupported        = OL_ERR_UNSUPPORTED,
    WrongPhase         = OL_ERR_WRONG_PHASE,
    TypeMismatch       = OL_ERR_TYPE_MISMATCH,
    Timeout            = OL_ERR_TIMEOUT,
    Faulted            = OL_ERR_FAULTED,
};

inline constexpr std::string_view errorName(ErrorCode c) noexcept {
    switch (c) {
    case ErrorCode::InvalidArg:         return "InvalidArg";
    case ErrorCode::BadStructSize:      return "BadStructSize";
    case ErrorCode::UnsupportedVersion: return "UnsupportedVersion";
    case ErrorCode::AlreadyAttached:    return "AlreadyAttached";
    case ErrorCode::NotAttached:        return "NotAttached";
    case ErrorCode::Internal:           return "Internal";
    case ErrorCode::NotFound:           return "NotFound";
    case ErrorCode::BufferTooSmall:     return "BufferTooSmall";
    case ErrorCode::Unavailable:        return "Unavailable";
    case ErrorCode::WrongThread:        return "WrongThread";
    case ErrorCode::Denied:             return "Denied";
    case ErrorCode::Conflict:           return "Conflict";
    case ErrorCode::Busy:               return "Busy";
    case ErrorCode::StaleHandle:        return "StaleHandle";
    case ErrorCode::Limit:              return "Limit";
    case ErrorCode::Unsupported:        return "Unsupported";
    case ErrorCode::WrongPhase:         return "WrongPhase";
    case ErrorCode::TypeMismatch:       return "TypeMismatch";
    case ErrorCode::Timeout:            return "Timeout";
    case ErrorCode::Faulted:            return "Faulted";
    }
    return "Unknown";
}

inline constexpr ErrorCode errorCodeFromResult(ol_result r) noexcept {
    return static_cast<ErrorCode>(r);
}

class Result {
public:
    constexpr Result() noexcept : code_(OL_OK) {}
    constexpr explicit Result(ol_result r) noexcept : code_(r) {}

    [[nodiscard]] constexpr bool ok() const noexcept { return OL_SUCCEEDED(code_); }
    [[nodiscard]] constexpr explicit operator bool() const noexcept { return ok(); }
    [[nodiscard]] constexpr ol_result raw() const noexcept { return code_; }
    [[nodiscard]] constexpr ErrorCode error() const noexcept {
        assert(!ok());
        return errorCodeFromResult(code_);
    }

private:
    ol_result code_;
};

template <typename T>
class Expected {
public:
    constexpr Expected(T val) noexcept(std::is_nothrow_move_constructible_v<T>)
        : val_(std::move(val)), code_(OL_OK) {}

    constexpr Expected(ErrorCode ec) noexcept
        : code_(static_cast<ol_result>(ec)) {
        assert(OL_FAILED(code_));
    }

    static constexpr Expected fromResult(ol_result r, T val) noexcept(std::is_nothrow_move_constructible_v<T>) {
        if (OL_SUCCEEDED(r)) return Expected(std::move(val));
        return Expected(errorCodeFromResult(r));
    }

    [[nodiscard]] constexpr bool ok() const noexcept { return OL_SUCCEEDED(code_); }
    [[nodiscard]] constexpr explicit operator bool() const noexcept { return ok(); }

    [[nodiscard]] constexpr const T& value() const& noexcept { assert(ok()); return *val_; }
    [[nodiscard]] constexpr T& value() & noexcept { assert(ok()); return *val_; }
    [[nodiscard]] constexpr T&& value() && noexcept { assert(ok()); return std::move(*val_); }

    [[nodiscard]] constexpr T valueOr(T fallback) const& noexcept(std::is_nothrow_copy_constructible_v<T>) {
        return ok() ? *val_ : std::move(fallback);
    }

    [[nodiscard]] constexpr ErrorCode error() const noexcept {
        assert(!ok());
        return errorCodeFromResult(code_);
    }

    [[nodiscard]] constexpr ol_result raw() const noexcept { return code_; }

private:
    std::optional<T> val_;
    ol_result code_;
};

template <>
class Expected<void> {
public:
    constexpr Expected() noexcept : code_(OL_OK) {}
    constexpr Expected(ErrorCode ec) noexcept : code_(static_cast<ol_result>(ec)) {
        assert(OL_FAILED(code_));
    }
    static constexpr Expected fromResult(ol_result r) noexcept {
        Expected e;
        e.code_ = r;
        return e;
    }
    [[nodiscard]] constexpr bool ok() const noexcept { return OL_SUCCEEDED(code_); }
    [[nodiscard]] constexpr explicit operator bool() const noexcept { return ok(); }
    [[nodiscard]] constexpr ErrorCode error() const noexcept { assert(!ok()); return errorCodeFromResult(code_); }
    [[nodiscard]] constexpr ol_result raw() const noexcept { return code_; }

private:
    ol_result code_;
};

} // namespace openloader

#endif
