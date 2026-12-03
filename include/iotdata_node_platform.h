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
#include "iotdata_node_settings.h"
#include "iotdata_node_config.h"
#include "iotdata_node_control.h"
#define IOTDATA_NODE_DIAGNOSTICS 2
#define IOTDATA_NODE_BLACKBOX_IMPLEMENTATION
#include "iotdata_node_diagnostics.h"
#include "iotdata_node_content.h"
#include "iotdata_node_content_manifest.h"
#include "iotdata_node_content_ota.h"

// console
#include "iotdata_node_console.h"
#include "iotdata_node_console_report.h"
#include "iotdata_node_console_subject.h"
#include "iotdata_node_console_settings.h"
#include "iotdata_node_console_diagnostics.h"
#include "iotdata_node_console_content.h"

// content
#include "iotdata_node_content_control.h"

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
        _IOTDATA_NODE_PLATFORM_PRINT(conf, PLATFORM_LOG_INFO, "version", iotdata_node_version_str(buf, IOTDATA_NODE_VERSION_STR_MAX + 1, &(const iotdata_node_version_t){ .caps = conf->caps }));
        if (!iotdata_node_version_stamp_is_real())
            _IOTDATA_NODE_PLATFORM_PRINT(conf, PLATFORM_LOG_WARN, "version", "build stamp is unset -- this binary cannot say when it was built");
        _IOTDATA_NODE_PLATFORM_PRINT(conf, PLATFORM_LOG_INFO, "firmware", iotdata_node_firmware_str(buf, IOTDATA_NODE_FIRMWARE_STR_MAX + 1));

        return true;
    }

    return false;
}

#undef _IOTDATA_NODE_PLATFORM_PRINT

// ------------------------------------------------------------------------------------------------------------------------
