#pragma once

#include <openloader/core/core.h>

namespace openloader::core {

class CompanionResourceLoader final : public CompanionResourceHook {
public:
	explicit CompanionResourceLoader(LogSink& log) noexcept : log_(log) {}

	bool PrepareCompanion(const OwnerKey& owner, const PluginRuntime& runtime) noexcept override;

private:
	LogSink& log_;
};

}
