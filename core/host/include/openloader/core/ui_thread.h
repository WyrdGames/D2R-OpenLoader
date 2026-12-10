#pragma once

#include <functional>
#include <thread>

namespace openloader::core {

// The host's UI thread. post queues a task to run on it later, or drops it at session end; it never runs it inline.
struct UiThread {
	std::thread::id                            id;
	std::function<void(std::function<void()>)> post;
};

}
