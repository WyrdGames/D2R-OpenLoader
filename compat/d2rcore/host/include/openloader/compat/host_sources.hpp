/*
 * host_sources.hpp -- What the host-side providers read from their host.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#ifndef OPENLOADER_COMPAT_HOST_SOURCES_HPP
#define OPENLOADER_COMPAT_HOST_SOURCES_HPP

#include <openloader/core/config.h>

#include <optional>

namespace openloader::compat {

// The active mod's d2rloader.toml. No value means no mod is active; an active mod without the file gives an empty document.
class ModSettingsSource {
public:
	virtual ~ModSettingsSource() = default;
	[[nodiscard]] virtual std::optional<core::ConfigDocument> read() = 0;
};

class LogSink {
public:
	virtual ~LogSink() = default;
	virtual void info(const char* text) = 0;
	virtual void warn(const char* text) = 0;
	virtual void error(const char* text) = 0;
};

}

#endif
