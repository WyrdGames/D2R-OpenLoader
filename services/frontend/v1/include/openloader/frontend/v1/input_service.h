#pragma once

/*
 * Open API v1 input service (OL_SERVICE_INPUT, id 202).
 *
 * Key hooks, pointer hooks and hotkeys, driven through ol_input_backend.
 * All functions are UI-thread only.
 */

#include <openloader/presentation.h>
#include <openloader/host/backend/input.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace openloader::frontend::v1 {

class InputService {
public:
    InputService();
    ~InputService();
    InputService(const InputService&) = delete;
    InputService& operator=(const InputService&) = delete;

    void SetBackend(const ol_input_backend* backend, void* userData);

    const ol_input_api* Table() const noexcept { return &table_; }

    void OnPluginUnload(ol_plugin plugin);

    uint32_t DispatchKey(const ol_key_event* event);
    uint32_t DispatchPointer(const ol_pointer_event* event);

    /* Runs the hotkey's callback (the backend's hotkey callback lands here).
     * Returns false when the handle is unknown. The callback runs with no
     * service lock held. */
    bool FireHotkey(ol_hotkey hotkey);

    ol_result AddKeyHook(ol_plugin self, int32_t priority,
                         ol_key_fn callback, void* userData,
                         ol_input_hook* outHook);
    ol_result AddPointerHook(ol_plugin self, int32_t priority,
                             ol_pointer_fn callback, void* userData,
                             ol_input_hook* outHook);
    ol_result RemoveHook(ol_plugin self, ol_input_hook hook);
    ol_result RegisterHotkey(ol_plugin self, const ol_hotkey_desc* desc,
                             ol_hotkey* outHotkey);
    ol_result UnregisterHotkey(ol_plugin self, ol_hotkey hotkey);
    ol_result GetHotkeyBinding(ol_plugin self, ol_hotkey hotkey,
                               uint32_t* outKey, uint32_t* outModifiers);
    ol_result IsKeyDown(ol_plugin self, uint32_t key, int32_t* outDown);
    ol_result GetPointer(ol_plugin self, int32_t* outX, int32_t* outY,
                         uint32_t* outButtons);

    size_t KeyHookCount() const;
    size_t PointerHookCount() const;
    size_t HotkeyCount() const;

private:
    enum class HookKind : uint8_t { Key, Pointer };

    struct HookRecord {
        uint64_t    handle = 0;
        uint64_t    plugin = 0;
        int32_t     priority = 0;
        HookKind    kind = HookKind::Key;
        ol_key_fn   keyCallback = nullptr;
        ol_pointer_fn pointerCallback = nullptr;
        void*       userData = nullptr;
    };

    /* Heap-stable callbackData handed to the backend's registerHotkey. */
    struct HotkeyThunk {
        InputService* service = nullptr;
        uint64_t      handle = 0;
    };

    static void OL_CALL HotkeyTrampoline(uint32_t hotkeyId,
                                         void* callbackData) OL_NOEXCEPT_TYPE;

    struct HotkeyRecord {
        uint64_t    handle = 0;
        uint64_t    plugin = 0;
        uint32_t    backendId = 0;
        std::string name;
        uint32_t    key = 0;
        uint32_t    modifiers = 0;
        ol_hotkey_fn callback = nullptr;
        void*       userData = nullptr;
        std::unique_ptr<HotkeyThunk> thunk;
    };

    HookRecord* FindHook(uint64_t handle);
    HotkeyRecord* FindHotkeyRecord(uint64_t handle);

    mutable std::mutex              mutex_;
    const ol_input_backend*         backend_ = nullptr;
    void*                           backendUserData_ = nullptr;
    std::vector<HookRecord>         hooks_;
    std::vector<HotkeyRecord>       hotkeys_;
    uint64_t                        nextHook_ = 1;
    uint64_t                        nextHotkey_ = 1;
    ol_input_api                    table_;
};

} // namespace openloader::frontend::v1
