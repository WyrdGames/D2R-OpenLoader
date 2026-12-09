#pragma once

#include <atomic>

namespace openloader::runtime {

// True from manifest load until the first host callback: the window in which attach-time hooks are installed.
struct AttachPhase {
	std::atomic<bool> open{false};
};

}
