#pragma once

#include <openloader/core/game_symbols.h>
#include <openloader/frontend/panel.h>
#include <openloader/frontend/widget.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace openloader::runtime {
class ResourceServiceProvider;
}

namespace openloader::core {

// The thread the Widget service accepts calls on: captured by the first overlay frame that runs with a root UI.
class UiThreadMark {
public:
	void Capture() noexcept;
	[[nodiscard]] bool IsCurrent() const noexcept;

private:
	std::atomic<uint32_t> thread_ {0};
};

// A UI message the game dispatched, decoded through bound message fields.
struct UiMessage {
	std::string                target;
	std::string                command;
	std::optional<std::string> text;
};

using UiMessageNeedTextFn = bool (*)(std::string_view target, std::string_view command) noexcept;

class UiMessageReader {
public:
	virtual ~UiMessageReader() = default;
	// False when the message does not carry well-formed names or native reads fault.
	[[nodiscard]] virtual bool Read(void* nativeMessage, UiMessage& message,
	                                UiMessageNeedTextFn needText = nullptr) noexcept = 0;
};

// Builds, posts, and releases native UI messages through bound game symbols.
class UiMessageSender {
public:
	[[nodiscard]] static UiMessageSender TryBind(const GameSymbols& symbols) noexcept;
	[[nodiscard]] static UiMessageSender TryBind(const GameSymbols& symbols, const char*& missing) noexcept;
	[[nodiscard]] bool IsBound() const noexcept;
	bool Send(const char* target, const char* command, const char* text) const noexcept;

private:
	using MakeKeyFn     = void (*)(void* key, const char* text);
	using MakeMessageFn = void (*)(void* message, void* target, void* command);
	using SetTextFn     = void (*)(void* message, const char* text);
	using PostFn        = void (*)(void* message);
	using ReleaseFn     = void (*)(void* zero, uintptr_t field);

	MakeKeyFn     makeKey_      = nullptr;
	MakeMessageFn make_         = nullptr;
	SetTextFn     setText_      = nullptr;
	PostFn        post_         = nullptr;
	ReleaseFn     release_      = nullptr;
	size_t        messageSize_  = 0;
	size_t        keySize_      = 0;
	size_t        releaseField_ = 0;
};

// The root UI exists: the Widget service's capture condition.
class RootUi {
public:
	virtual ~RootUi() = default;
	[[nodiscard]] virtual bool Present() noexcept = 0;
};

// Each Create* resolves every symbol its service needs by name. On failure it returns null and sets missing
// to the first symbol the host did not bind.
struct PanelBackend {
	std::unique_ptr<frontend::PanelGame> game;
	std::unique_ptr<UiMessageReader>     messages;
};
[[nodiscard]] PanelBackend CreatePanelBackend(const GameSymbols& symbols, std::string& missing,
                                              runtime::ResourceServiceProvider* resources = nullptr);

struct WidgetBackend {
	std::unique_ptr<frontend::WidgetGame> game;
	std::unique_ptr<RootUi>               root;
};
[[nodiscard]] WidgetBackend CreateWidgetBackend(const GameSymbols& symbols, const UiThreadMark& thread, std::string& missing);

}
