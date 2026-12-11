#include "data_family.h"

#include <openloader/runtime/resource_service.h>

#include <vector>

namespace openloader::core {

namespace {

// Plugin resources, then the host VFS (which sees loose and packed mod files alike).
class VfsCustomTableGame final : public gamedata::CustomTableGame {
public:
	explicit VfsCustomTableGame(runtime::ResourceServiceProvider& resource) noexcept : resource_(resource) {}

	[[nodiscard]] bool ReadFile(const std::string& path, std::string& contents) noexcept override {
		try {
			std::vector<uint8_t> bytes;
			if (resource_.ReadVirtual(path, bytes) != runtime::ResourceServiceProvider::ReadStatus::Ok) {
				return false;
			}
			contents.assign(bytes.begin(), bytes.end());
			return true;
		} catch (...) {
			return false;
		}
	}

private:
	runtime::ResourceServiceProvider& resource_;
};

}

std::unique_ptr<gamedata::CustomTableGame> CreateCustomTableGame(runtime::ResourceServiceProvider& resource) {
	return std::make_unique<VfsCustomTableGame>(resource);
}

}
