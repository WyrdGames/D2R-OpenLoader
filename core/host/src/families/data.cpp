#include "data_family.h"

#include <openloader/core/core.h>
#include <openloader/core/host_session.h>
#include <openloader/core/service_family.h>
#include <openloader/gamedata/gamedata.h>
#include <openloader/runtime/runtime_services.h>

#include <openloader_internal/plugin_host.h>

#include <mutex>

namespace openloader::core {

namespace {

class DataFamily final : public ServiceFamily, private internal::LifecycleSink {
public:
	DataFamily(ServiceFamilyContext& context, runtime::RuntimeServices& services)
		: tables_(context.tables),
		  hub_(context.lifecycleHub),
		  lifecycle_(services.lifecycle),
		  runtime_(CreateGameRuntime(context.threads, services.lifecycle)),
		  customTableGame_(CreateCustomTableGame(services.resource)) {}

	~DataFamily() override {
		hub_.removeSink(*this);
		tables_.Disable(D2RL::ServiceId::CustomTable);
	}

	[[nodiscard]] gamedata::GameRuntime& Runtime() noexcept { return *runtime_; }

	void ServeCustomTables(ServiceFamilyContext& context, gamedata::CustomTableProvider& provider) {
		if (!context.host.hasVfsRead()) {
			context.log.Write(LogLevel::Warn, "Custom tables are unavailable: the host supplies no virtual file system.");
			return;
		}
		if (!hub_.addSink(*this) || !tables_.Enable(provider)) {
			context.log.Write(LogLevel::Error, "Custom tables are unavailable: the service could not be enabled.");
			return;
		}
		customTables_                = &provider;
		context.gamedata.customTables = customTableGame_.get();
	}

private:
	// The host has no "data tables loaded" signal; the first game create is the first point the game's data is surely up.
	void onGameCreate(uint32_t) noexcept override {
		if (customTables_ == nullptr) {
			return;
		}
		// call_once: a concurrent second game create waits until the first load and dispatch finished.
		try {
			std::call_once(loaded_, [this] {
				lifecycle_.BeginDataTablesLoad();
				customTables_->LoadTables();
				lifecycle_.DispatchDataTablesLoaded();
			});
		} catch (...) {
		}
	}

	ServiceTables&                             tables_;
	internal::LifecycleHub&                    hub_;
	runtime::LifecycleServiceProvider&         lifecycle_;
	std::unique_ptr<gamedata::GameRuntime>     runtime_;
	std::unique_ptr<gamedata::CustomTableGame> customTableGame_;
	gamedata::CustomTableProvider*             customTables_ = nullptr;
	std::once_flag                             loaded_;
};

}

std::unique_ptr<ServiceFamily> CreateDataFamily(ServiceFamilyContext& context) {
	runtime::RuntimeServices*   services     = runtime::ActiveRuntimeServices();
	gamedata::GameDataServices* gameServices = gamedata::GameDataServices::For(context.core);
	if (services == nullptr || gameServices == nullptr) {
		return nullptr;
	}
	auto family              = std::make_unique<DataFamily>(context, *services);
	context.gamedata.runtime = &family->Runtime();
	family->ServeCustomTables(context, gameServices->CustomTables());
	return family;
}

}
