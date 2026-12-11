#include <openloader/core/service_family.h>

#include "overlay_game.h"

#include <openloader/core/core_event_hub.h>
#include <openloader/core/game_symbols.h>
#include <openloader/core/host_session.h>

#include <string>
#include <utility>

namespace openloader::core {

namespace {

class OverlayFamily final : public ServiceFamily, public internal::GameEventSink {
public:
	OverlayFamily(ServiceTables& tables, CoreEventHub& events, std::unique_ptr<frontend::OverlayGame> game)
		: tables_(tables), events_(events), game_(std::move(game)), provider_(*game_) {}

	~OverlayFamily() override {
		events_.Unsubscribe(*this);
		tables_.Disable(D2RL::ServiceId::Overlay);
	}

	bool Start(Core& core) {
		return provider_.AttachTo(core) && events_.Subscribe(*this) && tables_.Enable(provider_);
	}

	void onOverlayFrame() noexcept override { provider_.RunFrame(); }

private:
	ServiceTables&                         tables_;
	CoreEventHub&                          events_;
	std::unique_ptr<frontend::OverlayGame> game_;
	frontend::OverlayProvider              provider_;
};

}

std::unique_ptr<ServiceFamily> CreateOverlayFamily(ServiceFamilyContext& context) {
	if (context.symbols == nullptr || context.events == nullptr) {
		return nullptr;
	}
	const char* missing = nullptr;
	auto        game    = CreateOverlayGame(*context.symbols, missing);
	if (game == nullptr) {
		context.log.Write(LogLevel::Warn, std::string("Overlay service not enabled: game symbol ") + missing + " is not bound.");
		return nullptr;
	}
	auto family = std::make_unique<OverlayFamily>(context.tables, *context.events, std::move(game));
	if (!family->Start(context.core)) {
		context.log.Write(LogLevel::Error, "Overlay service could not be registered.");
		return nullptr;
	}
	return family;
}

}
