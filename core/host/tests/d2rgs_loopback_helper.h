// SPDX-License-Identifier: MIT
#pragma once

#include <memory>

namespace openloader::olnet {
class JoinSession;
}

namespace openloader::test {

// Isolated TU wrapper for d2rgs::ServerSession so plugin_tests.cpp does not mix
// <openloader/gameplay/world.h> with <openloader/client_world.h> in one translation unit.
class D2rgsJoinLoopback {
public:
	explicit D2rgsJoinLoopback(openloader::olnet::JoinSession& client);
	~D2rgsJoinLoopback();

	D2rgsJoinLoopback(const D2rgsJoinLoopback&)            = delete;
	D2rgsJoinLoopback& operator=(const D2rgsJoinLoopback&) = delete;

	void Join(bool allowDevTools);
	[[nodiscard]] bool ServerIsJoined() const noexcept;

private:
	struct Impl;
	std::unique_ptr<Impl> impl_;
};

} // namespace openloader::test
