// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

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
#include "iotdata_node_status.h"
#include "iotdata_node_settings.h"
#include "iotdata_node_config.h"
/* REQUEST (0x0A) HAS NO MODULE OF ITS OWN, and that is settled rather than pending: it is its
   own TLV since 2026-11-27, but its vocabulary is the same one table as CONTROL's -- a word is a
   question or a verb and iotdata_node_control_tlv() says which -- so a second header would be a
   second home for one table. Its builder is iotdata_node_request_encode(), below in control.h. */
#include "iotdata_node_control.h"
#define IOTDATA_NODE_DIAGNOSTICS 2
#define IOTDATA_NODE_BLACKBOX_IMPLEMENTATION
#include "iotdata_node_diagnostics.h"
#include "iotdata_node_content.h"
#include "iotdata_node_content_manifest.h"
#include "iotdata_node_content_ota.h"

// console
#include "iotdata_node_console.h"
#include "iotdata_node_console_diagnostics.h"
#include "iotdata_node_console_settings.h"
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
//
// THE BOOT STEPS EVERY NODE RUNS, and the last platform `#if` in this tree -- which it no longer has
// (2026-11-27).
//
// WHAT THIS IS FOR. Five applications start the same way: ask why we came up, start the recorder,
// build the capability set on a cold boot, and say what we are. Four of them had their own copy of
// that, and the copies had drifted -- one said "diagnostics: the recorder did not start" where the
// others said "diag:", one never flushed, and only one logged the running firmware slot at all.
// This is the one copy.
//
// WHY IT WAS ESP32-ONLY, AND WHAT CHANGED. The old version was inside `#if defined(PLATFORM_ESP32)`
// for three reasons, and all three were avoidable rather than essential:
//
//   esp_reset_reason()   -> platform_reset_reason(), which both providers answer and which
//                           d_platform.h defines in its OWN vocabulary (platform_reset_t). The
//                           linux provider answers UNKNOWN and says why -- a host does not portably
//                           know why it booted -- and UNKNOWN is a real answer here: it is not
//                           DEEPSLEEP, so a process is always a BOOT and never a WAKE, which is
//                           exactly right.
//   an _RTC_DATA_ STATIC -> the caller's caps POINTER. This was the actual reason three of the four
//                           never adopted it: the survey and the template already keep an RTC
//                           struct with a magic of their own and a cold-boot branch that does far
//                           more than capabilities, so a SECOND RTC struct with a SECOND magic was
//                           not something they could take, and the simulator has no RTC at all.
//                           Whoever owns the memory declares it and passes it in.
//   ESP_LOGI / ESP_LOGW  -> a print callback. This header is a node header and node headers do not
//                           log (see the seam contract): they return facts and a *_str formatter,
//                           and the caller picks the level. The callback is that rule honoured at
//                           one remove -- the severity travels as platform_log_level_t, in the
//                           platform's own terms, and the application maps it to whatever it uses.
//
// TWO FUNCTIONS AND NOT ONE, which is what the five applications turned out to require. The design
// sketched before the work was a single `begin` covering all four steps; three of the five put
// their own boot logic BETWEEN the recorder and the capability set, and one of them can deep-sleep
// in the gap:
//
//   the survey   logs its last pre-brownout battery reading, which it must read BEFORE the cold-boot
//                branch wipes the RTC struct it lives in
//   the template does that, then runs the brownout guard -- which goes straight back to deep sleep
//                and does not return -- then the application's own entry hook, then a battery
//                selftest, and only then has capabilities to build
//   the gateway  starts a recorder CONFIGURED AT RUN TIME out of its own config file (a directory,
//                bounds, whether to record at all) and calls the event a START rather than a BOOT or
//                a WAKE, because a process has neither booted nor woken; it is also the only thing
//                that can say why a path was not writable
//
// A single function would have made three of five pass a flag to skip half of it, which is the shape
// that rots. Split at the seam the applications actually have:
//
//   iotdata_node_platform_diagnostics_begin()  the recorder, from why we came up
//   iotdata_node_platform_begin()              the capability set on a cold boot, and the banner
//
// The gateway uses the second alone, and that is a statement about a process rather than an
// exception: see iotdata_node_diagnostics_begin_conf.
//
// COLD BOOT IS AN INPUT, NOT A DERIVED FACT. It means "the reset-surviving state I keep did not
// survive", and only the owner of that state knows whose magic to check.
// IOTDATA_NODE_PLATFORM_COLD_BOOT() is the formula, in one place because it had four copies: the
// magic did not validate, OR the board was power-cycled -- which includes a cable flash, where
// ESP's USB reset folds into POWER_ON (see d_platform_esp32.h) and RTC RAM may well have survived a
// firmware that laid it out differently.
//
// WHAT IT DELIBERATELY DOES NOT DO: IT DOES NOT LOG THE RESET REASON. Each application still does,
// in its platform's own richer vocabulary: reset_reason_str() tells INT_WDT from TASK_WDT from WDT,
// and platform_reset_t folds all three into WATCHDOG. On a bench that distinction is the whole
// value of the line, so unifying it here would have cost information to gain symmetry.
//
// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

