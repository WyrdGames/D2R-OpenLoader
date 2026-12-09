#pragma once

#include <openloader/frontend/common.h>

#include <D2RLPlugin/overlay.h>

#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace openloader::frontend {

struct OverlayVec2 {
	float x = 0.0f;
	float y = 0.0f;
};

// Values read at the start of an overlay frame: ImGui IO DisplaySize and
// DeltaTime, and ImGui::GetFontSize.
struct OverlayFrameInputs {
	float displayWidth  = 0.0f;
	float displayHeight = 0.0f;
	float deltaTime     = 0.0f;
	float fontSize      = 0.0f;
};

// Renderer side of the overlay. The reference loader draws through the game's
// Dear ImGui: a full-screen overlay window and its ImDrawList. Draw-list arguments are opaque ImDrawList pointers. Colors are
// packed ImU32 (ABGR, red in the low byte).
class OverlayGame {
public:
	virtual ~OverlayGame() = default;
	// False when there is no ImGui context; the frame is skipped.
	virtual bool ReadFrameInputs(OverlayFrameInputs& inputs) noexcept = 0;
	// SetNextWindowPos({0,0}), SetNextWindowSize(display), Begin(name, null, ...)
	// and GetWindowDrawList. Returns the draw list or null. When it
	// returns, EndOverlayWindow is always called.
	virtual void* BeginOverlayWindow(float width, float height) noexcept                                  = 0;
	virtual void  EndOverlayWindow() noexcept                                                             = 0;
	virtual void  AddLine(void* drawList, OverlayVec2 start, OverlayVec2 end, uint32_t color, float thickness) noexcept = 0;
	virtual void  AddRect(void* drawList, OverlayVec2 min, OverlayVec2 max, uint32_t color, float rounding,
	                      float thickness) noexcept                                                       = 0;
	virtual void  AddRectFilled(void* drawList, OverlayVec2 min, OverlayVec2 max, uint32_t color,
	                            float rounding) noexcept                                                  = 0;
	virtual void  AddText(void* drawList, float size, OverlayVec2 position, uint32_t color, const char* begin,
	                      const char* end) noexcept                                                       = 0;
	// ImGui::CalcTextSize at the current font size.
	virtual OverlayVec2 CalcTextSize(const char* begin, const char* end) noexcept                         = 0;
	virtual void  PushClipRect(void* drawList, OverlayVec2 min, OverlayVec2 max, bool intersect) noexcept = 0;
	virtual void  PopClipRect(void* drawList) noexcept                                                    = 0;
};

class OverlayProvider final : public ProviderBase {
public:
	explicit OverlayProvider(OverlayGame& game);
	~OverlayProvider() override;

	[[nodiscard]] D2RL::ServiceId Id() const noexcept override { return D2RL::ServiceId::Overlay; }
	[[nodiscard]] uint32_t        Version() const noexcept override { return D2RL::OverlayService::AbiVersion; }
	[[nodiscard]] const void*     Table() const noexcept override;
	// A service query sets the overlay-enabled flag that gates every frame.
	void OnQueried(const core::OwnerSnapshot& owner) noexcept override;

	bool PublishOwner(const core::OwnerKey& owner) noexcept override;
	void QuiesceOwner(const core::OwnerKey& owner) noexcept override;
	void FinalizeOwner(const core::OwnerKey& owner) noexcept override;

	// The overlay frame. Call on the render thread once per ImGui
	// frame. Does nothing until a plugin has queried the service.
	void RunFrame() noexcept;

	[[nodiscard]] bool   Enabled() const noexcept;
	[[nodiscard]] size_t RegistrationCount() const;

	// The service entry points.
	D2RL::Overlay::Result RegisterFrameCallback(const D2RL::PluginContext* context,
	                                            const D2RL::Overlay::CallbackRegistration* registration,
	                                            D2RL::Overlay::CallbackHandle* handle) noexcept;
	D2RL::Overlay::Result UnregisterFrameCallback(const D2RL::PluginContext* context,
	                                              D2RL::Overlay::CallbackHandle handle) noexcept;
	D2RL::Overlay::Result GetMetrics(const D2RL::PluginContext* context, D2RL::Overlay::Metrics* metrics) noexcept;
	D2RL::Overlay::Result DrawLine(const D2RL::PluginContext* context, const D2RL::Overlay::LineRequest* request) noexcept;
	D2RL::Overlay::Result DrawRectangle(const D2RL::PluginContext* context,
	                                    const D2RL::Overlay::RectangleRequest* request) noexcept;
	D2RL::Overlay::Result DrawFilledRectangle(const D2RL::PluginContext* context,
	                                          const D2RL::Overlay::FilledRectangleRequest* request) noexcept;
	D2RL::Overlay::Result DrawTextCommand(const D2RL::PluginContext* context, const D2RL::Overlay::TextRequest* request) noexcept;
	D2RL::Overlay::Result MeasureText(const D2RL::PluginContext* context, const D2RL::Overlay::MeasureTextRequest* request,
	                                  D2RL::Overlay::TextMetrics* metrics) noexcept;
	D2RL::Overlay::Result PushClip(const D2RL::PluginContext* context, const D2RL::Overlay::ClipRequest* request) noexcept;
	D2RL::Overlay::Result PopClip(const D2RL::PluginContext* context, D2RL::Overlay::CanvasHandle canvas) noexcept;

	// The provider the service table currently reaches, or null.
	[[nodiscard]] static OverlayProvider* Active() noexcept;

protected:
	void OnAttach() noexcept override;
	void OnDetach() noexcept override;

private:
	enum class RegistrationState : uint8_t { Staged = 0, Active = 1, Closing = 2 };

	struct Registration {
		core::OwnerKey                  owner;
		D2RL::Overlay::CallbackHandle   handle   = 0;
		int32_t                         priority = 0;
		uint64_t                        sequence = 0;
		D2RL::Overlay::FrameCallback    callback = nullptr;
		void*                           userData = nullptr;
		RegistrationState               state    = RegistrationState::Staged;
		uint32_t                        inFlight = 0;
		std::condition_variable         idle;
	};
	using RegistrationPtr = std::shared_ptr<Registration>;

	struct Canvas {
		bool                       active    = false;
		D2RL::Overlay::CanvasHandle handle   = 0;
		std::thread::id            threadId;
		const D2RL::PluginContext* context   = nullptr;
		void*                      drawList  = nullptr;
		uint32_t                   clipDepth = 0;
		float                      textSize  = 0.0f;
	};

	// The canvas check. Requires the canvas mutex.
	D2RL::Overlay::Result CheckCanvasLocked(const D2RL::PluginContext* context, D2RL::Overlay::CanvasHandle canvas) const;
	std::vector<RegistrationPtr> SnapshotLocked();
	void InvalidateSnapshotLocked() { snapshotValid_ = false; snapshot_.clear(); }
	void Dispatch(void* drawList, const D2RL::Overlay::Metrics& metrics, const std::vector<RegistrationPtr>& snapshot);

	OverlayGame& game_;
	bool         enabled_ = false;

	mutable std::mutex           registryMutex_;
	std::vector<RegistrationPtr> registrations_;
	std::vector<RegistrationPtr> snapshot_;
	bool                         snapshotValid_ = false;
	uint64_t                     nextHandle_    = 1;
	uint64_t                     nextSequence_  = 0;

	mutable std::mutex     metricsMutex_;
	bool                   metricsReady_ = false;
	D2RL::Overlay::Metrics metrics_ {};

	mutable std::mutex canvasMutex_;
	Canvas             canvas_;
	uint64_t           nextCanvas_ = 1;
};

}
