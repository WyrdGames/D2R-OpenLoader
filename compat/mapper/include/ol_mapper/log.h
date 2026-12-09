/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifndef OL_MAPPER_LOG_H
#define OL_MAPPER_LOG_H

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <string>

namespace ol::mapper {

enum class LogLevel : int32_t {
    Trace = 0,
    Debug = 1,
    Info  = 2,
    Warn  = 3,
    Error = 4,
};

class Logger {
public:
    explicit Logger(FILE* out = stderr) : out_(out) {}

    void setOutput(FILE* out) { out_ = out; }
    void log(LogLevel level, const char* fmt, ...);

private:
    FILE* out_;
};

Logger& globalLogger();

} // namespace ol::mapper

#endif
