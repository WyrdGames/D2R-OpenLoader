/* PRIVATE. ABI between ol_private_launch.exe and ol_private_host.dll (loaded with LoadLibrary). */
#ifndef OLP_HOST_API_H
#define OLP_HOST_API_H

#include <openloader/host/attach.h>

#include "olp/compat_api.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OLP_HOST_API_VERSION 2u

enum olp_profile_flags {
    OLP_PROFILE_REQUIRE_DC3_MARKER = 1u << 0,      /* refuse to map without the DC-3 marker file */
    OLP_PROFILE_REQUIRE_FAKEGAME_MARKER = 1u << 1, /* refuse any image without the .olfake marker */
    OLP_PROFILE_COMPAT_HANDOFF = 1u << 2,          /* D2RCore_PrepareGame + D2RCore_InitializeGame before entry */
    OLP_PROFILE_IMAGE_GUARD = 1u << 3,             /* DC-4 import guard on the hosted image */
    OLP_PROFILE_CORE_CALLBACKS = 1u << 4,          /* host serves the core.* boot, UI and session callbacks */
    OLP_PROFILE_STARTUP_OVERRIDES = 1u << 5,       /* require the compat stage and UpdateWidget overrides */
    OLP_PROFILE_GAME_ALLOCATOR = 1u << 6,          /* host serves game.fn.mem_alloc/mem_free/string_init/string_free on game.fn.default_allocator */
    OLP_PROFILE_BIND_STAND_INS = 1u << 7,          /* inert stand-ins for the compat bindings the image cannot provide (fakegame) */
    OLP_PROFILE_CLEAN91923_PATCHES = 1u << 8       /* reserve near-image overlay and apply declarative runtime patches for d2r-91923-clean.exe */
};

/* Process exit code when game.fn.default_allocator yields no usable allocator after entry. */
#define OLP_EXIT_GAME_ALLOCATOR 50

typedef struct olp_profile_desc {
    const char* name;
    const char* imageKey;     /* must equal the manifest [image] key */
    const char* redirectFrom; /* import DLL served by compatDll; NULL = none */
    const char* compatDll;    /* loaded from the launcher folder before mapping; NULL = none */
    const char* entryExport;  /* NULL = PE entry point; else an export called as uint64_t(uint32_t) */
    uint32_t entryArg;
    uint32_t flags;           /* olp_profile_flags */
    const char* frameSite;    /* manifest entry names the host drives callbacks from; NULL = not driven */
    const char* uiSite;
    const char* createSite;
    const char* destroySite;
    const char* defaultGameVersion;  /* fallback version when .build.info is absent; NULL = none */
    const char* defaultGameBuild;    /* fallback build name when .build.info is absent; NULL = none */
    uint32_t defaultDataBuildNumber; /* fallback numeric build; 0 = none */
} olp_profile_desc;

enum olp_net_policy {
    OLP_NET_LOOPBACK = 0,
    OLP_NET_LAN = 1
};

typedef struct olp_host_open_args {
    uint32_t structSize;
    uint32_t netPolicy;         /* olp_net_policy (0 = OLP_NET_LOOPBACK default, 1 = OLP_NET_LAN) */
    const char* profileName;
    const char* manifestPath;   /* schema-v2 section file or directory */
    const char* bindingsPath;   /* PV-BIND olp-bindings/1 table; NULL or "" = host-provided bindings only */
    const char* logPath;        /* NULL or "" = stderr only */
    const char* imagePath;      /* becomes argv[0] of the game's command line */
    const char* gameArgs;       /* UTF-8 game arguments, e.g. "-mod samplemod -txt"; NULL = none */
    const char* configPath;     /* OpenLoader.toml path; NULL or "" = none */
    uint32_t netPolicyExplicit; /* non-zero if CLI explicitly selected netPolicy */
    uint32_t reserved;
    const char* patchTablePath;    /* optional UTF-8 path to external .olpatch binary; NULL or "" = none */
    const char* patchTableSha256;  /* optional 64-hex expected file SHA-256 pin; NULL or "" = skip pin check */
} olp_host_open_args;

typedef struct olp_host_stats {
    uint32_t structSize;
    uint32_t ready;              /* OL-READY with manifest=verified seen */
    uint32_t bindingsLoaded;     /* table entries handed to the compat core */
    uint32_t bindingsStubbed;    /* table entries deliberately left unbound */
    uint32_t anchorsVerified;    /* rva bindings whose same-named manifest entry hash matched the image */
    uint32_t unanchored;         /* rva bindings with no same-named manifest entry (evidence only) */
    uint32_t driversInstalled;
    uint32_t sitesRestored;      /* driver sites whose bytes equal the pre-attach snapshot at close */
    uint32_t sitesChecked;
    uint32_t guardSites;         /* DC-4 import slots redirected */
    uint32_t errorLines;
    uint32_t reserved;
    uint64_t tasksPosted;
    uint64_t tasksRun;
    uint64_t tasksDiscarded;
    uint64_t frames;
    uint64_t uiFrames;
    uint64_t gameCreates;
    uint64_t gameDestroys;
    olp_compat_report compat;
} olp_host_stats;

typedef int (*olp_exit_teardown_fn)(int exitCode, void* context);
typedef void (*olp_stage_shutdown_fn)(void* context);

typedef struct olp_host_api {
    uint32_t structSize;
    uint32_t version;
    const olp_profile_desc* (*profiles)(size_t* outCount);
    int32_t (*open)(const olp_host_open_args* args, char* err, size_t errCap);
    /* After mapping, before the image runs: verify anchors, hand bindings to the compat DLL, install DC-4. */
    int32_t (*bindImage)(void* base, size_t size, void* compatModule, char* err, size_t errCap);
    void (*services)(ol_host_services* out);
    /* After ol_host_attach returned OL_OK: require OL-READY manifest=verified, install site drivers. */
    int32_t (*onAttached)(const ol_core_callbacks* callbacks, char* err, size_t errCap);
    /* Game thread stopped: remove drivers, onShutdown, close and discard the queue. Before detach. */
    void (*beginShutdown)(void);
    /* After ol_host_detach: check driver sites restored, remove DC-4, close the log. */
    int32_t (*close)(char* err, size_t errCap);
    void (*stats)(olp_host_stats* out);
    void (*log)(int32_t level, const char* subsystem, const char* message);
    int32_t (*installExitTeardown)(olp_exit_teardown_fn callback, void* context, char* err, size_t errCap);
    void (*setShutdownStageCallback)(olp_stage_shutdown_fn callback, void* context);
} olp_host_api;

typedef const olp_host_api* (*olp_host_get_api_fn)(uint32_t version);

#ifdef __cplusplus
}
#endif

#endif