/* WHY WE CAME UP, as the recorder's two lifecycle events. A wake from deep sleep keeps its RTC
   state and is a WAKE; every other reason -- including a host's UNKNOWN -- is a BOOT. This is NOT
   the same question as a cold boot, which also asks whether the state validated. */
#define IOTDATA_NODE_PLATFORM_IS_BOOT()                 (platform_reset_reason() != PLATFORM_RESET_DEEPSLEEP)

/* COLD BOOT, for a caller that keeps reset-surviving state -- see COLD BOOT IS AN INPUT above.
   A caller with no such state (a process) passes `true` and does not need this. */
#define IOTDATA_NODE_PLATFORM_COLD_BOOT(stamped, magic) (platform_reset_reason() == PLATFORM_RESET_POWER_ON || !_RTC_DATA_VALID((stamped), (magic)))

// ------------------------------------------------------------------------------------------------------------------------

/* THE RECORDER, started from why we came up. Returns false when the store could not be opened,
   which is worth a line and is never fatal: a node with no recorder still answers a diagnostics
   request, emptily. The CALLER logs that, in its own words -- which is why this takes no print
   callback and is the seam contract rather than an exception to it.

   THE REASON IS RECORDED IN THE PROTOCOL'S CODES, not the vendor's. Every copy of this used to pass
   a cast esp_reset_reason_t, so a blackbox record and the STATUS report of the same boot named the
   same fact in two different vocabularies and nothing said which was which. There is one
   translation and iotdata_node_reason_reset() is it. */
static inline bool iotdata_node_platform_diagnostics_begin(const iotdata_node_diagnostics_emit_fn emit) {
    if (emit != NULL)
        iotdata_node_diagnostics_emit_set(emit);
    const bool ok = iotdata_node_diagnostics_begin(iotdata_node_reason_reset(), IOTDATA_NODE_PLATFORM_IS_BOOT());
    /* FLUSHED WHETHER IT STARTED OR NOT, because what is being flushed is the LAST session's
       records: a node that cannot open its store this time may still be holding what it recorded
       before it went down, which is exactly the session worth reading. */
    iotdata_node_diagnostics_flush();
    return ok;
}

// ------------------------------------------------------------------------------------------------------------------------

/* What this node can do, added on a cold boot only -- the probe behind it costs power and its
   answer cannot change while the board is the same board. */
typedef void (*iotdata_node_platform_caps_fn)(iotdata_node_version_caps_t *const caps);

/* ONE LINE, AS A SUBSYSTEM AND A MESSAGE, WITH A SEVERITY IN THE PLATFORM'S TERMS.
   TWO STRINGS AND NOT A FORMAT STRING, for two reasons. The shape is the one every log line in this
   tree already has ("version: ...", "firmware: ..."), so the caller formats it however its own
   logging wants to. And a format string would need a buffer to render into -- which would have to
   be a SECOND buffer, because the only interesting detail is already the output of a *_str() call
   into the first, and rendering "version: %s" into the buffer being read from is undefined. One
   buffer of IOTDATA_NODE_VERSION_STR_MAX is 513 bytes of an ESP32's boot stack; two is a kilobyte
   for a colon and a space. */
typedef void (*iotdata_node_platform_print_fn)(const platform_log_level_t level, const char *const what, const char *const detail);

typedef struct {
    /* WHERE THE CAPABILITIES LIVE -- the caller's storage, wherever that is: an RTC struct on a
       sleeping node, a plain static on one that never sleeps, a field of a process's state. */
    iotdata_node_version_caps_t *caps;
    iotdata_node_platform_caps_fn caps_fn; /* what to add to them; may be NULL */
    /* WHETHER THE STATE THE CALLER KEEPS SURVIVED -- see IOTDATA_NODE_PLATFORM_COLD_BOOT. */
    bool cold_boot;
    /* A NULL print_fn is silence, not a failure: a node with nowhere to put a line at boot still
       boots. */
    iotdata_node_platform_print_fn print_fn;
} iotdata_node_platform_conf_t;

#define _IOTDATA_NODE_PLATFORM_PRINT(conf, lvl, what, detail) \
    do { \
        if ((conf)->print_fn) \
            (conf)->print_fn((lvl), (what), (detail)); \
    } while (0)

/* THE CAPABILITY SET AND THE BANNER. Returns false only when the capability set had nowhere to go,
   which is a programming error in the caller rather than a condition. */
static inline bool iotdata_node_platform_begin(const iotdata_node_platform_conf_t *const conf) {
    if (conf == NULL || conf->caps == NULL)
        return false;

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

#undef _IOTDATA_NODE_PLATFORM_PRINT

// ------------------------------------------------------------------------------------------------------------------------
