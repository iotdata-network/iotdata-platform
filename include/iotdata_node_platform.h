// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

// common utils
#include "iotdata_node_utils.h"

// persistent state support
#include "iotdata_node_state.h"
#include "iotdata_node_firmware.h"

// over the air functionality (mapping to TLVs)
#include "iotdata_node_partial.h"
#define IOTDATA_NODE_VERSION_HAS_BLACKBOX
#include "iotdata_node_version.h"
#include "iotdata_node_variant.h"
#include "iotdata_node_status.h"
#include "iotdata_node_settings.h"
#include "iotdata_node_config.h"
#include "iotdata_node_control.h"
// #include "iotdata_node_request.h"
#define IOTDATA_NODE_DIAGNOSTICS 2
#define IOTDATA_NODE_BLACKBOX_IMPLEMENTATION
#include "iotdata_node_diagnostics.h"
#include "iotdata_node_content.h"
#include "iotdata_node_content_manifest.h"
#include "iotdata_node_content_ota.h"

// console specific
#include "iotdata_node_console.h"
#include "iotdata_node_console_diagnostics.h"
#include "iotdata_node_console_settings.h"
#include "iotdata_node_console_content.h"

// content specific
#include "iotdata_node_content_control.h"

// modules: firmware
#define IOTDATA_NODE_HPATCH_IMPLEMENTATION
#include "iotdata_node_otaupdate.h"

// platform runtime
#include "iotdata_node_runtime.h"
#include "iotdata_node_schedule.h"

// ------------------------------------------------------------------------------------------------------------------------

#if defined(ESP_PLATFORM)

// ------------------------------------------------------------------------------------------------------------------------

typedef void (*iotdata_node_platform_caps_fn)(iotdata_node_version_caps_t *const caps);
typedef struct {
    iotdata_node_platform_caps_fn caps_fn;
    iotdata_node_diagnostics_emit_fn diag_emit_fn;
} iotdata_node_platform_conf_t;

#define NODE_PLATFORM_STATE_MAGIC 0xB1E28003UL
typedef struct {
    _RTC_DATA_STAMP_ENTRY;
    iotdata_node_version_caps_t caps;
} iotdata_node_platform_state_t;
static _RTC_DATA_STRUCT iotdata_node_platform_state_t s_node_platform_state;

// ------------------------------------------------------------------------------------------------------------------------

static inline const iotdata_node_version_caps_t *iotdata_node_platform_caps(void) {
    return &s_node_platform_state.caps;
}

// ------------------------------------------------------------------------------------------------------------------------

static inline bool iotdata_node_platform_init(const char *const tag, const iotdata_node_platform_conf_t *const conf) {

    const esp_reset_reason_t reset_reason = esp_reset_reason();
    const bool restarted = (reset_reason != ESP_RST_DEEPSLEEP);
    const bool cold_boot = reset_reason == ESP_RST_USB || !_RTC_DATA_VALID(&s_node_platform_state, NODE_PLATFORM_STATE_MAGIC);

    // diagnostics
    if (conf->diag_emit_fn)
        iotdata_node_diagnostics_emit_set(conf->diag_emit_fn);
    if (!iotdata_node_diagnostics_begin((uint8_t)reset_reason, restarted))
        ESP_LOGW(tag, "diag: the recorder did not start");
    iotdata_node_diagnostics_flush();

    // initialise
    if (cold_boot) {
        _RTC_DATA_INIT(&s_node_platform_state, NODE_PLATFORM_STATE_MAGIC);
        iotdata_node_version_caps_init(&s_node_platform_state.caps);
        if (conf->caps_fn)
            conf->caps_fn(&s_node_platform_state.caps);
    }
#define _BUF_MAX(a, b) ((a) < (b) ? (a) : (b))
#define _BUF_SIZ       _BUF_MAX(IOTDATA_NODE_VERSION_STR_MAX + 1, IOTDATA_NODE_FIRMWARE_STR_MAX + 1)
    char buf[_BUF_SIZ];
#undef _BUF_SIZ
#undef _BUF_MAX
    ESP_LOGI(tag, "version: %s", iotdata_node_version_str(buf, IOTDATA_NODE_VERSION_STR_MAX + 1, &(const iotdata_node_version_t){ .caps = &s_node_platform_state.caps }));
    if (!iotdata_node_version_stamp_is_real())
        ESP_LOGW(tag, "version: build stamp is unset (cannot determine build time)");
    ESP_LOGI(tag, "firmware: %s", iotdata_node_firmware_str(buf, IOTDATA_NODE_FIRMWARE_STR_MAX + 1));

    return true;
}

// ------------------------------------------------------------------------------------------------------------------------

#endif /* PLATFORM_ESP32 */
