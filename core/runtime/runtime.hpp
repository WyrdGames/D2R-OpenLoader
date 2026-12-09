#pragma once

#include <openloader/host/attach.h>

namespace openloader::runtime {

void attach(const ol_host_attach_info& info, ol_core_callbacks& outCallbacks);
void detach();
void getStats(ol_host_stats& outStats);

}
