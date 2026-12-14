// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

#ifndef IOTDATA_NODE_MESH
#define IOTDATA_NODE_MESH 0
#endif

// utilities
#include "iotdata_node_utils.h"

// platform
#include "iotdata_node_state.h"
#include "iotdata_node_firmware.h"

// over the air functionality (mapping to TLVs)
#include "iotdata_node_partial.h"
#define IOTDATA_NODE_VERSION_HAS_BLACKBOX
#include "iotdata_node_version.h"
#include "iotdata_node_variant.h"
#if IOTDATA_NODE_MESH
#include "iotdata_node_status_mesh.h"
#endif
#include "iotdata_node_status_content.h"
#include "iotdata_node_status.h"
#include "iotdata_node_control.h"
#include "iotdata_node_config.h"
#include "iotdata_node_content.h"
#include "iotdata_node_content_manifest.h"
#include "iotdata_node_content_ota.h"
#define IOTDATA_NODE_DIAGNOSTICS 2
#define IOTDATA_NODE_BLACKBOX_IMPLEMENTATION
#include "iotdata_node_diagnostics.h"
#include "iotdata_node_diagnostics_power.h"
/* THE DECODED FRAME TRACE COMES FIRST, and the ordering is load-bearing rather than tidy:
   iotdata_node_diagnostics_frame.h mounts the trace behind `#ifdef IOTDATA_NODE_TRACE_H`, so an
   include placed AFTER it compiles perfectly and traces nothing whatsoever. I made exactly that
   mistake while writing this, which is why the static assert below exists rather than a comment
   asking the next person to be careful. */
/* the MESH frame family, which the trace names so that a beacon does not read as corruption. A
   library header, self-contained, header-only -- and it must precede the trace for the same reason
   the trace precedes the frame hooks. */
#include "iotdata_mesh.h"
#include "iotdata_node_trace.h"
#include "iotdata_node_diagnostics_frame.h"
_Static_assert(IOTDATA_NODE_TRACE_HOOKED, "iotdata_node_trace.h must be included BEFORE iotdata_node_diagnostics_frame.h or the trace is silently inert");
#include "iotdata_node_diagnostics_node.h"
#include "iotdata_node_settings.h"

// console
#include "iotdata_node_console.h"
#include "iotdata_node_console_report.h"
#include "iotdata_node_console_subject.h"
#include "iotdata_node_console_settings.h"
/* THE DELIBERATE-LOSS INSTRUMENT, AND IT MUST COME BEFORE THE DIAGNOSTICS CONSOLE. The console's
   `diag drop` verb is guarded on this header's own guard macro, so the order is not cosmetic: with
   these two lines swapped the module would still compile and the verb would silently not exist.
   That is the include-order-is-the-dependency-graph rule doing its job, and the reason the guard is
   the module's own macro rather than a platform #if. */
#include "iotdata_node_drop.h"
/* AND `diag offline` BY THE SAME RULE, for the same reason, in the same place: the module before the
   console that exposes it. It is next to `drop` because the two are siblings -- deliberate faults
   you ask a node to inflict on itself so that a test can see something. */
#include "iotdata_node_offline.h"
#include "iotdata_node_console_diagnostics.h"
#include "iotdata_node_console_content.h"

// content
#include "iotdata_node_content_control.h"
/* THE BYTES-MOVING HALF, beside content_control.h for the same reason it is there rather than in
   the store: both need to see the protocol as well as the store, which the store itself deliberately
   cannot. */
#include "iotdata_node_content_transfer.h"

// modules
#define IOTDATA_NODE_HPATCH_IMPLEMENTATION
#include "iotdata_node_otaupdate.h"

// runtime
#include "iotdata_node_runtime.h"
#include "iotdata_node_schedule.h"

// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

#define IOTDATA_NODE_PLATFORM_IS_BOOT()                 (platform_reset_reason() != PLATFORM_RESET_DEEPSLEEP)

#define IOTDATA_NODE_PLATFORM_COLD_BOOT(stamped, magic) (platform_reset_reason() == PLATFORM_RESET_POWER_ON || !_RTC_DATA_VALID((stamped), (magic)))

// ------------------------------------------------------------------------------------------------------------------------

