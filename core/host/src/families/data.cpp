#include "data_family.h"

#include <openloader/core/core.h>
#include <openloader/core/host_session.h>
#include <openloader/core/service_family.h>
#include <openloader/gamedata/gamedata.h>
#include <openloader/runtime/runtime_services.h>

#include <openloader_internal/plugin_host.h>

#include <mutex>
#include <string>

namespace openloader::core {

namespace {

class DataFamily final : public ServiceFamily, private internal::LifecycleSink {
public:
	DataFamily(ServiceFamilyContext& context, runtime::RuntimeServices& services)
		: tables_(context.tables),
		  hub_(context.lifecycleHub),
		  lifecycle_(services.lifecycle),
		  runtime_(CreateGameRuntime(context.threads, services.lifecycle, context.symbols)),
		  customTableGame_(CreateCustomTableGame(services.resource)) {}

	~DataFamily() override {
		hub_.removeSink(*this);
		tables_.Disable(D2RL::ServiceId::CustomTable);
		tables_.Disable(D2RL::ServiceId::DataTable);
	}

	[[nodiscard]] gamedata::GameRuntime& Runtime() noexcept { return *runtime_; }

	void ServeCustomTables(ServiceFamilyContext& context, gamedata::CustomTableProvider& provider) {
		if (!context.host.hasVfsRead()) {
			context.log.Write(LogLevel::Warn, "Custom tables are unavailable: the host supplies no virtual file system.");
			return;
		}
		if (!Listen() || !tables_.Enable(provider)) {
			context.log.Write(LogLevel::Error, "Custom tables are unavailable: the service could not be enabled.");
			return;
		}
		customTables_                = &provider;
		context.gamedata.customTables = customTableGame_.get();
	}

	void ServeDataTables(ServiceFamilyContext& context, gamedata::DataTableProvider& provider) {
		std::string missing;
		std::string unbacked;
		dataTableGame_ = CreateDataTableGame(context.symbols, missing, unbacked);
		if (dataTableGame_ == nullptr) {
			context.log.Write(LogLevel::Warn, "Data tables are unavailable: the game symbol " + missing + " is not bound.");
			return;
		}
		if (!Listen() || !tables_.Enable(provider)) {
			context.log.Write(LogLevel::Error, "Data tables are unavailable: the service could not be enabled.");
			return;
		}
		if (!unbacked.empty()) {
			context.log.Write(LogLevel::Warn, "Data tables the game does not back (they answer unsupported): " + unbacked + ".");
		}
		dataTables_                 = &provider;
		context.gamedata.dataTables = dataTableGame_.get();
	}

private:
	bool Listen() noexcept {
		listening_ = listening_ || hub_.addSink(*this);
		return listening_;
	}

	// The host has no "data tables loaded" signal; the first game create is the first point the game's data is surely up.
	void onGameCreate(uint32_t) noexcept override {
		if (customTables_ == nullptr && dataTables_ == nullptr) {
			return;
		}
		// call_once: a concurrent second game create waits until the first load and dispatch finished.
		try {
			std::call_once(loaded_, [this] {
				lifecycle_.BeginDataTablesLoad();
				if (dataTables_ != nullptr) {
					dataTables_->LoadState().BeginLoad();
				}
				if (customTables_ != nullptr) {
					customTables_->LoadTables();
				}
				// Listeners read the tables from inside the dispatch, so the load ends first.
				if (dataTables_ != nullptr) {
					dataTables_->LoadState().EndLoad();
				}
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
	std::unique_ptr<gamedata::DataTableGame>   dataTableGame_;
	gamedata::DataTableProvider*               dataTables_ = nullptr;
	bool                                       listening_  = false;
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
	family->ServeDataTables(context, gameServices->DataTables());
	return family;
}

}
