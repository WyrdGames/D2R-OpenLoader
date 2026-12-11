#pragma once

#include <openloader/core/service_family.h>

namespace openloader::core {

// Input (id 7): null when the host binds no key query or supplies no key events, so nothing is enabled.
std::unique_ptr<ServiceFamily> CreateInputFamily(ServiceFamilyContext& context);

// Panel (id 4): null unless the host binds every game symbol the service needs.
std::unique_ptr<ServiceFamily> CreatePanelFamily(ServiceFamilyContext& context);

// Widget (id 12): null unless the host binds every game symbol the service needs.
std::unique_ptr<ServiceFamily> CreateWidgetFamily(ServiceFamilyContext& context);

// Hides the CharacterSelectPanel Online/Offline tab bar when enabled in HostSettings.
std::unique_ptr<ServiceFamily> CreateCharSelectTabsFamily(ServiceFamilyContext& context);

}
