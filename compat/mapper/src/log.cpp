/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "ol_mapper/log.h"
#include <cstdarg>
#include <ctime>

namespace ol::mapper {

static const char* levelName(LogLevel l) {
    switch (l) {
    case LogLevel::Trace: return "TRACE";
    case LogLevel::Debug: return "DEBUG";
    case LogLevel::Info:  return "INFO";
    case LogLevel::Warn:  return "WARN";
    case LogLevel::Error: return "ERROR";
    }
    return "?";
}

void Logger::log(LogLevel level, const char* fmt, ...) {
    std::time_t now = std::time(nullptr);
    struct std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &now);
#else
    localtime_r(&now, &tm);
#endif
    char timeBuf[32];
    std::strftime(timeBuf, sizeof(timeBuf), "%H:%M:%S", &tm);

    std::fprintf(out_, "[%s] [%s] [OL-MAPPER] ", timeBuf, levelName(level));

    va_list args;
    va_start(args, fmt);
    std::vfprintf(out_, fmt, args);
    va_end(args);

    std::fputc('\n', out_);
    std::fflush(out_);
}

Logger& globalLogger() {
    static Logger instance;
    return instance;
}

} // namespace ol::mapper
