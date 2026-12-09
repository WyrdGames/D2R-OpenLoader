# Log-line contract

## Levels

| Level | Constant | Use |
|---|---|---|
| Trace | `OL_LOG_TRACE` | Per-frame or per-call detail, normally suppressed |
| Debug | `OL_LOG_DEBUG` | Diagnostic information for development |
| Info | `OL_LOG_INFO` | Routine lifecycle events (loaded, unloaded) |
| Warn | `OL_LOG_WARN` | Recoverable problems (missing optional resource) |
| Error | `OL_LOG_ERROR` | Failures that affect functionality |

## Rules

- Lines carry the plugin id automatically.
- Lines are UTF-8, NUL-terminated.
- Lines must not contain secrets, image bytes, or private data.
- The core may rate-limit a plugin that logs excessively.
- The host's log sink receives lines from any thread, concurrently.

## Best practices

- Use `OL_LOG_INFO` for plugin load/unload.
- Use `OL_LOG_WARN` for graceful degradation.
- Use `OL_LOG_ERROR` for failures the user should see.
- Keep lines short (under 256 characters).
