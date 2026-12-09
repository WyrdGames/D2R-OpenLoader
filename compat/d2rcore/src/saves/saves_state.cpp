/*
 * saves_state.cpp -- Per-thread state, settings and log for saves group.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "saves_internal.hpp"

namespace ol::cr::saves {

/* ---- Thread-local state ---------------------------------------------- */

static thread_local ThreadState s_tls{};

ThreadState& tls() { return s_tls; }

/* ---- Write context helpers ------------------------------------------- */

WriteCtxFrame* current_write_ctx() {
    auto& st = tls();
    return st.writeStack.empty() ? nullptr : &st.writeStack.back();
}

bool write_extended() {
    auto* ctx = current_write_ctx();
    return ctx ? ctx->extended : true;
}

void mark_write_overflow() {
    auto* ctx = current_write_ctx();
    if (ctx) ctx->overflow = true;
}

/* ---- Read context helpers -------------------------------------------- */

ReadCtxFrame* current_read_ctx() {
    auto& st = tls();
    return st.readStack.empty() ? nullptr : &st.readStack.back();
}

bool read_ctx_extended() {
    auto* ctx = current_read_ctx();
    return ctx ? ctx->extended : false;
}

void mark_read_failure() {
    tls().readFailed = true;
    auto* ctx = current_read_ctx();
    if (ctx) ctx->failed = true;
}

/* ---- Settings -------------------------------------------------------- */

static SavesSettings s_settings{};

SavesSettings& settings() { return s_settings; }

/* ---- Bindings -------------------------------------------------------- */

static SavesBindings s_bindings{};

SavesBindings& bindings() { return s_bindings; }

void init_bindings(const ol_cr_bindings_t* b) {
    s_bindings.raw = b;
    s_bindings.initialized = (b != nullptr);
}

/* ---- Logging --------------------------------------------------------- */

static LogCallback s_log_cb;

void set_log_callback(LogCallback cb) { s_log_cb = std::move(cb); }

void log_msg(LogLevel level, const std::string& msg) {
    if (s_log_cb) s_log_cb(level, msg);
}

} // namespace ol::cr::saves
