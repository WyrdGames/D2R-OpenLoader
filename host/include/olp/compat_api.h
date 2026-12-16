/* PRIVATE. ABI between ol_private_host.dll and the private OpenLoaderCompatCore.dll build. */
#ifndef OLP_COMPAT_API_H
#define OLP_COMPAT_API_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OLP_COMPAT_ABI_VERSION 4u
/* Startup-stage ordinals the private override routes to their game originals (host.stage.<ordinal>). */
#define OLP_COMPAT_STAGE_OVERRIDES 21u

/* Values equal ol_cr_binding_kind_t. */
typedef enum olp_binding_kind {
    OLP_BIND_FN = 0,
    OLP_BIND_VAR = 1,
    OLP_BIND_FIELD = 2,
    OLP_BIND_CONST = 3
} olp_binding_kind;

/* A binding the host provides itself (not from the PV-BIND table). */
typedef struct olp_binding {
    const char* name; /* copied */
    uint32_t kind;    /* olp_binding_kind */
    uint32_t reserved;
    intptr_t value;   /* absolute pointer for FN/VAR, raw value for FIELD/CONST */
} olp_binding;

/* Bind every required compat binding that the table and extras leave out to an inert stand-in. The compat core
 * refuses the flag unless the table's image key is OLP_STAND_IN_IMAGE_KEY (the public fakegame). */
#define OLP_BIND_REQUEST_STAND_INS 1u
#define OLP_STAND_IN_IMAGE_KEY "fakegame-phase0-x64"

typedef struct olp_bind_request {
    uint32_t structSize;
    uint32_t flags;
    const char* tablePath;     /* PV-BIND olp-bindings/1 table (UTF-8); NULL or "" = none; must be none with tableBytes */
    uintptr_t imageBase;       /* base the mapper used */
    const olp_binding* extras; /* host bindings; a name also in the table is an error */
    size_t extraCount;
    const char* imageKey;      /* the host profile's image key; NULL = none. A pinned key needs its pinned table */
    const char* tableBytes;    /* the table the host already read and checked; the compat core never reopens a file */
    size_t tableByteLength;    /* exact length of tableBytes; 0 when tableBytes is NULL */
} olp_bind_request;

typedef struct olp_compat_report {
    uint32_t structSize;
    uint32_t abiVersion;
    uint32_t exportsRegistered;   /* entries ol_cr_register_all produced */
    uint32_t exportsExpected;     /* OL_CR_EXPORT_TOTAL */
    uint32_t thunkSlots;          /* exports served through a thunk slot */
    uint32_t slotsFilled;
    uint32_t forwarders;          /* exports served as KERNEL32 PE forwarders */
    uint32_t forwarderMismatches; /* forwarder whose PE target differs from the registry entry */
    uint32_t tableBindings;       /* PV-BIND entries set in the registry */
    uint32_t tableStubs;          /* PV-BIND stubs, never set */
    uint32_t extraBindings;
    uint32_t stageOverrides;      /* startup-stage exports served by the private override */
    uint32_t widgetOverrides;     /* 1 when UpdateWidget (ordinal 1002) is served by the private override */
    uint32_t keyOverrides;        /* 2 when key-down (159) and key-up (196) are served by the private override */
} olp_compat_report;

enum {
    OLP_COMPAT_OK = 0,
    OLP_COMPAT_ERR_INVALID_ARG = -1,
    OLP_COMPAT_ERR_ALREADY_BOUND = -2,
    OLP_COMPAT_ERR_REGISTRATION = -3,
    OLP_COMPAT_ERR_UNFILLED_SLOT = -4,
    OLP_COMPAT_ERR_NO_MEMORY = -5,
    OLP_COMPAT_ERR_TABLE = -6,
    OLP_COMPAT_ERR_OVERRIDE = -7
};

/* Values equal olp_bind_state_t of the PV-BIND library. */
enum {
    OLP_BINDINGS_UNAPPLIED = 0,
    OLP_BINDINGS_APPLIED = 1,
    OLP_BINDINGS_CONFIRMED = 2,
    OLP_BINDINGS_BASE_MISMATCH = 3
};

/* One-shot: loads and applies the table, sets the extras, runs ol_cr_register_all and fills every
 * thunk slot. Called from the control thread after mapping, before the image runs; never from DllMain. */
typedef int32_t (*olp_set_bindings_fn)(const olp_bind_request* request, olp_compat_report* report, char* err,
                                       size_t errCap);
typedef uint32_t (*olp_compat_abi_version_fn)(void);
/* State of game.fn.run_binders (olp_run_binders) after D2RCore_PrepareGame. */
typedef uint32_t (*olp_compat_bindings_state_fn)(void);
/* Name of the index-th stand-in olp_set_bindings bound, or NULL past the last (none without the stand-in flag). */
typedef const char* (*olp_compat_stand_in_name_fn)(uint32_t index);
typedef int32_t (*olp_handle_debug_mode_command_fn)(const char* args, char* outMessage, size_t outSize);

#ifdef __cplusplus
}
#endif

#endif
