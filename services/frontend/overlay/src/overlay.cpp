// OverlayService (id 20). Entry points forward to the implementations;
// the frame runs the registered callbacks in priority order.
#include <openloader/core/fault.h>
#include <openloader/frontend/overlay.h>

#include <excpt.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

namespace openloader::frontend {

namespace {

using D2RL::Overlay::CallbackHandle;
using D2RL::Overlay::CanvasHandle;
using Result = D2RL::Overlay::Result;

std::atomic<OverlayProvider*> g_active {nullptr};

// The registration whose callback the current thread is running 
// in the reference core). Unregistering it from inside its own callback does not
// wait for the callback to return.
thread_local const void* t_runningRegistration = nullptr;

uint32_t Bits(float value) noexcept {
	return std::bit_cast<uint32_t>(value);
}

// Not infinite and not NaN: (bits * 2) <.
bool Finite(float value) noexcept {
	return static_cast<uint32_t>(Bits(value) * 2U) < 0xff000000U;
}

// A color channel: not NaN and within [0, 1]. Negative zero passes.
bool UnitChannel(float value) noexcept {
	return !std::isnan(value) && value >= 0.0f && value <= 1.0f;
}

// Finite and greater than zero (thickness, default text size).
bool PositiveFinite(float value) noexcept {
	return Finite(value) && value > 0.0f;
}

// Finite and not negative; negative zero passes (rounding, text size).
bool NonNegativeFinite(float value) noexcept {
	return Finite(value) && (value > 0.0f || (Bits(value) & 0x7fffffffU) == 0);
}

bool ValidColor(const D2RL::Overlay::Color& color) noexcept {
	return UnitChannel(color.red) && UnitChannel(color.green) && UnitChannel(color.blue) && UnitChannel(color.alpha);
}

bool FinitePoint(const D2RL::Overlay::Point& point) noexcept {
	return Finite(point.x) && Finite(point.y);
}

// Finite edges with left <= right and top <= bottom.
bool OrderedRect(const D2RL::Overlay::Rect& rect) noexcept {
	return Finite(rect.left) && Finite(rect.top) && Finite(rect.right) && Finite(rect.bottom) && rect.left <= rect.right &&
	       rect.top <= rect.bottom;
}

// Lroundf(channel * 255) packed as ImU32, red in the low byte.
uint32_t PackColor(const D2RL::Overlay::Color& color) noexcept {
	const auto channel = [](float value) { return static_cast<uint32_t>(std::lroundf(value * 255.0f)); };
	return channel(color.alpha) << 24 | channel(color.blue) << 16 | channel(color.green) << 8 | channel(color.red);
}

OverlayVec2 Vec(float x, float y) noexcept {
	return OverlayVec2 {x, y};
}

// The reference dispatcher calls the callback inside an SEH frame.
// No C++ objects live in this frame.
bool InvokeFrameCallback(D2RL::Overlay::FrameCallback callback, const D2RL::PluginContext* context,
                         const D2RL::Overlay::Frame* frame, void* userData, api::FaultCapture* fault) noexcept {
	__try {
		callback(context, frame, userData);
		return true;
	} __except (core::CaptureFault(GetExceptionInformation(), fault)) {
		return false;
	}
}

// Text is copied before the owner use is taken ( for measureText).
// Null text with a non-zero length is InvalidArgument; more than MaxTextBytes
// is LimitExceeded.
Result CopyText(const char* text, uint32_t length, std::string& out) {
	if (text == nullptr && length != 0) {
		return Result::InvalidArgument;
	}
	if (length > D2RL::Overlay::MaxTextBytes) {
		return Result::LimitExceeded;
	}
	out.assign(text != nullptr ? text : "", length);
	return Result::Success;
}

// The clip stack a callback may push ( < 0x40).
constexpr uint32_t MaxClipDepth = 64;
// textSize upper bound in drawText and measureText.
constexpr float MaxTextSize = 512.0f;

#define OVERLAY_PROVIDER_OR_UNAVAILABLE(name)          \
	OverlayProvider* name = OverlayProvider::Active(); \
	if (name == nullptr) {                             \
		return Result::Unavailable;                    \
	}

Result __cdecl ApiRegisterFrameCallback(const D2RL::PluginContext* context,
                                        const D2RL::Overlay::CallbackRegistration* registration,
                                        CallbackHandle* handle) noexcept {
	OVERLAY_PROVIDER_OR_UNAVAILABLE(provider);
	return provider->RegisterFrameCallback(context, registration, handle);
}

Result __cdecl ApiUnregisterFrameCallback(const D2RL::PluginContext* context, CallbackHandle handle) noexcept {
	OVERLAY_PROVIDER_OR_UNAVAILABLE(provider);
	return provider->UnregisterFrameCallback(context, handle);
}

Result __cdecl ApiGetMetrics(const D2RL::PluginContext* context, D2RL::Overlay::Metrics* metrics) noexcept {
	OVERLAY_PROVIDER_OR_UNAVAILABLE(provider);
	return provider->GetMetrics(context, metrics);
}

Result __cdecl ApiDrawLine(const D2RL::PluginContext* context, const D2RL::Overlay::LineRequest* request) noexcept {
	OVERLAY_PROVIDER_OR_UNAVAILABLE(provider);
	return provider->DrawLine(context, request);
}

Result __cdecl ApiDrawRectangle(const D2RL::PluginContext* context, const D2RL::Overlay::RectangleRequest* request) noexcept {
	OVERLAY_PROVIDER_OR_UNAVAILABLE(provider);
	return provider->DrawRectangle(context, request);
}

Result __cdecl ApiDrawFilledRectangle(const D2RL::PluginContext*                    context,
                                      const D2RL::Overlay::FilledRectangleRequest* request) noexcept {
	OVERLAY_PROVIDER_OR_UNAVAILABLE(provider);
	return provider->DrawFilledRectangle(context, request);
}

Result __cdecl ApiDrawText(const D2RL::PluginContext* context, const D2RL::Overlay::TextRequest* request) noexcept {
	OVERLAY_PROVIDER_OR_UNAVAILABLE(provider);
	return provider->DrawTextCommand(context, request);
}

Result __cdecl ApiMeasureText(const D2RL::PluginContext* context, const D2RL::Overlay::MeasureTextRequest* request,
                              D2RL::Overlay::TextMetrics* metrics) noexcept {
	OVERLAY_PROVIDER_OR_UNAVAILABLE(provider);
	return provider->MeasureText(context, request, metrics);
}

Result __cdecl ApiPushClip(const D2RL::PluginContext* context, const D2RL::Overlay::ClipRequest* request) noexcept {
	OVERLAY_PROVIDER_OR_UNAVAILABLE(provider);
	return provider->PushClip(context, request);
}

Result __cdecl ApiPopClip(const D2RL::PluginContext* context, CanvasHandle canvas) noexcept {
	OVERLAY_PROVIDER_OR_UNAVAILABLE(provider);
	return provider->PopClip(context, canvas);
}

#undef OVERLAY_PROVIDER_OR_UNAVAILABLE

// The Overlay service table.
const D2RL::OverlayService ServiceTable {
	.serviceSize             = D2RL::OverlayServiceSize,
	.serviceVersion          = D2RL::OverlayService::AbiVersion,
	.registerFrameCallback   = ApiRegisterFrameCallback,
	.unregisterFrameCallback = ApiUnregisterFrameCallback,
	.getMetrics              = ApiGetMetrics,
	.drawLine                = ApiDrawLine,
	.drawRectangle           = ApiDrawRectangle,
	.drawFilledRectangle     = ApiDrawFilledRectangle,
	.drawText                = ApiDrawText,
	.measureText             = ApiMeasureText,
	.pushClip                = ApiPushClip,
	.popClip                 = ApiPopClip,
};

static_assert(sizeof(D2RL::OverlayService) == 0x58);

}

OverlayProvider::OverlayProvider(OverlayGame& game) : game_(game) {}

OverlayProvider::~OverlayProvider() {
	Detach();
}

const void* OverlayProvider::Table() const noexcept {
	return &ServiceTable;
}

OverlayProvider* OverlayProvider::Active() noexcept {
	return g_active.load(std::memory_order_acquire);
}

void OverlayProvider::OnAttach() noexcept {
	g_active.store(this, std::memory_order_release);
}

void OverlayProvider::OnDetach() noexcept {
	OverlayProvider* expected = this;
	g_active.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
}

void OverlayProvider::OnQueried(const core::OwnerSnapshot& owner) noexcept {
	(void)owner;
	std::lock_guard lock(metricsMutex_);
	enabled_ = true;
}

bool OverlayProvider::Enabled() const noexcept {
	std::lock_guard lock(metricsMutex_);
	return enabled_;
}

size_t OverlayProvider::RegistrationCount() const {
	std::lock_guard lock(registryMutex_);
	return registrations_.size();
}

// PublishOwnerOverlayRegistrations: the owner's staged
// registrations become active.
bool OverlayProvider::PublishOwner(const core::OwnerKey& owner) noexcept {
	std::lock_guard lock(registryMutex_);
	bool changed = false;
	for (const auto& registration : registrations_) {
		if (registration->owner == owner && registration->state == RegistrationState::Staged) {
			registration->state = RegistrationState::Active;
			changed             = true;
		}
	}
	if (changed) {
		InvalidateSnapshotLocked();
	}
	return true;
}

// QuiesceOwnerOverlayRegistrations: every registration of the
// owner stops running. Callbacks already running are not waited for.
void OverlayProvider::QuiesceOwner(const core::OwnerKey& owner) noexcept {
	std::lock_guard lock(registryMutex_);
	bool wasActive = false;
	for (const auto& registration : registrations_) {
		if (registration->owner == owner) {
			wasActive           = wasActive || registration->state == RegistrationState::Active;
			registration->state = RegistrationState::Closing;
		}
	}
	if (wasActive) {
		InvalidateSnapshotLocked();
	}
}

// FinalizeOwnerOverlayRegistrations: erases the owner's records.
void OverlayProvider::FinalizeOwner(const core::OwnerKey& owner) noexcept {
	std::lock_guard lock(registryMutex_);
	const size_t before = registrations_.size();
	std::erase_if(registrations_, [&](const RegistrationPtr& registration) {
		if (registration->owner == owner) {
			registration->state = RegistrationState::Closing;
			return true;
		}
		return false;
	});
	if (registrations_.size() != before) {
		InvalidateSnapshotLocked();
	}
}

Result OverlayProvider::RegisterFrameCallback(const D2RL::PluginContext*                 context,
                                              const D2RL::Overlay::CallbackRegistration* registration,
                                              CallbackHandle*                            handle) noexcept {
	if (context == nullptr || registration == nullptr || handle == nullptr) {
		return Result::InvalidArgument;
	}
	*handle = D2RL::Overlay::InvalidCallbackHandle;
	if (registration->structSize < D2RL::Overlay::CallbackRegistrationSize) {
		return Result::InvalidArgument;
	}
	if (registration->flags != 0 || registration->phase != D2RL::Overlay::Phase::AfterGameUi) {
		return Result::Unsupported;
	}
	if (registration->callback == nullptr) {
		return Result::InvalidArgument;
	}
	try {
		core::OwnerUse use = AcquireOwner(context, core::AcquirePolicy::Active);
		if (!use) {
			return Result::OwnerInactive;
		}
		// Frame callbacks are registered while the plugin loads.
		if (use.Snapshot().state != core::OwnerState::Loading) {
			return Result::Busy;
		}
		std::lock_guard lock(registryMutex_);
		auto record      = std::make_shared<Registration>();
		record->owner    = use.Snapshot().key;
		record->handle   = nextHandle_ == 0 ? 1 : nextHandle_;
		nextHandle_      = record->handle + 1;
		record->priority = registration->priority;
		record->sequence = nextSequence_++;
		record->callback = registration->callback;
		record->userData = registration->userData;
		registrations_.push_back(record);
		*handle = record->handle;
		return Result::Success;
	} catch (...) {
		*handle = D2RL::Overlay::InvalidCallbackHandle;
		return Result::Unavailable;
	}
}

Result OverlayProvider::UnregisterFrameCallback(const D2RL::PluginContext* context, CallbackHandle handle) noexcept {
	if (context == nullptr || handle == D2RL::Overlay::InvalidCallbackHandle) {
		return Result::InvalidArgument;
	}
	try {
		core::OwnerUse use = AcquireOwner(context, core::AcquirePolicy::IncludeTeardown);
		if (!use) {
			return Result::OwnerInactive;
		}
		std::unique_lock lock(registryMutex_);
		const auto found = std::find_if(registrations_.begin(), registrations_.end(),
		                                [&](const RegistrationPtr& registration) { return registration->handle == handle; });
		if (found == registrations_.end()) {
			return Result::NotFound;
		}
		if (!((*found)->owner == use.Snapshot().key)) {
			return Result::OwnerMismatch;
		}
		RegistrationPtr record = *found;
		registrations_.erase(found);
		record->state = RegistrationState::Closing;
		InvalidateSnapshotLocked();
		if (t_runningRegistration != record.get()) {
			record->idle.wait(lock, [&] { return record->inFlight == 0; });
		}
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

Result OverlayProvider::GetMetrics(const D2RL::PluginContext* context, D2RL::Overlay::Metrics* metrics) noexcept {
	if (context == nullptr || metrics == nullptr || metrics->structSize < D2RL::Overlay::MetricsSize) {
		return Result::InvalidArgument;
	}
	if (metrics->flags != 0) {
		return Result::Unsupported;
	}
	try {
		core::OwnerUse use = AcquireOwner(context, core::AcquirePolicy::Active);
		if (!use) {
			return Result::OwnerInactive;
		}
		std::unique_lock lock(metricsMutex_);
		if (!metricsReady_) {
			return Result::NotReady;
		}
		const D2RL::Overlay::Metrics copy = metrics_;
		lock.unlock();
		*metrics = copy;
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

Result OverlayProvider::CheckCanvasLocked(const D2RL::PluginContext* context, CanvasHandle canvas) const {
	if (canvas == D2RL::Overlay::InvalidCanvasHandle) {
		return Result::InvalidArgument;
	}
	if (!canvas_.active || canvas != canvas_.handle) {
		return Result::StaleCanvas;
	}
	if (std::this_thread::get_id() != canvas_.threadId) {
		return Result::WrongThread;
	}
	if (context != canvas_.context) {
		return Result::OwnerMismatch;
	}
	if (canvas_.drawList == nullptr) {
		return Result::NotReady;
	}
	return Result::Success;
}

Result OverlayProvider::DrawLine(const D2RL::PluginContext* context, const D2RL::Overlay::LineRequest* request) noexcept {
	if (context == nullptr || request == nullptr || request->structSize < D2RL::Overlay::LineRequestSize) {
		return Result::InvalidArgument;
	}
	const D2RL::Overlay::LineRequest line = *request;
	if (line.flags != 0) {
		return Result::Unsupported;
	}
	if (!FinitePoint(line.start) || !FinitePoint(line.end) || !ValidColor(line.color) || !PositiveFinite(line.thickness) ||
	    line.reserved != 0) {
		return Result::InvalidArgument;
	}
	core::OwnerUse use = AcquireOwner(context, core::AcquirePolicy::Active);
	if (!use) {
		return Result::OwnerInactive;
	}
	std::lock_guard lock(canvasMutex_);
	const Result result = CheckCanvasLocked(context, line.canvas);
	if (result == Result::Success) {
		game_.AddLine(canvas_.drawList, Vec(line.start.x, line.start.y), Vec(line.end.x, line.end.y), PackColor(line.color),
		              line.thickness);
	}
	return result;
}

Result OverlayProvider::DrawRectangle(const D2RL::PluginContext* context,
                                      const D2RL::Overlay::RectangleRequest* request) noexcept {
	if (context == nullptr || request == nullptr || request->structSize < D2RL::Overlay::RectangleRequestSize) {
		return Result::InvalidArgument;
	}
	const D2RL::Overlay::RectangleRequest rect = *request;
	if (rect.flags != 0) {
		return Result::Unsupported;
	}
	if (!OrderedRect(rect.rect) || !ValidColor(rect.color) || !NonNegativeFinite(rect.rounding) ||
	    !PositiveFinite(rect.thickness)) {
		return Result::InvalidArgument;
	}
	core::OwnerUse use = AcquireOwner(context, core::AcquirePolicy::Active);
	if (!use) {
		return Result::OwnerInactive;
	}
	std::lock_guard lock(canvasMutex_);
	const Result result = CheckCanvasLocked(context, rect.canvas);
	if (result == Result::Success) {
		game_.AddRect(canvas_.drawList, Vec(rect.rect.left, rect.rect.top), Vec(rect.rect.right, rect.rect.bottom),
		              PackColor(rect.color), rect.rounding, rect.thickness);
	}
	return result;
}

Result OverlayProvider::DrawFilledRectangle(const D2RL::PluginContext*                    context,
                                            const D2RL::Overlay::FilledRectangleRequest* request) noexcept {
	if (context == nullptr || request == nullptr || request->structSize < D2RL::Overlay::FilledRectangleRequestSize) {
		return Result::InvalidArgument;
	}
	const D2RL::Overlay::FilledRectangleRequest rect = *request;
	if (rect.flags != 0) {
		return Result::Unsupported;
	}
	if (!OrderedRect(rect.rect) || !ValidColor(rect.color) || !NonNegativeFinite(rect.rounding) || rect.reserved != 0) {
		return Result::InvalidArgument;
	}
	core::OwnerUse use = AcquireOwner(context, core::AcquirePolicy::Active);
	if (!use) {
		return Result::OwnerInactive;
	}
	std::lock_guard lock(canvasMutex_);
	const Result result = CheckCanvasLocked(context, rect.canvas);
	if (result == Result::Success) {
		game_.AddRectFilled(canvas_.drawList, Vec(rect.rect.left, rect.rect.top), Vec(rect.rect.right, rect.rect.bottom),
		                    PackColor(rect.color), rect.rounding);
	}
	return result;
}

Result OverlayProvider::DrawTextCommand(const D2RL::PluginContext* context, const D2RL::Overlay::TextRequest* request) noexcept {
	if (context == nullptr || request == nullptr || request->structSize < D2RL::Overlay::TextRequestSize) {
		return Result::InvalidArgument;
	}
	const D2RL::Overlay::TextRequest text = *request;
	if (text.flags != 0) {
		return Result::Unsupported;
	}
	if (!FinitePoint(text.position) || !ValidColor(text.color) || text.reserved != 0 || text.reserved2 != 0) {
		return Result::InvalidArgument;
	}
	try {
		std::string copy;
		if (const Result copied = CopyText(text.text, text.textLength, copy); copied != Result::Success) {
			return copied;
		}
		core::OwnerUse use = AcquireOwner(context, core::AcquirePolicy::Active);
		if (!use) {
			return Result::OwnerInactive;
		}
		std::lock_guard lock(canvasMutex_);
		const Result result = CheckCanvasLocked(context, text.canvas);
		if (result != Result::Success) {
			return result;
		}
		// textSize is checked after the canvas, against [0, 512]; the frame's
		// default size must be positive.
		if (!NonNegativeFinite(text.textSize) || text.textSize > MaxTextSize || !PositiveFinite(canvas_.textSize)) {
			return Result::InvalidArgument;
		}
		if (!copy.empty()) {
			const float size = text.textSize == 0.0f ? canvas_.textSize : text.textSize;
			game_.AddText(canvas_.drawList, size, Vec(text.position.x, text.position.y), PackColor(text.color), copy.data(),
			              copy.data() + copy.size());
		}
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

Result OverlayProvider::MeasureText(const D2RL::PluginContext* context, const D2RL::Overlay::MeasureTextRequest* request,
                                    D2RL::Overlay::TextMetrics* metrics) noexcept {
	if (context == nullptr || metrics == nullptr || metrics->structSize < D2RL::Overlay::TextMetricsSize) {
		return Result::InvalidArgument;
	}
	if (metrics->flags != 0) {
		return Result::Unsupported;
	}
	if (request == nullptr || request->structSize < D2RL::Overlay::MeasureTextRequestSize) {
		return Result::InvalidArgument;
	}
	const D2RL::Overlay::MeasureTextRequest measure = *request;
	if (measure.flags != 0) {
		return Result::Unsupported;
	}
	if (measure.reserved != 0 || measure.reserved2 != 0) {
		return Result::InvalidArgument;
	}
	try {
		std::string copy;
		if (const Result copied = CopyText(measure.text, measure.textLength, copy); copied != Result::Success) {
			return copied;
		}
		core::OwnerUse use = AcquireOwner(context, core::AcquirePolicy::Active);
		if (!use) {
			return Result::OwnerInactive;
		}
		std::lock_guard lock(canvasMutex_);
		const Result result = CheckCanvasLocked(context, measure.canvas);
		if (result != Result::Success) {
			return result;
		}
		const float defaultSize = canvas_.textSize;
		if (!NonNegativeFinite(measure.textSize) || measure.textSize > MaxTextSize || !PositiveFinite(defaultSize)) {
			return Result::InvalidArgument;
		}
		// CalcTextSize measures at the current font size; the result is scaled
		// to the requested size.
		const OverlayVec2 size  = game_.CalcTextSize(copy.data(), copy.data() + copy.size());
		const float       scale = (measure.textSize == 0.0f ? defaultSize : measure.textSize) / defaultSize;
		metrics->structSize     = D2RL::Overlay::TextMetricsSize;
		metrics->flags          = 0;
		metrics->width          = scale * size.x;
		metrics->height         = scale * size.y;
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

Result OverlayProvider::PushClip(const D2RL::PluginContext* context, const D2RL::Overlay::ClipRequest* request) noexcept {
	if (context == nullptr || request == nullptr || request->structSize < D2RL::Overlay::ClipRequestSize) {
		return Result::InvalidArgument;
	}
	const D2RL::Overlay::ClipRequest clip = *request;
	if (clip.flags != 0) {
		return Result::Unsupported;
	}
	if (!OrderedRect(clip.rect)) {
		return Result::InvalidArgument;
	}
	core::OwnerUse use = AcquireOwner(context, core::AcquirePolicy::Active);
	if (!use) {
		return Result::OwnerInactive;
	}
	std::lock_guard lock(canvasMutex_);
	const Result result = CheckCanvasLocked(context, clip.canvas);
	if (result != Result::Success) {
		return result;
	}
	if (canvas_.clipDepth >= MaxClipDepth) {
		return Result::LimitExceeded;
	}
	++canvas_.clipDepth;
	game_.PushClipRect(canvas_.drawList, Vec(clip.rect.left, clip.rect.top), Vec(clip.rect.right, clip.rect.bottom), true);
	return Result::Success;
}

Result OverlayProvider::PopClip(const D2RL::PluginContext* context, CanvasHandle canvas) noexcept {
	if (context == nullptr || canvas == D2RL::Overlay::InvalidCanvasHandle) {
		return Result::InvalidArgument;
	}
	core::OwnerUse use = AcquireOwner(context, core::AcquirePolicy::Active);
	if (!use) {
		return Result::OwnerInactive;
	}
	std::lock_guard lock(canvasMutex_);
	const Result result = CheckCanvasLocked(context, canvas);
	if (result != Result::Success) {
		return result;
	}
	if (canvas_.clipDepth == 0) {
		return Result::InvalidArgument;
	}
	--canvas_.clipDepth;
	game_.PopClipRect(canvas_.drawList);
	return Result::Success;
}

// Active registrations with a callback, highest priority first,
// then registration order. Cached until the registry changes.
std::vector<OverlayProvider::RegistrationPtr> OverlayProvider::SnapshotLocked() {
	if (!snapshotValid_) {
		snapshot_.clear();
		for (const auto& registration : registrations_) {
			if (registration->state == RegistrationState::Active && registration->callback != nullptr) {
				snapshot_.push_back(registration);
			}
		}
		std::stable_sort(snapshot_.begin(), snapshot_.end(), [](const RegistrationPtr& lhs, const RegistrationPtr& rhs) {
			if (lhs->priority != rhs->priority) {
				return lhs->priority > rhs->priority;
			}
			return lhs->sequence < rhs->sequence;
		});
		snapshotValid_ = true;
	}
	return snapshot_;
}

void OverlayProvider::RunFrame() noexcept {
	try {
		if (!Enabled()) {
			return;
		}
		OverlayFrameInputs inputs;
		if (!game_.ReadFrameInputs(inputs)) {
			return;
		}
		const bool displayValid = Finite(inputs.displayWidth) && Finite(inputs.displayHeight) && inputs.displayWidth > 0.0f &&
		                          inputs.displayHeight > 0.0f;
		if (!displayValid || !NonNegativeFinite(inputs.deltaTime) || !PositiveFinite(inputs.fontSize)) {
			return;
		}
		D2RL::Overlay::Metrics frame {};
		{
			std::lock_guard lock(metricsMutex_);
			// The frame number skips zero when it wraps.
			metrics_.frameNumber      = metrics_.frameNumber + 1 + (metrics_.frameNumber == UINT64_MAX ? 1 : 0);
			metrics_.structSize       = D2RL::Overlay::MetricsSize;
			metrics_.flags            = 0;
			metrics_.screenWidth      = inputs.displayWidth;
			metrics_.screenHeight     = inputs.displayHeight;
			metrics_.deltaTimeSeconds = inputs.deltaTime;
			metrics_.defaultTextSize  = inputs.fontSize;
			metricsReady_             = true;
			frame                     = metrics_;
		}
		std::vector<RegistrationPtr> snapshot;
		{
			std::lock_guard lock(registryMutex_);
			snapshot = SnapshotLocked();
		}
		if (snapshot.empty()) {
			return;
		}
		void* drawList = game_.BeginOverlayWindow(inputs.displayWidth, inputs.displayHeight);
		if (drawList != nullptr) {
			game_.PushClipRect(drawList, Vec(0.0f, 0.0f), Vec(inputs.displayWidth, inputs.displayHeight), false);
			Dispatch(drawList, frame, snapshot);
			game_.PopClipRect(drawList);
		}
		game_.EndOverlayWindow();
	} catch (...) {
		Log(core::LogLevel::Error, "Plugin overlay rendering failed with an unexpected exception.");
	}
}

void OverlayProvider::Dispatch(void* drawList, const D2RL::Overlay::Metrics& metrics,
                               const std::vector<RegistrationPtr>& snapshot) {
	core::Core* core = AttachedCore();
	if (core == nullptr) {
		return;
	}
	for (const RegistrationPtr& registration : snapshot) {
		core::OwnerUse use = core->Owners().AcquirePublished(registration->owner.context);
		if (!use || !(use.Snapshot().key == registration->owner)) {
			continue;
		}
		{
			std::lock_guard lock(registryMutex_);
			if (registration->state != RegistrationState::Active) {
				continue;
			}
			++registration->inFlight;
		}
		const D2RL::PluginContext* context = registration->owner.context;
		D2RL::Overlay::Frame       frame {};
		{
			std::lock_guard lock(canvasMutex_);
			const CanvasHandle canvas = nextCanvas_ == 0 ? 1 : nextCanvas_;
			nextCanvas_               = canvas + 1;
			canvas_.active            = true;
			canvas_.handle            = canvas;
			canvas_.threadId          = std::this_thread::get_id();
			canvas_.context           = context;
			canvas_.drawList          = drawList;
			canvas_.clipDepth         = 0;
			canvas_.textSize          = metrics.defaultTextSize;
			frame.structSize          = D2RL::Overlay::FrameSize;
			frame.flags               = 0;
			frame.canvas              = canvas;
			frame.frameNumber         = metrics.frameNumber;
			frame.screenWidth         = metrics.screenWidth;
			frame.screenHeight        = metrics.screenHeight;
			frame.deltaTimeSeconds    = metrics.deltaTimeSeconds;
			frame.defaultTextSize     = metrics.defaultTextSize;
		}
		const void* previous  = t_runningRegistration;
		t_runningRegistration = registration.get();
		api::FaultCapture fault;
		const bool completed  = InvokeFrameCallback(registration->callback, context, &frame, registration->userData, &fault);
		t_runningRegistration = previous;
		{
			// Restore the clips the callback left pushed.
			std::lock_guard lock(canvasMutex_);
			const uint32_t leftover = canvas_.clipDepth;
			canvas_                 = Canvas {};
			for (uint32_t i = 0; i < leftover; ++i) {
				game_.PopClipRect(drawList);
			}
		}
		if (!completed) {
			const char* id = context != nullptr && context->pluginId != nullptr ? context->pluginId : "unknown";
			char        line[256] {};
			std::snprintf(line, sizeof(line), "Plugin '%s' overlay callback raised a structured exception.", id);
			Log(core::LogLevel::Error, line);
			// ReportPluginRuntimeFault(context, "Plugin callback failed", ...)
			core->HandleRuntimeFault(context, "An overlay callback raised a structured exception.", &fault);
		}
		{
			std::lock_guard lock(registryMutex_);
			if (registration->inFlight != 0) {
				--registration->inFlight;
			}
		}
		registration->idle.notify_all();
	}
}

}
