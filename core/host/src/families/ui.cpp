#include "ui_family.h"

namespace openloader::core {

std::unique_ptr<ServiceFamily> CreateUiFamily(ServiceFamilyContext& context) {
	return CreateInputFamily(context);
}

}