static inline bool iotdata_node_platform_diagnostics_begin(const iotdata_node_diagnostics_emit_fn emit) {
    if (emit)
        iotdata_node_diagnostics_emit_set(emit);
    const bool ok = iotdata_node_diagnostics_begin(iotdata_node_reason_reset(), IOTDATA_NODE_PLATFORM_IS_BOOT());
    iotdata_node_diagnostics_flush();
    return ok;
}

// ------------------------------------------------------------------------------------------------------------------------

typedef void (*iotdata_node_platform_caps_fn)(iotdata_node_version_caps_t *const caps);

typedef void (*iotdata_node_platform_print_fn)(const platform_log_level_t level, const char *const what, const char *const detail);

typedef struct {
    iotdata_node_version_caps_t *caps;
    iotdata_node_platform_caps_fn caps_fn; /* what to add to them; may be NULL */
    bool cold_boot;
    iotdata_node_platform_print_fn print_fn;
} iotdata_node_platform_conf_t;

#define _IOTDATA_NODE_PLATFORM_PRINT(conf, lvl, what, detail) \
    do { \
        if ((conf)->print_fn) \
            (conf)->print_fn((lvl), (what), (detail)); \
    } while (0)

static inline bool iotdata_node_platform_begin(const iotdata_node_platform_conf_t *const conf) {
    if (conf && conf->caps) {

        if (conf->cold_boot) {
            iotdata_node_version_caps_init(conf->caps);
            if (conf->caps_fn)
                conf->caps_fn(conf->caps);
        }

#define _BUF_MAX(a, b) ((a) < (b) ? (a) : (b))
#define _BUF_SIZ       _BUF_MAX(IOTDATA_NODE_VERSION_STR_MAX + 1, IOTDATA_NODE_FIRMWARE_STR_MAX + 1)
        char buf[_BUF_SIZ];
#undef _BUF_SIZ
#undef _BUF_MAX
        /* THE STRING IS BUILT BEFORE ANYBODY IS TOLD IT, and that is a fix rather than a style:
           _IOTDATA_NODE_PLATFORM_PRINT evaluates its argument only `if (conf->print_fn)`, so with
           the call nested inside it a boot with NO print hook left `buf` untouched -- and the
           recorder below then wrote UNINITIALISED STACK into an NDT as this node's version. Seen as
           `NDT,8:...,version,0PԆ` the first time the facade was driven without a console (the new
           test_node_platform.c, which is what found it), and the record travels over the air, so it
           is a stack leak and not merely a wrong string. All five applications pass a print_fn
           today, which is why it had never fired; the record must not depend on whether anybody is
           listening, which is the whole point of the pair. doc/node.md finding 46. */
        (void)iotdata_node_version_str(buf, IOTDATA_NODE_VERSION_STR_MAX + 1, &(const iotdata_node_version_t){ .caps = conf->caps });
        _IOTDATA_NODE_PLATFORM_PRINT(conf, PLATFORM_LOG_INFO, "version", buf);
        /* AND INTO THE RECORDER, which is the point of the whole startup pair: a log line is gone
           the moment the console is unplugged, and the one question asked of every returned node is
           "what was it RUNNING". The ND says a boot happened and the NDT says what it was, which is
           why the escape-hatch record exists -- a version string has no fixed field to live in. */
        IOTDATA_NODE_DIAG_TEXT(IOTDATA_NODE_TLV_VERSION, "version", buf);
        IOTDATA_NODE_DIAG(IOTDATA_NODE_TLV_VERSION, IOTDATA_NODE_BB_ND_STARTUP, IOTDATA_NODE_BB_ND_NO_STATION, 0, iotdata_node_version_stamp_is_real() ? IOTDATA_NODE_BB_ND_OK : IOTDATA_NODE_BB_ND_INVALID);
        if (!iotdata_node_version_stamp_is_real())
            _IOTDATA_NODE_PLATFORM_PRINT(conf, PLATFORM_LOG_WARN, "version", "build stamp is unset -- this binary cannot say when it was built");
        (void)iotdata_node_firmware_str(buf, IOTDATA_NODE_FIRMWARE_STR_MAX + 1);
        _IOTDATA_NODE_PLATFORM_PRINT(conf, PLATFORM_LOG_INFO, "firmware", buf);
        IOTDATA_NODE_DIAG_TEXT(IOTDATA_NODE_TLV_VERSION, "firmware", buf);

        return true;
    }

    return false;
}

#undef _IOTDATA_NODE_PLATFORM_PRINT

// ------------------------------------------------------------------------------------------------------------------------
