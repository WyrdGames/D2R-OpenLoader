#ifndef OPENLOADER_HOST_ATTACH_H
#define OPENLOADER_HOST_ATTACH_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32)
#  if defined(OPENLOADER_CORE_EXPORTS)
#    define OL_HOST_API __declspec(dllexport)
#  else
#    define OL_HOST_API __declspec(dllimport)
#  endif
#  define OL_CALL __cdecl
#else
#  define OL_HOST_API
#  define OL_CALL
#endif

#define OL_HOST_ATTACH_INTERFACE_VERSION 1u

typedef enum ol_status {
    OL_OK = 0,
    OL_ERR_INVALID_ARG = -1,
    OL_ERR_BAD_STRUCT_SIZE = -2,
    OL_ERR_UNSUPPORTED_VERSION = -3,
    OL_ERR_ALREADY_ATTACHED = -4,
    OL_ERR_NOT_ATTACHED = -5,
    OL_ERR_INTERNAL = -6
} ol_status_t;

typedef enum ol_log_level {
    OL_LOG_TRACE = 0,
    OL_LOG_DEBUG = 1,
    OL_LOG_INFO = 2,
    OL_LOG_WARN = 3,
    OL_LOG_ERROR = 4
} ol_log_level_t;

typedef void (OL_CALL *ol_log_fn)(int32_t level, const char* subsystem, const char* message, void* userData);
typedef void (OL_CALL *ol_task_fn)(void* taskContext);
typedef int32_t (OL_CALL *ol_post_game_thread_fn)(ol_task_fn task, void* taskContext, void* userData);
typedef int32_t (OL_CALL *ol_vfs_read_fn)(
    const char* virtualPath,
    void* buffer,
    size_t bufferCapacity,
    size_t* outBytesRead,
    void* userData);

typedef struct ol_host_attach_info {
    uint32_t structSize;
    uint32_t interfaceVersion;
    void* moduleBase;
    size_t moduleSize;
    const char* imageKey;
    const char* manifestPath;
    const char* configPath;
    const char* pluginDir;
} ol_host_attach_info;

typedef struct ol_host_services {
    uint32_t structSize;
    uint32_t reserved;
    void* userData;
    ol_log_fn logSink;
    ol_post_game_thread_fn postToGameThread;
    ol_vfs_read_fn vfsRead;
} ol_host_services;

typedef void (OL_CALL *ol_frame_cb)(uint64_t frameIndex);
typedef void (OL_CALL *ol_ui_frame_cb)(uint64_t frameIndex);
typedef void (OL_CALL *ol_game_lifecycle_cb)(uint32_t sessionId);
typedef void (OL_CALL *ol_shutdown_cb)(void);

typedef struct ol_core_callbacks {
    uint32_t structSize;
    uint32_t reserved;
    ol_frame_cb onFrame;
    ol_ui_frame_cb onUiFrame;
    ol_game_lifecycle_cb onGameCreate;
    ol_game_lifecycle_cb onGameDestroy;
    ol_shutdown_cb onShutdown;
} ol_core_callbacks;

typedef struct ol_host_stats {
    uint32_t structSize;
    uint32_t attached;
    uint32_t manifestVerified;
    uint32_t sitesChecked;
    uint32_t sitesMatched;
    uint32_t hooksInstalled;
    uint64_t hookHitCount;
    uint64_t frameCount;
    uint64_t uiFrameCount;
    uint64_t gameCreateCount;
    uint64_t gameDestroyCount;
    uint64_t shutdownCount;
    uint32_t postedTasks;
    uint32_t vfsProbes;
} ol_host_stats;

typedef int32_t (OL_CALL *ol_host_attach_fn)(
    const ol_host_attach_info* info,
    const ol_host_services* services,
    ol_core_callbacks* outCallbacks);
typedef int32_t (OL_CALL *ol_host_detach_fn)(void);
typedef int32_t (OL_CALL *ol_host_get_stats_fn)(ol_host_stats* outStats);

OL_HOST_API int32_t OL_CALL ol_host_attach(
    const ol_host_attach_info* info,
    const ol_host_services* services,
    ol_core_callbacks* outCallbacks);

OL_HOST_API int32_t OL_CALL ol_host_detach(void);

OL_HOST_API int32_t OL_CALL ol_host_get_stats(ol_host_stats* outStats);

#ifdef __cplusplus
}
#endif

#endif
