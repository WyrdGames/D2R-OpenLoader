#pragma once

#include <openloader/core/service_family.h>

namespace openloader::core {

// Input (id 7): null when the host binds no key query or supplies no key events, so nothing is enabled.
std::unique_ptr<ServiceFamily> CreateInputFamily(ServiceFamilyContext& context);

}
