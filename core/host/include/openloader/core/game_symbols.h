#pragma once

#include <openloader_internal/registry.h>

#include <cstdint>
#include <optional>
#include <type_traits>

namespace openloader::core {

// Name-bound game symbols from the host's binding table; a name it does not bind is empty or null.
struct GameSymbols {
	explicit GameSymbols(internal::HostServices& host) noexcept : host_(host) {}

	template <class F>
	[[nodiscard]] F Fn(const char* name) const noexcept {
		static_assert(std::is_pointer_v<F> && std::is_function_v<std::remove_pointer_t<F>>, "Fn takes a function pointer type");
		return reinterpret_cast<F>(static_cast<uintptr_t>(Find(name, OL_SYM_FN).value_or(0)));
	}

	[[nodiscard]] void* Var(const char* name) const noexcept {
		return reinterpret_cast<void*>(static_cast<uintptr_t>(Find(name, OL_SYM_VAR).value_or(0)));
	}

	[[nodiscard]] std::optional<uintptr_t> Field(const char* name) const noexcept {
		const std::optional<uint64_t> value = Find(name, OL_SYM_FIELD);
		return value ? std::optional<uintptr_t>(static_cast<uintptr_t>(*value)) : std::nullopt;
	}

	[[nodiscard]] std::optional<uint64_t> Const(const char* name) const noexcept { return Find(name, OL_SYM_CONST); }

private:
	[[nodiscard]] std::optional<uint64_t> Find(const char* name, ol_symbol_kind_t kind) const noexcept {
		uint64_t value = 0;
		if (host_.resolveGameSymbol(name, kind, &value) != OL_SYM_OK) {
			return std::nullopt;
		}
		return value;
	}

	internal::HostServices& host_;
};

}
