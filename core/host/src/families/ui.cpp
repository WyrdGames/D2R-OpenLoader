#include <openloader/core/service_family.h>

namespace openloader::core {

std::unique_ptr<ServiceFamily> CreateUiFamily(ServiceFamilyContext& context) {
	(void)context;
	return nullptr;
}

}
